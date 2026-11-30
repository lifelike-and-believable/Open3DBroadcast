# UE 5.9 and 6.0 compile spike

Date: 2026-11-30. Status: **prepared, not run.** Template: the 5.8 spike
([engine-version-5.8-spike.md](engine-version-5.8-spike.md), WP-V1 of
[engine-version-5.8-plan.md](engine-version-5.8-plan.md)); current decision:
[ADR 0014](../adr/0014-supported-engine-versions.md) (UE 5.7 and 5.8).

Maintainer decisions (2026-11-30): run a compile spike on the self-hosted runner; UE 6 is a
nightly-only preview leg until Epic tags a release; 5.7 is dropped only when 5.9 is officially
released, so nothing is dropped now; a second branch for this work is approved.

The spike runs from the branch `claude/ue-5.9-6.0-spike`, which is not merged. Only this file is
carried into the real work.

## What runs

The temporary workflow `.github/workflows/spike-ue-5.9-6.0.yml` (on the spike branch only) runs
one leg per engine on the self-hosted runner, one after the other (5.9, then 6.0). Every step
continues after a failure so that each number is recorded; a leg is red if any step failed.

| Engine | Root on the runner | Kind |
|---|---|---|
| 5.9 | `C:\Program Files\Epic Games\UE_5.9` | installed (preview build; exact version recorded by the run) |
| 6.0 | `C:\UE6Source\UE6` | source build of `ue6-main` |

| Step | Command | Both legs? |
|---|---|---|
| 0 | `Setup-UE.ps1 -EngineVersion` (checks `Build.version`; for a source build also checks the editor binaries and runs the engine probe below) | yes |
| 1 | `Build.bat ProjectSandboxEditor Win64 Development` with the Target.cs files as committed (`-NoEngineChanges` on 6.0) | yes |
| 2 | Step 1 again with a `UE_6_0_OR_LATER` arm (V9, `Unreal6_0`) patched into both Target.cs files by the workflow, not committed | 6.0 only |
| 3 | `Build-Plugin.ps1 -FailOnWarnings` (BuildPlugin, unity, PCH) | yes |
| 4 | `Run-AutomationTests.ps1 -MinTestsKey plugin` on the package of step 3, if it has binaries | yes |
| 5 | `Build-WebRTCAddOn.ps1 -StrictIncludes -FailOnWarnings` against that package | yes |
| 6 | `Run-AutomationTests.ps1 -MinTestsKey plugin-with-webrtc` in the add-on's host project, if the add-on DLL was built (also when step 5 failed only on warnings) | yes |
| 7 | `Build-Plugin.ps1 -StrictIncludes -FailOnWarnings` | yes |

Steps 3 to 7 are those of `open3dbroadcast-ue-build-test.yml` (profile full) with the same flags.
The Fab zip build is left out. BuildPlugin and the add-on host project build the engine's own
`UnrealEditor` and `UnrealGame` targets, so the Target.cs files affect only steps 1 and 2.

**Engine probe (source builds).** `Setup-UE.ps1` refuses a source engine unless
`Engine\Binaries\Win64\UnrealEditor.exe`, `UnrealEditor-Cmd.exe` and
`Engine\Build\BinaryPrerequisitesMarker.dat` exist, and then runs
`Build.bat UnrealEditor Win64 Development -NoEngineChanges -WriteOutdatedActions=<file>`. That
asks UnrealBuildTool what it would do without doing it: `-NoEngineChanges` stops before an
existing engine file would be rebuilt or deleted, and the action list must be empty. The leg stops
there otherwise. No step builds the engine.

## How to start it

Push the branch: the workflow runs on every push to `claude/ue-5.9-6.0-spike` that touches the
workflow, `Build/` or `ProjectSandbox/` (Markdown excluded, so filling in this file does not start
another run). It can also be started from Actions, "SPIKE UE 5.9 and 6.0", on that branch. No other
workflow runs on a push to this branch, and there is no pull request for it. A newer push waits for
a running spike instead of cancelling it.

Results: each leg's job summary, and the artifact `spike-UE<version>-<sha>` with the full UBT and
UAT logs, the engine probe, the Target.cs patch, `summary.md` and the automation reports. The
summary is made by `Build/Scripts/summarize-ue-logs.py`; if the runner has no Python, run it on the
downloaded logs.

## What the numbers mean

- **Engine**: `Build.version` (major, minor, patch, changelist), installed or source, and for the
  source tree its git HEAD.
- **Toolchain**: the UnrealBuildTool line "Using Visual Studio ... toolchain ... and Windows ... SDK".
- **Errors**: distinct compiler, linker, C# (rules) and UBT/UAT error lines; BuildPlugin compiles
  three targets, so repeats are counted once. The first 30 are listed.
- **Warnings by code**: distinct warning lines per code; "in plugin sources" means under
  `Plugins\Open3DBroadcast*`. `-FailOnWarnings` fails a step on any of those.
- **C4996 by symbol**: deprecations grouped by the deprecated name (`'Symbol'` in the message), or
  by the message's first sentence for deprecated macros, which UE reports as C4996 without a name.
- **Build environment lines**: UBT messages about a unique build environment, "modifies the values
  of properties", `[Upgrade]` notes, obsolete include orders (CS0618), BuildSettingsVersion.
- **Tests**: tests run against the floor in `Build/automation-test-floors.json` (495 alone, 554
  with the add-on at the time of writing), failures by name.

## Results

To be filled in from the run (commit, run link).

| Step | 5.9 | 6.0 |
|---|---|---|
| Engine version, changelist / git HEAD | | |
| Toolchain | | |
| 0 Setup-UE / engine probe | | |
| 1 ProjectSandboxEditor, Target.cs as committed | | |
| 2 ProjectSandboxEditor, `UE_6_0_OR_LATER` arm | n/a | |
| 3 BuildPlugin `-FailOnWarnings`: errors / warnings (C4996) | | |
| 4 Tests alone: ran / floor 495 / failed | | |
| 5 Add-on `-StrictIncludes -FailOnWarnings`: errors / warnings | | |
| 6 Tests with add-on: ran / floor 554 / failed | | |
| 7 BuildPlugin `-StrictIncludes -FailOnWarnings`: errors / warnings | | |
| Build environment / settings / include order messages | | |

Deprecations (C4996) per engine:

| Symbol | 5.9 count | 6.0 count | Files |
|---|---|---|---|
| | | | |

## Facts read from the engine sources

Read from the branches `5.9` and `ue6-main` of the engine fork (sparse clones), not from a build;
the run confirms or corrects them.

**5.9** (`Build.version` on the branch: 5.9.0):
- `BuildSettingsVersion` goes up to V8 (= Latest). V8 only sets `IncludeTestsFolder = false`,
  which editor targets ignore (always true for `TargetType.Editor`).
- Include orders: `Unreal5_6` is the oldest accepted, `Unreal5_7` is obsolete ("will be
  unsupported in 5.10"), `Unreal5_8` is not obsolete, `Unreal5_9` is Latest.
- Expected for the committed Target.cs (V7, `Unreal5_8` under `UE_5_8_OR_LATER`): no build
  environment conflict and no obsolete warning.
- MSVC: preferred 14.50.35717 or later, or 14.44.35207 or later; banned 14.51.x, 14.50.0 to
  14.50.35722 and 14.44.0 to 14.44.35210. So of the runner's toolchains 14.50.35738 is allowed and
  14.44.35207 is banned. Windows SDK 10.0.22621 or later.

**6.0** (`ue6-main`, `Build.version` 6.0.0):
- `BuildSettingsVersion` adds V9 (= Latest): `WindowsPlatform.StructMemberAlignment = null`
  (was 8, i.e. `/Zp8`; marked `RequiresUniqueBuildEnvironment`), C++23 by default, and a
  suggest-override warning.
- Include orders: `Unreal5_8` (oldest accepted; obsolete, "will be unsupported in 6.0"),
  `Unreal5_9` (obsolete), `Unreal6_0` (Latest). `Unreal5_7` no longer exists.
- UnrealBuildTool defines `UE_5_0_OR_LATER` to `UE_5_10_OR_LATER` and `UE_6_0_OR_LATER`, so the
  committed Target.cs takes its V7 / `Unreal5_8` arm; the `#else` arm naming `Unreal5_7` is not
  compiled.
- Engine targets use the latest build settings, so the engine's `UnrealEditor` has
  `StructMemberAlignment = null` and a V7 project editor target has 8. UBT's shared build
  environment check then refuses ProjectSandboxEditor ("modifies the values of properties ...")
  before compiling. **Expected: step 1 fails on 6.0, step 2 gets past that check.** Making the
  target `BuildEnvironment = Unique` instead would rebuild the whole engine for the project and is
  not an option on the runner.
- MSVC: minimum 14.50.35723, banned 14.51.x and 14.50.0 to 14.50.35722; 14.50.35738 is allowed,
  14.44 is not. Windows SDK 10.0.26100 or later.
- `UE_LOG` and `UE_CLOG` are deprecated in 6.0 (use `UE_LOGF` / `UE_CLOGF`, with `%s` changed to
  `%ls`): a C4996 on `'DeprecatedLog'` at each use. The plugins have 506 `UE_LOG` calls in 54
  files, so `-FailOnWarnings` will fail every build step on 6.0 until they are converted.
- BuildPlugin builds a plugin in a host project with the engine's `UnrealEditor` and `UnrealGame`
  targets; with a source engine it relies on the engine's binaries being built and up to date
  (hence the probe). Its `-StrictIncludes` adds `-NoPCH -NoSharedPCH -DisableUnity`.

## Open questions the run must answer

1. Which 5.9 preview is installed (patch, changelist), and does everything that passes on 5.8 pass
   on it with the committed Target.cs?
2. What 5.9 deprecates in code the plugins use (C4996 list), for example the `FApp` time functions
   the 5.8 plan expected.
3. On 6.0: does UBT refuse the committed Target.cs as expected, and does the V9 / `Unreal6_0` arm
   build? Does the project compile as C++23 without changes?
4. On 6.0: errors beyond the `UE_LOG` deprecation (removed APIs, LiveLink, audio, HTTP, Slate), and
   the full C4996 list.
5. Do the automation tests reach their floors on both engines, and which fail?
6. Does the add-on build and pass on both engines (on 5.8 its tests did not run in the spike)?
7. Is the UE 6 source tree's editor built and up to date on the runner (engine probe)? Do
   UnrealBuildTool and AutomationTool build there from `Build.bat` / `RunUAT.bat`, and does
   BuildPlugin work against a source engine with the flags `Build-Plugin.ps1` passes (`-Rocket`,
   `-VS2022`)?
8. Which toolchain UBT picks on each engine (14.50.35738 expected on both).
9. How long each leg takes on the runner, for planning the nightly 6.0 preview leg.

## Not verified

Nothing has been built or run yet; every statement above about 5.9 and 6.0 comes from reading
engine sources.
