// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/** Counters of an FO3DVideoReceiveGate. */
struct FO3DVideoReceiveGateStats
{
	int64 Received = 0;
	/** Handed on to the decoder. */
	int64 Released = 0;
	/** Dropped while waiting for a keyframe: before the first one, and the rest of a group of pictures after a gap or an error. */
	int64 DroppedToKeyframe = 0;
	/** Arrived ahead of a missing one and held back to be put in order. */
	int64 OutOfOrder = 0;
	/** Dropped as a duplicate or as older than one already handed on. */
	int64 Stale = 0;
	/** Holes given up on: the window filled or the oldest held access unit waited too long. */
	int64 Gaps = 0;
	/** Access units missing in those holes. */
	int64 Lost = 0;
};

/**
 * The receive side's order and keyframe gate for one video stream (ADR 0016 item 10), after
 * O3DS::ReorderGate (src/o3ds/reorder_gate.h): MoQ orders objects within a group but not across
 * groups (ADR 0005), so access units are put back in frame seq order within a small window.
 *
 * - Nothing is handed on before the first keyframe.
 * - An access unit ahead of the next expected seq is held. A hole is given up on when MaxWindow
 *   access units are held or the oldest has waited MaxDelaySec; the gate then counts a gap,
 *   drops everything up to the next keyframe (the decoder cannot use frames whose references
 *   are missing) and goes on from the oldest held access unit.
 * - RequireKeyframe (after a decoder error) drops everything up to the next keyframe as well.
 * - A seq more than MaxForwardJump ahead is a new sender session: a keyframe there restarts the
 *   stream; anything else is stale until one comes.
 *
 * Frame seq is a u32 that wraps (ADR 0016 item 3); it is compared by its signed distance.
 * Not thread-safe: one worker owns it. Times are the caller's monotonic clock in seconds.
 */
class OPEN3DVIDEO_API FO3DVideoReceiveGate
{
public:
	static constexpr int32 MaxWindow = 16;
	static constexpr double MaxDelaySec = 0.05;
	static constexpr int32 MaxForwardJump = 4096;

	/** Takes AccessUnit and appends to OutReady what can be handed on now, in order. */
	void Push(FO3DVideoAccessUnit&& AccessUnit, double NowSec, TArray<FO3DVideoAccessUnit>& OutReady);

	/** Gives up on holes that waited MaxDelaySec, without new input. Call it while HasPending. */
	void Flush(double NowSec, TArray<FO3DVideoAccessUnit>& OutReady);

	/** Drops what follows until the next keyframe. */
	void RequireKeyframe() { bWaitingForKeyframe = true; }

	/** Forgets the stream (a new stream starts with a keyframe again); keeps the counters. */
	void Reset();

	bool HasPending() const { return Pending.Num() > 0; }
	bool IsWaitingForKeyframe() const { return bWaitingForKeyframe; }
	const FO3DVideoReceiveGateStats& GetStats() const { return Stats; }

private:
	struct FHeld
	{
		FO3DVideoAccessUnit AccessUnit;
		double HeldSinceSec = 0.0;
	};

	/** Hands AccessUnit on, or drops it while waiting for a keyframe; NextSeq moves past it. */
	void Release(FO3DVideoAccessUnit&& AccessUnit, TArray<FO3DVideoAccessUnit>& OutReady);
	/** Releases held access units while the next expected one is held. */
	void Drain(TArray<FO3DVideoAccessUnit>& OutReady);
	/** Skips the hole before the oldest held access unit. */
	void GiveUpOnHole(TArray<FO3DVideoAccessUnit>& OutReady);
	/** The held seq nearest after NextSeq. Pending must not be empty. */
	uint32 OldestHeldSeq() const;
	static int32 Distance(uint32 From, uint32 To) { return static_cast<int32>(To - From); }

	bool bHaveBaseline = false;
	bool bWaitingForKeyframe = true;
	uint32 NextSeq = 0;
	TMap<uint32, FHeld> Pending;
	FO3DVideoReceiveGateStats Stats;
};
