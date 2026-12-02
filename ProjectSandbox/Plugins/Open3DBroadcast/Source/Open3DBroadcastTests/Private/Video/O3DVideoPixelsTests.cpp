// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The pixel conversions between Electra's decoder and the display (ADR 0016 items 8 and 10,
// WP-V4), on CPU buffers: NV12 as Media Foundation's IMF2DBuffer::Lock2D hands it out (padded
// rows, luma plane taller than the picture, chroma interleaved) to cropped I420, and I420 to BGRA;
// and the capture's BGRA to the packed I420 LibVpx's encoders read (WP-VC2).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoPixels.h"

namespace O3DVideoPixelsTests
{
	/**
	 * A 4-row NV12 plane (as for a picture of 2 or 3 rows coded in whole macroblocks), Pitch 8 with
	 * 2 bytes of row padding: luma 10 * row + column, U 100 + 10 * row + sample, V 200 + 10 * row + sample.
	 */
	struct FNv12Buffer
	{
		static constexpr int32 Pitch = 8;
		static constexpr int32 PlaneHeight = 4;
		TArray<uint8> Bytes;

		FNv12Buffer()
		{
			Bytes.Init(0xEE, Pitch * PlaneHeight + Pitch * (PlaneHeight / 2));
			for (int32 Row = 0; Row < PlaneHeight; ++Row)
			{
				for (int32 Column = 0; Column < 6; ++Column)
				{
					Bytes[Row * Pitch + Column] = static_cast<uint8>(10 * Row + Column);
				}
			}
			for (int32 Row = 0; Row < PlaneHeight / 2; ++Row)
			{
				for (int32 Sample = 0; Sample < 3; ++Sample)
				{
					Bytes[Pitch * PlaneHeight + Row * Pitch + 2 * Sample] = static_cast<uint8>(100 + 10 * Row + Sample);
					Bytes[Pitch * PlaneHeight + Row * Pitch + 2 * Sample + 1] = static_cast<uint8>(200 + 10 * Row + Sample);
				}
			}
		}

		O3DVideo::FNv12Picture Picture() const
		{
			O3DVideo::FNv12Picture Picture;
			Picture.Data = Bytes.GetData();
			Picture.NumBytes = Bytes.Num();
			Picture.Pitch = Pitch;
			Picture.PlaneHeight = PlaneHeight;
			return Picture;
		}
	};

	FO3DDecodedVideoFrame MakeI420(int32 Width, int32 Height, uint8 Y, uint8 U, uint8 V)
	{
		FO3DDecodedVideoFrame Frame;
		Frame.Format = EO3DDecodedVideoFormat::I420;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideY = Width;
		Frame.StrideU = (Width + 1) / 2;
		Frame.StrideV = (Width + 1) / 2;
		Frame.PlaneY.Init(Y, Width * Height);
		Frame.PlaneU.Init(U, Frame.StrideU * ((Height + 1) / 2));
		Frame.PlaneV.Init(V, Frame.StrideV * ((Height + 1) / 2));
		return Frame;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoNv12ToI420Test, "Open3DBroadcast.Video.Pixels.Nv12ToI420CropsAndDeinterleaves", O3DB_TEST_FLAGS)
bool FO3DVideoNv12ToI420Test::RunTest(const FString& Parameters)
{
	using namespace O3DVideoPixelsTests;
	const FNv12Buffer Buffer;

	// The display window at the top left, shorter than the plane (1080 rows of a 1088-row plane).
	FO3DDecodedVideoFrame Frame;
	TestTrue(TEXT("Converted"), O3DVideo::Nv12ToI420(Buffer.Picture(), 0, 0, 4, 2, Frame));
	TestEqual(TEXT("Format"), static_cast<int32>(Frame.Format), static_cast<int32>(EO3DDecodedVideoFormat::I420));
	TestTrue(TEXT("Size"), Frame.Width == 4 && Frame.Height == 2);
	TestTrue(TEXT("Strides are the widths"), Frame.StrideY == 4 && Frame.StrideU == 2 && Frame.StrideV == 2);
	TestTrue(TEXT("Luma without the row padding"), Frame.PlaneY == TArray<uint8>({ 0, 1, 2, 3, 10, 11, 12, 13 }));
	TestTrue(TEXT("U from the even bytes"), Frame.PlaneU == TArray<uint8>({ 100, 101 }));
	TestTrue(TEXT("V from the odd bytes"), Frame.PlaneV == TArray<uint8>({ 200, 201 }));

	// A window at an even offset, and an odd width whose last chroma sample covers one pixel.
	FO3DDecodedVideoFrame Cropped;
	TestTrue(TEXT("Converted with a crop"), O3DVideo::Nv12ToI420(Buffer.Picture(), 2, 2, 3, 2, Cropped));
	TestTrue(TEXT("Cropped luma"), Cropped.PlaneY == TArray<uint8>({ 22, 23, 24, 32, 33, 34 }));
	TestTrue(TEXT("Cropped U, two samples for three pixels"), Cropped.PlaneU == TArray<uint8>({ 111, 112 }) && Cropped.StrideU == 2);
	TestTrue(TEXT("Cropped V"), Cropped.PlaneV == TArray<uint8>({ 211, 212 }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoNv12ToI420RejectTest, "Open3DBroadcast.Video.Pixels.Nv12ToI420RejectsBadWindows", O3DB_TEST_FLAGS)
bool FO3DVideoNv12ToI420RejectTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoPixelsTests;
	const FNv12Buffer Buffer;
	FO3DDecodedVideoFrame Frame;
	Frame.Width = -1;

	TestFalse(TEXT("An odd crop offset"), O3DVideo::Nv12ToI420(Buffer.Picture(), 1, 0, 2, 2, Frame));
	TestFalse(TEXT("Taller than the plane"), O3DVideo::Nv12ToI420(Buffer.Picture(), 0, 2, 4, 4, Frame));
	TestFalse(TEXT("Wider than the pitch"), O3DVideo::Nv12ToI420(Buffer.Picture(), 4, 0, 6, 2, Frame));
	TestFalse(TEXT("An empty window"), O3DVideo::Nv12ToI420(Buffer.Picture(), 0, 0, 0, 2, Frame));
	O3DVideo::FNv12Picture Short = Buffer.Picture();
	Short.NumBytes -= 1;
	TestFalse(TEXT("A buffer one byte short of the last chroma row"), O3DVideo::Nv12ToI420(Short, 0, 0, 8, 4, Frame));
	O3DVideo::FNv12Picture Empty;
	TestFalse(TEXT("No buffer"), O3DVideo::Nv12ToI420(Empty, 0, 0, 2, 2, Frame));
	TestTrue(TEXT("The frame is left as it was"), Frame.Width == -1 && Frame.PlaneY.Num() == 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoI420ToBgraTest, "Open3DBroadcast.Video.Pixels.I420ToBgraLimitedRange", O3DB_TEST_FLAGS)
bool FO3DVideoI420ToBgraTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoPixelsTests;
	TArray<uint8> Bgra;
	TestTrue(TEXT("Black converted"), O3DVideo::I420ToBgra(MakeI420(3, 3, 16, 128, 128), Bgra));
	TestEqual(TEXT("Width * Height * 4 bytes"), Bgra.Num(), 36);
	TestTrue(TEXT("Y 16 is black, opaque"), Bgra[0] == 0 && Bgra[1] == 0 && Bgra[2] == 0 && Bgra[3] == 255);

	O3DVideo::I420ToBgra(MakeI420(2, 2, 235, 128, 128), Bgra);
	TestTrue(TEXT("Y 235 is white"), Bgra[0] == 255 && Bgra[1] == 255 && Bgra[2] == 255);
	O3DVideo::I420ToBgra(MakeI420(2, 2, 255, 128, 128), Bgra);
	TestTrue(TEXT("Above 235 clamps"), Bgra[0] == 255 && Bgra[1] == 255 && Bgra[2] == 255);
	// BT.709 limited-range red (Y 63, Cb 102, Cr 240): R saturates, G and B stay near 0.
	O3DVideo::I420ToBgra(MakeI420(2, 2, 63, 102, 240), Bgra);
	TestTrue(TEXT("Red"), Bgra[0] == 0 && Bgra[1] <= 2 && Bgra[2] == 255);

	FO3DDecodedVideoFrame Short = MakeI420(4, 4, 16, 128, 128);
	Short.PlaneV.SetNum(3);
	TestFalse(TEXT("A plane smaller than its stride and size say"), O3DVideo::I420ToBgra(Short, Bgra));
	TestEqual(TEXT("Nothing written"), Bgra.Num(), 0);
	FO3DDecodedVideoFrame Texture = MakeI420(2, 2, 16, 128, 128);
	Texture.Format = EO3DDecodedVideoFormat::Nv12Texture;
	TestFalse(TEXT("Not an I420 frame"), O3DVideo::I420ToBgra(Texture, Bgra));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoBgraToI420Test, "Open3DBroadcast.Video.Pixels.BgraToI420LimitedRange", O3DB_TEST_FLAGS)
bool FO3DVideoBgraToI420Test::RunTest(const FString& Parameters)
{
	// A CPU frame of Width by Height pixels, each row padded by 8 bytes, every pixel (R, G, B).
	const auto MakeFrame = [](int32 Width, int32 Height, uint8 R, uint8 G, uint8 B)
	{
		FO3DVideoFrame Frame;
		Frame.Storage = EO3DVideoFrameStorage::CpuBgra;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideBytes = Width * 4 + 8;
		Frame.Bgra.Init(0x55, Frame.StrideBytes * Height);
		for (int32 Row = 0; Row < Height; ++Row)
		{
			for (int32 Column = 0; Column < Width; ++Column)
			{
				uint8* Pixel = Frame.Bgra.GetData() + Row * Frame.StrideBytes + Column * 4;
				Pixel[0] = B;
				Pixel[1] = G;
				Pixel[2] = R;
				Pixel[3] = 0;
			}
		}
		return Frame;
	};
	// Y, U, V of a uniform 2x2 frame of (R, G, B): BT.709 limited range, the values I420ToBgra
	// takes back to the colour (its test reads Y 63, Cb 102, Cr 240 as red).
	const auto Yuv = [this, &MakeFrame](const TCHAR* What, uint8 R, uint8 G, uint8 B, uint8 Y, uint8 U, uint8 V)
	{
		TArray<uint8> I420;
		if (TestTrue(What, O3DVideo::BgraToI420(MakeFrame(2, 2, R, G, B), I420)) && TestEqual(TEXT("4 Y, 1 U, 1 V"), I420.Num(), 6))
		{
			TestTrue(FString::Printf(TEXT("%s: Y %d U %d V %d"), What, I420[0], I420[4], I420[5]),
				I420[0] == Y && I420[3] == Y && I420[4] == U && I420[5] == V);
		}
	};
	Yuv(TEXT("Black"), 0, 0, 0, 16, 128, 128);
	Yuv(TEXT("White"), 255, 255, 255, 235, 128, 128);
	Yuv(TEXT("Grey"), 128, 128, 128, 126, 128, 128);
	Yuv(TEXT("Red"), 255, 0, 0, 63, 102, 240);
	Yuv(TEXT("Green"), 0, 255, 0, 172, 42, 26);
	Yuv(TEXT("Blue"), 0, 0, 255, 32, 240, 118);

	// Red over blue, two rows each: a chroma sample averages its 2x2 block.
	FO3DVideoFrame Mixed = MakeFrame(2, 2, 255, 0, 0);
	for (int32 Column = 0; Column < 2; ++Column)
	{
		uint8* Pixel = Mixed.Bgra.GetData() + Mixed.StrideBytes + Column * 4;
		Pixel[0] = 255;
		Pixel[2] = 0;
	}
	TArray<uint8> I420;
	O3DVideo::BgraToI420(Mixed, I420);
	TestTrue(TEXT("Red rows keep red luma, blue rows blue"), I420[0] == 63 && I420[1] == 63 && I420[2] == 32 && I420[3] == 32);
	TestTrue(TEXT("Chroma of the average (128, 0, 128)"), I420[4] == 171 && I420[5] == 179);

	// Odd sizes: chroma is (Width + 1) / 2 by (Height + 1) / 2, packed with no padding.
	TestTrue(TEXT("3x3 converted"), O3DVideo::BgraToI420(MakeFrame(3, 3, 255, 255, 255), I420));
	TestEqual(TEXT("9 Y, 4 U, 4 V"), I420.Num(), 17);
	TestTrue(TEXT("The edge samples are white too"), I420[8] == 235 && I420[12] == 128 && I420[16] == 128);

	FO3DVideoFrame Gpu;
	Gpu.Width = 2;
	Gpu.Height = 2;
	TestFalse(TEXT("A GPU frame is not converted"), O3DVideo::BgraToI420(Gpu, I420));
	TestEqual(TEXT("Nothing written"), I420.Num(), 0);
	FO3DVideoFrame Short = MakeFrame(2, 2, 0, 0, 0);
	Short.Bgra.SetNum(8);
	TestFalse(TEXT("A buffer smaller than its stride and size say"), O3DVideo::BgraToI420(Short, I420));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
