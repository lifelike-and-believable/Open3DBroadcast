// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DBuildFlags).

#include "WebRTCVideo.h"

namespace WebRTCVideo
{
	bool ParseCodecChoice(const FString& Value, ECodecChoice& OutChoice)
	{
		const FString Trimmed = Value.TrimStartAndEnd();
		OutChoice = ECodecChoice::Auto;
		if (Trimmed.IsEmpty() || Trimmed.Equals(TEXT("auto"), ESearchCase::IgnoreCase))
		{
			return true;
		}
		if (Trimmed.Equals(TEXT("h264"), ESearchCase::IgnoreCase))
		{
			OutChoice = ECodecChoice::H264;
			return true;
		}
		if (Trimmed.Equals(TEXT("vp8"), ESearchCase::IgnoreCase))
		{
			OutChoice = ECodecChoice::VP8;
			return true;
		}
		if (Trimmed.Equals(TEXT("vp9"), ESearchCase::IgnoreCase))
		{
			OutChoice = ECodecChoice::VP9;
			return true;
		}
		if (Trimmed.Equals(TEXT("av1"), ESearchCase::IgnoreCase))
		{
			OutChoice = ECodecChoice::AV1;
			return true;
		}
		return false;
	}

	LkVideoCodec ToLkCodec(EO3DVideoCodec Codec)
	{
		switch (Codec)
		{
		case EO3DVideoCodec::H264: return LkVideoCodecH264;
		case EO3DVideoCodec::AV1: return LkVideoCodecAV1;
		case EO3DVideoCodec::VP9: return LkVideoCodecVP9;
		default: return LkVideoCodecVP8;
		}
	}

	bool FromLkCodec(LkVideoCodec Codec, EO3DVideoCodec& OutCodec)
	{
		switch (Codec)
		{
		case LkVideoCodecH264: OutCodec = EO3DVideoCodec::H264; return true;
		case LkVideoCodecAV1: OutCodec = EO3DVideoCodec::AV1; return true;
		case LkVideoCodecVP9: OutCodec = EO3DVideoCodec::VP9; return true;
		case LkVideoCodecVP8: OutCodec = EO3DVideoCodec::VP8; return true;
		default: return false;
		}
	}

	const TCHAR* LexCodec(EO3DVideoCodec Codec)
	{
		switch (Codec)
		{
		case EO3DVideoCodec::H264: return TEXT("H.264");
		case EO3DVideoCodec::AV1: return TEXT("AV1");
		case EO3DVideoCodec::VP9: return TEXT("VP9");
		default: return TEXT("VP8");
		}
	}

	namespace
	{
		// libyuv's BT.601 limited-range integer coefficients (row_common.cc, RGBToY / RGBToU / RGBToV).
		FORCEINLINE uint8 RgbToY(int32 R, int32 G, int32 B)
		{
			return static_cast<uint8>(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
		}

		FORCEINLINE uint8 RgbToU(int32 R, int32 G, int32 B)
		{
			return static_cast<uint8>(((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128);
		}

		FORCEINLINE uint8 RgbToV(int32 R, int32 G, int32 B)
		{
			return static_cast<uint8>(((112 * R - 94 * G - 18 * B + 128) >> 8) + 128);
		}
	}

	bool ConvertBgraToI420(const uint8* Bgra, int32 BgraStride, int32 Width, int32 Height, const LkI420PlanesMut& Dst)
	{
		const int32 ChromaWidth = (Width + 1) / 2;
		if (!Bgra || Width <= 0 || Height <= 0 || BgraStride < Width * 4
			|| !Dst.y || !Dst.u || !Dst.v
			|| static_cast<int32>(Dst.width) != Width || static_cast<int32>(Dst.height) != Height
			|| static_cast<int32>(Dst.stride_y) < Width
			|| static_cast<int32>(Dst.stride_u) < ChromaWidth || static_cast<int32>(Dst.stride_v) < ChromaWidth)
		{
			return false;
		}

		for (int32 Row = 0; Row < Height; ++Row)
		{
			const uint8* Src = Bgra + static_cast<int64>(Row) * BgraStride;
			uint8* YRow = Dst.y + static_cast<int64>(Row) * Dst.stride_y;
			for (int32 Col = 0; Col < Width; ++Col)
			{
				YRow[Col] = RgbToY(Src[Col * 4 + 2], Src[Col * 4 + 1], Src[Col * 4 + 0]);
			}
		}

		for (int32 Row = 0; Row < Height; Row += 2)
		{
			const int32 Row1 = FMath::Min(Row + 1, Height - 1);
			const uint8* Src0 = Bgra + static_cast<int64>(Row) * BgraStride;
			const uint8* Src1 = Bgra + static_cast<int64>(Row1) * BgraStride;
			uint8* URow = Dst.u + static_cast<int64>(Row / 2) * Dst.stride_u;
			uint8* VRow = Dst.v + static_cast<int64>(Row / 2) * Dst.stride_v;
			for (int32 Col = 0; Col < Width; Col += 2)
			{
				const int32 Col1 = FMath::Min(Col + 1, Width - 1);
				const int32 B = (Src0[Col * 4 + 0] + Src0[Col1 * 4 + 0] + Src1[Col * 4 + 0] + Src1[Col1 * 4 + 0] + 2) / 4;
				const int32 G = (Src0[Col * 4 + 1] + Src0[Col1 * 4 + 1] + Src1[Col * 4 + 1] + Src1[Col1 * 4 + 1] + 2) / 4;
				const int32 R = (Src0[Col * 4 + 2] + Src0[Col1 * 4 + 2] + Src1[Col * 4 + 2] + Src1[Col1 * 4 + 2] + 2) / 4;
				URow[Col / 2] = RgbToU(R, G, B);
				VRow[Col / 2] = RgbToV(R, G, B);
			}
		}
		return true;
	}

	namespace
	{
		void CopyPlane(const uint8* Src, uint32 SrcStride, int32 RowBytes, int32 Rows, TArray<uint8>& Out)
		{
			Out.SetNumUninitialized(RowBytes * Rows);
			for (int32 Row = 0; Row < Rows; ++Row)
			{
				FMemory::Memcpy(Out.GetData() + static_cast<int64>(Row) * RowBytes, Src + static_cast<int64>(Row) * SrcStride, RowBytes);
			}
		}
	}

	bool CopyI420Frame(const LkVideoFrameI420& Frame, FO3DDecodedVideoFrame& Out)
	{
		// The sizes come from a remote peer's stream through libwebrtc's decoder, so they are
		// checked before any allocation or copy.
		const int32 Width = static_cast<int32>(FMath::Min<uint32>(Frame.width, MAX_int32));
		const int32 Height = static_cast<int32>(FMath::Min<uint32>(Frame.height, MAX_int32));
		if (Width <= 0 || Height <= 0 || Width > MaxReceiveFrameSide || Height > MaxReceiveFrameSide
			|| !Frame.y || !Frame.u || !Frame.v)
		{
			return false;
		}
		const int32 ChromaWidth = (Width + 1) / 2;
		const int32 ChromaHeight = (Height + 1) / 2;
		if (Frame.stride_y < static_cast<uint32>(Width) || Frame.stride_u < static_cast<uint32>(ChromaWidth) || Frame.stride_v < static_cast<uint32>(ChromaWidth))
		{
			return false;
		}

		Out.Format = EO3DDecodedVideoFormat::I420;
		Out.Width = Width;
		Out.Height = Height;
		Out.StrideY = Width;
		Out.StrideU = ChromaWidth;
		Out.StrideV = ChromaWidth;
		CopyPlane(Frame.y, Frame.stride_y, Width, Height, Out.PlaneY);
		CopyPlane(Frame.u, Frame.stride_u, ChromaWidth, ChromaHeight, Out.PlaneU);
		CopyPlane(Frame.v, Frame.stride_v, ChromaWidth, ChromaHeight, Out.PlaneV);
		return true;
	}
}

#endif // O3D_WITH_TRANSPORT_WEBRTC
