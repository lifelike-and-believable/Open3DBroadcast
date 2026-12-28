// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "Containers/Array.h"
#include "HAL/Platform.h"

namespace O3DSenderAudio
{
	/**
	 * Folds a 5.1 or 7.1 submix buffer to stereo with the engine's weights (ToStereoMatrix in
	 * Engine/Source/Runtime/SignalProcessing/Private/ChannelMap.cpp): the front pair as it is, centre,
	 * side and back at 0.707, no LFE. Returns false, leaving Out alone, for other channel counts.
	 *
	 * Only for a submix, whose channels are speaker positions: front left, front right, centre, LFE,
	 * then left and right pairs. The channels of a microphone interface are separate inputs.
	 */
	inline bool DownmixSurroundToStereo(const float* Interleaved, int32 NumFrames, int32 NumChannels, TArray<float>& Out)
	{
		if (NumChannels != 6 && NumChannels != 8)
		{
			return false;
		}

		constexpr float SideWeight = 0.707f;
		Out.SetNumUninitialized(NumFrames * 2, EAllowShrinking::No);
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			const float* In = Interleaved + Frame * NumChannels;
			float Left = In[0] + SideWeight * In[2];
			float Right = In[1] + SideWeight * In[2];
			for (int32 Channel = 4; Channel < NumChannels; Channel += 2)
			{
				Left += SideWeight * In[Channel];
				Right += SideWeight * In[Channel + 1];
			}
			Out[Frame * 2] = Left;
			Out[Frame * 2 + 1] = Right;
		}
		return true;
	}
}
