// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoPixels.h"

bool O3DVideo::Nv12ToI420(const FNv12Picture& Picture, int32 CropLeft, int32 CropTop, int32 Width, int32 Height, FO3DDecodedVideoFrame& OutFrame)
{
	if (Picture.Data == nullptr || Picture.Pitch <= 0 || Picture.PlaneHeight <= 0 || Width <= 0 || Height <= 0
		|| CropLeft < 0 || CropTop < 0 || (CropLeft % 2) != 0 || (CropTop % 2) != 0)
	{
		return false;
	}
	const int32 ChromaWidth = (Width + 1) / 2;
	const int32 ChromaHeight = (Height + 1) / 2;
	const int64 Pitch = Picture.Pitch;
	const int64 ChromaOffset = Pitch * Picture.PlaneHeight;
	const int64 ChromaRows = (Picture.PlaneHeight + 1) / 2;
	if (static_cast<int64>(CropTop) + Height > Picture.PlaneHeight
		|| CropTop / 2 + ChromaHeight > ChromaRows
		|| static_cast<int64>(CropLeft) + 2 * ChromaWidth > Pitch)
	{
		return false;
	}
	// The last byte read is the end of the window's last chroma row.
	const int64 LastChromaRowStart = ChromaOffset + (CropTop / 2 + ChromaHeight - 1) * Pitch + CropLeft;
	if (LastChromaRowStart + 2 * ChromaWidth > Picture.NumBytes)
	{
		return false;
	}

	OutFrame.Format = EO3DDecodedVideoFormat::I420;
	OutFrame.Width = Width;
	OutFrame.Height = Height;
	OutFrame.StrideY = Width;
	OutFrame.StrideU = ChromaWidth;
	OutFrame.StrideV = ChromaWidth;
	OutFrame.PlaneY.SetNumUninitialized(Width * Height);
	OutFrame.PlaneU.SetNumUninitialized(ChromaWidth * ChromaHeight);
	OutFrame.PlaneV.SetNumUninitialized(ChromaWidth * ChromaHeight);

	for (int32 Row = 0; Row < Height; ++Row)
	{
		FMemory::Memcpy(OutFrame.PlaneY.GetData() + Row * Width, Picture.Data + (CropTop + Row) * Pitch + CropLeft, Width);
	}
	for (int32 Row = 0; Row < ChromaHeight; ++Row)
	{
		const uint8* Source = Picture.Data + ChromaOffset + (CropTop / 2 + Row) * Pitch + CropLeft;
		uint8* U = OutFrame.PlaneU.GetData() + Row * ChromaWidth;
		uint8* V = OutFrame.PlaneV.GetData() + Row * ChromaWidth;
		for (int32 Column = 0; Column < ChromaWidth; ++Column)
		{
			U[Column] = Source[2 * Column];
			V[Column] = Source[2 * Column + 1];
		}
	}
	return true;
}

bool O3DVideo::I420ToBgra(const FO3DDecodedVideoFrame& Frame, TArray<uint8>& OutBgra)
{
	OutBgra.Reset();
	const int32 Width = Frame.Width;
	const int32 Height = Frame.Height;
	const int32 ChromaWidth = (Width + 1) / 2;
	const int32 ChromaHeight = (Height + 1) / 2;
	if (Frame.Format != EO3DDecodedVideoFormat::I420 || Width <= 0 || Height <= 0
		|| Frame.StrideY < Width || Frame.StrideU < ChromaWidth || Frame.StrideV < ChromaWidth
		|| static_cast<int64>(Frame.PlaneY.Num()) < static_cast<int64>(Frame.StrideY) * (Height - 1) + Width
		|| static_cast<int64>(Frame.PlaneU.Num()) < static_cast<int64>(Frame.StrideU) * (ChromaHeight - 1) + ChromaWidth
		|| static_cast<int64>(Frame.PlaneV.Num()) < static_cast<int64>(Frame.StrideV) * (ChromaHeight - 1) + ChromaWidth)
	{
		return false;
	}

	OutBgra.SetNumUninitialized(Width * Height * 4);
	for (int32 Row = 0; Row < Height; ++Row)
	{
		const uint8* Y = Frame.PlaneY.GetData() + Row * Frame.StrideY;
		const uint8* U = Frame.PlaneU.GetData() + (Row / 2) * Frame.StrideU;
		const uint8* V = Frame.PlaneV.GetData() + (Row / 2) * Frame.StrideV;
		uint8* Out = OutBgra.GetData() + Row * Width * 4;
		for (int32 Column = 0; Column < Width; ++Column)
		{
			// BT.709 limited range in 8.8 fixed point: 1.164 (Y), 1.793 (R from V), 0.213 and
			// 0.533 (G from U and V), 2.112 (B from U).
			const int32 C = 298 * (static_cast<int32>(Y[Column]) - 16);
			const int32 D = static_cast<int32>(U[Column / 2]) - 128;
			const int32 E = static_cast<int32>(V[Column / 2]) - 128;
			Out[Column * 4 + 0] = static_cast<uint8>(FMath::Clamp((C + 541 * D + 128) >> 8, 0, 255));
			Out[Column * 4 + 1] = static_cast<uint8>(FMath::Clamp((C - 55 * D - 136 * E + 128) >> 8, 0, 255));
			Out[Column * 4 + 2] = static_cast<uint8>(FMath::Clamp((C + 459 * E + 128) >> 8, 0, 255));
			Out[Column * 4 + 3] = 255;
		}
	}
	return true;
}

bool O3DVideo::BgraToI420(const FO3DVideoFrame& Frame, TArray<uint8>& OutI420)
{
	OutI420.Reset();
	if (Frame.Storage != EO3DVideoFrameStorage::CpuBgra || !Frame.IsValid())
	{
		return false;
	}
	const int32 Width = Frame.Width;
	const int32 Height = Frame.Height;
	const int32 ChromaWidth = (Width + 1) / 2;
	const int32 ChromaHeight = (Height + 1) / 2;
	const int64 LumaBytes = static_cast<int64>(Width) * Height;
	const int64 ChromaBytes = static_cast<int64>(ChromaWidth) * ChromaHeight;
	OutI420.SetNumUninitialized(LumaBytes + 2 * ChromaBytes);
	uint8* const PlaneY = OutI420.GetData();
	uint8* const PlaneU = PlaneY + LumaBytes;
	uint8* const PlaneV = PlaneU + ChromaBytes;
	const uint8* const Bgra = Frame.Bgra.GetData();
	const int64 Stride = Frame.StrideBytes;

	// BT.709 limited range in 8.8 fixed point, the inverse of I420ToBgra: Y from 0.1826 R,
	// 0.6142 G, 0.0620 B; U from -0.1006 R, -0.3386 G, 0.4392 B; V from 0.4392 R, -0.3989 G,
	// -0.0403 B. The U and V weights are rounded to sum to 0, so grey stays at 128.
	for (int32 Row = 0; Row < Height; ++Row)
	{
		const uint8* Source = Bgra + Row * Stride;
		uint8* Y = PlaneY + static_cast<int64>(Row) * Width;
		for (int32 Column = 0; Column < Width; ++Column)
		{
			const int32 B = Source[Column * 4 + 0];
			const int32 G = Source[Column * 4 + 1];
			const int32 R = Source[Column * 4 + 2];
			Y[Column] = static_cast<uint8>(((47 * R + 157 * G + 16 * B + 128) >> 8) + 16);
		}
	}
	for (int32 ChromaRow = 0; ChromaRow < ChromaHeight; ++ChromaRow)
	{
		const int32 Top = 2 * ChromaRow;
		const int32 Rows = Top + 1 < Height ? 2 : 1;
		uint8* U = PlaneU + static_cast<int64>(ChromaRow) * ChromaWidth;
		uint8* V = PlaneV + static_cast<int64>(ChromaRow) * ChromaWidth;
		for (int32 ChromaColumn = 0; ChromaColumn < ChromaWidth; ++ChromaColumn)
		{
			const int32 Left = 2 * ChromaColumn;
			const int32 Columns = Left + 1 < Width ? 2 : 1;
			int32 SumB = 0;
			int32 SumG = 0;
			int32 SumR = 0;
			for (int32 DY = 0; DY < Rows; ++DY)
			{
				const uint8* Source = Bgra + (Top + DY) * Stride + Left * 4;
				for (int32 DX = 0; DX < Columns; ++DX)
				{
					SumB += Source[DX * 4 + 0];
					SumG += Source[DX * 4 + 1];
					SumR += Source[DX * 4 + 2];
				}
			}
			const int32 Count = Rows * Columns;
			const int32 B = (SumB + Count / 2) / Count;
			const int32 G = (SumG + Count / 2) / Count;
			const int32 R = (SumR + Count / 2) / Count;
			U[ChromaColumn] = static_cast<uint8>(((-26 * R - 86 * G + 112 * B + 128) >> 8) + 128);
			V[ChromaColumn] = static_cast<uint8>(((112 * R - 102 * G - 10 * B + 128) >> 8) + 128);
		}
	}
	return true;
}
