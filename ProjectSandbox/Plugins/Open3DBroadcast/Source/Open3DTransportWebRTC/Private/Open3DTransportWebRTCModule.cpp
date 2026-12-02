// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"
#include "Logging/LogMacros.h"
#include "O3DEngineCompat.h"

#if O3D_WITH_TRANSPORT_WEBRTC
#include "O3DFfiLibrary.h"
#include "Sender/WebRTCSender.h"
#include "Receiver/WebRTCReceiver.h"
#include "Shared/WebRTCFfiLibrary.h"
#include "Shared/LiveKitFfiApi.h"
#include "Shared/WebRTCUtils.h"
#include "Shared/WebRTCVideo.h"
#include "O3DSecretStore.h"
#include "O3DTransportOptionSchema.h"
#include "Transport/O3DTransportOptions.h"
#include "Transport/O3DTransportRegistry.h"

DEFINE_LOG_CATEGORY(LogO3DWebRTCSender);
DEFINE_LOG_CATEGORY(LogO3DWebRTCReceiver);

#define LOCTEXT_NAMESPACE "Open3DTransportWebRTC"

namespace WebRTCConfig
{
	/** Registered transport name; the secret store and the credential profile option are keyed by it. */
	static constexpr TCHAR TransportName[] = TEXT("WebRTC");

	static constexpr const TCHAR* UrlOptionKey = WebRTCUtils::UrlOptionKey;
	static constexpr const TCHAR* TokenOptionKey = WebRTCUtils::TokenOptionKey;
	static constexpr const TCHAR* TokenEndpointAuthKey = WebRTCUtils::TokenEndpointAuthOptionKey;
	static constexpr const TCHAR* UseAutoTokenFetchKey = WebRTCUtils::UseAutoTokenFetchOptionKey;
	static constexpr const TCHAR* TokenEndpointUrlKey = WebRTCUtils::TokenEndpointUrlOptionKey;
	static constexpr const TCHAR* TokenRefreshLeadTimeKey = WebRTCUtils::TokenRefreshLeadTimeOptionKey;
	// LiveKit room requested from the token endpoint; must match on sender and receiver (TRF-25).
	static constexpr const TCHAR* RoomOptionKey = WebRTCUtils::RoomOptionKey;

	// Token refresh lead time constants
	static constexpr int32 MinTokenRefreshLeadTimeSec = 60;     // 1 minute
	static constexpr int32 MaxTokenRefreshLeadTimeSec = 3600;   // 1 hour
	static constexpr int32 DefaultTokenRefreshLeadTimeSec = WebRTCUtils::DefaultTokenRefreshLeadTimeSec; // 5 minutes

	/** Non-secret option selecting the credential profile ("webrtc.credentialProfile"). */
	static FString GetCredentialProfileKey()
	{
		return FO3DSecretStore::MakeCredentialProfileOptionKey(TransportName);
	}

	/**
	 * Fills the fields both roles share from the role's options (WP-A1 PR 5a: the configure
	 * functions take an FO3DTransportOptionsView, so the transport reads neither the sender component
	 * nor the source settings). The token, auto-fetch, endpoint and refresh settings are no longer
	 * config fields: the sender and receiver read them from the options and Config.Secrets
	 * (WebRTCUtils::ReadTokenSettings), so nothing is copied here. The token stays in
	 * Config.Secrets only (ADR 0004).
	 */
	static void ApplyCommonOptions(const FO3DTransportOptionsView& Options, FO3DTransportConfig& Config)
	{
		const FString UrlValue = O3DTransportOptions::GetString(Options, UrlOptionKey);
		const FString RoomValue = O3DTransportOptions::GetString(Options, RoomOptionKey);

		Config.Uri = UrlValue;
		// Trimmed copies, as before WP-A1 PR 5a.
		Config.AdvancedParams.Add(UrlOptionKey, UrlValue);
		Config.AdvancedParams.Add(RoomOptionKey, RoomValue);
	}
}

/**
 * Option schema (ADR 0010 §4), the same for both roles; the editor module renders it. The two
 * secrets are Secret fields: the editor shows a password box that opens empty, a Clear button, a
 * "Remember on this machine" box and a status line, and writes to FO3DSecretStore only (ADR 0004).
 * Their entries are the secret declaration, environment variable included (ADR 0004 item 1, ADR
 * 0007 item 8, WP-A1 PR 5c).
 */
namespace WebRTCSchema
{
	static FO3DTransportOptionSchema Make(bool bSender)
	{
		const TFunction<bool(const TMap<FString, FString>&)> WhenAutoFetch = O3DTransportOptions::VisibleWhenBool(WebRTCConfig::UseAutoTokenFetchKey, true);
		const TFunction<bool(const TMap<FString, FString>&)> WhenManualToken = O3DTransportOptions::VisibleWhenBool(WebRTCConfig::UseAutoTokenFetchKey, false);

		FO3DTransportOptionField Url;
		Url.Key = WebRTCConfig::UrlOptionKey;
		Url.DisplayName = LOCTEXT("WebRTCUrlLabel", "LiveKit Host");
		Url.Tooltip = LOCTEXT("WebRTCUrlTooltip", "The WebSocket URL of your LiveKit server (e.g., wss://livekit.example.com)");
		Url.Type = EO3DTransportOptionType::Url;
		Url.Hint = LOCTEXT("WebRTCUrlHint", "e.g., wss://livekit.example.com or ws://127.0.0.1:7880");

		FO3DTransportOptionField AutoFetch;
		AutoFetch.Key = WebRTCConfig::UseAutoTokenFetchKey;
		AutoFetch.DisplayName = LOCTEXT("WebRTCUseAutoTokenFetchLabel", "Use Auto Token Fetch");
		AutoFetch.Tooltip = LOCTEXT("WebRTCUseAutoTokenFetchTooltip", "Automatically fetch JWT tokens from a token generator endpoint instead of manually entering them. Requires a token server that implements the LiveKit token generation API.");
		AutoFetch.Type = EO3DTransportOptionType::Bool;
		AutoFetch.Default = TEXT("false");

		FO3DTransportOptionField Profile;
		Profile.Key = WebRTCConfig::GetCredentialProfileKey();
		Profile.DisplayName = LOCTEXT("WebRTCProfileLabel", "Credential Profile");
		Profile.Tooltip = LOCTEXT("WebRTCProfileTooltip", "Names the stored credentials this component or source uses (saved with it; the credentials are not). Leave empty for 'default'.");
		Profile.Type = EO3DTransportOptionType::String;
		Profile.Default = FO3DSecretStore::DefaultProfile();

		FO3DTransportOptionField Token;
		Token.Key = WebRTCConfig::TokenOptionKey;
		Token.DisplayName = LOCTEXT("WebRTCTokenLabel", "Access Token");
		Token.Tooltip = FText::Format(LOCTEXT("WebRTCTokenTooltip", "LiveKit JWT access token, used when Auto Token Fetch is off. Kept out of the level, Blueprint, ini and LiveLink presets. Can also come from the {0} environment variable."),
			FText::FromString(WebRTCUtils::TokenEnvVar));
		Token.Type = EO3DTransportOptionType::Secret;
		Token.SecretEnvVar = WebRTCUtils::TokenEnvVar;
		Token.Hint = LOCTEXT("WebRTCTokenHint", "Paste a LiveKit access token");
		Token.VisibleWhen = WhenManualToken;

		FO3DTransportOptionField Endpoint;
		Endpoint.Key = WebRTCConfig::TokenEndpointUrlKey;
		Endpoint.DisplayName = LOCTEXT("WebRTCTokenEndpointLabel", "Token Endpoint URL");
		Endpoint.Tooltip = LOCTEXT("WebRTCTokenEndpointTooltip", "The HTTPS endpoint that issues LiveKit tokens (e.g., https://myserver.com/token). It receives room, identity and role, must authenticate the caller and decides the grants. Plain http:// is accepted only for localhost, 127.0.0.1 and ::1.");
		Endpoint.Type = EO3DTransportOptionType::Url;
		Endpoint.Hint = LOCTEXT("WebRTCTokenEndpointHint", "https://myserver.com/token");
		Endpoint.VisibleWhen = WhenAutoFetch;

		FO3DTransportOptionField EndpointAuth;
		EndpointAuth.Key = WebRTCConfig::TokenEndpointAuthKey;
		EndpointAuth.DisplayName = LOCTEXT("WebRTCEndpointAuthLabel", "Token Endpoint Credential");
		EndpointAuth.Tooltip = FText::Format(LOCTEXT("WebRTCEndpointAuthTooltip", "Credential for your token endpoint, sent as 'Authorization: Bearer <value>'. The endpoint must authenticate callers and decide their grants. Can also come from the {0} environment variable."),
			FText::FromString(WebRTCUtils::TokenEndpointAuthEnvVar));
		EndpointAuth.Type = EO3DTransportOptionType::Secret;
		EndpointAuth.SecretEnvVar = WebRTCUtils::TokenEndpointAuthEnvVar;
		EndpointAuth.Hint = LOCTEXT("WebRTCEndpointAuthHint", "Bearer credential for your token endpoint");
		EndpointAuth.VisibleWhen = WhenAutoFetch;

		FO3DTransportOptionField Room;
		Room.Key = WebRTCConfig::RoomOptionKey;
		Room.DisplayName = LOCTEXT("WebRTCRoomLabel", "Room");
		Room.Tooltip = LOCTEXT("WebRTCRoomTooltip", "LiveKit room requested from the token endpoint. Use the same room on the sender and the receiver. Required for Auto Token Fetch.");
		Room.Type = EO3DTransportOptionType::String;
		Room.Hint = LOCTEXT("WebRTCRoomHint", "e.g., my-stage");
		Room.VisibleWhen = WhenAutoFetch;

		FO3DTransportOptionField LeadTime;
		LeadTime.Key = WebRTCConfig::TokenRefreshLeadTimeKey;
		LeadTime.DisplayName = LOCTEXT("WebRTCTokenRefreshLeadTimeLabel", "Token Refresh Lead Time (seconds)");
		LeadTime.Tooltip = LOCTEXT("WebRTCTokenRefreshLeadTimeTooltip", "How many seconds before token expiry to trigger an automatic refresh. Default is 300 seconds (5 minutes).");
		LeadTime.Type = EO3DTransportOptionType::Int;
		LeadTime.Default = FString::FromInt(WebRTCConfig::DefaultTokenRefreshLeadTimeSec);
		LeadTime.Min = WebRTCConfig::MinTokenRefreshLeadTimeSec;
		LeadTime.Max = WebRTCConfig::MaxTokenRefreshLeadTimeSec;
		LeadTime.VisibleWhen = WhenAutoFetch;

		// Sender only: the receiver decodes whatever codec the track carries (WR-5).
		FO3DTransportOptionField VideoCodec;
		VideoCodec.Key = WebRTCVideo::CodecOptionKey;
		VideoCodec.DisplayName = LOCTEXT("WebRTCVideoCodecLabel", "Video Codec");
		VideoCodec.Tooltip = LOCTEXT("WebRTCVideoCodecTooltip", "Codec of the video tracks this sender publishes. Auto uses H.264 when a hardware H.264 encoder is available, otherwise VP8. H.264 needs a hardware encoder and falls back to VP8 without one; VP8, VP9 and AV1 without a hardware encoder are encoded in software by LiveKit's WebRTC library. Needs a LiveKit library with video.");
		VideoCodec.Type = EO3DTransportOptionType::Enum;
		VideoCodec.Default = TEXT("auto");
		VideoCodec.bRestartOnChange = true;
		{
			const TPair<const TCHAR*, FText> Choices[] = {
				{ TEXT("auto"), LOCTEXT("WebRTCVideoCodecAuto", "Auto") },
				{ TEXT("h264"), LOCTEXT("WebRTCVideoCodecH264", "H.264 (hardware)") },
				{ TEXT("vp8"), LOCTEXT("WebRTCVideoCodecVP8", "VP8") },
				{ TEXT("vp9"), LOCTEXT("WebRTCVideoCodecVP9", "VP9") },
				{ TEXT("av1"), LOCTEXT("WebRTCVideoCodecAV1", "AV1") },
			};
			for (const TPair<const TCHAR*, FText>& Choice : Choices)
			{
				FO3DTransportOptionEnumValue Value;
				Value.Value = Choice.Key;
				Value.DisplayName = Choice.Value;
				VideoCodec.EnumValues.Add(MoveTemp(Value));
			}
		}

		FO3DTransportOptionSchema Schema;
		Schema.Add(MoveTemp(Url));
		Schema.Add(MoveTemp(AutoFetch));
		Schema.Add(MoveTemp(Profile));
		Schema.Add(MoveTemp(Token));
		Schema.Add(MoveTemp(Endpoint));
		Schema.Add(MoveTemp(EndpointAuth));
		Schema.Add(MoveTemp(Room));
		Schema.Add(MoveTemp(LeadTime));
		if (bSender)
		{
			Schema.Add(MoveTemp(VideoCodec));
		}
		return Schema;
	}
}

class FOpen3DTransportWebRTCModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// livekit_ffi.dll is delay-loaded, so it must be loaded from the plugin folder before the
		// first call (TRF-28). Without it the transport is not registered at all: a factory would
		// otherwise hand out instances whose first FFI call fails on delay-load (TRF-14). The
		// other transports are not affected.
		TSharedRef<FO3DFfiLibrary, ESPMode::ThreadSafe> NewLibrary = MakeShared<FO3DFfiLibrary, ESPMode::ThreadSafe>(O3DWebRTCFfi::MakeLiveKitLibraryDesc());
		if (!NewLibrary->Load())
		{
			O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC transport not registered: %ls", *NewLibrary->GetStatusMessage());
			return;
		}
		Library = NewLibrary;

		// The import library predates livekit_ffi's video API, so it is looked up in the loaded DLL
		// (WR-5, WR-6); without it the transport has no video and works as before.
		if (SetLinkedLkVideoExports([&NewLibrary](const TCHAR* SymbolName) { return NewLibrary->GetExport(SymbolName); }))
		{
			const uint32 Abi = GetLinkedLkFfiApi().lk_get_abi_version();
			O3D_LOG(LogO3DWebRTCSender, Log, "LiveKit FFI video available (ABI %u.%u)", Abi >> 16, Abi & 0xFFFFu);
		}
		else
		{
			O3D_LOG(LogO3DWebRTCSender, Log, "LiveKit FFI has no video API (ABI %u.%u or later needed); WebRTC sends and receives no video.", LkVideoAbiMajor, LkVideoAbiMinor);
		}

		// One descriptor for the transport name (ADR 0007 item 4, WP-A1): factories, configure
		// functions, secret declarations and option schemas.
		FO3DTransportDescriptor Descriptor;
		Descriptor.Name = WebRTCConfig::TransportName;
		Descriptor.OwningModule = TEXT("Open3DTransportWebRTC");

		// The registry tracks every instance it creates, so unregistering drains them before
		// ShutdownModule unloads livekit_ffi (ADR 0007 item 5, WP-A1 PR 2).
		Descriptor.CreateSender = []() -> TSharedPtr<IOpen3DSender, ESPMode::ThreadSafe>
		{
			return MakeShared<FO3DWebRTCSender, ESPMode::ThreadSafe>();
		};
		Descriptor.CreateReceiver = []() -> TSharedPtr<IOpen3DReceiver, ESPMode::ThreadSafe>
		{
			return MakeShared<FO3DWebRTCReceiver, ESPMode::ThreadSafe>();
		};
		// Delivery depends on webrtc.prefer_lossy (ADR 0005 (iii), ADR 0007 item 4).
		Descriptor.GetCapabilities = [](const FO3DTransportConfig& Config) { return WebRTCUtils::GetCapabilities(Config, GetLinkedLkFfiApi().HasVideo()); };

		// Sender side. The schema's Secret entries declare the secrets (WP-A1 PR 5c).
		Descriptor.ConfigureSender = [](const FO3DTransportOptionsView& Options, FO3DTransportConfig& Config)
		{
			Config.Transport = WebRTCConfig::TransportName;
			WebRTCConfig::ApplyCommonOptions(Options, Config);
			Config.Role = EO3DTransportRole::Sender;
		};
		Descriptor.SenderOptions.OptionSchema = WebRTCSchema::Make(/*bSender=*/true);

		// Receiver side. The schema's Secret entries declare the secrets (WP-A1 PR 5c).
		Descriptor.ConfigureReceiver = [](const FO3DTransportOptionsView& Options, FO3DTransportConfig& Config)
		{
			Config.Transport = WebRTCConfig::TransportName;
			WebRTCConfig::ApplyCommonOptions(Options, Config);
			Config.StreamId = TEXT("WebRTCStream");
			Config.Role = EO3DTransportRole::Receiver;
			// Config.Audio.bEnableAudio is set by the receiver source before this runs; the audio
			// stream label is derived from StreamId.
		};
		Descriptor.ReceiverOptions.OptionSchema = WebRTCSchema::Make(/*bSender=*/false);

		Registration = FO3DTransportRegistry::Get().Register(MoveTemp(Descriptor));
		if (!Registration.IsValid())
		{
			// The registry logged why (for example the name is already taken). The library stays
			// loaded so ShutdownModule unloads it as usual.
			O3D_LOG(LogO3DWebRTCSender, Error, "WebRTC transport not registered; see the previous message.");
			return;
		}

		O3D_LOG(LogO3DWebRTCSender, Log, "Open3D WebRTC transport module started (LiveKit FFI backend)");
	}

	virtual void ShutdownModule() override
	{
		if (!Library.IsValid())
		{
			// StartupModule registered nothing (livekit_ffi missing), so there
			// is nothing to unregister, and a registration under this name belongs to someone else.
			return;
		}

		// Unregister the transport, which drains it (ADR 0007 item 5, WP-A1 PR 2; TRF-14): no new
		// instances, the sender components and LiveLink sources stop and release theirs
		// (OnTransportUnregistering), and the registry stops and reports any that are left. The
		// handle only removes this module's own registration.
		Registration.Reset();

		// Then free the FFI handle. FO3DFfiLibrary keeps livekit_ffi loaded while the registry
		// still counts a live WebRTC instance.
		Library->Unload();
		Library.Reset();
		SetLinkedLkVideoExports([](const TCHAR*) -> void* { return nullptr; });

		O3D_LOG(LogO3DWebRTCSender, Log, "Open3D WebRTC transport module shut down");
	}

private:
	/**
	 * livekit_ffi. Set once the library loaded, so ShutdownModule knows whether there is anything
	 * to undo; unloaded there after the registration is reset (drained).
	 */
	TSharedPtr<FO3DFfiLibrary, ESPMode::ThreadSafe> Library;

	/** The one registration of "WebRTC" (ADR 0007 item 4, WP-A1). */
	FO3DTransportRegistration Registration;
};

#else // O3D_WITH_TRANSPORT_WEBRTC

DEFINE_LOG_CATEGORY_STATIC(LogOpen3DTransportWebRTCModule, Log, All);

/**
 * Stub module, compiled when O3D_WITH_TRANSPORT_WEBRTC is 0: the transport was switched off with that
 * environment variable, or the target platform has no prebuilt livekit_ffi
 * (O3DBuildFlags in Open3DBroadcastBuildFlags.Build.cs). It registers nothing.
 */
class FOpen3DTransportWebRTCModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		O3D_LOG(LogOpen3DTransportWebRTCModule, Display, "Open3D WebRTC transport is not available in this build (O3D_WITH_TRANSPORT_WEBRTC=0).");
	}

	virtual void ShutdownModule() override {}
};

#endif // O3D_WITH_TRANSPORT_WEBRTC

IMPLEMENT_MODULE(FOpen3DTransportWebRTCModule, Open3DTransportWebRTC)

#undef LOCTEXT_NAMESPACE
