// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"
#include "O3DVideoLogs.h"

DEFINE_LOG_CATEGORY(LogO3DVideo);

// The encoder arrives in WP-V3's next step and decode and display in WP-V4 (ADR 0016). Their
// StartupModule registers the IO3DVideoEncoderFactory and IO3DVideoDecoderFactory on the default
// FO3DRuntimeContext; until then there is nothing to register.
IMPLEMENT_MODULE(FDefaultModuleImpl, Open3DVideo)
