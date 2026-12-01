// Copyright 2026 Lifelike & Believable. All Rights Reserved.

using UnrealBuildTool;

// Editor, Game and Client; Server and Program are excluded (ADR 0001, FAB-8).
[SupportedTargetTypes(TargetType.Editor, TargetType.Game, TargetType.Client)]
public class Open3DVideo : ModuleRules
{
    public Open3DVideo(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        O3DBuildFlags.Apply(Target, this);

        // Video capture, encode, decode and display (ADR 0016 item 2). Open3DShared holds the codec
        // interfaces and the FO3DRuntimeContext the encoder factory registers on; Open3DSender the
        // sender component whose transport the capture component feeds. No module of the plugin
        // depends on this one.
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "RHI",
            "RenderCore",
            "Open3DShared",
            "Open3DSender"
        });

        // The engine's AVCodecs plugins, enabled from the .uplugin (ADR 0016 Q10, assumed answer):
        // AVCodecsCore and AVCodecsCoreRHI are the encoder API, NVCodecs registers NVENC behind it.
        // NVENC lives in the GPU driver: no codec code ships with the plugin (ADR 0016 item 6).
        // Electra comes with the receiver (WP-V4).
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "AVCodecsCore",
            "AVCodecsCoreRHI"
        });

        // AVCodecs' D3D resource headers include d3d11.h and d3d12.h (as PixelStreaming2.Build.cs).
        if (Target.IsInPlatformGroup(UnrealPlatformGroup.Windows))
        {
            AddEngineThirdPartyPrivateStaticDependencies(Target, "DX11", "DX12");
        }

        // No editor or Slate dependencies (ADR 0010); Build/Scripts/check-runtime-editor-deps.py
        // enforces this in CI.
    }
}
