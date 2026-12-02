// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Templates/UniquePtr.h"
#include "Transport/O3DReceiverInterface.h"

#include <atomic>

/** A frame converted for display: BGRA, Width * 4 bytes a row. */
struct FO3DRemoteVideoPicture
{
	int32 Width = 0;
	int32 Height = 0;
	TArray<uint8> Bgra;
};

/** Counters of an FO3DRemoteVideoMailbox. */
struct FO3DRemoteVideoMailboxStats
{
	int64 FramesReceived = 0;
	/** Frames replaced by a newer one before they were shown (latest frame wins). */
	int64 FramesSuperseded = 0;
	/** Frames in a form the display does not convert (an NV12 texture), or that would not convert. */
	int64 FramesUnsupported = 0;
};

/**
 * Between the decoder and UO3DRemoteVideoComponent (ADR 0016 item 10): the IO3DReceiverVideoSink
 * the display owns. Latest frame wins at each step, so a slow display never holds the decoder
 * back and never shows an old frame after a newer one:
 *
 * 1. SubmitDecodedFrame (the decode worker, or a transport's thread for WebRTC) keeps only the
 *    newest I420 frame and replaces one not yet converted.
 * 2. ConvertLatest (a background task the component launches, TryBeginConvert guarding that one
 *    runs at a time) converts it to BGRA (O3DVideo::I420ToBgra), replacing a picture not yet
 *    shown.
 * 3. TakePicture (the game thread) takes the newest picture for upload.
 *
 * Thread-safe; no call blocks for longer than a pointer swap under a lock, except
 * ConvertLatest, which converts outside it.
 */
class OPEN3DVIDEO_API FO3DRemoteVideoMailbox final : public IO3DReceiverVideoSink
{
public:
	FO3DRemoteVideoMailbox(const FString& InStreamLabelFilter, const FString& InSubjectFilter);

	/** Keeps Frame when it passes the filters (case-insensitive; empty matches any), replacing an older one. */
	virtual void SubmitDecodedFrame(FO3DDecodedVideoFrame&& Frame) override;

	/** Whether a frame waits to be converted. */
	bool HasFrame() const;

	/** True, and the caller must then call ConvertLatest, when no conversion is running. */
	bool TryBeginConvert();

	/** Converts the newest frame, if any, and ends the conversion TryBeginConvert began. */
	void ConvertLatest();

	/** The newest converted picture, or nullptr. */
	TUniquePtr<FO3DRemoteVideoPicture> TakePicture();

	FO3DRemoteVideoMailboxStats GetStats() const;

private:
	const FString StreamLabelFilter;
	const FString SubjectFilter;

	mutable FCriticalSection Mutex;
	TUniquePtr<FO3DDecodedVideoFrame> Frame;
	TUniquePtr<FO3DRemoteVideoPicture> Picture;
	FO3DRemoteVideoMailboxStats Stats;
	std::atomic<bool> bConverting{ false };
};
