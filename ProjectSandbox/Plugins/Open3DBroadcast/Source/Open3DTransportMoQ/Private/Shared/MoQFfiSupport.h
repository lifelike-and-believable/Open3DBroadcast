// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "O3DFfiLibrary.h"

/**
 * moq-ffi specifics on top of the shared FO3DFfiLibrary loader (TRF-28): where moq_ffi lives in
 * the plugin, and the checks that the loaded build is the one this module was written for.
 *
 * Loading, unloading and live-instance tracking are FO3DFfiLibrary's job; the module owns the
 * library object (see Open3DTransportMoQModule.cpp).
 */
class FMoQFfiSupport
{
public:
	/** Location of moq_ffi relative to the Open3DBroadcast plugin. */
	static FO3DFfiLibraryDesc MakeLibraryDesc();

	/**
	 * Checks that every export this module binds is present and that the build is the Draft 18
	 * one (TRF-29). Returns false and fills OutError on the first problem found.
	 */
	static bool ValidateLibrary(const FO3DFfiLibrary& Library, FString& OutError);

	/** True when Version, a moq_version() string, names the IETF Draft 18 build. */
	static bool IsSupportedVersion(const FString& Version);

	/** moq_version() of the loaded library, or empty when not loaded or missing. */
	static FString GetVersion(const FO3DFfiLibrary& Library);

	/**
	 * Logs the Warning that MoQ is Experimental and names the draft its relays must speak
	 * (ADR 0002 §4, WP-F9) the first time it is called in the process, and nothing after. Called
	 * when a MoQ sender or receiver is created. Any thread.
	 */
	static void WarnExperimentalOnce();

#if WITH_DEV_AUTOMATION_TESTS
	/** Makes the next WarnExperimentalOnce() log again, as in a new process. */
	static void ResetExperimentalWarningForTest();
#endif
};
