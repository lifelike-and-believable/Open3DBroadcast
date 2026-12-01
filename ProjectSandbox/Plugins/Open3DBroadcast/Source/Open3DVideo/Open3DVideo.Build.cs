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

        // Video capture, encode, decode and display (ADR 0016 item 2). Public: O3DVideoEncoder.h
        // uses the video types in Open3DShared. No Electra or AVCodecs yet: listing those engine
        // plugins in the .uplugin would load them for every project, video on or off, which
        // ADR 0016 item 2 rules out; WP-V3 decides how they are brought in.
        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "Open3DShared"
        });

        // No editor or Slate dependencies (ADR 0010); Build/Scripts/check-runtime-editor-deps.py
        // enforces this in CI.
    }
}
