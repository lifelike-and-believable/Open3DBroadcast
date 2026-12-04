// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "Containers/Array.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoEncoder.h"
#include "Templates/UniquePtr.h"

#include <atomic>

class FO3DMftH264Session;

/**
 * IO3DVideoEncoder over a hardware H.264 encoder MFT of Windows Media Foundation (ADR 0016 item 7):
 * Intel Quick Sync, and any GPU vendor whose driver registers a hardware H.264 encoder MFT. The
 * MFT is the OS's and the driver's; the plugin ships no H.264 code (ADR 0016 item 6) and never uses
 * Microsoft's software H.264 MFT (O3DVideo::SelectHardwareH264Encoders).
 *
 * Frames come in as the capture gives every encoder: a BGRA texture of the RHI, created Shared
 * (FO3DVideoFrame::Texture). The encoder opens it on a D3D11 device of its own on the RHI's adapter
 * (a D3D12 RHI's through an NT handle, a D3D11 RHI's through its legacy shared handle, as the
 * engine's VideoEncoderInput.cpp does), converts it to NV12 with that device's video processor
 * (BT.709 limited range, what the receivers assume) and hands the NV12 texture to the MFT through
 * an IMFDXGIDeviceManager. The pixels never leave the GPU; a CPU readback and a CPU BGRA to NV12
 * conversion would cost several ms a 1080p frame and a second path through the capture.
 *
 * Hardware MFTs are asynchronous: Encode feeds a frame when the MFT asked for input
 * (METransformNeedInput) and waits briefly for its output (METransformHaveOutput), so an access
 * unit normally leaves with its own frame; one that comes later leaves with a later Encode.
 *
 * Threading as IO3DVideoEncoder: Initialize and Encode on the encode worker (or libwebrtc's encoder
 * queue). Each call initializes COM for itself on the calling thread (multithreaded apartment).
 */
class FO3DVideoEncoderMediaFoundation final : public IO3DVideoEncoder
{
public:
	/**
	 * Whether a hardware H.264 encoder MFT for the RHI's adapter is registered: H.264 only, a D3D11
	 * or D3D12 RHI, Media Foundation present (Windows N editions lack it). Any thread. The first
	 * answer enumerates the MFTs (a few ms) and is kept for the session.
	 */
	static bool IsCodecSupported(EO3DVideoCodec Codec);

	FO3DVideoEncoderMediaFoundation();
	virtual ~FO3DVideoEncoderMediaFoundation() override;

	virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::MediaFoundation; }
	virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override;
	virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override;
	virtual void SetRates(int64 BitrateBps, double FrameRate) override;
	virtual void RequestKeyframe() override;

private:
	TUniquePtr<FO3DMftH264Session> Session;
	/** The config Initialize got. Encode worker only. */
	FO3DVideoEncoderConfig ActiveConfig;
	bool bLoggedError = false;

	FCriticalSection RatesMutex;
	bool bRatesPending = false;
	int64 PendingBitrateBps = 0;
	double PendingFrameRate = 0.0;

	std::atomic<bool> bKeyframeRequested{ false };
};
