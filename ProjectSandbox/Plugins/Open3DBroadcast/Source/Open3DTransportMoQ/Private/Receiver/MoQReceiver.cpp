// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_MOQ // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "Receiver/MoQReceiver.h"
#include "O3DRedact.h"

#include "HAL/PlatformTime.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/ScopeLock.h"
#include "Transport/O3DSerializedFrameConsumer.h"
#include "Shared/MoQHandles.h"
#include "Shared/MoQHelpers.h"
#include "Shared/MoQSessionWrapper.h"
#include "Shared/MoQTypes.h"
#include "O3DUnifiedMessage.h"
#include "O3DEngineCompat.h"

DEFINE_LOG_CATEGORY(LogO3DMoQReceiver);

// Use constants from MoQHelpers
using namespace MoQHelpers;

FO3DMoQReceiver::FO3DMoQReceiver()
	// The cycle counter differs per instance and per run, so many receivers do not retry in lockstep.
	: FO3DMoQReceiver(FMoQFfiApi::GetProduction(), nullptr, FPlatformTime::Cycles64())
{
}

FO3DMoQReceiver::FO3DMoQReceiver(FMoQFfiApiRef InApi, TFunction<double()> InClock, uint64 InJitterSeed)
	: Api(MoveTemp(InApi))
	, Clock(MoveTemp(InClock))
	, JitterSeed(InJitterSeed)
{
	CachedState = MOQ_STATE_DISCONNECTED;
	AliveFlag = MakeShared<FThreadSafeBool, ESPMode::ThreadSafe>(true);

	// Hand-off limits, as before WP-A1 PR 4e (16 MiB), per kind now: a burst on one track cannot
	// refuse another. Nothing queued is ever discarded.
	FO3DSendQueueLimits Limits;
	Limits.Mocap.MaxBytes = kMaxQueueBytes;
	Limits.MocapOverflow = EO3DMocapOverflow::RefuseNewest;
	Limits.Audio.MaxBytes = kMaxQueueBytes;
	Limits.Video.MaxBytes = kMaxQueueBytes;
	ReceiveQueue.SetLimits(Limits);
}

double FO3DMoQReceiver::NowSeconds() const
{
	return Clock ? Clock() : FPlatformTime::Seconds();
}

FO3DMoQReceiver::~FO3DMoQReceiver()
{
	// Mark as dead before cleanup to prevent pending callbacks from accessing this
	if (AliveFlag.IsValid())
	{
		*AliveFlag = false;
	}
	Stop();
}

bool FO3DMoQReceiver::ParseOptions(const FO3DTransportConfig& Config, FString& OutError)
{
	Options.RelayUrl = ResolveRelayUrl(Config);
	if (Options.RelayUrl.IsEmpty())
	{
		OutError = TEXT("Relay URL is required (set Uri or relay_url advanced parameter)");
		return false;
	}

	Options.RelayToken = ResolveRelayToken(Config);
	// Validation only, so a bad URL and token pair is InvalidConfig here; the session builds its own copy.
	FString ConnectUrl;
	if (!BuildConnectUrl(Options.RelayUrl, Options.RelayToken, ConnectUrl, OutError))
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

	Options.ConnectTimeoutSeconds = ResolveConnectTimeoutSeconds(Config);

	Options.StreamId = Config.StreamId;
	if (Options.StreamId.IsEmpty())
	{
		Options.StreamId = FString::Printf(TEXT("%s/%s"), *Options.MocapNamespace, *Options.TrackName);
	}

	O3D_LOG(LogO3DMoQReceiver, Log, "MoQ receiver configured: Relay=%ls MocapTrack=%ls/%ls AudioTrack=%ls/%ls StreamId=%ls",
		*O3DRedact::Url(Options.RelayUrl),
		*Options.MocapNamespace,
		*Options.TrackName,
		*Options.AudioNamespace,
		*Options.TrackName,
		*Options.StreamId);

	return true;
}

FO3DTransportResult FO3DMoQReceiver::Initialize(const FO3DTransportConfig& Config)
{
	if (bRunning)
	{
		O3D_LOG(LogO3DMoQReceiver, Warning, "MoQ receiver Initialize called while running");
		return FO3DTransportResult::Error(EO3DTransportError::Internal, TEXT("MoQ receiver Initialize() while running; Stop() it first."));
	}

	FString Error;
	if (!ParseOptions(Config, Error))
	{
		O3D_LOG(LogO3DMoQReceiver, Error, "MoQ receiver configuration invalid: %ls", *Error);
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, FString::Printf(TEXT("MoQ receiver configuration invalid: %s"), *Error));
	}

	if (!Session.IsValid())
	{
		Session = MakeShared<FMoQSessionWrapper, ESPMode::ThreadSafe>(Api);
	}

	const FMoQResult InitResult = Session->Initialize(Options.RelayUrl, Options.RelayToken);
	if (!InitResult.IsOk())
	{
		O3D_LOG(LogO3DMoQReceiver, Error, "Failed to initialize MoQ session: %ls", *InitResult.Message);
		return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, FString::Printf(TEXT("Failed to initialize the MoQ session: %s"), *InitResult.Message));
	}

	if (!ConnectionDelegateHandle.IsValid())
	{
		ConnectionDelegateHandle = Session->OnConnectionStateChanged().AddRaw(this, &FO3DMoQReceiver::HandleConnectionStateChanged);
	}

	ActiveConfig = Config;
	ActiveAudioConfig = Config.Audio;
	ResetStats();
	VideoRejects = O3DVideo::FParseRejectCounts();

	// The consumer gets Options.StreamId as its stream, as does the control sink (ADR 0011).
	FO3DReceiveDemuxSettings DemuxSettings = Demux.GetSettings();
	DemuxSettings.StreamId = Options.StreamId;
	Demux.SetSettings(DemuxSettings);
	Demux.ResetStats();

	// Drain any stale payloads
	ReceiveQueue.Empty();

	CachedState = MOQ_STATE_DISCONNECTED;
	bConnectInFlight = false;
	bMocapSubscribed = false;
	bAudioSubscribed = false;
	bControlSubscribed = false;
	bVideoSubscribed = false;
	ConsecutiveFailures = 0;
	LastConnectAttemptTimeSeconds = 0.0;
	NextConnectAttemptTimeSeconds = 0.0;
	MocapSubscribeRetry.Reset();
	AudioSubscribeRetry.Reset();
	ControlSubscribeRetry.Reset();
	VideoSubscribeRetry.Reset();
	LastErrorLogTimeSeconds = 0.0;

	bInitialized = true;
	return FO3DTransportResult::Ok();
}

void FO3DMoQReceiver::SetAudioSink(const TSharedPtr<IO3DReceiverAudioSink, ESPMode::ThreadSafe>& Sink, const FO3DTransportAudioConfig& AudioConfig)
{
	Demux.SetAudioSink(Sink);
	if (Sink.IsValid())
	{
		ActiveAudioConfig = AudioConfig;
		// If already connected, try to subscribe to audio track
		if (CachedState.Load() == MOQ_STATE_CONNECTED && !bAudioSubscribed)
		{
			AttemptAudioSubscribe();
		}
	}
}

void FO3DMoQReceiver::SetControlSink(const TSharedPtr<IO3DReceiverControlSink, ESPMode::ThreadSafe>& Sink)
{
	Demux.SetControlSink(Sink);
	if (!Sink.IsValid())
	{
		DestroyControlSubscriber();
	}
	else if (CachedState.Load() == MOQ_STATE_CONNECTED && !bControlSubscribed)
	{
		AttemptControlSubscribe();
	}
}

void FO3DMoQReceiver::SetEncodedVideoSink(const TSharedPtr<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>& Sink)
{
	EncodedVideoSink = Sink;
	if (!Sink.IsValid())
	{
		DestroyVideoSubscriber();
	}
	else if (CachedState.Load() == MOQ_STATE_CONNECTED && !bVideoSubscribed)
	{
		AttemptVideoSubscribe();
	}
}

FO3DTransportResult FO3DMoQReceiver::Start()
{
	if (!bInitialized)
	{
		O3D_LOG(LogO3DMoQReceiver, Warning, "MoQ receiver Start called before Initialize");
		return FO3DTransportResult::Error(EO3DTransportError::NotRunning, TEXT("MoQ receiver Start() before a successful Initialize()."));
	}

	if (bRunning)
	{
		return FO3DTransportResult::Ok();
	}

	if (!Demux.HasConsumer())
	{
		return FO3DTransportResult::Error(EO3DTransportError::NoConsumer, TEXT("MoQ receiver Start() without a frame consumer (SetConsumer)."));
	}

	if (!ConnectionDelegateHandle.IsValid() && Session.IsValid())
	{
		ConnectionDelegateHandle = Session->OnConnectionStateChanged().AddRaw(this, &FO3DMoQReceiver::HandleConnectionStateChanged);
	}

	bRunning = true;
	ConnectionState.Begin(EO3DConnectionState::Connecting);
	if (!AttemptConnect())
	{
		O3D_LOG(LogO3DMoQReceiver, Error, "Initial MoQ connection attempt failed");
		bRunning = false;
		const FO3DTransportResult Result = FO3DTransportResult::Error(EO3DTransportError::ConnectFailed,
			FString::Printf(TEXT("The first MoQ connection attempt to %s failed."), *O3DRedact::Url(Options.RelayUrl)));
		ConnectionState.End(EO3DConnectionState::Failed, Result);
		return Result;
	}

	return FO3DTransportResult::Ok();
}

void FO3DMoQReceiver::Stop()
{
	// The consumer and the sinks are released here, never called again after Stop (TRF-38).
	Demux.ReleaseSinks();
	EncodedVideoSink.Reset();

	if (!bInitialized && !bRunning)
	{
		ConnectionState.End(EO3DConnectionState::Idle);
		return;
	}

	bRunning = false;

	DestroyAllSubscribers();

	if (Session.IsValid())
	{
		if (ConnectionDelegateHandle.IsValid())
		{
			Session->OnConnectionStateChanged().Remove(ConnectionDelegateHandle);
			ConnectionDelegateHandle.Reset();
		}
		Session->Disconnect();
	}

	DropQueued();

	CachedState = MOQ_STATE_DISCONNECTED;
	bConnectInFlight = false;
	bMocapSubscribed = false;
	bAudioSubscribed = false;
	bControlSubscribed = false;
	bVideoSubscribed = false;
	ConnectionState.End(EO3DConnectionState::Idle);
}

void FO3DMoQReceiver::DropQueued()
{
	// Frames left unread count as dropped (control is never a frame).
	const int32 DrainedFrames = ReceiveQueue.Empty();
	FScopeLock Lock(&StatsMutex);
	Stats.DroppedFrames += DrainedFrames;
}

void FO3DMoQReceiver::ReportSessionLost(const FString& Reason)
{
	// Before the first connection the receiver stays Connecting while it retries.
	if (ConnectionState.Get() == EO3DConnectionState::Connected)
	{
		ConnectionState.Set(EO3DConnectionState::Reconnecting, FO3DTransportResult::Error(EO3DTransportError::ConnectFailed, Reason));
	}
}

bool FO3DMoQReceiver::AttemptConnect()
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

	// Each attempt runs on a fresh client and ends in CONNECTED or FAILED (TRF-11); Poll()
	// abandons it if neither arrives within Options.ConnectTimeoutSeconds.
	const FMoQResult Result = Session->Connect();
	if (!Result.IsOk())
	{
		bConnectInFlight = false;
		ConsecutiveFailures++;
		ScheduleReconnect(Now);
		O3D_LOG(LogO3DMoQReceiver, Warning, "moq_connect failed: %ls", *Result.Message);
		return false;
	}

	return true;
}

void FO3DMoQReceiver::ScheduleReconnect(double Now)
{
	NextConnectAttemptTimeSeconds = Now + ComputeBackoffDelaySeconds(ConsecutiveFailures, JitterSeed);
}

void FO3DMoQReceiver::ScheduleSubscribeRetry(FSubscribeRetryState& Retry, double Now, uint64 SeedSalt)
{
	++Retry.ConsecutiveFailures;
	Retry.NextAttemptTimeSeconds = Now + ComputeBackoffDelaySeconds(Retry.ConsecutiveFailures, JitterSeed ^ SeedSalt);
}

void FO3DMoQReceiver::HandleConnectTimeout(double Now)
{
	O3D_LOG(LogO3DMoQReceiver, Warning, "MoQ connect to %ls did not complete within %.1f s; retrying on a new client",
		*O3DRedact::Url(Options.RelayUrl), Options.ConnectTimeoutSeconds);

	if (Session.IsValid())
	{
		Session->AbandonConnect();
	}
	bConnectInFlight = false;
	CachedState = MOQ_STATE_FAILED;
	ConsecutiveFailures++;
	DestroyAllSubscribers();
	DropQueued();
	ScheduleReconnect(Now);
	ReportSessionLost(TEXT("The MoQ connect attempt timed out."));
}

void FO3DMoQReceiver::HandleConnectionStateChanged(MoqConnectionState NewState)
{
	const bool bWasConnected = CachedState.Load() == MOQ_STATE_CONNECTED;
	CachedState = NewState;

	switch (NewState)
	{
	case MOQ_STATE_CONNECTED:
		bConnectInFlight = false;
		// ConsecutiveFailures is not reset here: only a session that stays up earns that (below).
		SessionConnectedTimeSeconds = NowSeconds();
		O3D_LOG(LogO3DMoQReceiver, Log, "Connected to MoQ relay %ls", *O3DRedact::Url(Options.RelayUrl));
		// A new connection gets an immediate subscribe; retries after that back off (TRF-20).
		MocapSubscribeRetry.Reset();
		AudioSubscribeRetry.Reset();
		ControlSubscribeRetry.Reset();
		VideoSubscribeRetry.Reset();
		// Subscribe to mocap track
		AttemptSubscribe();
		// Subscribe to audio track if audio sink is configured
		if (Demux.HasAudioSink())
		{
			AttemptAudioSubscribe();
		}
		// Subscribe to the control track only while control is wanted (a sink is set)
		if (Demux.HasControlSink())
		{
			AttemptControlSubscribe();
		}
		// And to video only while an encoded video sink is set (ADR 0016 item 5)
		if (EncodedVideoSink.IsValid())
		{
			AttemptVideoSubscribe();
		}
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
			O3D_LOG(LogO3DMoQReceiver, Warning, "%ls", *LossText);
		}
		DestroyAllSubscribers();
		// WP-R3 (TR-10): what the lost session queued is stale by the time a new one connects.
		DropQueued();
		bMocapSubscribed = false;
		bAudioSubscribed = false;
		ScheduleReconnect(Now);
		ReportSessionLost(LossText);
		break;
	}

	default:
		break;
	}
}

bool FO3DMoQReceiver::AttemptSubscribe()
{
	if (!Session.IsValid() || !Session->IsConnected())
	{
		return false;
	}

	if (bMocapSubscribed && MocapSubscriberHandle.IsValid())
	{
		return true;
	}


	FMoQSubscriptionConfig SubscriptionConfig;
	SubscriptionConfig.Namespace = Options.MocapNamespace;
	SubscriptionConfig.TrackName = Options.TrackName;

	// Capture AliveFlag by value to safely handle callbacks
	TSharedPtr<FThreadSafeBool, ESPMode::ThreadSafe> AliveFlagCopy = AliveFlag;
	
	SubscriptionConfig.OnData = [this, AliveFlagCopy](const TArray64<uint8>& Payload)
	{
		if (!AliveFlagCopy.IsValid() || !(*AliveFlagCopy))
		{
			return;
		}
		HandleMocapDataReceived(Payload);
	};

	TSharedPtr<FMoQSubscriberHandle> NewSubscriber;
	const FMoQResult Result = Session->Subscribe(SubscriptionConfig, NewSubscriber);
	if (!Result.IsOk())
	{
		const double Now = NowSeconds();
		ScheduleSubscribeRetry(MocapSubscribeRetry, Now, /*SeedSalt=*/0x6D6F636170ull);
		if ((Now - LastErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQReceiver, Warning, "Failed to subscribe to mocap track %ls/%ls (retry in %.2f s): %ls",
				*Options.MocapNamespace, *Options.TrackName, MocapSubscribeRetry.NextAttemptTimeSeconds - Now, *Result.Message);
		}
		return false;
	}

	MocapSubscribeRetry.Reset();
	MocapSubscriberHandle = NewSubscriber;
	bMocapSubscribed = true;
	O3D_LOG(LogO3DMoQReceiver, Log, "Subscribed to MoQ mocap track: %ls/%ls", *Options.MocapNamespace, *Options.TrackName);

	// The sender announces mocap and control together on connect, so a control subscribe that is
	// backing off is retried now rather than leaving the first cues unheard.
	if (Demux.HasControlSink() && !bControlSubscribed)
	{
		AttemptControlSubscribe();
	}
	// Video is announced on connect too (ADR 0016 item 5).
	if (EncodedVideoSink.IsValid() && !bVideoSubscribed)
	{
		AttemptVideoSubscribe();
	}
	return true;
}

bool FO3DMoQReceiver::AttemptAudioSubscribe()
{
	if (!Session.IsValid() || !Session->IsConnected())
	{
		return false;
	}

	if (bAudioSubscribed && AudioSubscriberHandle.IsValid())
	{
		return true;
	}

	FMoQSubscriptionConfig SubscriptionConfig;
	SubscriptionConfig.Namespace = Options.AudioNamespace;
	SubscriptionConfig.TrackName = Options.TrackName;

	// Capture AliveFlag by value to safely handle callbacks
	TSharedPtr<FThreadSafeBool, ESPMode::ThreadSafe> AliveFlagCopy = AliveFlag;
	
	SubscriptionConfig.OnData = [this, AliveFlagCopy](const TArray64<uint8>& Payload)
	{
		if (!AliveFlagCopy.IsValid() || !(*AliveFlagCopy))
		{
			return;
		}
		HandleAudioDataReceived(Payload);
	};

	TSharedPtr<FMoQSubscriberHandle> NewSubscriber;
	const FMoQResult Result = Session->Subscribe(SubscriptionConfig, NewSubscriber);
	if (!Result.IsOk())
	{
		const double Now = NowSeconds();
		ScheduleSubscribeRetry(AudioSubscribeRetry, Now, /*SeedSalt=*/0x617564696Full);
		if ((Now - LastErrorLogTimeSeconds) >= kErrorLogIntervalSeconds)
		{
			LastErrorLogTimeSeconds = Now;
			O3D_LOG(LogO3DMoQReceiver, Warning, "Failed to subscribe to audio track %ls/%ls (retry in %.2f s): %ls",
				*Options.AudioNamespace, *Options.TrackName, AudioSubscribeRetry.NextAttemptTimeSeconds - Now, *Result.Message);
		}
		return false;
	}

	AudioSubscribeRetry.Reset();
	AudioSubscriberHandle = NewSubscriber;
	bAudioSubscribed = true;
	O3D_LOG(LogO3DMoQReceiver, Log, "Subscribed to MoQ audio track: %ls/%ls", *Options.AudioNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQReceiver::AttemptControlSubscribe()
{
	if (!Session.IsValid() || !Session->IsConnected() || !Demux.HasControlSink())
	{
		return false;
	}

	if (bControlSubscribed && ControlSubscriberHandle.IsValid())
	{
		return true;
	}

	FMoQSubscriptionConfig SubscriptionConfig;
	SubscriptionConfig.Namespace = Options.ControlNamespace;
	SubscriptionConfig.TrackName = Options.TrackName;

	// Capture AliveFlag by value to safely handle callbacks
	TSharedPtr<FThreadSafeBool, ESPMode::ThreadSafe> AliveFlagCopy = AliveFlag;

	SubscriptionConfig.OnData = [this, AliveFlagCopy](const TArray64<uint8>& Payload)
	{
		if (!AliveFlagCopy.IsValid() || !(*AliveFlagCopy))
		{
			return;
		}
		HandleControlDataReceived(Payload);
	};

	TSharedPtr<FMoQSubscriberHandle> NewSubscriber;
	const FMoQResult Result = Session->Subscribe(SubscriptionConfig, NewSubscriber);
	if (!Result.IsOk())
	{
		// Verbose, with no shared throttle: a sender without control (an older build) never
		// announces the track, so this fails for as long as the stream runs.
		const double Now = NowSeconds();
		ScheduleSubscribeRetry(ControlSubscribeRetry, Now, /*SeedSalt=*/0x636F6E74726Full);
		O3D_LOG(LogO3DMoQReceiver, Verbose, "Failed to subscribe to control track %ls/%ls (retry in %.2f s): %ls",
			*Options.ControlNamespace, *Options.TrackName, ControlSubscribeRetry.NextAttemptTimeSeconds - Now, *Result.Message);
		return false;
	}

	ControlSubscribeRetry.Reset();
	ControlSubscriberHandle = NewSubscriber;
	bControlSubscribed = true;
	O3D_LOG(LogO3DMoQReceiver, Log, "Subscribed to MoQ control track: %ls/%ls", *Options.ControlNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQReceiver::AttemptVideoSubscribe()
{
	if (!Session.IsValid() || !Session->IsConnected() || !EncodedVideoSink.IsValid())
	{
		return false;
	}

	if (bVideoSubscribed && VideoSubscriberHandle.IsValid())
	{
		return true;
	}

	FMoQSubscriptionConfig SubscriptionConfig;
	SubscriptionConfig.Namespace = Options.VideoNamespace;
	SubscriptionConfig.TrackName = Options.TrackName;

	TSharedPtr<FThreadSafeBool, ESPMode::ThreadSafe> AliveFlagCopy = AliveFlag;

	SubscriptionConfig.OnData = [this, AliveFlagCopy](const TArray64<uint8>& Payload)
	{
		if (!AliveFlagCopy.IsValid() || !(*AliveFlagCopy))
		{
			return;
		}
		HandleVideoDataReceived(Payload);
	};

	TSharedPtr<FMoQSubscriberHandle> NewSubscriber;
	const FMoQResult Result = Session->Subscribe(SubscriptionConfig, NewSubscriber);
	if (!Result.IsOk())
	{
		// Verbose, as control: a sender built before video never announces the track.
		const double Now = NowSeconds();
		ScheduleSubscribeRetry(VideoSubscribeRetry, Now, /*SeedSalt=*/0x766964656Full);
		O3D_LOG(LogO3DMoQReceiver, Verbose, "Failed to subscribe to video track %ls/%ls (retry in %.2f s): %ls",
			*Options.VideoNamespace, *Options.TrackName, VideoSubscribeRetry.NextAttemptTimeSeconds - Now, *Result.Message);
		return false;
	}

	VideoSubscribeRetry.Reset();
	VideoSubscriberHandle = NewSubscriber;
	bVideoSubscribed = true;
	O3D_LOG(LogO3DMoQReceiver, Log, "Subscribed to MoQ video track: %ls/%ls", *Options.VideoNamespace, *Options.TrackName);
	return true;
}

bool FO3DMoQReceiver::EnqueueReceived(const TArray64<uint8>& Payload, EO3DSendItemKind Kind)
{
	if (Payload.Num() <= 0 || Payload.Num() > static_cast<int64>(MAX_int32))
	{
		return false;
	}

	TArray<uint8> Bytes(Payload.GetData(), static_cast<int32>(Payload.Num()));
	const double ReceiveTime = FPlatformTime::Seconds(); // the latency stats measure queue time
	FO3DSendItem Item;
	switch (Kind)
	{
	case EO3DSendItemKind::Audio:
		Item = FO3DSendItem::MakeAudio(MoveTemp(Bytes), FString(), ReceiveTime);
		break;
	case EO3DSendItemKind::Control:
		Item = FO3DSendItem::MakeControl(MoveTemp(Bytes));
		Item.CaptureTimeSec = ReceiveTime;
		break;
	case EO3DSendItemKind::Video:
		// Keyframe and subject come from the payload header, read in Poll.
		Item = FO3DSendItem::MakeVideo(MoveTemp(Bytes), FString(), ReceiveTime, false);
		break;
	default:
		Item = FO3DSendItem::MakeMocap(MoveTemp(Bytes), FString(), ReceiveTime);
		break;
	}
	return ReceiveQueue.Enqueue(MoveTemp(Item)) == EO3DSendResult::Queued;
}

void FO3DMoQReceiver::HandleMocapDataReceived(const TArray64<uint8>& Payload)
{
	if (!bRunning || Payload.IsEmpty())
	{
		return;
	}

	if (!EnqueueReceived(Payload, EO3DSendItemKind::Mocap))
	{
		O3D_LOG(LogO3DMoQReceiver, Verbose, "MoQ receiver queue overflow; dropping incoming mocap payload");
		FScopeLock StatsLock(&StatsMutex);
		Stats.DroppedFrames++;
	}
}

void FO3DMoQReceiver::HandleAudioDataReceived(const TArray64<uint8>& Payload)
{
	if (!bRunning || Payload.IsEmpty())
	{
		return;
	}

	if (!EnqueueReceived(Payload, EO3DSendItemKind::Audio))
	{
		O3D_LOG(LogO3DMoQReceiver, Verbose, "MoQ receiver queue overflow; dropping incoming audio payload");
		FScopeLock StatsLock(&StatsMutex);
		Stats.DroppedFrames++;
	}
}

void FO3DMoQReceiver::HandleControlDataReceived(const TArray64<uint8>& Payload)
{
	if (!bRunning || Payload.IsEmpty())
	{
		return;
	}

	// Never counted as a dropped frame; the control publisher's redundancy and snapshots repair it.
	if (!EnqueueReceived(Payload, EO3DSendItemKind::Control))
	{
		O3D_LOG(LogO3DMoQReceiver, Verbose, "MoQ receiver queue overflow; dropping incoming control payload");
	}
}

void FO3DMoQReceiver::HandleVideoDataReceived(const TArray64<uint8>& Payload)
{
	if (!bRunning || Payload.IsEmpty())
	{
		return;
	}

	// Not a frame. The decoder waits for the next keyframe after a gap it sees in the frame seq.
	if (!EnqueueReceived(Payload, EO3DSendItemKind::Video))
	{
		O3D_LOG(LogO3DMoQReceiver, Verbose, "MoQ receiver queue overflow; dropping incoming video payload");
	}
}

void FO3DMoQReceiver::DestroySubscriber()
{
	if (MocapSubscriberHandle.IsValid())
	{
		MocapSubscriberHandle.Reset();
	}
	bMocapSubscribed = false;
}

void FO3DMoQReceiver::DestroyAudioSubscriber()
{
	if (AudioSubscriberHandle.IsValid())
	{
		AudioSubscriberHandle.Reset();
	}
	bAudioSubscribed = false;
}

void FO3DMoQReceiver::DestroyControlSubscriber()
{
	ControlSubscriberHandle.Reset();
	bControlSubscribed = false;
}

void FO3DMoQReceiver::DestroyVideoSubscriber()
{
	VideoSubscriberHandle.Reset();
	bVideoSubscribed = false;
}

void FO3DMoQReceiver::DestroyAllSubscribers()
{
	DestroySubscriber();
	DestroyAudioSubscriber();
	DestroyControlSubscriber();
	DestroyVideoSubscriber();
}

int32 FO3DMoQReceiver::Poll()
{
	if (!bRunning)
	{
		return 0;
	}

	const double Now = NowSeconds();
	if (bConnectInFlight && CachedState.Load() != MOQ_STATE_CONNECTED
		&& (Now - LastConnectAttemptTimeSeconds) >= Options.ConnectTimeoutSeconds)
	{
		HandleConnectTimeout(Now);
	}

	// Check for reconnection needs
	const MoqConnectionState State = CachedState.Load();
	if ((State == MOQ_STATE_DISCONNECTED || State == MOQ_STATE_FAILED) && !bConnectInFlight)
	{
		if (Now >= NextConnectAttemptTimeSeconds)
		{
			AttemptConnect();
		}
		return 0;
	}

	// Retry with backoff (TRF-20) a moq_subscribe that returned no handle. One that returned a
	// handle needs nothing here: moq_subscribe returns before the relay answers, and moq-ffi
	// itself keeps asking the relay until the track is published (moq_ffi.h, moq_subscribe).
	if (State == MOQ_STATE_CONNECTED && !bMocapSubscribed && Now >= MocapSubscribeRetry.NextAttemptTimeSeconds)
	{
		AttemptSubscribe();
	}
	if (State == MOQ_STATE_CONNECTED && !bAudioSubscribed && Demux.HasAudioSink() && Now >= AudioSubscribeRetry.NextAttemptTimeSeconds)
	{
		AttemptAudioSubscribe();
	}
	if (State == MOQ_STATE_CONNECTED && !bControlSubscribed && Demux.HasControlSink() && Now >= ControlSubscribeRetry.NextAttemptTimeSeconds)
	{
		AttemptControlSubscribe();
	}
	if (State == MOQ_STATE_CONNECTED && !bVideoSubscribed && EncodedVideoSink.IsValid() && Now >= VideoSubscribeRetry.NextAttemptTimeSeconds)
	{
		AttemptVideoSubscribe();
	}

	int32 FramesProcessed = 0;
	int32 ControlProcessed = 0;

	while (FramesProcessed < kMaxFramesPerPoll && ControlProcessed < kMaxControlPerPoll)
	{
		FO3DSendItem Item;
		if (!ReceiveQueue.Dequeue(Item))
		{
			break;
		}

		if (Item.Kind == EO3DSendItemKind::Control)
		{
			// Not a frame: never reaches the frame consumer and moves no frame counter (ADR 0011).
			++ControlProcessed;
		}
		else if (Item.Kind == EO3DSendItemKind::Audio || Item.Kind == EO3DSendItemKind::Video)
		{
			++FramesProcessed; // bounds the work per Poll, as before; not counted as a received frame
		}
		else
		{
			++FramesProcessed;
		}
		RouteReceived(Item);
		if (!bRunning)
		{
			break; // a consumer or sink stopped this receiver
		}
	}

	return FramesProcessed;
}

bool FO3DMoQReceiver::RouteReceived(FO3DSendItem& Item)
{
	// One classification for every track (ADR 0007 item 7). The wire format per track is
	// unchanged: a bare O3DS frame, a bare audio payload, a control envelope.
	const int32 NumBytes = Item.Bytes.Num();
	if (Item.Kind == EO3DSendItemKind::Video)
	{
		// The demux has no video path: the payload is parsed here and goes to the encoded video
		// sink only (ADR 0016 items 3 and 5).
		FO3DVideoAccessUnit AccessUnit;
		O3DVideo::EVideoParseError Error = O3DVideo::EVideoParseError::None;
		if (!O3DVideo::DeserializeVideoPayload(Item.Bytes.GetData(), NumBytes, AccessUnit, &Error))
		{
			VideoRejects.Record(Error);
			FScopeLock Lock(&StatsMutex);
			Stats.ReceiveErrors++;
			return false;
		}
		// A local reference: the sink may stop this receiver, which releases the member.
		const TSharedPtr<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe> Sink = EncodedVideoSink;
		if (Sink.IsValid())
		{
			Sink->SubmitAccessUnit(MoveTemp(AccessUnit));
		}
		return false;
	}

	EO3DDemuxResult Result = EO3DDemuxResult::Malformed;
	switch (Item.Kind)
	{
	case EO3DSendItemKind::Audio:
		Result = Demux.DeliverAudioPayload(Item.Bytes.GetData(), Item.Bytes.Num());
		break;
	case EO3DSendItemKind::Control:
		Result = Demux.DeliverControlEnvelope(Item.Bytes.GetData(), Item.Bytes.Num(), Item.CaptureTimeSec);
		break;
	default:
		// The queue item owns the frame, so the consumer gets it without a copy (WP-A1 PR 5b).
		Result = Demux.DeliverMocapOwned(FString(), MoveTemp(Item.Bytes), Item.CaptureTimeSec);
		break;
	}

	FScopeLock Lock(&StatsMutex);
	switch (Result)
	{
	case EO3DDemuxResult::Mocap:
	{
		Stats.FramesReceived++;
		Stats.BytesReceived += NumBytes;
		const double LatencyMs = (FPlatformTime::Seconds() - Item.CaptureTimeSec) * 1000.0;
		LatencyStats.TotalLatencyMs += LatencyMs;
		LatencyStats.Samples++;
		LatencyStats.MaxLatencyMs = FMath::Max(LatencyStats.MaxLatencyMs, LatencyMs);
		return true;
	}
	case EO3DDemuxResult::AudioRejected:
	case EO3DDemuxResult::Malformed:
	case EO3DDemuxResult::Oversize:
		Stats.ReceiveErrors++;
		return false;
	default:
		return false; // audio (to the sink), control (to the control sink)
	}
}

FO3DTransportStats FO3DMoQReceiver::GetStats() const
{
	FScopeLock Lock(&StatsMutex);
	FO3DTransportStats Copy = Stats;
	if (LatencyStats.Samples > 0)
	{
		Copy.AverageLatencyMs = LatencyStats.TotalLatencyMs / static_cast<double>(LatencyStats.Samples);
		Copy.MaxLatencyMs = LatencyStats.MaxLatencyMs;
	}
	Copy.State = ConnectionState.Get();
	return Copy;
}

void FO3DMoQReceiver::ResetStats()
{
	FScopeLock Lock(&StatsMutex);
	Stats.Reset();
	LatencyStats = FLatencyStats();
}

#endif // O3D_WITH_TRANSPORT_MOQ
