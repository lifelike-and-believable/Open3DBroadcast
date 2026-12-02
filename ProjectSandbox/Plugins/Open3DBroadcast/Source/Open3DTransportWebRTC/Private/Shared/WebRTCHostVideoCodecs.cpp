// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "WebRTCHostVideoCodecs.h"
#include "WebRTCVideo.h"
#include "../Receiver/WebRTCReceiver.h" // LogO3DWebRTCReceiver
#include "../Sender/WebRTCSender.h" // LogO3DWebRTCSender
#include "Logging/LogMacros.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DRuntimeContext.h"
#include "Transport/O3DSendQueue.h"
#include "Transport/O3DTransportWorker.h"

#include <atomic>

namespace
{
	bool IsHardwareBackend(EO3DVideoEncoderBackend Backend)
	{
		return Backend == EO3DVideoEncoderBackend::NVENC
			|| Backend == EO3DVideoEncoderBackend::AMF
			|| Backend == EO3DVideoEncoderBackend::MediaFoundation;
	}

	bool OffersHardwareEncoder(const TArray<FO3DVideoEncoderCapability>& Capabilities, EO3DVideoCodec Codec)
	{
		for (const FO3DVideoEncoderCapability& Capability : Capabilities)
		{
			if (Capability.Codec == Codec && Capability.Backends.ContainsByPredicate(&IsHardwareBackend))
			{
				return true;
			}
		}
		return false;
	}

	/** One host encoder: what create made, for libwebrtc's encoder queue. */
	struct FHostEncoder
	{
		TUniquePtr<IO3DVideoEncoder> Encoder;
		LkEncoderSink* Sink = nullptr;
		int32_t (*Deliver)(LkEncoderSink*, const uint8_t*, size_t, const LkEncodedInfo*) = nullptr;

		/**
		 * Frames given to Encode whose access units have not come out yet. An encoder may append
		 * an access unit of an earlier frame (IO3DVideoEncoder::Encode), and libwebrtc matches its
		 * output by rtp_timestamp, so each access unit is matched back by its CaptureTimeSec.
		 */
		struct FInput
		{
			double CaptureTimeSec = 0.0;
			uint32 RtpTimestamp = 0;
			int64 CaptureTimeUs = 0;
		};
		TArray<FInput> Inputs;
		static constexpr int32 MaxInputs = 16;

		TArray<FO3DVideoAccessUnit> Output;
	};

	/** One host decoder and the worker that owns its IO3DVideoDecoder. */
	class FHostDecoder
	{
	public:
		FHostDecoder(TUniquePtr<IO3DVideoDecoder> InDecoder, EO3DVideoCodec InCodec, LkDecoderSink* InSink,
			int32_t (*InDeliver)(LkDecoderSink*, const LkI420Planes*, uint32_t))
			: Decoder(MoveTemp(InDecoder))
			, Codec(InCodec)
			, Sink(InSink)
			, Deliver(InDeliver)
			, Input(MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>())
		{
			FO3DSendQueueLimits Limits;
			Limits.Video.MaxItems = FWebRTCHostVideoCodecs::DecoderMaxQueuedAccessUnits;
			Input->SetLimits(Limits);
		}

		~FHostDecoder()
		{
			// livekit_ffi.h: no lk_decoder_deliver after destroy returns, so the worker is joined
			// before the decoder goes away.
			Worker.Stop();
		}

		bool Start()
		{
			return Worker.Start(TEXT("O3D_WebRTC_Video_Decoder"), [this]() { return RunIteration(); }, Input);
		}

		/** libwebrtc's decoder queue: queues one access unit for the worker. */
		int32_t Queue(const uint8_t* Data, size_t Len, uint32_t RtpTimestamp, bool bKeyframe)
		{
			if (!Data || Len == 0 || Len > static_cast<size_t>(MAX_int32))
			{
				return -1;
			}
			// A failed decode makes libwebrtc request a keyframe (livekit_ffi.h, "Host codecs"), which
			// is what a decoder waiting for one needs.
			if (bNeedKeyframe.load() && !bKeyframe)
			{
				return -1;
			}
			// The RTP timestamp rides in CaptureTimeSec, which the decoder copies to every frame it
			// decodes from this access unit (IO3DVideoDecoder::Decode), so a picture that comes out
			// later still finds its timestamp. A uint32 is exact in a double.
			FO3DSendItem Item = FO3DSendItem::MakeVideo(TArray<uint8>(Data, static_cast<int32>(Len)), FString(), static_cast<double>(RtpTimestamp), bKeyframe);
			if (Input->Enqueue(MoveTemp(Item)) != EO3DSendResult::Queued)
			{
				return -1;
			}
			// Cleared here, not when the worker decodes it: the queue keeps order, so the delta
			// frames libwebrtc sends right after this keyframe can be taken before the worker runs.
			if (bKeyframe)
			{
				bNeedKeyframe.store(false);
			}
			return 0;
		}

	private:
		TUniquePtr<IO3DVideoDecoder> Decoder;
		const EO3DVideoCodec Codec;
		LkDecoderSink* const Sink;
		int32_t (*const Deliver)(LkDecoderSink*, const LkI420Planes*, uint32_t);
		const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Input;
		FO3DTransportWorker Worker;

		// Worker thread only.
		bool bInitialized = false;
		bool bFailed = false;
		TArray<FO3DDecodedVideoFrame> Frames;

		/** The first access unit, and the first after an error, must be a keyframe (IO3DVideoDecoder::Decode). */
		std::atomic<bool> bNeedKeyframe{ true };

		uint32 RunIteration()
		{
			if (!bInitialized)
			{
				bInitialized = true;
				bFailed = !Decoder->Initialize();
				if (bFailed)
				{
					O3D_LOG(LogO3DWebRTCReceiver, Warning, "The host %ls decoder failed to initialize; this stream shows no video.", WebRTCVideo::LexCodec(Codec));
				}
			}

			FO3DSendItem Item;
			const bool bDequeued = Input->Dequeue(Item);
			if (bFailed)
			{
				return bDequeued ? 0 : FWebRTCHostVideoCodecs::DecoderPollIntervalMs;
			}

			Frames.Reset();
			if (bDequeued)
			{
				FO3DVideoAccessUnit AccessUnit;
				AccessUnit.Codec = Codec;
				AccessUnit.bKeyframe = Item.bKeyframe;
				AccessUnit.bConfigIncluded = Item.bKeyframe;
				AccessUnit.CaptureTimeSec = Item.CaptureTimeSec;
				AccessUnit.FrameSeq = static_cast<uint32>(Item.CaptureTimeSec);
				AccessUnit.Data = MoveTemp(Item.Bytes);
				if (!Decoder->Decode(AccessUnit, Frames))
				{
					bNeedKeyframe.store(true);
				}
			}
			else if (!Decoder->PollFrames(Frames))
			{
				bNeedKeyframe.store(true);
			}

			for (const FO3DDecodedVideoFrame& Frame : Frames)
			{
				DeliverFrame(Frame);
			}
			return bDequeued ? 0 : FWebRTCHostVideoCodecs::DecoderPollIntervalMs;
		}

		void DeliverFrame(const FO3DDecodedVideoFrame& Frame)
		{
			if (Frame.Format != EO3DDecodedVideoFormat::I420)
			{
				// livekit_ffi takes decoded pictures as I420 planes only (lk_decoder_deliver).
				static std::atomic<bool> bLogged{ false };
				if (!bLogged.exchange(true))
				{
					O3D_LOG(LogO3DWebRTCReceiver, Warning, "The host video decoder produced a texture; WebRTC takes only I420 pictures, so they are dropped.");
				}
				return;
			}

			const int32 ChromaHeight = (Frame.Height + 1) / 2;
			if (Frame.Width <= 0 || Frame.Height <= 0
				|| Frame.StrideY < Frame.Width || Frame.StrideU < (Frame.Width + 1) / 2 || Frame.StrideV < (Frame.Width + 1) / 2
				|| Frame.PlaneY.Num() < static_cast<int64>(Frame.StrideY) * Frame.Height
				|| Frame.PlaneU.Num() < static_cast<int64>(Frame.StrideU) * ChromaHeight
				|| Frame.PlaneV.Num() < static_cast<int64>(Frame.StrideV) * ChromaHeight)
			{
				return;
			}

			LkI420Planes Planes;
			Planes.struct_size = sizeof(LkI420Planes);
			Planes.width = static_cast<uint32_t>(Frame.Width);
			Planes.height = static_cast<uint32_t>(Frame.Height);
			Planes.y = Frame.PlaneY.GetData();
			Planes.u = Frame.PlaneU.GetData();
			Planes.v = Frame.PlaneV.GetData();
			Planes.stride_y = static_cast<uint32_t>(Frame.StrideY);
			Planes.stride_u = static_cast<uint32_t>(Frame.StrideU);
			Planes.stride_v = static_cast<uint32_t>(Frame.StrideV);
			Deliver(Sink, &Planes, static_cast<uint32_t>(Frame.CaptureTimeSec));
		}
	};
}

TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> FWebRTCHostVideoCodecs::GetProcessInstance()
{
	// Leaked on purpose: livekit_ffi holds this object as its callbacks' user data until exit.
	static TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>* Instance = new TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>(MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>());
	return *Instance;
}

void FWebRTCHostVideoCodecs::RegisterBeforeFirstConnect(const FLkFfiApi& Ffi, const FO3DRuntimeContext& Context)
{
	FScopeLock Lock(&Mutex);
	if (bDecided || !Ffi.HasVideo())
	{
		return;
	}
	bDecided = true;

	EncoderFactory = Context.GetVideoEncoderFactory();
	DecoderFactory = Context.GetVideoDecoderFactory();
	EncoderDeliver = Ffi.lk_encoder_deliver;
	DecoderDeliver = Ffi.lk_decoder_deliver;

	if (EncoderFactory.IsValid())
	{
		const TArray<FO3DVideoEncoderCapability> Capabilities = EncoderFactory->GetCapabilities();
		// livekit_ffi copies both structs at registration.
		LkVideoEncoderCallbacks Callbacks;
		Callbacks.struct_size = sizeof(LkVideoEncoderCallbacks);
		Callbacks.user = this;
		Callbacks.create = &FWebRTCHostVideoCodecs::EncoderCreate;
		Callbacks.encode = &FWebRTCHostVideoCodecs::EncoderEncode;
		Callbacks.set_rates = &FWebRTCHostVideoCodecs::EncoderSetRates;
		Callbacks.destroy = &FWebRTCHostVideoCodecs::EncoderDestroy;
		Callbacks.native_to_i420 = &FWebRTCHostVideoCodecs::NativeToI420;
		Callbacks.release_native = &FWebRTCHostVideoCodecs::ReleaseNative;

		LkEncoderInfo Info;
		Info.struct_size = sizeof(LkEncoderInfo);
		Info.is_hardware_accelerated = 1;
		Info.supports_native_handle = 1;
		Info.requested_resolution_alignment = 0;
		Info.implementation_name = "Open3DBroadcast host encoder";

		for (const EO3DVideoCodec Codec : { EO3DVideoCodec::H264, EO3DVideoCodec::AV1 })
		{
			if (!OffersHardwareEncoder(Capabilities, Codec))
			{
				continue;
			}
			const LkResult Result = Ffi.lk_register_video_encoder(WebRTCVideo::ToLkCodec(Codec), &Callbacks, &Info);
			if (Result.code == 0)
			{
				Encoders.Add(Codec);
				O3D_LOG(LogO3DWebRTCSender, Log, "WebRTC video: host %ls encoder registered", WebRTCVideo::LexCodec(Codec));
			}
			else
			{
				O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC video: livekit_ffi refused the host %ls encoder (code=%d): %ls", WebRTCVideo::LexCodec(Codec), Result.code, *Ffi.TakeMessage(Result));
			}
		}
	}

	if (DecoderFactory.IsValid() && DecoderFactory->GetSupportedCodecs().Contains(EO3DVideoCodec::H264))
	{
		LkVideoDecoderCallbacks Callbacks;
		Callbacks.struct_size = sizeof(LkVideoDecoderCallbacks);
		Callbacks.user = this;
		Callbacks.create = &FWebRTCHostVideoCodecs::DecoderCreate;
		Callbacks.decode = &FWebRTCHostVideoCodecs::DecoderDecode;
		Callbacks.destroy = &FWebRTCHostVideoCodecs::DecoderDestroy;
		const LkResult Result = Ffi.lk_register_video_decoder(LkVideoCodecH264, &Callbacks);
		if (Result.code == 0)
		{
			Decoders.Add(EO3DVideoCodec::H264);
			O3D_LOG(LogO3DWebRTCReceiver, Log, "WebRTC video: host H.264 decoder registered");
		}
		else
		{
			O3D_LOG(LogO3DWebRTCReceiver, Warning, "WebRTC video: livekit_ffi refused the host H.264 decoder (code=%d): %ls", Result.code, *Ffi.TakeMessage(Result));
		}
	}
}

bool FWebRTCHostVideoCodecs::HasEncoder(EO3DVideoCodec Codec) const
{
	FScopeLock Lock(&Mutex);
	return Encoders.Contains(Codec);
}

bool FWebRTCHostVideoCodecs::HasDecoder(EO3DVideoCodec Codec) const
{
	FScopeLock Lock(&Mutex);
	return Decoders.Contains(Codec);
}

int32_t FWebRTCHostVideoCodecs::EncoderCreate(void* User, const LkEncoderSettings* Settings, LkEncoderSink* Sink, void** OutEncoder)
{
	FWebRTCHostVideoCodecs* Self = static_cast<FWebRTCHostVideoCodecs*>(User);
	EO3DVideoCodec Codec = EO3DVideoCodec::H264;
	if (!Self || !Settings || !Sink || !OutEncoder || Settings->struct_size < sizeof(LkEncoderSettings)
		|| !WebRTCVideo::FromLkCodec(Settings->codec, Codec) || !Self->EncoderFactory.IsValid())
	{
		return -1;
	}

	FO3DVideoEncoderConfig Config;
	Config.Codec = Codec;
	Config.Width = static_cast<int32>(Settings->width);
	Config.Height = static_cast<int32>(Settings->height);
	Config.FrameRate = Settings->max_framerate > 0.0 ? Settings->max_framerate : 30.0;
	Config.RateControl = EO3DVideoRateControl::CBR;
	Config.BitrateBps = static_cast<int64>(Settings->start_bitrate_bps);
	// libwebrtc asks for keyframes itself (start, PLI, FIR), through keyframe_requested.
	Config.KeyframeIntervalSec = 0.0;

	TUniquePtr<IO3DVideoEncoder> Encoder = Self->EncoderFactory->Create(Config);
	if (!Encoder.IsValid() || !Encoder->Initialize(Config))
	{
		O3D_LOG(LogO3DWebRTCSender, Warning, "WebRTC video: the host %ls encoder could not start at %dx%d",
			WebRTCVideo::LexCodec(Codec), Config.Width, Config.Height);
		return -1;
	}

	FHostEncoder* Host = new FHostEncoder();
	Host->Encoder = MoveTemp(Encoder);
	Host->Sink = Sink;
	Host->Deliver = Self->EncoderDeliver;
	*OutEncoder = Host;
	return 0;
}

int32_t FWebRTCHostVideoCodecs::EncoderEncode(void* Encoder, void* NativeFrame, const LkI420Planes* I420, uint32_t RtpTimestamp, int64_t CaptureTimeUs, int32_t bKeyframeRequested)
{
	FHostEncoder* Host = static_cast<FHostEncoder*>(Encoder);
	// Senders capture only native frames on a host-encoded track; an I420 frame means libwebrtc
	// converted one (see the class comment) and is dropped: a failed encode drops that frame.
	if (!Host || !NativeFrame)
	{
		return -1;
	}
	const FWebRTCNativeVideoFrame* Native = static_cast<const FWebRTCNativeVideoFrame*>(NativeFrame);

	if (bKeyframeRequested)
	{
		Host->Encoder->RequestKeyframe();
	}

	if (Host->Inputs.Num() >= FHostEncoder::MaxInputs)
	{
		Host->Inputs.RemoveAt(0);
	}
	FHostEncoder::FInput& Input = Host->Inputs.AddDefaulted_GetRef();
	Input.CaptureTimeSec = Native->CaptureTimeSec;
	Input.RtpTimestamp = RtpTimestamp;
	Input.CaptureTimeUs = CaptureTimeUs;

	Host->Output.Reset();
	if (!Host->Encoder->Encode(Native->Frame, Native->CaptureTimeSec, Host->Output))
	{
		return -1;
	}

	for (const FO3DVideoAccessUnit& AccessUnit : Host->Output)
	{
		const int32 InputIndex = Host->Inputs.IndexOfByPredicate([&AccessUnit](const FHostEncoder::FInput& Candidate) { return Candidate.CaptureTimeSec == AccessUnit.CaptureTimeSec; });
		if (InputIndex == INDEX_NONE || AccessUnit.Data.Num() == 0)
		{
			continue;
		}
		const FHostEncoder::FInput Matched = Host->Inputs[InputIndex];
		// Output comes in input order, so earlier inputs will produce nothing more.
		Host->Inputs.RemoveAt(0, InputIndex + 1);

		LkEncodedInfo Info;
		Info.struct_size = sizeof(LkEncodedInfo);
		Info.rtp_timestamp = Matched.RtpTimestamp;
		Info.capture_time_us = Matched.CaptureTimeUs;
		Info.width = static_cast<uint32_t>(FMath::Max(AccessUnit.Width, 0));
		Info.height = static_cast<uint32_t>(FMath::Max(AccessUnit.Height, 0));
		Info.keyframe = AccessUnit.bKeyframe ? 1 : 0;
		Info.qp = -1;
		if (Host->Deliver(Host->Sink, AccessUnit.Data.GetData(), static_cast<size_t>(AccessUnit.Data.Num()), &Info) != 0)
		{
			break;
		}
	}
	return 0;
}

void FWebRTCHostVideoCodecs::EncoderSetRates(void* Encoder, uint64_t BitrateBps, double FrameRate)
{
	if (FHostEncoder* Host = static_cast<FHostEncoder*>(Encoder))
	{
		Host->Encoder->SetRates(static_cast<int64>(FMath::Min<uint64>(BitrateBps, static_cast<uint64>(MAX_int64))), FrameRate);
	}
}

void FWebRTCHostVideoCodecs::EncoderDestroy(void* Encoder)
{
	delete static_cast<FHostEncoder*>(Encoder);
}

int32_t FWebRTCHostVideoCodecs::NativeToI420(void* User, void* NativeFrame, const LkI420PlanesMut* Dst)
{
	const FWebRTCNativeVideoFrame* Native = static_cast<const FWebRTCNativeVideoFrame*>(NativeFrame);
	// A GPU texture can be read back only through the render thread, which this callback must not
	// wait for; libwebrtc then drops the frame.
	if (!Native || !Dst || Native->Frame.Storage != EO3DVideoFrameStorage::CpuBgra)
	{
		return -1;
	}
	return WebRTCVideo::ConvertBgraToI420(Native->Frame.Bgra.GetData(), Native->Frame.StrideBytes, Native->Frame.Width, Native->Frame.Height, *Dst) ? 0 : -1;
}

void FWebRTCHostVideoCodecs::ReleaseNative(void* User, void* NativeFrame)
{
	delete static_cast<FWebRTCNativeVideoFrame*>(NativeFrame);
}

int32_t FWebRTCHostVideoCodecs::DecoderCreate(void* User, LkVideoCodec Codec, LkDecoderSink* Sink, void** OutDecoder)
{
	FWebRTCHostVideoCodecs* Self = static_cast<FWebRTCHostVideoCodecs*>(User);
	EO3DVideoCodec O3DCodec = EO3DVideoCodec::H264;
	if (!Self || !Sink || !OutDecoder || !WebRTCVideo::FromLkCodec(Codec, O3DCodec) || !Self->DecoderFactory.IsValid())
	{
		return -1;
	}

	// lk_decoder_deliver takes I420 planes only.
	TUniquePtr<IO3DVideoDecoder> Decoder = Self->DecoderFactory->Create(O3DCodec, EO3DVideoDecodeOutput::CpuI420);
	if (!Decoder.IsValid())
	{
		return -1;
	}

	FHostDecoder* Host = new FHostDecoder(MoveTemp(Decoder), O3DCodec, Sink, Self->DecoderDeliver);
	if (!Host->Start())
	{
		delete Host;
		O3D_LOG(LogO3DWebRTCReceiver, Warning, "WebRTC video: could not start a host %ls decoder thread", WebRTCVideo::LexCodec(O3DCodec));
		return -1;
	}
	*OutDecoder = Host;
	return 0;
}

int32_t FWebRTCHostVideoCodecs::DecoderDecode(void* Decoder, const uint8_t* Data, size_t Len, uint32_t RtpTimestamp, int32_t bKeyframe)
{
	FHostDecoder* Host = static_cast<FHostDecoder*>(Decoder);
	return Host ? Host->Queue(Data, Len, RtpTimestamp, bKeyframe != 0) : -1;
}

void FWebRTCHostVideoCodecs::DecoderDestroy(void* Decoder)
{
	delete static_cast<FHostDecoder*>(Decoder);
}

#endif // O3D_WITH_TRANSPORT_WEBRTC
