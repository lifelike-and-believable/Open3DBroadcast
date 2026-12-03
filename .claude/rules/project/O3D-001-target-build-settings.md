---
id: O3D-001
title: Target.cs build settings per engine (UE 5.7, 5.8, 5.9 and the UE 6.0 preview)
level: SHOULD
scope: project
paths: ["**/*.Target.cs"]
verified-by: [review]
targets-failure: project-decision
observed-on: []
rationale: The project supports UE 5.7 and 5.8 (ADR 0014), so each engine gets its own settings rather than Latest; a 6.0 arm lets it build on the UE 6 preview; replaces UE-006.
---
In every `*.Target.cs`, set `DefaultBuildSettings = BuildSettingsVersion.V9;` and `IncludeOrderVersion = EngineIncludeOrderVersion.Unreal6_0;` under `#if UE_6_0_OR_LATER`, `BuildSettingsVersion.V8` and `EngineIncludeOrderVersion.Unreal5_9` under `#elif UE_5_9_OR_LATER`, `BuildSettingsVersion.V7` and `EngineIncludeOrderVersion.Unreal5_8` under `#elif UE_5_8_OR_LATER`, and `BuildSettingsVersion.V6` with `EngineIncludeOrderVersion.Unreal5_7` under `#else`, because the project builds with Unreal Engine 5.7 and 5.8 (ADR 0014); the 6.0 arm exists so the project also builds on the UE 6 preview (UBT refuses V7 and `Unreal5_8` there) and does not declare UE 6 supported, and the 5.9 arm exists so CI can check UE 5.9 ahead of its release; it does not declare UE 5.9 supported either. UnrealBuildTool defines `UE_5_<n>_OR_LATER` up to its own minor version. Build with the commands in AGENTS.md.
