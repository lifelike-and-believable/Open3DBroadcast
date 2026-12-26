// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

// Engine-version differences the plugins build against (ADR 0019: UE 5.8 and 5.9). Every guard
// names the engine change it covers; prefer code that compiles on every engine to a guard here.

#include "Logging/LogMacros.h"

/**
 * UE 6.0 deprecates UE_LOG and UE_CLOG for UE_LOGF and UE_CLOGF, which UE 5.8 added.
 * UE_LOGF takes a UTF-8 format string, in which %s means char*, where UE_LOG's TCHAR format reads it
 * as TCHAR*. Format is a plain "..." literal that names each string's width, %ls for TCHAR*
 * (*FString) and %hs for char*.
 */
#define O3D_LOG(CategoryName, Verbosity, Format, ...) UE_LOGF(CategoryName, Verbosity, Format, ##__VA_ARGS__)
#define O3D_CLOG(Condition, CategoryName, Verbosity, Format, ...) UE_CLOGF(Condition, CategoryName, Verbosity, Format, ##__VA_ARGS__)
