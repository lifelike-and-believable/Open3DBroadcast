// Copyright 2026 Lifelike & Believable. All Rights Reserved.
// Portions Copyright (c) Open3DStream Contributors

#if O3D_WITH_TRANSPORT_MOQ // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "Shared/MoQHelpers.h"
#include "Math/UnrealMathUtility.h"
#include "O3DRedact.h"
#include "Transport/O3DTransportOptions.h"

namespace MoQHelpers
{
	FO3DTransportCapabilities GetCapabilities(const FO3DTransportConfig& /*Config*/)
	{
		FO3DTransportCapabilities Caps;
		Caps.bSend = true;
		Caps.bReceive = true;
		Caps.bAudioSend = true;
		Caps.bAudioReceive = true;
		Caps.bControl = true;
		Caps.bVideoSend = true;
		Caps.bVideoReceive = true;
		Caps.Delivery = EO3DDeliveryGuarantee::Unreliable;
		return Caps;
	}

	/** The trimmed value of Key (case-insensitive), or empty (O3DTransportOptions, WP-A1 PR 4e). */
	static FString GetMoQOption(const FO3DTransportConfig& Config, const TCHAR* Key)
	{
		return O3DTransportOptions::GetString(Config.AdvancedParams, Key);
	}

	/** Namespace without its empty fields: "/a//b/" gives "a/b". */
	static FString RemoveEmptyNamespaceFields(const FString& Namespace)
	{
		TArray<FString> Fields;
		Namespace.ParseIntoArray(Fields, TEXT("/"), /*InCullEmpty=*/true);
		return FString::Join(Fields, TEXT("/"));
	}

	FString SanitizeComponent(const FString& Value, bool bAllowSlash)
	{
		FString Result;
		Result.Reserve(Value.Len());

		for (const TCHAR Character : Value)
		{
			if (FChar::IsAlnum(Character) || Character == TEXT('_') || Character == TEXT('-') || (bAllowSlash && Character == TEXT('/')))
			{
				Result.AppendChar(Character);
			}
			else if (FChar::IsWhitespace(Character))
			{
				Result.AppendChar(TEXT('_'));
			}
		}

		Result.TrimStartAndEndInline();
		
		// Apply length limit
		if (bAllowSlash && Result.Len() > kMaxNamespaceLength)
		{
			Result.LeftInline(kMaxNamespaceLength);
		}
		else if (!bAllowSlash && Result.Len() > kMaxTrackNameLength)
		{
			Result.LeftInline(kMaxTrackNameLength);
		}

		// After the cut, which can leave a trailing '/', and after the filter, which can empty a field.
		return bAllowSlash ? RemoveEmptyNamespaceFields(Result) : Result;
	}

	static FString BuildNamespaceWithPrefix(const FO3DTransportConfig& Config, const TCHAR* Prefix)
	{
		FString Namespace = GetMoQOption(Config, kKeyTrackNamespace);
		if (Namespace.IsEmpty())
		{
			Namespace = GetMoQOption(Config, kKeyTrackNamespaceAlt);
		}
		// Before the prefix test below, so that "/mocap/x" is still the mocap namespace "mocap/x".
		Namespace = RemoveEmptyNamespaceFields(Namespace);

		if (Namespace.IsEmpty())
		{
			FString SessionId = GetMoQOption(Config, kKeySessionId);
			if (SessionId.IsEmpty())
			{
				SessionId = Config.StreamId;
				SessionId.TrimStartAndEndInline();

				int32 SlashIdx = INDEX_NONE;
				if (SessionId.FindChar('/', SlashIdx))
				{
					SessionId = SessionId.Left(SlashIdx);
				}
			}

			if (SessionId.IsEmpty())
			{
				SessionId = kDefaultSessionName;
			}

			SessionId = SanitizeComponent(SessionId, false);
			Namespace = FString::Printf(TEXT("%s/%s"), Prefix, *SessionId);
		}
		else
		{
			// Replace the prefix if the namespace starts with mocap/ or audio/
			// Calculate prefix lengths dynamically to avoid magic numbers
			static const int32 MocapPrefixLen = FCString::Strlen(kMocapNamespacePrefix) + 1; // +1 for slash
			static const int32 AudioPrefixLen = FCString::Strlen(kAudioNamespacePrefix) + 1; // +1 for slash
			
			if (Namespace.StartsWith(TEXT("mocap/"), ESearchCase::IgnoreCase))
			{
				Namespace = FString::Printf(TEXT("%s/%s"), Prefix, *Namespace.Mid(MocapPrefixLen));
			}
			else if (Namespace.StartsWith(TEXT("audio/"), ESearchCase::IgnoreCase))
			{
				Namespace = FString::Printf(TEXT("%s/%s"), Prefix, *Namespace.Mid(AudioPrefixLen));
			}
		}

		return SanitizeComponent(Namespace, true);
	}

	FString BuildDefaultMocapNamespace(const FO3DTransportConfig& Config)
	{
		return BuildNamespaceWithPrefix(Config, kMocapNamespacePrefix);
	}

	FString BuildDefaultAudioNamespace(const FO3DTransportConfig& Config)
	{
		const FString Namespace = BuildNamespaceWithPrefix(Config, kAudioNamespacePrefix);
		const FString Mocap = BuildDefaultMocapNamespace(Config);
		if (Namespace != Mocap)
		{
			return Namespace;
		}
		// A custom namespace the prefix swap leaves unchanged: audio must not share the mocap track.
		return SanitizeComponent(FString::Printf(TEXT("%s/%s"), kAudioNamespacePrefix, *Mocap), true);
	}

	FString BuildDefaultControlNamespace(const FO3DTransportConfig& Config)
	{
		const FString Namespace = BuildNamespaceWithPrefix(Config, kControlNamespacePrefix);
		const FString Mocap = BuildDefaultMocapNamespace(Config);
		if (Namespace != Mocap)
		{
			return Namespace;
		}
		// A custom namespace the prefix swap leaves unchanged: control must not ride the mocap track.
		return SanitizeComponent(FString::Printf(TEXT("%s/%s"), kControlNamespacePrefix, *Mocap), true);
	}

	FString BuildDefaultVideoNamespace(const FO3DTransportConfig& Config)
	{
		const FString Namespace = BuildNamespaceWithPrefix(Config, kVideoNamespacePrefix);
		const FString Mocap = BuildDefaultMocapNamespace(Config);
		if (Namespace != Mocap)
		{
			return Namespace;
		}
		// A custom namespace the prefix swap leaves unchanged: video must not ride the mocap track.
		return SanitizeComponent(FString::Printf(TEXT("%s/%s"), kVideoNamespacePrefix, *Mocap), true);
	}

	FString BuildDefaultTrackName(const FO3DTransportConfig& Config)
	{
		FString TrackName = GetMoQOption(Config, kKeyTrackName);
		if (TrackName.IsEmpty())
		{
			TrackName = GetMoQOption(Config, kKeyTrackNameAlt);
		}

		if (TrackName.IsEmpty())
		{
			TrackName = Config.StreamId;
			TrackName.TrimStartAndEndInline();

			int32 SlashIdx = INDEX_NONE;
			if (TrackName.FindLastChar('/', SlashIdx))
			{
				TrackName = TrackName.Mid(SlashIdx + 1);
			}
		}

		if (TrackName.IsEmpty())
		{
			TrackName = kDefaultTrackName;
		}

		TrackName = SanitizeComponent(TrackName, false);
		if (TrackName.IsEmpty())
		{
			TrackName = kDefaultTrackName;
		}

		return TrackName;
	}

	FString ResolveRelayUrl(const FO3DTransportConfig& Config)
	{
		FString Relay = GetMoQOption(Config, kKeyRelayUrl);
		if (Relay.IsEmpty())
		{
			Relay = GetMoQOption(Config, kKeyRelayUrlAlt);
		}
		if (Relay.IsEmpty())
		{
			Relay = Config.Uri;
		}

		Relay.TrimStartAndEndInline();
		return Relay;
	}

	bool ValidateNamespaceFields(const FString& Namespace, const TCHAR* TrackLabel, FString& OutError)
	{
		int32 NumFields = 1;
		for (const TCHAR Character : Namespace)
		{
			NumFields += Character == TEXT('/') ? 1 : 0;
		}
		if (NumFields <= kMaxNamespaceFields)
		{
			return true;
		}
		OutError = FString::Printf(TEXT("The %s track's namespace has %d '/'-separated fields and the relay accepts at most %d; shorten Track Namespace (track_namespace)"),
			TrackLabel, NumFields, kMaxNamespaceFields);
		return false;
	}

	FString ResolveRelayToken(const FO3DTransportConfig& Config)
	{
		return O3DTransportOptions::GetString(Config.Secrets, kKeyRelayToken);
	}

	/** Index of the first '/', '?' or '#' after the scheme's "://" (or from the start), or Len. */
	static int32 FindAuthorityEnd(const FString& Url)
	{
		const int32 SchemeSepIdx = Url.Find(TEXT("://"), ESearchCase::CaseSensitive);
		const int32 Start = (SchemeSepIdx == INDEX_NONE) ? 0 : SchemeSepIdx + 3;
		for (int32 Index = Start; Index < Url.Len(); ++Index)
		{
			const TCHAR Character = Url[Index];
			if (Character == TEXT('/') || Character == TEXT('?') || Character == TEXT('#'))
			{
				return Index;
			}
		}
		return Url.Len();
	}

	/** The path of Url: from the end of its authority to the query or fragment. Empty when it has none. */
	static FString ExtractUrlPath(const FString& Url)
	{
		FString Path = Url.Mid(FindAuthorityEnd(Url));
		int32 CutIdx = INDEX_NONE;
		if (Path.FindChar(TEXT('?'), CutIdx))
		{
			Path.LeftInline(CutIdx);
		}
		if (Path.FindChar(TEXT('#'), CutIdx))
		{
			Path.LeftInline(CutIdx);
		}
		return Path;
	}

	/**
	 * True when Segment can be one segment of a URL path that reaches moq_connect unchanged and is
	 * accepted there. moq-ffi parses the URL with the url crate, which percent-encodes control
	 * characters, space, non-ASCII and '"', '<', '>', '^', '`', '{', '}' in a path and reads a
	 * backslash as '/'; moq_connect then refuses any path with a '%' or an empty segment.
	 */
	static bool IsAcceptablePathSegment(const FString& Segment)
	{
		if (Segment.IsEmpty())
		{
			return false;
		}
		for (const TCHAR Character : Segment)
		{
			if (Character < 0x21 || Character > 0x7E)
			{
				return false;
			}
			switch (Character)
			{
			case TEXT('/'):
			case TEXT('\\'):
			case TEXT('?'):
			case TEXT('#'):
			case TEXT('%'):
			case TEXT('"'):
			case TEXT('<'):
			case TEXT('>'):
			case TEXT('^'):
			case TEXT('`'):
			case TEXT('{'):
			case TEXT('}'):
				return false;
			default:
				break;
			}
		}
		return true;
	}

	/** True when Path (as ExtractUrlPath gives it) is one moq_connect accepts; trailing slashes are fine. */
	static bool IsAcceptableConnectPath(const FString& Path)
	{
		// Every accepted character is ASCII, so characters are bytes here.
		if (Path.Len() > kMaxConnectPathBytes)
		{
			return false;
		}
		FString Trimmed = Path;
		while (Trimmed.EndsWith(TEXT("/")))
		{
			Trimmed.LeftChopInline(1);
		}
		if (Trimmed.IsEmpty())
		{
			return true;
		}
		TArray<FString> Segments;
		Trimmed.Mid(1).ParseIntoArray(Segments, TEXT("/"), /*InCullEmpty=*/false);
		for (const FString& Segment : Segments)
		{
			if (!IsAcceptablePathSegment(Segment))
			{
				return false;
			}
		}
		return true;
	}

	bool BuildConnectUrl(const FString& RelayUrl, const FString& Token, FString& OutUrl, FString& OutError)
	{
		if (Token.IsEmpty())
		{
			// moq_connect refuses such a path every time, so retrying it would never end.
			if (!IsAcceptableConnectPath(ExtractUrlPath(RelayUrl)))
			{
				OutError = FString::Printf(TEXT("Relay URL (relay_url) has a path the relay connection does not accept: an empty segment (\"//\"), a '%%', a character that would need escaping, or more than %d bytes"),
					kMaxConnectPathBytes);
				return false;
			}
			OutUrl = RelayUrl;
			return true;
		}

		if (!IsAcceptablePathSegment(Token) || Token == TEXT(".") || Token == TEXT(".."))
		{
			OutError = TEXT("Relay Token (relay_token) must be a single URL path segment of printable ASCII characters, without spaces and without / \\ ? # % \" < > ^ ` { }");
			return false;
		}
		if (Token.Len() + 1 > kMaxConnectPathBytes)
		{
			OutError = FString::Printf(TEXT("Relay Token (relay_token) is too long: with it the relay URL path would exceed %d bytes"), kMaxConnectPathBytes);
			return false;
		}

		// Replacing or extending a path the user set could reach the wrong relay path, so a URL
		// that has one is refused rather than guessed at.
		const int32 AuthorityEnd = FindAuthorityEnd(RelayUrl);
		const FString Rest = RelayUrl.Mid(AuthorityEnd);
		if (!Rest.IsEmpty() && Rest != TEXT("/"))
		{
			OutError = TEXT("With a Relay Token set, Relay URL must be the relay address only (scheme, host and port), without a path, query or fragment");
			return false;
		}

		OutUrl = RelayUrl.Left(AuthorityEnd) + TEXT("/") + Token;
		return true;
	}

	FString RedactConnectSecrets(const FString& Text, const FString& ConnectUrl, const FString& Token)
	{
		FString Out = Text;
		if (!ConnectUrl.IsEmpty())
		{
			Out.ReplaceInline(*ConnectUrl, *O3DRedact::Url(ConnectUrl), ESearchCase::CaseSensitive);
		}
		if (!Token.IsEmpty())
		{
			Out.ReplaceInline(*Token, O3DRedact::Marker(), ESearchCase::CaseSensitive);
		}

		// A token pasted into the Relay URL is its path; a message may quote the path alone.
		const FString Path = ExtractUrlPath(ConnectUrl);
		if (Path.Len() > 1)
		{
			Out.ReplaceInline(*Path, *(FString(TEXT("/")) + O3DRedact::Marker()), ESearchCase::CaseSensitive);
		}
		return Out;
	}

	FString DescribeSessionLoss(MoqConnectionState State, const FString& Reason, bool bEndedEarly, double UptimeSeconds)
	{
		if (bEndedEarly)
		{
			const FString Why = Reason.IsEmpty() ? FString() : FString::Printf(TEXT(" (%s)"), *Reason);
			return FString::Printf(TEXT("The relay ended the MoQ session %.1f s after it connected%s. The usual cause is a missing, wrong or expired Relay Token."),
				UptimeSeconds, *Why);
		}
		const TCHAR* const What = State == MOQ_STATE_FAILED ? TEXT("The MoQ session failed") : TEXT("The MoQ session disconnected");
		return Reason.IsEmpty() ? FString::Printf(TEXT("%s."), What) : FString::Printf(TEXT("%s: %s."), What, *Reason);
	}

	MoqDeliveryMode ResolveDeliveryMode(const FO3DTransportConfig& Config)
	{
		FString Mode = GetMoQOption(Config, kKeyDeliveryMode);
		if (Mode.IsEmpty())
		{
			Mode = GetMoQOption(Config, kKeyDeliveryModeAlt);
		}

		if (Mode.Equals(TEXT("datagram"), ESearchCase::IgnoreCase))
		{
			return MOQ_DELIVERY_DATAGRAM;
		}

		return MOQ_DELIVERY_STREAM;
	}

	uint64 ResolveQueueBytes(const FO3DTransportConfig& Config)
	{
		uint64 QueueBytes = kDefaultQueueBytes;
		FString QueueOverride = GetMoQOption(Config, kKeyQueueBytes);
		if (QueueOverride.IsEmpty())
		{
			QueueOverride = GetMoQOption(Config, kKeyQueueBytesAlt);
		}
		if (QueueOverride.IsEmpty())
		{
			QueueOverride = GetMoQOption(Config, kKeyQueueBytesAlt2);
		}

		int64 Parsed = 0;
		if (!QueueOverride.IsEmpty() && O3DTransportOptions::TryParseInt(QueueOverride, Parsed) && Parsed >= 0)
		{
			QueueBytes = static_cast<uint64>(Parsed);
		}

		QueueBytes = FMath::Clamp<uint64>(QueueBytes, kMinQueueBytes, kMaxQueueBytes);
		return QueueBytes;
	}

	double ComputeReconnectDelaySeconds(int32 ConsecutiveFailures)
	{
		const int32 Attempts = FMath::Clamp(ConsecutiveFailures, 0, 6);
		const double Delay = 0.5 * FMath::Pow(2.0, static_cast<double>(Attempts));
		return FMath::Clamp(Delay, kMinReconnectDelaySeconds, kMaxReconnectDelaySeconds);
	}

	double ComputeJitterUnit(uint64 JitterSeed, int32 ConsecutiveFailures)
	{
		// splitmix64 finaliser: cheap, stateless and well mixed.
		uint64 X = JitterSeed + 0x9E3779B97F4A7C15ull * (static_cast<uint64>(FMath::Max(ConsecutiveFailures, 0)) + 1ull);
		X = (X ^ (X >> 30)) * 0xBF58476D1CE4E5B9ull;
		X = (X ^ (X >> 27)) * 0x94D049BB133111EBull;
		X = X ^ (X >> 31);
		// Top 53 bits give a double in [0, 1).
		return static_cast<double>(X >> 11) * (1.0 / 9007199254740992.0);
	}

	double ComputeBackoffDelaySeconds(int32 ConsecutiveFailures, uint64 JitterSeed)
	{
		const double Base = ComputeReconnectDelaySeconds(ConsecutiveFailures);
		const double Unit = ComputeJitterUnit(JitterSeed, ConsecutiveFailures);
		return Base * (1.0 - kBackoffJitterFraction * Unit);
	}

	double ResolveConnectTimeoutSeconds(const FO3DTransportConfig& Config)
	{
		FString Value = GetMoQOption(Config, kKeyConnectTimeout);
		if (Value.IsEmpty())
		{
			Value = GetMoQOption(Config, kKeyConnectTimeoutAlt);
		}

		double Seconds = kDefaultConnectTimeoutSeconds;
		double Parsed = 0.0;
		if (!Value.IsEmpty() && O3DTransportOptions::TryParseDouble(Value, Parsed))
		{
			Seconds = Parsed;
		}

		return FMath::Clamp(Seconds, kMinConnectTimeoutSeconds, kMaxConnectTimeoutSeconds);
	}
}

#endif // O3D_WITH_TRANSPORT_MOQ
