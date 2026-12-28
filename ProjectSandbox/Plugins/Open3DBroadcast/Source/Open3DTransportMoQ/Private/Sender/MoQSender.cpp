// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_MOQ // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "Sender/MoQSender.h"
#include "O3DRedact.h"

#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/ScopeLock.h"
#include "O3DAudioFrameCodec.h"
#include "O3DPerformanceMetrics.h"
#include "O3DSinkAudioEncoder.h"
#include "O3DUnifiedMessage.h"
#include "Shared/MoQHandles.h"
#include "Shared/MoQHelpers.h"
#include "Shared/MoQSessionWrapper.h"
#include "Shared/MoQTypes.h"
#include "O3DEngineCompat.h"

THIRD_PARTY_INCLUDES_START
#include "o3ds/model.h"
THIRD_PARTY_INCLUDES_END

#include <vector>

DEFINE_LOG_CATEGORY(LogO3DMoQSender);

// Use constants from MoQHelpers
using namespace MoQHelpers;

namespace O3DMoQSenderPrivate
{
	/** Idle wait of the worker; an Enqueue wakes it earlier. */
	constexpr uint32 IdleWaitMs = 100;
	constexpr uint32 PausedWaitMs = 5;
	/** Wait before control the uplink could not take is tried again, when nothing else wakes the worker. */
	constexpr uint32 HeldControlWaitMs = 20;

	const TCHAR* TrackLabel(EO3DSendItemKind Kind)
	{
		switch (Kind)
		{
		case EO3DSendItemKind::Control: return TEXT("control");
		case EO3DSendItemKind::Audio: return TEXT("audio");
		case EO3DSendItemKind::Video: return TEXT("video");
		default: return TEXT("mocap");
		}
	}

	/** True for at most one caller per Interval (any thread). */
	bool ClaimLogSlot(std::atomic<double>& Last, double Interval)
	{
		const double Now = FPlatformTime::Seconds();
		double Previous = Last.load();
		return (Now - Previous) >= Interval && Last.compare_exchange_strong(Previous, Now);
	}
}

FO3DMoQSender::FO3DMoQSender()
	// The cycle counter differs per instance and per run, so many senders do not retry in lockstep.
	: FO3DMoQSender(FMoQFfiApi::GetProduction(), nullptr, FPlatformTime::Cycles64())
{
}

FO3DMoQSender::FO3DMoQSender(FMoQFfiApiRef InApi, TFunction<double()> InClock, uint64 InJitterSeed)
	: Api(MoveTemp(InApi))
	, Clock(MoveTemp(InClock))
	, JitterSeed(InJitterSeed)
	, Queue(MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>())
	// The audio track carries bare audio payloads (O3DAudio::SerializeForTransport), not envelopes.
	, PublishState(MakeShared<FO3DAudioPublishState, ESPMode::ThreadSafe>(Queue, EO3DAudioWireFormat::AudioPayload))
	, Context(FO3DRuntimeContext::Default())
	, TransportMetrics(Context->GetMetrics().AcquireTransportMetrics(TEXT("MoQ")))
	, SenderMetrics(Context->GetMetrics().AcquireSenderMetrics(TEXT("MoQ sender")))
{
	CachedState = MOQ_STATE_DISCONNECTED;
}

double FO3DMoQSender::NowSeconds() const
{
	return Clock ? Clock() : FPlatformTime::Seconds();
}

FO3DMoQSender::~FO3DMoQSender()
{
	Stop();
}

FO3DMoQSender::ETrack FO3DMoQSender::TrackOf(EO3DSendItemKind Kind)
{
	switch (Kind)
	{
	case EO3DSendItemKind::Audio: return ETrack::Audio;
	case EO3DSendItemKind::Control: return ETrack::Control;
	case EO3DSendItemKind::Video: return ETrack::Video;
	default: return ETrack::Mocap;
	}
}

bool FO3DMoQSender::ParseOptions(const FO3DTransportConfig& Config, FString& OutError)
{
	Options.RelayUrl = ResolveRelayUrl(Config);
	if (Options.RelayUrl.IsEmpty())
	{
		OutError = TEXT("Relay URL is required (set Uri or relay_url advanced parameter)");
		return false;
	}

	Options.RelayToken = ResolveRelayToken(Config);
	if (!BuildConnectUrl(Options.RelayUrl, Options.RelayToken, Options.ConnectUrl, OutError))
	{
		return false;
	}

	// Build separate namespaces for mocap and audio tracks
	Options.MocapNamespace = BuildDefaultMocapNamespace(Config);
	Options.AudioNamespace = BuildDefaultAudioNamespace(Config);
	Options.ControlNamespace = BuildDefaultControlNamespace(Config);
	Options.VideoNamespace = BuildDefaultVideoNamespace(Config);
	Options.TrackName = BuildDefaultTrackName(Config);

	if (Options.MocapNamespace.IsEmpty() || Options.TrackName.IsEmpty())
	{
		OutError = TEXT("Unable to derive track namespace/name");
		return false;
	}

	if (!ValidateNamespaceFields(Options.MocapNamespace, TEXT("mocap"), OutError)
		|| !ValidateNamespaceFields(Options.AudioNamespace, TEXT("audio"), OutError)
		|| !ValidateNamespaceFields(Options.ControlNamespace, TEXT("control"), OutError)
		|| !ValidateNamespaceFields(Options.VideoNamespace, TEXT("video"), OutError))
	{
		return false;
	}

	Options.DeliveryMode = ResolveDeliveryMode(Config);
	Options.MaxQueueBytes = ResolveQueueBytes(Config);
	Options.ConnectTimeoutSeconds = ResolveConnectTimeoutSeconds(Config);

	O3D_LOG(LogO3DMoQSender, Log, "MoQ sender configured: Relay=%ls MocapTrack=%ls/%ls AudioTrack=%ls/%ls ControlTrack=%ls/%ls VideoTrack=%ls/%ls Mode=%ls Queue=%llu bytes ConnectTimeout=%.1fs",
		*O3DRedact::Url(Options.RelayUrl),
		*Options.MocapNamespace,
		*Options.TrackName,
		*Options.AudioNamespace,
		*Options.TrackName,
		*Options.ControlNamespace,
		*Options.TrackName,
		*Options.VideoNamespace,
		*Options.TrackName,
		Options.DeliveryMode == MOQ_DELIVERY_STREAM ? TEXT("stream") : TEXT("datagram"),
		Options.MaxQueueBytes,
		Options.ConnectTimeoutSeconds);

	return true;
}

FO3DTransportResult FO3DMoQSender::Initialize(const FO3DTransportConfig& Config)
{
	if (bRunning)
	{
		O3D_LOG(LogO3DMoQSender, Warning, "MoQ sender Initialize called while running");
		return FO3DTransportResult::Error(EO3DTransportError::Internal, TEXT("MoQ sender Initialize() while running; Stop() it first."));
	}

	FString Error;
	if (!ParseOptions(Config, Error))
	{
		O3D_LOG(LogO3DMoQSender, Error, "MoQ sender configuration invalid: %ls", *Error);
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, FString::Printf(TEXT("MoQ sender configuration invalid: %s"), *Error));
	}

	if (!Session.IsValid())
	{
		Session = MakeShared<FMoQSessionWrapper, ESPMode::ThreadSafe>(Api);
	}

	const FMoQResult InitResult = Session->Initialize(Options.RelayUrl, Options.RelayToken);
	if (!InitResult.IsOk())
	{
		O3D_LOG(LogO3DMoQSender, Error, "Failed to initialize MoQ session: %ls", *InitResult.Message);
		return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, FString::Printf(TEXT("Failed to initialize the MoQ session: %s"), *InitResult.Message));
	}

	if (!ConnectionDelegateHandle.IsValid())
	{
		ConnectionDelegateHandle = Session->OnConnectionStateChanged().AddRaw(this, &FO3DMoQSender::HandleConnectionStateChanged);
	}

	ActiveConfig = Config;
	ActiveAudioConfig = Config.Audio;
	Context = FO3DRuntimeContext::OrDefault(Config.Context);
	TransportMetrics = Context->GetMetrics().AcquireTransportMetrics(TEXT("MoQ"));
	if (!Context->ResolveSenderMetrics(Config.SenderMetrics, TEXT("MoQ sender"), SenderMetrics))
	{
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("MoQ sender: the sender metrics handle belongs to another runtime context."));
	}
	SourceGuid = FGuid::NewGuid();
	bAudioRequested = false;

	// queue_bytes is the byte limit of frames; audio, control and video have budgets of their own,
	// so a full frame budget never refuses them, and video never refuses the others (ADR 0007
	// item 7, ADR 0011, ADR 0016 item 9). RefuseNewest: the queue never discards what it accepted
	// (see the class comment).
	FO3DSendQueueLimits Limits;
	Limits.Mocap.MaxBytes = static_cast<int64>(Options.MaxQueueBytes);
	Limits.MocapOverflow = EO3DMocapOverflow::RefuseNewest;
	Limits.Audio.MaxBytes = AudioQueueBytes;
	Limits.Video.MaxBytes = VideoQueueBytes;
	Queue->SetLimits(Limits);
	// Not running, so no worker consumes the queue. Leftovers of a previous session are not counted.
	Queue->Empty();
	ResetStats();

	CachedState = MOQ_STATE_DISCONNECTED;
	bConnectInFlight = false;
	ConsecutiveFailures = 0;
	ResetPublisherRecovery();
	bDatagramRefusalLogged.store(false);
	LastConnectAttemptTimeSeconds = 0.0;
	NextConnectAttemptTimeSeconds = 0.0;
	LastErrorLogTimeSeconds = 0.0;
	LastControlErrorLogTimeSeconds = 0.0;
	LastDropLogTimeSeconds = 0.0;

	PublishState->GetSubjectSlot().Reset();

	bInitialized = true;
	PublishState->Open();
	return FO3DTransportResult::Ok();
}

FO3DTransportResult FO3DMoQSender::Start()
{
	if (!bInitialized)
	{
		O3D_LOG(LogO3DMoQSender, Warning, "MoQ sender Start called before Initialize");
		return FO3DTransportResult::Error(EO3DTransportError::NotRunning, TEXT("MoQ sender Start() before a successful Initialize()."));
	}

	if (bRunning)
	{
		return FO3DTransportResult::Ok();
	}

	if (!ConnectionDelegateHandle.IsValid() && Session.IsValid())
	{
		ConnectionDelegateHandle = Session->OnConnectionStateChanged().AddRaw(this, &FO3DMoQSender::HandleConnectionStateChanged);
	}

	PublishState->Open();

	if (!Worker.Start(TEXT("MoQSenderWorker"), [this]() { return RunWorkerIteration(); }, Queue))
	{
		O3D_LOG(LogO3DMoQSender, Error, "Failed to start MoQ sender worker thread");
		const FO3DTransportResult Result = FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("Failed to start the MoQ sender worker thread."));
		ConnectionState.End(EO3DConnectionState::Failed, Result);
		return Result;
	}

	bRunning = true;
	// Open the session before connecting: with a fake or fast FFI the CONNECTED state can arrive
	// (on the game thread) before AttemptConnect returns.
	ConnectionState.Begin(EO3DConnectionState::Connecting);
	if (!AttemptConnect())
	{
		O3D_LOG(LogO3DMoQSender, Error, "Initial MoQ connection attempt failed");
		bRunning = false;
		Worker.Stop();
		const FO3DTransportResult Result = FO3DTransportResult::Error(EO3DTransportError::ConnectFailed,
			FString::Printf(TEXT("The first MoQ connection attempt to %s failed."), *O3DRedact::Url(Options.RelayUrl)));
		ConnectionState.End(EO3DConnectionState::Failed, Result);
		return Result;
	}

	return FO3DTransportResult::Ok();
}

void FO3DMoQSender::Stop()
{
	// WP-S5 ordering: close the audio gate first (waits for in-flight submits), then stop the
	// worker, then release publishers and the session.
	PublishState->Close();

	if (!bInitialized && !bRunning)
	{
		ConnectionState.End(EO3DConnectionState::Idle);
		return;
	}

	bRunning = false;

	Worker.Stop();
	DrainQueue();
	DestroyAllPublishers();

	if (Session.IsValid())
	{
		if (ConnectionDelegateHandle.IsValid())
		{
			Session->OnConnectionStateChanged().Remove(ConnectionDelegateHandle);
			ConnectionDelegateHandle.Reset();
		}
		Session->Disconnect();
	}

	CachedState = MOQ_STATE_DISCONNECTED;
	bConnectInFlight = false;
	ResetPublisherRecovery();
	ConnectionState.End(EO3DConnectionState::Idle);
}

void FO3DMoQSender::ReportSessionLost(const FString& Reason)
{
	// Before the first connection the sender stays Connecting while it retries.
	if (ConnectionState.Get() == EO3DConnectionState::Connected)
	{
		ConnectionState.Set(EO3DConnectionState::Reconnecting, FO3DTransportResult::Error(EO3DTransportError::ConnectFailed, Reason));
	}
}

bool FO3DMoQSender::AttemptConnect()
{
	if (!Session.IsValid())
	{
		return false;
	}

	if (bConnectInFlight)
	{
		return true;
	}

	const double Now = NowSeconds();
	bConnectInFlight = true;
	LastConnectAttemptTimeSeconds = Now;

	// Each attempt runs on a fresh client and ends in CONNECTED or FAILED (TRF-11); Tick()
	// abandons it if neither arrives within Options.ConnectTimeoutSeconds.
	const FMoQResult Result = Session->Connect();
	if (!Result.IsOk())
	{
		bConnectInFlight = false;
		ConsecutiveFailures++;
		ScheduleReconnect(Now);
		O3D_LOG(LogO3DMoQSender, Warning, "moq_connect failed: %ls", *Result.Message);
		return false;
	}

	return true;
}

void FO3DMoQSender::ScheduleReconnect(double Now)
{
	NextConnectAttemptTimeSeconds = Now + ComputeBackoffDelaySeconds(ConsecutiveFailures, JitterSeed);
}

void FO3DMoQSender::HandleConnectTimeout(double Now)
{
	O3D_LOG(LogO3DMoQSender, Warning, "MoQ connect to %ls did not complete within %.1f s; retrying on a new client",
		*O3DRedact::Url(Options.RelayUrl), Options.ConnectTimeoutSeconds);

	if (Session.IsValid())
	{
		Session->AbandonConnect();
	}
	bConnectInFlight = false;
	CachedState = MOQ_STATE_FAILED;
	ConsecutiveFailures++;
	DestroyAllPublishers();
	ScheduleReconnect(Now);
	ReportSessionLost(TEXT("The MoQ connect attempt timed out."));
}

void FO3DMoQSender::HandleConnectionStateChanged(MoqConnectionState NewState)
{
	const bool bWasConnected = CachedState.Load() == MOQ_STATE_CONNECTED;
	CachedState = NewState;

	switch (NewState)
	{
	case MOQ_STATE_CONNECTED:
		bConnectInFlight = false;
		// ConsecutiveFailures is not reset here: only a session that stays up earns that (below).
		SessionConnectedTimeSeconds = NowSeconds();
		O3D_LOG(LogO3DMoQSender, Log, "Connected to MoQ relay %ls", *O3DRedact::Url(Options.RelayUrl));
		ResetPublisherRecovery();
		// The audio publisher is created only once CreateAudioSink was called. Control and video
		// are announced on every connect, not on the first cue or frame: a receiver can only
		// subscribe to an announced track, and an event sent before it subscribes is lost (ADR
		// 0011, ADR 0016 item 5). A publisher that cannot be created now is retried from Tick
		// with backoff.
		for (const ETrack Track : { ETrack::Mocap, ETrack::Audio, ETrack::Control, ETrack::Video })
		{
			if (IsTrackWanted(Track) && !EnsureTrackPublisher(Track))
			{
				SchedulePublisherRetry(Track, SessionConnectedTimeSeconds);
			}
		}
		Queue->Wake();
		ConnectionState.Set(EO3DConnectionState::Connected);
		break;

	case MOQ_STATE_CONNECTING:
		bConnectInFlight = true;
		break;

	case MOQ_STATE_FAILED:
	case MOQ_STATE_DISCONNECTED:
	{
		bConnectInFlight = false;
		const double Now = NowSeconds();
		const double UptimeSeconds = bWasConnected ? Now - SessionConnectedTimeSeconds : 0.0;
		const bool bEndedEarly = bWasConnected && UptimeSeconds < kMinStableSessionSeconds;
		if (bWasConnected && !bEndedEarly)
		{
			ConsecutiveFailures = 0;
		}
		if (NewState == MOQ_STATE_FAILED || bEndedEarly)
		{
			ConsecutiveFailures++;
		}
		const FString LossText = DescribeSessionLoss(NewState, Session.IsValid() ? Session->GetLastConnectError() : FString(), bEndedEarly, UptimeSeconds);
		if (bEndedEarly)
		{
			O3D_LOG(LogO3DMoQSender, Warning, "%ls", *LossText);
		}
		// The session drops its announce cache with the connection (TRF-8), so the publishers
		// created on reconnect announce their namespaces again.
		ResetPublisherRecovery();
		DestroyAllPublishers();
		ScheduleReconnect(Now);
		ReportSessionLost(LossText);
		break;
	}

	default:
		break;
	}
}

EO3DSendResult FO3DMoQSender::SendSerialized(FO3DSendPayload&& Payload)
{
	if (!bInitialized || !bRunning)
	{
		return EO3DSendResult::NotRunning;
	}

	const int32 Len = Payload.Bytes.Num();
	if (Len <= 0)
	{
		return EO3DSendResult::Invalid;
	}

	// No NotConnected: frames queue while the session (re)connects and the worker publishes or
	// drops them. The payload's bytes move into the queue without a copy.
	return EnqueueFrame(MoveTemp(Payload.Bytes), MoveTemp(Payload.Subject), Payload.CaptureTimeSec, Payload.bFullSync);
}

/**
 * Enqueues an already-serialized frame for the worker. CaptureTimestampSec is the time the caller
 * embedded in the bytes, so the enqueue-to-publish latency reflects true capture time.
 */
EO3DSendResult FO3DMoQSender::EnqueueFrame(TArray<uint8>&& Bytes, FString SubjectName, double CaptureTimestampSec, bool bFullSync)
{
	if (!SubjectName.IsEmpty())
	{
		PublishState->GetSubjectSlot().Set(SubjectName);
	}

	const int32 Len = Bytes.Num();
	const EO3DSendResult Result = Queue->Enqueue(FO3DSendItem::MakeMocap(MoveTemp(Bytes), MoveTemp(SubjectName), CaptureTimestampSec, bFullSync));
	if (Result == EO3DSendResult::TooLarge)
	{
		return Result; // WP-R3 (TR-7): the caller reports it; only a full queue is a drop.
	}
	if (Result != EO3DSendResult::Queued)
	{
		DroppedFrames.fetch_add(1);
		if (O3DMoQSenderPrivate::ClaimLogSlot(LastDropLogTimeSeconds, kDropLogIntervalSeconds))
		{
			O3D_LOG(LogO3DMoQSender, Warning, "MoQ sender queue overflow (limit=%llu bytes); dropping mocap frame", Options.MaxQueueBytes);
		}
		return Result;
	}

	return EO3DSendResult::Queued;
}

/**
 * Control (ADR 0011): the envelope goes out on its own track, through the same worker queue as
 * mocap but with a cap of its own, so it never blocks. It is not a frame: no frame, byte or drop
 * counters move. Refused with NotConnected (and retried by the control publisher) until the
 * control track is announced. MoQ gives no ordering across tracks, so control is not ordered
 * against the frames around it.
 */
EO3DSendResult FO3DMoQSender::SendControl(const uint8* Envelope, int32 Len)
{
	if (!bInitialized || !bRunning)
	{
		return EO3DSendResult::NotRunning;
	}
	TConstArrayView<uint8> Payload;
	if (!O3DS::TryGetControlPayload(Envelope, Len, Payload))
	{
		return EO3DSendResult::Invalid;
	}
	if (!IsPublisherReady(ETrack::Control))
	{
		return EO3DSendResult::NotConnected;
	}
	if (bControlHeld.load())
	{
		return EO3DSendResult::DroppedBackpressure; // the uplink is behind; the control publisher retries
	}
	return Queue->Enqueue(FO3DSendItem::MakeControl(TArray<uint8>(Envelope, Len)));
}

void FO3DMoQSender::Tick(float /*DeltaSeconds*/)
{
	if (!bRunning)
	{
		return;
	}

	const double Now = NowSeconds();
	if (bConnectInFlight && CachedState.Load() != MOQ_STATE_CONNECTED
		&& (Now - LastConnectAttemptTimeSeconds) >= Options.ConnectTimeoutSeconds)
	{
		HandleConnectTimeout(Now);
	}

	const MoqConnectionState State = CachedState.Load();
	if ((State == MOQ_STATE_DISCONNECTED || State == MOQ_STATE_FAILED) && !bConnectInFlight
		&& Now >= NextConnectAttemptTimeSeconds)
	{
		AttemptConnect();
	}
	else if (State == MOQ_STATE_CONNECTED && Session.IsValid())
	{
		RecoverPublishers(Now);
	}
}

void FO3DMoQSender::ResetPublisherRecovery()
{
	for (FPublisherRecovery& Recovery : PublisherRecovery)
	{
		Recovery.bRefused.store(false);
		Recovery.bPublished.store(false);
		Recovery.ConsecutiveFailures = 0;
		Recovery.NextAttemptTimeSeconds = 0.0;
		Recovery.LastRefusalLogTimeSeconds = 0.0;
		Recovery.bRefusalLogged = false;
	}
}

void FO3DMoQSender::SchedulePublisherRetry(ETrack Track, double Now)
{
	FPublisherRecovery& Recovery = PublisherRecovery[static_cast<int32>(Track)];
	++Recovery.ConsecutiveFailures;
	// The track index salts the seed so the tracks do not retry in step.
	Recovery.NextAttemptTimeSeconds = Now + ComputeBackoffDelaySeconds(Recovery.ConsecutiveFailures, JitterSeed ^ (static_cast<uint64>(Track) + 1ull));
}

void FO3DMoQSender::RecoverPublishers(double Now)
{
	for (const ETrack Track : { ETrack::Mocap, ETrack::Audio, ETrack::Control, ETrack::Video })
	{
		const int32 Index = static_cast<int32>(Track);
		FPublisherRecovery& Recovery = PublisherRecovery[Index];
		if (Recovery.bRefused.exchange(false))
		{
			FString Reason;
			{
				FScopeLock Lock(&RefusalMutex);
				Reason = MoveTemp(RefusalReasons[Index]);
				RefusalReasons[Index].Reset();
			}
			// A success from before the refusal must not reset the backoff below.
			Recovery.bPublished.store(false);
			DestroyTrackPublisher(Track);
			Session->MarkNamespaceRefused(NamespaceOf(Track));
			SchedulePublisherRetry(Track, Now);
			if (!Recovery.bRefusalLogged || (Now - Recovery.LastRefusalLogTimeSeconds) >= kErrorLogIntervalSeconds)
			{
				Recovery.bRefusalLogged = true;
				Recovery.LastRefusalLogTimeSeconds = Now;
				O3D_LOG(LogO3DMoQSender, Error, "MoQ relay refused publishing to %ls: %ls; the relay token may be subscribe-only. Announcing again in %.1f s.",
					*NamespaceOf(Track), *Reason, Recovery.NextAttemptTimeSeconds - Now);
			}
			continue;
		}

		if (Recovery.bPublished.exchange(false))
		{
			Recovery.ConsecutiveFailures = 0;
		}
		if (IsTrackWanted(Track) && !GetPublisher(Track).IsValid() && Now >= Recovery.NextAttemptTimeSeconds && !EnsureTrackPublisher(Track))
		{
			SchedulePublisherRetry(Track, Now);
		}
	}
}

bool FO3DMoQSender::IsTrackWanted(ETrack Track) const
{
	return Track != ETrack::Audio || bAudioRequested;
}

const FString& FO3DMoQSender::NamespaceOf(ETrack Track) const
{
	switch (Track)
	{
	case ETrack::Audio: return Options.AudioNamespace;
	case ETrack::Control: return Options.ControlNamespace;
	case ETrack::Video: return Options.VideoNamespace;
	default: return Options.MocapNamespace;
	}
}

bool FO3DMoQSender::EnsureTrackPublisher(ETrack Track)
{
	switch (Track)
	{
	case ETrack::Audio: return EnsureAudioPublisher();
	case ETrack::Control: return EnsureControlPublisher();
	case ETrack::Video: return EnsureVideoPublisher();
	default: return EnsurePublisher();
	}
}

void FO3DMoQSender::DestroyTrackPublisher(ETrack Track)
{
	switch (Track)
	{
	case ETrack::Audio: DestroyAudioPublisher(); break;
	case ETrack::Control: DestroyControlPublisher(); break;
	case ETrack::Video: DestroyVideoPublisher(); break;
	default: DestroyPublisher(); break;
	}
}

void FO3DMoQSender::DestroyAllPublishers()
{
	DestroyPublisher();
	DestroyAudioPublisher();
	DestroyControlPublisher();
	DestroyVideoPublisher();
}

FO3DTransportStats FO3DMoQSender::GetStats() const
{
	const FO3DSendQueueStats QueueStats = Queue->GetStats();
	FO3DTransportStats Copy;
	Copy.FramesSent = FramesSent.load();
	Copy.BytesSent = BytesSent.load();
	Copy.DroppedFrames = DroppedFrames.load();
	Copy.SendErrors = SendErrors.load();
	Copy.PendingFrames = QueueStats.Mocap.PendingItems;
	Copy.PendingBytes = QueueStats.GetPendingBytes();
	{
		FScopeLock Lock(&LatencyMutex);
		if (LatencyStats.Samples > 0)
		{
			Copy.AverageLatencyMs = LatencyStats.TotalLatencyMs / static_cast<double>(LatencyStats.Samples);
			Copy.MaxLatencyMs = LatencyStats.MaxLatencyMs;
		}
	}
	Copy.State = ConnectionState.Get();
	return Copy;
}

bool FO3DMoQSender::IsPublisherReady(ETrack Track) const
{
	if (!bRunning || CachedState.Load() != MOQ_STATE_CONNECTED)
	{
		return false;
	}
	return GetPublisher(Track).IsValid();
}

TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> FO3DMoQSender::GetPublisher(ETrack Track) const
{
	FScopeLock Lock(&PublisherMutex);
	switch (Track)
	{
	case ETrack::Audio:
		return AudioPublisherHandle;
	case ETrack::Control:
		return ControlPublisherHandle;
	case ETrack::Video:
		return VideoPublisherHandle;
	default:
		return MocapPublisherHandle;
	}
}

bool FO3DMoQSender::EnsurePublisher()
{
	if (!Session.IsValid())
	{
		return false;
	}

	if (GetPublisher(ETrack::Mocap).IsValid())
	{
		return true;
	}

	FMoQPublisherConfig Config;
	Config.Namespace = Options.MocapNamespace;
	Config.TrackName = Options.TrackName;
	Config.DeliveryMode = Options.DeliveryMode;

	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> NewPublisher;
	const FMoQResult Result = Session->CreatePublisher(Config, NewPublisher);
	if (!Result.IsOk())
	{
		const double Now = FPlatformTime::Seconds();
		if ((Now - LastErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQSender, Warning, "Failed to create MoQ mocap publisher: %ls", *Result.Message);
		}
		return false;
	}

	{
		FScopeLock Lock(&PublisherMutex);
		MocapPublisherHandle = NewPublisher;
	}
	O3D_LOG(LogO3DMoQSender, Log, "MoQ mocap track announced: %ls/%ls", *Options.MocapNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQSender::EnsureAudioPublisher()
{
	if (!Session.IsValid())
	{
		return false;
	}

	if (GetPublisher(ETrack::Audio).IsValid())
	{
		return true;
	}

	FMoQPublisherConfig Config;
	Config.Namespace = Options.AudioNamespace;
	Config.TrackName = Options.TrackName;
	// Audio uses stream mode for reliable delivery
	Config.DeliveryMode = MOQ_DELIVERY_STREAM;

	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> NewPublisher;
	const FMoQResult Result = Session->CreatePublisher(Config, NewPublisher);
	if (!Result.IsOk())
	{
		const double Now = FPlatformTime::Seconds();
		if ((Now - LastErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQSender, Warning, "Failed to create MoQ audio publisher: %ls", *Result.Message);
		}
		return false;
	}

	{
		FScopeLock Lock(&PublisherMutex);
		AudioPublisherHandle = NewPublisher;
	}
	O3D_LOG(LogO3DMoQSender, Log, "MoQ audio track announced: %ls/%ls", *Options.AudioNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQSender::EnsureControlPublisher()
{
	if (!Session.IsValid())
	{
		return false;
	}

	if (GetPublisher(ETrack::Control).IsValid())
	{
		return true;
	}

	FMoQPublisherConfig Config;
	Config.Namespace = Options.ControlNamespace;
	Config.TrackName = Options.TrackName;
	// Control uses stream mode whatever the mocap delivery mode: a cue must not be a datagram.
	Config.DeliveryMode = MOQ_DELIVERY_STREAM;

	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> NewPublisher;
	const FMoQResult Result = Session->CreatePublisher(Config, NewPublisher);
	if (!Result.IsOk())
	{
		const double Now = FPlatformTime::Seconds();
		if ((Now - LastControlErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastControlErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQSender, Warning, "Failed to create MoQ control publisher: %ls", *Result.Message);
		}
		return false;
	}

	{
		FScopeLock Lock(&PublisherMutex);
		ControlPublisherHandle = NewPublisher;
	}
	O3D_LOG(LogO3DMoQSender, Log, "MoQ control track announced: %ls/%ls", *Options.ControlNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQSender::EnsureVideoPublisher()
{
	if (!Session.IsValid())
	{
		return false;
	}

	if (GetPublisher(ETrack::Video).IsValid())
	{
		return true;
	}

	FMoQPublisherConfig Config;
	Config.Namespace = Options.VideoNamespace;
	Config.TrackName = Options.TrackName;
	// Stream mode whatever the mocap delivery mode: an access unit is larger than a datagram (ADR 0016 item 5).
	Config.DeliveryMode = MOQ_DELIVERY_STREAM;

	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> NewPublisher;
	const FMoQResult Result = Session->CreatePublisher(Config, NewPublisher);
	if (!Result.IsOk())
	{
		const double Now = FPlatformTime::Seconds();
		if ((Now - LastErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQSender, Warning, "Failed to create MoQ video publisher: %ls", *Result.Message);
		}
		return false;
	}

	{
		FScopeLock Lock(&PublisherMutex);
		VideoPublisherHandle = NewPublisher;
	}
	O3D_LOG(LogO3DMoQSender, Log, "MoQ video track announced: %ls/%ls", *Options.VideoNamespace, *Options.TrackName);
	return true;
}

void FO3DMoQSender::DestroyPublisher()
{
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> Old;
	{
		FScopeLock Lock(&PublisherMutex);
		Old = MoveTemp(MocapPublisherHandle);
		MocapPublisherHandle.Reset();
	}
	// Released outside the lock. If the worker is mid-publish it holds a snapshot, and the
	// publisher is destroyed when that snapshot goes out of scope.
	Old.Reset();
}

void FO3DMoQSender::DestroyAudioPublisher()
{
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> Old;
	{
		FScopeLock Lock(&PublisherMutex);
		Old = MoveTemp(AudioPublisherHandle);
		AudioPublisherHandle.Reset();
	}
	Old.Reset();
}

void FO3DMoQSender::DestroyControlPublisher()
{
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> Old;
	{
		FScopeLock Lock(&PublisherMutex);
		Old = MoveTemp(ControlPublisherHandle);
		ControlPublisherHandle.Reset();
	}
	Old.Reset();
}

void FO3DMoQSender::DestroyVideoPublisher()
{
	TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> Old;
	{
		FScopeLock Lock(&PublisherMutex);
		Old = MoveTemp(VideoPublisherHandle);
		VideoPublisherHandle.Reset();
	}
	Old.Reset();
}

void FO3DMoQSender::DrainQueue()
{
	// Worker joined: this thread is the queue's only consumer. Frames discarded here count as
	// dropped, as before WP-A1 PR 4e; audio and control do not (they are not frames).
	check(!Worker.IsRunning());
	DroppedFrames.fetch_add(Queue->Empty());
	HeldControl.Reset();
	bControlHeld.store(false);
	bVideoAwaitingKeyframe = false;
}

void FO3DMoQSender::SetWorkerPausedForTesting(bool bPaused)
{
	const int64 Before = PausedIterations.load();
	bWorkerPausedForTesting.store(bPaused);
	Queue->Wake();
	if (!bPaused)
	{
		return;
	}
	// An iteration that started before the store may still dequeue; the next one sees the flag.
	const double Deadline = FPlatformTime::Seconds() + 5.0;
	while (Worker.IsRunning() && PausedIterations.load() == Before && FPlatformTime::Seconds() < Deadline)
	{
		FPlatformProcess::YieldThread();
	}
}

EMoQErrorCode FO3DMoQSender::PublishItem(const FO3DSendItem& Item)
{
	const ETrack Track = TrackOf(Item.Kind);
	// TRF-9: publish on a snapshot taken under PublisherMutex, never on the shared member.
	const TSharedPtr<FMoQPublisherHandle, ESPMode::ThreadSafe> Publisher = GetPublisher(Track);
	if (!Publisher.IsValid() || !Publisher->IsValid())
	{
		return EMoQErrorCode::NotConnected;
	}

	// Audio, control and video use stream mode; mocap uses the configured mode.
	const bool bControl = Track == ETrack::Control;
	const MoqDeliveryMode DeliveryMode = Track == ETrack::Mocap ? Options.DeliveryMode : MOQ_DELIVERY_STREAM;

	const FMoQResult Wrapped = Publisher->Publish(Item.Bytes.GetData(), Item.Bytes.Num(), DeliveryMode);
	if (Wrapped.Code == EMoQErrorCode::Backlogged)
	{
		// The uplink is slower than what is published. The track and the session are good, so
		// nothing is announced again: the item is late already and what follows it is fresher.
		if (Track == ETrack::Mocap)
		{
			DroppedFrames.fetch_add(1);
			SenderMetrics->RecordTransportFrameDropped();
		}
		// Control is not lost: the worker holds it and tries again.
		if (!bControl && O3DMoQSenderPrivate::ClaimLogSlot(LastDropLogTimeSeconds, kDropLogIntervalSeconds))
		{
			O3D_LOG(LogO3DMoQSender, Warning, "The connection to the MoQ relay is too slow for what is sent; dropping %ls until it catches up. Lower the video bitrate if this continues.",
				O3DMoQSenderPrivate::TrackLabel(Item.Kind));
		}
		return Wrapped.Code;
	}
	if (!Wrapped.IsOk())
	{
		// Not a payload moq-ffi rejects (InvalidArgument), not a session that has ended
		// (NotConnected: the publisher died with it, and the session's end, which may not have
		// reached the game thread yet, brings the reconnect; moq_ffi.h, moq_publish_data), and the
		// session is up: the relay refused or ended this track's namespace, or the publisher is
		// otherwise dead. Tick drops it and announces again; the worker only leaves the reason and
		// a flag (the reason first, under the lock Tick takes to read it).
		FPublisherRecovery& Recovery = PublisherRecovery[static_cast<int32>(Track)];
		if (Wrapped.Code != EMoQErrorCode::InvalidArgument && Wrapped.Code != EMoQErrorCode::NotConnected
			&& CachedState.Load() == MOQ_STATE_CONNECTED && !Recovery.bRefused.load())
		{
			FScopeLock Lock(&RefusalMutex);
			RefusalReasons[static_cast<int32>(Track)] = RedactConnectSecrets(Wrapped.Message, Options.ConnectUrl, Options.RelayToken);
			Recovery.bRefused.store(true);
		}
		SendErrors.fetch_add(1);
		if (Wrapped.Code == EMoQErrorCode::InvalidArgument && DeliveryMode == MOQ_DELIVERY_DATAGRAM)
		{
			// moq_publish_data refuses a payload that does not fit one datagram (1127 bytes at
			// most) and the track keeps working (moq_ffi.h). No retry makes the frame fit, so it
			// is said once, as an Error, instead of as a warning every few seconds.
			if (!bDatagramRefusalLogged.exchange(true))
			{
				O3D_LOG(LogO3DMoQSender, Error, "MoQ datagram delivery refused a %d-byte frame: %ls. Frames this large are not sent in datagram mode; set Delivery Mode to Stream (delivery_mode=stream).",
					Item.Bytes.Num(), *RedactConnectSecrets(Wrapped.Message, Options.ConnectUrl, Options.RelayToken));
			}
		}
		else if (O3DMoQSenderPrivate::ClaimLogSlot(bControl ? LastControlErrorLogTimeSeconds : LastErrorLogTimeSeconds, kErrorLogIntervalSeconds))
		{
			// moq-ffi's text could quote the connect URL; this runs on the worker, which reads Options, not the session.
			O3D_LOG(LogO3DMoQSender, Warning, "moq_publish_data failed for %ls: %ls", O3DMoQSenderPrivate::TrackLabel(Item.Kind),
				*RedactConnectSecrets(Wrapped.Message, Options.ConnectUrl, Options.RelayToken));
		}
		if (Track == ETrack::Mocap)
		{
			DroppedFrames.fetch_add(1);
		}
		return Wrapped.Code;
	}

	PublisherRecovery[static_cast<int32>(Track)].bPublished.store(true);
	if (Track == ETrack::Audio || Track == ETrack::Video)
	{
		BytesSent.fetch_add(Item.Bytes.Num());
		return EMoQErrorCode::Ok;
	}
	if (bControl)
	{
		return EMoQErrorCode::Ok;
	}

	FramesSent.fetch_add(1);
	BytesSent.fetch_add(Item.Bytes.Num());
	// WP-R3: published, not queued.
	SenderMetrics->RecordBytesSent(static_cast<uint64>(Item.Bytes.Num()));
	TransportMetrics->RecordFrameSent(static_cast<uint64>(Item.Bytes.Num()));
	const double LatencyMs = (FPlatformTime::Seconds() - Item.CaptureTimeSec) * 1000.0;
	FScopeLock Lock(&LatencyMutex);
	LatencyStats.TotalLatencyMs += LatencyMs;
	LatencyStats.Samples++;
	LatencyStats.MaxLatencyMs = FMath::Max(LatencyStats.MaxLatencyMs, LatencyMs);
	return EMoQErrorCode::Ok;
}

void FO3DMoQSender::RetryHeldControl()
{
	while (HeldControl.Num() > 0)
	{
		if (!IsPublisherReady(ETrack::Control))
		{
			HeldControl.Reset(); // the session ended: dropped, as anything queued is
			break;
		}
		if (PublishItem(HeldControl[0]) == EMoQErrorCode::Backlogged)
		{
			break;
		}
		HeldControl.RemoveAt(0);
	}
	bControlHeld.store(HeldControl.Num() > 0);
}

uint32 FO3DMoQSender::RunWorkerIteration()
{
	using namespace O3DMoQSenderPrivate;

	if (bWorkerPausedForTesting.load())
	{
		PausedIterations.fetch_add(1);
		return PausedWaitMs;
	}

	RetryHeldControl();

	FO3DSendItem Item;
	const bool bDequeued = Queue->Dequeue(Item);
	for (int32 Discarded = Queue->ConsumeMocapDiscarded(); Discarded > 0; --Discarded)
	{
		SenderMetrics->RecordTransportFrameDropped(); // WP-R3: evicted after it was accepted
	}
	if (!bDequeued)
	{
		return HeldControl.Num() > 0 ? HeldControlWaitMs : IdleWaitMs;
	}

	const bool bVideo = Item.Kind == EO3DSendItemKind::Video;
	if (bVideo && bVideoAwaitingKeyframe && !Item.bKeyframe)
	{
		return 0; // no decoder could use it; the sink already asks for a keyframe
	}

	if (!IsPublisherReady(TrackOf(Item.Kind)))
	{
		// Not connected, or the track not announced yet: this item is the oldest queued and is
		// dropped, so a reconnect never replays a stale backlog. Only frames are counted.
		if (Item.Kind == EO3DSendItemKind::Mocap)
		{
			DroppedFrames.fetch_add(1);
			SenderMetrics->RecordTransportFrameDropped();
		}
		if (bVideo)
		{
			bVideoAwaitingKeyframe = true;
			Queue->NoteVideoDiscarded();
		}
		return 0;
	}

	if (Item.Kind == EO3DSendItemKind::Control && HeldControl.Num() > 0)
	{
		HeldControl.Add(MoveTemp(Item)); // behind the ones that wait, to keep the order
		return 0;
	}

	const EMoQErrorCode Published = PublishItem(Item);
	if (bVideo)
	{
		bVideoAwaitingKeyframe = Published != EMoQErrorCode::Ok;
		if (bVideoAwaitingKeyframe)
		{
			Queue->NoteVideoDiscarded();
		}
	}
	else if (Item.Kind == EO3DSendItemKind::Control && Published == EMoQErrorCode::Backlogged)
	{
		HeldControl.Add(MoveTemp(Item));
		bControlHeld.store(true);
	}
	return 0;
}

void FO3DMoQSender::ResetStats()
{
	FramesSent.store(0);
	BytesSent.store(0);
	DroppedFrames.store(0);
	SendErrors.store(0);
	FScopeLock Lock(&LatencyMutex);
	LatencyStats = FLatencyStats();
}

// ─────────────────────────────────────────────────────────────────────────
// Audio Support (Phase 4)
// ─────────────────────────────────────────────────────────────────────────

TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> FO3DMoQSender::CreateAudioSink(const FO3DTransportAudioConfig& AudioConfig)
{
	FO3DTransportAudioConfig EffectiveConfig = ActiveAudioConfig;
	if (AudioConfig.bEnableAudio)
	{
		EffectiveConfig = AudioConfig;
	}

	EffectiveConfig.bEnableAudio = true;
	EffectiveConfig.NumChannels = FMath::Max(EffectiveConfig.NumChannels, 1);
	EffectiveConfig.SampleRate = FMath::Max(EffectiveConfig.SampleRate, 1);

	ActiveAudioConfig = EffectiveConfig;
	bAudioRequested = true;

	// Ensure audio publisher is created if connected
	if (CachedState.Load() == MOQ_STATE_CONNECTED)
	{
		EnsureAudioPublisher();
	}

	// Immutable snapshot for this sink's own encoders (TRF-10): one encoder per sink and
	// label, never reconfigured while in use.
	const FString SubjectFallback = ResolveAudioSubjectFallback();
	FO3DSinkAudioEncoder::FSettings EncoderSettings;
	EncoderSettings.Config = EffectiveConfig;
	EncoderSettings.DefaultStreamLabel = SubjectFallback;
	EncoderSettings.DefaultSubject = SubjectFallback;
	EncoderSettings.SourceGuid = SourceGuid;

	O3D_LOG(LogO3DMoQSender, Log, "MoQ audio sink created (codec=%ls, channels=%d, rate=%d)",
		O3DAudio::SelectCodec(EffectiveConfig) == O3DS::EUnifiedCodec::Opus ? TEXT("Opus") : TEXT("PCM16"),
		EffectiveConfig.NumChannels,
		EffectiveConfig.SampleRate);

	// The shared sink (ADR 0007 item 7): gate, per-sink encoders, bare audio payloads on the queue.
	return MakeShared<FO3DQueuedSenderAudioSink, ESPMode::ThreadSafe>(PublishState, EffectiveConfig, MoveTemp(EncoderSettings));
}

TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> FO3DMoQSender::CreateEncodedVideoSink()
{
	// The video publisher exists on every connect (ADR 0016 item 5); the sink only serializes and
	// queues what Open3DVideo encoded. Sinks handed out before Initialize never accept (epoch 0).
	return MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(PublishState, SourceGuid);
}

FString FO3DMoQSender::ResolveAudioSubjectFallback() const
{
	FString SubjectFallback = ActiveConfig.StreamId;
	if (SubjectFallback.IsEmpty())
	{
		SubjectFallback = Options.TrackName;
	}
	if (SubjectFallback.IsEmpty())
	{
		SubjectFallback = TEXT("moq");
	}
	return SubjectFallback;
}

#endif // O3D_WITH_TRANSPORT_MOQ
