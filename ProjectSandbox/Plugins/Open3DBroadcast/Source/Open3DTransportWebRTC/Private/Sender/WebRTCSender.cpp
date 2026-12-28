// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DWebRtcBuildFlags).

#include "WebRTCSender.h"
#include "O3DLogThrottle.h"
#include "O3DRedact.h"
#include "../Shared/WebRTCUtils.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformProcess.h"
#include "Misc/ScopeExit.h"
#include "Logging/LogMacros.h"
#include "Containers/StringConv.h"
#include "O3DPerformanceMetrics.h"
#include "O3DAudioFrameCodec.h"
#include "O3DFfiContextRegistry.h"
#include "O3DLifetimeGate.h"
#include "O3DUnifiedMessage.h"
#include <vector>
#include "O3DEngineCompat.h"



namespace
{
    // LiveKit data channel size guidance (livekit_ffi.h, lk_send_data_ex); shared with the
    // capability query (WebRTCUtils::GetCapabilities).
    constexpr int32 LossyMaxBytes = WebRTCUtils::LossyMaxDataBytes;
    constexpr int32 ReliableMaxBytes = WebRTCUtils::ReliableMaxDataBytes;

    // ADR 0011 item 4: a control envelope fits the lossy limit too, so it never needs splitting.
    static_assert(WebRTCUtils::MaxControlEnvelopeBytes <= LossyMaxBytes, "Control envelopes must fit one LiveKit data message");

    /** Seconds between control send-failure warnings (per sender). */
    constexpr double ControlErrorLogIntervalSec = 2.0;
    /** Seconds between queue-full warnings (per sender). */
    constexpr double BackpressureLogIntervalSec = 2.0;
    /** Idle wait of the worker; an Enqueue wakes it earlier. */
    constexpr uint32 WorkerIdleWaitMs = 50;
    /**
     * Wait of the video worker while the oldest frame's copy is not done: it takes a few ms on the
     * GPU (ADR 0016, 6 to 8 ms to the fence), and FRHIGPUFence::Wait is render-thread only, so the
     * worker polls, as FO3DVideoEncodingSink does.
     */
    constexpr uint32 VideoFencePollMs = 1;
    /** Seconds before the video worker tries again to create a track LiveKit refused. */
    constexpr double VideoTrackRetryIntervalSec = 1.0;
    /** The same for the audio track worker. */
    constexpr double AudioTrackRetryIntervalSec = 1.0;

    /**
     * livekit_ffi up to 0.6.1 passes the samples of 10 ms to LiveKit as a queue length in ms, and
     * libwebrtc aborts the process when that is not a multiple of 10 (44100 Hz: 441).
     */
    bool IsAudioSampleRateSupported(int32 SampleRate)
    {
        return (SampleRate / 100) % 10 == 0;
    }

    /**
     * WR-2 / ADR 0005: a full sync is what receivers resync from and later updates name it
     * (ref_seq), so it always goes reliable. Other frames go lossy only with webrtc.prefer_lossy,
     * and only up to LiveKit's lossy limit; livekit_ffi would promote a larger one anyway
     * (lk_send_data_ex).
     */
    LkReliability ChooseReliability(const FO3DSendItem& Item, bool bPreferLossy)
    {
        return (bPreferLossy && !Item.bFullSync && Item.Bytes.Num() <= LossyMaxBytes) ? LkLossy : LkReliable;
    }

    TO3DFfiContextRegistry<FWebRTCSenderLink>& GetSenderLinkRegistry()
    {
        static TO3DFfiContextRegistry<FWebRTCSenderLink> Registry;
        return Registry;
    }
}

/**
 * Audio sink implementation for WebRTC sender using LiveKit FFI.
 *
 * Publishes audio to per-subject labeled audio tracks via lk_audio_track_publish_pcm_i16().
 * Each StreamLabel gets its own dedicated audio track, preventing distortion from multiple
 * concurrent audio sources. The sender's audio track worker creates the tracks; SubmitPcm drops
 * audio (returns false) until its track is published, and never waits for LiveKit.
 *
 * Lifetime (WP-S5, TRF-1): the sink holds the shared FWebRTCSenderLink, never the sender. Every
 * submit enters the link's gate and keeps it for the track lookup and the publish call, so
 * Stop() (which closes the gate first) cannot destroy a track or the client mid-publish.
 * PCM conversion uses call-local scratch with round-to-nearest (TRF-40).
 */
class FWebRTCSenderAudioSink final : public IO3DSenderAudioSink
{
public:
    explicit FWebRTCSenderAudioSink(TSharedRef<FWebRTCSenderLink, ESPMode::ThreadSafe> InLink)
        : Link(MoveTemp(InLink))
        , BoundEpoch(Link->Gate->GetEpoch())
    {
    }

    virtual bool SubmitPcm(const FString& StreamLabel, const float* Interleaved, int32 NumFrames, int32 NumChannels, int32 SampleRate, double TimestampSec) override
    {
        if (!Interleaved || NumFrames <= 0 || NumChannels <= 0 || SampleRate <= 0)
        {
            return false;
        }

        FO3DLifetimeGate::FReadScope Scope(*Link->Gate, BoundEpoch);
        if (!Scope)
        {
            return false;
        }

        if (!Link->ClientHandle || !Link->bConnected.Load())
        {
            return false;
        }

        if (!IsAudioSampleRateSupported(SampleRate))
        {
            int64 Suppressed = 0;
            if (WebRTCAudioTrackLog.ShouldLog(Suppressed))
            {
                O3D_LOG(LogO3DWebRTCSender, Error,
                    "WebRTC cannot send audio at %d Hz, so '%ls' is silent. Set the audio sample rate to 48000 Hz; %lld similar since the last error",
                    SampleRate, *StreamLabel, Suppressed);
            }
            return false;
        }

        // Call-local scratch: a sink may be fed by several threads and labels (TRF-40).
        // Typical size: 960 samples * 2 channels.
        const int32 TotalSamples = NumFrames * NumChannels;
        TArray<int16, TInlineAllocator<2048>> PcmConversionBuffer;
        PcmConversionBuffer.SetNumUninitialized(TotalSamples);
        O3DAudio::ConvertFloatToPcm16(Interleaved, TotalSamples, PcmConversionBuffer.GetData());

        LkResult Result{};
        {
            // Held across the publish, which only copies into the track's ring buffer, so the worker
            // never destroys a track that is being published to.
            FScopeLock Lock(&Link->AudioTracksMutex);
            LkAudioTrackHandle* Track = FindOrRequestAudioTrack(StreamLabel, NumChannels, SampleRate);
            if (!Track)
            {
                return false;
            }
            Result = Link->Ffi.lk_audio_track_publish_pcm_i16(Track, PcmConversionBuffer.GetData(), NumFrames);
        }

        if (Result.code != 0)
        {
            const FString Message = Link->Ffi.TakeMessage(Result);
            int64 Suppressed = 0;
            if (WebRTCAudioPublishLog.ShouldLog(Suppressed))
            {
                O3D_LOG(LogO3DWebRTCSender, Warning,
                    "Failed to publish audio to track '%ls' (frames=%d, ch=%d, sr=%d): %ls; %lld similar since the last warning",
                    *StreamLabel, NumFrames, NumChannels, SampleRate, *Message, Suppressed);
            }
            return false;
        }

        return true;
    }

    virtual void OnCaptureStopped() override
    {
        // No cleanup needed (tracks cleaned up in FO3DWebRTCSender::Stop())
    }

private:
    TSharedRef<FWebRTCSenderLink, ESPMode::ThreadSafe> Link;
    const uint64 BoundEpoch;
    // WP-R3 (TR-6): retried or failing per audio buffer, so throttled, per sink.
    FO3DLogThrottle WebRTCAudioPublishLog;
    FO3DLogThrottle WebRTCAudioTrackLog;

    /**
     * The label's track, or null while the worker publishes one. Inside the gate and
     * Link->AudioTracksMutex. A track has the format it was created with, and livekit_ffi reads
     * frames times that many channels from the buffer, so a new format gets a new track.
     */
    LkAudioTrackHandle* FindOrRequestAudioTrack(const FString& StreamLabel, int32 NumChannels, int32 SampleRate)
    {
        FWebRTCSenderLink::FAudioTrack& Track = Link->AudioTracks.FindOrAdd(StreamLabel);
        if (Track.NumChannels != NumChannels || Track.SampleRate != SampleRate)
        {
            if (Track.Handle)
            {
                Link->RetiredAudioTracks.Add(Track.Handle);
            }
            Track = FWebRTCSenderLink::FAudioTrack();
            Track.NumChannels = NumChannels;
            Track.SampleRate = SampleRate;
            Link->AudioTrackWorker.Wake();
        }
        return Track.Handle;
    }
};

/**
 * Video sink (WR-5, ADR 0017 item 3). SubmitFrame takes the frame and queues it for the sender's
 * video worker, which talks to LiveKit; it never calls LiveKit itself, so the render thread or a
 * readback worker never waits on a track publish or a capture. DropOldest: a full queue loses its
 * oldest frame, not the new one.
 *
 * Lifetime: like the audio sink, it holds the shared FWebRTCSenderLink, never the sender, and
 * accepts frames only while the sender runs its video worker (bVideoAccepting).
 */
class FWebRTCSenderVideoSink final : public IO3DSenderVideoSink
{
public:
    explicit FWebRTCSenderVideoSink(TSharedRef<FWebRTCSenderLink, ESPMode::ThreadSafe> InLink)
        : Link(MoveTemp(InLink))
        // Fixed for the sink's life (IO3DSenderVideoSink::GetFrameStorage): a host encoder takes the
        // texture as it is; libwebrtc's software encoders (Path A) need the capture to read it back.
        , FrameStorage(Link->bVideoNativeFrames.load() ? EO3DVideoFrameStorage::GpuTexture : EO3DVideoFrameStorage::CpuBgra)
    {
    }

    virtual EO3DVideoFrameStorage GetFrameStorage() const override
    {
        return FrameStorage;
    }

    virtual bool SubmitFrame(const FString& StreamLabel, FO3DVideoFrame&& Frame, double CaptureTimeSec, const TOptional<FQualifiedFrameTime>& Timecode) override
    {
        // Timecode is not sent: livekit_ffi carries no capture time to receivers (ADR 0017 item 6, V4).
        if (!Link->bVideoAccepting.load())
        {
            return false;
        }

        // Path A takes only CPU BGRA: a texture would need the render thread for its readback.
        const bool bUsable = Frame.IsValid()
            && Frame.Width <= WebRTCVideo::MaxFrameSide && Frame.Height <= WebRTCVideo::MaxFrameSide
            && (Frame.Storage == EO3DVideoFrameStorage::CpuBgra || Link->bVideoNativeFrames.load());
        if (!bUsable)
        {
            Link->VideoFramesDropped.fetch_add(1);
            return false;
        }

        bool bEvicted = false;
        {
            FScopeLock Lock(&Link->VideoQueueMutex);
            if (Link->VideoQueue.Num() >= FWebRTCSenderLink::VideoQueueCapacity)
            {
                Link->VideoQueue.RemoveAt(0);
                bEvicted = true;
            }
            FWebRTCSenderLink::FPendingVideoFrame& Pending = Link->VideoQueue.AddDefaulted_GetRef();
            Pending.StreamLabel = StreamLabel;
            Pending.Frame = MoveTemp(Frame);
            Pending.CaptureTimeSec = CaptureTimeSec;
        }
        if (bEvicted)
        {
            Link->VideoFramesDropped.fetch_add(1);
        }
        Link->VideoFramesSubmitted.fetch_add(1);
        Link->VideoWorker.Wake();
        return true;
    }

private:
    TSharedRef<FWebRTCSenderLink, ESPMode::ThreadSafe> Link;
    const EO3DVideoFrameStorage FrameStorage;
};

// Static callback for connection state changes
void FO3DWebRTCSender::OnConnectionState(void* user, LkConnectionState state, int32_t reason_code, const char* message)
{
    // `user` is an opaque token (WP-S5); it resolves to the shared link, never to the sender.
    const TSharedPtr<FWebRTCSenderLink, ESPMode::ThreadSafe> Self = GetSenderLinkRegistry().Resolve(user);
    if (!Self.IsValid()) return;

    bool bNewConnectedState = false;

    switch (state)
    {
    case LkConnConnecting:
        O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC connecting...");
        break;

    case LkConnConnected:
        O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC connected");
        bNewConnectedState = true;
        break;

    case LkConnReconnecting:
        O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC reconnecting...");
        break;

    case LkConnDisconnected:
        O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC disconnected: %ls", *WebRTCUtils::FromAnsi(message));
        break;

    case LkConnFailed:
        O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC connection failed (code=%d): %ls", reason_code, *WebRTCUtils::FromAnsi(message));
        break;
    }

    Self->bConnected.Store(bNewConnectedState);
    Self->LkReasonCode.store(static_cast<int32>(reason_code));
    Self->LkState.store(static_cast<int32>(state)); // read by the sender's Tick (ADR 0007 item 3)
    if (Self->TransportMetrics.IsValid())
    {
        Self->TransportMetrics->SetConnected(bNewConnectedState);
    }
}

// ADR 0005 (vi). livekit_ffi 0.4 reports remote participants only, those already in the room right
// after LkConnConnected, and every one Left then Joined again across a full reconnect, so a full
// sync follows each (livekit_ffi.h, LkParticipantCallback).
void FO3DWebRTCSender::OnParticipant(void* user, LkParticipantEvent event, const char* identity, const char* name)
{
    const TSharedPtr<FWebRTCSenderLink, ESPMode::ThreadSafe> Self = GetSenderLinkRegistry().Resolve(user);
    if (!Self.IsValid())
    {
        return;
    }

    const bool bJoined = (event == LkParticipantJoined);
    O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC participant %ls: %ls", bJoined ? TEXT("joined") : TEXT("left"), *WebRTCUtils::FromAnsi(identity));
    if (!bJoined)
    {
        return;
    }

    // Copied under the lock and called outside it, as the NNG sender does.
    FO3DPeerJoinedCallback Callback;
    {
        FScopeLock Guard(&Self->PeerJoinedLock);
        Callback = Self->PeerJoined;
    }
    if (Callback)
    {
        Callback();
    }
}

FO3DWebRTCSender::FO3DWebRTCSender()
    : FO3DWebRTCSender(GetLinkedLkFfiApi(), nullptr, nullptr, FWebRTCHostVideoCodecs::GetProcessInstance())
{
}

FO3DWebRTCSender::FO3DWebRTCSender(const FLkFfiApi& InFfi, FO3DTokenFetcherFactory InTokenFetcherFactory, TFunction<double()> InClock, FWebRTCHostVideoCodecsPtr InHostVideoCodecs)
    : Ffi(InFfi)
    , TokenFetcherFactory(MoveTemp(InTokenFetcherFactory))
    , Clock(MoveTemp(InClock))
    , HostVideoCodecs(MoveTemp(InHostVideoCodecs))
    , Link(MakeShared<FWebRTCSenderLink, ESPMode::ThreadSafe>(InFfi))
    , Context(FO3DRuntimeContext::Default())
    , TransportMetrics(Context->GetMetrics().AcquireTransportMetrics(TEXT("WebRTC")))
    , SenderMetrics(Context->GetMetrics().AcquireSenderMetrics(TEXT("WebRTC sender")))
    , Queue(MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>())
{
    LinkToken = GetSenderLinkRegistry().Register(Link);

    // WR-2: live mocap is worth more fresh than complete (ADR 0008 decision driver 4), as the ADR
    // 0007 PR 4f addendum planned: drop the oldest frames while the worker is behind and refuse
    // callers only at twice the soft cap. The queue never discards a full sync. Audio has its own
    // LiveKit tracks and control its own synchronous path, so only frames use this queue.
    FO3DSendQueueLimits Limits;
    Limits.Mocap.MaxItems = FrameQueueSoftCap;
    Limits.MocapOverflow = EO3DMocapOverflow::DropOldest;
    Queue->SetLimits(Limits);
}

FO3DWebRTCSender::~FO3DWebRTCSender()
{
    Stop();
    GetSenderLinkRegistry().Unregister(LinkToken);
    LinkToken = nullptr;
}

FO3DTransportResult FO3DWebRTCSender::Initialize(const FO3DTransportConfig& Config)
{
    FScopeLock Lock(&StateMutex);

    if (bInitialized.Load())
    {
        O3D_LOG(LogO3DWebRTCSender, Verbose, "WebRTC sender already initialized");
        return FO3DTransportResult::Error(EO3DTransportError::Internal, TEXT("WebRTC sender is already initialized; Stop() it first."));
    }

    // Platform validation: WebRTC module currently supports Windows 64-bit only. UE builds 64-bit
    // only, and UE 5.8 deprecates PLATFORM_64BITS, so the platform check is enough.
#if !PLATFORM_WINDOWS
    O3D_LOG(LogO3DWebRTCSender, Error,
        "Open3DTransportWebRTC requires Windows 64-bit. Current platform: %ls %d-bit. "
             "Please use alternative transport (TCP, UDP, NNG, or Loopback) or compile LiveKit FFI for your platform.",
#if PLATFORM_WINDOWS
        TEXT("Windows"),
#elif PLATFORM_MAC
        TEXT("macOS"),
#elif PLATFORM_LINUX
        TEXT("Linux"),
#else
        TEXT("Unknown"),
#endif
        (int32)(sizeof(void*) * 8));
    return FO3DTransportResult::Error(EO3DTransportError::Unsupported, TEXT("The WebRTC transport needs Windows 64-bit."));
#endif

    if (!Ffi.IsComplete())
    {
        O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC sender: LiveKit function table is incomplete");
        return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("The LiveKit library is not loaded or is incomplete."));
    }

    const FO3DTransportResult ConfigResult = ParseConfig(Config);
    if (!ConfigResult.IsOk())
    {
        return ConfigResult;
    }

    Context = FO3DRuntimeContext::OrDefault(Config.Context);
    TransportMetrics = Context->GetMetrics().AcquireTransportMetrics(TEXT("WebRTC"));
    if (!Context->ResolveSenderMetrics(Config.SenderMetrics, TEXT("WebRTC sender"), SenderMetrics))
    {
        return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("WebRTC sender: the sender metrics handle belongs to another runtime context."));
    }
    Link->TransportMetrics = TransportMetrics; // before the connection callback is registered below

    // Create LiveKit client handle
    ClientHandle = Ffi.lk_client_create();
    if (!ClientHandle)
    {
        O3D_LOG(LogO3DWebRTCSender, Error, "Failed to create LiveKit client");
        return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("Failed to create the LiveKit client."));
    }

    // Set connection callback
    LkResult Result = Ffi.lk_set_connection_callback(ClientHandle, FO3DWebRTCSender::OnConnectionState, LinkToken);
    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to set connection callback: %ls", *Ffi.TakeMessage(Result));
    }

    // Before connecting: participants already in the room are announced right after it connects.
    Result = Ffi.lk_set_participant_callback(ClientHandle, FO3DWebRTCSender::OnParticipant, LinkToken);
    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to set participant callback: %ls", *Ffi.TakeMessage(Result));
    }

    // Without this livekit_ffi 0.4 sends LkLossy data on the reliable, ordered channel. Receivers
    // built on livekit_ffi older than 0.4 drop unreliable packets (livekit_ffi.h).
    if (bPreferLossyData)
    {
        Result = Ffi.lk_set_lossy_unreliable(ClientHandle, 1);
        if (Result.code != 0)
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to enable unreliable lossy data: %ls", *Ffi.TakeMessage(Result));
        }
    }

    // Configure audio if enabled
    if (Config.Audio.bEnableAudio)
    {
        ActiveAudioConfig = Config.Audio;

        const int32 BitrateKbps = FMath::Clamp(ActiveAudioConfig.BitrateKbps, 16, 128);
        Result = Ffi.lk_set_audio_publish_options(ClientHandle, BitrateKbps * 1000, 0, ActiveAudioConfig.NumChannels > 1 ? 1 : 0);
        if (Result.code != 0)
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to set audio options: %ls", *Ffi.TakeMessage(Result));
        }
    }

    ActiveConfig = Config;
    {
        FScopeLock StatsLock(&StatsMutex);
        Stats.Reset();
    }

    // Publish the client handle to audio sinks, then open a new audio epoch (WP-S5).
    Link->ClientHandle = ClientHandle;
    Link->Gate->Open();

    bConnectRequested = false;
    bConnectIssued = false;
    AppliedTokenGeneration = 0;
    ObservedTokenGeneration = 0;
    NextTokenFetchTime = 0.0;
    ReconnectPolicy.Reset();
    bRoomHeld = false;

    bInitialized.Store(true);

    O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC sender initialized: URL=%ls Audio=%ls PreferLossy=%ls",
        *O3DRedact::Url(RoomUrl),
        ActiveAudioConfig.bEnableAudio ? TEXT("true") : TEXT("false"),
        bPreferLossyData ? TEXT("true") : TEXT("false"));

    return FO3DTransportResult::Ok();
}

FO3DTransportResult FO3DWebRTCSender::Start()
{
    FScopeLock Lock(&StateMutex);

    if (!bInitialized.Load())
    {
        O3D_LOG(LogO3DWebRTCSender, Error, "Cannot start WebRTC sender: not initialized");
        return FO3DTransportResult::Error(EO3DTransportError::NotRunning, TEXT("WebRTC sender Start() before a successful Initialize()."));
    }

    // The worker is not running yet, so this thread is the queue's only consumer. Frames a
    // SendSerialized racing the last Stop() enqueued are dropped here.
    if (!Worker.IsRunning())
    {
        DrainQueue();
        if (!Worker.Start(TEXT("O3D_WebRTC_Sender_Worker"), [this]() { return RunWorkerIteration(); }, Queue))
        {
            O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC sender could not start its worker thread");
            return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("WebRTC sender could not start its worker thread."));
        }
    }

    // livekit_ffi takes host codecs only before the process's first connect (WR-5).
    if (HostVideoCodecs.IsValid())
    {
        HostVideoCodecs->RegisterBeforeFirstConnect(Ffi, *Context);
    }
    if (!Link->AudioTrackWorker.IsRunning() && !Link->AudioTrackWorker.Start(TEXT("O3D_WebRTC_Audio_Track_Worker"), [this]() { return RunAudioTrackIteration(); }))
    {
        // Mocap and video do not need it; no audio track is published in this session.
        O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC sender could not start its audio track thread; no audio is sent.");
    }
    if (Ffi.HasVideo() && !Link->VideoWorker.IsRunning())
    {
        ResolveVideoCodec();
        if (!Link->VideoWorker.Start(TEXT("O3D_WebRTC_Video_Worker"), [this]()
            {
                if (VideoFrameReadableForTesting)
                {
                    return RunVideoIteration(VideoFrameReadableForTesting);
                }
                return RunVideoIteration([](const FO3DVideoFrame& Frame) { return Frame.IsReadable(); });
            }))
        {
            // Mocap and audio do not need it; video stays off for this session.
            O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC sender could not start its video thread; no video is sent.");
        }
    }

    // "Connect requested" is tracked separately from the token (TRF-3). If no token is
    // available yet, Tick() connects as soon as the token manager has one.
    bConnectRequested = true;
    AppliedLkState = -1;
    bEverConnected = false;
    Link->LkState.store(-1);
    ConnectionState.Begin(EO3DConnectionState::Connecting);
    if (!UpdateConnection())
    {
        const FO3DTransportResult Result = FO3DTransportResult::Error(EO3DTransportError::ConnectFailed,
            FString::Printf(TEXT("LiveKit refused the connect to %s."), *O3DRedact::Url(RoomUrl)));
        ConnectionState.End(EO3DConnectionState::Failed, Result);
        bConnectRequested = false;
        Worker.Stop();
        Link->AudioTrackWorker.Stop();
        Link->VideoWorker.Stop();
        return Result;
    }
    bRunning.store(true);
    Link->bVideoAccepting.store(Link->VideoWorker.IsRunning());
    return FO3DTransportResult::Ok();
}

void FO3DWebRTCSender::Stop()
{
    FScopeLock Lock(&StateMutex);

    // WP-S5 (TRF-1): mark the audio path invalid before any handle is destroyed. Close()
    // returns once every publish already inside a sink, control send and the worker's frame send
    // have finished; a send in flight can take up to LiveKit's send timeout (1000 ms by default).
    Link->Gate->Close();

    bRunning.store(false);
    Link->bVideoAccepting.store(false);
    // WR-2: the worker finds the gate closed from now on and sends nothing; join it, then
    // nothing but this thread touches the queue. The same for the audio track and video workers and
    // their tracks.
    Worker.Stop();
    Link->AudioTrackWorker.Stop();
    Link->VideoWorker.Stop();
    DrainQueue();
    DrainVideoQueue();
    bConnectRequested = false;
    bConnectIssued = false;
    // Nothing reports a change after Stop: Tick translates LiveKit states only while connecting
    // is requested, and the tracker ignores changes once its session ended.
    ConnectionState.End(EO3DConnectionState::Idle);

    // Cancel any token fetch; its result is dropped (TRF-24).
    if (TokenManager.IsValid())
    {
        TokenManager->Reset();
    }

    if (!ClientHandle)
    {
        bInitialized.Store(false);
        return;
    }

    // Clean up all audio tracks before disconnecting
    {
        FScopeLock AudioLock(&Link->AudioTracksMutex);
        for (const TPair<FString, FWebRTCSenderLink::FAudioTrack>& TrackEntry : Link->AudioTracks)
        {
            if (TrackEntry.Value.Handle)
            {
                const LkResult Result = Ffi.lk_audio_track_destroy(TrackEntry.Value.Handle);
                if (Result.code != 0)
                {
                    O3D_LOG(LogO3DWebRTCSender, Warning,
                        "Failed to destroy audio track '%ls': %ls",
                        *TrackEntry.Key, *Ffi.TakeMessage(Result));
                }
            }
        }
        Link->AudioTracks.Reset();
        for (LkAudioTrackHandle* Retired : Link->RetiredAudioTracks)
        {
            Ffi.TakeMessage(Ffi.lk_audio_track_destroy(Retired));
        }
        Link->RetiredAudioTracks.Reset();
    }

    // Video tracks: the video worker is joined, so this thread owns them. Destroyed before the
    // disconnect, which would otherwise close them first (livekit_ffi.h, "Reconnects").
    TArray<FString> VideoLabels;
    VideoTracks.GetKeys(VideoLabels);
    for (const FString& Label : VideoLabels)
    {
        DestroyVideoTrack(Label);
    }
    VideoTrackRetryTime.Reset();

    // After the SDK gave up, livekit_ffi still holds the room although LiveKit is not connected.
    if (Link->bConnected.Load() || bRoomHeld)
    {
        const LkResult Result = Ffi.lk_disconnect(ClientHandle);
        if (Result.code != 0)
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "Disconnect warning: %ls", *Ffi.TakeMessage(Result));
        }
    }

    // Unregister the callbacks before destroying the client.
    Ffi.TakeMessage(Ffi.lk_set_connection_callback(ClientHandle, nullptr, nullptr));
    Ffi.TakeMessage(Ffi.lk_set_participant_callback(ClientHandle, nullptr, nullptr));

    Ffi.lk_client_destroy(ClientHandle);
    ClientHandle = nullptr;
    Link->ClientHandle = nullptr;

    Link->bConnected.Store(false);
    bInitialized.Store(false);

    O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC sender stopped");
}

void FO3DWebRTCSender::RecordDroppedFrame()
{
    FScopeLock Lock(&StatsMutex);
    Stats.DroppedFrames++;
}

EO3DSendResult FO3DWebRTCSender::SendSerialized(FO3DSendPayload&& Payload)
{
    if (!bRunning.load() || !Link->bConnected.Load())
    {
        // Counted as dropped, as before: the pose pipeline keeps producing frames while LiveKit
        // connects or reconnects.
        RecordDroppedFrame();
        return bRunning.load() ? EO3DSendResult::NotConnected : EO3DSendResult::NotRunning;
    }

    const int32 Len = Payload.Bytes.Num();
    if (Len <= 0)
    {
        return EO3DSendResult::Invalid;
    }

    // Lossy data over LossyMaxBytes goes reliable (ChooseReliability), so the reliable limit is
    // the limit of every frame. Refused here, so the caller learns at once (WP-R3, TR-7).
    if (Len > ReliableMaxBytes)
    {
        int64 Suppressed = 0;
        if (WebRTCTooLargeLog.ShouldLog(Suppressed))
        {
            O3D_LOG(LogO3DWebRTCSender, Error,
                "Subject '%ls' payload size (%d bytes) exceeds maximum (%d bytes), consider simplifying skeleton; %lld similar since the last error",
                *Payload.Subject, Len, ReliableMaxBytes, Suppressed);
        }
        RecordDroppedFrame();
        return EO3DSendResult::TooLarge;
    }

    // WR-2: the worker hands the frame to LiveKit; lk_send_data_ex can block for up to its send
    // timeout, which must never stall the pose pipeline (ADR 0008). The queue takes the bytes
    // without a copy.
    const EO3DSendResult Result = Queue->Enqueue(FO3DSendItem::MakeMocap(MoveTemp(Payload.Bytes), MoveTemp(Payload.Subject), Payload.CaptureTimeSec, Payload.bFullSync));
    if (Result == EO3DSendResult::DroppedBackpressure)
    {
        RecordDroppedFrame();
        // Any sending thread may get here; the compare-exchange lets one of them log (TRB-43).
        const double NowSec = FPlatformTime::Seconds();
        double Last = LastBackpressureLogTime.load();
        if (NowSec - Last >= BackpressureLogIntervalSec && LastBackpressureLogTime.compare_exchange_strong(Last, NowSec))
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC sender queue full (%d frames waiting); dropping frames. LiveKit is not taking data as fast as frames arrive.",
                Queue->GetPendingItems(EO3DSendItemKind::Mocap));
        }
    }
    return Result;
}

uint32 FO3DWebRTCSender::RunWorkerIteration()
{
    bWorkerBusy.store(true);
    FO3DSendItem Item;
    // DropOldest: while more than FrameQueueSoftCap frames wait, Dequeue discards the oldest
    // (never a full sync).
    const bool bDequeued = Queue->Dequeue(Item);
    if (const int32 Discarded = Queue->ConsumeMocapDiscarded())
    {
        RecordAcceptedFramesDropped(Discarded);
    }
    if (bDequeued)
    {
        SendQueuedFrame(Item);
    }
    bWorkerBusy.store(false);
    return bDequeued ? 0 : WorkerIdleWaitMs;
}

void FO3DWebRTCSender::SendQueuedFrame(const FO3DSendItem& Item)
{
    // The gate keeps ClientHandle alive for the call: Stop() closes it, waiting for this send,
    // before it destroys the client.
    FO3DLifetimeGate::FReadScope Scope(*Link->Gate, Link->Gate->GetEpoch());
    if (!Scope || !Link->ClientHandle || !Link->bConnected.Load())
    {
        // Stopping, or LiveKit is reconnecting: not sent, and never kept for after the reconnect,
        // which would replay stale frames. The pipeline sends a full sync instead (livekit_ffi.h,
        // "Reconnects").
        RecordAcceptedFramesDropped(1);
        return;
    }

    const int32 Len = Item.Bytes.Num();
    const FString SubjectLabel = Item.Subject.IsEmpty() ? FString(TEXT("subject_0")) : Item.Subject;
    // The converter lives until the end of this function, across the FFI call (TRF-2, TRF-31).
    const FTCHARToUTF8 LabelUtf8(*SubjectLabel);
    const LkResult Result = Ffi.lk_send_data_ex(
        Link->ClientHandle,
        Item.Bytes.GetData(),
        static_cast<size_t>(Len),
        ChooseReliability(Item, bPreferLossyData),
        1, // ignored since livekit_ffi 0.4: reliable data is ordered, unreliable data is not
        LabelUtf8.Get()
    );

    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Verbose, "Failed to send subject '%ls' (code=%d): %ls",
            *SubjectLabel, Result.code, *Ffi.TakeMessage(Result));
        // 204: not sent (reconnecting). 203, 205: the outcome is unknown, so never resend this
        // delta; the full sync the drop asks for replaces it (livekit_ffi.h, lk_send_data_ex).
        if (MapSendFailure(Result.code) != EO3DSendResult::NotConnected)
        {
            FScopeLock Lock(&StatsMutex);
            Stats.SendErrors++;
        }
        RecordAcceptedFramesDropped(1);
        return;
    }

    SenderMetrics->RecordBytesSent(Len);
    TransportMetrics->RecordFrameSent(static_cast<uint64>(Len));
    {
        FScopeLock Lock(&StatsMutex);
        Stats.FramesSent++;
        Stats.BytesSent += Len;
    }
}

void FO3DWebRTCSender::RecordAcceptedFramesDropped(int32 Count)
{
    {
        FScopeLock Lock(&StatsMutex);
        Stats.DroppedFrames += Count;
    }
    for (int32 Index = 0; Index < Count; ++Index)
    {
        SenderMetrics->RecordTransportFrameDropped(); // WP-R3
    }
    // WP-R1 (TR-1): SendSerialized returned Queued for it, and it may have been a full sync or an
    // update residual receivers needed.
    NotifyFramesDropped();
}

void FO3DWebRTCSender::SetFramesDroppedCallback(FO3DFramesDroppedCallback Callback)
{
    FScopeLock Guard(&FramesDroppedLock);
    FramesDroppedCallback = MoveTemp(Callback);
}

void FO3DWebRTCSender::NotifyFramesDropped()
{
    // Copied under the lock and called outside it, as the NNG sender does.
    FO3DFramesDroppedCallback Callback;
    {
        FScopeLock Guard(&FramesDroppedLock);
        Callback = FramesDroppedCallback;
    }
    if (Callback)
    {
        Callback();
    }
}

void FO3DWebRTCSender::DrainQueue()
{
    // Consumer-side call: only while the worker is not running. Counted as dropped, so that sent
    // plus dropped still equals the frames SendSerialized was given.
    check(!Worker.IsRunning());
    const int32 Drained = Queue->Empty();
    FScopeLock Lock(&StatsMutex);
    Stats.DroppedFrames += Drained;
}

bool FO3DWebRTCSender::WaitForWorkerIdleForTesting(double TimeoutSeconds) const
{
    // The worker sets bWorkerBusy before it dequeues, so no pending frame and an idle worker
    // means every frame queued before this call has been sent or dropped.
    const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
    do
    {
        if (Queue->GetPendingItems(EO3DSendItemKind::Mocap) == 0 && !bWorkerBusy.load())
        {
            return true;
        }
        FPlatformProcess::YieldThread();
    }
    while (FPlatformTime::Seconds() < Deadline);
    return false;
}

/**
 * Control (ADR 0011 item 7): reliable and ordered on the `__o3d.ctl` data channel, never through
 * SendSerialized, so control is not a frame and moves no frame, byte or drop counter. The sender
 * always joins as a publisher (LkRolePublisher), so the "refuse while subscriber-only" rule has
 * no case to handle here.
 */
EO3DSendResult FO3DWebRTCSender::SendControl(const uint8* Envelope, int32 Len)
{
    // The gate keeps ClientHandle alive for the call: Stop() closes it before destroying the
    // client, and a closed gate (before Initialize, after Stop) refuses at once without blocking.
    FO3DLifetimeGate::FReadScope Scope(*Link->Gate, Link->Gate->GetEpoch());
    if (!Scope || !bRunning.load())
    {
        return EO3DSendResult::NotRunning;
    }

    // Exactly one well-formed control envelope within the budget; nothing trailing. A well-formed
    // envelope always fits the 1,100-byte budget (ADR 0011 item 4), so oversize bytes are Invalid.
    TConstArrayView<uint8> Payload;
    if (!Envelope || Len <= 0 || Len > WebRTCUtils::MaxControlEnvelopeBytes
        || !O3DS::TryGetControlPayload(Envelope, Len, Payload)
        || Len != static_cast<int32>(Payload.GetData() - Envelope) + Payload.Num())
    {
        return EO3DSendResult::Invalid;
    }

    if (!Link->ClientHandle || !Link->bConnected.Load())
    {
        return EO3DSendResult::NotConnected;
    }

    const LkResult Result = Ffi.lk_send_data_ex(
        Link->ClientHandle,
        Envelope,
        static_cast<size_t>(Len),
        LkReliable,
        1, // ignored since livekit_ffi 0.4: reliable data is ordered
        WebRTCUtils::ControlDataLabelUtf8);

    if (Result.code != 0)
    {
        const FString Message = Ffi.TakeMessage(Result);
        const double Now = FPlatformTime::Seconds();
        double Last = LastControlErrorLogTime.load();
        if (Now - Last >= ControlErrorLogIntervalSec && LastControlErrorLogTime.compare_exchange_strong(Last, Now))
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to send a control envelope (code=%d): %ls", Result.code, *Message);
        }
        return MapSendFailure(Result.code);
    }
    return EO3DSendResult::Queued;
}

EO3DSendResult FO3DWebRTCSender::MapSendFailure(int32 Code)
{
    // livekit_ffi.h, lk_send_data_ex. 204: not sent, the connection is reconnecting. 203 and 205:
    // the outcome is unknown, so the caller must not resend the same data; DroppedBackpressure
    // makes the pipeline send a full sync next (FO3DSenderPipeline::RequestFullSyncAfterUndelivered).
    switch (Code)
    {
    case 204:
        return EO3DSendResult::NotConnected;
    case 206:
        if (!bLoggedSendFromCallback.exchange(true))
        {
            O3D_LOG(LogO3DWebRTCSender, Error, "lk_send_data_ex was called from a LiveKit callback thread and refused (code 206). This is a bug in the WebRTC transport; please report it.");
        }
        return EO3DSendResult::DroppedBackpressure;
    default:
        return EO3DSendResult::DroppedBackpressure;
    }
}

void FO3DWebRTCSender::SetPeerJoinedCallback(FO3DPeerJoinedCallback Callback)
{
    FScopeLock Guard(&Link->PeerJoinedLock);
    Link->PeerJoined = MoveTemp(Callback);
}

void FO3DWebRTCSender::Tick(float DeltaSeconds)
{
    FScopeLock Lock(&StateMutex);
    UpdateConnection();
    if (bConnectRequested)
    {
        UpdateConnectionState();
    }
}

bool FO3DWebRTCSender::UpdateConnection()
{
    if (!bInitialized.Load() || !bConnectRequested || !TokenManager.IsValid() || !ClientHandle)
    {
        return true;
    }

    const double NowSec = Now();

    FString CurrentToken;
    uint64 Generation = 0;
    const bool bHaveToken = TokenManager->GetCurrentToken(CurrentToken, &Generation);
    if (Generation != ObservedTokenGeneration)
    {
        // A new token arrived: a later refresh need not wait for the failure retry delay.
        ObservedTokenGeneration = Generation;
        NextTokenFetchTime = 0.0;
    }

    if (!bConnectIssued)
    {
        if (bHaveToken)
        {
            if (!ReconnectPolicy.IsDue(NowSec))
            {
                return true;
            }
            if (bRoomHeld)
            {
                CloseHeldRoom();
            }
            return TryConnect(CurrentToken, Generation, NowSec);
        }

        MaybeFetchToken(NowSec);
        return true;
    }

    // Connected or connecting: keep the token fresh and hand new tokens to LiveKit (TRF-23).
    MaybeFetchToken(NowSec);
    if (bHaveToken && Generation != AppliedTokenGeneration)
    {
        ApplyRefreshedToken(CurrentToken, Generation);
    }
    return true;
}

void FO3DWebRTCSender::MaybeFetchToken(double NowSeconds)
{
    if (!TokenManager->IsAutoFetch())
    {
        return;
    }

    if (TokenManager->IsRefreshInProgress())
    {
        // The fetch timeout is enforced here, where it is checked every tick (TRF-24).
        if (NowSeconds - TokenFetchStartTime > TokenFetchTimeoutSec)
        {
            O3D_LOG(LogO3DWebRTCSender, Error, "Token fetch timed out after %.1f seconds", TokenFetchTimeoutSec);
            TokenManager->CancelRefresh();
            NextTokenFetchTime = NowSeconds + TokenFetchRetryIntervalSec;
        }
        return;
    }

    if (NowSeconds < NextTokenFetchTime || !TokenManager->NeedsRefresh())
    {
        return;
    }

    O3D_LOG(LogO3DWebRTCSender, Log, "Fetching token...");
    TokenFetchStartTime = NowSeconds;
    // Cleared early when a new token generation is observed; otherwise this spaces out
    // retries after a failed fetch.
    NextTokenFetchTime = NowSeconds + TokenFetchRetryIntervalSec;
    TokenManager->RefreshTokenAsync();
}

bool FO3DWebRTCSender::TryConnect(const FString& InToken, uint64 TokenGeneration, double NowSeconds)
{
    // Converters live across the FFI call (TRF-2).
    const FTCHARToUTF8 UrlUtf8(*RoomUrl);
    const FTCHARToUTF8 TokenUtf8(*InToken);

    // Recorded before the call: livekit_ffi connects on its own thread, so a refused connect can
    // already have reported Failed by the time the call returns, and that report must stay. Whatever
    // it reports next is a change, even when the previous attempt ended in the same state.
    const int32 PreviousLkState = Link->LkState.exchange(static_cast<int32>(LkConnConnecting));
    const int32 PreviousAppliedLkState = AppliedLkState;
    AppliedLkState = -1;

    const LkResult Result = Ffi.lk_connect_with_role_async(ClientHandle, UrlUtf8.Get(), TokenUtf8.Get(), LkRolePublisher);
    if (Result.code != 0)
    {
        Link->LkState.store(PreviousLkState);
        AppliedLkState = PreviousAppliedLkState;
        const double Delay = ReconnectPolicy.OnFailure(NowSeconds);
        O3D_LOG(LogO3DWebRTCSender, Error, "Failed to connect (code=%d): %ls. Retrying in %.1f s.", Result.code, *Ffi.TakeMessage(Result), Delay);
        return false;
    }

    bConnectIssued = true;
    AppliedTokenGeneration = TokenGeneration;
    O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC sender connecting...");
    return true;
}

void FO3DWebRTCSender::CloseHeldRoom()
{
    // ADR 0015: after the SDK gave up, livekit_ffi keeps the room, and a connect returns 104 until
    // lk_disconnect (fast now: the room is already closed). The room's audio tracks went with it;
    // they are retired, and the audio track worker destroys them.
    const LkResult Result = Ffi.lk_disconnect(ClientHandle);
    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "Disconnect before reconnecting: %ls", *Ffi.TakeMessage(Result));
    }
    bRoomHeld = false;

    FScopeLock AudioLock(&Link->AudioTracksMutex);
    for (const TPair<FString, FWebRTCSenderLink::FAudioTrack>& TrackEntry : Link->AudioTracks)
    {
        if (TrackEntry.Value.Handle)
        {
            Link->RetiredAudioTracks.Add(TrackEntry.Value.Handle);
        }
    }
    Link->AudioTracks.Reset();
    // A track the worker is creating right now belongs to the closed room.
    ++Link->AudioRoomGeneration;
}

void FO3DWebRTCSender::ApplyRefreshedToken(const FString& InToken, uint64 TokenGeneration)
{
    AppliedTokenGeneration = TokenGeneration;

    const FTCHARToUTF8 TokenUtf8(*InToken);
    const LkResult Result = Ffi.lk_refresh_token(ClientHandle, TokenUtf8.Get());
    if (Result.code == 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Log, "Applied refreshed LiveKit token");
        return;
    }

    // The header says the fallback is disconnect + reconnect. Tearing down the sender's
    // session would also destroy its audio tracks, so the sender keeps the session and the
    // new token is used on the next connect (after a drop, ADR 0015).
    O3D_LOG(LogO3DWebRTCSender, Warning,
        "lk_refresh_token failed (code=%d): %ls. The new token will be used on the next connect.",
        Result.code, *Ffi.TakeMessage(Result));
}

FO3DTransportStats FO3DWebRTCSender::GetStats() const
{
    FO3DTransportStats Copy;
    {
        FScopeLock Lock(&StatsMutex);
        Copy = Stats;
    }
    Copy.PendingFrames = Queue->GetPendingItems(EO3DSendItemKind::Mocap);
    Copy.PendingBytes = Queue->GetPendingBytes();
    Copy.State = ConnectionState.Get();
    return Copy;
}

FO3DTransportCapabilities FO3DWebRTCSender::GetCapabilities() const
{
    FO3DTransportCapabilities Caps = WebRTCUtils::GetCapabilities(FO3DTransportConfig(), Ffi.HasVideo());
    if (bLossyCapabilities.load())
    {
        Caps.Delivery = EO3DDeliveryGuarantee::Unreliable;
    }
    return Caps;
}

void FO3DWebRTCSender::UpdateConnectionState()
{
    // LiveKit reports connection changes on its own threads, which reach only the shared link;
    // Tick turns the latest one into a connection-state change on the game thread.
    const int32 LkState = Link->LkState.load();
    if (LkState == AppliedLkState)
    {
        return;
    }
    AppliedLkState = LkState;

    switch (LkState) // -1 (nothing reported yet) matches no case
    {
    case static_cast<int32>(LkConnConnecting):
        ConnectionState.Set(bEverConnected ? EO3DConnectionState::Reconnecting : EO3DConnectionState::Connecting);
        break;
    case static_cast<int32>(LkConnConnected):
        if (bEverConnected)
        {
            // livekit_ffi.h, "Reconnects": data in flight when the reconnect started may be lost,
            // even when the session resumed, so the next frame is a full sync.
            NotifyFramesDropped();
        }
        bEverConnected = true;
        bRoomHeld = true;
        ReconnectPolicy.OnSuccess();
        ConnectionState.Set(EO3DConnectionState::Connected);
        break;
    case static_cast<int32>(LkConnReconnecting):
        ConnectionState.Set(EO3DConnectionState::Reconnecting,
            FO3DTransportResult::Error(EO3DTransportError::ConnectFailed, TEXT("LiveKit is reconnecting.")));
        break;
    case static_cast<int32>(LkConnDisconnected):
    case static_cast<int32>(LkConnFailed):
    {
        // ADR 0015: LiveKit gave up on the room (Disconnected; livekit_ffi still holds it) or the
        // connect failed (Failed; no room). Retry with the shared backoff; UpdateConnection connects
        // when it is due. The second Disconnected livekit_ffi reports for one drop is no change here.
        const bool bDisconnected = (LkState == static_cast<int32>(LkConnDisconnected));
        bRoomHeld = bDisconnected;
        bConnectIssued = false;
        const double Delay = ReconnectPolicy.OnFailure(Now());
        const FString Why = bDisconnected
            ? FString(TEXT("LiveKit disconnected"))
            : FString::Printf(TEXT("LiveKit connection failed (code=%d)"), Link->LkReasonCode.load());
        ConnectionState.Set(EO3DConnectionState::Reconnecting,
            FO3DTransportResult::Error(EO3DTransportError::ConnectFailed, FString::Printf(TEXT("%s; reconnecting in %.1f s."), *Why, Delay)));
        break;
    }
    default:
        break;
    }
}

TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> FO3DWebRTCSender::CreateAudioSink(const FO3DTransportAudioConfig& AudioConfig)
{
    FScopeLock Lock(&StateMutex);

    if (!bInitialized.Load())
    {
        return nullptr;
    }

    ActiveAudioConfig = AudioConfig;

    // Update audio options
    const int32 BitrateKbps = FMath::Clamp(ActiveAudioConfig.BitrateKbps, 16, 128);
    const LkResult Result = Ffi.lk_set_audio_publish_options(ClientHandle, BitrateKbps * 1000, 0, ActiveAudioConfig.NumChannels > 1 ? 1 : 0);
    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to update audio options: %ls", *Ffi.TakeMessage(Result));
    }

    return MakeShared<FWebRTCSenderAudioSink, ESPMode::ThreadSafe>(Link);
}

uint32 FO3DWebRTCSender::RunAudioTrackIteration()
{
    bAudioTrackWorkerBusy.store(true);
    ON_SCOPE_EXIT
    {
        bAudioTrackWorkerBusy.store(false);
    };

    // The gate keeps ClientHandle alive across the calls, as for mocap sends.
    FO3DLifetimeGate::FReadScope Scope(*Link->Gate, Link->Gate->GetEpoch());
    if (!Scope || !Link->ClientHandle || !Link->bConnected.Load())
    {
        return WorkerIdleWaitMs;
    }

    TArray<LkAudioTrackHandle*> Retired;
    FString StreamLabel;
    FWebRTCSenderLink::FAudioTrack Request;
    uint32 RoomGeneration = 0;
    bool bCreate = false;
    {
        FScopeLock Lock(&Link->AudioTracksMutex);
        Swap(Retired, Link->RetiredAudioTracks);
        RoomGeneration = Link->AudioRoomGeneration;
        const double NowSec = FPlatformTime::Seconds();
        for (const TPair<FString, FWebRTCSenderLink::FAudioTrack>& TrackEntry : Link->AudioTracks)
        {
            if (!TrackEntry.Value.Handle && NowSec >= TrackEntry.Value.RetryTime)
            {
                StreamLabel = TrackEntry.Key;
                Request = TrackEntry.Value;
                bCreate = true;
                break;
            }
        }
    }

    // Before the create: a track in a new format replaces the old one of the same name.
    for (LkAudioTrackHandle* Handle : Retired)
    {
        Ffi.TakeMessage(Ffi.lk_audio_track_destroy(Handle));
    }
    if (!bCreate)
    {
        return WorkerIdleWaitMs;
    }

    // The converter must outlive lk_audio_track_create, which reads track_name (TRF-2).
    const FTCHARToUTF8 TrackNameUtf8(*StreamLabel);
    LkAudioTrackConfig TrackConfig;
    TrackConfig.track_name = TrackNameUtf8.Get();
    TrackConfig.sample_rate = Request.SampleRate;
    TrackConfig.channels = Request.NumChannels;
    TrackConfig.buffer_ms = 100; // 100ms buffer for smooth audio streaming

    LkAudioTrackHandle* NewTrack = nullptr;
    const LkResult Result = Ffi.lk_audio_track_create(Link->ClientHandle, &TrackConfig, &NewTrack);
    const bool bCreated = Result.code == 0 && NewTrack;
    {
        FScopeLock Lock(&Link->AudioTracksMutex);
        FWebRTCSenderLink::FAudioTrack* Track = Link->AudioTracks.Find(StreamLabel);
        const bool bStillWanted = Track && Link->AudioRoomGeneration == RoomGeneration
            && Track->NumChannels == Request.NumChannels && Track->SampleRate == Request.SampleRate;
        if (bCreated && bStillWanted)
        {
            Track->Handle = NewTrack;
        }
        else if (bCreated)
        {
            // The format changed or the room closed meanwhile.
            Link->RetiredAudioTracks.Add(NewTrack);
        }
        else if (bStillWanted)
        {
            Track->RetryTime = FPlatformTime::Seconds() + AudioTrackRetryIntervalSec;
        }
    }

    if (bCreated)
    {
        O3D_LOG(LogO3DWebRTCSender, Log, "Created audio track '%ls' (ch=%d, sr=%d Hz, buf=100ms)",
            *StreamLabel, Request.NumChannels, Request.SampleRate);
    }
    else
    {
        const FString Message = Ffi.TakeMessage(Result);
        int64 Suppressed = 0;
        if (WebRTCAudioTrackLog.ShouldLog(Suppressed))
        {
            O3D_LOG(LogO3DWebRTCSender, Error,
                "Failed to create audio track for '%ls' (ch=%d, sr=%d, code=%d): %ls; %lld similar since the last error",
                *StreamLabel, Request.NumChannels, Request.SampleRate, Result.code, *Message, Suppressed);
        }
    }
    return 0;
}

bool FO3DWebRTCSender::WaitForAudioTracksForTesting(double TimeoutSeconds) const
{
    const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
    do
    {
        bool bReady = false;
        {
            FScopeLock Lock(&Link->AudioTracksMutex);
            bReady = Link->RetiredAudioTracks.Num() == 0;
            for (const TPair<FString, FWebRTCSenderLink::FAudioTrack>& TrackEntry : Link->AudioTracks)
            {
                bReady &= TrackEntry.Value.Handle != nullptr;
            }
        }
        if (bReady && !bAudioTrackWorkerBusy.load())
        {
            return true;
        }
        FPlatformProcess::YieldThread();
    }
    while (FPlatformTime::Seconds() < Deadline);
    return false;
}

TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> FO3DWebRTCSender::CreateVideoSink()
{
    FScopeLock Lock(&StateMutex);
    if (!bInitialized.Load() || !Ffi.HasVideo())
    {
        return nullptr;
    }
    return MakeShared<FWebRTCSenderVideoSink, ESPMode::ThreadSafe>(Link);
}

void FO3DWebRTCSender::ResolveVideoCodec()
{
    const bool bHostH264 = HostVideoCodecs.IsValid() && HostVideoCodecs->HasEncoder(EO3DVideoCodec::H264);
    EO3DVideoCodec Codec = EO3DVideoCodec::VP8;
    switch (VideoCodecChoice)
    {
    case WebRTCVideo::ECodecChoice::H264:
        if (bHostH264)
        {
            Codec = EO3DVideoCodec::H264;
        }
        else
        {
            // livekit_ffi has no H.264 of its own (it would refuse the track with 602), and no
            // H.264 code ships with the plugin, so only a host encoder can send it.
            O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC video: %ls is h264, but no hardware H.264 encoder is registered; sending VP8 instead.", WebRTCVideo::CodecOptionKey);
            Codec = EO3DVideoCodec::VP8;
        }
        break;
    case WebRTCVideo::ECodecChoice::VP9:
        Codec = EO3DVideoCodec::VP9;
        break;
    case WebRTCVideo::ECodecChoice::AV1:
        Codec = EO3DVideoCodec::AV1;
        break;
    default:
        // Auto and vp8. The maintainer, 2026-12-02 (ADR 0016 amendment): VP8 is the default even
        // with a hardware H.264 encoder present, the same default as MoQ; H.264 only when chosen.
        Codec = EO3DVideoCodec::VP8;
        break;
    }
    VideoCodec.store(static_cast<uint8>(Codec));
    Link->bVideoNativeFrames.store(HostVideoCodecs.IsValid() && HostVideoCodecs->HasEncoder(Codec));
    O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC video: %ls through %ls", WebRTCVideo::LexCodec(Codec),
        Link->bVideoNativeFrames.load() ? TEXT("the host encoder") : TEXT("libwebrtc's software encoder"));
}

uint32 FO3DWebRTCSender::RunVideoIteration(TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable)
{
    bVideoWorkerBusy.store(true);
    FWebRTCSenderLink::FPendingVideoFrame Pending;
    bool bHaveFrame = false;
    bool bWaitingForFence = false;
    {
        FScopeLock Lock(&Link->VideoQueueMutex);
        if (Link->VideoQueue.Num() > 0)
        {
            // A host encoder reads the texture as soon as libwebrtc calls encode, and NVENC does not
            // wait for the capture's copy, so a texture frame leaves only once its fence signalled.
            // Oldest first: a newer frame never overtakes it, so frames stay in capture order.
            if (IsReadable(Link->VideoQueue[0].Frame))
            {
                Pending = MoveTemp(Link->VideoQueue[0]);
                Link->VideoQueue.RemoveAt(0);
                bHaveFrame = true;
            }
            else
            {
                bWaitingForFence = true;
            }
        }
    }
    if (bHaveFrame)
    {
        CaptureVideoFrame(MoveTemp(Pending));
    }
    bVideoWorkerBusy.store(false);
    if (bHaveFrame)
    {
        return 0;
    }
    return bWaitingForFence ? VideoFencePollMs : WorkerIdleWaitMs;
}

void FO3DWebRTCSender::CaptureVideoFrame(FWebRTCSenderLink::FPendingVideoFrame&& Pending)
{
    // The gate keeps ClientHandle alive across the track and capture calls, as for mocap sends.
    FO3DLifetimeGate::FReadScope Scope(*Link->Gate, Link->Gate->GetEpoch());
    if (!Scope || !Link->ClientHandle || !Link->bConnected.Load())
    {
        Link->VideoFramesDropped.fetch_add(1);
        return;
    }

    const FString Label = Pending.StreamLabel.IsEmpty() ? FString(TEXT("video_0")) : Pending.StreamLabel;
    FO3DVideoFrame& Frame = Pending.Frame;
    FVideoTrack* Track = FindOrCreateVideoTrack(Label, Frame.Width, Frame.Height);
    if (!Track)
    {
        Link->VideoFramesDropped.fetch_add(1);
        return;
    }

    // livekit_ffi.h: any monotonic clock; only the spacing between frames matters.
    const int64 CaptureTimeUs = static_cast<int64>(Pending.CaptureTimeSec * 1.0e6);
    LkResult Result{};
    if (Track->bNative)
    {
        FWebRTCNativeVideoFrame* Native = new FWebRTCNativeVideoFrame();
        Native->Frame = MoveTemp(Frame);
        Native->CaptureTimeSec = Pending.CaptureTimeSec;
        const uint32 Width = static_cast<uint32>(Native->Frame.Width);
        const uint32 Height = static_cast<uint32>(Native->Frame.Height);
        Result = Ffi.lk_video_track_capture_native(Track->Handle, Native, Width, Height, CaptureTimeUs);
        if (Result.code != 0)
        {
            // On an error the frame stays the caller's (livekit_ffi.h, lk_video_track_capture_native).
            delete Native;
        }
    }
    else if (Frame.Storage == EO3DVideoFrameStorage::CpuBgra)
    {
        Result = Ffi.lk_video_track_capture_bgra(Track->Handle, Frame.Bgra.GetData(), static_cast<uint32>(Frame.StrideBytes),
            static_cast<uint32>(Frame.Width), static_cast<uint32>(Frame.Height), CaptureTimeUs);
    }
    else
    {
        // A texture queued before a 602 moved the track to libwebrtc's VP8 (Path A).
        Link->VideoFramesDropped.fetch_add(1);
        return;
    }

    if (Result.code == 0)
    {
        Link->VideoFramesCaptured.fetch_add(1);
        return;
    }

    Link->VideoFramesDropped.fetch_add(1);
    Ffi.TakeMessage(Result);
    if (Result.code == 605)
    {
        // lk_disconnect (a reconnect after LiveKit gave up, ADR 0015) closed the track; the next
        // frame publishes a new one (livekit_ffi.h, "Reconnects").
        DestroyVideoTrack(Label);
    }
}

FO3DWebRTCSender::FVideoTrack* FO3DWebRTCSender::FindOrCreateVideoTrack(const FString& StreamLabel, int32 Width, int32 Height)
{
    if (FVideoTrack* Existing = VideoTracks.Find(StreamLabel))
    {
        if (Existing->Width == Width && Existing->Height == Height)
        {
            return Existing;
        }
        // Every frame of a track has the track's size (livekit_ffi.h, LkVideoTrackConfig).
        DestroyVideoTrack(StreamLabel);
    }

    const double NowSec = FPlatformTime::Seconds();
    if (const double* RetryTime = VideoTrackRetryTime.Find(StreamLabel))
    {
        if (NowSec < *RetryTime)
        {
            return nullptr;
        }
    }

    // The converter lives across the FFI call (TRF-2).
    const FTCHARToUTF8 NameUtf8(*StreamLabel);
    EO3DVideoCodec Codec = static_cast<EO3DVideoCodec>(VideoCodec.load());
    LkVideoTrackHandle* Handle = nullptr;
    LkResult Result{};
    for (;;)
    {
        LkVideoTrackConfig TrackConfig;
        TrackConfig.struct_size = sizeof(LkVideoTrackConfig);
        TrackConfig.track_name = NameUtf8.Get();
        TrackConfig.width = static_cast<uint32_t>(Width);
        TrackConfig.height = static_cast<uint32_t>(Height);
        TrackConfig.max_fps = 0.0; // the SDK's defaults for the resolution
        TrackConfig.max_bitrate_bps = 0;
        TrackConfig.codec = WebRTCVideo::ToLkCodec(Codec);
        // ADR 0017 W11: off engine to engine (the SDK's own default is on); a host codec refuses it anyway.
        TrackConfig.simulcast = 0;
        TrackConfig.source = LkVideoSourceCamera;
        // Blocks for one signalling round trip, here on the video worker.
        Result = Ffi.lk_video_track_create(Link->ClientHandle, &TrackConfig, &Handle);
        if (Result.code == 602 && Codec != EO3DVideoCodec::VP8)
        {
            // livekit_ffi.h: 602 "codec not available". VP8 is in every build.
            O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC video: LiveKit cannot send %ls (%ls); sending VP8 instead.",
                WebRTCVideo::LexCodec(Codec), *Ffi.TakeMessage(Result));
            Codec = EO3DVideoCodec::VP8;
            VideoCodec.store(static_cast<uint8>(Codec));
            Link->bVideoNativeFrames.store(HostVideoCodecs.IsValid() && HostVideoCodecs->HasEncoder(Codec));
            continue;
        }
        break;
    }

    if (Result.code != 0 || !Handle)
    {
        VideoTrackRetryTime.Add(StreamLabel, NowSec + VideoTrackRetryIntervalSec);
        const FString Message = Ffi.TakeMessage(Result);
        int64 Suppressed = 0;
        if (WebRTCVideoTrackLog.ShouldLog(Suppressed))
        {
            O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC video: could not publish track '%ls' (%dx%d, code=%d): %ls; %lld similar since the last warning",
                *StreamLabel, Width, Height, Result.code, *Message, Suppressed);
        }
        return nullptr;
    }

    VideoTrackRetryTime.Remove(StreamLabel);
    FVideoTrack& Track = VideoTracks.Add(StreamLabel);
    Track.Handle = Handle;
    Track.Width = Width;
    Track.Height = Height;
    Track.bNative = HostVideoCodecs.IsValid() && HostVideoCodecs->HasEncoder(Codec);
    O3D_LOG(LogO3DWebRTCSender, Log, "Published video track '%ls' (%dx%d, %ls)", *StreamLabel, Width, Height, WebRTCVideo::LexCodec(Codec));
    return &Track;
}

void FO3DWebRTCSender::DestroyVideoTrack(const FString& StreamLabel)
{
    FVideoTrack Track;
    if (!VideoTracks.RemoveAndCopyValue(StreamLabel, Track) || !Track.Handle)
    {
        return;
    }
    const LkResult Result = Ffi.lk_video_track_destroy(Track.Handle);
    if (Result.code != 0)
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "Failed to destroy video track '%ls' (code=%d): %ls", *StreamLabel, Result.code, *Ffi.TakeMessage(Result));
    }
}

void FO3DWebRTCSender::DrainVideoQueue()
{
    TArray<FWebRTCSenderLink::FPendingVideoFrame> Drained;
    {
        FScopeLock Lock(&Link->VideoQueueMutex);
        Drained = MoveTemp(Link->VideoQueue);
        Link->VideoQueue.Reset();
    }
    Link->VideoFramesDropped.fetch_add(Drained.Num());
}

bool FO3DWebRTCSender::WaitForVideoIdleForTesting(double TimeoutSeconds) const
{
    const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
    do
    {
        bool bEmpty = false;
        {
            FScopeLock Lock(&Link->VideoQueueMutex);
            bEmpty = Link->VideoQueue.Num() == 0;
        }
        if (bEmpty && !bVideoWorkerBusy.load())
        {
            return true;
        }
        FPlatformProcess::YieldThread();
    }
    while (FPlatformTime::Seconds() < Deadline);
    return false;
}

FWebRTCVideoSendStats FO3DWebRTCSender::GetVideoStats() const
{
    FWebRTCVideoSendStats VideoStats;
    VideoStats.Submitted = Link->VideoFramesSubmitted.load();
    VideoStats.Captured = Link->VideoFramesCaptured.load();
    VideoStats.Dropped = Link->VideoFramesDropped.load();
    return VideoStats;
}

FO3DTransportResult FO3DWebRTCSender::ParseConfig(const FO3DTransportConfig& Config)
{
    const FString HostAddress = Config.Uri;
    if (HostAddress.IsEmpty())
    {
        O3D_LOG(LogO3DWebRTCSender, Verbose, "WebRTC host address not specified");
        return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("WebRTC sender: no LiveKit server address."));
    }

    // Automatically prepend the correct WebSocket protocol prefix
    RoomUrl = WebRTCUtils::PrependWebSocketProtocol(HostAddress);

    TokenManager = MakeUnique<FO3DTokenManager>(TokenFetcherFactory);

    FO3DTokenConfig TokenConfig;
    // From the options and Config.Secrets (WP-A1 PR 5a; they were FO3DTransportConfig fields).
    const WebRTCUtils::FTokenSettings TokenSettings = WebRTCUtils::ReadTokenSettings(Config);

    if (TokenSettings.bAutoFetch)
    {
        TokenConfig.Mode = EO3DTokenMode::AutoFetch;
        TokenConfig.EndpointUrl = TokenSettings.EndpointUrl;
        // Both sides read the room from `webrtc.room` (TRF-25); StreamId is not a room name.
        TokenConfig.RoomName = WebRTCUtils::ResolveRoomName(Config.AdvancedParams);
        TokenConfig.Identity = WebRTCUtils::MakeParticipantIdentity(TEXT("sender"));
        TokenConfig.Role = EO3DTokenRole::Publisher;
        TokenConfig.RefreshLeadTimeSec = TokenSettings.RefreshLeadTimeSec;
        // Declared secret, resolved into Config.Secrets by the component or source (ADR 0004).
        TokenConfig.EndpointAuth = WebRTCUtils::FindSecret(Config.Secrets, WebRTCUtils::TokenEndpointAuthOptionKey);

        if (TokenConfig.EndpointUrl.IsEmpty())
        {
            O3D_LOG(LogO3DWebRTCSender, Error, "Auto-fetch enabled but no token endpoint URL provided");
            return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("WebRTC sender: token auto-fetch is enabled but no token endpoint URL is set."));
        }

        if (TokenConfig.RoomName.IsEmpty())
        {
            O3D_LOG(LogO3DWebRTCSender, Error, "Auto-fetch enabled but no room set (transport option '%ls')", WebRTCUtils::RoomOptionKey);
            return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig,
                FString::Printf(TEXT("WebRTC sender: token auto-fetch is enabled but no room is set (transport option '%s')."), WebRTCUtils::RoomOptionKey));
        }

        O3D_LOG(LogO3DWebRTCSender, Log, "Token auto-fetch enabled: endpoint=%ls, room=%ls, identity=%ls",
            *O3DRedact::Url(TokenConfig.EndpointUrl), *TokenConfig.RoomName, *TokenConfig.Identity);
    }
    else
    {
        TokenConfig.Mode = EO3DTokenMode::Manual;
        TokenConfig.ManualToken = TokenSettings.ManualToken;

        if (TokenConfig.ManualToken.IsEmpty())
        {
            O3D_LOG(LogO3DWebRTCSender, Verbose, "WebRTC token not provided");
            return FO3DTransportResult::Error(EO3DTransportError::AuthFailed, TEXT("WebRTC sender: no LiveKit token (manual token mode)."));
        }

        O3D_LOG(LogO3DWebRTCSender, Log, "Manual token mode");
    }

    if (!TokenManager->Initialize(TokenConfig))
    {
        O3D_LOG(LogO3DWebRTCSender, Error, "Failed to initialize token manager");
        return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("WebRTC sender: the token settings were refused."));
    }

    bPreferLossyData = O3DTransportOptions::GetBool(Config.AdvancedParams, WebRTCUtils::PreferLossyOptionKey, /*Default=*/false);

    const FString CodecValue = O3DTransportOptions::GetString(Config.AdvancedParams, WebRTCVideo::CodecOptionKey);
    if (!WebRTCVideo::ParseCodecChoice(CodecValue, VideoCodecChoice))
    {
        O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC sender: unknown %ls '%ls'; using auto.", WebRTCVideo::CodecOptionKey, *CodecValue);
    }
    bLossyCapabilities.store(bPreferLossyData);

    return FO3DTransportResult::Ok();
}

#endif // O3D_WITH_TRANSPORT_WEBRTC
