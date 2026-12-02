// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/*
 * Pixel layouts between Electra's decoder, the receiver seam and the display (ADR 0016 items 8
 * and 10). Pure functions on CPU buffers, so they are tested without a GPU.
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
	 * delivers them) to BGRA, 4 bytes a pixel, Frame.Width * 4 bytes a row. BT.709 limited range,
	 * the matrix of HD H.264 streams. False, and OutBgra empty, when the planes are smaller than
	 * the strides and size say.
	 */
	OPEN3DVIDEO_API bool I420ToBgra(const FO3DDecodedVideoFrame& Frame, TArray<uint8>& OutBgra);
}
