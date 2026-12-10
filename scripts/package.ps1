# Builds Release and the offline installer: dist\GibAudio-<version>-Setup.exe
#   powershell -ExecutionPolicy Bypass -File scripts\package.ps1 [-SkipBuild]
param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build\pkg'

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Config Release -BuildDir $build
    if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
}

# Version from the generated header (CMakeLists.txt: GIB_VERSION_LABEL)
$hdr = Get-Content (Join-Path $build 'generated\gib_version.h') -Raw
$label = [regex]::Match($hdr, 'GIB_VERSION_LABEL "([^"]+)"').Groups[1].Value
$num = [regex]::Match($label, '^\d+\.\d+\.\d+').Value + '.0'
if (-not $label) { throw 'no version in gib_version.h' }

# Tests must pass before anything ships.
foreach ($t in 'gibdsp_tests', 'playback_tests', 'apo_host_test') {
    & (Join-Path $build "$t.exe") | Out-Null
    if ($LASTEXITCODE) { throw "$t failed ($LASTEXITCODE)" }
}
$selftest = Join-Path $build 'selftest.txt'
Start-Process -Wait -FilePath (Join-Path $build 'GibAudio.exe') -ArgumentList '--selftest', $selftest
if (-not (Select-String -Path $selftest -Pattern 'ALL PASSED' -Quiet)) { throw "app self-test failed: see $selftest" }

# Stage
$dist = Join-Path $root 'dist'
$stage = Join-Path $dist 'stage'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force (Join-Path $stage 'apo') | Out-Null
Copy-Item (Join-Path $build 'GibAudio.exe'), (Join-Path $build 'GibAudioApoSetup.exe') $stage
Copy-Item (Join-Path $build 'GibAudioApo.dll') (Join-Path $stage 'apo')
Copy-Item -Recurse (Join-Path $build 'presets') (Join-Path $stage 'presets')
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'LICENSE.txt')
Copy-Item (Join-Path $root 'README.md') $stage

# Inno Setup (winget install JRSoftware.InnoSetup)
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 not found: winget install JRSoftware.InnoSetup' }
& $iscc /Q "/DAppVersion=$label" "/DNumVersion=$num" "/DStage=$stage" "/O$dist" (Join-Path $root 'installer\GibAudio.iss')
if ($LASTEXITCODE) { throw "ISCC failed ($LASTEXITCODE)" }

$out = Join-Path $dist "GibAudio-$label-Setup.exe"
$hash = (Get-FileHash $out -Algorithm SHA256).Hash
"$hash  GibAudio-$label-Setup.exe" | Set-Content -Encoding ascii "$out.sha256"
Write-Host ("Built {0} ({1:N1} MB)`nSHA256 {2}" -f $out, ((Get-Item $out).Length / 1MB), $hash)
