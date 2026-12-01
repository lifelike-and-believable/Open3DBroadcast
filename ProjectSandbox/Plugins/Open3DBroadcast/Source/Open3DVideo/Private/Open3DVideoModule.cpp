// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"

// Capture, encode, decode and display arrive in WP-V3 and WP-V4 (ADR 0016). Their StartupModule
// registers the IO3DVideoEncoderFactory (WP-V3) and IO3DVideoDecoderFactory (WP-V4) on the default
// FO3DRuntimeContext; until a backend exists there is nothing to register, so no startup work.
IMPLEMENT_MODULE(FDefaultModuleImpl, Open3DVideo)
