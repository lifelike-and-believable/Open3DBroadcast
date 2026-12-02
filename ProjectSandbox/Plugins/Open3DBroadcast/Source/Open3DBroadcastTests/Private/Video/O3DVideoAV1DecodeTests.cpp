// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// AV1 receive (WP-VC5, ADR 0016 item 6): which backend the decoder factory picks, what each
// engine version can offer, and a real decode of a tiny embedded AV1 stream wherever this run has
// an AV1 decoder (UE 5.8's Electra decoder runs under NullRHI; NVDEC needs an NVIDIA RHI, so on
// CI it is a desk check).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"
#include "Modules/ModuleManager.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoDecoderBackends.h"

namespace O3DVideoAV1DecodeTests
{
	/*
	 * Two temporal units of a 64x48 stream of one flat colour, Y 110, U 163, V 97 (BT.601 of
	 * RGB 0x3C78B4), in the low-overhead OBU format: a key frame with its sequence header, then an
	 * inter frame. Encoded with libaom (BSD-2-Clause):
	 *   ffmpeg -f lavfi -i "color=c=0x3C78B4:s=64x48:r=30" -frames:v 2 -pix_fmt yuv420p
	 *          -c:v libaom-av1 -cpu-used 8 -crf 30 -usage realtime -f obu tiny.obu
	 * AV1 decoding is exact (AV1 spec 7), so every conforming decoder gives these samples.
	 */
	const TArray<uint8> KeyTemporalUnit = {
		0x12, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x02, 0xAF, 0xF7, 0x9B, 0x5F, 0x20, 0x08, 0x32, 0x1D,
		0x10, 0x00, 0x8D, 0x80, 0x08, 0x20, 0x82, 0x20, 0x00, 0x00, 0xC1, 0xB4, 0xE5, 0xC2, 0xF5, 0x7E,
		0xB0, 0xC2, 0xB6, 0x24, 0xEE, 0x63, 0xD9, 0xB7, 0xA6, 0xE6, 0x77, 0xC3, 0x80 };
	const TArray<uint8> InterTemporalUnit = {
		0x12, 0x00, 0x32, 0x12, 0x30, 0x03, 0x80, 0x80, 0xFD, 0xF8, 0x46, 0xBC, 0x00, 0x49, 0x24, 0x92,
		0x24, 0x10, 0x42, 0x00, 0x95, 0xB0 };
	constexpr int32 SampleWidth = 64;
	constexpr int32 SampleHeight = 48;

	FO3DVideoAccessUnit MakeAccessUnit(const TArray<uint8>& Data, bool bKeyframe, uint32 FrameSeq)
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.Codec = EO3DVideoCodec::AV1;
		AccessUnit.bKeyframe = bKeyframe;
		AccessUnit.bConfigIncluded = bKeyframe;
		AccessUnit.FrameSeq = FrameSeq;
		AccessUnit.Width = SampleWidth;
		AccessUnit.Height = SampleHeight;
		AccessUnit.CaptureTimeSec = 10.0 + FrameSeq;
		AccessUnit.StreamLabel = TEXT("cam");
		AccessUnit.SubjectName = TEXT("Actor");
		AccessUnit.Data = Data;
		return AccessUnit;
	}

	bool IsFlat(const TArray<uint8>& Plane, uint8 Value)
	{
		for (const uint8 Sample : Plane)
		{
			if (Sample != Value)
			{
				return false;
			}
		}
		return Plane.Num() > 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoAV1BackendOrderTest, "Open3DBroadcast.Video.AV1Decode.Backends.NvdecFirst", O3DB_TEST_FLAGS)
bool FO3DVideoAV1BackendOrderTest::RunTest(const FString& Parameters)
{
	FO3DAV1DecoderAvailability Available;
	TestTrue(TEXT("Nothing available: no decoder"), O3DVideo::ChooseAV1Decoder(Available) == EO3DAV1DecoderBackend::None);
	Available.bElectra = true;
	TestTrue(TEXT("Electra alone (UE 5.8 without NVIDIA)"), O3DVideo::ChooseAV1Decoder(Available) == EO3DAV1DecoderBackend::Electra);
	Available.bNvdec = true;
	TestTrue(TEXT("NVDEC before Electra"), O3DVideo::ChooseAV1Decoder(Available) == EO3DAV1DecoderBackend::NVDEC);
	Available.bElectra = false;
	TestTrue(TEXT("NVDEC alone (UE 5.7 on NVIDIA)"), O3DVideo::ChooseAV1Decoder(Available) == EO3DAV1DecoderBackend::NVDEC);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoAV1EngineVersionTest, "Open3DBroadcast.Video.AV1Decode.Backends.ElectraOnlyFrom58", O3DB_TEST_FLAGS)
bool FO3DVideoAV1EngineVersionTest::RunTest(const FString& Parameters)
{
	const FO3DAV1DecoderAvailability Available = O3DVideo::ProbeAV1Decoders();
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	TestFalse(TEXT("UE 5.7 has no Electra AV1 decoder"), Available.bElectra);
#else
	const FModuleManager& Modules = FModuleManager::Get();
	const bool bModulesLoaded = Modules.IsModuleLoaded(TEXT("ElectraCodecFactory")) && Modules.IsModuleLoaded(TEXT("AV1DecoderElectra"));
	TestTrue(TEXT("UE 5.8: Electra's AV1 decoder wherever its module is loaded"), Available.bElectra == bModulesLoaded);
#endif
	if (!Available.bNvdec && !Available.bElectra)
	{
		AddInfo(TEXT("No AV1 decoder in this run: AV1 streams are not decoded here"));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoAV1EmbeddedSampleTest, "Open3DBroadcast.Video.AV1Decode.Decoder.EmbeddedSample", O3DB_TEST_FLAGS)
bool FO3DVideoAV1EmbeddedSampleTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoAV1DecodeTests;
	const FO3DVideoDecoderFactoryPtr Factory = FO3DRuntimeContext::Default()->GetVideoDecoderFactory();
	if (!TestTrue(TEXT("A decoder factory on the default context"), Factory.IsValid()))
	{
		return false;
	}
	TUniquePtr<IO3DVideoDecoder> Decoder = Factory->Create(EO3DVideoCodec::AV1, EO3DVideoDecodeOutput::CpuI420);
	if (O3DVideo::ChooseAV1Decoder(O3DVideo::ProbeAV1Decoders()) == EO3DAV1DecoderBackend::None)
	{
		TestFalse(TEXT("No AV1 backend: no decoder"), Decoder.IsValid());
		AddInfo(TEXT("No AV1 decoder in this run; the real decode is a desk check"));
		return true;
	}
	if (!TestTrue(TEXT("An AV1 decoder"), Decoder.IsValid()) || !TestTrue(TEXT("It initializes"), Decoder->Initialize()))
	{
		return false;
	}

	TArray<FO3DDecodedVideoFrame> Frames;
	TestFalse(TEXT("An inter frame cannot start the stream"), Decoder->Decode(MakeAccessUnit(InterTemporalUnit, false, 0), Frames));
	TArray<uint8> NoSequenceHeader(KeyTemporalUnit);
	NoSequenceHeader.RemoveAt(2, 12);
	TestFalse(TEXT("A keyframe without a sequence header cannot start it"), Decoder->Decode(MakeAccessUnit(NoSequenceHeader, true, 1), Frames));
	TestEqual(TEXT("Nothing decoded yet"), Frames.Num(), 0);

	TestTrue(TEXT("The key frame decodes"), Decoder->Decode(MakeAccessUnit(KeyTemporalUnit, true, 2), Frames));
	TestTrue(TEXT("The inter frame decodes"), Decoder->Decode(MakeAccessUnit(InterTemporalUnit, false, 3), Frames));
	for (int32 Poll = 0; Poll < 100 && Frames.Num() < 2; ++Poll)
	{
		TestTrue(TEXT("Polling succeeds"), Decoder->PollFrames(Frames));
		FPlatformProcess::Sleep(0.01f);
	}
	if (!TestEqual(TEXT("One picture per temporal unit"), Frames.Num(), 2))
	{
		return false;
	}
	for (int32 Index = 0; Index < Frames.Num(); ++Index)
	{
		const FO3DDecodedVideoFrame& Frame = Frames[Index];
		TestTrue(TEXT("I420"), Frame.Format == EO3DDecodedVideoFormat::I420);
		TestEqual(TEXT("Width"), Frame.Width, SampleWidth);
		TestEqual(TEXT("Height"), Frame.Height, SampleHeight);
		TestEqual(TEXT("Luma plane size"), Frame.PlaneY.Num(), SampleWidth * SampleHeight);
		TestTrue(TEXT("Y is 110 everywhere"), IsFlat(Frame.PlaneY, 110));
		TestTrue(TEXT("U is 163 everywhere"), IsFlat(Frame.PlaneU, 163));
		TestTrue(TEXT("V is 97 everywhere"), IsFlat(Frame.PlaneV, 97));
		TestEqual(TEXT("Stream label carried"), Frame.StreamLabel, FString(TEXT("cam")));
		TestEqual(TEXT("Subject carried"), Frame.SubjectName, FString(TEXT("Actor")));
		TestEqual(TEXT("Capture time of its access unit, in order"), Frame.CaptureTimeSec, 12.0 + Index);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
