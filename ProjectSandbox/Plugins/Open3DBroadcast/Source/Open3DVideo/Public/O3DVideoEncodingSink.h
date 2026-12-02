// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoEncoder.h"
#include "Templates/Function.h"
#include "Transport/O3DSenderInterface.h"
#include "Transport/O3DTransportWorker.h"
#include "Transport/O3DVideoTypes.h"

#include <atomic>

/** A captured frame waiting for the encoder, with what SubmitFrame was told about it. */
struct FO3DVideoQueuedFrame
{
	FString StreamLabel;
	FO3DVideoFrame Frame;
	double CaptureTimeSec = 0.0;
	TOptional<FQualifiedFrameTime> Timecode;
};

/**
 * The frames between the capture and the encoder (ADR 0016 item 9). Bounded: when it is full the
 * new frame is dropped, so the encoder works through what it has in capture order. The oldest
 * frame leaves only once its pixels can be read (a GPU frame's fence has signalled), and no frame
 * overtakes it. Thread-safe.
 */
class OPEN3DVIDEO_API FO3DVideoEncodeQueue
{
public:
	explicit FO3DVideoEncodeQueue(int32 InCapacity);

	/** Queues Item; false, and Item is dropped, when Capacity frames are queued. */
	bool Push(FO3DVideoQueuedFrame&& Item);

	/** Moves the oldest frame to OutItem when IsReadable says its pixels can be read. */
	bool PopReadable(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable, FO3DVideoQueuedFrame& OutItem);

	int32 Num() const;

	/** Drops every queued frame. */
	void Empty();

private:
	const int32 Capacity;
	mutable FCriticalSection Mutex;
	TArray<FO3DVideoQueuedFrame> Items;
};

/** What an FO3DVideoEncodingSink encodes with; fixed for the sink's life. */
struct FO3DVideoEncodingSettings
{
	/** The codec asked for; with PreferredBackend unset the sink falls back to VP8 when the factory has no encoder for it (ChooseCodec). */
	EO3DVideoCodec Codec = EO3DVideoCodec::H264;
	EO3DVideoRateControl RateControl = EO3DVideoRateControl::CBR;
	int64 BitrateBps = 6000000;
	double FrameRate = 30.0;
	/** MoQ: 1 s, the bound on a late join and on recovery after loss (ADR 0016 item 7). */
	double KeyframeIntervalSec = 1.0;
	/** FO3DVideoEncoderConfig::PreferredBackend: unset (Auto) lets the factory pick. */
	TOptional<EO3DVideoEncoderBackend> PreferredBackend;
	/** Set on every access unit; empty: the subject the sender last sent. */
	FString SubjectName;
};

/** Counters of an FO3DVideoEncodingSink. */
struct FO3DVideoEncodingStats
{
	/** Frames dropped before encoding: the queue was full, or no encoder could be created. */
	int64 FramesDropped = 0;
	int64 FramesEncoded = 0;
	/** Access units the transport queued. */
	int64 AccessUnitsSent = 0;
	/** Access units the transport refused (its video budget was full, or it could not carry them). */
	int64 AccessUnitsRefused = 0;
	int64 EncodeErrors = 0;
	/** Keyframes asked of the encoder after the transport dropped video (ADR 0016 item 9). */
	int64 KeyframesRequested = 0;
	/** The backend of the encoder in use; unset while there is none (before the first frame, or no encoder could be created). */
	TOptional<EO3DVideoEncoderBackend> Backend;
};

/**
 * Open3DVideo's encoding sink (ADR 0016 item 8): the IO3DSenderVideoSink the capture feeds when
 * the transport carries encoded video itself (MoQ, IOpen3DSender::CreateEncodedVideoSink).
 *
 * At construction it picks the codec (ChooseCodec: the one asked for, or, when the backend is
 * Auto, VP8 when the factory has no encoder for it) and the frames it takes (FrameStorageFor: CPU
 * frames for LibVpx, which encodes from CPU memory, GPU frames otherwise).
 *
 * SubmitFrame only queues (FO3DVideoEncodeQueue). A worker (FO3DTransportWorker) polls the oldest
 * frame's GPU fence, since FRHIGPUFence::Wait may be called only on the render thread and NVENC
 * does not wait for the copy itself; then it encodes the frame with an encoder from the factory,
 * created on the first frame and again when the size changes, and hands each access unit to the
 * transport's IO3DSenderEncodedVideoSink. When the transport drops video it asks the encoder for a
 * keyframe; when the transport reports NotRunning the sink stops taking frames (HasTargetStopped)
 * and the capture binds a new one.
 *
 * Threading: Start, Stop, OnCaptureStopped: game thread. SubmitFrame: any thread but the game
 * thread, never blocks. GetStats, HasTargetStopped: any thread.
 */
class OPEN3DVIDEO_API FO3DVideoEncodingSink final : public IO3DSenderVideoSink
{
public:
	/** Frames waiting for the encoder, at most; with the one being encoded that is the capture's three in flight. */
	static constexpr int32 QueueCapacity = 2;

	FO3DVideoEncodingSink(TSharedRef<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> InTarget,
		TSharedRef<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> InFactory,
		const FO3DVideoEncodingSettings& InSettings);
	virtual ~FO3DVideoEncodingSink() override;

	FO3DVideoEncodingSink(const FO3DVideoEncodingSink&) = delete;
	FO3DVideoEncodingSink& operator=(const FO3DVideoEncodingSink&) = delete;

	/** Starts the encode worker. False when it could not be started. */
	bool Start();

	/** Stops and joins the worker, drops the queued frames and closes the encoder. Idempotent. */
	void Stop();

	virtual bool SubmitFrame(const FString& StreamLabel, FO3DVideoFrame&& Frame, double CaptureTimeSec, const TOptional<FQualifiedFrameTime>& Timecode) override;
	virtual void OnCaptureStopped() override;
	virtual EO3DVideoFrameStorage GetFrameStorage() const override { return FrameStorage; }

	/** The codec this sink encodes with: the settings' codec, or VP8 when it fell back (ChooseCodec). Any thread. */
	EO3DVideoCodec GetCodec() const { return Codec; }

	/**
	 * The codec to encode with. With PreferredBackend set, Requested: a forced backend never falls
	 * back. In Auto: Requested when Capabilities list it, otherwise VP8 when they list VP8
	 * (software, so the fallback on a machine without a hardware encoder for Requested),
	 * otherwise Requested, for which no encoder will be created.
	 */
	static EO3DVideoCodec ChooseCodec(const TArray<FO3DVideoEncoderCapability>& Capabilities, EO3DVideoCodec Requested,
		const TOptional<EO3DVideoEncoderBackend>& PreferredBackend = {});

	/**
	 * The frames an encoder for EncodedCodec takes: CpuBgra when the backend that will encode is
	 * LibVpx, which encodes from CPU memory (the PreferredBackend when set, otherwise the first
	 * backend Capabilities list for EncodedCodec); GpuTexture otherwise, the input of the hardware
	 * encoders, and when Capabilities do not list EncodedCodec.
	 */
	static EO3DVideoFrameStorage FrameStorageFor(const TArray<FO3DVideoEncoderCapability>& Capabilities, EO3DVideoCodec EncodedCodec,
		const TOptional<EO3DVideoEncoderBackend>& PreferredBackend = {});

	/** True once the transport answered NotRunning: its session ended, and this sink takes no more frames. */
	bool HasTargetStopped() const { return bTargetStopped.load(std::memory_order_acquire); }

	FO3DVideoEncodingStats GetStats() const;

	/**
	 * Whether a frame's pixels can be read now: always for CPU frames; for GPU frames once the
	 * copy's fence has been written and has signalled (the test FRHIGPUTextureReadback::IsReady
	 * makes, RHIGPUReadback.h).
	 */
	static bool IsFrameReadable(const FO3DVideoFrame& Frame);

private:
	friend struct FO3DVideoEncodingSinkTestAccess;

	/**
	 * One pass of the worker: encodes every queued frame IsReadable allows, oldest first. Returns
	 * how long to wait before the next pass, in ms: short while a frame waits for its fence.
	 */
	uint32 ProcessPending(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable);
	void EncodeOne(FO3DVideoQueuedFrame& Item);
	/** An initialized encoder for Width by Height, or false (logged once per size). */
	bool EnsureEncoder(int32 Width, int32 Height);

	const TSharedRef<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> Target;
	const TSharedRef<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory;
	const FO3DVideoEncodingSettings Settings;
	/** What ChooseCodec and FrameStorageFor gave at construction. */
	EO3DVideoCodec Codec = EO3DVideoCodec::H264;
	EO3DVideoFrameStorage FrameStorage = EO3DVideoFrameStorage::GpuTexture;

	FO3DVideoEncodeQueue Queue{ QueueCapacity };
	FO3DTransportWorker Worker;

	// The worker's own state (or the caller of ProcessPending while no worker runs).
	TUniquePtr<IO3DVideoEncoder> Encoder;
	int32 EncoderWidth = 0;
	int32 EncoderHeight = 0;
	/** The size no encoder could be created for; frames of it are dropped without another try. */
	FIntPoint FailedSize = FIntPoint::ZeroValue;
	bool bLoggedEncodeError = false;

	std::atomic<bool> bTargetStopped{ false };
	std::atomic<bool> bAccepting{ true };
	std::atomic<int64> FramesDropped{ 0 };
	std::atomic<int64> FramesEncoded{ 0 };
	std::atomic<int64> AccessUnitsSent{ 0 };
	std::atomic<int64> AccessUnitsRefused{ 0 };
	std::atomic<int64> EncodeErrors{ 0 };
	std::atomic<int64> KeyframesRequested{ 0 };
	/** Encoder's EO3DVideoEncoderBackend, or INDEX_NONE without one; read by GetStats on any thread. */
	std::atomic<int32> ActiveBackend{ INDEX_NONE };
};
