// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Optional.h"
#include "Misc/QualifiedFrameTime.h"
#include "O3DUnifiedMessage.h"
#include "RHIResources.h"

/*
 * The video types the sender and receiver seams share (ADR 0016 item 8, ADR 0017 item 7): the
 * frame a capture hands to IO3DSenderVideoSink, the encoded access unit that moves between an
 * encoder, a transport and a decoder, and the decoded frame IO3DReceiverVideoSink delivers. Part
 * of transport API 5 (O3DTransportApiVersion.h).
 */

/**
 * The video codecs. The values are the codec bytes of the envelope and of the video payload
 * (docs/wire-format.md section 2), so a value converts to and from the wire as it is.
 */
enum class EO3DVideoCodec : uint8
{
	H264 = 4,
	AV1 = 5,
	VP8 = 6,
	VP9 = 7,
};

static_assert(static_cast<uint8>(EO3DVideoCodec::H264) == static_cast<uint8>(O3DS::EUnifiedCodec::H264), "EO3DVideoCodec is the wire codec byte");
static_assert(static_cast<uint8>(EO3DVideoCodec::AV1) == static_cast<uint8>(O3DS::EUnifiedCodec::AV1), "EO3DVideoCodec is the wire codec byte");
static_assert(static_cast<uint8>(EO3DVideoCodec::VP8) == static_cast<uint8>(O3DS::EUnifiedCodec::VP8), "EO3DVideoCodec is the wire codec byte");
static_assert(static_cast<uint8>(EO3DVideoCodec::VP9) == static_cast<uint8>(O3DS::EUnifiedCodec::VP9), "EO3DVideoCodec is the wire codec byte");

/** Where the pixels of an FO3DVideoFrame are. */
enum class EO3DVideoFrameStorage : uint8
{
	/** A GPU texture and the fence that signals when the copy into it is done. */
	GpuTexture,
	/** BGRA bytes in CPU memory, read back from the GPU (the path WebRTC's software encoders take). */
	CpuBgra,
};

/**
 * One captured frame, for IO3DSenderVideoSink::SubmitFrame. Exactly one of the two forms is set,
 * as Storage says. The sink takes ownership (the call moves the frame in), so it can keep the
 * texture reference or the buffer after SubmitFrame returns.
 */
struct FO3DVideoFrame
{
	EO3DVideoFrameStorage Storage = EO3DVideoFrameStorage::GpuTexture;
	/** Display size in pixels, both 1 or more. */
	int32 Width = 0;
	int32 Height = 0;

	/**
	 * GpuTexture: a PF_B8G8R8A8 texture created RenderTargetable and Shared, the only form NVENC
	 * takes under D3D12 (ADR 0016, "What the spike showed"). Width by Height or larger.
	 */
	FTextureRHIRef Texture;
	/**
	 * GpuTexture: written after the copy into Texture. NVENC does not wait for that copy, so a
	 * consumer reads Texture only once Fence->Poll() is true. FRHIGPUFence::Wait may be called
	 * only on the render thread (RHIResources.h), so a consumer on a worker polls and retries.
	 */
	FGPUFenceRHIRef Fence;

	/** CpuBgra: Height rows of StrideBytes bytes, 4 bytes a pixel in the order B, G, R, A. */
	TArray<uint8> Bgra;
	/** CpuBgra: bytes from the start of one row to the next, at least Width * 4. */
	int32 StrideBytes = 0;

	/** Whether the form Storage names is filled in and sized for Width by Height. */
	bool IsValid() const
	{
		if (Width <= 0 || Height <= 0)
		{
			return false;
		}
		if (Storage == EO3DVideoFrameStorage::GpuTexture)
		{
			return Texture.IsValid() && Fence.IsValid();
		}
		return StrideBytes >= Width * 4 && static_cast<int64>(Bgra.Num()) >= static_cast<int64>(StrideBytes) * Height;
	}

	/**
	 * Whether the pixels can be read now: always for CpuBgra; for GpuTexture once the copy's fence
	 * has been written and has signalled (the test FRHIGPUTextureReadback::IsReady makes,
	 * RHIGPUReadback.h). Any thread; a consumer that gets false keeps the frame and polls again.
	 */
	bool IsReadable() const
	{
		if (Storage == EO3DVideoFrameStorage::CpuBgra)
		{
			return true;
		}
		return Fence.IsValid() && Fence->NumPendingWriteCommands.GetValue() == 0 && Fence->Poll();
	}
};

/**
 * One encoded access unit and what the video payload carries with it (ADR 0016 item 3). An
 * encoder (IO3DVideoEncoder) fills the codec, flags, size, capture time and Data; the caller adds
 * the stream label, subject and timecode. A receiver that parsed a payload fills every field.
 */
struct FO3DVideoAccessUnit
{
	EO3DVideoCodec Codec = EO3DVideoCodec::H264;
	/** A decoder can start here (an H.264 IDR, an AV1 key frame, a VP8 or VP9 key frame). */
	bool bKeyframe = false;
	/** The codec configuration is in Data (H.264 SPS and PPS, the AV1 sequence header). Only with bKeyframe. */
	bool bConfigIncluded = false;
	/**
	 * Per stream, one more for each access unit, wrapping. Received: the payload's. Sent: the
	 * transport numbers each stream label's access units itself and ignores this value.
	 */
	uint32 FrameSeq = 0;
	/** Display size in pixels, 1 to 8192. */
	int32 Width = 0;
	int32 Height = 0;
	/** Sender clock at capture, in seconds (ADR 0008 item 7). */
	double CaptureTimeSec = 0.0;
	/** The engine timecode at capture (ADR 0013), when there is a valid one. */
	TOptional<FQualifiedFrameTime> Timecode;
	/** The sending instance. Sent: the transport sets it. */
	FGuid SourceGuid;
	FString StreamLabel;
	FString SubjectName;
	/** The bitstream: H.264 Annex B, AV1 low-overhead OBUs, a VP8 or VP9 frame (ADR 0016 item 3). */
	TArray<uint8> Data;
};

/** The pixel layout of an FO3DDecodedVideoFrame. */
enum class EO3DDecodedVideoFormat : uint8
{
	/** A PF_NV12 GPU texture (Electra's decoders, the MoQ path). */
	Nv12Texture,
	/** Three CPU planes, Y then U then V (libwebrtc's decoders, LibVpx). */
	I420,
};

/**
 * The form a caller wants a decoder's frames in (IO3DVideoDecoderFactory::Create). GpuNv12: an
 * Nv12Texture frame, for display on this GPU. CpuI420: an I420 frame in CPU memory, cropped to
 * the display size, which libwebrtc takes and the display component converts itself.
 */
enum class EO3DVideoDecodeOutput : uint8
{
	GpuNv12,
	CpuI420,
};

/** One decoded frame, for IO3DReceiverVideoSink::SubmitDecodedFrame. The sink takes ownership. */
struct FO3DDecodedVideoFrame
{
	EO3DDecodedVideoFormat Format = EO3DDecodedVideoFormat::Nv12Texture;
	/** Display size in pixels. */
	int32 Width = 0;
	int32 Height = 0;
	FString StreamLabel;
	FString SubjectName;
	FGuid SourceGuid;
	/** Sender clock at capture, in seconds, as the sender stamped it. */
	double CaptureTimeSec = 0.0;
	TOptional<FQualifiedFrameTime> Timecode;

	/** Nv12Texture: the decoded picture. */
	FTextureRHIRef Texture;

	/**
	 * I420: Y has Height rows of StrideY bytes; U and V have (Height + 1) / 2 rows of StrideU and
	 * StrideV bytes, each row (Width + 1) / 2 samples.
	 */
	TArray<uint8> PlaneY;
	TArray<uint8> PlaneU;
	TArray<uint8> PlaneV;
	int32 StrideY = 0;
	int32 StrideU = 0;
	int32 StrideV = 0;
};
