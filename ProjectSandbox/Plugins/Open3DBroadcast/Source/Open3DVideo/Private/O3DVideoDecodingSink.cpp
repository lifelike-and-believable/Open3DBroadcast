// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoDecodingSink.h"

#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"

FO3DVideoDecodingSink::FO3DVideoDecodingSink(TSharedRef<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> InFactory,
	TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe> InOutput,
	const FO3DVideoDecodingSettings& InSettings)
	: Factory(MoveTemp(InFactory))
	, Output(MoveTemp(InOutput))
	, Settings(InSettings)
{
}

FO3DVideoDecodingSink::~FO3DVideoDecodingSink()
{
	Stop();
}

bool FO3DVideoDecodingSink::Start()
{
	bAccepting.store(true, std::memory_order_release);
	// The worker body captures this sink; Stop (and the destructor) joins it before anything it uses goes away.
	return Worker.Start(TEXT("O3DVideoDecode"), [this]()
	{
		return ProcessPending(FPlatformTime::Seconds());
	});
}

void FO3DVideoDecodingSink::Stop()
{
	bAccepting.store(false, std::memory_order_release);
	Worker.Stop();
	{
		FScopeLock Lock(&InboxMutex);
		Inbox.Empty();
	}
	Decoder.Reset();
	Gate.Reset();
}

void FO3DVideoDecodingSink::SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit)
{
	if (!bAccepting.load(std::memory_order_acquire))
	{
		return;
	}
	bool bQueued = false;
	{
		FScopeLock Lock(&InboxMutex);
		if (Inbox.Num() < InboxCapacity)
		{
			Inbox.Add(MoveTemp(AccessUnit));
			bQueued = true;
		}
	}
	if (bQueued)
	{
		Worker.Wake();
	}
	else
	{
		// The gate sees the hole in frame seq and waits for the next keyframe.
		FScopeLock Lock(&StatsMutex);
		++Stats.InboxDropped;
	}
}

FO3DVideoDecodingStats FO3DVideoDecodingSink::GetStats() const
{
	FScopeLock Lock(&StatsMutex);
	return Stats;
}

uint32 FO3DVideoDecodingSink::ProcessPending(double NowSec)
{
	TArray<FO3DVideoAccessUnit> Arrived;
	{
		FScopeLock Lock(&InboxMutex);
		Swap(Arrived, Inbox);
	}

	TArray<FO3DVideoAccessUnit> Ready;
	int64 OtherStreams = 0;
	for (FO3DVideoAccessUnit& AccessUnit : Arrived)
	{
		if (!AcceptStream(AccessUnit, NowSec))
		{
			++OtherStreams;
			continue;
		}
		Gate.Push(MoveTemp(AccessUnit), NowSec, Ready);
	}
	Gate.Flush(NowSec, Ready);

	for (const FO3DVideoAccessUnit& AccessUnit : Ready)
	{
		DecodeOne(AccessUnit);
	}
	if (Decoder.IsValid())
	{
		TArray<FO3DDecodedVideoFrame> Frames;
		if (!Decoder->PollFrames(Frames))
		{
			Gate.RequireKeyframe();
			FScopeLock Lock(&StatsMutex);
			++Stats.DecodeErrors;
		}
		Deliver(Frames);
	}

	{
		FScopeLock Lock(&StatsMutex);
		Stats.Gate = Gate.GetStats();
		Stats.OtherStreams += OtherStreams;
	}

	// A held access unit is given up on after FO3DVideoReceiveGate::MaxDelaySec, and Electra may
	// finish a picture after DecodeAccessUnit returned (TryAgainLater), so poll often while a
	// stream is live; otherwise sleep until SubmitAccessUnit wakes the worker.
	constexpr uint32 LivePollMs = 2;
	constexpr uint32 IdleWaitMs = 100;
	const bool bLive = Gate.HasPending() || (LastDecodeSec >= 0.0 && NowSec - LastDecodeSec < StreamIdleReleaseSec);
	return bLive ? LivePollMs : IdleWaitMs;
}

bool FO3DVideoDecodingSink::AcceptStream(const FO3DVideoAccessUnit& AccessUnit, double NowSec)
{
	if ((!Settings.StreamLabelFilter.IsEmpty() && !AccessUnit.StreamLabel.Equals(Settings.StreamLabelFilter, ESearchCase::IgnoreCase))
		|| (!Settings.SubjectFilter.IsEmpty() && !AccessUnit.SubjectName.Equals(Settings.SubjectFilter, ESearchCase::IgnoreCase)))
	{
		return false;
	}
	if (bStreamLocked && NowSec - LockedLastSec > StreamIdleReleaseSec)
	{
		O3D_LOG(LogO3DVideo, Log, "Video stream '%ls' went quiet; taking the next stream", *LockedLabel);
		bStreamLocked = false;
		ResetStream();
	}
	if (!bStreamLocked)
	{
		bStreamLocked = true;
		LockedSource = AccessUnit.SourceGuid;
		LockedLabel = AccessUnit.StreamLabel;
		O3D_LOG(LogO3DVideo, Log, "Decoding video stream '%ls' (subject '%ls')", *AccessUnit.StreamLabel, *AccessUnit.SubjectName);
	}
	if (AccessUnit.SourceGuid != LockedSource || !AccessUnit.StreamLabel.Equals(LockedLabel, ESearchCase::IgnoreCase))
	{
		return false;
	}
	LockedLastSec = NowSec;
	return true;
}

void FO3DVideoDecodingSink::DecodeOne(const FO3DVideoAccessUnit& AccessUnit)
{
	if (!EnsureDecoder(AccessUnit))
	{
		FScopeLock Lock(&StatsMutex);
		++Stats.NoDecoder;
		return;
	}

	TArray<FO3DDecodedVideoFrame> Frames;
	if (!Decoder->Decode(AccessUnit, Frames))
	{
		Gate.RequireKeyframe();
		O3D_CLOG(!bInDecodeError, LogO3DVideo, Warning, "Video decode failed on stream '%ls' (%ls %dx%d); waiting for the next keyframe",
			*AccessUnit.StreamLabel, O3DVideo::CodecName(AccessUnit.Codec), AccessUnit.Width, AccessUnit.Height);
		bInDecodeError = true;
		FScopeLock Lock(&StatsMutex);
		++Stats.DecodeErrors;
	}
	else if (bInDecodeError && Frames.Num() > 0)
	{
		O3D_LOG(LogO3DVideo, Log, "Video stream '%ls' decodes again", *AccessUnit.StreamLabel);
		bInDecodeError = false;
	}
	Deliver(Frames);
	LastDecodeSec = LockedLastSec;
}

bool FO3DVideoDecodingSink::EnsureDecoder(const FO3DVideoAccessUnit& AccessUnit)
{
	const FIntPoint Size(AccessUnit.Width, AccessUnit.Height);
	if (Decoder.IsValid() && (DecoderCodec == AccessUnit.Codec && DecoderSize == Size))
	{
		return true;
	}
	if (!AccessUnit.bKeyframe)
	{
		// Another codec or size starts at its keyframe; until then the old decoder cannot help.
		Gate.RequireKeyframe();
		return false;
	}
	if (FailedCodec.IsSet() && FailedCodec.GetValue() == AccessUnit.Codec)
	{
		return false;
	}

	Decoder.Reset();
	TUniquePtr<IO3DVideoDecoder> NewDecoder = Factory->Create(AccessUnit.Codec, Settings.Output);
	if (!NewDecoder.IsValid() || !NewDecoder->Initialize())
	{
		FailedCodec = AccessUnit.Codec;
		O3D_LOG(LogO3DVideo, Error, "No video decoder for %ls on this machine; stream '%ls' is not shown",
			O3DVideo::CodecName(AccessUnit.Codec), *AccessUnit.StreamLabel);
		return false;
	}
	Decoder = MoveTemp(NewDecoder);
	DecoderCodec = AccessUnit.Codec;
	DecoderSize = Size;
	FailedCodec.Reset();
	bInDecodeError = false;
	return true;
}

void FO3DVideoDecodingSink::Deliver(TArray<FO3DDecodedVideoFrame>& Frames)
{
	if (Frames.Num() == 0)
	{
		return;
	}
	{
		FScopeLock Lock(&StatsMutex);
		Stats.FramesDecoded += Frames.Num();
	}
	for (FO3DDecodedVideoFrame& Frame : Frames)
	{
		Output->SubmitDecodedFrame(MoveTemp(Frame));
	}
	Frames.Reset();
}

void FO3DVideoDecodingSink::ResetStream()
{
	Gate.Reset();
	Decoder.Reset();
	DecoderSize = FIntPoint::ZeroValue;
	bInDecodeError = false;
	LastDecodeSec = -1.0;
}
