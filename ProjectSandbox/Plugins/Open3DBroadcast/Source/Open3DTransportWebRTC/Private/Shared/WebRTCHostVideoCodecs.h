// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoEncoder.h"
#include "Templates/SharedPointer.h"
#include "Transport/O3DVideoTypes.h"

#include "LiveKitFfiApi.h"

class FO3DRuntimeContext;

/**
 * A frame handed to lk_video_track_capture_native (Path B, WR-5). livekit_ffi holds it, opaque,
 * until it calls release_native, which deletes it; on an error return the caller deletes it
 * (livekit_ffi.h, lk_video_track_capture_native).
 */
struct FWebRTCNativeVideoFrame
{
	FO3DVideoFrame Frame;
	/** Sender clock at capture (ADR 0008 item 7), passed to IO3DVideoEncoder::Encode. */
	double CaptureTimeSec = 0.0;
};

/**
 * The host video codecs of livekit_ffi's Path B (ADR 0017 item 3 and the maintainer decisions of
 * 2026-12-01; WR-5, WR-6): adapters from the IO3DVideoEncoderFactory and IO3DVideoDecoderFactory
 * of a runtime context (O3DVideoEncoder.h, O3DVideoDecoder.h) to livekit_ffi's encoder and
 * decoder callbacks.
 *
 * livekit_ffi takes host codecs process-wide and only before the process's first lk_connect*
 * (livekit_ffi.h, "Host codecs"; error 607 after it). So one instance decides once, the first time
 * a WebRTC sender or receiver that has video is about to connect, from that instance's runtime
 * context; later instances and contexts change nothing. A context without factories at that
 * moment leaves libwebrtc's own codecs for the life of the process.
 *
 * What it registers, when the factories offer it:
 * - Encoders for H.264 (libwebrtc has none in this build) and AV1 when a hardware backend (NVENC,
 *   AMF, Media Foundation) encodes it. VP8 and VP9 stay libwebrtc's software encoders.
 * - A decoder for H.264 only, the codec libwebrtc cannot decode in this build.
 *
 * Encoder: libwebrtc calls create, encode, set_rates and destroy one at a time on its encoder
 * queue; encode runs IO3DVideoEncoder::Encode there synchronously, as libwebrtc's own software
 * encoders do, and hands each access unit to lk_encoder_deliver. Frames arrive as native frames
 * (FWebRTCNativeVideoFrame): a GPU texture never leaves the GPU. encode does not wait for the
 * capture's copy into the texture; the sender's video worker passes a frame to
 * lk_video_track_capture_native only once FO3DVideoFrame::IsReadable (its fence signalled). A
 * frame libwebrtc had to turn into I420 (a crop it could not avoid) is not encoded:
 * IO3DVideoEncoder takes BGRA or a texture.
 *
 * Decoder: IO3DVideoDecoder may hand out pictures later than their input (PollFrames, Electra), and
 * all its calls must run on one thread, so each decoder gets a worker of its own. decode only
 * queues the access unit; the worker decodes, polls and calls lk_decoder_deliver, and destroy
 * joins it, so no delivery follows destroy. Only I420 output can go back to libwebrtc; an NV12
 * texture is dropped (and logged once).
 *
 * Threading: RegisterBeforeFirstConnect on the game thread; HasEncoder and HasDecoder on any
 * thread. The callbacks run on libwebrtc's threads and never call the game thread.
 */
class FWebRTCHostVideoCodecs
{
public:
	FWebRTCHostVideoCodecs() = default;
	FWebRTCHostVideoCodecs(const FWebRTCHostVideoCodecs&) = delete;
	FWebRTCHostVideoCodecs& operator=(const FWebRTCHostVideoCodecs&) = delete;

	/**
	 * The process's instance, which the production senders and receivers share. Never destroyed:
	 * livekit_ffi keeps its callbacks, and this object as their user data, until process exit.
	 */
	static TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> GetProcessInstance();

	/**
	 * Registers the adapters for what Context's factories offer, the first time it is called with
	 * an Ffi that has video (FLkFfiApi::HasVideo); later calls do nothing. Call it before every
	 * lk_connect* of a sender or receiver. Game thread.
	 */
	void RegisterBeforeFirstConnect(const FLkFfiApi& Ffi, const FO3DRuntimeContext& Context);

	/** True when livekit_ffi took a host encoder (decoder) for Codec. Any thread. */
	bool HasEncoder(EO3DVideoCodec Codec) const;
	bool HasDecoder(EO3DVideoCodec Codec) const;

	/** Worker idle wait between PollFrames calls while a decoder has no input. */
	static constexpr uint32 DecoderPollIntervalMs = 5;
	/** Access units that may wait for a decoder's worker; decode fails (a keyframe request) beyond. */
	static constexpr int32 DecoderMaxQueuedAccessUnits = 16;

private:
	mutable FCriticalSection Mutex;
	bool bDecided = false;
	TArray<EO3DVideoCodec> Encoders;
	TArray<EO3DVideoCodec> Decoders;

	// Set before the first registration and never changed after, so the callbacks read them
	// without the lock.
	FO3DVideoEncoderFactoryPtr EncoderFactory;
	FO3DVideoDecoderFactoryPtr DecoderFactory;
	int32_t (*EncoderDeliver)(LkEncoderSink*, const uint8_t*, size_t, const LkEncodedInfo*) = nullptr;
	int32_t (*DecoderDeliver)(LkDecoderSink*, const LkI420Planes*, uint32_t) = nullptr;

	static int32_t EncoderCreate(void* User, const LkEncoderSettings* Settings, LkEncoderSink* Sink, void** OutEncoder);
	static int32_t EncoderEncode(void* Encoder, void* NativeFrame, const LkI420Planes* I420, uint32_t RtpTimestamp, int64_t CaptureTimeUs, int32_t bKeyframeRequested);
	static void EncoderSetRates(void* Encoder, uint64_t BitrateBps, double FrameRate);
	static void EncoderDestroy(void* Encoder);
	static int32_t NativeToI420(void* User, void* NativeFrame, const LkI420PlanesMut* Dst);
	static void ReleaseNative(void* User, void* NativeFrame);

	static int32_t DecoderCreate(void* User, LkVideoCodec Codec, LkDecoderSink* Sink, void** OutDecoder);
	static int32_t DecoderDecode(void* Decoder, const uint8_t* Data, size_t Len, uint32_t RtpTimestamp, int32_t bKeyframe);
	static void DecoderDestroy(void* Decoder);
};

using FWebRTCHostVideoCodecsPtr = TSharedPtr<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>;
