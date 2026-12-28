// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * When UO3DSenderVideoCaptureComponent takes a frame (ADR 0016 item 9): at most TargetFps a
 * second, on the sender clock (FPlatformTime::Seconds, ADR 0008 item 7). The capture runs from the
 * core ticker, once per engine frame, so a frame is due at the first tick at or after its time.
 * After a stall of more than one interval the schedule restarts from that tick, so a stall never
 * turns into a burst of captures. Not thread-safe: the game thread owns it.
 */
class OPEN3DVIDEO_API FO3DVideoCapturePacer
{
public:
	/** Frames per second, clamped to [1, 240]. Takes effect from the next capture. */
	void SetTargetFps(double InTargetFps);
	double GetTargetFps() const { return TargetFps; }

	/** True when a frame is due at NowSec; then the next one is due one interval later. */
	bool TryCapture(double NowSec);

	/** Forgets the schedule: the next TryCapture captures. */
	void Reset();

private:
	double TargetFps = 30.0;
	double NextDueSec = 0.0;
	bool bStarted = false;
};

namespace O3DVideo
{
	/**
	 * The capture slot a new frame goes to (ADR 0016 item 9, bounded frames in flight): the first
	 * slot that is not busy, a new slot when all NumSlots are busy and NumSlots < MaxSlots, or
	 * INDEX_NONE when MaxSlots frames are in flight, and the new frame is dropped (the newest
	 * frame is the one dropped, so the encoder finishes what it has in order).
	 */
	OPEN3DVIDEO_API int32 PickCaptureSlot(TConstArrayView<bool> SlotBusy, int32 MaxSlots);

	/**
	 * Whether the capture must sRGB encode the source on its way into the BGRA frame: video is
	 * gamma encoded, and a render target holds linear values unless its display gamma says
	 * otherwise (UTextureRenderTarget2D::GetDisplayGamma, 1 by default).
	 *
	 * bIsCaptureFormat: the source is PF_B8G8R8A8, so its bytes are copied as stored; any other
	 * format is sampled, and sampling an sRGB texture gives linear values.
	 * bIsSrgbTexture: the source has ETextureCreateFlags::SRGB, so its bytes are encoded.
	 * bIsGammaEncodedTarget: the source is a render target with a display gamma other than 1.
	 */
	OPEN3DVIDEO_API bool NeedsSrgbEncode(bool bIsCaptureFormat, bool bIsSrgbTexture, bool bIsGammaEncodedTarget);
}
