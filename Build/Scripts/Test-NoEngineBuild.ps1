# Asks UnrealBuildTool, without building anything, whether building a target with a SOURCE engine
# would compile or link an engine binary. The spike's UE 6 leg (C:\UE6Source\UE6) runs it before
# every UBT build that could otherwise rebuild the engine on the shared runner
# (docs/roadmap/engine-version-5.9-6.0-spike.md).
#
# It runs Build.bat <Target> Win64 Development with
#   -ActionTypeFilter=Link       only the outdated link actions are kept. An engine module whose
#                                sources changed has an outdated compile action, which makes its
#                                link action outdated too, so engine compilation shows up here.
#                                Engine bookkeeping (the WriteMetadata action: .modules, .uclasses,
#                                .version, .target) and shared PCH variants are not link actions.
#   -NoEngineChanges             UBT stops with FailedDueToEngineChange before it deletes or writes
#                                anything if a kept action would rewrite an existing engine file.
#   -WriteOutdatedActions=<json> the kept actions are written to the file instead of being run.
# The target passes when UBT exits 0 and no action in the file produces a file under <UEPath>\Engine
# (a new engine binary, which -NoEngineChanges allows). UHT and code generation still run, as in
# any UBT invocation, and UBT saves its makefile.
#
# Exit codes: 0 no engine binary would be built; 1 one would be, or UBT failed (see the log);
# 2 bad arguments.
param(
  [Parameter(Mandatory = $true)][string]$UEPath,
  [Parameter(Mandatory = $true)][string]$Target,
  [string]$ProjectFile,
  [Parameter(Mandatory = $true)][string]$LogDir,
  # Names the log (<Label>.log) and the action list (<Label>-OutdatedLinks.json) in LogDir.
  [Parameter(Mandatory = $true)][string]$Label,
  # The target-wide flags the real build passes (for example -NoPCH -NoSharedPCH -DisableUnity),
  # since on a source engine they apply to engine modules too and can make their links outdated.
  [string[]]$ExtraArgs = @()
)

function Write-Failure([string]$Message) {
  # ::error:: is a GitHub Actions annotation; elsewhere it is just a message.
  Write-Host "::error::$Message"
}

$UEPath = $UEPath.Trim('"', "'")
$buildBat = Join-Path $UEPath "Engine\Build\BatchFiles\Build.bat"
if (!(Test-Path -LiteralPath $buildBat)) {
  Write-Failure "Build.bat not found under $UEPath"
  exit 2
}
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$log = Join-Path $LogDir "$Label.log"
$json = Join-Path $LogDir "$Label-OutdatedLinks.json"
if (Test-Path -LiteralPath $json) { Remove-Item -LiteralPath $json -Force }

$ubtArgs = @($Target, "Win64", "Development")
if ($ProjectFile) { $ubtArgs += "-Project=$ProjectFile" }
$ubtArgs += $ExtraArgs
$ubtArgs += @("-WaitMutex", "-NoHotReload", "-NoEngineChanges", "-ActionTypeFilter=Link", "-WriteOutdatedActions=$json")
Write-Host "Checking that building $Target would link no engine binary (log: $log)"
& $buildBat $ubtArgs | Tee-Object -FilePath $log
$ubtExit = $LASTEXITCODE
if ($ubtExit -ne 0) {
  Write-Failure "${Label}: UnrealBuildTool exited with $ubtExit and built nothing. Either an existing engine binary would be relinked (listed under 'Building would modify' above) or the target is invalid. See $log."
  exit 1
}
if (!(Test-Path -LiteralPath $json)) {
  Write-Failure "${Label}: UnrealBuildTool wrote no action list ($json). See $log."
  exit 1
}

$engineDir = (Join-Path (Resolve-Path -LiteralPath $UEPath).Path "Engine").TrimEnd('\') + '\'
$actions = @((Get-Content -LiteralPath $json -Raw | ConvertFrom-Json).Actions)
$engineLinks = @($actions | Where-Object {
  @($_.ProducedItems | Where-Object { $_.StartsWith($engineDir, [StringComparison]::OrdinalIgnoreCase) }).Count -gt 0
})
Write-Host "${Label}: $($actions.Count) outdated link action(s), $($engineLinks.Count) producing files under $engineDir"
if ($engineLinks.Count -gt 0) {
  $engineLinks | Select-Object -First 10 | ForEach-Object { Write-Host "  engine link: $($_.StatusDescription)" }
  Write-Failure "${Label}: building $Target would link $($engineLinks.Count) engine binary(ies). Build the engine at the desk first; CI does not build it."
  exit 1
}
Write-Host "[OK] ${Label}: building $Target links no engine binary"
exit 0
