// Copyright 2026 Lifelike & Believable. All Rights Reserved.
// Portions Copyright (c) Open3DStream Contributors

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DTransportTypes.h"
#include "O3DUnifiedMessage.h"
THIRD_PARTY_INCLUDES_START
#include "moq_ffi.h"
THIRD_PARTY_INCLUDES_END

/**
 * Shared helper functions and constants for MoQ transport.
 * Extracted from sender/receiver to reduce code duplication.
 */
namespace MoQHelpers
{
	// ─────────────────────────────────────────────────────────────────────────
	// Configuration Constants
	// ─────────────────────────────────────────────────────────────────────────
	
	/** Configuration key for relay URL */
	static constexpr TCHAR kKeyRelayUrl[] = TEXT("relay_url");
	static constexpr TCHAR kKeyRelayUrlAlt[] = TEXT("moq.relay");
	
	/**
	 * Secret option key for the relay connection token (ADR 0004). Its schema entry is Secret, so
	 * the value lives in FO3DSecretStore and reaches the transport only in
	 * FO3DTransportConfig::Secrets. No alternative key: an undeclared one would be an ordinary,
	 * saved option.
	 */
	static constexpr TCHAR kKeyRelayToken[] = TEXT("relay_token");
	/** Environment variable for the relay token; a non-default credential profile first tries "<NAME>__<PROFILE>". */
	static constexpr TCHAR kRelayTokenEnvVar[] = TEXT("O3DB_MOQ_RELAY_TOKEN");

	/** Configuration key for track namespace */
	static constexpr TCHAR kKeyTrackNamespace[] = TEXT("track_namespace");
	static constexpr TCHAR kKeyTrackNamespaceAlt[] = TEXT("moq.namespace");
	
	/** Configuration key for track name */
	static constexpr TCHAR kKeyTrackName[] = TEXT("track_name");
	static constexpr TCHAR kKeyTrackNameAlt[] = TEXT("moq.track");
	
	/** Configuration key for session ID */
	static constexpr TCHAR kKeySessionId[] = TEXT("moq.session");
	
	/** Configuration key for delivery mode */
	static constexpr TCHAR kKeyDeliveryMode[] = TEXT("delivery_mode");
	static constexpr TCHAR kKeyDeliveryModeAlt[] = TEXT("moq.delivery");
	
	/** Configuration key for queue bytes */
	static constexpr TCHAR kKeyQueueBytes[] = TEXT("queue_bytes");
	static constexpr TCHAR kKeyQueueBytesAlt[] = TEXT("moq.queue_bytes");
	static constexpr TCHAR kKeyQueueBytesAlt2[] = TEXT("moq.qbytes");

	/** Configuration key for the connect timeout in seconds (WP-S8, TRF-11) */
	static constexpr TCHAR kKeyConnectTimeout[] = TEXT("connect_timeout");
	static constexpr TCHAR kKeyConnectTimeoutAlt[] = TEXT("moq.connect_timeout");
	
	// ─────────────────────────────────────────────────────────────────────────
	// Queue Size Limits
	// ─────────────────────────────────────────────────────────────────────────
	
	/** Default queue size in bytes */
	constexpr uint64 kDefaultQueueBytes = 8ull * 1024ull * 1024ull;   // 8 MB
	
	/** Minimum queue size in bytes */
	constexpr uint64 kMinQueueBytes = 256ull * 1024ull;               // 256 KB
	
	/** Maximum queue size in bytes */
	constexpr uint64 kMaxQueueBytes = 256ull * 1024ull * 1024ull;     // 256 MB
	
	// ─────────────────────────────────────────────────────────────────────────
	// Timing Constants
	// ─────────────────────────────────────────────────────────────────────────
	
	/** Minimum reconnect delay in seconds */
	constexpr double kMinReconnectDelaySeconds = 0.5;
	
	/** Maximum reconnect delay in seconds */
	constexpr double kMaxReconnectDelaySeconds = 10.0;
	
	/** Share of a backoff delay removed by jitter: delays fall in [(1 - J) * base, base] */
	constexpr double kBackoffJitterFraction = 0.25;

	/**
	 * Default connect timeout in seconds. moq-ffi gives up after 30 s on its own; the transport
	 * abandons an attempt sooner and retries on a fresh client.
	 */
	constexpr double kDefaultConnectTimeoutSeconds = 15.0;
	constexpr double kMinConnectTimeoutSeconds = 1.0;
	constexpr double kMaxConnectTimeoutSeconds = 120.0;

	/**
	 * A session that ends sooner than this after it connected counts as a failed connect: the
	 * reconnect backoff keeps growing instead of starting over. A relay that refuses the relay
	 * token accepts the connection and ends the session a fraction of a second later, which
	 * would otherwise be retried twice a second for ever. As long as the longest backoff, so a
	 * session has to outlast one full wait before the backoff forgets the failures before it.
	 */
	constexpr double kMinStableSessionSeconds = kMaxReconnectDelaySeconds;

	/** Interval between error log messages to avoid spam */
	constexpr double kErrorLogIntervalSeconds = 5.0;
	
	/** Interval between drop log messages */
	constexpr double kDropLogIntervalSeconds = 2.0;
	
	// ─────────────────────────────────────────────────────────────────────────
	// Track Naming Constants
	// ─────────────────────────────────────────────────────────────────────────
	
	/** Default namespace prefix for mocap tracks */
	static constexpr TCHAR kMocapNamespacePrefix[] = TEXT("mocap");
	
	/** Default namespace prefix for audio tracks */
	static constexpr TCHAR kAudioNamespacePrefix[] = TEXT("audio");

	/** Default namespace prefix for control tracks (ADR 0011) */
	static constexpr TCHAR kControlNamespacePrefix[] = TEXT("control");

	/** Default namespace prefix for video tracks (ADR 0016 item 5) */
	static constexpr TCHAR kVideoNamespacePrefix[] = TEXT("video");
	
	/** Default track name when none specified */
	static constexpr TCHAR kDefaultTrackName[] = TEXT("primary");
	
	/** Default session name when none specified */
	static constexpr TCHAR kDefaultSessionName[] = TEXT("default");
	
	/** Maximum length for namespace components */
	constexpr int32 kMaxNamespaceLength = 256;
	
	/** Maximum length for track names */
	constexpr int32 kMaxTrackNameLength = 128;

	/** moq-ffi refuses a namespace with more fields ('/'-separated parts) than this (moq_ffi.h, moq_announce_namespace). */
	constexpr int32 kMaxNamespaceFields = 32;

	/** moq-ffi refuses a connect URL path longer than this many bytes (moq_ffi.h, moq_connect). */
	constexpr int32 kMaxConnectPathBytes = 1024;

	// moq-ffi also refuses a namespace plus track name over 4096 bytes. The limits above keep
	// every name under it: a TCHAR is at most 3 bytes of UTF-8.
	static_assert((kMaxNamespaceLength + kMaxTrackNameLength) * 3 <= 4096, "A namespace and track name must fit moq-ffi's 4096-byte limit");
	
	// ─────────────────────────────────────────────────────────────────────────
	// Helper Functions
	// ─────────────────────────────────────────────────────────────────────────
	
	// Options are read with O3DTransportOptions (Open3DShared): keys case-insensitive, values
	// trimmed, numbers parsed strictly (WP-A1 PR 4e, TRB-26).

	/**
	 * Sanitize a string for use as a track namespace or name component.
	 * Removes non-alphanumeric characters except underscore and dash.
	 * Optionally allows forward slashes for namespace paths; empty fields (a leading or trailing
	 * '/', "a//b") are then removed, because moq-ffi refuses a namespace that has one.
	 * 
	 * @param Value Input string
	 * @param bAllowSlash Whether to allow '/' characters
	 * @return Sanitized string
	 */
	FString SanitizeComponent(const FString& Value, bool bAllowSlash);
	
	/**
	 * Build a default namespace for mocap tracks from config.
	 * Uses track_namespace > moq.namespace > moq.session/StreamId > "mocap/default"
	 * 
	 * @param Config Transport configuration
	 * @return Namespace string (e.g., "mocap/session1")
	 */
	FString BuildDefaultMocapNamespace(const FO3DTransportConfig& Config);
	
	/**
	 * Build a default namespace for audio tracks from config.
	 * Uses "audio" prefix instead of "mocap".
	 * 
	 * @param Config Transport configuration
	 * @return Namespace string (e.g., "audio/session1")
	 */
	FString BuildDefaultAudioNamespace(const FO3DTransportConfig& Config);

	/**
	 * Build the namespace for the control track (ADR 0011) from config.
	 * Uses "control" prefix instead of "mocap". A custom namespace without a mocap/ or audio/
	 * prefix gets "control/" prepended, so control never shares the mocap track.
	 *
	 * @param Config Transport configuration
	 * @return Namespace string (e.g., "control/session1")
	 */
	FString BuildDefaultControlNamespace(const FO3DTransportConfig& Config);

	/**
	 * Build the namespace for the video track (ADR 0016 item 5) from config, as the control
	 * namespace: "video" prefix, and "video/" prepended to a custom namespace without a mocap/ or
	 * audio/ prefix, so video never shares the mocap track.
	 *
	 * @param Config Transport configuration
	 * @return Namespace string (e.g., "video/session1")
	 */
	FString BuildDefaultVideoNamespace(const FO3DTransportConfig& Config);
	
	/**
	 * Build a default track name from config.
	 * Uses track_name > moq.track > StreamId suffix > "primary"
	 * 
	 * @param Config Transport configuration
	 * @return Track name string
	 */
	FString BuildDefaultTrackName(const FO3DTransportConfig& Config);
	
	/**
	 * Resolve the relay URL from config.
	 * Checks relay_url > moq.relay > Uri
	 * 
	 * @param Config Transport configuration
	 * @return Relay URL or empty string if not found
	 */
	FString ResolveRelayUrl(const FO3DTransportConfig& Config);
	
	/**
	 * False, with OutError naming the option, when Namespace has more than kMaxNamespaceFields
	 * fields. TrackLabel ("mocap", "audio", "control", "video") says which track's namespace it
	 * is: the audio, control and video namespaces can have one field more than the one the user set.
	 */
	bool ValidateNamespaceFields(const FString& Namespace, const TCHAR* TrackLabel, FString& OutError);

	/** The trimmed relay_token secret from Config.Secrets, or empty when it is not set. */
	FString ResolveRelayToken(const FO3DTransportConfig& Config);

	/**
	 * The URL moq_connect receives: RelayUrl, with Token appended as its path when Token is set
	 * (Cloudflare's draft-18 relays read the relay connection token from the URL path). With a
	 * token, RelayUrl must be the relay address only (scheme, host, port, at most a trailing '/')
	 * and Token one path segment. Either way the resulting path must be one moq_connect accepts
	 * (moq_ffi.h): at most kMaxConnectPathBytes bytes, no empty segment, no '%', and only
	 * characters a URL path carries unescaped (printable ASCII without '/', backslash, '?', '#',
	 * '%', '"', '<', '>', '^', '`', '{', '}' inside a segment). Otherwise returns false and sets
	 * OutError, which names the option and never the token or the URL.
	 */
	bool BuildConnectUrl(const FString& RelayUrl, const FString& Token, FString& OutUrl, FString& OutError);

	/**
	 * Text with ConnectUrl replaced by its O3DRedact::Url form, and Token and ConnectUrl's path
	 * replaced by "<redacted>", for moq-ffi messages that may echo the URL moq_connect received.
	 */
	FString RedactConnectSecrets(const FString& Text, const FString& ConnectUrl, const FString& Token);

	/**
	 * What a sender or receiver reports when its session ends: "The MoQ session failed" or
	 * "... disconnected", followed by Reason (moq-ffi's redacted "Session ended: ...") when there
	 * is one. With bEndedEarly (sooner than kMinStableSessionSeconds after connecting, after
	 * UptimeSeconds) it says that the relay ended the session right after connecting and names
	 * the usual cause, the Relay Token, without claiming it is the cause.
	 */
	FString DescribeSessionLoss(MoqConnectionState State, const FString& Reason, bool bEndedEarly, double UptimeSeconds);

	/**
	 * Resolve the delivery mode from config.
	 * Checks delivery_mode > moq.delivery, defaults to stream mode.
	 * 
	 * @param Config Transport configuration
	 * @return Delivery mode enum value
	 */
	MoqDeliveryMode ResolveDeliveryMode(const FO3DTransportConfig& Config);

	/**
	 * Capabilities of the MoQ transport (ADR 0007 item 4). Delivery is Unreliable in both delivery
	 * modes. ADR 0005 Q5 asked whether stream mode keeps objects in order across groups: it does
	 * not. moq-ffi v0.2.1 makes the payloads published within 20 ms one group on one QUIC stream,
	 * in order; groups are separate streams, which are not ordered against each other (objects
	 * 20 ms apart arrived swapped through Cloudflare's relay on 2026-12-01, with one stream per
	 * object). The same for every config today. Video both ways (ADR 0016 item 5): access units
	 * through CreateEncodedVideoSink and SetEncodedVideoSink. Any thread.
	 */
	FO3DTransportCapabilities GetCapabilities(const FO3DTransportConfig& Config);
	
	/**
	 * Resolve the queue size in bytes from config.
	 * Checks queue_bytes > moq.queue_bytes > moq.qbytes, defaults to 8MB.
	 * Digits only (O3DTransportOptions::TryParseInt); anything else is the default.
	 * Clamps to min/max limits.
	 * 
	 * @param Config Transport configuration
	 * @return Queue size in bytes
	 */
	uint64 ResolveQueueBytes(const FO3DTransportConfig& Config);
	
	/**
	 * Compute reconnect delay with exponential backoff.
	 * 
	 * @param ConsecutiveFailures Number of consecutive connection failures
	 * @return Delay in seconds before next reconnect attempt
	 */
	double ComputeReconnectDelaySeconds(int32 ConsecutiveFailures);

	/**
	 * Capped exponential backoff with deterministic jitter (WP-S8, TRF-11, TRF-20).
	 * The base delay is ComputeReconnectDelaySeconds(ConsecutiveFailures); jitter removes up to
	 * kBackoffJitterFraction of it. The jitter is a hash of (JitterSeed, ConsecutiveFailures),
	 * so a given seed always yields the same schedule, and different seeds spread instances out.
	 *
	 * @return Delay in [(1 - kBackoffJitterFraction) * base, base]
	 */
	double ComputeBackoffDelaySeconds(int32 ConsecutiveFailures, uint64 JitterSeed);

	/** Jitter unit in [0, 1) derived from the seed and the failure count. */
	double ComputeJitterUnit(uint64 JitterSeed, int32 ConsecutiveFailures);

	/**
	 * Resolve the connect timeout in seconds from config.
	 * Checks connect_timeout > moq.connect_timeout (O3DTransportOptions::TryParseDouble), defaults
	 * to kDefaultConnectTimeoutSeconds, clamped to [kMinConnectTimeoutSeconds, kMaxConnectTimeoutSeconds].
	 */
	double ResolveConnectTimeoutSeconds(const FO3DTransportConfig& Config);

	// The codec of a received audio payload is read with O3DAudio::TryGetAudioPayloadCodec
	// (Open3DShared), through the receive demux (WP-S8 TRF-37; WP-A1 PR 4e).
}
