// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "O3DVideoDecoder.h"
#include "Templates/SharedPointer.h"

class FO3DNvdecHostFrame;
struct FVideoDecoderConfigAV1;
class FVideoResourceCUDA;
template <typename TResource, typename TConfig> class TVideoDecoder;

/**
 * AV1 through NVIDIA's hardware decoder, AVCodecs' NVDEC module (the NVCodecs plugin the .uplugin
 * enables; ADR 0016 item 6): UE 5.7 and later, NVIDIA GPUs that decode AV1 (RTX 30 and newer).
 * NVDEC lives in the GPU driver: no codec code ships with the plugin.
 *
 * AVCodecs' NVDEC decoder copies each picture into a CUDA array the caller supplies
 * (VideoDecoderNVDEC.cpp ReceiveFrame, FVideoResourceCUDA::CopyFrom); this class supplies one
 * holding the whole NV12 picture and copies it to CPU memory as I420
 * (EO3DVideoDecodeOutput::CpuI420), cropped to the access unit's size.
 *
 * The AVCodecs decoder is opened at the first keyframe that carries a sequence header, and again
 * at a keyframe of another size or after an error. NVDEC decodes inside SendPacket and hands the
 * picture out at once (ulMaxDisplayDelay 0), so PollFrames has nothing to add.
 *
 * Threading: one worker, never the game or render thread (ReceiveFrame waits for the GPU).
 */
class FO3DVideoDecoderNVDEC final : public IO3DVideoDecoder
{
public:
	FO3DVideoDecoderNVDEC();
	virtual ~FO3DVideoDecoderNVDEC() override;

	/**
	 * Whether NVDEC can decode AV1 here: AVCodecs' hardware device has its CUDA context (set at
	 * PostEngineInit when the RHI's GPU is NVIDIA; never under NullRHI) and NVDEC reports AV1 for
	 * it. Any thread.
	 */
	static bool IsAV1Available();

	virtual bool Initialize() override;
	virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames) override;
	virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) override;

private:
	bool OpenSession(const FO3DVideoAccessUnit& Keyframe);
	void CloseSession();

	TSharedPtr<TVideoDecoder<FVideoResourceCUDA, FVideoDecoderConfigAV1>> Decoder;
	TUniquePtr<FO3DNvdecHostFrame> Picture;
	FIntPoint SessionSize = FIntPoint::ZeroValue;
	uint64 NextTimestamp = 0;
	bool bLoggedError = false;
};
