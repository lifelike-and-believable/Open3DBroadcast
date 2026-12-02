// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The handoff between the decoder and UO3DRemoteVideoComponent (ADR 0016 item 10, WP-V4): the
// mailbox keeps only the newest frame and the newest converted picture, so the display never
// holds the decoder back and never shows an older frame after a newer one. The test plays the
// decoder (SubmitDecodedFrame), the conversion task (TryBeginConvert, ConvertLatest) and the
// component's tick (TakePicture) on one thread.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DRemoteVideoMailbox.h"

namespace O3DRemoteVideoMailboxTests
{
	/** A 2x2 grey I420 frame of luma Y; with neutral chroma, BGRA comes out grey. */
	FO3DDecodedVideoFrame MakeFrame(uint8 Y, const TCHAR* Label = TEXT("cam"), const TCHAR* Subject = TEXT("Hero"))
	{
		FO3DDecodedVideoFrame Frame;
		Frame.Format = EO3DDecodedVideoFormat::I420;
		Frame.Width = 2;
		Frame.Height = 2;
		Frame.StrideY = 2;
		Frame.StrideU = 1;
		Frame.StrideV = 1;
		Frame.PlaneY.Init(Y, 4);
		Frame.PlaneU.Init(128, 1);
		Frame.PlaneV.Init(128, 1);
		Frame.StreamLabel = Label;
		Frame.SubjectName = Subject;
		return Frame;
	}

	bool ConvertOnce(FO3DRemoteVideoMailbox& Mailbox)
	{
		if (!Mailbox.TryBeginConvert())
		{
			return false;
		}
		Mailbox.ConvertLatest();
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DRemoteVideoMailboxLatestTest, "Open3DBroadcast.Video.RemoteVideo.LatestFrameWins", O3DB_TEST_FLAGS)
bool FO3DRemoteVideoMailboxLatestTest::RunTest(const FString& Parameters)
{
	using namespace O3DRemoteVideoMailboxTests;
	FO3DRemoteVideoMailbox Mailbox{ FString(), FString() };
	TestFalse(TEXT("Empty at first"), Mailbox.HasFrame());

	// Three frames arrive before the display converts any.
	Mailbox.SubmitDecodedFrame(MakeFrame(16));
	Mailbox.SubmitDecodedFrame(MakeFrame(126));
	Mailbox.SubmitDecodedFrame(MakeFrame(235));
	TestTrue(TEXT("A frame waits"), Mailbox.HasFrame());

	TestTrue(TEXT("A conversion can begin"), Mailbox.TryBeginConvert());
	TestFalse(TEXT("Only one runs at a time"), Mailbox.TryBeginConvert());
	Mailbox.ConvertLatest();
	TestFalse(TEXT("The frame was taken"), Mailbox.HasFrame());

	TUniquePtr<FO3DRemoteVideoPicture> Picture = Mailbox.TakePicture();
	if (TestTrue(TEXT("A picture to show"), Picture.IsValid()))
	{
		TestTrue(TEXT("The frame's size"), Picture->Width == 2 && Picture->Height == 2 && Picture->Bgra.Num() == 16);
		TestEqual(TEXT("The newest frame (white), not the first"), static_cast<int32>(Picture->Bgra[0]), 255);
	}
	TestFalse(TEXT("Taken once"), Mailbox.TakePicture().IsValid());

	// Two conversions before the next tick: the older picture is replaced, not queued.
	Mailbox.SubmitDecodedFrame(MakeFrame(16));
	TestTrue(TEXT("The conversion ended, so another can begin"), ConvertOnce(Mailbox));
	Mailbox.SubmitDecodedFrame(MakeFrame(126));
	ConvertOnce(Mailbox);
	Picture = Mailbox.TakePicture();
	TestTrue(TEXT("The newer picture (grey)"), Picture.IsValid() && Picture->Bgra[0] == 128);

	// With nothing waiting a conversion is harmless and ends.
	TestTrue(TEXT("An empty conversion"), ConvertOnce(Mailbox));
	TestFalse(TEXT("Shows nothing"), Mailbox.TakePicture().IsValid());

	const FO3DRemoteVideoMailboxStats Stats = Mailbox.GetStats();
	TestEqual(TEXT("Received"), Stats.FramesReceived, static_cast<int64>(5));
	TestEqual(TEXT("Two frames and one picture superseded"), Stats.FramesSuperseded, static_cast<int64>(3));
	TestEqual(TEXT("None unsupported"), Stats.FramesUnsupported, static_cast<int64>(0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DRemoteVideoMailboxFilterTest, "Open3DBroadcast.Video.RemoteVideo.FiltersAndSkipsUnsupported", O3DB_TEST_FLAGS)
bool FO3DRemoteVideoMailboxFilterTest::RunTest(const FString& Parameters)
{
	using namespace O3DRemoteVideoMailboxTests;
	FO3DRemoteVideoMailbox Mailbox(TEXT("cam"), TEXT("hero"));
	Mailbox.SubmitDecodedFrame(MakeFrame(16, TEXT("other"), TEXT("Hero")));
	Mailbox.SubmitDecodedFrame(MakeFrame(16, TEXT("cam"), TEXT("Villain")));
	TestFalse(TEXT("Other streams and subjects are ignored"), Mailbox.HasFrame());

	FO3DDecodedVideoFrame Texture = MakeFrame(16);
	Texture.Format = EO3DDecodedVideoFormat::Nv12Texture;
	Mailbox.SubmitDecodedFrame(MoveTemp(Texture));
	TestFalse(TEXT("An NV12 texture is not shown yet"), Mailbox.HasFrame());

	Mailbox.SubmitDecodedFrame(MakeFrame(16, TEXT("CAM"), TEXT("Hero")));
	TestTrue(TEXT("Filters are case-insensitive"), Mailbox.HasFrame());

	// A frame whose planes are smaller than its size says is not shown.
	FO3DRemoteVideoMailbox Unfiltered{ FString(), FString() };
	FO3DDecodedVideoFrame Broken = MakeFrame(16);
	Broken.PlaneY.SetNum(1);
	Unfiltered.SubmitDecodedFrame(MoveTemp(Broken));
	ConvertOnce(Unfiltered);
	TestFalse(TEXT("No picture from a broken frame"), Unfiltered.TakePicture().IsValid());

	TestEqual(TEXT("The texture counted"), Mailbox.GetStats().FramesUnsupported, static_cast<int64>(1));
	TestEqual(TEXT("Only the matching frame received"), Mailbox.GetStats().FramesReceived, static_cast<int64>(1));
	TestEqual(TEXT("The broken frame counted"), Unfiltered.GetStats().FramesUnsupported, static_cast<int64>(1));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
