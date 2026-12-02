// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DWebRtcBuildFlags).

//
// WR-5 and WR-6: WebRTC video through livekit_ffi's ABI 1.1 (ADR 0017), against the fake LiveKit
// (WebRTCFakeLiveKit.h, which cites the livekit-ffi source each video call follows). Nothing here
// touches the network, livekit_ffi.dll, the GPU or a real codec.
//
// - Capability detection: ResolveLkVideoExports binds the video entries only from a DLL that
//   reports ABI 1.1 or a later minor of 1 and exports all of them.
// - Sender, Path A: frames go from the sink through the video worker to lk_video_track_capture_bgra
//   (libwebrtc's software VP8, VP9 or AV1), with the codec setting and its fallbacks.
// - Sender, Path B: a host encoder registered before the first connect gets the frames as native
//   frames and delivers its access units with lk_encoder_deliver, each only once its capture's
//   fence signalled (a predicate stands in for the fence), oldest first.
// - Receiver: libwebrtc's I420 pictures reach the video sink; a host decoder whose pictures come
//   out later (PollFrames) delivers them with lk_decoder_deliver.
// - DropOldest under backpressure, Stop while a capture is in flight, and a sink that outlives
//   its sender.
//

#if WITH_DEV_AUTOMATION_TESTS

#include "../Sender/WebRTCSender.h"
#include "../Receiver/WebRTCReceiver.h"
#include "../Shared/LiveKitFfiApi.h"
#include "../Shared/WebRTCHostVideoCodecs.h"
#include "../Shared/WebRTCUtils.h"
#include "../Shared/WebRTCVideo.h"
#include "WebRTCFakeLiveKit.h"

#include "Async/Async.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Misc/DateTime.h"

#include "O3DRuntimeContext.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoEncoder.h"
#include "Transport/O3DReceiverInterface.h"
#include "Transport/O3DSerializedFrameConsumer.h"
#include "Transport/O3DSenderInterface.h"
#include "Transport/O3DTransportTypes.h"
#include "Transport/O3DVideoTypes.h"

#include <atomic>

// Named namespace (not anonymous) so unity builds cannot collide with other test files.
namespace WebRTCVideoTest
{
	using namespace WebRTCSharedBlocksTest;

	FString VidMakeTestJwt()
	{
		const FString Payload = FString::Printf(TEXT("{\"exp\":%lld}"), FDateTime::UtcNow().ToUnixTimestamp() + 3600);
		const FTCHARToUTF8 PayloadUtf8(*Payload);
		const FString PayloadBase64 = FBase64::Encode(reinterpret_cast<const uint8*>(PayloadUtf8.Get()), static_cast<uint32>(PayloadUtf8.Length()));
		return FString(TEXT("eyJhbGciOiJIUzI1NiJ9.")) + PayloadBase64 + TEXT(".c2ln");
	}

	FO3DTransportConfig VidMakeConfig(const TCHAR* Codec = nullptr, const FO3DRuntimeContextPtr& Context = nullptr)
	{
		FO3DTransportConfig Config;
		Config.Uri = TEXT("127.0.0.1:7880"); // only the fake sees it
		Config.Secrets.Add(WebRTCUtils::TokenOptionKey, VidMakeTestJwt());
		Config.StreamId = TEXT("video-stream");
		Config.AdvancedParams.Add(TEXT("webrtc.reconnect_timeout"), TEXT("0"));
		if (Codec)
		{
			Config.AdvancedParams.Add(WebRTCVideo::CodecOptionKey, Codec);
		}
		Config.Context = Context;
		return Config;
	}

	/** A CpuBgra frame whose first byte is Index (the fake records it). */
	FO3DVideoFrame VidMakeFrame(uint8 Index, int32 Width = 4, int32 Height = 2)
	{
		FO3DVideoFrame Frame;
		Frame.Storage = EO3DVideoFrameStorage::CpuBgra;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideBytes = Width * 4;
		Frame.Bgra.SetNumZeroed(Frame.StrideBytes * Height);
		Frame.Bgra[0] = Index;
		return Frame;
	}

	FSbtFakeClient* VidStartSender(FAutomationTestBase& Test, FSbtFakeLiveKit& Fake, FO3DWebRTCSender& Sender, const FO3DTransportConfig& Config)
	{
		if (!Test.TestTrue(TEXT("Sender Initialize"), Sender.Initialize(Config).IsOk()))
		{
			return nullptr;
		}
		FSbtFakeClient* Client = Fake.LastClient();
		if (!Test.TestNotNull(TEXT("Sender client created"), Client) || !Test.TestTrue(TEXT("Sender Start"), Sender.Start().IsOk()))
		{
			return nullptr;
		}
		Client->FireConnection(LkConnConnected);
		return Client;
	}

	/** A receiver refuses to start without a frame consumer (ADR 0007 item 3); these tests only watch video. */
	class FVidNullConsumer final : public ISerializedFrameConsumer
	{
	public:
		virtual void SubmitFrame(const FString&, TConstArrayView<uint8>, double) override {}
	};

	FSbtFakeClient* VidStartReceiver(FAutomationTestBase& Test, FSbtFakeLiveKit& Fake, FO3DWebRTCReceiver& Receiver,
		const TSharedPtr<IO3DReceiverVideoSink, ESPMode::ThreadSafe>& VideoSink, const FO3DTransportConfig& Config)
	{
		if (!Test.TestTrue(TEXT("Receiver Initialize"), Receiver.Initialize(Config).IsOk()))
		{
			return nullptr;
		}
		FSbtFakeClient* Client = Fake.LastClient();
		Receiver.SetConsumer(MakeShared<FVidNullConsumer>());
		if (VideoSink.IsValid())
		{
			Receiver.SetVideoSink(VideoSink);
		}
		if (!Test.TestNotNull(TEXT("Receiver client created"), Client) || !Test.TestTrue(TEXT("Receiver Start"), Receiver.Start().IsOk()))
		{
			return nullptr;
		}
		Client->FireConnection(LkConnConnected);
		return Client;
	}

	/** Waits on this thread until Condition holds; false after TimeoutSeconds. */
	bool VidWaitFor(TFunctionRef<bool()> Condition, double TimeoutSeconds = 5.0)
	{
		const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
		while (!Condition())
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				return false;
			}
			FPlatformProcess::Sleep(0.001f);
		}
		return true;
	}

	/** What the fake host codecs saw, shared by the factory and every encoder or decoder it made. */
	struct FVidCodecLog
	{
		FCriticalSection Mutex;
		TArray<FO3DVideoEncoderConfig> EncoderConfigs;
		TArray<uint8> EncodedFirstBytes;
		TArray<int64> Rates;
		std::atomic<int32> KeyframeRequests{ 0 };
		std::atomic<int32> EncodersAlive{ 0 };
		std::atomic<int32> DecodersAlive{ 0 };
		TSet<uint32> DecoderThreads;
		std::atomic<int32> PollCalls{ 0 };
	};

	/** An IO3DVideoEncoder that turns each frame into one access unit right away, as NVENC's synchronous mode does. */
	class FVidFakeEncoder final : public IO3DVideoEncoder
	{
	public:
		explicit FVidFakeEncoder(TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> InLog) : Log(MoveTemp(InLog)) { Log->EncodersAlive.fetch_add(1); }
		virtual ~FVidFakeEncoder() override { Log->EncodersAlive.fetch_sub(1); }

		virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::NVENC; }
		virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override
		{
			Codec = Config.Codec;
			return true;
		}

		virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override
		{
			const uint8 FirstByte = Frame.Bgra.Num() > 0 ? Frame.Bgra[0] : 0;
			{
				FScopeLock Lock(&Log->Mutex);
				Log->EncodedFirstBytes.Add(FirstByte);
			}
			FO3DVideoAccessUnit& AccessUnit = OutAccessUnits.AddDefaulted_GetRef();
			AccessUnit.Codec = Codec;
			AccessUnit.bKeyframe = bKeyframeNext;
			AccessUnit.bConfigIncluded = bKeyframeNext;
			AccessUnit.Width = Frame.Width;
			AccessUnit.Height = Frame.Height;
			AccessUnit.CaptureTimeSec = CaptureTimeSec;
			AccessUnit.Data = { 0, 0, 0, 1, FirstByte };
			bKeyframeNext = false;
			return true;
		}

		virtual void SetRates(int64 BitrateBps, double) override
		{
			FScopeLock Lock(&Log->Mutex);
			Log->Rates.Add(BitrateBps);
		}

		virtual void RequestKeyframe() override
		{
			Log->KeyframeRequests.fetch_add(1);
			bKeyframeNext = true;
		}

	private:
		TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log;
		EO3DVideoCodec Codec = EO3DVideoCodec::H264;
		bool bKeyframeNext = false;
	};

	class FVidFakeEncoderFactory final : public IO3DVideoEncoderFactory
	{
	public:
		FVidFakeEncoderFactory(TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> InLog, TArray<FO3DVideoEncoderCapability> InCapabilities)
			: Log(MoveTemp(InLog)), Capabilities(MoveTemp(InCapabilities))
		{
		}

		virtual TArray<FO3DVideoEncoderCapability> GetCapabilities() const override { return Capabilities; }
		virtual TUniquePtr<IO3DVideoEncoder> Create(const FO3DVideoEncoderConfig& Config) const override
		{
			{
				FScopeLock Lock(&Log->Mutex);
				Log->EncoderConfigs.Add(Config);
			}
			return MakeUnique<FVidFakeEncoder>(Log);
		}

	private:
		TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log;
		TArray<FO3DVideoEncoderCapability> Capabilities;
	};

	/**
	 * An IO3DVideoDecoder whose pictures come out later than their input, as Electra's do: Decode
	 * only takes the access unit, PollFrames hands out one I420 picture for each, its Y plane
	 * filled with the access unit's first byte and its CaptureTimeSec copied from the input.
	 */
	class FVidFakeDecoder final : public IO3DVideoDecoder
	{
	public:
		explicit FVidFakeDecoder(TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> InLog) : Log(MoveTemp(InLog)) { Log->DecodersAlive.fetch_add(1); }
		virtual ~FVidFakeDecoder() override { Log->DecodersAlive.fetch_sub(1); }

		virtual bool Initialize() override
		{
			NoteThread();
			return true;
		}

		virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>&) override
		{
			NoteThread();
			Pending.Add(TPair<uint8, double>(AccessUnit.Data.Num() > 0 ? AccessUnit.Data[0] : 0, AccessUnit.CaptureTimeSec));
			return true;
		}

		virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) override
		{
			NoteThread();
			Log->PollCalls.fetch_add(1);
			for (const TPair<uint8, double>& Input : Pending)
			{
				FO3DDecodedVideoFrame& Frame = OutFrames.AddDefaulted_GetRef();
				Frame.Format = EO3DDecodedVideoFormat::I420;
				Frame.Width = 2;
				Frame.Height = 2;
				Frame.StrideY = 2;
				Frame.StrideU = 1;
				Frame.StrideV = 1;
				Frame.PlaneY.Init(Input.Key, 4);
				Frame.PlaneU.Init(128, 1);
				Frame.PlaneV.Init(128, 1);
				Frame.CaptureTimeSec = Input.Value;
			}
			Pending.Reset();
			return true;
		}

	private:
		void NoteThread()
		{
			FScopeLock Lock(&Log->Mutex);
			Log->DecoderThreads.Add(FPlatformTLS::GetCurrentThreadId());
		}

		TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log;
		TArray<TPair<uint8, double>> Pending;
	};

	class FVidFakeDecoderFactory final : public IO3DVideoDecoderFactory
	{
	public:
		explicit FVidFakeDecoderFactory(TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> InLog) : Log(MoveTemp(InLog)) {}

		virtual TArray<EO3DVideoCodec> GetSupportedCodecs() const override { return { EO3DVideoCodec::H264 }; }
		// Like Open3DVideo's Electra factory (its README), it makes CPU I420 decoders only.
		virtual TUniquePtr<IO3DVideoDecoder> Create(EO3DVideoCodec, EO3DVideoDecodeOutput Output) const override
		{
			return Output == EO3DVideoDecodeOutput::CpuI420 ? MakeUnique<FVidFakeDecoder>(Log) : nullptr;
		}

	private:
		TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log;
	};

	FO3DVideoEncoderCapability VidCapability(EO3DVideoCodec Codec, EO3DVideoEncoderBackend Backend)
	{
		FO3DVideoEncoderCapability Capability;
		Capability.Codec = Codec;
		Capability.Backends.Add(Backend);
		return Capability;
	}

	class FVidRecordingSink final : public IO3DReceiverVideoSink
	{
	public:
		virtual void SubmitDecodedFrame(FO3DDecodedVideoFrame&& Frame) override
		{
			FScopeLock Lock(&Mutex);
			Frames.Add(MoveTemp(Frame));
		}

		int32 Num() const
		{
			FScopeLock Lock(&Mutex);
			return Frames.Num();
		}

		mutable FCriticalSection Mutex;
		TArray<FO3DDecodedVideoFrame> Frames;
	};

	/**
	 * Stands in for the capture's GPU fences (tests run under NullRHI, which has none): frame Index
	 * (its first byte, 0 to 31) is readable once Signal(Index) was called. The video worker polls it.
	 */
	struct FVidFenceStub
	{
		std::atomic<uint32> SignalledMask{ 0 };
		std::atomic<int32> Polls{ 0 };

		void Signal(uint8 Index) { SignalledMask.fetch_or(1u << Index); }
	};

	/** The predicate for FO3DWebRTCSender::SetVideoFrameReadableForTesting; it keeps Fences alive. */
	TFunction<bool(const FO3DVideoFrame&)> VidFencePredicate(TSharedRef<FVidFenceStub, ESPMode::ThreadSafe> Fences)
	{
		return [Fences](const FO3DVideoFrame& Frame)
		{
			Fences->Polls.fetch_add(1);
			return (Fences->SignalledMask.load() & (1u << Frame.Bgra[0])) != 0;
		};
	}

	/** The fake's exports by name, as FO3DFfiLibrary::GetExport finds them in the DLL. */
	TMap<FString, void*> VidVideoExports()
	{
		TMap<FString, void*> Exports;
		Exports.Add(TEXT("lk_get_abi_version"), reinterpret_cast<void*>(&SbtFake_get_abi_version));
		Exports.Add(TEXT("lk_video_track_create"), reinterpret_cast<void*>(&SbtFake_video_track_create));
		Exports.Add(TEXT("lk_video_track_capture_bgra"), reinterpret_cast<void*>(&SbtFake_video_track_capture_bgra));
		Exports.Add(TEXT("lk_video_track_capture_native"), reinterpret_cast<void*>(&SbtFake_video_track_capture_native));
		Exports.Add(TEXT("lk_video_track_destroy"), reinterpret_cast<void*>(&SbtFake_video_track_destroy));
		Exports.Add(TEXT("lk_client_set_video_callback"), reinterpret_cast<void*>(&SbtFake_set_video_callback));
		Exports.Add(TEXT("lk_register_video_encoder"), reinterpret_cast<void*>(&SbtFake_register_video_encoder));
		Exports.Add(TEXT("lk_encoder_deliver"), reinterpret_cast<void*>(&SbtFake_encoder_deliver));
		Exports.Add(TEXT("lk_register_video_decoder"), reinterpret_cast<void*>(&SbtFake_register_video_decoder));
		Exports.Add(TEXT("lk_decoder_deliver"), reinterpret_cast<void*>(&SbtFake_decoder_deliver));
		return Exports;
	}
}

// ---------------------------------------------------------------------------------------------
// Capability detection (ABI 1.1 gate)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoCapabilitiesWithoutExportsTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Capabilities.WithoutExports",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoCapabilitiesWithoutExportsTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;

	// livekit_ffi 0.4 exports none of the video entries.
	FLkFfiApi Api = FSbtFakeLiveKit::MakeApi();
	TestFalse(TEXT("No video without lk_get_abi_version"), ResolveLkVideoExports(Api, [](const TCHAR*) -> void* { return nullptr; }));
	TestFalse(TEXT("HasVideo is false"), Api.HasVideo());
	TestTrue(TEXT("The 0.4 table is still complete"), Api.IsComplete());

	FO3DWebRTCSender Sender(Api);
	FO3DWebRTCReceiver Receiver(Api);
	TestFalse(TEXT("The sender reports no video send"), Sender.GetCapabilities().bVideoSend);
	TestFalse(TEXT("The receiver reports no video receive"), Receiver.GetCapabilities().bVideoReceive);

	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
	{
		return false;
	}
	TestFalse(TEXT("No video sink without the video API"), Sender.CreateVideoSink().IsValid());
	// Mocap still goes out.
	const uint8 Small[8] = { 1, 0, 0, 0, 2, 0, 0, 0 };
	TestTrue(TEXT("Mocap is queued"), Sender.SendSerialized(FO3DSendPayload::MakeCopy(Small, 8, TEXT("SubjectA"))) == EO3DSendResult::Queued);
	TestTrue(TEXT("The worker sent it"), Sender.WaitForWorkerIdleForTesting());
	TestEqual(TEXT("The frame reached LiveKit"), Sender.GetStats().FramesSent, static_cast<int64>(1));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoCapabilitiesAbiGateTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Capabilities.AbiGate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoCapabilitiesAbiGateTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	const TMap<FString, void*> Exports = VidVideoExports();
	auto GetExport = [&Exports](const TCHAR* Name) -> void* { return Exports.FindRef(Name); };

	// livekit_ffi 0.5.0 reports ABI 1.0: the video calls exist, but not the host codecs.
	Fake.AbiVersion.store((1u << 16) | 0u);
	FLkFfiApi Api = FSbtFakeLiveKit::MakeApi();
	TestFalse(TEXT("ABI 1.0 has no video"), ResolveLkVideoExports(Api, GetExport));
	TestFalse(TEXT("HasVideo is false at ABI 1.0"), Api.HasVideo());

	Fake.AbiVersion.store((2u << 16) | 1u);
	TestFalse(TEXT("Another major has no video"), ResolveLkVideoExports(Api, GetExport));

	Fake.AbiVersion.store((1u << 16) | 1u);
	TestTrue(TEXT("ABI 1.1 has video"), ResolveLkVideoExports(Api, GetExport));
	TestTrue(TEXT("HasVideo is true at ABI 1.1"), Api.HasVideo());

	Fake.AbiVersion.store((1u << 16) | 4u);
	TestTrue(TEXT("A later minor has video"), ResolveLkVideoExports(Api, GetExport));

	// All or nothing: one missing export leaves no video entry bound.
	TMap<FString, void*> Missing = Exports;
	Missing.Remove(TEXT("lk_decoder_deliver"));
	TestFalse(TEXT("A missing export means no video"), ResolveLkVideoExports(Api, [&Missing](const TCHAR* Name) -> void* { return Missing.FindRef(Name); }));
	TestFalse(TEXT("HasVideo is false after a partial resolve"), Api.HasVideo());
	TestTrue(TEXT("The video entries were cleared"), Api.lk_video_track_create == nullptr && Api.lk_get_abi_version == nullptr);
	TestTrue(TEXT("The 0.4 entries are untouched"), Api.IsComplete());
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoCapabilitiesWithExportsTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Capabilities.WithExports",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoCapabilitiesWithExportsTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
	FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeVideoApi());
	TestTrue(TEXT("The sender reports video send"), Sender.GetCapabilities().bVideoSend);
	TestTrue(TEXT("The sender reports video receive (WebRTC is two-way)"), Sender.GetCapabilities().bVideoReceive);
	TestTrue(TEXT("The receiver reports video receive"), Receiver.GetCapabilities().bVideoReceive);
	TestFalse(TEXT("No video sink before Initialize"), Sender.CreateVideoSink().IsValid());
	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
	{
		return false;
	}
	TestTrue(TEXT("A video sink after Initialize"), Sender.CreateVideoSink().IsValid());
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Sender, Path A (libwebrtc's software encoders)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderPathATest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.PathACapturesBgra",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderPathATest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
		{
			return false;
		}
		TestTrue(TEXT("auto without a host encoder is VP8"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::VP8);
		const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
		if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("Path A asks the capture for CPU frames"), static_cast<int32>(Sink->GetFrameStorage()), static_cast<int32>(EO3DVideoFrameStorage::CpuBgra));

		TestTrue(TEXT("Frame 1 accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1, 64, 32), 1.0, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
		TestTrue(TEXT("Frame 2 accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(2, 64, 32), 1.033, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());

		const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
		if (TestEqual(TEXT("Two BGRA captures"), Captures.Num(), 2))
		{
			TestEqual(TEXT("In order"), static_cast<int32>(Captures[0].FirstByte), static_cast<int32>(1));
			TestEqual(TEXT("In order"), static_cast<int32>(Captures[1].FirstByte), static_cast<int32>(2));
			TestFalse(TEXT("Through capture_bgra"), Captures[0].bNative);
			TestEqual(TEXT("The track is the stream label"), Captures[0].Track, FString(TEXT("Camera")));
			TestEqual(TEXT("Stride passed through"), static_cast<int64>(Captures[0].Stride), static_cast<int64>(64u * 4u));
			TestTrue(TEXT("Captured on the video worker, not the calling thread"), Captures[0].ThreadId != FPlatformTLS::GetCurrentThreadId());
		}
		TestEqual(TEXT("One track for the label"), Fake.NumVideoTracks(), 1);
		if (FSbtFakeVideoTrack* Track = Fake.LastVideoTrack())
		{
			TestEqual(TEXT("VP8 track"), static_cast<int32>(Track->Codec), static_cast<int32>(LkVideoCodecVP8));
			TestEqual(TEXT("Simulcast off"), Track->Simulcast, 0);
			TestEqual(TEXT("Track width"), static_cast<int64>(Track->Width), static_cast<int64>(64u));
			TestEqual(TEXT("Track height"), static_cast<int64>(Track->Height), static_cast<int64>(32u));
		}

		// A new size needs a new track (every frame of a track has its size).
		TestTrue(TEXT("Resized frame accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(3, 32, 16), 1.066, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
		TestEqual(TEXT("A second track for the new size"), Fake.NumVideoTracks(), 2);
		TestTrue(TEXT("The first track was destroyed"), Fake.VideoTracks[0]->bDestroyed.load());

		const FWebRTCVideoSendStats Stats = Sender.GetVideoStats();
		TestEqual(TEXT("Submitted"), Stats.Submitted, static_cast<int64>(3));
		TestEqual(TEXT("Captured"), Stats.Captured, static_cast<int64>(3));
		TestEqual(TEXT("Dropped"), Stats.Dropped, static_cast<int64>(0));

		// Bad frames are refused at the sink, before any queue.
		FO3DVideoFrame Bad = VidMakeFrame(4);
		Bad.StrideBytes = 1;
		TestFalse(TEXT("A frame with a short stride is refused"), Sink->SubmitFrame(TEXT("Camera"), MoveTemp(Bad), 1.1, TOptional<FQualifiedFrameTime>()));
		FO3DVideoFrame Gpu;
		Gpu.Storage = EO3DVideoFrameStorage::GpuTexture;
		Gpu.Width = 4;
		Gpu.Height = 2;
		TestFalse(TEXT("A GPU frame without a texture is refused"), Sink->SubmitFrame(TEXT("Camera"), MoveTemp(Gpu), 1.1, TOptional<FQualifiedFrameTime>()));

		Sender.Stop();
		TestTrue(TEXT("Stop destroyed the track"), Fake.LastVideoTrack() && Fake.LastVideoTrack()->bDestroyed.load());
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderCodecSettingTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.CodecSetting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderCodecSettingTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	struct FCase
	{
		const TCHAR* Setting;
		EO3DVideoCodec Codec;
		LkVideoCodec LkCodec;
	};
	const FCase Cases[] = {
		{ TEXT("vp8"), EO3DVideoCodec::VP8, LkVideoCodecVP8 },
		{ TEXT("VP9"), EO3DVideoCodec::VP9, LkVideoCodecVP9 },
		{ TEXT("av1"), EO3DVideoCodec::AV1, LkVideoCodecAV1 },
		{ TEXT("auto"), EO3DVideoCodec::VP8, LkVideoCodecVP8 },
	};
	for (const FCase& Case : Cases)
	{
		FSbtFakeLiveKit Fake;
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(Case.Setting)))
		{
			return false;
		}
		TestTrue(FString::Printf(TEXT("%s resolves"), Case.Setting), Sender.GetVideoCodecForTesting() == Case.Codec);
		const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
		if (Sink.IsValid())
		{
			Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1), 1.0, TOptional<FQualifiedFrameTime>());
			Sender.WaitForVideoIdleForTesting();
		}
		FSbtFakeVideoTrack* Track = Fake.LastVideoTrack();
		if (TestNotNull(FString::Printf(TEXT("%s publishes a track"), Case.Setting), Track))
		{
			TestEqual(FString::Printf(TEXT("%s track codec"), Case.Setting), static_cast<int32>(Track->Codec), static_cast<int32>(Case.LkCodec));
		}
		TestEqual(FString::Printf(TEXT("%s captures through libwebrtc"), Case.Setting), Fake.GetVideoCaptures().Num(), 1);
		Sender.Stop();
	}

	// The option parser: unknown values are refused (ParseConfig warns and keeps auto).
	WebRTCVideo::ECodecChoice Choice = WebRTCVideo::ECodecChoice::VP9;
	TestTrue(TEXT("Empty is auto"), WebRTCVideo::ParseCodecChoice(TEXT(""), Choice) && Choice == WebRTCVideo::ECodecChoice::Auto);
	TestTrue(TEXT("h264 parses"), WebRTCVideo::ParseCodecChoice(TEXT(" H264 "), Choice) && Choice == WebRTCVideo::ECodecChoice::H264);
	TestFalse(TEXT("hevc is refused"), WebRTCVideo::ParseCodecChoice(TEXT("hevc"), Choice));
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderH264FallbackTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.H264WithoutHostEncoderFallsBack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderH264FallbackTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// ADR 0017 maintainer decisions: H.264 only through a hardware or host encoder. This build of
	// libwebrtc has none (video_common.rs :185-198 refuses H.264 without one with 602).
	AddExpectedError(TEXT("no hardware H.264 encoder"), EAutomationExpectedMessageFlags::Contains, 1);
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>());
	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(TEXT("h264"))))
	{
		return false;
	}
	TestTrue(TEXT("h264 without a host encoder sends VP8"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::VP8);
	const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
	if (Sink.IsValid())
	{
		TestTrue(TEXT("Frame accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1), 1.0, TOptional<FQualifiedFrameTime>()));
		Sender.WaitForVideoIdleForTesting();
	}
	if (FSbtFakeVideoTrack* Track = Fake.LastVideoTrack())
	{
		TestEqual(TEXT("The track is VP8"), static_cast<int32>(Track->Codec), static_cast<int32>(LkVideoCodecVP8));
	}
	TestEqual(TEXT("The frame was captured"), Sender.GetVideoStats().Captured, static_cast<int64>(1));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderUnavailableCodecTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.UnavailableCodecFallsBackToVP8",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderUnavailableCodecTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// A livekit_ffi built without AV1 refuses the track with 602; the sender says so once and
	// publishes VP8, which every build has.
	AddExpectedError(TEXT("LiveKit cannot send AV1"), EAutomationExpectedMessageFlags::Contains, 1);
	FSbtFakeLiveKit Fake;
	Fake.UnavailableCodecs.Add(static_cast<int32>(LkVideoCodecAV1));
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(TEXT("av1"))))
	{
		return false;
	}
	const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
	if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
	{
		return false;
	}
	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1), 1.0, TOptional<FQualifiedFrameTime>());
	TestTrue(TEXT("The worker handled it"), Sender.WaitForVideoIdleForTesting());
	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(2), 1.033, TOptional<FQualifiedFrameTime>());
	TestTrue(TEXT("The worker handled it"), Sender.WaitForVideoIdleForTesting());

	TestTrue(TEXT("The sender moved to VP8"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::VP8);
	TestEqual(TEXT("One track, created after the fallback"), Fake.NumVideoTracks(), 1);
	if (FSbtFakeVideoTrack* Track = Fake.LastVideoTrack())
	{
		TestEqual(TEXT("The track is VP8"), static_cast<int32>(Track->Codec), static_cast<int32>(LkVideoCodecVP8));
	}
	TestEqual(TEXT("Both frames were captured"), Sender.GetVideoStats().Captured, static_cast<int64>(2));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderDropOldestTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.DropOldestUnderBackpressure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderDropOldestTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	constexpr int32 Capacity = FWebRTCSenderLink::VideoQueueCapacity;
	constexpr int32 Extra = 2;

	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
	{
		return false;
	}
	const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
	if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
	{
		return false;
	}

	// Frame 0 holds the worker inside capture, as a slow conversion in libwebrtc would.
	Fake.bBlockCaptures.store(true);
	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(0), 0.0, TOptional<FQualifiedFrameTime>());
	if (!TestTrue(TEXT("The worker is inside capture"), VidWaitFor([&Fake]() { return Fake.CapturesBlocked.load() == 1; })))
	{
		Fake.bBlockCaptures.store(false);
		return false;
	}

	const double SubmitStart = FPlatformTime::Seconds();
	bool bAllAccepted = true;
	for (int32 Index = 1; Index <= Capacity + Extra; ++Index)
	{
		bAllAccepted &= Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(static_cast<uint8>(Index)), Index / 30.0, TOptional<FQualifiedFrameTime>());
	}
	const double SubmitSeconds = FPlatformTime::Seconds() - SubmitStart;
	TestTrue(TEXT("SubmitFrame takes every frame while the worker is busy"), bAllAccepted);
	TestTrue(TEXT("SubmitFrame does not wait for the worker"), SubmitSeconds < 1.0);
	TestEqual(TEXT("The oldest waiting frames were dropped"), Sender.GetVideoStats().Dropped, static_cast<int64>(Extra));

	Fake.bBlockCaptures.store(false);
	TestTrue(TEXT("The worker drained the queue"), Sender.WaitForVideoIdleForTesting());
	const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
	if (TestEqual(TEXT("The blocked frame and the newest Capacity frames were captured"), Captures.Num(), 1 + Capacity))
	{
		TestEqual(TEXT("The blocked frame first"), static_cast<int32>(Captures[0].FirstByte), static_cast<int32>(0));
		for (int32 Index = 1; Index < Captures.Num(); ++Index)
		{
			TestEqual(TEXT("Then the newest, in order"), static_cast<int32>(Captures[Index].FirstByte), static_cast<int32>(Extra + Index));
		}
	}
	const FWebRTCVideoSendStats Stats = Sender.GetVideoStats();
	TestEqual(TEXT("Submitted counts accepted frames"), Stats.Submitted, static_cast<int64>(1 + Capacity + Extra));
	TestEqual(TEXT("Captured"), Stats.Captured, static_cast<int64>(1 + Capacity));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Sender, Path B (host encoder)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderHostEncoderTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.HostEncoderEncodesAndDelivers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderHostEncoderTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log = MakeShared<FVidCodecLog, ESPMode::ThreadSafe>();
	const FO3DRuntimeContextRef Context = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTest")));
	Context->SetVideoEncoderFactory(MakeShared<FVidFakeEncoderFactory, ESPMode::ThreadSafe>(Log, TArray<FO3DVideoEncoderCapability>{
		VidCapability(EO3DVideoCodec::H264, EO3DVideoEncoderBackend::NVENC),
		VidCapability(EO3DVideoCodec::VP8, EO3DVideoEncoderBackend::LibVpx) }));
	const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(TEXT("h264"), Context)))
		{
			return false;
		}
		TestTrue(TEXT("The H.264 encoder was registered before the connect"), Fake.HasEncoder(LkVideoCodecH264));
		TestFalse(TEXT("No encoder for a codec with only a software backend"), Fake.HasEncoder(LkVideoCodecVP8));
		TestTrue(TEXT("The registrar knows it"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		TestTrue(TEXT("h264 with a host H.264 encoder is H.264"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::H264);

		const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
		if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("A host encoder takes GPU frames"), static_cast<int32>(Sink->GetFrameStorage()), static_cast<int32>(EO3DVideoFrameStorage::GpuTexture));
		TestTrue(TEXT("Frame accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(7, 64, 32), 2.0, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
		const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
		if (TestEqual(TEXT("One capture"), Captures.Num(), 1))
		{
			TestTrue(TEXT("Through capture_native"), Captures[0].bNative);
		}
		FSbtFakeVideoTrack* Track = Fake.LastVideoTrack();
		if (!TestNotNull(TEXT("A track"), Track))
		{
			return false;
		}
		TestEqual(TEXT("H.264 track"), static_cast<int32>(Track->Codec), static_cast<int32>(LkVideoCodecH264));
		TestEqual(TEXT("Simulcast off (a host encoder cannot take it)"), Track->Simulcast, 0);

		// libwebrtc's encoder queue: create, encode with a keyframe request, set_rates.
		TestEqual(TEXT("encode succeeds"), Fake.RunHostEncoder(*Track, 90000, 2000000, true), 0);
		{
			FScopeLock Lock(&Log->Mutex);
			if (TestEqual(TEXT("One encoder created"), Log->EncoderConfigs.Num(), 1))
			{
				TestTrue(TEXT("Encoder codec"), Log->EncoderConfigs[0].Codec == EO3DVideoCodec::H264);
				TestEqual(TEXT("Encoder width"), Log->EncoderConfigs[0].Width, 64);
				TestEqual(TEXT("Encoder start bitrate"), Log->EncoderConfigs[0].BitrateBps, static_cast<int64>(2000000));
				TestEqual(TEXT("libwebrtc asks for keyframes, so no interval"), Log->EncoderConfigs[0].KeyframeIntervalSec, 0.0);
			}
			if (TestEqual(TEXT("The frame was encoded"), Log->EncodedFirstBytes.Num(), 1))
			{
				TestEqual(TEXT("The sender's pixels reached the encoder"), static_cast<int32>(Log->EncodedFirstBytes[0]), static_cast<int32>(7));
			}
		}
		TestEqual(TEXT("The keyframe request reached the encoder"), Log->KeyframeRequests.load(), 1);
		const TArray<FSbtEncoded> Encoded = Fake.GetEncoded();
		if (TestEqual(TEXT("One access unit delivered"), Encoded.Num(), 1))
		{
			TestEqual(TEXT("rtp_timestamp passed back"), static_cast<int64>(Encoded[0].RtpTimestamp), static_cast<int64>(90000u));
			TestEqual(TEXT("capture_time_us passed back"), Encoded[0].CaptureTimeUs, static_cast<int64>(2000000));
			TestEqual(TEXT("Keyframe flag"), Encoded[0].Keyframe, 1);
			TestEqual(TEXT("Bitstream"), Encoded[0].Bytes.Num(), 5);
		}
		TestEqual(TEXT("The native frame was released"), Fake.NativeReleased.load(), 1);
		Fake.SetHostEncoderRates(*Track, 1500000, 30.0);
		{
			FScopeLock Lock(&Log->Mutex);
			TestTrue(TEXT("set_rates reached the encoder"), Log->Rates.Num() == 1 && Log->Rates[0] == 1500000);
		}

		// A frame still in the mailbox when Stop destroys the track is released, not leaked.
		Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(8, 64, 32), 2.033, TOptional<FQualifiedFrameTime>());
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
		Fake.DestroyHostEncoder(*Track);
		TestEqual(TEXT("The encoder was freed"), Log->EncodersAlive.load(), 0);
		Sender.Stop();
		TestEqual(TEXT("Stop released the waiting native frame"), Fake.NativeReleased.load(), 2);
	}
	TestEqual(TEXT("Nothing reached a destroyed client, track or encoder"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderAutoIsVP8Test,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.AutoIsVP8WithHostH264",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderAutoIsVP8Test::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// The maintainer, 2026-12-02 (ADR 0016 amendment): VP8 by default, H.264 only when chosen,
	// even where a hardware H.264 encoder is registered.
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log = MakeShared<FVidCodecLog, ESPMode::ThreadSafe>();
	const FO3DRuntimeContextRef Context = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTest")));
	Context->SetVideoEncoderFactory(MakeShared<FVidFakeEncoderFactory, ESPMode::ThreadSafe>(Log, TArray<FO3DVideoEncoderCapability>{
		VidCapability(EO3DVideoCodec::H264, EO3DVideoEncoderBackend::NVENC),
		VidCapability(EO3DVideoCodec::VP8, EO3DVideoEncoderBackend::LibVpx) }));
	const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(nullptr, Context)))
		{
			return false;
		}
		TestTrue(TEXT("A host H.264 encoder is registered"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		TestTrue(TEXT("auto is VP8 all the same"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::VP8);

		const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
		if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("libwebrtc's VP8 encoder takes CPU frames"), static_cast<int32>(Sink->GetFrameStorage()), static_cast<int32>(EO3DVideoFrameStorage::CpuBgra));
		TestTrue(TEXT("Frame accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1, 64, 32), 1.0, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
		if (FSbtFakeVideoTrack* Track = Fake.LastVideoTrack())
		{
			TestEqual(TEXT("VP8 track"), static_cast<int32>(Track->Codec), static_cast<int32>(LkVideoCodecVP8));
		}
		const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
		if (TestEqual(TEXT("One capture"), Captures.Num(), 1))
		{
			TestFalse(TEXT("Through capture_bgra"), Captures[0].bNative);
		}
		{
			FScopeLock Lock(&Log->Mutex);
			TestEqual(TEXT("No host encoder was created"), Log->EncoderConfigs.Num(), 0);
		}
		Sender.Stop();
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderWaitsForFenceTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.HostEncoderWaitsForCaptureFence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderWaitsForFenceTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// A host encoder reads the texture when libwebrtc calls encode and NVENC does not wait for the
	// capture's copy, so a frame must not reach lk_video_track_capture_native before its fence.
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log = MakeShared<FVidCodecLog, ESPMode::ThreadSafe>();
	const FO3DRuntimeContextRef Context = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTest")));
	Context->SetVideoEncoderFactory(MakeShared<FVidFakeEncoderFactory, ESPMode::ThreadSafe>(Log, TArray<FO3DVideoEncoderCapability>{
		VidCapability(EO3DVideoCodec::H264, EO3DVideoEncoderBackend::NVENC) }));
	const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
	const TSharedRef<FVidFenceStub, ESPMode::ThreadSafe> Fences = MakeShared<FVidFenceStub, ESPMode::ThreadSafe>();
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		Sender.SetVideoFrameReadableForTesting(VidFencePredicate(Fences));
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(TEXT("h264"), Context)))
		{
			return false;
		}
		const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
		if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("A host encoder takes GPU frames"), static_cast<int32>(Sink->GetFrameStorage()), static_cast<int32>(EO3DVideoFrameStorage::GpuTexture));

		TestTrue(TEXT("Frame accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(7, 64, 32), 2.0, TOptional<FQualifiedFrameTime>()));
		TestTrue(TEXT("The worker polled the pending fence"), VidWaitFor([&Fences]() { return Fences->Polls.load() >= 5; }));
		TestEqual(TEXT("Nothing reached capture_native while the fence is pending"), Fake.GetVideoCaptures().Num(), 0);
		TestFalse(TEXT("The frame is still queued"), Sender.WaitForVideoIdleForTesting(0.05));
		TestEqual(TEXT("Nor was it dropped"), Sender.GetVideoStats().Dropped, static_cast<int64>(0));

		Fences->Signal(7);
		TestTrue(TEXT("Captured once the fence signalled"), Sender.WaitForVideoIdleForTesting());
		const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
		if (TestEqual(TEXT("One capture"), Captures.Num(), 1))
		{
			TestTrue(TEXT("Through capture_native"), Captures[0].bNative);
		}
		FSbtFakeVideoTrack* Track = Fake.LastVideoTrack();
		if (TestNotNull(TEXT("A track"), Track))
		{
			TestEqual(TEXT("encode succeeds"), Fake.RunHostEncoder(*Track, 90000, 2000000, true), 0);
			FScopeLock Lock(&Log->Mutex);
			if (TestEqual(TEXT("The frame was encoded"), Log->EncodedFirstBytes.Num(), 1))
			{
				TestEqual(TEXT("The waiting frame reached the encoder"), static_cast<int32>(Log->EncodedFirstBytes[0]), static_cast<int32>(7));
			}
		}
		TestEqual(TEXT("Captured"), Sender.GetVideoStats().Captured, static_cast<int64>(1));
		if (Track)
		{
			Fake.DestroyHostEncoder(*Track);
		}
		Sender.Stop();
	}
	TestEqual(TEXT("Nothing reached a destroyed client, track or encoder"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderFenceOrderTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.PendingFenceKeepsCaptureOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderFenceOrderTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// The worker takes the oldest frame only, as FO3DVideoEncodeQueue::PopReadable does: a newer
	// frame whose copy finished first waits behind it. Path A, because the fake records each BGRA
	// capture's first byte and keeps only the last native frame; the worker's wait is the same.
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidFenceStub, ESPMode::ThreadSafe> Fences = MakeShared<FVidFenceStub, ESPMode::ThreadSafe>();
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
	Sender.SetVideoFrameReadableForTesting(VidFencePredicate(Fences));
	if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
	{
		return false;
	}
	const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
	if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
	{
		return false;
	}

	Fences->Signal(2);
	TestTrue(TEXT("Frame 1 accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1, 64, 32), 1.0, TOptional<FQualifiedFrameTime>()));
	TestTrue(TEXT("Frame 2 accepted"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(2, 64, 32), 1.033, TOptional<FQualifiedFrameTime>()));
	TestTrue(TEXT("The worker polled the pending fence"), VidWaitFor([&Fences]() { return Fences->Polls.load() >= 5; }));
	TestEqual(TEXT("The readable newer frame waits behind the pending oldest"), Fake.GetVideoCaptures().Num(), 0);

	Fences->Signal(1);
	TestTrue(TEXT("Both captured once the oldest fence signalled"), Sender.WaitForVideoIdleForTesting());
	const TArray<FSbtVideoCapture> Captures = Fake.GetVideoCaptures();
	if (TestEqual(TEXT("Two captures"), Captures.Num(), 2))
	{
		TestEqual(TEXT("Oldest first"), static_cast<int32>(Captures[0].FirstByte), static_cast<int32>(1));
		TestEqual(TEXT("Then the newer"), static_cast<int32>(Captures[1].FirstByte), static_cast<int32>(2));
	}
	TestEqual(TEXT("Nothing dropped"), Sender.GetVideoStats().Dropped, static_cast<int64>(0));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoHostRegistrationOnceTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.HostRegistrationBeforeFirstConnectOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoHostRegistrationOnceTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	const TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log = MakeShared<FVidCodecLog, ESPMode::ThreadSafe>();
	const FO3DRuntimeContextRef Context = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTest")));
	Context->SetVideoEncoderFactory(MakeShared<FVidFakeEncoderFactory, ESPMode::ThreadSafe>(Log, TArray<FO3DVideoEncoderCapability>{
		VidCapability(EO3DVideoCodec::H264, EO3DVideoEncoderBackend::NVENC),
		VidCapability(EO3DVideoCodec::AV1, EO3DVideoEncoderBackend::AMF) }));

	// The process connected before any video sender: livekit_ffi refuses with 607
	// (video_common.rs :638-651), and the sender uses libwebrtc's codecs.
	{
		AddExpectedError(TEXT("livekit_ffi refused the host"), EAutomationExpectedMessageFlags::Contains, 2);
		FSbtFakeLiveKit Fake;
		Fake.bConnectedOnce.store(true);
		const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig(nullptr, Context)))
		{
			return false;
		}
		TestFalse(TEXT("No host encoder after a connect"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		TestTrue(TEXT("auto falls to VP8"), Sender.GetVideoCodecForTesting() == EO3DVideoCodec::VP8);
		Sender.Stop();
	}

	// Registered once: a second sender with the same registrar changes nothing, and neither does a
	// later context without factories.
	{
		FSbtFakeLiveKit Fake;
		const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
		FO3DWebRTCSender First(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		if (!VidStartSender(*this, Fake, First, VidMakeConfig(nullptr, Context)))
		{
			return false;
		}
		TestTrue(TEXT("H.264 registered"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		TestTrue(TEXT("AV1 registered (hardware backend)"), HostCodecs->HasEncoder(EO3DVideoCodec::AV1));
		TestFalse(TEXT("VP9 stays libwebrtc's"), HostCodecs->HasEncoder(EO3DVideoCodec::VP9));

		const FO3DRuntimeContextRef Empty = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTestEmpty")));
		FO3DWebRTCSender Second(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
		if (!VidStartSender(*this, Fake, Second, VidMakeConfig(TEXT("av1"), Empty)))
		{
			return false;
		}
		TestTrue(TEXT("The registration stands"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		TestTrue(TEXT("av1 uses the registered host encoder"), Second.GetVideoCodecForTesting() == EO3DVideoCodec::AV1);
		Second.Stop();
		First.Stop();
	}

	// A registrar never decides from a table without video, so a 0.4 sender does not use it up.
	{
		FSbtFakeLiveKit Fake;
		const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
		HostCodecs->RegisterBeforeFirstConnect(FSbtFakeLiveKit::MakeApi(), *Context);
		TestFalse(TEXT("Nothing registered without video"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
		HostCodecs->RegisterBeforeFirstConnect(FSbtFakeLiveKit::MakeVideoApi(), *Context);
		TestTrue(TEXT("The first table with video registers"), HostCodecs->HasEncoder(EO3DVideoCodec::H264));
	}
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Receiver
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoReceiverI420Test,
	"Open3DBroadcast.Transport.WebRTC.Video.Receiver.I420ToSink",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoReceiverI420Test::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FVidRecordingSink, ESPMode::ThreadSafe>();
	FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeVideoApi());
	FSbtFakeClient* Client = VidStartReceiver(*this, Fake, Receiver, Sink, VidMakeConfig());
	if (!Client)
	{
		return false;
	}
	TestTrue(TEXT("The video callback is set"), Client->HasVideoCallback());

	// A 3x3 picture with padded strides, as libwebrtc's buffers have.
	TArray<uint8> Y;
	TArray<uint8> U;
	TArray<uint8> V;
	Y.Init(0, 8 * 3);
	U.Init(0, 4 * 2);
	V.Init(0, 4 * 2);
	for (int32 Row = 0; Row < 3; ++Row)
	{
		for (int32 Col = 0; Col < 3; ++Col)
		{
			Y[Row * 8 + Col] = static_cast<uint8>(10 * Row + Col);
		}
	}
	U[0] = 1; U[1] = 2; U[4] = 3; U[5] = 4;
	V[0] = 5; V[1] = 6; V[4] = 7; V[5] = 8;
	LkVideoFrameI420 Frame{};
	Frame.struct_size = sizeof(LkVideoFrameI420);
	Frame.width = 3;
	Frame.height = 3;
	Frame.y = Y.GetData();
	Frame.u = U.GetData();
	Frame.v = V.GetData();
	Frame.stride_y = 8;
	Frame.stride_u = 4;
	Frame.stride_v = 4;
	Frame.timestamp_us = 123;
	TestTrue(TEXT("Delivered"), Client->DeliverVideo("Camera", Frame));

	if (TestEqual(TEXT("The sink got the picture on LiveKit's thread, without Poll"), Sink->Num(), 1))
	{
		const FO3DDecodedVideoFrame& Got = Sink->Frames[0];
		TestTrue(TEXT("I420"), Got.Format == EO3DDecodedVideoFormat::I420);
		TestEqual(TEXT("Width"), Got.Width, 3);
		TestEqual(TEXT("Height"), Got.Height, 3);
		TestEqual(TEXT("Compact Y stride"), Got.StrideY, 3);
		TestEqual(TEXT("Compact U stride"), Got.StrideU, 2);
		TestTrue(TEXT("Y rows copied without padding"), Got.PlaneY.Num() == 9 && Got.PlaneY[3] == 10 && Got.PlaneY[8] == 22);
		TestTrue(TEXT("U copied"), Got.PlaneU.Num() == 4 && Got.PlaneU[2] == 3 && Got.PlaneU[3] == 4);
		TestTrue(TEXT("V copied"), Got.PlaneV.Num() == 4 && Got.PlaneV[3] == 8);
		TestEqual(TEXT("The track name is the stream label"), Got.StreamLabel, FString(TEXT("Camera")));
		TestEqual(TEXT("And the subject"), Got.SubjectName, FString(TEXT("Camera")));
		TestEqual(TEXT("The sender's capture time is not carried (V4)"), Got.CaptureTimeSec, 0.0);
	}

	// A remote stream's sizes are checked before any copy.
	LkVideoFrameI420 Oversized = Frame;
	Oversized.width = WebRTCVideo::MaxReceiveFrameSide + 1;
	Client->DeliverVideo("Camera", Oversized);
	LkVideoFrameI420 ShortStride = Frame;
	ShortStride.stride_y = 2;
	Client->DeliverVideo("Camera", ShortStride);
	TestEqual(TEXT("Bad pictures are dropped"), Sink->Num(), 1);

	// Clearing the sink clears the callback.
	Receiver.SetVideoSink(nullptr);
	TestFalse(TEXT("No callback without a sink"), Client->HasVideoCallback());
	Receiver.SetVideoSink(Sink);
	TestTrue(TEXT("Delivered again"), Client->DeliverVideo("Camera", Frame));
	TestEqual(TEXT("The sink got it"), Sink->Num(), 2);

	Receiver.Stop();
	TestFalse(TEXT("No video callback after Stop"), Client->DeliverVideo("Camera", Frame));
	TestEqual(TEXT("The sink saw nothing after Stop"), Sink->Num(), 2);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoReceiverHostDecoderTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Receiver.HostDecoderPollFrames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoReceiverHostDecoderTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	const TSharedRef<FVidCodecLog, ESPMode::ThreadSafe> Log = MakeShared<FVidCodecLog, ESPMode::ThreadSafe>();
	const FO3DRuntimeContextRef Context = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(FName(TEXT("WebRTCVideoTest")));
	Context->SetVideoDecoderFactory(MakeShared<FVidFakeDecoderFactory, ESPMode::ThreadSafe>(Log));
	const TSharedRef<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe> HostCodecs = MakeShared<FWebRTCHostVideoCodecs, ESPMode::ThreadSafe>();
	const TSharedRef<FVidRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FVidRecordingSink, ESPMode::ThreadSafe>();
	FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeVideoApi(), nullptr, nullptr, HostCodecs);
	if (!VidStartReceiver(*this, Fake, Receiver, Sink, VidMakeConfig(nullptr, Context)))
	{
		return false;
	}
	TestTrue(TEXT("The H.264 decoder was registered before the connect"), Fake.HasDecoder(LkVideoCodecH264));
	TestFalse(TEXT("No decoder for codecs libwebrtc decodes itself"), Fake.HasDecoder(LkVideoCodecVP8));

	// libwebrtc's decoder factory makes a decoder for an H.264 stream.
	TUniquePtr<FSbtHostDecoderInstance> Decoder = Fake.CreateHostDecoder(LkVideoCodecH264);
	if (!TestTrue(TEXT("Host decoder created"), Decoder.IsValid()))
	{
		return false;
	}
	const TArray<uint8> Delta = { 3, 0, 0, 1 };
	const TArray<uint8> Key = { 9, 0, 0, 1 };
	TestEqual(TEXT("A delta frame before the first keyframe fails (libwebrtc asks for one)"), Fake.DecodeOnHost(*Decoder, Delta, 1000, false), -1);
	TestEqual(TEXT("A keyframe is taken"), Fake.DecodeOnHost(*Decoder, Key, 3000, true), 0);
	TestEqual(TEXT("And the next delta frame"), Fake.DecodeOnHost(*Decoder, Delta, 6000, false), 0);

	// Decode hands out nothing; PollFrames, on the decoder's own worker, does later.
	TestTrue(TEXT("Both pictures delivered"), VidWaitFor([&Fake]() { return Fake.GetDecoded().Num() >= 2; }));
	const TArray<FSbtDecoded> Decoded = Fake.GetDecoded();
	if (TestEqual(TEXT("Two pictures"), Decoded.Num(), 2))
	{
		TestEqual(TEXT("The keyframe's rtp_timestamp found its picture"), static_cast<int64>(Decoded[0].RtpTimestamp), static_cast<int64>(3000u));
		TestEqual(TEXT("Its pixels"), static_cast<int32>(Decoded[0].FirstY), static_cast<int32>(9));
		TestEqual(TEXT("Then the delta frame's"), static_cast<int64>(Decoded[1].RtpTimestamp), static_cast<int64>(6000u));
		TestEqual(TEXT("2x2"), static_cast<int64>(Decoded[0].Width), static_cast<int64>(2u));
		TestTrue(TEXT("Delivered from the worker, not libwebrtc's decode thread"), Decoded[0].ThreadId != FPlatformTLS::GetCurrentThreadId());
	}
	TestTrue(TEXT("PollFrames ran"), Log->PollCalls.load() > 0);
	{
		FScopeLock Lock(&Log->Mutex);
		TestEqual(TEXT("Every decoder call on one thread"), Log->DecoderThreads.Num(), 1);
	}

	// destroy joins the worker: no delivery follows it, and the decoder is gone.
	Fake.DestroyHostDecoder(*Decoder);
	TestEqual(TEXT("The decoder was freed"), Log->DecodersAlive.load(), 0);
	TestEqual(TEXT("No delivery after destroy"), Fake.CallsAfterDestroy.load(), 0);
	TestEqual(TEXT("Pictures from the host decoder go to libwebrtc, not straight to the sink"), Sink->Num(), 0);
	Receiver.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Stop and lifetime
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderStopWhileCapturingTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.StopWhileCapturing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderStopWhileCapturingTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	FSbtFakeLiveKit Fake;
	TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
		if (!VidStartSender(*this, Fake, Sender, VidMakeConfig()))
		{
			return false;
		}
		Sink = Sender.CreateVideoSink();
		if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
		{
			return false;
		}

		// The worker is inside a capture and more frames wait when Stop runs.
		Fake.bBlockCaptures.store(true);
		Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(0), 0.0, TOptional<FQualifiedFrameTime>());
		if (!TestTrue(TEXT("The worker is inside capture"), VidWaitFor([&Fake]() { return Fake.CapturesBlocked.load() == 1; })))
		{
			Fake.bBlockCaptures.store(false);
			return false;
		}
		Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1), 0.033, TOptional<FQualifiedFrameTime>());
		Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(2), 0.066, TOptional<FQualifiedFrameTime>());

		// The capture returns a little later; Stop waits for it, then sends nothing more.
		TFuture<void> Release = Async(EAsyncExecution::Thread, [&Fake]()
		{
			FPlatformProcess::Sleep(0.05f);
			Fake.bBlockCaptures.store(false);
		});
		Sender.Stop();
		Release.Wait();
		TestEqual(TEXT("Only the capture in flight finished"), Fake.GetVideoCaptures().Num(), 1);
		TestTrue(TEXT("Stop destroyed the track"), Fake.LastVideoTrack() && Fake.LastVideoTrack()->bDestroyed.load());
		TestFalse(TEXT("A frame after Stop is refused"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(3), 0.1, TOptional<FQualifiedFrameTime>()));
	}
	// The sink outlives its sender: it refuses frames and touches nothing.
	TestFalse(TEXT("A sink outliving its sender refuses frames"), Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(5), 0.3, TOptional<FQualifiedFrameTime>()));
	Sink.Reset();
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoSenderDisconnectClosesTrackTest,
	"Open3DBroadcast.Transport.WebRTC.Video.Sender.ClosedTrackIsReplaced",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoSenderDisconnectClosesTrackTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCVideoTest;
	// lk_disconnect (a reconnect after LiveKit gave up) closes the client's video tracks; a capture
	// then returns 605 (backend_livekit.rs :1225, :2148), and the next frame publishes a new track.
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeVideoApi());
	FSbtFakeClient* Client = VidStartSender(*this, Fake, Sender, VidMakeConfig());
	if (!Client)
	{
		return false;
	}
	const TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink = Sender.CreateVideoSink();
	if (!TestTrue(TEXT("Video sink created"), Sink.IsValid()))
	{
		return false;
	}
	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(1), 0.0, TOptional<FQualifiedFrameTime>());
	TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
	FSbtFakeVideoTrack* First = Fake.LastVideoTrack();
	if (!TestNotNull(TEXT("A track"), First))
	{
		return false;
	}
	First->bClosed.store(true);

	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(2), 0.033, TOptional<FQualifiedFrameTime>());
	TestTrue(TEXT("The worker handled it"), Sender.WaitForVideoIdleForTesting());
	TestTrue(TEXT("The closed track was destroyed"), First->bDestroyed.load());
	Sink->SubmitFrame(TEXT("Camera"), VidMakeFrame(3), 0.066, TOptional<FQualifiedFrameTime>());
	TestTrue(TEXT("The worker captured it"), Sender.WaitForVideoIdleForTesting());
	TestEqual(TEXT("A new track"), Fake.NumVideoTracks(), 2);
	const FWebRTCVideoSendStats Stats = Sender.GetVideoStats();
	TestEqual(TEXT("The frame on the closed track was dropped"), Stats.Dropped, static_cast<int64>(1));
	TestEqual(TEXT("The others were captured"), Stats.Captured, static_cast<int64>(2));
	Sender.Stop();
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Conversions
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCVideoBgraToI420Test,
	"Open3DBroadcast.Transport.WebRTC.Video.Convert.BgraToI420",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCVideoBgraToI420Test::RunTest(const FString& Parameters)
{
	// libyuv's BT.601 limited range (row_common.cc): white Y 235, black Y 16, pure red Y 82 U 90
	// V 240; chroma is the average of each 2x2 block.
	TArray<uint8> Bgra;
	Bgra.Init(0, 4 * 4 * 2);
	auto SetPixel = [&Bgra](int32 X, int32 Y, uint8 B, uint8 G, uint8 R)
	{
		uint8* Pixel = Bgra.GetData() + Y * 16 + X * 4;
		Pixel[0] = B;
		Pixel[1] = G;
		Pixel[2] = R;
		Pixel[3] = 255;
	};
	for (int32 Y = 0; Y < 2; ++Y)
	{
		SetPixel(0, Y, 255, 255, 255);
		SetPixel(1, Y, 255, 255, 255);
		SetPixel(2, Y, 0, 0, 255);
		SetPixel(3, Y, 0, 0, 255);
	}
	uint8 PlaneY[8] = {};
	uint8 PlaneU[2] = {};
	uint8 PlaneV[2] = {};
	LkI420PlanesMut Dst{};
	Dst.struct_size = sizeof(LkI420PlanesMut);
	Dst.width = 4;
	Dst.height = 2;
	Dst.y = PlaneY;
	Dst.u = PlaneU;
	Dst.v = PlaneV;
	Dst.stride_y = 4;
	Dst.stride_u = 2;
	Dst.stride_v = 2;
	if (TestTrue(TEXT("Converted"), WebRTCVideo::ConvertBgraToI420(Bgra.GetData(), 16, 4, 2, Dst)))
	{
		TestEqual(TEXT("White Y"), static_cast<int32>(PlaneY[0]), static_cast<int32>(235));
		TestEqual(TEXT("Red Y"), static_cast<int32>(PlaneY[2]), static_cast<int32>(82));
		TestEqual(TEXT("Second row too"), static_cast<int32>(PlaneY[6]), static_cast<int32>(82));
		TestEqual(TEXT("White U"), static_cast<int32>(PlaneU[0]), static_cast<int32>(128));
		TestEqual(TEXT("White V"), static_cast<int32>(PlaneV[0]), static_cast<int32>(128));
		TestEqual(TEXT("Red U"), static_cast<int32>(PlaneU[1]), static_cast<int32>(90));
		TestEqual(TEXT("Red V"), static_cast<int32>(PlaneV[1]), static_cast<int32>(240));
	}
	TestFalse(TEXT("A short source stride is refused"), WebRTCVideo::ConvertBgraToI420(Bgra.GetData(), 8, 4, 2, Dst));
	Dst.stride_u = 1;
	TestFalse(TEXT("A short chroma stride is refused"), WebRTCVideo::ConvertBgraToI420(Bgra.GetData(), 16, 4, 2, Dst));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

#endif // O3D_WITH_TRANSPORT_WEBRTC
