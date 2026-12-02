// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The pixel conversions between Electra's decoder and the display (ADR 0016 items 8 and 10,
// WP-V4), on CPU buffers: NV12 as Media Foundation's IMF2DBuffer::Lock2D hands it out (padded
// rows, luma plane taller than the picture, chroma interleaved) to cropped I420, and I420 to BGRA.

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

#endif // WITH_DEV_AUTOMATION_TESTS
