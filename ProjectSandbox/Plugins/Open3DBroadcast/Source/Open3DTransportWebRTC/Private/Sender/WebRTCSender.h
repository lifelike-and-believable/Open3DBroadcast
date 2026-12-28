// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "Transport/O3DSenderInterface.h"
#include "O3DLogThrottle.h"
#include "Transport/O3DConnectionState.h"
#include "Transport/O3DSendQueue.h"
#include "Transport/O3DTransportTypes.h"
#include "Transport/O3DTransportWorker.h"
#include "O3DLifetimeGate.h"
#include "O3DPerformanceMetrics.h"
#include "O3DRuntimeContext.h"
#include "HAL/CriticalSection.h"
#include "Templates/Atomic.h"
#include <atomic>

// Include LiveKit FFI for callback types
THIRD_PARTY_INCLUDES_START
#include "livekit_ffi.h"
THIRD_PARTY_INCLUDES_END

// Per-instance LiveKit function table (ADR 0006 F2)
#include "../Shared/LiveKitFfiApi.h"

// Video (WR-5)
#include "../Shared/WebRTCHostVideoCodecs.h"
#include "../Shared/WebRTCVideo.h"

// Token management
#include "../Shared/WebRTCTokenManager.h"
#include "../Shared/WebRTCUtils.h"

DECLARE_LOG_CATEGORY_EXTERN(LogO3DWebRTCSender, Log, All);

// Note: LiveKit FFI handles Opus encoding internally.
// We only need to provide PCM16 audio via lk_audio_track_publish_pcm_i16().

/**
 * State shared between FO3DWebRTCSender, its audio sinks and the LiveKit connection callback
 * (ADR 0007 addendum, WP-S5: TRF-1). Never holds a sender pointer.
 *
 * - Audio sinks and AudioTrackWorker enter Gate before touching ClientHandle or AudioTracks. Stop()
 *   closes the gate (waiting for any call in flight) before it destroys tracks and the client.
 * - ClientHandle is written by the game thread only while the gate is closed.
 * - The connection callback receives an opaque token that resolves to this object, so it can
 *   never reach a destroyed sender. Its destructor does no FFI work.
 */
struct FWebRTCSenderLink
{
    explicit FWebRTCSenderLink(const FLkFfiApi& InFfi)
        : Ffi(InFfi)
    {
    }

    /** Copy of the owning sender's function table (immutable). */
    const FLkFfiApi Ffi;

    TSharedRef<FO3DLifetimeGate, ESPMode::ThreadSafe> Gate = MakeShared<FO3DLifetimeGate, ESPMode::ThreadSafe>();
    LkClientHandle* ClientHandle = nullptr;

    /** One label's audio track, in the format its sink last sent. */
    struct FAudioTrack
    {
        /** Null until AudioTrackWorker has published the track; its audio is dropped until then. */
        LkAudioTrackHandle* Handle = nullptr;
        int32 NumChannels = 0;
        int32 SampleRate = 0;
        /** FPlatformTime::Seconds() before which the worker does not try again, after LiveKit refused the track. */
        double RetryTime = 0.0;
    };

    /**
     * Per-subject audio tracks (labeled audio publishing), keyed by StreamLabel. A sink adds the
     * entry and publishes to its handle, both under AudioTracksMutex; AudioTrackWorker creates and
     * destroys the LiveKit tracks outside it, because either can wait for the server.
     */
    FCriticalSection AudioTracksMutex;
    TMap<FString, FAudioTrack> AudioTracks;
    /**
     * Tracks no sink can reach any more: their format changed, or they belonged to a room the
     * sender closed to reconnect (ADR 0015). AudioTrackWorker or Stop destroys them. Guarded by
     * AudioTracksMutex.
     */
    TArray<LkAudioTrackHandle*> RetiredAudioTracks;
    /** Counts the rooms the sender closed, so a track created in an earlier one is not used. Guarded by AudioTracksMutex. */
    uint32 AudioRoomGeneration = 0;
    /**
     * Runs FO3DWebRTCSender's audio track body. lk_audio_track_create waits for the server (up to
     * 10 s, backend_livekit.rs), and the sinks run on the audio render thread, so they never call
     * it. Here, not in the sender, for the reason VideoWorker is.
     */
    FO3DTransportWorker AudioTrackWorker;

    TAtomic<bool> bConnected{ false };

    /**
     * Latest LkConnectionState from the connection callback, -1 before the first one. The
     * sender's Tick turns it into connection-state changes (ADR 0007 item 3), so the callback
     * never reaches the sender or the state callback.
     */
    std::atomic<int32> LkState{ -1 };
    /** reason_code of that callback. */
    std::atomic<int32> LkReasonCode{ 0 };

    /**
     * The sender's transport counters, for the connection callback (ADR 0012 item 3). Set by
     * Initialize before it registers the callback, and not changed while one can run.
     */
    TSharedPtr<FO3DTransportMetrics, ESPMode::ThreadSafe> TransportMetrics;

    /**
     * IOpen3DSender::SetPeerJoinedCallback's callback (ADR 0005 (vi)), called by the participant
     * callback for each remote participant livekit_ffi reports as joined. It only sets the
     * pipeline's flag, so it never calls back into LiveKit from an FFI thread.
     */
    FCriticalSection PeerJoinedLock;
    FO3DPeerJoinedCallback PeerJoined;

    /** One frame from a video sink, waiting for the video worker. */
    struct FPendingVideoFrame
    {
        FString StreamLabel;
        FO3DVideoFrame Frame;
        double CaptureTimeSec = 0.0;
    };

    /**
     * Video (WR-5, ADR 0017 item 3). Video sinks put frames here and wake VideoWorker, which
     * captures them into LiveKit video tracks; a sink never calls LiveKit. DropOldest: at
     * VideoQueueCapacity frames, a new frame pushes out the oldest waiting one, as livekit_ffi's own
     * hand-off replaces a waiting frame (livekit_ffi.h, lk_video_track_capture_i420).
     */
    static constexpr int32 VideoQueueCapacity = 4;
    FCriticalSection VideoQueueMutex;
    TArray<FPendingVideoFrame> VideoQueue;
    /**
     * Runs FO3DWebRTCSender's video body. Here, not in the sender, so a sink that outlives the
     * sender can still wake it safely; the sender starts and stops it.
     */
    FO3DTransportWorker VideoWorker;
    /** Set by Start once VideoWorker runs, cleared by Stop before it stops: sinks accept frames only while set. */
    std::atomic<bool> bVideoAccepting{ false };
    /** The track codec has a host encoder (Path B), so a GPU texture frame can be sent. */
    std::atomic<bool> bVideoNativeFrames{ false };
    /** Frames sinks accepted, frames LiveKit took, and accepted or refused frames that were not sent. */
    std::atomic<int64> VideoFramesSubmitted{ 0 };
    std::atomic<int64> VideoFramesCaptured{ 0 };
    std::atomic<int64> VideoFramesDropped{ 0 };
};

/** Video counters of one sender (WR-5); IOpen3DSender's stats count mocap only. */
struct FWebRTCVideoSendStats
{
    int64 Submitted = 0;
    int64 Captured = 0;
    int64 Dropped = 0;
};

/**
 * WebRTC transport sender implementation using LiveKit FFI.
 * Adapts the LiveKit FFI C ABI to the IOpen3DSender interface.
 *
 * Mocap (WR-2, ADR 0007 addendum WR-2): SendSerialized only enqueues on an FO3DSendQueue; an
 * FO3DTransportWorker hands each frame to lk_send_data_ex, which blocks for up to LiveKit's send
 * timeout (1000 ms by default), so a slow send never stalls the pose pipeline (ADR 0008).
 * - Queue policy: EO3DMocapOverflow::DropOldest with FrameQueueSoftCap frames: while the worker
 *   is behind, the oldest frames are discarded and the newest sent; callers are refused
 *   (DroppedBackpressure) only at twice the cap. A full sync is never discarded.
 * - Reliability per frame: a full sync is always LkReliable; other frames are LkLossy only with
 *   webrtc.prefer_lossy (the default stays reliable, open question W5 of ADR 0017).
 * - A frame the worker could not send (not connected, LiveKit refused it, or the outcome is
 *   unknown after 203/205) is counted as dropped and reported through
 *   SetFramesDroppedCallback, so the pipeline sends a full sync next (WP-R1, livekit_ffi.h data
 *   delivery contract). So is LiveKit connecting again after it had been connected, because data
 *   in flight across a reconnect may be lost.
 *
 * Threading rule (WP-S7, TRF-15):
 * - Initialize, Start, Stop, Tick and CreateAudioSink are called on the game thread (the
 *   transport controller's thread). Connection and token state (bConnectRequested,
 *   bConnectIssued, token generations, retry times) is touched only there.
 * - SendSerialized may be called from any thread and never calls LiveKit. It reads only
 *   bRunning and Link->bConnected (atomics) and enqueues.
 * - The worker thread enters Link->Gate for each lk_send_data_ex, as SendControl and the audio
 *   sinks do, so Stop() cannot destroy the client during a send. Stop() closes the gate (waiting
 *   for a send in flight), then joins the worker, then empties the queue.
 * - SendControl may be called from any thread. Like the audio sinks it enters Link->Gate, so
 *   Stop() cannot destroy the client during the send, and it touches no frame counter.
 * - LiveKit callbacks run on FFI threads and touch only the shared Link (atomics, and the
 *   peer-joined callback under its lock). They never call lk_* functions, which livekit_ffi 0.4
 *   refuses from its callback threads (codes 206 and 403).
 * - Token fetch results never write sender members: FO3DTokenManager stores them under its own
 *   lock and Tick() reads them (TRF-3).
 *
 * The LiveKit C API is reached only through the FLkFfiApi table passed at construction, so
 * tests can run the sender against a fake without a LiveKit server (ADR 0006 F2).
 */
class FO3DWebRTCSender : public IOpen3DSender
{
public:
    /** Production constructor: uses the table linked from livekit_ffi.dll. */
    FO3DWebRTCSender();

    /**
     * Constructs a sender that calls LiveKit through InFfi, and fetches tokens with fetchers
     * from InTokenFetcherFactory (null uses the HTTP fetcher). InClock replaces
     * FPlatformTime::Seconds() for the reconnect timing, so tests need no sleeps.
     * InHostVideoCodecs are registered before connecting (WR-5); null registers none, so a test's
     * fake never reaches the process's instance, which the production constructor uses. Used by tests.
     */
    explicit FO3DWebRTCSender(const FLkFfiApi& InFfi, FO3DTokenFetcherFactory InTokenFetcherFactory = nullptr, TFunction<double()> InClock = nullptr,
        FWebRTCHostVideoCodecsPtr InHostVideoCodecs = nullptr);

    virtual ~FO3DWebRTCSender() override;

    FO3DWebRTCSender(const FO3DWebRTCSender&) = delete;
    FO3DWebRTCSender& operator=(const FO3DWebRTCSender&) = delete;

    // IOpen3DSender interface
    virtual FO3DTransportResult Initialize(const FO3DTransportConfig& Config) override;
    virtual FO3DTransportResult Start() override;
    virtual void Stop() override;
    /**
     * Enqueues the frame for the worker and returns at once; never calls LiveKit. NotRunning
     * before Start or after Stop, NotConnected while LiveKit is not connected (both counted as
     * dropped frames, as before), Invalid for an empty payload, TooLarge above
     * WebRTCUtils::ReliableMaxDataBytes, DroppedBackpressure when the queue is at its hard cap.
     * What happens to a Queued frame later is reported through the stats and
     * SetFramesDroppedCallback (see the class comment).
     */
    virtual EO3DSendResult SendSerialized(FO3DSendPayload&& Payload) override;
    virtual void Tick(float DeltaSeconds) override;
    virtual FO3DTransportStats GetStats() const override;
    /**
     * WebRTCUtils::GetCapabilities for the initialized config: Unreliable with webrtc.prefer_lossy,
     * which turns on lk_set_lossy_unreliable; bPeerJoinSignal from the participant callback.
     */
    virtual FO3DTransportCapabilities GetCapabilities() const override;
    /**
     * Connecting until LiveKit connects, Connected, Reconnecting while LiveKit reconnects and while
     * the sender retries, with backoff, after LiveKit gave up or a connect failed (ADR 0015).
     * LiveKit reports on its own threads; Tick (game thread) applies the change, so callbacks run
     * on the game thread.
     */
    virtual EO3DConnectionState GetConnectionState() const override { return ConnectionState.Get(); }
    virtual void SetStateChangedCallback(FO3DConnectionStateCallback Callback) override { ConnectionState.SetCallback(MoveTemp(Callback)); }
    virtual TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> CreateAudioSink(const FO3DTransportAudioConfig& AudioConfig) override;
    /**
     * Video (WR-5, ADR 0017): a sink whose SubmitFrame only queues the frame (DropOldest) for the
     * video worker, which publishes one LiveKit video track per stream label. Null without
     * livekit_ffi video (FLkFfiApi::HasVideo) or before Initialize. Game thread.
     * - Path B: the track's codec has a host encoder (FWebRTCHostVideoCodecs): frames go to
     *   lk_video_track_capture_native, GPU textures included.
     * - Path A: libwebrtc encodes in software (VP8, VP9, AV1): frames must be CpuBgra and go to
     *   lk_video_track_capture_bgra; a GpuTexture frame is refused.
     * The codec is webrtc.video_codec (WebRTCVideo::CodecOptionKey), resolved in Start; H.264
     * without a host encoder, or a codec LiveKit refuses (602), falls back to VP8 with a warning.
     * Simulcast is off.
     */
    virtual TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> CreateVideoSink() override;
    /** ADR 0005 (vi): called from LiveKit's thread for each remote participant that joins, see FWebRTCSenderLink::PeerJoined. */
    virtual void SetPeerJoinedCallback(FO3DPeerJoinedCallback Callback) override;
    /** WP-R1: called on the worker for a queued frame it did not send, and on the game thread (Tick) after LiveKit reconnects. */
    virtual void SetFramesDroppedCallback(FO3DFramesDroppedCallback Callback) override;

    /**
     * Control channel (docs/adr/0011-control-channel.md, CTL-6). Sends one control envelope on
     * the reliable, ordered data channel labelled `__o3d.ctl` (WebRTCUtils::ControlDataLabelUtf8).
     * NotRunning before Start or after Stop, Invalid for bytes that are not exactly one
     * well-formed control envelope within the 1,100-byte budget, NotConnected while
     * LiveKit is not connected (or reconnects), DroppedBackpressure when LiveKit refuses it; the
     * control publisher retries. Never counted as a frame, a sent byte or a dropped frame.
     */
    virtual EO3DSendResult SendControl(const uint8* Envelope, int32 Len) override;

    /**
     * Frames that may wait for the worker before the oldest are discarded (the soft cap; callers
     * are refused at twice it). Room for a few subjects' frames of one tick without discarding in
     * normal operation, and about a quarter of a second of one subject at 60 Hz.
     */
    static constexpr int32 FrameQueueSoftCap = 16;

    /**
     * Test hook: waits until the worker has handled every queued frame (sent or dropped) and is
     * not inside lk_send_data_ex. False after TimeoutSeconds.
     */
    bool WaitForWorkerIdleForTesting(double TimeoutSeconds = 5.0) const;

    /** Test hook: waits until every label that sent audio has its track and no retired track is left. False after TimeoutSeconds. */
    bool WaitForAudioTracksForTesting(double TimeoutSeconds = 5.0) const;

    /** Test hook: waits until no video frame is queued and the video worker is between frames. */
    bool WaitForVideoIdleForTesting(double TimeoutSeconds = 5.0) const;

    FWebRTCVideoSendStats GetVideoStats() const;

    /** The codec new video tracks use; set by Start (WR-5). */
    EO3DVideoCodec GetVideoCodecForTesting() const { return static_cast<EO3DVideoCodec>(VideoCodec.load()); }

    /**
     * Test hook, before Start: the video worker asks Predicate instead of FO3DVideoFrame::IsReadable
     * whether a queued frame's copy is done (tests run under NullRHI, which has no real fences).
     * Called on the video worker.
     */
    void SetVideoFrameReadableForTesting(TFunction<bool(const FO3DVideoFrame&)> Predicate) { VideoFrameReadableForTesting = MoveTemp(Predicate); }

private:
    /** Immutable after construction. */
    const FLkFfiApi Ffi;
    FO3DTokenFetcherFactory TokenFetcherFactory;
    TFunction<double()> Clock;
    /** FPlatformTime::Seconds(), or the test's clock. */
    double Now() const { return Clock ? Clock() : FPlatformTime::Seconds(); }

    /** Host video codecs registered before connecting (WR-5); null for none. */
    const FWebRTCHostVideoCodecsPtr HostVideoCodecs;

    // Configuration
    FO3DTransportConfig ActiveConfig;
    FO3DTransportAudioConfig ActiveAudioConfig;
    FString RoomUrl;
    bool bPreferLossyData = false;

    // LiveKit FFI client handle (opaque)
    LkClientHandle* ClientHandle = nullptr;

    // WP-S5: audio tracks and connection flag live in Link, which audio sinks and the
    // connection callback share instead of referencing this sender.
    TSharedRef<FWebRTCSenderLink, ESPMode::ThreadSafe> Link;
    /** Opaque user data for lk_set_connection_callback; resolves to Link until the destructor. */
    void* LinkToken = nullptr;

    /**
     * The runtime context from the config (ADR 0012 item 3), and this transport's counters in
     * it, resolved in Initialize (SHR-3, SHR-17): no lock or lookup per frame. The default
     * context until then.
     */
    FO3DRuntimeContextRef Context;
    FO3DTransportMetricsRef TransportMetrics;
    /** Sender metrics: the config's handle, or this transport's own (ADR 0012 item 4). */
    FO3DSenderMetricsHandleRef SenderMetrics;
    // WP-R3 (TR-6): hot-path log site, per instance.
    FO3DLogThrottle WebRTCTooLargeLog;

    // State
    mutable FCriticalSection StateMutex;
    TAtomic<bool> bInitialized{ false };

    // Stats
    mutable FCriticalSection StatsMutex;
    FO3DTransportStats Stats;

    // Mocap send queue and its worker (WR-2).
    const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue;
    FO3DTransportWorker Worker;
    /** Set by the worker around each dequeue and send; WaitForWorkerIdleForTesting reads it. */
    std::atomic<bool> bWorkerBusy{ false };
    /** Any thread: rate limit of the queue-full warning. */
    std::atomic<double> LastBackpressureLogTime{ 0.0 };
    FCriticalSection FramesDroppedLock;
    FO3DFramesDroppedCallback FramesDroppedCallback;

    /** Worker thread. */
    uint32 RunWorkerIteration();
    /** Worker thread: one lk_send_data_ex inside Link->Gate. */
    void SendQueuedFrame(const FO3DSendItem& Item);
    /** Counts Count accepted frames as dropped and asks the pipeline for a full sync. */
    void RecordAcceptedFramesDropped(int32 Count);
    void NotifyFramesDropped();
    /** Empties the queue while the worker is not running; frames discarded count as dropped. */
    void DrainQueue();
    /**
     * The send result for a failed lk_send_data_ex (livekit_ffi.h error codes): 204 NotConnected,
     * anything else DroppedBackpressure. Logs 206 (a send from an FFI callback thread, a bug here)
     * once per sender. Any thread (SendControl and the worker).
     */
    EO3DSendResult MapSendFailure(int32 Code);
    std::atomic<bool> bLoggedSendFromCallback{ false };

    /** Set by a successful Start, cleared by Stop. Any thread. */
    std::atomic<bool> bRunning{ false };
    /** webrtc.prefer_lossy of the initialized config, for GetCapabilities on any thread. */
    std::atomic<bool> bLossyCapabilities{ false };
    /** ADR 0007 item 3. Changed on the game thread (Start, Stop, Tick). */
    FO3DConnectionStateTracker ConnectionState;
    /** Game thread: the Link->LkState value last applied, and whether LiveKit connected in this session. */
    int32 AppliedLkState = -1;
    bool bEverConnected = false;
    /** Game thread (Tick): applies Link->LkState to ConnectionState. */
    void UpdateConnectionState();

    /** Control has its own log throttle, so its failures never hide a mocap message. Any thread. */
    std::atomic<double> LastControlErrorLogTime{ 0.0 };
    void RecordDroppedFrame();

    // Video (WR-5).
    /** webrtc.video_codec of the initialized config. */
    WebRTCVideo::ECodecChoice VideoCodecChoice = WebRTCVideo::ECodecChoice::Auto;
    /** EO3DVideoCodec new tracks use. Start sets it; the video worker falls back to VP8 after a 602. */
    std::atomic<uint8> VideoCodec{ static_cast<uint8>(EO3DVideoCodec::VP8) };
    /** One published video track per stream label. Video worker only; Stop, once the worker is joined. */
    struct FVideoTrack
    {
        LkVideoTrackHandle* Handle = nullptr;
        int32 Width = 0;
        int32 Height = 0;
        bool bNative = false;
    };
    TMap<FString, FVideoTrack> VideoTracks;
    /** Video worker: no new track for a label before this time after a failed lk_video_track_create. */
    TMap<FString, double> VideoTrackRetryTime;
    /** Audio track worker: destroys retired tracks, then creates one track a sink is waiting for. Returns the wait in ms. */
    uint32 RunAudioTrackIteration();
    /** Set by the audio track worker around each iteration; WaitForAudioTracksForTesting reads it. */
    std::atomic<bool> bAudioTrackWorkerBusy{ false };

    /** Set by the video worker around each frame; WaitForVideoIdleForTesting reads it. */
    std::atomic<bool> bVideoWorkerBusy{ false };
    FO3DLogThrottle WebRTCVideoTrackLog;
    /** Used by the audio track worker only. */
    FO3DLogThrottle WebRTCAudioTrackLog;
    /** Game thread (Start): picks VideoCodec from VideoCodecChoice and the registered host encoders. */
    void ResolveVideoCodec();
    /** Set before Start by SetVideoFrameReadableForTesting; unset in production. */
    TFunction<bool(const FO3DVideoFrame&)> VideoFrameReadableForTesting;
    /**
     * Video worker thread: captures the oldest queued frame once IsReadable allows it, oldest
     * first. Returns how long to wait before the next pass, in ms: short while a frame waits for
     * its fence.
     */
    uint32 RunVideoIteration(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable);
    void CaptureVideoFrame(FWebRTCSenderLink::FPendingVideoFrame&& Pending);
    /** Video worker, inside Link->Gate: the label's track at this size, created if needed; null when none could be. */
    FVideoTrack* FindOrCreateVideoTrack(const FString& StreamLabel, int32 Width, int32 Height);
    /** Video worker inside the gate, or the game thread after the worker stopped. */
    void DestroyVideoTrack(const FString& StreamLabel);
    /** Game thread (Stop): the video queue's frames count as dropped. */
    void DrainVideoQueue();

    // Connection and token state (game thread only, TRF-3/TRF-15/TRF-23).
    TUniquePtr<FO3DTokenManager> TokenManager;
    /** Start() was called and Stop() was not. */
    bool bConnectRequested = false;
    /** lk_connect_with_role_async succeeded for this session. */
    bool bConnectIssued = false;
    /** Token generation last handed to LiveKit (connect or lk_refresh_token). */
    uint64 AppliedTokenGeneration = 0;
    /** Token generation last observed; a new one clears the fetch retry delay. */
    uint64 ObservedTokenGeneration = 0;
    double TokenFetchStartTime = 0.0;
    double NextTokenFetchTime = 0.0;
    static constexpr double TokenFetchTimeoutSec = 30.0;
    static constexpr double TokenFetchRetryIntervalSec = 5.0;
    /** ADR 0015: delay before reconnecting after LiveKit gave up or a connect failed; reset when it connects. */
    FO3DReconnectPolicy ReconnectPolicy{ WebRTCUtils::MakeReconnectPolicySettings() };
    /**
     * livekit_ffi still holds the room: from Connected until lk_disconnect, also after the SDK gave
     * up (Disconnected). A connect returns 104 "already connected" while it does.
     */
    bool bRoomHeld = false;

    // Helper methods
    FO3DTransportResult ParseConfig(const FO3DTransportConfig& Config);
    /** Drives token fetch, connect and token refresh. Game thread. Returns false if a connect call failed. */
    bool UpdateConnection();
    void MaybeFetchToken(double NowSeconds);
    /** Game thread: lk_disconnect on a room livekit_ffi still holds, and retires its audio tracks (ADR 0015). */
    void CloseHeldRoom();
    bool TryConnect(const FString& InToken, uint64 TokenGeneration, double NowSeconds);
    void ApplyRefreshedToken(const FString& InToken, uint64 TokenGeneration);

    // LiveKit FFI callbacks (static)
    static void OnConnectionState(void* user, LkConnectionState state, int32_t reason_code, const char* message);
    static void OnParticipant(void* user, LkParticipantEvent event, const char* identity, const char* name);
};
