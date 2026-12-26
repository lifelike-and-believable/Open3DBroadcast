// Copyright 2026 Lifelike & Believable. All Rights Reserved.

using UnrealBuildTool;
using System.IO;

// Editor, Game and Client; Server and Program are excluded (ADR 0001, FAB-8).
[SupportedTargetTypes(TargetType.Editor, TargetType.Game, TargetType.Client)]
public class Open3DTransportWebRTC : ModuleRules
{
    public Open3DTransportWebRTC(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        O3DBuildFlags.Apply(Target, this);

        // The module has no Public/ headers (SHR-20).
        PublicDependencyModuleNames.Add("Core");

        // Open3DShared: send queue, receive demux, transport options and their view, the
        // registry. No Open3DSender or Open3DReceiver since WP-A1 PR 5a: the configure
        // functions take an options view, and the tests' lifetime helpers moved to
        // Open3DShared (Testing/O3DTransportLifetimeTestUtils.h).
        // Before the stub return below: the stub module logs with O3D_LOG (O3DEngineCompat.h).
        PrivateDependencyModuleNames.Add("Open3DShared");

        // O3DBuildFlags turns WebRTC off on every platform without a prebuilt livekit_ffi (Win64
        // only), so a target for another platform gets the stub instead of a build error (FAB-3,
        // TRF-27). The .uplugin's PlatformAllowList normally keeps the module out of such targets.
        if (!O3DBuildFlags.IsWebRTCEnabled(Target))
        {
            // Stub module: every translation unit is inside #if O3D_WITH_TRANSPORT_WEBRTC (TRF-27).
            O3DBuildFlags.ReportDisabledTransport(Target, "Open3DTransportWebRTC", "O3D_WITH_TRANSPORT_WEBRTC");
            return;
        }

        // /EHsc: kept from when the o3ds core was a prebuilt library built with exceptions on. The
        // core is now the Open3DStreamCore module, built without exceptions (BUILD-5).
        bEnableExceptions = true;

        // Module-level ThirdParty directory (LiveKit FFI). The flag is on for Win64 only.
        string moduleThirdPartyDir = Path.Combine(ModuleDirectory, "ThirdParty");

        // LiveKit FFI library
        string livekitFfiLibPath = Path.Combine(moduleThirdPartyDir, "livekit_ffi", "lib", "Win64", "livekit_ffi.dll.lib");
        if (!File.Exists(livekitFfiLibPath))
        {
            throw new BuildException($"Missing required LiveKit FFI library at '{livekitFfiLibPath}'.");
        }
        PublicAdditionalLibraries.Add(livekitFfiLibPath);

        // LiveKit FFI include path
        string livekitFfiIncludePath = Path.Combine(moduleThirdPartyDir, "livekit_ffi", "include");
        if (!Directory.Exists(livekitFfiIncludePath))
        {
            throw new BuildException($"Missing required LiveKit FFI include directory at '{livekitFfiIncludePath}'.");
        }
        PublicSystemIncludePaths.Add(livekitFfiIncludePath); // Third-party headers: system include (BUILD-3)

        // LiveKit FFI DLL. Delay-loaded: StartupModule loads it from the plugin folder through
        // FO3DFfiLibrary before the first call, so a missing or broken DLL disables only this
        // transport (TRF-28).
        string livekitFfiDllPath = Path.Combine(moduleThirdPartyDir, "livekit_ffi", "bin", "Win64", "livekit_ffi.dll");
        if (!File.Exists(livekitFfiDllPath))
        {
            throw new BuildException($"Missing required LiveKit FFI DLL at '{livekitFfiDllPath}'.");
        }
        PublicDelayLoadDLLs.Add("livekit_ffi.dll");

        // Register the DLL as a runtime dependency for packaging
        RuntimeDependencies.Add(livekitFfiDllPath);

        // Note: Opus library NOT needed - LiveKit FFI handles Opus encoding/decoding internally.
        // We only provide/receive PCM16 audio at the API boundary.

        // The o3ds core (O3DS::SubjectList, used by the tests) comes from the Open3DStreamCore
        // module, compiled from source in this plugin (docs/adr/0003, WP-F1).
        PrivateDependencyModuleNames.Add("Open3DStreamCore");

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "CoreUObject",
            "Engine",
            "HTTP", // For HTTP token fetching
            "Json", // For JSON parsing
            "JsonUtilities", // For JSON serialization utilities
            "Projects", // IPluginManager: the tests check where livekit_ffi is found
            "RHI" // FO3DVideoFrame holds an FTextureRHIRef; its destructor links against RHI
        });

        // No editor or Slate dependencies: the settings panel is built by Open3DBroadcastEditor from
        // this transport's option schema (ADR 0010, WP-F7). Build/Scripts/check-runtime-editor-deps.py
        // enforces this in CI.
    }
}
