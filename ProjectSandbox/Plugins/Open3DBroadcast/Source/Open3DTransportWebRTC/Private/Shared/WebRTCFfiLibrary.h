// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

// Where livekit_ffi.dll lives and how FO3DFfiLibrary loads it. Kept out of the module class so
// tests can check it.

#include "CoreMinimal.h"
#include "O3DFfiLibrary.h"

namespace O3DWebRTCFfi
{
	/** Plugin that ships livekit_ffi (ADR 0018). The DLL path is relative to its base directory. */
	extern const TCHAR* const OwningPluginName;

	/** livekit_ffi.dll relative to Open3DBroadcast's plugin folder, for FO3DFfiLibrary (TRF-28). */
	FO3DFfiLibraryDesc MakeLiveKitLibraryDesc();
}
