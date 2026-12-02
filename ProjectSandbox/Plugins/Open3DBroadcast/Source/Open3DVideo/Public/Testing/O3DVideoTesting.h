// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

// Test-only white-box access to Open3DVideo (ADR 0006). The Open3DBroadcastTests module is the
// only intended caller. Compiled out without dev automation tests.

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "O3DSenderVideoCaptureComponent.h"
#include "O3DVideoDecodingSink.h"
#include "O3DVideoEncoderBackends.h"
#include "O3DVideoEncodingSink.h"
#include "Templates/Function.h"

/**
 * Befriended by FO3DVideoEncodingSink. Header-only: the sink class is exported. Runs the encode
 * worker's pass on the calling thread, with IsReadable standing in for the GPU fence (tests run
 * under NullRHI, which has no real fences), so a test drives the sink without starting it.
 */
struct FO3DVideoEncodingSinkTestAccess
{
	static uint32 ProcessPending(FO3DVideoEncodingSink& Sink, TFunctionRef<bool(const FO3DVideoFrame&)> IsReadable)
	{
		return Sink.ProcessPending(IsReadable);
	}

	static int32 NumQueued(const FO3DVideoEncodingSink& Sink)
	{
		return Sink.Queue.Num();
	}
};

/**
 * Befriended by FO3DVideoDecodingSink. Runs the decode worker's pass on the calling thread at a
 * time the test chooses, so a test drives the gate's timeouts and the stream lock without
 * starting the worker.
 */
struct FO3DVideoDecodingSinkTestAccess
{
	static uint32 ProcessPending(FO3DVideoDecodingSink& Sink, double NowSec)
	{
		return Sink.ProcessPending(NowSec);
	}
};

/** Builds Open3DVideo's encoder factory from a backend table, so a test drives its choice of backend with fakes. */
struct FO3DVideoEncoderFactoryTestAccess
{
	static OPEN3DVIDEO_API FO3DVideoEncoderFactoryPtr MakeFactory(TArray<FO3DVideoEncoderBackendEntry> Backends);

	/** The backends of the factory the module registers, in the order Auto tries them. */
	static OPEN3DVIDEO_API TArray<EO3DVideoEncoderBackend> DefaultBackendOrder();

	/** What the module's table answers for Backend and Codec on this machine; false for a backend it lacks. */
	static OPEN3DVIDEO_API bool DefaultBackendSupports(EO3DVideoEncoderBackend Backend, EO3DVideoCodec Codec);
};

/** Befriended by UO3DSenderVideoCaptureComponent. Header-only: the component class is exported. */
struct FO3DVideoCaptureTestAccess
{
	/** The settings the component gives an encoding sink it creates, from its properties. */
	static FO3DVideoEncodingSettings MakeEncodingSettings(const UO3DSenderVideoCaptureComponent& Component)
	{
		return Component.MakeEncodingSettings();
	}
};

#endif // WITH_DEV_AUTOMATION_TESTS
