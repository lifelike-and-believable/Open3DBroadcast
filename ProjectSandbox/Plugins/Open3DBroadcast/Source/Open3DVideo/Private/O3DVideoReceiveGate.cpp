// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoReceiveGate.h"

void FO3DVideoReceiveGate::Push(FO3DVideoAccessUnit&& AccessUnit, double NowSec, TArray<FO3DVideoAccessUnit>& OutReady)
{
	++Stats.Received;
	const uint32 Seq = AccessUnit.FrameSeq;
	if (!bHaveBaseline)
	{
		if (!AccessUnit.bKeyframe)
		{
			++Stats.DroppedToKeyframe;
			return;
		}
		bHaveBaseline = true;
		NextSeq = Seq;
		Release(MoveTemp(AccessUnit), OutReady);
		return;
	}

	const int32 Ahead = Distance(NextSeq, Seq);
	// A keyframe far ahead, or further behind than reordering could explain, is a sender that
	// started over (its seq restarts): follow it. Anything else that far off is stale.
	if (AccessUnit.bKeyframe && (Ahead > MaxForwardJump || Ahead < -MaxWindow))
	{
		Stats.Stale += Pending.Num();
		Pending.Reset();
		bWaitingForKeyframe = true;
		NextSeq = Seq;
		Release(MoveTemp(AccessUnit), OutReady);
		return;
	}
	if (Ahead < 0 || Ahead > MaxForwardJump || Pending.Contains(Seq))
	{
		++Stats.Stale;
		return;
	}

	if (Ahead == 0)
	{
		Release(MoveTemp(AccessUnit), OutReady);
		Drain(OutReady);
	}
	else
	{
		FHeld& Held = Pending.Add(Seq);
		Held.AccessUnit = MoveTemp(AccessUnit);
		Held.HeldSinceSec = NowSec;
		++Stats.OutOfOrder;
		while (Pending.Num() >= MaxWindow)
		{
			GiveUpOnHole(OutReady);
		}
	}
	Flush(NowSec, OutReady);
}

void FO3DVideoReceiveGate::Flush(double NowSec, TArray<FO3DVideoAccessUnit>& OutReady)
{
	while (Pending.Num() > 0)
	{
		double OldestSinceSec = NowSec;
		for (const TPair<uint32, FHeld>& Pair : Pending)
		{
			OldestSinceSec = FMath::Min(OldestSinceSec, Pair.Value.HeldSinceSec);
		}
		if (NowSec - OldestSinceSec < MaxDelaySec)
		{
			return;
		}
		GiveUpOnHole(OutReady);
	}
}

void FO3DVideoReceiveGate::Reset()
{
	bHaveBaseline = false;
	bWaitingForKeyframe = true;
	NextSeq = 0;
	Pending.Reset();
}

void FO3DVideoReceiveGate::Release(FO3DVideoAccessUnit&& AccessUnit, TArray<FO3DVideoAccessUnit>& OutReady)
{
	NextSeq = AccessUnit.FrameSeq + 1;
	if (bWaitingForKeyframe && !AccessUnit.bKeyframe)
	{
		++Stats.DroppedToKeyframe;
		return;
	}
	bWaitingForKeyframe = false;
	++Stats.Released;
	OutReady.Add(MoveTemp(AccessUnit));
}

void FO3DVideoReceiveGate::Drain(TArray<FO3DVideoAccessUnit>& OutReady)
{
	FHeld Held;
	while (Pending.RemoveAndCopyValue(NextSeq, Held))
	{
		Release(MoveTemp(Held.AccessUnit), OutReady);
	}
}

void FO3DVideoReceiveGate::GiveUpOnHole(TArray<FO3DVideoAccessUnit>& OutReady)
{
	const uint32 Oldest = OldestHeldSeq();
	++Stats.Gaps;
	Stats.Lost += Distance(NextSeq, Oldest);
	bWaitingForKeyframe = true;
	NextSeq = Oldest;
	Drain(OutReady);
}

uint32 FO3DVideoReceiveGate::OldestHeldSeq() const
{
	uint32 Oldest = 0;
	int32 Nearest = TNumericLimits<int32>::Max();
	for (const TPair<uint32, FHeld>& Pair : Pending)
	{
		const int32 Ahead = Distance(NextSeq, Pair.Key);
		if (Ahead < Nearest)
		{
			Nearest = Ahead;
			Oldest = Pair.Key;
		}
	}
	return Oldest;
}
