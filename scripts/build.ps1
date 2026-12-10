# Builds GibAudio with the MSVC toolchain from Visual Studio (Build Tools) 2022.
# Usage:  .\scripts\build.ps1 [-Config Release|Debug] [-Clean]
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')] [string]$Config = 'Release',
    [switch]$Clean,
    [switch]$NoApp,  # DSP library, tests and bench only
    [string]$BuildDir = ''   # default: build\<Config>
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = if ($BuildDir) { $BuildDir } else { Join-Path $root "build\$Config" }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ build tools not found' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$cmakeDir = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'

if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

# Import the vcvars environment into this PowerShell session.
# (vcvars itself calls vswhere, so the Installer folder must be on PATH.)
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
cmd /c "`"$vcvars`" >nul 2>nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$cmakeDir\CMake\bin;$cmakeDir\Ninja;$env:PATH"

$app = if ($NoApp) { 'OFF' } else { 'ON' }
cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DGIB_BUILD_APP=$app"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
exit $LASTEXITCODE
