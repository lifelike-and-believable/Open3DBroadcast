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
# builds the engine. It checks that the editor is there and asks UBT, without building, whether the
# UnrealEditor target is up to date: -NoEngineChanges stops before UBT deletes or rewrites an
# existing engine file, and -WriteOutdatedActions lists the remaining actions instead of running them.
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
  $probeLog = Join-Path $LogDir "EngineProbe-UBT.log"
  $probeActions = Join-Path $LogDir "EngineProbe-OutdatedActions.json"
  if (Test-Path -LiteralPath $probeActions) { Remove-Item -LiteralPath $probeActions -Force }
  $buildBat = Join-Path $UEPath "Engine\Build\BatchFiles\Build.bat"
  Write-Host "Checking that UnrealEditor Win64 Development is up to date (log: $probeLog)"
  & $buildBat UnrealEditor Win64 Development -WaitMutex -NoEngineChanges "-WriteOutdatedActions=$probeActions" | Tee-Object -FilePath $probeLog
  $probeExit = $LASTEXITCODE
  if ($probeExit -ne 0) {
    Write-Error "The engine probe failed with exit code $probeExit; the engine at $UEPath is out of date or UBT could not run. Build UnrealEditor Win64 Development there first. See $probeLog."
    exit 1
  }
  if (!(Test-Path -LiteralPath $probeActions)) {
    Write-Error "The engine probe wrote no action list ($probeActions). See $probeLog."
    exit 1
  }
  $outdated = @([regex]::Matches((Get-Content -LiteralPath $probeActions -Raw), '"StatusDescription"\s*:\s*"([^"]*)"') | ForEach-Object { $_.Groups[1].Value })
  if ($outdated.Count -gt 0) {
    $outdated | Select-Object -First 20 | ForEach-Object { Write-Host "  outdated: $_" }
    Write-Error "UnrealEditor Win64 Development in $UEPath has $($outdated.Count) action(s) to run. Build it there first; CI does not build the engine."
    exit 1
  }
  Write-Host "[OK] Source engine: UnrealEditor Win64 Development is up to date"
}

$resolvedUE = (Resolve-Path -LiteralPath $UEPath).Path
Write-Host "[OK] UE setup OK: $resolvedUE"
Write-Host "[OK] RunUAT found: $UAT"
exit 0
