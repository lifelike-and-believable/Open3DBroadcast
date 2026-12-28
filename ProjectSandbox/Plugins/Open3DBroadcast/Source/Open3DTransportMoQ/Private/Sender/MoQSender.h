// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "HAL/ThreadSafeBool.h"
#include "Templates/Atomic.h"
#include "Templates/SharedPointer.h"
#include "Transport/O3DSenderInterface.h"
#include "Transport/O3DConnectionState.h"
#include "Transport/O3DQueuedSenderVideoSink.h"
#include "Transport/O3DSendQueue.h"
#include "Transport/O3DSenderAudioSinkBase.h"
#include "Transport/O3DTransportWorker.h"
#include "Shared/MoQHelpers.h"
#include "Shared/MoQTypes.h"
#include "O3DPerformanceMetrics.h"
#include "O3DRuntimeContext.h"
#include "MoQFfiApi.h"
THIRD_PARTY_INCLUDES_START
#include "moq_ffi.h"
THIRD_PARTY_INCLUDES_END

#include <atomic>

class FMoQSessionWrapper;
class FMoQPublisherHandle;

DECLARE_LOG_CATEGORY_EXTERN(LogO3DMoQSender, Log, All);

/**
 * MoQ Transport Sender Implementation
 *
 * Connects to a MoQ relay as a publisher and sends mocap and audio data.
 * Uses the moq-ffi library for WebTransport/QUIC connectivity.
 *
 * Track Architecture:
 * - Mocap track: "mocap/<session>/<track>" - for motion capture data
 * - Audio track: "audio/<session>/<track>" - for audio data (separate publisher)
 * - Control track: "control/<session>/<track>" - control envelopes (ADR 0011), stream delivery
 * - Video track: "video/<session>/<track>" - one video payload per access unit (ADR 0016 item 5),
 *   stream delivery, announced on every connect like control
 *
 * Shared transport blocks (ADR 0007 item 7, WP-A1 PR 4e): SendSerialized, SendControl and the
 * audio sinks (FO3DQueuedSenderAudioSink, bare audio payloads for the audio track) only enqueue on
 * one FO3DSendQueue; an FO3DTransportWorker publishes each item on its track's publisher.
 *
 * Queue policy: EO3DMocapOverflow::RefuseNewest with queue_bytes as the frame byte limit, as
 * before. The worker drops an item whose publisher is not ready (not connected, or the track not
 * announced yet), oldest first, so the queue holds no stale backlog across a reconnect; the queue
 * fills only when the worker itself falls behind the relay. When the uplink is too slow, moq-ffi
 * refuses the payload (EMoQErrorCode::Backlogged): mocap and audio are dropped, video is dropped to
 * the next keyframe, and control is held and tried again. Audio (1 MiB), control (1,024
 * envelopes) and video (16 MiB) have budgets of their own. Video arrives already encoded, through
 * the FO3DQueuedSenderVideoSink CreateEncodedVideoSink hands out (Open3DVideo encodes).
 *
 * Reconnect: driven on the game thread from Tick() and the session's state callbacks (which the
 * session wrapper marshals to the game thread), with MoQHelpers::ComputeBackoffDelaySeconds and a
 * connect timeout. moq-ffi does not reconnect by itself (every attempt is a fresh client), so this
 * is the only reconnect loop.
 *
 * Threading:
 * - Initialize(), Start(), Stop(), Tick(), CreateAudioSink() must be called from game thread
 * - Send(), SendSerialized(), SendControl() may be called from any thread
 * - Audio SubmitPcm() may be called from the audio capture thread
 * - The worker thread publishes (moq_publish_data)
 */
class FO3DMoQSender : public IOpen3DSender
{
public:
	/** Uses the production moq-ffi table and the platform clock. */
	FO3DMoQSender();
	/**
	 * Uses the given moq-ffi table (tests pass a fake, ADR 0006 F2), a clock in seconds for
	 * reconnect and timeout decisions (null = FPlatformTime::Seconds) and a backoff jitter seed.
	 */
	FO3DMoQSender(FMoQFfiApiRef InApi, TFunction<double()> InClock, uint64 InJitterSeed);
	virtual ~FO3DMoQSender();

	FO3DMoQSender(const FO3DMoQSender&) = delete;
	FO3DMoQSender& operator=(const FO3DMoQSender&) = delete;

	/** Encoded audio frames that may wait for the worker (refused beyond it), as before WP-A1 PR 4e. */
	static constexpr int64 AudioQueueBytes = 1024 * 1024;

	/** Video payloads that may wait for the worker: room for a few 1080p keyframes (ADR 0016 item 9). */
	static constexpr int64 VideoQueueBytes = 16 * 1024 * 1024;

	// IOpen3DSender interface
	virtual FO3DTransportResult Initialize(const FO3DTransportConfig& Config) override;
	virtual FO3DTransportResult Start() override;
	virtual void Stop() override;
	virtual EO3DSendResult SendSerialized(FO3DSendPayload&& Payload) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual FO3DTransportStats GetStats() const override;
	virtual FO3DTransportCapabilities GetCapabilities() const override { return MoQHelpers::GetCapabilities(FO3DTransportConfig()); }
	/**
	 * Connecting until the relay session is up, Connected while it is, Reconnecting after it
	 * dropped. Session changes arrive on the game thread (the session wrapper marshals them).
	 */
	virtual EO3DConnectionState GetConnectionState() const override { return ConnectionState.Get(); }
	virtual void SetStateChangedCallback(FO3DConnectionStateCallback Callback) override { ConnectionState.SetCallback(MoveTemp(Callback)); }
	virtual TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> CreateAudioSink(const FO3DTransportAudioConfig& AudioConfig) override;
	virtual EO3DSendResult SendControl(const uint8* Envelope, int32 Len) override;
	virtual TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> CreateEncodedVideoSink() override;

	/**
	 * Test hook: while paused the worker publishes nothing, so the queue policy can be observed.
	 * Pausing returns once the worker has seen the flag (HANDOFF pitfall 15).
	 */
	void SetWorkerPausedForTesting(bool bPaused);

private:
	/** The MoQ track an item is published on. */
	enum class ETrack : uint8
	{
		Mocap,
		Audio,
		/** Control envelopes (ADR 0011): never counted as frames or dropped frames. */
		Control,
		/** Video payloads (ADR 0016 item 5): not frames either. */
		Video,
	};

	struct FMoQSenderOptions
	{
		FString RelayUrl;
		/** relay_token secret (FO3DTransportConfig::Secrets); never logged. */
		FString RelayToken;
		/** RelayUrl with RelayToken appended (MoQHelpers::BuildConnectUrl); never logged. */
		FString ConnectUrl;
		FString MocapNamespace;      // e.g., "mocap/session1"
		FString AudioNamespace;      // e.g., "audio/session1"
		FString ControlNamespace;    // e.g., "control/session1"
		FString VideoNamespace;      // e.g., "video/session1"
		FString TrackName;           // e.g., "character1"
		MoqDeliveryMode DeliveryMode = MOQ_DELIVERY_STREAM;
		uint64 MaxQueueBytes = 8ull * 1024ull * 1024ull;
		/** Abandon a connect attempt that has not completed after this long (TRF-11). */
		double ConnectTimeoutSeconds = 15.0;
	};

	static ETrack TrackOf(EO3DSendItemKind Kind);

	bool ParseOptions(const FO3DTransportConfig& Config, FString& OutError);
	bool AttemptConnect();
	void HandleConnectionStateChanged(MoqConnectionState NewState);
	/** Game thread: gives up on an in-flight connect that exceeded ConnectTimeoutSeconds. */
	void HandleConnectTimeout(double Now);
	/** Game thread: schedules the next connect attempt using capped, jittered backoff. */
	void ScheduleReconnect(double Now);
	double NowSeconds() const;
	/** Snapshot of a publisher handle; any thread (TRF-9). */
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> GetPublisher(ETrack Track) const;
	bool IsPublisherReady(ETrack Track) const;
	bool EnsurePublisher();
	bool EnsureAudioPublisher();
	bool EnsureControlPublisher();
	bool EnsureVideoPublisher();
	void DestroyPublisher();
	void DestroyAudioPublisher();
	void DestroyControlPublisher();
	void DestroyVideoPublisher();
	/** Every track's publisher. Game thread. */
	void DestroyAllPublishers();
	bool EnsureTrackPublisher(ETrack Track);
	void DestroyTrackPublisher(ETrack Track);
	const FString& NamespaceOf(ETrack Track) const;
	/** Audio is published only once a sink was handed out; mocap, control and video always. Game thread. */
	bool IsTrackWanted(ETrack Track) const;
	/**
	 * Game thread, while connected: drops a publisher whose namespace the relay refused or ended
	 * (flagged by the worker), has its namespace announced again, and creates missing publishers,
	 * each track with its own backoff. Never touches the session itself.
	 */
	void RecoverPublishers(double Now);
	/** Game thread: counts a failure for Track and sets its next attempt with the reconnect backoff. */
	void SchedulePublisherRetry(ETrack Track, double Now);
	void ResetPublisherRecovery();
	EO3DSendResult EnqueueFrame(TArray<uint8>&& Bytes, FString SubjectName, double CaptureTimestampSec, bool bFullSync);
	/** Reports a lost session: Reconnecting when it had been connected (game thread). */
	void ReportSessionLost(const FString& Reason);
	/** Empties the queue (worker not running); frames discarded count as dropped, as before. */
	void DrainQueue();
	/** Worker thread. */
	uint32 RunWorkerIteration();
	/** Worker thread. Ok when published; NotConnected without a publisher. */
	EMoQErrorCode PublishItem(const FO3DSendItem& Item);
	/** Worker thread. Publishes held control envelopes, oldest first, until one is refused again. */
	void RetryHeldControl();
	void ResetStats();

	FString ResolveAudioSubjectFallback() const;

	FMoQSenderOptions Options;
	FMoQFfiApiRef Api;
	TFunction<double()> Clock;
	uint64 JitterSeed = 0;
	TSharedPtr<FMoQSessionWrapper, ESPMode::ThreadSafe> Session;
	/**
	 * TRF-9: written on the game thread, read by the worker. Both sides go through
	 * PublisherMutex, and the worker publishes on a snapshot, never on the member itself.
	 */
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> MocapPublisherHandle;
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> AudioPublisherHandle;
	/** Control track (ADR 0011); created on every connect, so receivers can subscribe before the first cue. */
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> ControlPublisherHandle;
	/** Video track (ADR 0016 item 5); created on every connect, as control, so receivers can subscribe before the first keyframe. */
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> VideoPublisherHandle;
	mutable FCriticalSection PublisherMutex;
	FDelegateHandle ConnectionDelegateHandle;

	/**
	 * Recovery of one track's publisher. moq_announce_namespace does not wait for the relay, so a
	 * refusal (a subscribe-only relay token, for example) shows only when the publisher is created
	 * or, later, when it publishes (moq_ffi.h, moq_announce_namespace and moq_publish_data).
	 */
	struct FPublisherRecovery
	{
		/** Set by the worker when the relay refused a publish; consumed by Tick. */
		std::atomic<bool> bRefused{ false };
		/** Set by the worker when a publish succeeded; lets Tick forget earlier failures. */
		std::atomic<bool> bPublished{ false };
		/** Game thread only, as the rest. */
		int32 ConsecutiveFailures = 0;
		double NextAttemptTimeSeconds = 0.0;
		double LastRefusalLogTimeSeconds = 0.0;
		bool bRefusalLogged = false;
	};
	static constexpr int32 NumTracks = 4;
	FPublisherRecovery PublisherRecovery[NumTracks];
	/** The relay's reason for the refusal the worker flagged, per track; guarded by RefusalMutex. */
	FString RefusalReasons[NumTracks];
	FCriticalSection RefusalMutex;

	const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue;
	/** WP-S5 publish state shared with the audio sinks (never the sender itself). */
	const TSharedRef<FO3DAudioPublishState, ESPMode::ThreadSafe> PublishState;
	FO3DTransportWorker Worker;
	std::atomic<bool> bWorkerPausedForTesting{ false };
	/**
	 * Worker thread only. Control envelopes the uplink could not take yet, oldest first: SendControl
	 * accepted them, and an event is sent once on a reliable transport (ADR 0011). At most what was
	 * queued, because SendControl refuses new ones while bControlHeld is set.
	 */
	TArray<FO3DSendItem> HeldControl;
	std::atomic<bool> bControlHeld{ false };
	/** Worker thread only. A video access unit was not sent: the queued ones after it are of no use until a keyframe. */
	bool bVideoAwaitingKeyframe = false;
	/** Worker iterations that saw bWorkerPausedForTesting; SetWorkerPausedForTesting waits on it. */
	std::atomic<int64> PausedIterations{ 0 };

	std::atomic<int64> FramesSent{ 0 };
	std::atomic<int64> BytesSent{ 0 };
	/** Frames refused by the queue, dropped by the worker (publisher not ready), failed, or drained by Stop. */
	std::atomic<int64> DroppedFrames{ 0 };
	std::atomic<int64> SendErrors{ 0 };

	struct FLatencyStats
	{
		double TotalLatencyMs = 0.0;
		double MaxLatencyMs = 0.0;
		int64 Samples = 0;
	};
	/** Written by the worker, read by GetStats. */
	FLatencyStats LatencyStats;
	mutable FCriticalSection LatencyMutex;

	FThreadSafeBool bInitialized = false;
	FThreadSafeBool bRunning = false;

	TAtomic<MoqConnectionState> CachedState;
	FThreadSafeBool bConnectInFlight = false;
	/**
	 * Failed connects in a row, for the backoff. A session that ends sooner than
	 * MoQHelpers::kMinStableSessionSeconds after connecting counts as one; a longer one resets it.
	 */
	int32 ConsecutiveFailures = 0;
	/** When the current session reported CONNECTED (NowSeconds). Game thread only. */
	double SessionConnectedTimeSeconds = 0.0;
	double LastConnectAttemptTimeSeconds = 0.0;
	/** Earliest time (NowSeconds) for the next connect attempt; game thread only. */
	double NextConnectAttemptTimeSeconds = 0.0;

	/** Publisher-creation failures (game thread) and mocap/audio publish failures (worker). */
	std::atomic<double> LastErrorLogTimeSeconds{ 0.0 };
	/** Control has its own throttle, so its failures never hide a mocap warning. */
	std::atomic<double> LastControlErrorLogTimeSeconds{ 0.0 };
	/** Written by any thread that calls SendSerialized. */
	std::atomic<double> LastDropLogTimeSeconds{ 0.0 };
	/** The datagram size refusal is logged once per Initialize (worker). */
	std::atomic<bool> bDatagramRefusalLogged{ false };

	FO3DTransportConfig ActiveConfig;

	FO3DTransportAudioConfig ActiveAudioConfig;
	/** This session's source GUID, in audio and video payloads alike. */
	FGuid SourceGuid;
	/** Set once an audio sink has been handed out; creates the audio publisher on connect. Game thread only. */
	bool bAudioRequested = false;

	/**
	 * The runtime context from the config (ADR 0012 item 3), and this transport's counters in
	 * it, resolved in Initialize (SHR-3, SHR-17): no lock or lookup per frame. The default
	 * context until then.
	 */
	FO3DRuntimeContextRef Context;
	FO3DTransportMetricsRef TransportMetrics;
	/** Sender metrics: the config's handle, or this transport's own (ADR 0012 item 4). */
	FO3DSenderMetricsHandleRef SenderMetrics;

	/** ADR 0007 item 3. */
	FO3DConnectionStateTracker ConnectionState;
};
