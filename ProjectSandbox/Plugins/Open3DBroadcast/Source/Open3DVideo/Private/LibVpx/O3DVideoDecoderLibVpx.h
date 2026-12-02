// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "O3DVideoDecoder.h"
#include "Video/Resources/VideoResourceCPU.h"
#include "Video/VideoDecoder.h"

/**
 * VP8 and VP9 through the engine's AVCodecs with libvpx (ADR 0016 item 10), registered by the
 * LibVpxCodecs plugin, so no codec code ships with the plugin. Frames come out as tightly packed
 * I420 in CPU memory at the display size (EO3DVideoDecodeOutput::CpuI420), which is what
 * libvpx hands out (VideoDecoderLibVpxVP8.hpp, ReceiveFrame).
 *
 * The AVCodecs decoder is opened at the first keyframe. libvpx decodes inside SendPacket, so
 * Decode returns the access unit's own frame and PollFrames has nothing more. After an error the
 * decoder is closed and the next keyframe opens a new one: the VP8 wrapper otherwise counts
 * frames since a loss and fails again after 30 of them until a keyframe arrives.
 *
 * Threading as IO3DVideoDecoder: one worker.
 */
class FO3DVideoDecoderLibVpx final : public IO3DVideoDecoder
{
public:
	explicit FO3DVideoDecoderLibVpx(EO3DVideoCodec InCodec) : Codec(InCodec) {}

	/** Whether LibVpxCodecs has registered a decoder for Codec (VP8 or VP9). Any thread. */
	static bool IsCodecSupported(EO3DVideoCodec Codec);

	virtual bool Initialize() override;
	virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames) override;
	virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) override { return true; }

private:
	bool OpenSession();

	const EO3DVideoCodec Codec;
	TSharedPtr<TVideoDecoder<FVideoResourceCPU>> Decoder;
	uint64 PacketIndex = 0;
};
