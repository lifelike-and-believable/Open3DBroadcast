// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

// Video helpers shared by the WebRTC sender, receiver and host codec adapters (WR-5, WR-6; ADR
// 0017 items 3 to 5): the codec option, codec values between Open3DShared and livekit_ffi, and the
// pixel conversions the FFI's frame structs need.

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

THIRD_PARTY_INCLUDES_START
#include "livekit_ffi.h"
THIRD_PARTY_INCLUDES_END

namespace WebRTCVideo
{
	/**
	 * Sender option choosing the video codec: "auto" (the default), "h264", "vp8", "vp9" or "av1".
	 * auto is VP8 (maintainer, 2026-12-02); H.264 is sent only when h264 is chosen and a host
	 * encoder for it is registered.
	 */
	static constexpr TCHAR CodecOptionKey[] = TEXT("webrtc.video_codec");

	/** livekit_ffi refuses frames with a larger side (livekit_ffi.h, error 601). */
	static constexpr int32 MaxFrameSide = 16384;
	/** Largest decoded frame the receiver accepts: the video payload's limit (ADR 0016 item 3). */
	static constexpr int32 MaxReceiveFrameSide = 8192;

	/** The webrtc.video_codec choice. */
	enum class ECodecChoice : uint8
	{
		Auto,
		H264,
		VP8,
		VP9,
		AV1,
	};

	/** Parses the option value, case-insensitive. False for an unknown value (OutChoice stays Auto). */
	bool ParseCodecChoice(const FString& Value, ECodecChoice& OutChoice);

	LkVideoCodec ToLkCodec(EO3DVideoCodec Codec);
	/** False for a value livekit_ffi does not define. */
	bool FromLkCodec(LkVideoCodec Codec, EO3DVideoCodec& OutCodec);
	const TCHAR* LexCodec(EO3DVideoCodec Codec);

	/**
	 * Converts BGRA (bytes B, G, R, A; alpha ignored) to I420 with BT.601 limited-range
	 * coefficients, as libyuv's ARGBToI420 does: Y over every pixel, U and V over each 2 by 2 block
	 * (the last row or column alone when the size is odd). Dst must be Width by Height, with plane
	 * strides of at least Width and (Width + 1) / 2. False for sizes or strides that do not fit.
	 */
	bool ConvertBgraToI420(const uint8* Bgra, int32 BgraStride, int32 Width, int32 Height, const LkI420PlanesMut& Dst);

	/**
	 * Copies a decoded frame from livekit_ffi into Out as compact I420 planes (strides of Width
	 * and (Width + 1) / 2). The planes are only valid during the FFI callback, so they are copied.
	 * False, with Out untouched, for a null frame or plane, a side outside 1 to
	 * MaxReceiveFrameSide or a stride shorter than its row.
	 */
	bool CopyI420Frame(const LkVideoFrameI420& Frame, FO3DDecodedVideoFrame& Out);
}
