// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_SOCKETS // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "SocketsUdpReceiver.h"
#include "O3DLogThrottle.h"

#include "Transport/O3DTransportTypes.h"
#include "O3DUnifiedMessage.h"

#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Logging/LogMacros.h"
#include "O3DEngineCompat.h"

THIRD_PARTY_INCLUDES_START
#include "o3ds/udp_fragment.h"
THIRD_PARTY_INCLUDES_END

#include <vector>



DEFINE_LOG_CATEGORY_STATIC(LogSocketsUdpReceiver, Log, All);

namespace
{
	struct FReceiverConstants
	{
		static constexpr int32 FragmentHeaderSize = static_cast<int32>(kUdpFragmentHeaderSize);
		// Largest possible UDP payload over IPv4; the receive buffer is always
		// this big so a sender with a larger udp.maxdatagram is never truncated.
		static constexpr int32 MaxUdpDatagramBytes = static_cast<int32>(kUdpMaxDatagramSize);
		// Default and hard upper limit for udp.maxframe (largest reassembled message).
		static constexpr int32 DefaultMaxFrameBytes = static_cast<int32>(kUdpDefaultMaxMessageSize);
		static constexpr int32 MaxFrameBytesLimit = 50 * 1024 * 1024;
		// Work bounds per Poll() so a flood cannot hold the game thread (TRB-18).
		// Anything left over stays in the socket buffer for the next Poll().
		static constexpr int32 MaxDatagramsPerPoll = 1024;
		static constexpr int64 MaxBytesPerPoll = 8 * 1024 * 1024;
		// In-flight reassembly limits (see UdpReassemblyConfig).
		static constexpr int32 MaxInFlightMessages = static_cast<int32>(kUdpDefaultMaxInFlight);
		// Longer than the core default: time is sampled when Poll() drains the
		// socket on the game thread, so a frame hitch must not expire a message
		// whose fragments straddle two polls. Stale ids are also dropped as soon
		// as a newer message from the same sender completes.
		static constexpr int32 FragmentTimeoutMs = 500;
		static constexpr int32 TotalReassemblyFrames = 4; // total budget = N x max frame size
	};

	uint64 UdpReceiverNowMilliseconds()
	{
		return static_cast<uint64>(FPlatformTime::Seconds() * 1000.0);
	}

	UdpReassemblyConfig MakeUdpReassemblyConfig(int32 MaxFrameBytes)
	{
		UdpReassemblyConfig ReassemblyConfig;
		ReassemblyConfig.maxMessageSize = static_cast<size_t>(MaxFrameBytes);
		ReassemblyConfig.maxInFlightMessages = static_cast<size_t>(FReceiverConstants::MaxInFlightMessages);
		ReassemblyConfig.maxTotalBytes = static_cast<size_t>(FReceiverConstants::TotalReassemblyFrames) * static_cast<size_t>(MaxFrameBytes);
		ReassemblyConfig.messageTimeoutMs = static_cast<uint64_t>(FReceiverConstants::FragmentTimeoutMs);
		return ReassemblyConfig;
	}
}

struct FO3DSocketsUdpReceiver::FFragmentState
{
	explicit FFragmentState(const UdpReassemblyConfig& InConfig)
		: Mapper(InConfig)
	{
	}

	UdpMapper Mapper;
};

FO3DSocketsUdpReceiver::FO3DSocketsUdpReceiver()
{
	MaxFrameBytes = FReceiverConstants::DefaultMaxFrameBytes;
	FragmentState = MakeUnique<FFragmentState>(MakeUdpReassemblyConfig(MaxFrameBytes));
}

FO3DSocketsUdpReceiver::~FO3DSocketsUdpReceiver()
{
	Stop();
}

FO3DTransportResult FO3DSocketsUdpReceiver::Initialize(const FO3DTransportConfig& Config)
{
	Stop();

	ActiveConfig = Config;
	{
		FScopeLock Lock(&StatsMutex);
		Stats.Reset();
	}
	BindEndpoint = FO3DHostPort();
	BindPort = 0;
	StreamId = ActiveConfig.StreamId;
	ActiveAudioConfig = Config.Audio;
	const TMap<FString, FString>& Options = Config.AdvancedParams;
	bReuseAddr = O3DTransportOptions::GetBool(Options, O3DSockets::ReuseAddrOptionKey, false);
	MulticastGroup = O3DTransportOptions::GetString(Options, O3DSockets::MulticastGroupOptionKey).TrimStartAndEnd();
	if (!MulticastGroup.IsEmpty() && !O3DSockets::IsIPv4Multicast(MulticastGroup))
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver: '%ls' is not an IPv4 multicast group (224.0.0.0 to 239.255.255.255).", *MulticastGroup);
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, FString::Printf(TEXT("'%s' is not an IPv4 multicast group."), *MulticastGroup));
	}
	AllowedSources.Reset();
	TArray<FString> Sources;
	O3DTransportOptions::GetString(Options, O3DSockets::AllowSourceOptionKey).ParseIntoArray(Sources, TEXT(","), /*CullEmpty=*/true);
	for (FString& Source : Sources)
	{
		Source.TrimStartAndEndInline();
		FO3DHostPort Candidate;
		Candidate.Host = Source;
		Candidate.Port = 1;
		if (Source.IsEmpty())
		{
			continue;
		}
		if (!O3DTransportOptions::IsIpLiteral(Candidate))
		{
			O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver: allowed sender '%ls' is not an IP address.", *Source);
			return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, FString::Printf(TEXT("Allowed sender '%s' is not an IP address."), *Source));
		}
		AllowedSources.Add(Source);
	}
	MaxDatagramBytes = O3DTransportOptions::GetInt(Options, O3DSockets::MaxDatagramOptionKey, O3DSockets::DefaultUdpMaxDatagramBytes, 512, 65507);
	MaxFrameBytes = O3DTransportOptions::GetInt(Options, O3DSockets::MaxFrameOptionKey, FReceiverConstants::DefaultMaxFrameBytes,
		FReceiverConstants::MaxUdpDatagramBytes, FReceiverConstants::MaxFrameBytesLimit);

	FragmentState = MakeUnique<FFragmentState>(MakeUdpReassemblyConfig(MaxFrameBytes));

	FO3DHostPort Parsed;
	if (!O3DSockets::ParseEndpoint(Config, TEXT("udp"), Parsed))
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver requires udp://host:port URI or explicit host/port options.");
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, TEXT("UDP receiver requires a udp://host:port URI or explicit host/port options."));
	}
	BindEndpoint = Parsed;
	BindPort = Parsed.Port;

	if (StreamId.IsEmpty())
	{
		StreamId = O3DSockets::ComposeStreamId(Parsed.Host, Parsed.Port);
		ActiveConfig.StreamId = StreamId;
	}

	SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!SocketSubsystem)
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver could not access socket subsystem.");
		return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("UDP receiver could not access the socket subsystem."));
	}

	FO3DReceiveDemuxSettings DemuxSettings = Demux.GetSettings();
	DemuxSettings.StreamId = StreamId;
	Demux.SetSettings(DemuxSettings);
	Demux.ResetStats();

	ReceiveBuffer.Reset();
	return FO3DTransportResult::Ok();
}

FO3DTransportResult FO3DSocketsUdpReceiver::Start()
{
	DestroySocket();
	if (BindPort <= 0)
	{
		return FO3DTransportResult::Error(EO3DTransportError::NotRunning, TEXT("UDP receiver Start() before a successful Initialize()."));
	}
	if (!Demux.HasConsumer())
	{
		return FO3DTransportResult::Error(EO3DTransportError::NoConsumer, TEXT("UDP receiver Start() without a frame consumer (SetConsumer)."));
	}
	// Stop() drops SocketSubsystem; fetch it again so Start() after Stop() works without Initialize().
	if (!SocketSubsystem)
	{
		SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	}

	const FO3DTransportResult Result = CreateSocket();
	if (!Result.IsOk())
	{
		ConnectionState.End(EO3DConnectionState::Failed, Result);
		return Result;
	}
	// Bound: datagrams from any sender are received from now on; UDP has no connection.
	ConnectionState.Begin(EO3DConnectionState::Connected);
	return Result;
}

void FO3DSocketsUdpReceiver::Stop()
{
	DestroySocket();
	Demux.ReleaseSinks();
	SocketSubsystem = nullptr;
	ReceiveBuffer.Reset();
	RecvAddr.Reset();
	FragmentState = MakeUnique<FFragmentState>(MakeUdpReassemblyConfig(MaxFrameBytes));
	ConnectionState.End(EO3DConnectionState::Idle);
}

int32 FO3DSocketsUdpReceiver::Poll()
{
	if (!Socket || !SocketSubsystem || !RecvAddr.IsValid())
	{
		return 0;
	}

	int32 FramesProcessed = 0;

	if (ReceiveBuffer.Num() < FReceiverConstants::MaxUdpDatagramBytes)
	{
		ReceiveBuffer.SetNum(FReceiverConstants::MaxUdpDatagramBytes);
	}

	int64 BytesThisPoll = 0;
	for (int32 DatagramsThisPoll = 0;
		DatagramsThisPoll < FReceiverConstants::MaxDatagramsPerPoll && BytesThisPoll < FReceiverConstants::MaxBytesPerPoll;
		++DatagramsThisPoll)
	{
		int32 BytesRead = 0;
		if (!Socket->RecvFrom(ReceiveBuffer.GetData(), ReceiveBuffer.Num(), BytesRead, *RecvAddr))
		{
			const ESocketErrors Error = SocketSubsystem->GetLastErrorCode();
			if (Error == SE_EWOULDBLOCK || Error == SE_NO_ERROR)
			{
				break;
			}

			int64 Suppressed = 0;
			if (UdpRecvFailedLog.ShouldLog(Suppressed))
			{
				O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP recv failed (error=%d); %lld similar since the last warning.", static_cast<int32>(Error), Suppressed);
			}
			break;
		}

		if (BytesRead <= 0)
		{
			break;
		}

		BytesThisPoll += BytesRead;

		// WP-U6 (TRB-21): with an allow-list, anything from another address is dropped and counted.
		if (AllowedSources.Num() > 0 && !AllowedSources.Contains(RecvAddr->ToString(false)))
		{
			FScopeLock Lock(&StatsMutex);
			Stats.ReceiveErrors++;
			continue;
		}

		TArray<uint8>& Frame = FrameScratch;
		if (!ProcessDatagram(ReceiveBuffer.GetData(), BytesRead, Frame, FragmentState))
		{
			continue;
		}

		if (Frame.Num() == 0)
		{
			// Fragment buffered, waiting for completion.
			continue;
		}

		if (Frame.Num() > MaxFrameBytes)
		{
			int64 Suppressed = 0;
			if (UdpOversizeLog.ShouldLog(Suppressed))
			{
				O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP payload exceeds safety cap (%d bytes). Dropping; %lld oversized since the last warning.", Frame.Num(), Suppressed);
			}
			continue;
		}

		// One classification for every message (ADR 0007 item 7): mocap to the consumer, audio to
		// the audio sink, control to the control sink; malformed input is counted and dropped.
		switch (Demux.ProcessMessage(Frame.GetData(), Frame.Num(), FPlatformTime::Seconds()))
		{
		case EO3DDemuxResult::Mocap:
		{
			FScopeLock Lock(&StatsMutex);
			Stats.FramesReceived++;
			Stats.BytesReceived += Frame.Num();
			++FramesProcessed;
			break;
		}
		case EO3DDemuxResult::Audio:
			++FramesProcessed;
			break;
		case EO3DDemuxResult::AudioRejected:
		case EO3DDemuxResult::Malformed:
		case EO3DDemuxResult::Oversize:
		{
			FScopeLock Lock(&StatsMutex);
			Stats.ReceiveErrors++;
			break;
		}
		default:
			break; // control (not a frame), keepalives, unknown kinds
		}
		if (!Socket)
		{
			break; // A consumer stopped this receiver from inside SubmitFrame.
		}
	}

	return FramesProcessed;
}

FO3DTransportStats FO3DSocketsUdpReceiver::GetStats() const
{
	FO3DTransportStats Copy;
	{
		FScopeLock Lock(&StatsMutex);
		Copy = Stats;
	}
	Copy.State = ConnectionState.Get();
	return Copy;
}

void FO3DSocketsUdpReceiver::SetAudioSink(const TSharedPtr<IO3DReceiverAudioSink, ESPMode::ThreadSafe>& Sink, const FO3DTransportAudioConfig& AudioConfig)
{
	Demux.SetAudioSink(Sink);
	if (!Sink.IsValid())
	{
		return;
	}

	FO3DTransportAudioConfig EffectiveConfig = ActiveAudioConfig;
	if (AudioConfig.bEnableAudio)
	{
		EffectiveConfig = AudioConfig;
	}

	EffectiveConfig.bEnableAudio = true;
	EffectiveConfig.NumChannels = FMath::Max(EffectiveConfig.NumChannels, 1);
	EffectiveConfig.SampleRate = FMath::Max(EffectiveConfig.SampleRate, 1);
	// Note: Audio stream label is now automatically derived from StreamId

	ActiveAudioConfig = EffectiveConfig;
}

FO3DTransportResult FO3DSocketsUdpReceiver::CreateSocket()
{
	if (!SocketSubsystem)
	{
		return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("UDP receiver has no socket subsystem."));
	}

	DestroySocket();

	// "" and "*" bind every interface, "localhost" is 127.0.0.1 (as before WP-A1 PR 4c); anything
	// else must be an IP literal, so nothing resolves a name on the game thread (TRB-26).
	FO3DHostPort BindTarget = BindEndpoint;
	if (BindTarget.Host.IsEmpty() || BindTarget.Host == TEXT("*"))
	{
		BindTarget.Host = TEXT("0.0.0.0");
		BindTarget.bIPv6 = false;
	}
	else if (BindTarget.Host.Equals(TEXT("localhost"), ESearchCase::IgnoreCase))
	{
		BindTarget.Host = TEXT("127.0.0.1");
		BindTarget.bIPv6 = false;
	}
	TSharedPtr<FInternetAddr> BindAddrPtr;
	if (!O3DTransportOptions::IsIpLiteral(BindTarget) || !O3DTransportOptions::ResolveHostPort(BindTarget, BindAddrPtr) || !BindAddrPtr.IsValid())
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "Invalid UDP bind host '%ls'.", *BindEndpoint.Host);
		return FO3DTransportResult::Error(EO3DTransportError::InvalidConfig, FString::Printf(TEXT("Invalid UDP bind host '%s'."), *BindEndpoint.Host));
	}
	FInternetAddr& BindAddr = *BindAddrPtr;

	// The socket's protocol follows the bind address, so an IPv6 bind works.
	Socket = SocketSubsystem->CreateSocket(NAME_DGram, TEXT("O3DS_UDP_RECEIVER"), BindAddr.GetProtocolType());
	if (!Socket)
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "Failed to create UDP socket.");
		return FO3DTransportResult::Error(EO3DTransportError::ResourceUnavailable, TEXT("Failed to create the UDP socket."));
	}

	// No SO_REUSEADDR unless asked for (WP-U6, TRB-22): on Windows it lets a second socket bind a
	// port in use, so a second listener, or another process, would share or take over this one
	// silently. Several multicast receivers on one machine need it, so udp.reuseaddr opts in.
	if (bReuseAddr)
	{
		Socket->SetReuseAddr(true);
	}
	Socket->SetNonBlocking(true);

	if (!Socket->Bind(BindAddr))
	{
		const ESocketErrors Error = SocketSubsystem->GetLastErrorCode();
		O3D_LOG(LogSocketsUdpReceiver, Warning, "Failed to bind UDP socket to %ls.", *BindAddr.ToString(true));
		const FString Message = FString::Printf(TEXT("Failed to bind the UDP socket to %s (socket error %d)."), *BindAddr.ToString(true), static_cast<int32>(Error));
		DestroySocket();
		return FO3DTransportResult::Error(Error == SE_EADDRINUSE ? EO3DTransportError::AddressInUse : EO3DTransportError::ConnectFailed, Message);
	}

	int32 RequestedSize = 2 * 1024 * 1024;
	int32 AppliedSize = 0;
	Socket->SetReceiveBufferSize(RequestedSize, AppliedSize);

	ReceiveBuffer.SetNum(FReceiverConstants::MaxUdpDatagramBytes);
	// Same protocol as the socket, so RecvFrom can fill it for an IPv6 bind too.
	TSharedPtr<FInternetAddr> SenderAddrScratch = SocketSubsystem->CreateInternetAddr(BindAddr.GetProtocolType());
	RecvAddr = SenderAddrScratch;

	if (!MulticastGroup.IsEmpty())
	{
		TSharedRef<FInternetAddr> GroupAddr = SocketSubsystem->CreateInternetAddr();
		bool bGroupValid = false;
		GroupAddr->SetIp(*MulticastGroup, bGroupValid);
		// Without an interface the system joins on the one its routes prefer, which on a machine with
		// several network adapters need not be the one Bind Address names.
		const bool bOneInterface = BindTarget.Host != TEXT("0.0.0.0") && !O3DTransportOptions::IsLoopbackHost(BindTarget.Host);
		if (!bGroupValid || !(bOneInterface ? Socket->JoinMulticastGroup(*GroupAddr, BindAddr) : Socket->JoinMulticastGroup(*GroupAddr)))
		{
			const ESocketErrors Error = SocketSubsystem->GetLastErrorCode();
			O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver could not join multicast group %ls (socket error %d).", *MulticastGroup, static_cast<int32>(Error));
			DestroySocket();
			return FO3DTransportResult::Error(EO3DTransportError::ConnectFailed, FString::Printf(TEXT("Could not join multicast group %s (socket error %d)."), *MulticastGroup, static_cast<int32>(Error)));
		}
		JoinedGroupAddr = GroupAddr;
		JoinedInterfaceAddr = bOneInterface ? BindAddrPtr : nullptr;
	}

	O3D_LOG(LogSocketsUdpReceiver, Log, "UDP receiver listening on %ls:%d (multicast=%ls, allowed senders=%d, recvBuf=%d).",
		*BindAddr.ToString(false), BindAddr.GetPort(), MulticastGroup.IsEmpty() ? TEXT("none") : *MulticastGroup, AllowedSources.Num(), AppliedSize);
	if (!O3DTransportOptions::IsLoopbackHost(BindTarget.Host))
	{
		O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP receiver listens on %ls:%d, reachable from other machines. The stream has no authentication or encryption; set 127.0.0.1 to accept only this machine (USER_GUIDE, Network Exposure).", *BindAddr.ToString(false), BindAddr.GetPort());
	}

	return FO3DTransportResult::Ok();
}

void FO3DSocketsUdpReceiver::DestroySocket()
{
	if (Socket && JoinedGroupAddr.IsValid())
	{
		if (JoinedInterfaceAddr.IsValid())
		{
			Socket->LeaveMulticastGroup(*JoinedGroupAddr, *JoinedInterfaceAddr);
		}
		else
		{
			Socket->LeaveMulticastGroup(*JoinedGroupAddr);
		}
	}
	JoinedGroupAddr.Reset();
	JoinedInterfaceAddr.Reset();
	if (Socket && SocketSubsystem)
	{
		SocketSubsystem->DestroySocket(Socket);
	}
	Socket = nullptr;
}

bool FO3DSocketsUdpReceiver::ProcessDatagram(const uint8* Data, int32 Bytes, TArray<uint8>& OutFrame, TUniquePtr<FFragmentState>& InState)
{
	OutFrame.Reset();

	if (Data == nullptr || Bytes <= 0)
	{
		return false;
	}

	// Policy check only: the receive buffer itself is always large enough
	// for any UDP datagram, so nothing is silently truncated (TRB-23).
	if (Bytes > MaxDatagramBytes + FReceiverConstants::FragmentHeaderSize)
	{
		int64 Suppressed = 0;
		if (UdpOversizeLog.ShouldLog(Suppressed))
		{
			O3D_LOG(LogSocketsUdpReceiver, Warning, "UDP datagram too large (%d bytes); %lld oversized since the last warning.", Bytes, Suppressed);
		}
		return false;
	}

	// A fragment is recognised by its magic ('O3DF', ADR 0009 item 5), never by whether its
	// bytes happen to describe a consistent fragment. Every other datagram is passed on whole,
	// as on every transport: the receiver's demux and frame check reject what is not an
	// envelope or a frame, and count it.
	if (udpClassifyDatagram(reinterpret_cast<const char*>(Data), static_cast<size_t>(Bytes)) == UdpDatagramKind::Fragment)
	{
		if (!IsFragmentPacket(Data, Bytes))
		{
			{
				FScopeLock Lock(&StatsMutex);
				Stats.ReceiveErrors++;
			}
			O3D_LOG(LogSocketsUdpReceiver, Verbose, "Discarded UDP fragment with an inconsistent header (size=%d).", Bytes);
			return false;
		}
		return HandleFragment(Data, Bytes, OutFrame, InState);
	}

	OutFrame.SetNum(Bytes);
	FMemory::Memcpy(OutFrame.GetData(), Data, Bytes);
	return true;
}

bool FO3DSocketsUdpReceiver::HandleFragment(const uint8* Data, int32 Bytes, TArray<uint8>& OutFrame, TUniquePtr<FFragmentState>& InState)
{
	if (!InState)
	{
		InState = MakeUnique<FFragmentState>(MakeUdpReassemblyConfig(MaxFrameBytes));
	}

	// Reassembly is keyed on (sender, message id) so two senders reusing the
	// same ids cannot corrupt each other's messages.
	uint64 SourceKey = 0;
	if (RecvAddr.IsValid())
	{
		SourceKey = (static_cast<uint64>(GetTypeHash(RecvAddr->ToString(false))) << 32)
			| static_cast<uint64>(static_cast<uint32>(RecvAddr->GetPort()));
	}

	if (!InState->Mapper.addFragment(SourceKey, reinterpret_cast<const char*>(Data), static_cast<size_t>(Bytes), UdpReceiverNowMilliseconds()))
	{
		O3D_LOG(LogSocketsUdpReceiver, Verbose, "Discarded malformed UDP fragment (size=%d).", Bytes);
		return false;
	}

	std::vector<char>& Combined = CombinedScratch;
	if (InState->Mapper.getFrame(Combined))
	{
		if (Combined.size() > static_cast<size_t>(MaxFrameBytes))
		{
			int64 Suppressed = 0;
			if (UdpOversizeLog.ShouldLog(Suppressed))
			{
				O3D_LOG(LogSocketsUdpReceiver, Warning, "Reassembled UDP payload exceeds safety cap (%llu bytes). Dropping; %lld oversized since the last warning.", static_cast<unsigned long long>(Combined.size()), Suppressed);
			}
			return false;
		}

		OutFrame.SetNum(static_cast<int32>(Combined.size()));
		if (OutFrame.Num() > 0)
		{
			FMemory::Memcpy(OutFrame.GetData(), Combined.data(), OutFrame.Num());
		}
	}

	return true;
}

bool FO3DSocketsUdpReceiver::IsFragmentPacket(const uint8* Data, int32 Bytes) const
{
	if (Bytes < FReceiverConstants::FragmentHeaderSize)
	{
		return false;
	}

	UdpFragmentHeader Header;
	if (!readUdpFragmentHeader(reinterpret_cast<const char*>(Data), static_cast<size_t>(Bytes), Header))
	{
		return false;
	}
	const uint32 Sequence = Header.seq;
	const uint32 TotalSize = Header.totalSize;
	const uint32 FragmentSize = Header.fragSize;

	if (FragmentSize == 0 || FragmentSize > static_cast<uint32>(MaxDatagramBytes))
	{
		return false;
	}

	if (TotalSize == 0 || TotalSize > static_cast<uint32>(MaxFrameBytes))
	{
		return false;
	}

	const uint32 FrameCount = (TotalSize + FragmentSize - 1) / FragmentSize;
	if (FrameCount == 0 || FrameCount > 4096)
	{
		return false;
	}

	if (Sequence >= FrameCount)
	{
		return false;
	}

	const uint32 ExpectedPayload = (Sequence == FrameCount - 1)
		? (TotalSize - (FrameCount - 1) * FragmentSize)
		: FragmentSize;

	const uint32 ActualPayload = static_cast<uint32>(Bytes - FReceiverConstants::FragmentHeaderSize);
	return ActualPayload == ExpectedPayload;
}

#endif // O3D_WITH_TRANSPORT_SOCKETS
