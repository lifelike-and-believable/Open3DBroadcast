// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

// Engine-version differences the plugins build against (ADR 0019: UE 5.7, 5.8 and 5.9). Every guard
// names the engine change it covers; prefer code that compiles on every engine to a guard here.

#include "Logging/LogMacros.h"
#include "Misc/CoreDelegates.h"
#include "Misc/EngineVersionComparison.h"

/**
 * UE 6.0 deprecates UE_LOG and UE_CLOG for UE_LOGF and UE_CLOGF, which UE 5.8 added and 5.7 lacks.
 * UE_LOGF takes a UTF-8 format string, in which %s means char*; UE_LOG's TCHAR format reads %s as
 * TCHAR*. Format is a plain "..." literal that names each string's width, %ls for TCHAR* (*FString)
 * and %hs for char*, which both engines read the same way. A bare %s fails format validation on
 * one of them. 5.8 already uses UE_LOGF, so CI on 5.8 builds the form UE 6.0 needs.
 */
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	#define O3D_LOG(CategoryName, Verbosity, Format, ...) UE_LOGF(CategoryName, Verbosity, Format, ##__VA_ARGS__)
	#define O3D_CLOG(Condition, CategoryName, Verbosity, Format, ...) UE_CLOGF(Condition, CategoryName, Verbosity, Format, ##__VA_ARGS__)
#else
	#define O3D_LOG(CategoryName, Verbosity, Format, ...) UE_LOG(CategoryName, Verbosity, TEXT(Format), ##__VA_ARGS__)
	#define O3D_CLOG(Condition, CategoryName, Verbosity, Format, ...) UE_CLOG(Condition, CategoryName, Verbosity, TEXT(Format), ##__VA_ARGS__)
#endif

namespace O3DEngineCompat
{
	/** UE 5.8 deprecates FCoreDelegates::OnPostEngineInit for GetOnPostEngineInit(), which 5.7 lacks. */
	inline FSimpleMulticastDelegate& OnPostEngineInit()
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
		return FCoreDelegates::GetOnPostEngineInit();
#else
		return FCoreDelegates::OnPostEngineInit;
#endif
	}
}
