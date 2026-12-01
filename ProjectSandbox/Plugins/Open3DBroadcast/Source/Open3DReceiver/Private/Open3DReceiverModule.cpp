// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"
#include "O3DReceiverLogs.h"
#include "O3DEngineCompat.h"

DEFINE_LOG_CATEGORY(LogO3DReceiver);
DEFINE_LOG_CATEGORY(LogO3DReceiverSource);
DEFINE_LOG_CATEGORY(LogO3DReceiverAudio);

/** Module entry for the runtime LiveLink receiver integration. */
class FOpen3DReceiverModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		O3D_LOG(LogO3DReceiver, Display, "Open3DReceiver module started");
	}

	virtual void ShutdownModule() override
	{
		O3D_LOG(LogO3DReceiver, Display, "Open3DReceiver module shut down");
	}
};

IMPLEMENT_MODULE(FOpen3DReceiverModule, Open3DReceiver)
