# UE 5.9 and 6.0 compile spike

Date: 2026-11-30. Status: **5.9 done (run 46523305034, commit 3080af2); 6.0 stopped at the
engine probe in that run and is to be run again with the probe redesigned below.** Template: the 5.8 spike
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
one leg per engine on the self-hosted runner, one after the other. A push runs the 6.0 leg only;
a manual run takes `legs` (`6.0`, `5.9` or `both`). Every step continues after a failure so that
each number is recorded; a leg is red if any step failed.

| Engine | Root on the runner | Kind |
|---|---|---|
| 5.9 | `C:\Program Files\Epic Games\UE_5.9` | installed (preview build; exact version recorded by the run) |
| 6.0 | `C:\UE6Source\UE6` | source build of `ue6-main` |

| Step | Command | Both legs? |
|---|---|---|
| 0 | `Setup-UE.ps1 -EngineVersion` (checks `Build.version`; for a source build also checks the editor binaries, records the engine probe and runs the engine gate below) | yes |
| 1 | `Build.bat ProjectSandboxEditor Win64 Development` with the Target.cs files as committed; on 6.0 only after its engine gate passes | yes |
| 2 | Step 1 again with a `UE_6_0_OR_LATER` arm (V9, `Unreal6_0`) patched into both Target.cs files by the workflow, not committed; after its engine gate | 6.0 only |
| 3 | `Build-Plugin.ps1 -FailOnWarnings` (BuildPlugin, unity, PCH) | yes |
| 4 | `Run-AutomationTests.ps1 -MinTestsKey plugin` on the package of step 3, if it has binaries | yes |
| 5 | `Build-WebRTCAddOn.ps1 -StrictIncludes -FailOnWarnings` against that package; on 6.0 `-GateEngineBuild` and without `-StrictIncludes` (see below) | yes |
| 6 | `Run-AutomationTests.ps1 -MinTestsKey plugin-with-webrtc` in the add-on's host project, if the add-on DLL was built (also when step 5 failed only on warnings) | yes |
| 7 | `Build-Plugin.ps1 -StrictIncludes -FailOnWarnings`; on 6.0 only after its engine gate passes | yes |

Steps 3 to 7 are those of `open3dbroadcast-ue-build-test.yml` (profile full) with the same flags.
The Fab zip build is left out. BuildPlugin and the add-on host project build the engine's own
`UnrealEditor` and `UnrealGame` targets, so the Target.cs files affect only steps 1 and 2.

**Engine probe and gates (source builds).** No step may build the engine. `Setup-UE.ps1` refuses
a source engine unless `Engine\Binaries\Win64\UnrealEditor.exe`, `UnrealEditor-Cmd.exe` and
`Engine\Build\BinaryPrerequisitesMarker.dat` exist. Then:

- *Probe (recorded, not a gate):* `Build.bat UnrealEditor Win64 Development -NoEngineChanges
  -VeryVerbose -WriteOutdatedActions=<file>`. UBT lists the existing engine files a build would
  rewrite, stops before deleting or writing any, and with `-VeryVerbose` logs why each action is
  outdated ("Prerequisite ... is newer than the last execution", "Produced item ... doesn't exist").
- *Gate:* `Test-NoEngineBuild.ps1`, which runs the same target with `-ActionTypeFilter=Link
  -NoEngineChanges -WriteOutdatedActions=<file>`: only outdated link actions are kept, UBT stops if
  one would relink an existing engine binary, and the gate fails if the list holds a link that
  produces a file under `Engine\` (a new engine binary). An outdated engine compile makes its link
  outdated, so engine compilation is caught too. Engine bookkeeping (the WriteMetadata action) and
  shared PCH variants are not link actions, so they do not stop the leg.
- The same gate runs before each ProjectSandboxEditor build (with the project) and, through
  `Build-WebRTCAddOn.ps1 -GateEngineBuild`, before the add-on's host project build. BuildPlugin
  keeps only the plugin's own outputs (`ForeignPlugin`), so the Setup-UE gate covers it.
- `-StrictIncludes` makes BuildPlugin and the add-on build pass `-NoPCH -NoSharedPCH
  -DisableUnity` to UBT. These are target-wide, so with a source engine they can make every engine
  module's compile, and so its link, outdated. The strict BuildPlugin gets its own gate with those
  flags (UnrealEditor, no project); if that refuses, the step is skipped and the run says so. The
  add-on, which UBT builds as a whole project target, is built without `-StrictIncludes` on 6.0
  for that reason; its strict build is checked on installed engines.
- Those builds no longer pass `-NoEngineChanges`, because it also refuses the bookkeeping rewrite
  (see "6.0, first run" below). They may rewrite `.modules`, `.uclasses`, `UnrealEditor.version`
  and `UnrealEditor.target` in the engine tree; the job summary records the BuildId and the write
  time of `Engine\Binaries\Win64\UnrealEditor.{modules,version,target}` before and after the leg.

## How to start it

Push the branch: the workflow runs the 6.0 leg on every push to `claude/ue-5.9-6.0-spike` that
touches the workflow, `Build/` or `ProjectSandbox/` (Markdown excluded, so filling in this file does
not start another run). It can also be started from Actions, "SPIKE UE 5.9 and 6.0", on that
branch, with `legs` set to `6.0`, `5.9` or `both`. No other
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
- **Engine probe and gates** (source builds): UBT's result, the existing engine files a build
  would rewrite counted by extension, the outdated actions listed by type and how many produce
  files under an `Engine` folder, and UBT's reasons for outdated actions.
- **Tests**: tests run against the floor in `Build/automation-test-floors.json` (495 alone, 554
  with the add-on at the time of writing), failures by name.

## Results

5.9: run 46523305034 on commit 3080af2 (2026-11-30), job about 8 minutes. 6.0: the same run
stopped at the engine probe (see below); its column is filled from the next run.

| Step | 5.9 | 6.0 |
|---|---|---|
| Engine version, changelist / git HEAD | 5.9.0, CL 60738873, branch `++UE5+Release-5.9`, installed | 6.0.0, CL 0, branch `UE6`, source; git HEAD `d629e9b` (2026-11-24) |
| Toolchain | Visual Studio 2026 (18 Community), MSVC 14.50.35738 (folder `14.50.35717`), Windows SDK 10.0.26100.0 | same compiler folder (`14.50.35717`) in the probe |
| 0 Setup-UE / engine probe | installed, OK | probe refused: bookkeeping only (see below) |
| 1 ProjectSandboxEditor, Target.cs as committed | built, 0 errors, 0 warnings | |
| 2 ProjectSandboxEditor, `UE_6_0_OR_LATER` arm | n/a | |
| 3 BuildPlugin `-FailOnWarnings`: errors / warnings (C4996) | OK, 0 / 0 | |
| 4 Tests alone: ran / floor 495 / failed | 495 / 495 / 0 | |
| 5 Add-on `-StrictIncludes -FailOnWarnings`: errors / warnings | OK, 0 / 0 | |
| 6 Tests with add-on: ran / floor 554 / failed | 554 / 554 / 0 | |
| 7 BuildPlugin `-StrictIncludes -FailOnWarnings`: errors / warnings | OK, 0 / 0 | |
| Build environment / settings / include order messages | two `[Upgrade]` notices only: set `BuildSettingsVersion.V8` and `EngineIncludeOrderVersion.Unreal5_9` | |

Deprecations (C4996) per engine:

| Symbol | 5.9 count | 6.0 count | Files |
|---|---|---|---|
| (none) | 0 | | |

**5.9 in short:** with the Target.cs files as committed (V7, `Unreal5_8`), everything that passes on
5.8 passes on this 5.9 preview: no error, no warning, no deprecation in plugin code, all tests.
Moving 5.9 to its own settings (V8, `Unreal5_9`) is what UBT suggests; nothing forces it.

### 6.0, first run (46523305034)

The leg stopped in `Setup-UE.ps1` after 15 s with `Result: Failed (FailedDueToEngineChange)`. UBT
had regenerated its makefile ("Creating makefile for UnrealEditor (BuildConfiguration.xml is
newer)"; the runner runs as the SYSTEM account) and listed 2,034 existing engine files a build would
rewrite: 1,016 `.modules`, 1,016 `.uclasses`, `UnrealEditor.version` and `UnrealEditor.target`. No
DLL, EXE, LIB or PDB: no engine compile or link was outdated. The maintainer confirms the editor is
built. The probe's action list was not written, because UBT stops before writing it when it
refuses. The probe was redesigned (above) so that bookkeeping does not stop the leg.

What the UnrealBuildTool source says (fork branch `ue6-main` at b8b715b, which is close to but not
the runner's `d629e9b`; line numbers are from b8b715b):

- All those files are the products of one action per target, WriteMetadata
  (`Build/UEBuildTarget.cs` 4503-4566; the engine part at 3786-3840). It is outdated when any
  produced file is missing or older than any prerequisite, and its prerequisites are every engine
  output of the target (DLLs, EXEs, import libraries), plus source-hash inputs
  (`Actions/Graph/ActionGraph.cs` 711 onwards, `IsIndividualActionOutdated`; `UEBuildTarget.cs` 3820-3830, 2648-2659). One
  binary relinked after the last metadata write, for example by another target, or one manifest
  missing, makes all 2,034 files "would be modified". It does not use the command-line history
  (`UseActionHistory = false`, 4542), and the engine action deliberately does not depend on its
  info file (4518-4529), so a regenerated makefile alone does not make it outdated.
- The makefile is regenerated when any BuildConfiguration.xml that UBT reads is newer than the
  makefile (`System/TargetMakefile.cs` 868-877). The list differs per account (each account's
  `AppData\Roaming\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml`;
  `Configuration/Xml/XmlConfig.cs` 286-358), but the comparison is with the shared makefile's
  time, so a regenerated makefile is newer than both accounts' files and does not flip back unless
  a config file is edited. `UnrealBuildTool.Env.BuildConfiguration.xml` is read but is not among
  those files (XmlConfig.cs 117-134), so it cannot invalidate the makefile.
- Rewriting: WriteMetadata writes a manifest only when its text changed and otherwise just touches
  it (`Modes/WriteMetadataMode.cs` 403-427). It keeps the BuildId of `UnrealEditor.version` unless
  an engine binary listed in a manifest is newer than that manifest (`CanRecycleBuildId`, 436-452);
  then all engine manifests get one new BuildId together. The editor reads the BuildId from
  `Engine\Binaries\Win64\UnrealEditor.modules` and skips any manifest with another BuildId
  (`Runtime/Core/Private/Modules/ModuleManager.cpp` 2053-2083). So: with the BuildId kept, the
  rewrite is harmless (times change, contents stay); with a new BuildId the engine still loads, but
  the maintainer's own C++ projects built against this tree need a rebuild of their manifests (the
  editor offers it; their binaries are not recompiled, as far as the source shows).
- Which case applies is not known yet: UBT's reasons are logged only at `-VeryVerbose`, which the
  redesigned probe uses, and the summary shows the BuildId before and after the leg.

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
  (hence the gate). UBT keeps only the plugin's own outputs for it (`UEBuildTarget.cs` 2326-2331,
  3583-3606); the game targets compile without linking (1494-1501). Its `-StrictIncludes` adds
  `-NoPCH -NoSharedPCH -DisableUnity`.
- `-NoEngineChanges` refuses a build when an action to run would rewrite an existing file under
  `Engine\`; new files are allowed (`Modes/BuildMode.cs` 710-727). `-ActionTypeFilter=<type>`
  keeps only outdated actions of that type, before that check (661-676), and
  `-WriteOutdatedActions` writes the remaining actions instead of running them, after deleting the
  outdated outputs it would rebuild (739-772); with `-NoEngineChanges` it stops before that
  deletion when an engine file is involved.

## Open questions the run must answer

1. (Answered: 5.9.0, CL 60738873; yes.)
2. (Answered: no deprecation in plugin code on this 5.9 preview; the `FApp` time functions are not
   reported.)
3. On 6.0: does UBT refuse the committed Target.cs as expected, and does the V9 / `Unreal6_0` arm
   build? Does the project compile as C++23 without changes?
4. On 6.0: errors beyond the `UE_LOG` deprecation (removed APIs, LiveLink, audio, HTTP, Slate), and
   the full C4996 list.
5. Do the automation tests reach their floors on both engines, and which fail?
6. Does the add-on build and pass on both engines (on 5.8 its tests did not run in the spike)?
7. Why the WriteMetadata action is outdated on the runner (the `-VeryVerbose` reasons), and whether
   its rewrite changes the engine BuildId. Is the UE 6 source tree's editor binaries up to date
   (engine gate)? Do
   UnrealBuildTool and AutomationTool build there from `Build.bat` / `RunUAT.bat`, and does
   BuildPlugin work against a source engine with the flags `Build-Plugin.ps1` passes (`-Rocket`,
   `-VS2022`)?
8. Which toolchain UBT picks on each engine (5.9: 14.50.35738; 6.0 to confirm).
9. How long each leg takes on the runner, for planning the nightly 6.0 preview leg.

## Not verified

The 5.9 results are from run 46523305034. Nothing has been built on 6.0 yet. The statements about
6.0 and about UnrealBuildTool come from reading engine sources at b8b715b, not the runner's tree.
Whether the gates hold on the runner (that no engine binary is linked) is checked by the next run.
