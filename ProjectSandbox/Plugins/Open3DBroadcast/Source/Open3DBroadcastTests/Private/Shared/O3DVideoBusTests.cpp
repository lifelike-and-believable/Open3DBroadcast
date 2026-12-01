// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// FO3DVideoBus (ADR 0016 item 10, WP-V4): received video reaches every listener on the context's
// bus, each with its own copy; a listener is added once, leaves when removed and is skipped once
// it is gone; and each context has its own bus.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoBus.h"

namespace O3DVideoBusTests
{
	class FEncodedListener final : public IO3DReceiverEncodedVideoSink
	{
	public:
		virtual void SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit) override { Received.Add(MoveTemp(AccessUnit)); }

		TArray<FO3DVideoAccessUnit> Received;
	};

	class FDecodedListener final : public IO3DReceiverVideoSink
	{
	public:
		virtual void SubmitDecodedFrame(FO3DDecodedVideoFrame&& Frame) override { Received.Add(MoveTemp(Frame)); }

		TArray<FO3DDecodedVideoFrame> Received;
	};

	FO3DVideoAccessUnit MakeAccessUnit(uint32 Seq)
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.FrameSeq = Seq;
		AccessUnit.StreamLabel = TEXT("cam");
		AccessUnit.Data.Init(0xAB, 8);
		return AccessUnit;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoBusFanOutTest, "Open3DBroadcast.Shared.VideoBus.FansOutToListeners", O3DB_TEST_FLAGS)
bool FO3DVideoBusFanOutTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoBusTests;
	FO3DVideoBus Bus;
	TSharedRef<FEncodedListener, ESPMode::ThreadSafe> First = MakeShared<FEncodedListener, ESPMode::ThreadSafe>();
	TSharedRef<FEncodedListener, ESPMode::ThreadSafe> Second = MakeShared<FEncodedListener, ESPMode::ThreadSafe>();
	Bus.AddEncodedListener(First);
	Bus.AddEncodedListener(First);
	Bus.AddEncodedListener(Second);

	Bus.PublishAccessUnit(MakeAccessUnit(1));
	TestEqual(TEXT("Added twice, called once"), First->Received.Num(), 1);
	if (TestEqual(TEXT("Every listener called"), Second->Received.Num(), 1))
	{
		TestEqual(TEXT("Each gets the whole access unit"), First->Received[0].Data.Num(), 8);
		TestEqual(TEXT("Including the last, which gets it moved in"), Second->Received[0].Data.Num(), 8);
	}

	Bus.RemoveEncodedListener(First);
	Bus.PublishAccessUnit(MakeAccessUnit(2));
	TestEqual(TEXT("A removed listener is not called"), First->Received.Num(), 1);
	TestEqual(TEXT("The other still is"), Second->Received.Num(), 2);

	// The bus holds listeners weakly: one that went away without leaving is skipped.
	{
		TSharedRef<FDecodedListener, ESPMode::ThreadSafe> Gone = MakeShared<FDecodedListener, ESPMode::ThreadSafe>();
		Bus.AddDecodedListener(Gone);
	}
	TSharedRef<FDecodedListener, ESPMode::ThreadSafe> Display = MakeShared<FDecodedListener, ESPMode::ThreadSafe>();
	Bus.AddDecodedListener(Display);
	FO3DDecodedVideoFrame Frame;
	Frame.Format = EO3DDecodedVideoFormat::I420;
	Frame.PlaneY.Init(16, 4);
	Bus.PublishDecodedFrame(MoveTemp(Frame));
	if (TestEqual(TEXT("The live display gets the frame"), Display->Received.Num(), 1))
	{
		TestEqual(TEXT("With its planes"), Display->Received[0].PlaneY.Num(), 4);
	}
	TestEqual(TEXT("Decoded frames do not reach encoded listeners"), Second->Received.Num(), 2);

	// Contexts are isolated (ADR 0012): a source in one does not feed a display in another.
	const FO3DRuntimeContextRef A = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(TEXT("O3DTest.VideoA"));
	const FO3DRuntimeContextRef B = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(TEXT("O3DTest.VideoB"));
	TSharedRef<FEncodedListener, ESPMode::ThreadSafe> InA = MakeShared<FEncodedListener, ESPMode::ThreadSafe>();
	TSharedRef<FEncodedListener, ESPMode::ThreadSafe> InB = MakeShared<FEncodedListener, ESPMode::ThreadSafe>();
	A->GetVideoBus().AddEncodedListener(InA);
	B->GetVideoBus().AddEncodedListener(InB);
	A->GetVideoBus().PublishAccessUnit(MakeAccessUnit(3));
	TestEqual(TEXT("Video reaches its own context"), InA->Received.Num(), 1);
	TestEqual(TEXT("Video does not reach another context"), InB->Received.Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
