// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Modules/ModuleManager.h"

// Capture, encode, decode and display arrive in WP-V3 and WP-V4 (ADR 0016); until then the module
// holds the encoder interface only and needs no startup work.
IMPLEMENT_MODULE(FDefaultModuleImpl, Open3DVideo)
