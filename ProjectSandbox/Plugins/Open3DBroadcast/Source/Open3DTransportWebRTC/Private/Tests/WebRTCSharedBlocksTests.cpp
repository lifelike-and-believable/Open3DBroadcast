// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DWebRtcBuildFlags).

//
// WP-A1 PR 4f: the WebRTC transport on the shared transport blocks (docs/adr/0007, addendum PR 4f).
//
// The receiver hands data-channel frames and control from LiveKit's threads to Poll through
// FO3DSendQueue (frames: RefuseNewest, 16 MiB) and delivers them through FO3DUnifiedReceiveDemux;
// audio goes from LiveKit's audio callback straight to the audio sink. The sender keeps its gated
// audio sink.
//
// WR-2: the sender's frames go through an FO3DSendQueue (DropOldest) to a worker thread that calls
// lk_send_data_ex. The fake models what livekit_ffi 0.4 does in that call: 204 at once while the
// room is not connected, otherwise a send that blocks until the data is handed over (a test holds
// it with bBlockSends).
//
// Everything runs against a fake LiveKit function table (FLkFfiApi, ADR 0006 F2); nothing touches
// the network or livekit_ffi.dll. Like the real library, the fake makes no callback after the
// call that clears it, or lk_client_destroy, has returned (livekit_ffi.h), so the Stop tests below
// exercise the same contract the transport relies on.
//

#if WITH_DEV_AUTOMATION_TESTS

#include "../Sender/WebRTCSender.h"
#include "../Receiver/WebRTCReceiver.h"
#include "../Shared/LiveKitFfiApi.h"
#include "../Shared/WebRTCUtils.h"
#include "WebRTCFakeLiveKit.h"

#include "Async/Async.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Misc/DateTime.h"
#include "Containers/StringConv.h"

#include "O3DAudioFrameCodec.h"
#include "O3DUnifiedMessage.h"
#include "Transport/O3DReceiverInterface.h"
#include "Transport/O3DSerializedFrameConsumer.h"
#include "Transport/O3DTransportTypes.h"

#include <atomic>

// Named namespace (not anonymous) so unity builds cannot collide with other test files.
namespace WebRTCSharedBlocksTest
{
	class FSbtRecordingConsumer final : public ISerializedFrameConsumer
	{
	public:
		virtual void SubmitFrame(const FString& InSubject, TConstArrayView<uint8> InPayload, double) override
		{
			FScopeLock Lock(&Mutex);
			Subjects.Add(InSubject);
			// The first four bytes carry the frame index (SbtMakeFrame).
			Indices.Add(InPayload.Num() >= 4 ? *reinterpret_cast<const int32*>(InPayload.GetData()) : -1);
		}

		int32 Num() const
		{
			FScopeLock Lock(&Mutex);
			return Indices.Num();
		}

		mutable FCriticalSection Mutex;
		TArray<FString> Subjects;
		TArray<int32> Indices;
	};

	class FSbtRecordingAudioSink final : public IO3DReceiverAudioSink
	{
	public:
		virtual void SubmitPcm16(const O3DS::FAudioFrameMeta& Meta, const uint8*, int32 NumBytes) override
		{
			FScopeLock Lock(&Mutex);
			Labels.Add(Meta.StreamLabel);
			Bytes.Add(NumBytes);
		}

		int32 Num() const
		{
			FScopeLock Lock(&Mutex);
			return Labels.Num();
		}

		mutable FCriticalSection Mutex;
		TArray<FString> Labels;
		TArray<int32> Bytes;
	};

	class FSbtCountingControlSink final : public IO3DReceiverControlSink
	{
	public:
		virtual void SubmitControl(TConstArrayView<uint8>, const FString&, double) override
		{
			Count.fetch_add(1);
		}

		std::atomic<int32> Count{ 0 };
	};

	/** A JWT-shaped token whose payload is {"exp":<one hour from now>}; the signature is not checked. */
	static FString SbtMakeTestJwt()
	{
		const FString Payload = FString::Printf(TEXT("{\"exp\":%lld}"), FDateTime::UtcNow().ToUnixTimestamp() + 3600);
		const FTCHARToUTF8 PayloadUtf8(*Payload);
		const FString PayloadBase64 = FBase64::Encode(reinterpret_cast<const uint8*>(PayloadUtf8.Get()), static_cast<uint32>(PayloadUtf8.Length()));
		return FString(TEXT("eyJhbGciOiJIUzI1NiJ9.")) + PayloadBase64 + TEXT(".c2ln");
	}

	static FO3DTransportConfig SbtMakeConfig()
	{
		FO3DTransportConfig Config;
		Config.Uri = TEXT("127.0.0.1:7880"); // only the fake sees it
		Config.Secrets.Add(WebRTCUtils::TokenOptionKey, SbtMakeTestJwt());
		Config.StreamId = TEXT("sbt-stream");
		// Disable the receiver's no-data watchdog so the tests stay deterministic.
		Config.AdvancedParams.Add(TEXT("webrtc.reconnect_timeout"), TEXT("0"));
		return Config;
	}

	static FO3DTransportAudioConfig SbtMakeAudioConfig()
	{
		FO3DTransportAudioConfig Audio;
		Audio.bEnableAudio = true;
		Audio.SampleRate = 48000;
		Audio.NumChannels = 2;
		return Audio;
	}

	/** Mocap-looking bytes (first word is not the envelope magic) whose first four bytes are Index. */
	static TArray<uint8> SbtMakeFrame(int32 Index, int32 Size)
	{
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(FMath::Max(Size, 8));
		*reinterpret_cast<int32*>(Bytes.GetData()) = Index;
		return Bytes;
	}

	static FSbtFakeClient* SbtStartSender(FAutomationTestBase& Test, FSbtFakeLiveKit& Fake, FO3DWebRTCSender& Sender, const FO3DTransportConfig& Config = SbtMakeConfig())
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

	static FSbtFakeClient* SbtStartReceiver(FAutomationTestBase& Test, FSbtFakeLiveKit& Fake, FO3DWebRTCReceiver& Receiver,
		const TSharedPtr<ISerializedFrameConsumer>& Consumer,
		const TSharedPtr<IO3DReceiverAudioSink, ESPMode::ThreadSafe>& AudioSink,
		const TSharedPtr<IO3DReceiverControlSink, ESPMode::ThreadSafe>& ControlSink)
	{
		if (!Test.TestTrue(TEXT("Receiver Initialize"), Receiver.Initialize(SbtMakeConfig()).IsOk()))
		{
			return nullptr;
		}
		FSbtFakeClient* Client = Fake.LastClient();
		Receiver.SetConsumer(Consumer);
		if (AudioSink.IsValid())
		{
			Receiver.SetAudioSink(AudioSink, SbtMakeAudioConfig());
		}
		if (ControlSink.IsValid())
		{
			Receiver.SetControlSink(ControlSink); // before Start, as the interface requires
		}
		if (!Test.TestNotNull(TEXT("Receiver client created"), Client) || !Test.TestTrue(TEXT("Receiver Start"), Receiver.Start().IsOk()))
		{
			return nullptr;
		}
		Client->FireConnection(LkConnConnected);
		return Client;
	}
}

// ---------------------------------------------------------------------------------------------
// Receiver hand-off queue: frames are bounded (RefuseNewest, 16 MiB) and delivered in order
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksReceiverQueuePolicyTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.ReceiverQueuePolicy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksReceiverQueuePolicyTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	// The queue's only consumer is Poll, which runs on this thread, so nothing can drain it until
	// the test calls Poll: the deterministic stand-in for a pause hook (pitfalls 14 and 15) needs
	// no hook and no timing at all.
	constexpr int32 FrameBytes = 64 * 1024;
	constexpr int32 Capacity = static_cast<int32>(FWebRTCReceiverLink::MaxPendingFrameBytes / FrameBytes); // 256
	constexpr int32 Extra = 44;
	constexpr int32 Delivered = Capacity + Extra;

	FSbtFakeLiveKit Fake;
	const TSharedRef<FSbtRecordingConsumer> Consumer = MakeShared<FSbtRecordingConsumer>();
	FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeApi());
	FSbtFakeClient* Client = SbtStartReceiver(*this, Fake, Receiver, Consumer, nullptr, nullptr);
	if (!Client)
	{
		return false;
	}

	// Two subjects, interleaved: the queue keeps global arrival order, so each subject's order too.
	for (int32 Index = 0; Index < Delivered; ++Index)
	{
		const TArray<uint8> Frame = SbtMakeFrame(Index, FrameBytes);
		Client->DeliverData((Index % 2) == 0 ? "SubjectA" : "SubjectB", Frame.GetData(), static_cast<size_t>(Frame.Num()));
	}

	TestEqual(TEXT("Nothing reaches the consumer before Poll"), Consumer->Num(), 0);
	TestEqual(TEXT("The frames over the 16 MiB budget are refused and counted as dropped"), Receiver.GetStats().DroppedFrames, static_cast<int64>(Extra));
	TestEqual(TEXT("The accepted frames wait for Poll"), Receiver.GetStats().PendingFrames, static_cast<int64>(Capacity));

	TestEqual(TEXT("Poll delivers every accepted frame"), Receiver.Poll(), Capacity);
	TestEqual(TEXT("The consumer received the accepted frames"), Consumer->Num(), Capacity);
	bool bInOrder = true;
	bool bSubjectsRight = true;
	for (int32 Index = 0; Index < Consumer->Num(); ++Index)
	{
		bInOrder &= Consumer->Indices[Index] == Index; // the oldest are kept, the newest refused
		bSubjectsRight &= Consumer->Subjects[Index] == ((Index % 2) == 0 ? TEXT("SubjectA") : TEXT("SubjectB"));
	}
	TestTrue(TEXT("Frames arrive in arrival order"), bInOrder);
	TestTrue(TEXT("The data label is the subject"), bSubjectsRight);
	TestEqual(TEXT("FramesReceived counts delivered frames"), Receiver.GetStats().FramesReceived, static_cast<int64>(Capacity));
	TestEqual(TEXT("Nothing waits after Poll"), Receiver.GetStats().PendingFrames, static_cast<int64>(0));

	// Poll freed the budget: the next frame is accepted again.
	const TArray<uint8> Next = SbtMakeFrame(Delivered, FrameBytes);
	Client->DeliverData("SubjectA", Next.GetData(), static_cast<size_t>(Next.Num()));
	TestEqual(TEXT("A frame after Poll is accepted"), Receiver.Poll(), 1);
	TestEqual(TEXT("No more drops"), Receiver.GetStats().DroppedFrames, static_cast<int64>(Extra));

	// Frames queued when Stop runs are discarded, not delivered later.
	Client->DeliverData("SubjectA", Next.GetData(), static_cast<size_t>(Next.Num()));
	Receiver.Stop();
	TestEqual(TEXT("Poll after Stop delivers nothing"), Receiver.Poll(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Audio does not wait behind the frame queue (receiver) or the data channel (sender)
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksReceiverAudioIndependentTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.ReceiverAudioIndependentOfFrameQueue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksReceiverAudioIndependentTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	constexpr int32 FrameBytes = 1024 * 1024;
	constexpr int32 FramesToFill = static_cast<int32>(FWebRTCReceiverLink::MaxPendingFrameBytes / FrameBytes) + 2;

	FSbtFakeLiveKit Fake;
	const TSharedRef<FSbtRecordingConsumer> Consumer = MakeShared<FSbtRecordingConsumer>();
	const TSharedRef<FSbtRecordingAudioSink, ESPMode::ThreadSafe> AudioSink = MakeShared<FSbtRecordingAudioSink, ESPMode::ThreadSafe>();
	FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeApi());
	FSbtFakeClient* Client = SbtStartReceiver(*this, Fake, Receiver, Consumer, AudioSink, nullptr);
	if (!Client)
	{
		return false;
	}

	// Fill the frame queue past its budget and do not Poll.
	for (int32 Index = 0; Index < FramesToFill; ++Index)
	{
		const TArray<uint8> Frame = SbtMakeFrame(Index, FrameBytes);
		Client->DeliverData("SubjectA", Frame.GetData(), static_cast<size_t>(Frame.Num()));
	}
	TestTrue(TEXT("The frame queue is full (frames refused)"), Receiver.GetStats().DroppedFrames > 0);

	// Audio is handed to the sink on LiveKit's thread, without Poll and past the full frame queue.
	TArray<int16> Pcm;
	Pcm.SetNumZeroed(480 * 2);
	TestTrue(TEXT("The audio callback is registered"), Client->DeliverAudio("SubjectA", Pcm.GetData(), 480, 2, 48000));
	TestEqual(TEXT("Audio reached the sink while the frame queue was full"), AudioSink->Num(), 1);
	if (AudioSink->Num() == 1)
	{
		TestEqual(TEXT("The track name is the audio subject"), AudioSink->Labels[0], FString(TEXT("SubjectA")));
		TestEqual(TEXT("The PCM bytes are passed through"), AudioSink->Bytes[0], 480 * 2 * static_cast<int32>(sizeof(int16)));
	}
	TestEqual(TEXT("No frame reached the consumer"), Consumer->Num(), 0);

	Receiver.Poll();
	TestTrue(TEXT("Poll then delivers the queued frames"), Consumer->Num() > 0);
	TestEqual(TEXT("Poll does not replay audio"), AudioSink->Num(), 1);

	Receiver.Stop();
	TestFalse(TEXT("No audio callback after Stop"), Client->DeliverAudio("SubjectA", Pcm.GetData(), 480, 2, 48000));
	TestEqual(TEXT("The sink saw nothing after Stop"), AudioSink->Num(), 1);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderAudioIndependentTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderAudioIndependentOfDataChannel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderAudioIndependentTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}
		const TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> AudioSink = Sender.CreateAudioSink(SbtMakeAudioConfig());
		if (!TestTrue(TEXT("Audio sink created"), AudioSink.IsValid()))
		{
			return false;
		}

		// LiveKit's data channel is full: it refuses every message. The worker finds out (WR-2).
		Fake.SendDataResult.store(201);
		const uint8 Small[8] = { 1, 0, 0, 0, 2, 0, 0, 0 };
		TestTrue(TEXT("The frame is queued"), Sender.SendSerialized(FO3DSendPayload::MakeCopy(Small, 8, TEXT("SubjectA"))) == EO3DSendResult::Queued);
		TestTrue(TEXT("The worker tried it"), Sender.WaitForWorkerIdleForTesting());
		TestEqual(TEXT("The data channel refused it"), Sender.GetStats().DroppedFrames, static_cast<int64>(1));

		// Audio goes to its own track, so it is published regardless.
		TArray<float> Pcm;
		Pcm.SetNumZeroed(480 * 2);
		TestFalse(TEXT("The first buffer asks for the track"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.0));
		TestTrue(TEXT("The track is published"), Sender.WaitForAudioTracksForTesting());
		TestTrue(TEXT("Audio is published while the data channel refuses"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.0));
		TestTrue(TEXT("Audio is published again"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.01));
		TestEqual(TEXT("Both audio frames reached LiveKit"), Fake.AudioPublishCalls.load(), 2);
		TestEqual(TEXT("One track for the subject"), Fake.NumTracks(), 1);
		TestEqual(TEXT("Audio is not counted as a frame"), Sender.GetStats().FramesSent, static_cast<int64>(0));

		Sender.Stop();
		TestFalse(TEXT("Audio after Stop is refused"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.02));
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Audio tracks: created off the audio render thread, one per label and format
// ---------------------------------------------------------------------------------------------

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksAudioTrackCreateTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderAudioNeverWaitsForATrack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksAudioTrackCreateTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	AddExpectedError(TEXT("Failed to create audio track for 'SubjectB'"), EAutomationExpectedMessageFlags::Contains, 1);
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}
		const TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> AudioSink = Sender.CreateAudioSink(SbtMakeAudioConfig());
		if (!TestTrue(TEXT("Audio sink created"), AudioSink.IsValid()))
		{
			return false;
		}
		TArray<float> Pcm;
		Pcm.SetNumZeroed(480 * 2);

		// The server takes its time to answer. This thread stands for the audio render thread: with
		// the create on it, the first SubmitPcm would never return.
		Fake.bBlockAudioTrackCreates.store(true);
		TestFalse(TEXT("Dropped while the track is published"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.0));
		const double Deadline = FPlatformTime::Seconds() + 5.0;
		while (Fake.AudioTrackCreateCalls.load() == 0 && FPlatformTime::Seconds() < Deadline)
		{
			FPlatformProcess::YieldThread();
		}
		TestFalse(TEXT("Still dropped"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.01));
		Fake.bBlockAudioTrackCreates.store(false);
		TestTrue(TEXT("The track is published"), Sender.WaitForAudioTracksForTesting());
		TestEqual(TEXT("Asked for once"), Fake.AudioTrackCreateCalls.load(), 1);
		TestTrue(TEXT("Audio is published"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.02));

		// A refused track is tried again after a pause, not with every buffer.
		Fake.AudioTrackCreateResult.store(5);
		TestFalse(TEXT("No track for the second label"), AudioSink->SubmitPcm(TEXT("SubjectB"), Pcm.GetData(), 480, 2, 48000, 0.03));
		TestFalse(TEXT("The server refuses it"), Sender.WaitForAudioTracksForTesting(0.3));
		TestFalse(TEXT("Audio is dropped"), AudioSink->SubmitPcm(TEXT("SubjectB"), Pcm.GetData(), 480, 2, 48000, 0.04));
		TestEqual(TEXT("Asked for once so far"), Fake.AudioTrackCreateCalls.load(), 2);
		Fake.AudioTrackCreateResult.store(0);
		TestTrue(TEXT("The retry publishes it"), Sender.WaitForAudioTracksForTesting());
		TestTrue(TEXT("Audio is published on it"), AudioSink->SubmitPcm(TEXT("SubjectB"), Pcm.GetData(), 480, 2, 48000, 0.05));
		TestEqual(TEXT("Two tracks"), Fake.NumTracks(), 2);
		Sender.Stop();
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksAudioFormatChangeTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderAudioFormatChangeMakesANewTrack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksAudioFormatChangeTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	AddExpectedError(TEXT("WebRTC cannot send audio at 44100 Hz"), EAutomationExpectedMessageFlags::Contains, 1);
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}
		const TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> AudioSink = Sender.CreateAudioSink(SbtMakeAudioConfig());
		if (!TestTrue(TEXT("Audio sink created"), AudioSink.IsValid()))
		{
			return false;
		}
		TArray<float> Pcm;
		Pcm.SetNumZeroed(480 * 2);

		AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.0);
		TestTrue(TEXT("The stereo track is published"), Sender.WaitForAudioTracksForTesting());
		TestTrue(TEXT("Stereo audio is published"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.01));

		// lk_audio_track_publish_pcm_i16 reads frames times the track's channels: mono audio on the
		// stereo track would be read past its end.
		TestFalse(TEXT("Mono audio does not go to the stereo track"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 1, 48000, 0.02));
		TestTrue(TEXT("The mono track is published"), Sender.WaitForAudioTracksForTesting());
		TestTrue(TEXT("Mono audio is published"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 1, 48000, 0.03));
		if (TestEqual(TEXT("Two tracks were made"), Fake.NumTracks(), 2))
		{
			FScopeLock Lock(&Fake.Mutex);
			TestTrue(TEXT("The stereo track is gone"), Fake.Tracks[0]->bDestroyed.load());
			TestEqual(TEXT("It got the stereo buffer only"), Fake.Tracks[0]->PublishCalls.load(), 1);
			TestEqual(TEXT("The new track is mono"), Fake.Tracks[1]->Channels, 1);
			TestEqual(TEXT("It got the mono buffer"), Fake.Tracks[1]->PublishCalls.load(), 1);
		}

		// A rate that aborts the process in livekit_ffi 0.6.1 never reaches it.
		TestFalse(TEXT("44100 Hz is refused"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 441, 1, 44100, 0.04));
		TestTrue(TEXT("Nothing is asked for"), Sender.WaitForAudioTracksForTesting());
		TestEqual(TEXT("No track was made for it"), Fake.NumTracks(), 2);
		Sender.Stop();
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// Stop while mocap, control and audio are in flight (sender) or arriving (receiver)
// ---------------------------------------------------------------------------------------------

// 200 cycles: each starts five OS threads and a transport, so this stays near a second on a CI
// runner. Control.StopWhileSending already covers SendControl alone for 20 cycles; this adds
// mocap and audio and a new hand-off on the receiver. Every cycle forces the overlap (Stop runs
// only once every thread has made calls), so the count is not what makes the race likely.
static constexpr int32 WebRTCSharedBlocksStopCycles = 200;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderStopWhileSendingTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderStopWhileSending",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderStopWhileSendingTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	constexpr int32 MaxCallsPerThread = 5000;

	FSbtFakeLiveKit Fake;
	TArray<uint8> Envelope;
	{
		TArray<uint8> ControlPayload;
		ControlPayload.SetNumZeroed(64);
		O3DS::WriteControlEnvelope(ControlPayload, 1.0, Envelope);
	}
	const TArray<uint8> Frame = SbtMakeFrame(1, 256);
	TArray<float> Pcm;
	Pcm.SetNumZeroed(480 * 2);

	for (int32 Cycle = 0; Cycle < WebRTCSharedBlocksStopCycles; ++Cycle)
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}
		const TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> AudioSink = Sender.CreateAudioSink(SbtMakeAudioConfig());
		if (!TestTrue(TEXT("Audio sink created"), AudioSink.IsValid()))
		{
			return false;
		}

		std::atomic<bool> bStop{ false };
		std::atomic<int32> ThreadsCalling{ 0 };
		std::atomic<int32> Calls{ 0 };
		TArray<TFuture<void>> Workers;
		auto Run = [&bStop, &ThreadsCalling, &Calls](TFunction<void()> Call)
		{
			bool bCounted = false;
			for (int32 Index = 0; Index < MaxCallsPerThread && !bStop.load(); ++Index)
			{
				Call();
				Calls.fetch_add(1);
				if (!bCounted)
				{
					ThreadsCalling.fetch_add(1);
					bCounted = true;
				}
			}
		};
		for (int32 Mocap = 0; Mocap < 2; ++Mocap)
		{
			Workers.Add(Async(EAsyncExecution::Thread, [&Run, &Sender, &Frame, Mocap]()
			{
				const FString Subject = Mocap == 0 ? TEXT("SubjectA") : TEXT("SubjectB");
				Run([&Sender, &Frame, &Subject]() { Sender.SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), Subject)); });
			}));
		}
		Workers.Add(Async(EAsyncExecution::Thread, [&Run, &Sender, &Envelope]()
		{
			Run([&Sender, &Envelope]() { Sender.SendControl(Envelope.GetData(), Envelope.Num()); });
		}));
		for (int32 Audio = 0; Audio < 2; ++Audio)
		{
			Workers.Add(Async(EAsyncExecution::Thread, [&Run, &AudioSink, &Pcm, Audio]()
			{
				const FString Label = Audio == 0 ? TEXT("SubjectA") : TEXT("SubjectB");
				Run([&AudioSink, &Pcm, &Label]() { AudioSink->SubmitPcm(Label, Pcm.GetData(), 480, 2, 48000, 0.0); });
			}));
		}

		// Stop once every thread has made calls, so Stop overlaps all three kinds.
		const double WaitStart = FPlatformTime::Seconds();
		while (ThreadsCalling.load() < Workers.Num() && FPlatformTime::Seconds() - WaitStart < 5.0)
		{
			FPlatformProcess::YieldThread();
		}
		const double StopStart = FPlatformTime::Seconds();
		Sender.Stop();
		const bool bStoppedPromptly = FPlatformTime::Seconds() - StopStart < 5.0;

		bStop.store(true);
		for (TFuture<void>& Worker : Workers)
		{
			Worker.Wait();
		}

		if (!TestTrue(TEXT("Stop returns promptly while sends are in flight"), bStoppedPromptly)
			|| !TestTrue(TEXT("The send threads made calls"), Calls.load() > 0)
			|| !TestTrue(TEXT("SendSerialized after Stop returns NotRunning"), Sender.SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), TEXT("SubjectA"))) == EO3DSendResult::NotRunning)
			|| !TestTrue(TEXT("SendControl after Stop returns NotRunning"), Sender.SendControl(Envelope.GetData(), Envelope.Num()) == EO3DSendResult::NotRunning)
			|| !TestFalse(TEXT("Audio after Stop is refused"), AudioSink->SubmitPcm(TEXT("SubjectA"), Pcm.GetData(), 480, 2, 48000, 0.0)))
		{
			break;
		}
	}
	TestEqual(TEXT("Nothing reached a destroyed client or track"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksReceiverStopWhileReceivingTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.ReceiverStopWhileReceiving",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksReceiverStopWhileReceivingTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	constexpr int32 MaxCallsPerThread = 5000;

	FSbtFakeLiveKit Fake;
	TArray<uint8> Envelope;
	{
		TArray<uint8> ControlPayload;
		ControlPayload.SetNumZeroed(64);
		O3DS::WriteControlEnvelope(ControlPayload, 1.0, Envelope);
	}
	const TArray<uint8> Frame = SbtMakeFrame(1, 256);
	TArray<int16> Pcm;
	Pcm.SetNumZeroed(480 * 2);

	for (int32 Cycle = 0; Cycle < WebRTCSharedBlocksStopCycles; ++Cycle)
	{
		const TSharedRef<FSbtRecordingConsumer> Consumer = MakeShared<FSbtRecordingConsumer>();
		const TSharedRef<FSbtRecordingAudioSink, ESPMode::ThreadSafe> AudioSink = MakeShared<FSbtRecordingAudioSink, ESPMode::ThreadSafe>();
		{
			FO3DWebRTCReceiver Receiver(FSbtFakeLiveKit::MakeApi());
			TSharedPtr<FSbtCountingControlSink, ESPMode::ThreadSafe> ControlSink = MakeShared<FSbtCountingControlSink, ESPMode::ThreadSafe>();
			const TWeakPtr<FSbtCountingControlSink, ESPMode::ThreadSafe> WeakControlSink = ControlSink;
			FSbtFakeClient* Client = SbtStartReceiver(*this, Fake, Receiver, Consumer, AudioSink, ControlSink);
			// From here only the receiver holds the control sink, so Stop must release it.
			ControlSink.Reset();
			if (!Client)
			{
				return false;
			}

			// LiveKit's threads: two deliver mocap, one control, one audio.
			std::atomic<bool> bStop{ false };
			std::atomic<int32> ThreadsCalling{ 0 };
			TArray<TFuture<void>> Workers;
			auto Run = [&bStop, &ThreadsCalling](TFunction<void()> Call)
			{
				bool bCounted = false;
				for (int32 Index = 0; Index < MaxCallsPerThread && !bStop.load(); ++Index)
				{
					Call();
					if (!bCounted)
					{
						ThreadsCalling.fetch_add(1);
						bCounted = true;
					}
				}
			};
			for (int32 Mocap = 0; Mocap < 2; ++Mocap)
			{
				Workers.Add(Async(EAsyncExecution::Thread, [&Run, Client, &Frame, Mocap]()
				{
					const char* Label = Mocap == 0 ? "SubjectA" : "SubjectB";
					Run([Client, &Frame, Label]() { Client->DeliverData(Label, Frame.GetData(), static_cast<size_t>(Frame.Num())); });
				}));
			}
			Workers.Add(Async(EAsyncExecution::Thread, [&Run, Client, &Envelope]()
			{
				Run([Client, &Envelope]() { Client->DeliverData(WebRTCUtils::ControlDataLabelUtf8, Envelope.GetData(), static_cast<size_t>(Envelope.Num())); });
			}));
			Workers.Add(Async(EAsyncExecution::Thread, [&Run, Client, &Pcm]()
			{
				Run([Client, &Pcm]() { Client->DeliverAudio("SubjectA", Pcm.GetData(), 480, 2, 48000); });
			}));

			// The game thread polls while the callbacks run, then stops in the middle of them.
			const double WaitStart = FPlatformTime::Seconds();
			while (ThreadsCalling.load() < Workers.Num() && FPlatformTime::Seconds() - WaitStart < 5.0)
			{
				Receiver.Poll();
				FPlatformProcess::YieldThread();
			}
			Receiver.Poll();
			const double StopStart = FPlatformTime::Seconds();
			Receiver.Stop();
			const bool bStoppedPromptly = FPlatformTime::Seconds() - StopStart < 5.0;
			const int32 FramesAtStop = Consumer->Num();
			const int32 AudioAtStop = AudioSink->Num();

			bStop.store(true);
			for (TFuture<void>& Worker : Workers)
			{
				Worker.Wait();
			}

			const bool bOk = TestTrue(TEXT("Stop returns promptly while callbacks are arriving"), bStoppedPromptly)
				&& TestEqual(TEXT("Poll after Stop delivers nothing"), Receiver.Poll(), 0)
				&& TestEqual(TEXT("No frame reached the consumer after Stop"), Consumer->Num(), FramesAtStop)
				&& TestEqual(TEXT("No audio reached the sink after Stop"), AudioSink->Num(), AudioAtStop)
				&& TestTrue(TEXT("Frames were delivered before Stop"), FramesAtStop > 0)
				&& TestFalse(TEXT("The control sink is released by Stop"), WeakControlSink.IsValid());
			if (!bOk)
			{
				break;
			}
		}
	}
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// ---------------------------------------------------------------------------------------------
// WR-2: the sender's frames go through FO3DSendQueue to a worker that calls lk_send_data_ex
// ---------------------------------------------------------------------------------------------

namespace WebRTCSharedBlocksTest
{
	/** Polls Condition until it holds or Seconds pass. */
	template <typename TCondition>
	static bool SbtWaitFor(double Seconds, TCondition&& Condition)
	{
		const double Deadline = FPlatformTime::Seconds() + Seconds;
		while (!Condition())
		{
			if (FPlatformTime::Seconds() >= Deadline)
			{
				return false;
			}
			FPlatformProcess::Sleep(0.001f);
		}
		return true;
	}

	static EO3DSendResult SbtSendFrame(FO3DWebRTCSender& Sender, int32 Index, const TCHAR* Subject, bool bFullSync = false, int32 Size = 64)
	{
		const TArray<uint8> Frame = SbtMakeFrame(Index, Size);
		return Sender.SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), Subject, FPlatformTime::Seconds(), bFullSync));
	}

	static TArray<int32> SbtRange(int32 First, int32 Last)
	{
		TArray<int32> Out;
		for (int32 Index = First; Index <= Last; ++Index)
		{
			Out.Add(Index);
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderSendsOffCallerThreadTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderCallsLiveKitOnWorkerOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderSendsOffCallerThreadTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	if (!SbtStartSender(*this, Fake, Sender))
	{
		return false;
	}

	const uint32 CallerThread = FPlatformTLS::GetCurrentThreadId();
	constexpr int32 NumFrames = 8;
	for (int32 Index = 0; Index < NumFrames; ++Index)
	{
		TestTrue(TEXT("SendSerialized queues the frame"), SbtSendFrame(Sender, Index, TEXT("SubjectA")) == EO3DSendResult::Queued);
	}
	TestTrue(TEXT("The worker sends every frame"), Sender.WaitForWorkerIdleForTesting());

	const TArray<FSbtSend> Sends = Fake.GetSends();
	TestEqual(TEXT("Every frame reached LiveKit"), Sends.Num(), NumFrames);
	for (const FSbtSend& Send : Sends)
	{
		TestTrue(TEXT("lk_send_data_ex never runs on the caller's thread"), Send.ThreadId != CallerThread);
	}
	TestEqual(TEXT("Counted as sent by the worker"), Sender.GetStats().FramesSent, static_cast<int64>(NumFrames));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderWorkerOrderTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderWorkerSendsInOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderWorkerOrderTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	if (!SbtStartSender(*this, Fake, Sender))
	{
		return false;
	}

	// Up to the soft cap, so the queue never discards one, however far the worker falls behind.
	const int32 NumFrames = FO3DWebRTCSender::FrameQueueSoftCap;
	for (int32 Index = 0; Index < NumFrames; ++Index)
	{
		SbtSendFrame(Sender, Index, (Index % 2) == 0 ? TEXT("SubjectA") : TEXT("SubjectB"));
	}
	TestTrue(TEXT("The worker drains the queue"), Sender.WaitForWorkerIdleForTesting());

	TArray<int32> Order;
	TArray<FString> Labels;
	for (const FSbtSend& Send : Fake.GetSends())
	{
		Order.Add(Send.Index);
		Labels.Add(Send.Label);
	}
	TestTrue(TEXT("Frames reach LiveKit in the order they were queued"), Order == SbtRange(0, NumFrames - 1));
	bool bLabels = Labels.Num() == NumFrames;
	for (int32 Index = 0; bLabels && Index < NumFrames; ++Index)
	{
		bLabels = Labels[Index] == ((Index % 2) == 0 ? TEXT("SubjectA") : TEXT("SubjectB"));
	}
	TestTrue(TEXT("Each frame keeps its subject's label"), bLabels);
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderReliabilityTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderFullSyncReliableWhenPreferLossy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderReliabilityTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		FO3DTransportConfig Config = SbtMakeConfig();
		Config.AdvancedParams.Add(WebRTCUtils::PreferLossyOptionKey, TEXT("true"));
		if (!SbtStartSender(*this, Fake, Sender, Config))
		{
			return false;
		}
		SbtSendFrame(Sender, 0, TEXT("Lossy"));
		SbtSendFrame(Sender, 1, TEXT("Lossy"), /*bFullSync=*/true);
		SbtSendFrame(Sender, 2, TEXT("Lossy"), false, WebRTCUtils::LossyMaxDataBytes + 1);
		TestTrue(TEXT("Sent"), Sender.WaitForWorkerIdleForTesting());
		TestTrue(TEXT("prefer_lossy reports Unreliable, which is what deltas get"), Sender.GetCapabilities().Delivery == EO3DDeliveryGuarantee::Unreliable);
		Sender.Stop();
	}
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}
		SbtSendFrame(Sender, 3, TEXT("Default"));
		TestTrue(TEXT("Sent"), Sender.WaitForWorkerIdleForTesting());
		TestTrue(TEXT("The default reports ReliableOrdered"), Sender.GetCapabilities().Delivery == EO3DDeliveryGuarantee::ReliableOrdered);
		Sender.Stop();
	}

	const TArray<FSbtSend> Sends = Fake.GetSends();
	if (!TestEqual(TEXT("Four frames sent"), Sends.Num(), 4))
	{
		return false;
	}
	TestEqual(TEXT("prefer_lossy: a delta goes LkLossy"), static_cast<int32>(Sends[0].Reliability), static_cast<int32>(LkLossy));
	TestEqual(TEXT("prefer_lossy: a full sync goes LkReliable"), static_cast<int32>(Sends[1].Reliability), static_cast<int32>(LkReliable));
	TestEqual(TEXT("prefer_lossy: a delta over the lossy limit goes LkReliable"), static_cast<int32>(Sends[2].Reliability), static_cast<int32>(LkReliable));
	TestEqual(TEXT("Default: a delta goes LkReliable"), static_cast<int32>(Sends[3].Reliability), static_cast<int32>(LkReliable));
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderBlockingSendTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderBlockingSendDoesNotBlockCaller",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderBlockingSendTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	if (!SbtStartSender(*this, Fake, Sender))
	{
		return false;
	}
	std::atomic<int32> DropReports{ 0 };
	Sender.SetFramesDroppedCallback([&DropReports]() { DropReports.fetch_add(1); });

	// LiveKit's send blocks (a slow or congested connection) until the test releases it.
	Fake.bBlockSends.store(true);
	TestTrue(TEXT("Frame 0 queued"), SbtSendFrame(Sender, 0, TEXT("SubjectA")) == EO3DSendResult::Queued);
	if (!TestTrue(TEXT("The worker is inside lk_send_data_ex"), SbtWaitFor(5.0, [&Fake]() { return Fake.SendsBlocked.load() == 1; })))
	{
		Fake.bBlockSends.store(false);
		return false;
	}

	const int32 HardCap = 2 * FO3DWebRTCSender::FrameQueueSoftCap;
	constexpr int32 Extra = 8;
	int32 Queued = 0;
	int32 Refused = 0;
	double Slowest = 0.0;
	for (int32 Index = 1; Index <= HardCap + Extra; ++Index)
	{
		const double Start = FPlatformTime::Seconds();
		const EO3DSendResult Result = SbtSendFrame(Sender, Index, TEXT("SubjectA"));
		Slowest = FMath::Max(Slowest, FPlatformTime::Seconds() - Start);
		Queued += Result == EO3DSendResult::Queued ? 1 : 0;
		Refused += Result == EO3DSendResult::DroppedBackpressure ? 1 : 0;
	}
	TestTrue(TEXT("SendSerialized returns at once while LiveKit blocks"), Slowest < 0.25);
	TestEqual(TEXT("Frames are accepted up to twice the soft cap"), Queued, HardCap);
	TestEqual(TEXT("Then refused, not waited for"), Refused, Extra);
	TestEqual(TEXT("Still one send in flight"), Fake.SendsBlocked.load(), 1);

	Fake.bBlockSends.store(false);
	TestTrue(TEXT("The worker catches up"), Sender.WaitForWorkerIdleForTesting());

	// DropOldest: the worker discards the oldest waiting frames down to the soft cap and sends the
	// newest accepted ones.
	TArray<int32> Expected = { 0 };
	Expected.Append(SbtRange(HardCap - FO3DWebRTCSender::FrameQueueSoftCap + 1, HardCap));
	TestTrue(TEXT("The frame in flight and the newest accepted frames are sent"), Fake.SentIndices(TEXT("SubjectA")) == Expected);
	const FO3DTransportStats Stats = Sender.GetStats();
	TestEqual(TEXT("Sent"), Stats.FramesSent, static_cast<int64>(Expected.Num()));
	TestEqual(TEXT("Sent plus dropped is every frame"), Stats.FramesSent + Stats.DroppedFrames, static_cast<int64>(1 + HardCap + Extra));
	TestTrue(TEXT("Discarding accepted frames asks for a full sync"), DropReports.load() > 0);
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderKeepsFullSyncTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderQueueKeepsFullSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderKeepsFullSyncTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	if (!SbtStartSender(*this, Fake, Sender))
	{
		return false;
	}

	Fake.bBlockSends.store(true);
	SbtSendFrame(Sender, 0, TEXT("SubjectA"));
	if (!TestTrue(TEXT("The worker is inside lk_send_data_ex"), SbtWaitFor(5.0, [&Fake]() { return Fake.SendsBlocked.load() == 1; })))
	{
		Fake.bBlockSends.store(false);
		return false;
	}
	// The oldest waiting frame is a full sync, followed by more deltas than the soft cap.
	const int32 LastDelta = FO3DWebRTCSender::FrameQueueSoftCap + 5;
	TestTrue(TEXT("Full sync queued"), SbtSendFrame(Sender, 1, TEXT("SubjectA"), /*bFullSync=*/true) == EO3DSendResult::Queued);
	for (int32 Index = 2; Index <= LastDelta; ++Index)
	{
		TestTrue(TEXT("Delta queued"), SbtSendFrame(Sender, Index, TEXT("SubjectA")) == EO3DSendResult::Queued);
	}
	Fake.bBlockSends.store(false);
	TestTrue(TEXT("The worker catches up"), Sender.WaitForWorkerIdleForTesting());

	const TArray<int32> Sent = Fake.SentIndices(TEXT("SubjectA"));
	TestTrue(TEXT("The full sync is sent although it was the oldest waiting frame"), Sent.Contains(1));
	// 1 + (LastDelta - 1) frames waited; the oldest deltas go until the soft cap is reached.
	TArray<int32> Expected = { 0, 1 };
	Expected.Append(SbtRange(LastDelta - FO3DWebRTCSender::FrameQueueSoftCap + 1, LastDelta));
	TestTrue(TEXT("The oldest deltas are discarded, the newest sent in order"), Sent == Expected);
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderStopQuiescesTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderStopQuiescesWorker",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderStopQuiescesTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	{
		FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
		if (!SbtStartSender(*this, Fake, Sender))
		{
			return false;
		}

		Fake.bBlockSends.store(true);
		SbtSendFrame(Sender, 0, TEXT("SubjectA"));
		if (!TestTrue(TEXT("The worker is inside lk_send_data_ex"), SbtWaitFor(5.0, [&Fake]() { return Fake.SendsBlocked.load() == 1; })))
		{
			Fake.bBlockSends.store(false);
			return false;
		}
		constexpr int32 Waiting = 4;
		for (int32 Index = 1; Index <= Waiting; ++Index)
		{
			SbtSendFrame(Sender, Index, TEXT("SubjectA"));
		}

		// The send in flight finishes a moment after Stop starts, as LiveKit's would within its
		// send timeout. Stop must wait for it before it destroys the client.
		TFuture<void> Release = Async(EAsyncExecution::Thread, [&Fake]()
		{
			FPlatformProcess::Sleep(0.1f);
			Fake.bBlockSends.store(false);
		});
		const double StopStart = FPlatformTime::Seconds();
		Sender.Stop();
		const double StopSeconds = FPlatformTime::Seconds() - StopStart;
		Release.Wait();

		TestTrue(TEXT("Stop returns once the send in flight has finished"), StopSeconds < 5.0);
		TestEqual(TEXT("No send in flight after Stop"), Fake.SendsBlocked.load(), 0);
		TestEqual(TEXT("The waiting frames never reached LiveKit"), Fake.SendCalls.load(), 1);
		FPlatformProcess::Sleep(0.05f);
		TestEqual(TEXT("Nothing is sent after Stop"), Fake.SendCalls.load(), 1);

		const FO3DTransportStats Stats = Sender.GetStats();
		TestEqual(TEXT("The frame in flight was sent"), Stats.FramesSent, static_cast<int64>(1));
		TestEqual(TEXT("The waiting frames count as dropped"), Stats.DroppedFrames, static_cast<int64>(Waiting));
		TestEqual(TEXT("Nothing waits after Stop"), Stats.PendingFrames, static_cast<int64>(0));
		TestTrue(TEXT("SendSerialized after Stop returns NotRunning"), SbtSendFrame(Sender, 99, TEXT("SubjectA")) == EO3DSendResult::NotRunning);

		// A second session starts a new worker on the same sender.
		if (SbtStartSender(*this, Fake, Sender))
		{
			TestTrue(TEXT("Queued in the next session"), SbtSendFrame(Sender, 100, TEXT("SubjectA")) == EO3DSendResult::Queued);
			TestTrue(TEXT("Sent in the next session"), Sender.WaitForWorkerIdleForTesting() && Fake.SentIndices(TEXT("SubjectA")).Contains(100));
			Sender.Stop();
		}
	}
	TestEqual(TEXT("Nothing reached a destroyed client"), Fake.CallsAfterDestroy.load(), 0);
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// livekit_ffi.h: while the room reconnects lk_send_data_ex returns 204 at once ("not sent"). The SDK's
// state can change before its event reaches the connection callback, so the worker can get 204 for
// frames queued while the sender still saw Connected.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSender204Test,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderNotSentDuringReconnectRequestsFullSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSender204Test::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	FSbtFakeClient* Client = SbtStartSender(*this, Fake, Sender);
	if (!Client)
	{
		return false;
	}
	std::atomic<int32> DropReports{ 0 };
	Sender.SetFramesDroppedCallback([&DropReports]() { DropReports.fetch_add(1); });

	Client->RoomState.store(static_cast<int32>(LkConnReconnecting)); // the callback has not run yet
	TestTrue(TEXT("Full sync queued"), SbtSendFrame(Sender, 0, TEXT("SubjectA"), /*bFullSync=*/true) == EO3DSendResult::Queued);
	TestTrue(TEXT("Delta queued"), SbtSendFrame(Sender, 1, TEXT("SubjectA")) == EO3DSendResult::Queued);
	TestTrue(TEXT("Delta queued"), SbtSendFrame(Sender, 2, TEXT("SubjectA")) == EO3DSendResult::Queued);
	TestTrue(TEXT("The worker handled them"), Sender.WaitForWorkerIdleForTesting());

	bool bAll204 = true;
	for (const FSbtSend& Send : Fake.GetSends())
	{
		bAll204 &= Send.Code == 204;
	}
	TestTrue(TEXT("LiveKit refused each with 204"), bAll204);
	const FO3DTransportStats Stats = Sender.GetStats();
	TestEqual(TEXT("Nothing sent"), Stats.FramesSent, static_cast<int64>(0));
	TestEqual(TEXT("All three dropped, the stale full sync too"), Stats.DroppedFrames, static_cast<int64>(3));
	TestEqual(TEXT("204 is not a send error"), Stats.SendErrors, static_cast<int64>(0));
	TestTrue(TEXT("The pipeline is asked for a new full sync"), DropReports.load() > 0);

	// Once the callback has run, the sender refuses frames itself.
	Client->FireConnection(LkConnReconnecting);
	TestTrue(TEXT("NotConnected while reconnecting"), SbtSendFrame(Sender, 3, TEXT("SubjectA")) == EO3DSendResult::NotConnected);
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

// livekit_ffi.h, "Reconnects": data in flight when a reconnect starts may be lost, so a sender of
// deltas sends full state after LkConnConnected. Frames still waiting are dropped, never replayed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCSharedBlocksSenderReconnectTest,
	"Open3DBroadcast.Transport.WebRTC.SharedBlocks.SenderReconnectDropsQueuedAndRequestsFullSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCSharedBlocksSenderReconnectTest::RunTest(const FString& Parameters)
{
#if PLATFORM_WINDOWS
	using namespace WebRTCSharedBlocksTest;
	FSbtFakeLiveKit Fake;
	FO3DWebRTCSender Sender(FSbtFakeLiveKit::MakeApi());
	FSbtFakeClient* Client = SbtStartSender(*this, Fake, Sender);
	if (!Client)
	{
		return false;
	}
	Sender.Tick(0.0f); // applies the first Connected
	std::atomic<int32> DropReports{ 0 };
	Sender.SetFramesDroppedCallback([&DropReports]() { DropReports.fetch_add(1); });

	Fake.bBlockSends.store(true);
	SbtSendFrame(Sender, 0, TEXT("SubjectA"));
	if (!TestTrue(TEXT("The worker is inside lk_send_data_ex"), SbtWaitFor(5.0, [&Fake]() { return Fake.SendsBlocked.load() == 1; })))
	{
		Fake.bBlockSends.store(false);
		return false;
	}
	SbtSendFrame(Sender, 1, TEXT("SubjectA"));
	SbtSendFrame(Sender, 2, TEXT("SubjectA"), /*bFullSync=*/true);

	// The reconnect starts while frame 0 is in flight; its send times out (205, outcome unknown).
	Client->FireConnection(LkConnReconnecting);
	Fake.SendDataResult.store(205);
	Fake.bBlockSends.store(false);
	TestTrue(TEXT("The worker handled them"), Sender.WaitForWorkerIdleForTesting());
	Fake.SendDataResult.store(0);

	TestEqual(TEXT("The waiting frames are not handed to LiveKit while it reconnects"), Fake.SendCalls.load(), 1);
	FO3DTransportStats Stats = Sender.GetStats();
	TestEqual(TEXT("Nothing counted as sent"), Stats.FramesSent, static_cast<int64>(0));
	TestEqual(TEXT("All three dropped"), Stats.DroppedFrames, static_cast<int64>(3));
	TestEqual(TEXT("Only the timed-out send is a send error"), Stats.SendErrors, static_cast<int64>(1));
	TestTrue(TEXT("The drops ask for a full sync"), DropReports.load() > 0);

	Sender.Tick(0.0f);
	const int32 BeforeConnected = DropReports.load();
	Client->FireConnection(LkConnConnected);
	Sender.Tick(0.0f);
	TestEqual(TEXT("Connected again asks for a full sync"), DropReports.load(), BeforeConnected + 1);

	TestTrue(TEXT("Frames are queued again"), SbtSendFrame(Sender, 3, TEXT("SubjectA"), /*bFullSync=*/true) == EO3DSendResult::Queued);
	TestTrue(TEXT("Sent"), Sender.WaitForWorkerIdleForTesting());
	TestTrue(TEXT("Only the frame sent after the reconnect arrived"), Fake.SentIndices(TEXT("SubjectA")) == TArray<int32>({ 3 }));
	Sender.Stop();
#else
	AddInfo(TEXT("WebRTC transport is Win64-only; skipped."));
#endif
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

#endif // O3D_WITH_TRANSPORT_WEBRTC
