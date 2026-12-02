// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Electra/O3DElectraCompat.h"
#include "Modules/ModuleManager.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoDecoderFactory.h"
#include "O3DVideoEncoderFactory.h"
#include "O3DVideoLogs.h"

DEFINE_LOG_CATEGORY(LogO3DVideo);

/**
 * Registers the encoder and decoder factories on the default FO3DRuntimeContext (ADR 0016 item
 * 8), where a transport and the capture and display components look for them.
 */
class FOpen3DVideoModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		const FO3DRuntimeContextRef& Context = FO3DRuntimeContext::Default();
		EncoderFactory = MakeShared<FO3DVideoEncoderFactory, ESPMode::ThreadSafe>();
		Context->SetVideoEncoderFactory(EncoderFactory);
		DecoderFactory = MakeShared<FO3DVideoDecoderFactory, ESPMode::ThreadSafe>();
		Context->SetVideoDecoderFactory(DecoderFactory);
		O3DElectraCompat::EnableCpuOutput();
	}

	virtual void ShutdownModule() override
	{
		const FO3DRuntimeContextRef& Context = FO3DRuntimeContext::Default();
		// Leave a factory someone registered after these in place.
		if (Context->GetVideoEncoderFactory() == EncoderFactory)
		{
			Context->SetVideoEncoderFactory(nullptr);
		}
		if (Context->GetVideoDecoderFactory() == DecoderFactory)
		{
			Context->SetVideoDecoderFactory(nullptr);
		}
		EncoderFactory.Reset();
		DecoderFactory.Reset();
	}

private:
	TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> EncoderFactory;
	TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> DecoderFactory;
};

IMPLEMENT_MODULE(FOpen3DVideoModule, Open3DVideo)
