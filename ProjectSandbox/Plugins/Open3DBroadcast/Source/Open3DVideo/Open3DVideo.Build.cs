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
        // interfaces and the FO3DRuntimeContext that the WP-V3/V4 backends register on. No Electra
        // or AVCodecs yet: how this module depends on them is open (ADR 0016 Q10).
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "Open3DShared"
        });

        // No editor or Slate dependencies (ADR 0010); Build/Scripts/check-runtime-editor-deps.py
        // enforces this in CI.
    }
}
