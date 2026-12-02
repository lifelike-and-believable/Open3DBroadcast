// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// How Open3DVideo's encoder factory picks a backend (ADR 0016 item 7, WP-VC1), without a GPU: the
// factory is built from a table of fake backends through FO3DVideoEncoderFactoryTestAccess, and
// the capture component's Encoder Backend property is read through FO3DVideoCaptureTestAccess.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DSenderVideoCaptureComponent.h"
#include "Testing/O3DVideoTesting.h"

namespace O3DVideoEncoderFactoryTests
{
	/** An encoder that only names its backend; the factory never initializes what it creates. */
	class FBackendOnlyEncoder final : public IO3DVideoEncoder
	{
	public:
		explicit FBackendOnlyEncoder(EO3DVideoEncoderBackend InBackend) : Backend(InBackend) {}

		virtual EO3DVideoEncoderBackend GetBackend() const override { return Backend; }
		virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override { return true; }
		virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override { return true; }
		virtual void SetRates(int64 BitrateBps, double FrameRate) override {}
		virtual void RequestKeyframe() override {}

	private:
		const EO3DVideoEncoderBackend Backend;
	};

	/** The backends Create was asked to build, in call order. */
	struct FCreateLog
	{
		TArray<EO3DVideoEncoderBackend> Created;
	};

	FO3DVideoEncoderBackendEntry MakeBackend(EO3DVideoEncoderBackend Backend, TArray<EO3DVideoCodec> Codecs, TSharedRef<FCreateLog> Log)
	{
		FO3DVideoEncoderBackendEntry Entry;
		Entry.Backend = Backend;
		Entry.IsCodecSupported = [Codecs](EO3DVideoCodec Codec) { return Codecs.Contains(Codec); };
		Entry.Create = [Backend, Log]() -> TUniquePtr<IO3DVideoEncoder>
		{
			Log->Created.Add(Backend);
			return MakeUnique<FBackendOnlyEncoder>(Backend);
		};
		return Entry;
	}

	FO3DVideoEncoderConfig MakeConfig(EO3DVideoCodec Codec)
	{
		FO3DVideoEncoderConfig Config;
		Config.Codec = Codec;
		Config.Width = 64;
		Config.Height = 64;
		return Config;
	}

	/** NVENC (H.264, AV1), then AMF (H.264), then LibVpx (VP8, VP9): the shape later backends give the table. */
	FO3DVideoEncoderFactoryPtr MakeThreeBackendFactory(TSharedRef<FCreateLog> Log)
	{
		return FO3DVideoEncoderFactoryTestAccess::MakeFactory({
			MakeBackend(EO3DVideoEncoderBackend::NVENC, { EO3DVideoCodec::H264, EO3DVideoCodec::AV1 }, Log),
			MakeBackend(EO3DVideoEncoderBackend::AMF, { EO3DVideoCodec::H264 }, Log),
			MakeBackend(EO3DVideoEncoderBackend::LibVpx, { EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 }, Log),
		});
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderFactoryAutoOrderTest, "Open3DBroadcast.Video.EncoderFactory.AutoPicksFirstSupporting", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderFactoryAutoOrderTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncoderFactoryTests;
	const TSharedRef<FCreateLog> Log = MakeShared<FCreateLog>();
	const FO3DVideoEncoderFactoryPtr Factory = MakeThreeBackendFactory(Log);

	TUniquePtr<IO3DVideoEncoder> H264 = Factory->Create(MakeConfig(EO3DVideoCodec::H264));
	TestTrue(TEXT("Auto H.264: the first row that encodes it, NVENC"), H264.IsValid() && H264->GetBackend() == EO3DVideoEncoderBackend::NVENC);

	TUniquePtr<IO3DVideoEncoder> VP8 = Factory->Create(MakeConfig(EO3DVideoCodec::VP8));
	TestTrue(TEXT("Auto VP8 falls through NVENC and AMF to LibVpx"), VP8.IsValid() && VP8->GetBackend() == EO3DVideoEncoderBackend::LibVpx);
	TestEqual(TEXT("Only the chosen backends were built"), Log->Created,
		TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::NVENC, EO3DVideoEncoderBackend::LibVpx });

	// The same table with AMF first: order decides, not the enum.
	const TSharedRef<FCreateLog> SwappedLog = MakeShared<FCreateLog>();
	const FO3DVideoEncoderFactoryPtr Swapped = FO3DVideoEncoderFactoryTestAccess::MakeFactory({
		MakeBackend(EO3DVideoEncoderBackend::AMF, { EO3DVideoCodec::H264 }, SwappedLog),
		MakeBackend(EO3DVideoEncoderBackend::NVENC, { EO3DVideoCodec::H264, EO3DVideoCodec::AV1 }, SwappedLog),
	});
	TUniquePtr<IO3DVideoEncoder> SwappedH264 = Swapped->Create(MakeConfig(EO3DVideoCodec::H264));
	TestTrue(TEXT("AMF listed first encodes H.264"), SwappedH264.IsValid() && SwappedH264->GetBackend() == EO3DVideoEncoderBackend::AMF);

	TestFalse(TEXT("No row encodes the codec: nullptr"), FO3DVideoEncoderFactoryTestAccess::MakeFactory({
		MakeBackend(EO3DVideoEncoderBackend::NVENC, { EO3DVideoCodec::H264 }, Log) })->Create(MakeConfig(EO3DVideoCodec::VP9)).IsValid());

	FO3DVideoEncoderConfig TooLarge = MakeConfig(EO3DVideoCodec::H264);
	TooLarge.Width = 8193;
	TestFalse(TEXT("The size limit holds whatever the backend (ADR 0016 item 3)"), Factory->Create(TooLarge).IsValid());

	TestEqual(TEXT("The module's table is NVENC, AMF, Media Foundation, then LibVpx"), FO3DVideoEncoderFactoryTestAccess::DefaultBackendOrder(),
		TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::NVENC, EO3DVideoEncoderBackend::AMF, EO3DVideoEncoderBackend::MediaFoundation, EO3DVideoEncoderBackend::LibVpx });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderFactoryPreferredTest, "Open3DBroadcast.Video.EncoderFactory.HonoursPreferredBackend", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderFactoryPreferredTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncoderFactoryTests;
	const TSharedRef<FCreateLog> Log = MakeShared<FCreateLog>();
	const FO3DVideoEncoderFactoryPtr Factory = MakeThreeBackendFactory(Log);

	FO3DVideoEncoderConfig Config = MakeConfig(EO3DVideoCodec::H264);
	Config.PreferredBackend = EO3DVideoEncoderBackend::AMF;
	TUniquePtr<IO3DVideoEncoder> Encoder = Factory->Create(Config);
	TestTrue(TEXT("AMF preferred: AMF, though NVENC comes first"), Encoder.IsValid() && Encoder->GetBackend() == EO3DVideoEncoderBackend::AMF);
	TestEqual(TEXT("NVENC was not built"), Log->Created, TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::AMF });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderFactoryForcedUnavailableTest, "Open3DBroadcast.Video.EncoderFactory.ForcedUnavailableReturnsNull", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderFactoryForcedUnavailableTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncoderFactoryTests;
	const TSharedRef<FCreateLog> Log = MakeShared<FCreateLog>();
	const FO3DVideoEncoderFactoryPtr Factory = FO3DVideoEncoderFactoryTestAccess::MakeFactory({
		MakeBackend(EO3DVideoEncoderBackend::NVENC, { EO3DVideoCodec::H264, EO3DVideoCodec::AV1 }, Log),
		MakeBackend(EO3DVideoEncoderBackend::LibVpx, { EO3DVideoCodec::VP8 }, Log),
	});

	// One warning per backend and codec, however often the sink asks.
	AddExpectedMessage(TEXT("The LibVpx video encoder backend was chosen but cannot encode H.264 on this machine"),
		ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1, false);
	AddExpectedMessage(TEXT("The AMF video encoder backend was chosen but cannot encode H.264 on this machine"),
		ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1, false);

	FO3DVideoEncoderConfig NotForCodec = MakeConfig(EO3DVideoCodec::H264);
	NotForCodec.PreferredBackend = EO3DVideoEncoderBackend::LibVpx;
	TestFalse(TEXT("LibVpx forced for H.264: nullptr, not NVENC"), Factory->Create(NotForCodec).IsValid());
	TestFalse(TEXT("Asked again: still nullptr"), Factory->Create(NotForCodec).IsValid());

	FO3DVideoEncoderConfig NotInTable = MakeConfig(EO3DVideoCodec::H264);
	NotInTable.PreferredBackend = EO3DVideoEncoderBackend::AMF;
	TestFalse(TEXT("A backend this build lacks: nullptr"), Factory->Create(NotInTable).IsValid());

	TestEqual(TEXT("No backend was built as a fallback"), Log->Created.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderFactoryCapabilitiesTest, "Open3DBroadcast.Video.EncoderFactory.CapabilitiesMergeBackends", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderFactoryCapabilitiesTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncoderFactoryTests;
	const TSharedRef<FCreateLog> Log = MakeShared<FCreateLog>();
	const TArray<FO3DVideoEncoderCapability> Capabilities = MakeThreeBackendFactory(Log)->GetCapabilities();

	const auto Find = [&Capabilities](EO3DVideoCodec Codec) { return Capabilities.FindByPredicate([Codec](const FO3DVideoEncoderCapability& C) { return C.Codec == Codec; }); };
	TestEqual(TEXT("One entry per codec some backend encodes"), Capabilities.Num(), 4);
	const FO3DVideoEncoderCapability* H264 = Find(EO3DVideoCodec::H264);
	TestTrue(TEXT("H.264 lists NVENC then AMF, the order Create picks them"), H264 != nullptr
		&& H264->Backends == TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::NVENC, EO3DVideoEncoderBackend::AMF });
	const FO3DVideoEncoderCapability* AV1 = Find(EO3DVideoCodec::AV1);
	TestTrue(TEXT("AV1 lists NVENC alone"), AV1 != nullptr && AV1->Backends == TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::NVENC });
	const FO3DVideoEncoderCapability* VP9 = Find(EO3DVideoCodec::VP9);
	TestTrue(TEXT("VP9 lists LibVpx alone"), VP9 != nullptr && VP9->Backends == TArray<EO3DVideoEncoderBackend>{ EO3DVideoEncoderBackend::LibVpx });
	TestTrue(TEXT("VP8 is listed"), Find(EO3DVideoCodec::VP8) != nullptr);
	TestEqual(TEXT("Listing builds no encoder"), Log->Created.Num(), 0);

	TestEqual(TEXT("An empty table lists nothing"), FO3DVideoEncoderFactoryTestAccess::MakeFactory({})->GetCapabilities().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCaptureEncoderBackendTest, "Open3DBroadcast.Video.CaptureComponent.PassesEncoderBackend", O3DB_TEST_FLAGS)
bool FO3DVideoCaptureEncoderBackendTest::RunTest(const FString& Parameters)
{
	UO3DSenderVideoCaptureComponent* Component = NewObject<UO3DSenderVideoCaptureComponent>();
	TestEqual(TEXT("Auto by default"), Component->EncoderBackend, EO3DVideoCaptureEncoderBackend::Auto);
	TestFalse(TEXT("Auto leaves the backend to the factory"), FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component).PreferredBackend.IsSet());

	Component->EncoderBackend = EO3DVideoCaptureEncoderBackend::NVENC;
	const TOptional<EO3DVideoEncoderBackend> Preferred = FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component).PreferredBackend;
	TestTrue(TEXT("NVENC is passed to the encoder settings"), Preferred.IsSet() && *Preferred == EO3DVideoEncoderBackend::NVENC);

	Component->EncoderBackend = EO3DVideoCaptureEncoderBackend::LibVpx;
	Component->Codec = EO3DVideoCaptureCodec::VP9;
	const FO3DVideoEncodingSettings LibVpxSettings = FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component);
	TestTrue(TEXT("LibVpx is passed to the encoder settings"), LibVpxSettings.PreferredBackend.IsSet() && *LibVpxSettings.PreferredBackend == EO3DVideoEncoderBackend::LibVpx);
	TestTrue(TEXT("VP9 is passed as VP9"), LibVpxSettings.Codec == EO3DVideoCodec::VP9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCaptureDefaultCodecTest, "Open3DBroadcast.Video.CaptureComponent.DefaultsToVP8", O3DB_TEST_FLAGS)
bool FO3DVideoCaptureDefaultCodecTest::RunTest(const FString& Parameters)
{
	// The maintainer, 2026-12-02 (ADR 0016 amendment): VP8 by default, H.264 only when chosen.
	UO3DSenderVideoCaptureComponent* Component = NewObject<UO3DSenderVideoCaptureComponent>();
	TestEqual(TEXT("Codec is VP8 by default"), Component->Codec, EO3DVideoCaptureCodec::VP8);
	TestEqual(TEXT("The stats report VP8 before a stream binds"), Component->GetCaptureStats().Codec, EO3DVideoCaptureCodec::VP8);
	TestTrue(TEXT("VP8 is passed to the encoder settings"), FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component).Codec == EO3DVideoCodec::VP8);
	TestEqual(TEXT("A default stats struct says VP8"), FO3DVideoCaptureStats().Codec, EO3DVideoCaptureCodec::VP8);

	Component->Codec = EO3DVideoCaptureCodec::H264;
	TestTrue(TEXT("H.264 when chosen"), FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component).Codec == EO3DVideoCodec::H264);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
