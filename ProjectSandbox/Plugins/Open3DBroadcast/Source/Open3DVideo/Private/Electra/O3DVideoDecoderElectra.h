// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Variant.h"
#include "O3DVideoDecoder.h"

class IElectraDecoder;
class IElectraDecoderVideoOutput;

/**
 * H.264 through Electra's Media Foundation decoder (ADR 0016 items 6 and 10): the only H.264
 * decoder the plugin uses, a Windows component, so no H.264 code ships with the plugin. On UE 5.8
 * also AV1 through Electra's software decoder (the AV1DecoderElectra plugin, dav1d), for
 * receivers NVDEC cannot serve. Frames come out as I420 in CPU memory, cropped to the display
 * size (EO3DVideoDecodeOutput::CpuI420).
 *
 * The Electra decoder is created at the first keyframe, from the SPS and PPS in it (NVENC repeats
 * them on every keyframe) or the AV1 sequence header, and again at a keyframe of another size.
 * Electra may hold pictures back (DecodeAccessUnit, then HaveOutput and GetOutput, which can answer TryAgainLater), so
 * Decode and PollFrames both collect what is ready. After an error the Electra decoder is closed
 * and the next keyframe opens a new one, as IElectraDecoder.h asks ("The decoder will need to be
 * destroyed and recreated").
 *
 * Threading: one worker, never the game or render thread: 5.8's Media Foundation copy runs
 * synchronously inside DecodeAccessUnit (a median 8.4 ms at 1080p, ADR 0016).
 */
class FO3DVideoDecoderElectra final : public IO3DVideoDecoder
{
public:
	/** A decoder for Codec: H.264, or AV1 (UE 5.8). */
	explicit FO3DVideoDecoderElectra(EO3DVideoCodec InCodec = EO3DVideoCodec::H264) : Codec(InCodec) {}
	virtual ~FO3DVideoDecoderElectra() override;

	/** Whether Electra can decode here: Windows, with the ElectraCodecFactory module loaded. Any thread. */
	static bool IsAvailable();

	/**
	 * Whether Electra can decode AV1 here: IsAvailable, UE 5.8 or later, and the AV1DecoderElectra
	 * module loaded (the .uplugin enables its plugin where the engine has it). Any thread.
	 */
	static bool IsAV1Available();

	virtual bool Initialize() override;
	virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames) override;
	virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) override;

private:
	/** What a picture carries from its access unit, found again by the user value Electra hands back. */
	struct FPictureInfo
	{
		FString StreamLabel;
		FString SubjectName;
		FGuid SourceGuid;
		double CaptureTimeSec = 0.0;
		TOptional<FQualifiedFrameTime> Timecode;
	};

	bool OpenSession(const FO3DVideoAccessUnit& Keyframe);
	void CloseSession();
	/** Moves every picture Electra has ready into OutFrames. False on a decoder error (the session is closed). */
	bool DrainOutput(TArray<FO3DDecodedVideoFrame>& OutFrames);
	/**
	 * Copies the picture out as I420: from its IMFSample (Media Foundation's H.264) or, on 5.8,
	 * its image buffer (the AV1 decoder's CPU buffer, or its D3D12 upload buffer under D3D12).
	 * Windows only; false elsewhere.
	 */
	static bool CopyPicture(const IElectraDecoderVideoOutput& Picture, FO3DDecodedVideoFrame& OutFrame);

	EO3DVideoCodec Codec;
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> Decoder;
	TMap<FString, FVariant> DecodeOptions;
	FIntPoint SessionSize = FIntPoint::ZeroValue;
	/** The access units in the decoder, by user value; bounded, since Electra may drop pictures. */
	TMap<uint64, FPictureInfo> Pictures;
	uint64 NextUserValue = 1;
	int64 NextPtsTicks = 0;
	bool bLoggedCopyError = false;
};
