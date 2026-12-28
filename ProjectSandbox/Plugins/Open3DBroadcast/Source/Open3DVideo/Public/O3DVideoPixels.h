// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/*
 * Pixel layouts between the capture and LibVpx's encoder, and between the decoders, the receiver
 * seam and the display (ADR 0016 items 8 and 10). Pure functions on CPU buffers, so they are
 * tested without a GPU.
 */
namespace O3DVideo
{
	/**
	 * One NV12 picture in a single buffer, as Media Foundation hands it out (IMF2DBuffer::Lock2D):
	 * PlaneHeight rows of luma, then (PlaneHeight + 1) / 2 rows of interleaved U and V samples,
	 * every row Pitch bytes. PlaneHeight is the decoded height before cropping (1088 for a 1080p
	 * H.264 stream, whose macroblocks are 16 rows).
	 */
	struct FNv12Picture
	{
		const uint8* Data = nullptr;
		int64 NumBytes = 0;
		int32 Pitch = 0;
		int32 PlaneHeight = 0;
	};

	/**
	 * Copies the Width by Height window at (CropLeft, CropTop) of Picture into OutFrame as I420:
	 * Format I420, Width and Height set, PlaneY Width bytes a row, PlaneU and PlaneV (Width + 1) / 2
	 * bytes a row and (Height + 1) / 2 rows, the strides set to those widths. The other fields of
	 * OutFrame are left as they are. False, and OutFrame unchanged, when the window does not fit
	 * the buffer, a size is not positive or a crop offset is odd (4:2:0 chroma covers two pixels).
	 */
	OPEN3DVIDEO_API bool Nv12ToI420(const FNv12Picture& Picture, int32 CropLeft, int32 CropTop, int32 Width, int32 Height, FO3DDecodedVideoFrame& OutFrame);

	/**
	 * Converts an I420 frame (Frame.Format I420, planes as Nv12ToI420 writes them or as WebRTC
	 * delivers them) to BGRA, 4 bytes a pixel, Frame.Width * 4 bytes a row. BT.601 limited range
	 * at every size: VP8 allows no other matrix (RFC 6386 section 9.2), and the senders that
	 * convert for themselves use it too (libwebrtc's libyuv, NVENC given BGRA). False, and OutBgra empty, when the planes are smaller than
	 * the strides and size say.
	 */
	OPEN3DVIDEO_API bool I420ToBgra(const FO3DDecodedVideoFrame& Frame, TArray<uint8>& OutBgra);

	/**
	 * Converts a CpuBgra frame to tightly packed I420 in one buffer, the layout LibVpx's encoders
	 * read (VideoEncoderLibVpxVP8.hpp, SendFrame): Width * Height bytes of Y, then U and then V,
	 * each (Width + 1) / 2 by (Height + 1) / 2 bytes. BT.601 limited range, the inverse of
	 * I420ToBgra; each chroma sample is taken from the average of its 2 by 2 pixels (fewer at an
	 * odd right or bottom edge). Alpha is ignored. False, and OutI420 empty, when Frame is not a
	 * valid CpuBgra frame.
	 */
	OPEN3DVIDEO_API bool BgraToI420(const FO3DVideoFrame& Frame, TArray<uint8>& OutI420);
}
