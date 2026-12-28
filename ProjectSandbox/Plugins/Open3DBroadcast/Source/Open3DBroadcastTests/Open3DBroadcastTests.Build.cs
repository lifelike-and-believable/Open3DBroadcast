// Copyright 2026 Lifelike & Believable. All Rights Reserved.

using UnrealBuildTool;
using System.Collections.Generic;

// Automation tests, fakes and the transport conformance suite (ADR 0006, WP-T2).
// Type "Editor" in the .uplugin, so it loads only in editor targets. The Fab package excludes it
// (Build/Fab/exclude-modules.txt). Runtime modules never depend on this module.
[SupportedTargetTypes(TargetType.Editor)]
public class Open3DBroadcastTests : ModuleRules
{
    public Open3DBroadcastTests(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        // Same O3D_* definitions as the modules under test.
        O3DBuildFlags.Apply(Target, this);

        // /EHsc: kept from when the o3ds core was a prebuilt library built with exceptions on. The
        // core is now the Open3DStreamCore module, built without exceptions (BUILD-5).
        bEnableExceptions = true;

        // The tests call the o3ds core directly (model, capture, replay; docs/adr/0003, WP-F1).
        PrivateDependencyModuleNames.Add("Open3DStreamCore");

        // Public: the harness headers (conformance registry, fakes, fixtures) expose these types,
        // and an add-on test module (ADR 0006) can build on them.
        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "Open3DShared",
            "Open3DSender",
            "Open3DReceiver"
        });

        // Open3DBroadcastEditor and UnrealEd: the WP-F7 panel tests build SO3DTransportOptionsPanel
        // and check the editor's transaction buffer (ADR 0010 §8). PropertyEditor: a details view for
        // the sender component's customization.
        List<string> PrivateModules = new List<string>
        {
            "Sockets",
            "Networking",
            "LiveLinkInterface",
            "Slate",
            "SlateCore",
            "UnrealEd",
            "PropertyEditor",
            // The code-built skeletal mesh (O3DTestSkeletalMesh.cpp) constructs LOD render data.
            "RenderCore",
            "RHI",
            "Open3DBroadcastEditor",
            // The WP-V3 video tests: capture pacing, the encode queue and sink, the encoder factory.
            "Open3DVideo"
        };
        // Loopback has no Testing header: its tests create it through the registry by name.

        if (O3DBuildFlags.IsSocketsEnabled(Target))
        {
            PrivateModules.Add("Open3DTransportSockets");
        }
        if (O3DBuildFlags.IsNNGEnabled(Target))
        {
            PrivateModules.Add("Open3DTransportNNG");
        }
        if (O3DBuildFlags.IsMoQEnabled(Target))
        {
            PrivateModules.Add("Open3DTransportMoQ");
        }
        // No WebRTC: its tests still live in Open3DTransportWebRTC/Private/Tests, because they use
        // the module's unexported classes (WP-T2e moves them here behind a Public/Testing header).

        PrivateDependencyModuleNames.AddRange(PrivateModules);
    }
}
