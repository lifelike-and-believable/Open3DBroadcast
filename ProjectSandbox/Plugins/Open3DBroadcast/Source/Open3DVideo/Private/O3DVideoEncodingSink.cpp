// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoEncodingSink.h"

#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "RHIResources.h"

FO3DVideoEncodeQueue::FO3DVideoEncodeQueue(int32 InCapacity)
	: Capacity(FMath::Max(1, InCapacity))
{
}

bool FO3DVideoEncodeQueue::Push(FO3DVideoQueuedFrame&& Item)
{
	FScopeLock Lock(&Mutex);
	if (Items.Num() >= Capacity)
	{
		return false;
	}
	Items.Add(MoveTemp(Item));
	return true;
}

bool FO3DVideoEncodeQueue::PopReadable(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable, FO3DVideoQueuedFrame& OutItem)
{
	FScopeLock Lock(&Mutex);
	if (Items.Num() == 0 || !IsReadable(Items[0].Frame))
	{
		return false;
	}
	OutItem = MoveTemp(Items[0]);
	Items.RemoveAt(0);
	return true;
}

int32 FO3DVideoEncodeQueue::Num() const
{
	FScopeLock Lock(&Mutex);
	return Items.Num();
}

void FO3DVideoEncodeQueue::Empty()
{
	FScopeLock Lock(&Mutex);
	Items.Empty();
}

FO3DVideoEncodingSink::FO3DVideoEncodingSink(TSharedRef<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> InTarget,
	TSharedRef<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> InFactory,
	const FO3DVideoEncodingSettings& InSettings)
	: Target(MoveTemp(InTarget))
	, Factory(MoveTemp(InFactory))
	, Settings(InSettings)
{
	const TArray<FO3DVideoEncoderCapability> Capabilities = Factory->GetCapabilities();
	Codec = ChooseCodec(Capabilities, Settings.Codec, Settings.PreferredBackend);
	FrameStorage = FrameStorageFor(Capabilities, Codec, Settings.PreferredBackend);
}

EO3DVideoCodec FO3DVideoEncodingSink::ChooseCodec(const TArray<FO3DVideoEncoderCapability>& Capabilities, EO3DVideoCodec Requested,
	const TOptional<EO3DVideoEncoderBackend>& PreferredBackend)
{
	// A forced backend gets exactly the codec asked for: the factory then gives nullptr and warns
	// when that backend cannot encode it, rather than another backend sending another codec.
	if (PreferredBackend.IsSet())
	{
		return Requested;
	}
	const auto Lists = [&Capabilities](EO3DVideoCodec Listed)
	{
		return Capabilities.ContainsByPredicate([Listed](const FO3DVideoEncoderCapability& Capability) { return Capability.Codec == Listed; });
	};
	if (!Lists(Requested) && Lists(EO3DVideoCodec::VP8))
	{
		return EO3DVideoCodec::VP8;
	}
	return Requested;
}

EO3DVideoFrameStorage FO3DVideoEncodingSink::FrameStorageFor(const TArray<FO3DVideoEncoderCapability>& Capabilities, EO3DVideoCodec EncodedCodec,
	const TOptional<EO3DVideoEncoderBackend>& PreferredBackend)
{
	if (PreferredBackend.IsSet())
	{
		return PreferredBackend.GetValue() == EO3DVideoEncoderBackend::LibVpx ? EO3DVideoFrameStorage::CpuBgra : EO3DVideoFrameStorage::GpuTexture;
	}
	const FO3DVideoEncoderCapability* Capability = Capabilities.FindByPredicate([EncodedCodec](const FO3DVideoEncoderCapability& Entry) { return Entry.Codec == EncodedCodec; });
	if (Capability && Capability->Backends.Num() > 0 && Capability->Backends[0] == EO3DVideoEncoderBackend::LibVpx)
	{
		return EO3DVideoFrameStorage::CpuBgra;
	}
	return EO3DVideoFrameStorage::GpuTexture;
}

FO3DVideoEncodingSink::~FO3DVideoEncodingSink()
{
	Stop();
}

bool FO3DVideoEncodingSink::Start()
{
	// The worker body captures this sink; Stop (and the destructor) joins it before anything it uses goes away.
	return Worker.Start(TEXT("O3DVideoEncode"), [this]()
	{
		return ProcessPending(&FO3DVideoEncodingSink::IsFrameReadable);
	});
}

void FO3DVideoEncodingSink::Stop()
{
	bAccepting.store(false, std::memory_order_release);
	Worker.Stop();
	Queue.Empty();
	Encoder.Reset();
	ActiveBackend.store(INDEX_NONE, std::memory_order_relaxed);
}

bool FO3DVideoEncodingSink::SubmitFrame(const FString& StreamLabel, FO3DVideoFrame&& Frame, double CaptureTimeSec, const TOptional<FQualifiedFrameTime>& Timecode)
{
	if (!bAccepting.load(std::memory_order_acquire) || HasTargetStopped() || !Frame.IsValid())
	{
		FramesDropped.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	FO3DVideoQueuedFrame Item;
	Item.StreamLabel = StreamLabel;
	Item.Frame = MoveTemp(Frame);
	Item.CaptureTimeSec = CaptureTimeSec;
	Item.Timecode = Timecode;
	if (!Queue.Push(MoveTemp(Item)))
	{
		FramesDropped.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	Worker.Wake();
	return true;
}

void FO3DVideoEncodingSink::OnCaptureStopped()
{
	Stop();
}

FO3DVideoEncodingStats FO3DVideoEncodingSink::GetStats() const
{
	FO3DVideoEncodingStats Stats;
	Stats.FramesDropped = FramesDropped.load(std::memory_order_relaxed);
	Stats.FramesEncoded = FramesEncoded.load(std::memory_order_relaxed);
	Stats.AccessUnitsSent = AccessUnitsSent.load(std::memory_order_relaxed);
	Stats.AccessUnitsRefused = AccessUnitsRefused.load(std::memory_order_relaxed);
	Stats.EncodeErrors = EncodeErrors.load(std::memory_order_relaxed);
	Stats.KeyframesRequested = KeyframesRequested.load(std::memory_order_relaxed);
	const int32 Backend = ActiveBackend.load(std::memory_order_relaxed);
	if (Backend != INDEX_NONE)
	{
		Stats.Backend = static_cast<EO3DVideoEncoderBackend>(Backend);
	}
	return Stats;
}

bool FO3DVideoEncodingSink::IsFrameReadable(const FO3DVideoFrame& Frame)
{
	if (Frame.Storage == EO3DVideoFrameStorage::CpuBgra)
	{
		return true;
	}
	return Frame.Fence.IsValid() && Frame.Fence->NumPendingWriteCommands.GetValue() == 0 && Frame.Fence->Poll();
}

uint32 FO3DVideoEncodingSink::ProcessPending(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable)
{
	FO3DVideoQueuedFrame Item;
	while (Queue.PopReadable(IsReadable, Item))
	{
		EncodeOne(Item);
	}
	// The copy takes a few ms on the GPU (the spike: 6 to 8 ms to the fence), so a waiting frame
	// is polled every millisecond; an empty queue sleeps until SubmitFrame wakes the worker.
	constexpr uint32 FencePollMs = 1;
	constexpr uint32 IdleWaitMs = 100;
	return Queue.Num() > 0 ? FencePollMs : IdleWaitMs;
}

void FO3DVideoEncodingSink::EncodeOne(FO3DVideoQueuedFrame& Item)
{
	if (HasTargetStopped() || !EnsureEncoder(Item.Frame.Width, Item.Frame.Height))
	{
		FramesDropped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	TArray<FO3DVideoAccessUnit> AccessUnits;
	const bool bEncoded = Encoder->Encode(Item.Frame, Item.CaptureTimeSec, AccessUnits);
	// Release the texture now: the capture reuses it once nothing else holds it.
	Item.Frame = FO3DVideoFrame();
	if (!bEncoded)
	{
		EncodeErrors.fetch_add(1, std::memory_order_relaxed);
		O3D_CLOG(!bLoggedEncodeError, LogO3DVideo, Error, "Video encoder failed to encode a %ls frame of stream '%ls'; later failures are counted, not logged",
			O3DVideo::CodecName(Codec), *Item.StreamLabel);
		bLoggedEncodeError = true;
		return;
	}
	FramesEncoded.fetch_add(1, std::memory_order_relaxed);

	for (FO3DVideoAccessUnit& AccessUnit : AccessUnits)
	{
		AccessUnit.StreamLabel = Item.StreamLabel;
		AccessUnit.SubjectName = Settings.SubjectName;
		AccessUnit.Timecode = Item.Timecode;
		switch (Target->SubmitAccessUnit(MoveTemp(AccessUnit)))
		{
		case EO3DSendResult::Queued:
			AccessUnitsSent.fetch_add(1, std::memory_order_relaxed);
			break;
		case EO3DSendResult::DroppedBackpressure:
			// The transport dropped video and waits for a keyframe (ADR 0016 item 9).
			AccessUnitsRefused.fetch_add(1, std::memory_order_relaxed);
			KeyframesRequested.fetch_add(1, std::memory_order_relaxed);
			Encoder->RequestKeyframe();
			break;
		case EO3DSendResult::NotRunning:
			if (!bTargetStopped.exchange(true, std::memory_order_acq_rel))
			{
				O3D_LOG(LogO3DVideo, Log, "Video stream '%ls': the transport session ended", *Item.StreamLabel);
			}
			return;
		default:
			AccessUnitsRefused.fetch_add(1, std::memory_order_relaxed);
			break;
		}
	}
}

bool FO3DVideoEncodingSink::EnsureEncoder(int32 Width, int32 Height)
{
	if (Encoder.IsValid() && EncoderWidth == Width && EncoderHeight == Height)
	{
		return true;
	}
	if (FailedSize == FIntPoint(Width, Height))
	{
		return false;
	}

	Encoder.Reset();
	ActiveBackend.store(INDEX_NONE, std::memory_order_relaxed);
	FO3DVideoEncoderConfig Config;
	Config.Codec = Codec;
	Config.Width = Width;
	Config.Height = Height;
	Config.FrameRate = Settings.FrameRate;
	Config.RateControl = Settings.RateControl;
	Config.BitrateBps = Settings.BitrateBps;
	Config.KeyframeIntervalSec = Settings.KeyframeIntervalSec;
	Config.PreferredBackend = Settings.PreferredBackend;

	TUniquePtr<IO3DVideoEncoder> NewEncoder = Factory->Create(Config);
	if (!NewEncoder.IsValid() || !NewEncoder->Initialize(Config))
	{
		FailedSize = FIntPoint(Width, Height);
		O3D_LOG(LogO3DVideo, Error, "No video encoder for %ls at %dx%d on this machine; video is not sent",
			O3DVideo::CodecName(Codec), Width, Height);
		return false;
	}

	Encoder = MoveTemp(NewEncoder);
	ActiveBackend.store(static_cast<int32>(Encoder->GetBackend()), std::memory_order_relaxed);
	EncoderWidth = Width;
	EncoderHeight = Height;
	FailedSize = FIntPoint::ZeroValue;
	bLoggedEncodeError = false;
	O3D_LOG(LogO3DVideo, Log, "Video encoder ready: %ls %ls %dx%d, %.0f fps, %lld kbit/s, a keyframe every %.2f s",
		O3DVideo::EncoderBackendName(Encoder->GetBackend()), O3DVideo::CodecName(Codec), Width, Height, Settings.FrameRate, Settings.BitrateBps / 1000, Settings.KeyframeIntervalSec);
	return true;
}
