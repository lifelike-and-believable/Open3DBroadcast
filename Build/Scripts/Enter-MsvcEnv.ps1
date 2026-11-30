param(
  # MSVC toolset to select, as vcvarsall's -vcvars_ver takes it (for example 14.44).
  # Empty: the default toolset of the newest Visual Studio install.
  [string]$Toolset = '',
  [string]$Arch = 'x64'
)

# Puts the MSVC build environment (cl.exe, INCLUDE, LIB, Visual Studio's CMake and Ninja) into
# the later steps of a GitHub Actions job: runs vcvarsall.bat and writes every variable it
# changed to GITHUB_ENV. Replaces the ilammy/msvc-dev-cmd action, which has no Node 24 release.

$ErrorActionPreference = 'Stop'

if (!$env:GITHUB_ENV) {
  Write-Error 'GITHUB_ENV is not set: this script is for a GitHub Actions job.'
  exit 1
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
  Write-Error "vswhere not found at $vswhere"
  exit 1
}

# Newest install first. With -Toolset, the newest install that holds that toolset: a machine can
# have several installs, each with its own set (the CI runner has two).
$vcvars = $null
foreach ($install in @(& $vswhere -products * -prerelease -sort -property installationPath)) {
  $candidate = Join-Path $install 'VC\Auxiliary\Build\vcvarsall.bat'
  if (!(Test-Path -LiteralPath $candidate)) { continue }
  if ($Toolset) {
    $tools = Join-Path $install 'VC\Tools\MSVC'
    if (!(Get-ChildItem -LiteralPath $tools -Directory -Filter "$Toolset*" -ErrorAction SilentlyContinue)) { continue }
  }
  $vcvars = $candidate
  break
}
if (!$vcvars) {
  $wanted = if ($Toolset) { "the MSVC $Toolset toolset" } else { 'the MSVC tools' }
  Write-Error "No Visual Studio install with $wanted was found."
  exit 1
}

# A batch file, so that quoting the vcvarsall path is cmd's business only. Everything after the
# marker line is the environment vcvarsall left behind.
$marker = '----o3d-msvc-env----'
$versionArg = if ($Toolset) { "-vcvars_ver=$Toolset" } else { '' }
$tempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$batch = Join-Path $tempRoot "o3d-msvc-env-$PID.cmd"
Set-Content -LiteralPath $batch -Encoding ASCII -Value @(
  '@echo off',
  "call `"$vcvars`" $Arch $versionArg",
  'if errorlevel 1 exit /b 1',
  "echo $marker",
  'set'
)
$output = @(& cmd.exe /d /c $batch)
$exitCode = $LASTEXITCODE
Remove-Item -LiteralPath $batch

$markerIndex = [array]::IndexOf($output, $marker)
$banner = if ($markerIndex -ge 0) { $output[0..$markerIndex] } else { $output }
$banner | Where-Object { $_ -ne $marker } | ForEach-Object { Write-Host $_ }
# vcvarsall reports some failures (an unknown -vcvars_ver, for one) as text with exit code 0.
if ($exitCode -ne 0 -or $markerIndex -lt 0 -or ($banner -match '\[ERROR')) {
  Write-Error "vcvarsall.bat failed ($vcvars $Arch $versionArg)."
  exit 1
}

$changed = 0
$newEnv = @{}
foreach ($line in $output[($markerIndex + 1)..($output.Count - 1)]) {
  $split = $line.IndexOf('=')
  if ($split -lt 1) { continue }
  $name = $line.Substring(0, $split)
  $value = $line.Substring($split + 1)
  $newEnv[$name] = $value
  if ([Environment]::GetEnvironmentVariable($name) -cne $value) {
    # Not Out-File: Windows PowerShell would write UTF-16 or a byte order mark.
    [IO.File]::AppendAllText($env:GITHUB_ENV, "$name=$value`n")
    $changed++
  }
}

if ($Toolset -and !("$($newEnv['VCToolsVersion'])".StartsWith($Toolset))) {
  Write-Error "Asked for MSVC $Toolset, got VCToolsVersion '$($newEnv['VCToolsVersion'])'."
  exit 1
}
$cl = $newEnv['Path'].Split(';') | Where-Object { $_ -and (Test-Path -LiteralPath (Join-Path $_ 'cl.exe')) } | Select-Object -First 1
if (!$cl) {
  Write-Error 'cl.exe is not on the PATH vcvarsall produced.'
  exit 1
}
Write-Host "[OK] MSVC $($newEnv['VCToolsVersion']) ($Arch): cl.exe in $cl; $changed variables written to GITHUB_ENV."
exit 0
