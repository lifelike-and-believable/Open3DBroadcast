// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Templates/SharedPointer.h"
#include "Transport/O3DReceiverInterface.h"

/**
 * Carries received video from receiver sources to the display components that want it, as
 * FO3DAudioBus carries audio (ADR 0012; ADR 0016 item 10), so Open3DReceiver needs no
 * dependency on Open3DVideo. One per FO3DRuntimeContext (GetVideoBus).
 *
 * A receiver source publishes the access units a transport parses (MoQ) and the frames a
 * transport decodes itself (WebRTC). A listener is an IO3DReceiverEncodedVideoSink (Open3DVideo's
 * decoding sink) or an IO3DReceiverVideoSink (the display); the bus holds it weakly, so a listener
 * that goes away is skipped until it is removed. Every listener gets its own copy, and the last
 * one gets the published item moved in.
 *
 * Threading: any thread, unlike the audio bus: access units come from the receiver's Poll (game
 * thread), decoded frames from a transport's own threads. A listener is called outside the bus's
 * lock, on the publishing thread, and follows its interface's rules (it only queues or hands
 * over, never blocks).
 */
class OPEN3DSHARED_API FO3DVideoBus
{
public:
	FO3DVideoBus() = default;
	FO3DVideoBus(const FO3DVideoBus&) = delete;
	FO3DVideoBus& operator=(const FO3DVideoBus&) = delete;

	void AddEncodedListener(const TSharedRef<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>& Listener);
	void RemoveEncodedListener(const TSharedRef<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>& Listener);
	void AddDecodedListener(const TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe>& Listener);
	void RemoveDecodedListener(const TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe>& Listener);

	/** Hands AccessUnit to every encoded listener. */
	void PublishAccessUnit(FO3DVideoAccessUnit&& AccessUnit);

	/** Hands Frame to every decoded listener. */
	void PublishDecodedFrame(FO3DDecodedVideoFrame&& Frame);

private:
	mutable FCriticalSection Mutex;
	TArray<TWeakPtr<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>> EncodedListeners;
	TArray<TWeakPtr<IO3DReceiverVideoSink, ESPMode::ThreadSafe>> DecodedListeners;
};
