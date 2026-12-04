// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Templates/SharedPointer.h"
#include "Templates/UniquePtr.h"
#include "Transport/O3DVideoTypes.h"

/*
 * The backend-neutral video decoder (ADR 0016 items 8 and 10, ADR 0017 item 7). One interface for
 * MoQ's receive worker and for WebRTC receiving H.264 through the Media Foundation decoder. It
 * lives in Open3DShared, not Open3DVideo, because transports reach it and cannot depend on
 * Open3DVideo: they get decoders from the IO3DVideoDecoderFactory registered on their
 * FO3DRuntimeContext. Open3DVideo registers one with Electra (H.264, WP-V4) and LibVpx (VP8 and
 * VP9, WP-VC2) backends.
 *
 * Like the audio decoders (O3DAudio::FFrameDecoder), a call appends its output to an array the
 * caller owns. Unlike them, output may come later than its input: Electra's decoders take an
 * access unit and hand out pictures when they are ready (IElectraDecoder::DecodeAccessUnit, then
 * HaveOutput and GetOutput, which can answer TryAgainLater), so PollFrames collects what became
 * ready without new input.
 */

/**
 * One decoder instance for one stream.
 *
 * Threading: every function runs on one worker, the stream's decode thread, never the game or
 * render thread; Initialize and Decode may take milliseconds (5.8's MFT decode blocks for a
 * median 8.4 ms at 1080p, ADR 0016 item 10). The output goes to IO3DReceiverVideoSink from that
 * worker.
 */
class IO3DVideoDecoder
{
public:
	virtual ~IO3DVideoDecoder() = default;

	/** Creates the backend's session for the codec the factory was asked for. False when it cannot. */
	virtual bool Initialize() = 0;

	/**
	 * Decodes one access unit and appends the frames ready now to OutFrames: zero, one or more,
	 * possibly of earlier access units. Each frame carries Width, Height, the format and its
	 * pixels, and the StreamLabel, SubjectName, SourceGuid, CaptureTimeSec and Timecode of the
	 * access unit it was decoded from. The first access unit, and the first after an error, must
	 * be a keyframe. False on a decoder error; the caller then waits for the next keyframe.
	 */
	virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames) = 0;

	/**
	 * Appends the frames that became ready since the last call, with no new input; a decoder that
	 * finishes each frame inside Decode appends nothing. The worker calls it while it waits for
	 * input. False on a decoder error.
	 */
	virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) = 0;
};

/**
 * Creates decoders for the codecs this machine can decode (ADR 0016 item 8). Registered on an
 * FO3DRuntimeContext (SetVideoDecoderFactory) by Open3DVideo; a transport that finds none there
 * falls back (MoQ delivers access units only, through IO3DReceiverEncodedVideoSink; WebRTC uses
 * libwebrtc's own decoders, without H.264).
 *
 * Threading: any thread, concurrently. Neither function opens a decoder session; Initialize does.
 */
class IO3DVideoDecoderFactory
{
public:
	virtual ~IO3DVideoDecoderFactory() = default;

	/**
	 * The codecs Create succeeds for on this machine, for at least one EO3DVideoDecodeOutput;
	 * empty when it can decode none.
	 */
	virtual TArray<EO3DVideoCodec> GetSupportedCodecs() const = 0;

	/**
	 * A decoder for Codec whose frames come in the form Output names, not yet initialized: the
	 * caller calls Initialize on its decode worker. nullptr when the codec is not supported, or
	 * the backend cannot produce Output (Open3DVideo's Electra backend produces CpuI420 only, as
	 * its README says).
	 */
	virtual TUniquePtr<IO3DVideoDecoder> Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output = EO3DVideoDecodeOutput::GpuNv12) const = 0;
};

using FO3DVideoDecoderFactoryPtr = TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe>;
