// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DRuntimeContext.h"

#include "Misc/ScopeLock.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoEncoder.h"

FO3DRuntimeContext::FO3DRuntimeContext(FName InName)
	: Name(InName)
{
}

FO3DRuntimeContext::~FO3DRuntimeContext() = default;

const FO3DRuntimeContextRef& FO3DRuntimeContext::Default()
{
	// A function-local static: initialised once, thread-safely, on the first call, and destroyed
	// at static destruction, the same lifetime as the metrics singleton it replaces.
	static const FO3DRuntimeContextRef Instance = MakeShared<FO3DRuntimeContext, ESPMode::ThreadSafe>(NAME_None);
	return Instance;
}

void FO3DRuntimeContext::SetVideoEncoderFactory(TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory)
{
	FScopeLock Lock(&VideoFactoriesMutex);
	VideoEncoderFactory = MoveTemp(Factory);
}

TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> FO3DRuntimeContext::GetVideoEncoderFactory() const
{
	FScopeLock Lock(&VideoFactoriesMutex);
	return VideoEncoderFactory;
}

void FO3DRuntimeContext::SetVideoDecoderFactory(TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> Factory)
{
	FScopeLock Lock(&VideoFactoriesMutex);
	VideoDecoderFactory = MoveTemp(Factory);
}

TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> FO3DRuntimeContext::GetVideoDecoderFactory() const
{
	FScopeLock Lock(&VideoFactoriesMutex);
	return VideoDecoderFactory;
}
