// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoReceiveGate.h"
#include "Transport/O3DReceiverInterface.h"
#include "Transport/O3DTransportWorker.h"
#include "Transport/O3DVideoTypes.h"

#include <atomic>

/** Which stream an FO3DVideoDecodingSink decodes; fixed for the sink's life. */
struct FO3DVideoDecodingSettings
{
	/** Only access units with this stream label (case-insensitive). Empty: any. */
	FString StreamLabelFilter;
	/** Only access units of this subject (case-insensitive). Empty: any. */
	FString SubjectFilter;
	/** The form the decoder hands frames out in. */
	EO3DVideoDecodeOutput Output = EO3DVideoDecodeOutput::CpuI420;
};

/** Counters of an FO3DVideoDecodingSink since it was created. */
struct FO3DVideoDecodingStats
{
	FO3DVideoReceiveGateStats Gate;
	/** Access units dropped before the gate: the inbox was full. */
	int64 InboxDropped = 0;
	/** Access units of another stream than the one being decoded, or filtered out. */
	int64 OtherStreams = 0;
	int64 FramesDecoded = 0;
	int64 DecodeErrors = 0;
	/** Access units dropped because no decoder could be created for their codec. */
	int64 NoDecoder = 0;
};

/**
 * Open3DVideo's decoding sink (ADR 0016 items 8 and 10): the IO3DReceiverEncodedVideoSink that
 * takes the access units a transport parsed (MoQ), through the runtime context's video bus, and
 * hands decoded frames to an IO3DReceiverVideoSink (the display).
 *
 * SubmitAccessUnit only queues. A worker (FO3DTransportWorker) decodes one stream at a time: the
 * first that passes the filters (its source and label) until it sends nothing for
 * StreamIdleReleaseSec, as the remote audio component does (RCV-21). For that stream it runs
 * FO3DVideoReceiveGate (order, keyframe gate, gaps), creates a decoder from the factory at the
 * first keyframe and again at a keyframe whose codec or size changed, decodes, collects the
 * frames the decoder finishes later (PollFrames) and hands each to the output sink. A decoder
 * error drops the rest of the group of pictures. A codec with no decoder is logged once and its
 * access units are dropped.
 *
 * Threading: Start, Stop: the owner's thread (game thread). SubmitAccessUnit: any thread, never
 * blocks. GetStats: any thread. The output sink is called on the worker.
 */
class OPEN3DVIDEO_API FO3DVideoDecodingSink final : public IO3DReceiverEncodedVideoSink
{
public:
	/** Access units waiting for the worker, at most; about two seconds at 30 fps. Beyond it new ones are dropped. */
	static constexpr int32 InboxCapacity = 64;
	static constexpr double StreamIdleReleaseSec = 1.0;

	FO3DVideoDecodingSink(TSharedRef<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> InFactory,
		TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe> InOutput,
		const FO3DVideoDecodingSettings& InSettings);
	virtual ~FO3DVideoDecodingSink() override;

	FO3DVideoDecodingSink(const FO3DVideoDecodingSink&) = delete;
	FO3DVideoDecodingSink& operator=(const FO3DVideoDecodingSink&) = delete;

	/** Starts the decode worker. False when it could not be started. */
	bool Start();

	/** Stops and joins the worker, drops what is queued and closes the decoder. Idempotent. */
	void Stop();

	virtual void SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit) override;

	FO3DVideoDecodingStats GetStats() const;

private:
	friend struct FO3DVideoDecodingSinkTestAccess;

	/** One pass of the worker at NowSec. Returns how long to wait before the next pass, in ms. */
	uint32 ProcessPending(double NowSec);
	/** Whether AccessUnit belongs to the stream being decoded, taking a new one when the old went quiet. */
	bool AcceptStream(const FO3DVideoAccessUnit& AccessUnit, double NowSec);
	void DecodeOne(const FO3DVideoAccessUnit& AccessUnit);
	/** A decoder for AccessUnit's codec and size; false (and the access unit is dropped) when there is none. */
	bool EnsureDecoder(const FO3DVideoAccessUnit& AccessUnit);
	void Deliver(TArray<FO3DDecodedVideoFrame>& Frames);
	void ResetStream();

	const TSharedRef<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> Factory;
	const TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe> Output;
	const FO3DVideoDecodingSettings Settings;

	mutable FCriticalSection InboxMutex;
	TArray<FO3DVideoAccessUnit> Inbox;
	FO3DTransportWorker Worker;
	std::atomic<bool> bAccepting{ true };

	// The worker's own state (or the caller of ProcessPending while no worker runs).
	FO3DVideoReceiveGate Gate;
	TUniquePtr<IO3DVideoDecoder> Decoder;
	EO3DVideoCodec DecoderCodec = EO3DVideoCodec::H264;
	FIntPoint DecoderSize = FIntPoint::ZeroValue;
	/** The codec no decoder could be created for; its access units are dropped without another try. */
	TOptional<EO3DVideoCodec> FailedCodec;
	bool bInDecodeError = false;
	bool bStreamLocked = false;
	FGuid LockedSource;
	FString LockedLabel;
	double LockedLastSec = 0.0;
	double LastDecodeSec = -1.0;

	mutable FCriticalSection StatsMutex;
	FO3DVideoDecodingStats Stats;
};
