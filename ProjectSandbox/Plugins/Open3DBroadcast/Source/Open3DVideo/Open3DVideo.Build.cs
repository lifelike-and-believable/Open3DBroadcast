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
        // AVCodecsCore and AVCodecsCoreRHI are the encoder API; NVCodecs registers NVENC and
        // AMFCodecs AMD's AMF behind it, so neither is a module dependency. NVENC and AMF live in the
        // GPU driver: no codec code ships with the plugin (ADR 0016 item 6).
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "AVCodecsCore",
            "AVCodecsCoreRHI"
        });

        // AV1 receive on NVIDIA (ADR 0016 item 6): NVCodecs' NVDEC module registers the decoder
        // behind AVCodecs; NVCodecs holds FVideoResourceCUDA, the picture NVDEC writes, and CUDA
        // the driver API that copies it to CPU memory. Both are in the engine; NVDEC is in the
        // GPU driver.
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "NVCodecs",
            "CUDA"
        });

        // LibVpxCodecs (the plugin of that name, enabled from the .uplugin) registers libvpx's VP8
        // and VP9 encoders and decoders behind AVCodecsCore (FO3DVideoEncoderLibVpx,
        // FO3DVideoDecoderLibVpx). No header of it is included; the dependency makes sure the
        // module is built and loaded with this one. libvpx is part of the engine: no codec code
        // ships with the plugin (ADR 0016 item 6).
        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            PrivateDependencyModuleNames.Add("LibVpxCodecs");
        }

        // The engine's Electra decoders (the ElectraCodecs and ElectraUtil plugins, enabled from the
        // .uplugin as AVCodecs is): H.264 is decoded only by Electra's Media Foundation decoder, a
        // Windows component, so no H.264 code ships with the plugin (ADR 0016 item 6). On UE 5.8
        // the factory also finds the AV1DecoderElectra plugin's AV1 decoder (an optional plugin
        // in the .uplugin, absent on 5.7); nothing of it is linked.
        // ElectraCodecFactory picks the decoder; ElectraDecoders is the decoder API and its H.264
        // helpers; ElectraBase holds Electra::FCodecTypeFormat (UE 5.8). ElectraDecoders' Windows
        // output header includes ElectraSamples' IElectraTextureSampleEncoding.h, so that module's
        // headers are needed, but nothing of it is linked.
        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "ElectraBase",
            "ElectraCodecFactory",
            "ElectraDecoders"
        });
        PrivateIncludePathModuleNames.Add("ElectraSamples");

        // AVCodecs' D3D resource headers and Electra's Windows output header include d3d11.h and
        // d3d12.h (as PixelStreaming2.Build.cs).
        if (Target.IsInPlatformGroup(UnrealPlatformGroup.Windows))
        {
            AddEngineThirdPartyPrivateStaticDependencies(Target, "DX11", "DX12");

            // The Media Foundation encoder backend drives the OS's hardware H.264 encoder MFTs
            // (MediaFoundation/O3DVideoEncoderMediaFoundation.cpp); no codec code ships with the
            // plugin (ADR 0016 item 6). mfplat.dll is delay-loaded, as ElectraDecoders.Build.cs
            // does, so the module still loads on a Windows N edition without the Media Feature
            // Pack; the backend checks for the DLL before calling into it. mfuuid.lib holds GUIDs only.
            PublicSystemLibraries.AddRange(new string[] { "mfplat.lib", "mfuuid.lib" });
            PublicDelayLoadDLLs.Add("mfplat.dll");
        }

        // No editor or Slate dependencies (ADR 0010); Build/Scripts/check-runtime-editor-deps.py
        // enforces this in CI.
    }
}
