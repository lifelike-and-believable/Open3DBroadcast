// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoEncoderFactory.h"
#include "O3DVideoLogs.h"

DEFINE_LOG_CATEGORY(LogO3DVideo);

/**
 * Registers the encoder factory on the default FO3DRuntimeContext (ADR 0016 item 8), where a
 * transport and the capture component look for it. Decode and display arrive in WP-V4.
 */
class FOpen3DVideoModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		EncoderFactory = MakeShared<FO3DVideoEncoderFactory, ESPMode::ThreadSafe>();
		FO3DRuntimeContext::Default()->SetVideoEncoderFactory(EncoderFactory);
	}

	virtual void ShutdownModule() override
	{
		const FO3DRuntimeContextRef& Context = FO3DRuntimeContext::Default();
		// Leave a factory someone registered after this one in place.
		if (Context->GetVideoEncoderFactory() == EncoderFactory)
		{
			Context->SetVideoEncoderFactory(nullptr);
		}
		EncoderFactory.Reset();
	}

private:
	TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> EncoderFactory;
};

IMPLEMENT_MODULE(FOpen3DVideoModule, Open3DVideo)
