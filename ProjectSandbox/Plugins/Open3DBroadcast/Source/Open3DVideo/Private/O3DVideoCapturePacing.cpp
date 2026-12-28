// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoCapturePacing.h"

void FO3DVideoCapturePacer::SetTargetFps(double InTargetFps)
{
	TargetFps = FMath::Clamp(InTargetFps, 1.0, 240.0);
}

bool FO3DVideoCapturePacer::TryCapture(double NowSec)
{
	const double Interval = 1.0 / TargetFps;
	if (!bStarted)
	{
		bStarted = true;
		NextDueSec = NowSec + Interval;
		return true;
	}
	// Half a millisecond of slack: ticks land a little before or after a frame's time, and a tick
	// that is early by a hair should not push the capture a whole engine frame later.
	constexpr double SlackSec = 0.0005;
	if (NowSec + SlackSec < NextDueSec)
	{
		return false;
	}
	NextDueSec += Interval;
	if (NextDueSec <= NowSec)
	{
		NextDueSec = NowSec + Interval;
	}
	return true;
}

void FO3DVideoCapturePacer::Reset()
{
	bStarted = false;
	NextDueSec = 0.0;
}

int32 O3DVideo::PickCaptureSlot(TConstArrayView<bool> SlotBusy, int32 MaxSlots)
{
	for (int32 Index = 0; Index < SlotBusy.Num(); ++Index)
	{
		if (!SlotBusy[Index])
		{
			return Index;
		}
	}
	return SlotBusy.Num() < MaxSlots ? SlotBusy.Num() : INDEX_NONE;
}

bool O3DVideo::NeedsSrgbEncode(bool bIsCaptureFormat, bool bIsSrgbTexture, bool bIsGammaEncodedTarget)
{
	if (bIsCaptureFormat)
	{
		return !bIsSrgbTexture && !bIsGammaEncodedTarget;
	}
	return bIsSrgbTexture || !bIsGammaEncodedTarget;
}
