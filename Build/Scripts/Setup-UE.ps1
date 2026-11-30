param(
  [string]$UEPath = "C:\Program Files\Epic Games\UE_5.7",
  # X.Y the engine at UEPath must be (ADR 0014); checked against Engine\Build\Build.version. Empty: no check.
  [string]$EngineVersion,
  # Source builds only: where the engine probe writes its UBT output and action list (default: temp).
  [string]$LogDir
)

# Trim accidental quotes that may be passed from CI or shell wrappers
$UEPath = $UEPath.Trim('"', "'")

if (!(Test-Path -LiteralPath $UEPath)) {
  Write-Error "UE path not found: $UEPath"
  exit 1
}

$UAT = Join-Path -Path $UEPath -ChildPath "Engine\Build\BatchFiles\RunUAT.bat"
if (!(Test-Path -LiteralPath $UAT)) {
  Write-Error "RunUAT not found under $UEPath"
  exit 1
}

if ($EngineVersion) {
  $buildVersion = Join-Path -Path $UEPath -ChildPath "Engine\Build\Build.version"
  if (!(Test-Path -LiteralPath $buildVersion)) {
    Write-Error "Build.version not found under $UEPath; cannot confirm it is UE $EngineVersion"
    exit 1
  }
  $engine = Get-Content -LiteralPath $buildVersion -Raw | ConvertFrom-Json
  $actual = "$($engine.MajorVersion).$($engine.MinorVersion)"
  if ($actual -ne $EngineVersion) {
    Write-Error "$UEPath is UE $actual.$($engine.PatchVersion), not UE $EngineVersion"
    exit 1
  }
  Write-Host "[OK] Engine version: $actual.$($engine.PatchVersion)"
}

# A source build (no Engine\Build\InstalledBuild.txt, e.g. the UE 6 tree at C:\UE6Source\UE6) has no
# precompiled engine: BuildPlugin and every UBT build of a project would compile any engine module
# that is missing or out of date, which can take hours on the shared runner. This script never
# builds the engine. It checks that the editor is there, then:
#  1. records, without gating, what UBT would change for UnrealEditor: -NoEngineChanges stops before
#     any file is deleted or written and lists the existing engine files a build would change, and
#     -VeryVerbose puts UBT's reasons ("Prerequisite ... is newer") in the log. Bookkeeping files
#     (.modules, .uclasses, .version, .target) may be listed: builds rewrite them, binaries stay.
#  2. fails unless Test-NoEngineBuild.ps1 finds no engine binary to link for UnrealEditor, which
#     covers engine compilation too (an outdated compile makes its link outdated).
if (Test-Path -LiteralPath (Join-Path $UEPath "Engine\Build\InstalledBuild.txt")) {
  Write-Host "[OK] Installed engine build"
} else {
  Write-Host "Source engine build (no Engine\Build\InstalledBuild.txt)"
  foreach ($needed in @("Engine\Binaries\Win64\UnrealEditor.exe", "Engine\Binaries\Win64\UnrealEditor-Cmd.exe", "Engine\Build\BinaryPrerequisitesMarker.dat")) {
    if (!(Test-Path -LiteralPath (Join-Path $UEPath $needed))) {
      Write-Error "$needed not found under $UEPath. Run Setup.bat and build UnrealEditor Win64 Development in that tree first; CI does not build the engine."
      exit 1
    }
  }
  if (-not $LogDir) { $LogDir = [IO.Path]::GetTempPath() }
  New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
  $buildBat = Join-Path $UEPath "Engine\Build\BatchFiles\Build.bat"
  $probeLog = Join-Path $LogDir "EngineProbe-All.log"
  $probeActions = Join-Path $LogDir "EngineProbe-All-OutdatedActions.json"
  Write-Host "Recording what building UnrealEditor Win64 Development would change (log: $probeLog)"
  # The log is long with -VeryVerbose, so it goes to the file only.
  & $buildBat UnrealEditor Win64 Development -WaitMutex -NoHotReload -NoEngineChanges -VeryVerbose "-WriteOutdatedActions=$probeActions" | Out-File -FilePath $probeLog -Encoding utf8
  Write-Host "UnrealBuildTool exited with $LASTEXITCODE (not a gate: bookkeeping files alone also make it fail)"
  Get-Content -LiteralPath $probeLog | Select-String -Pattern 'Building would modify|Result:|is newer than the last execution|doesn''t exist\.' | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }

  & (Join-Path $PSScriptRoot "Test-NoEngineBuild.ps1") -UEPath $UEPath -Target UnrealEditor -LogDir $LogDir -Label "EngineProbe-Link"
  if ($LASTEXITCODE -ne 0) {
    Write-Error "Building in $UEPath would build engine binaries. Build UnrealEditor Win64 Development there first; CI does not build the engine."
    exit 1
  }
}

$resolvedUE = (Resolve-Path -LiteralPath $UEPath).Path
Write-Host "[OK] UE setup OK: $resolvedUE"
Write-Host "[OK] RunUAT found: $UAT"
exit 0
