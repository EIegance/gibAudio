# Builds Release and the offline installer: dist\gibAudio-<version>-Setup.exe
#   powershell -ExecutionPolicy Bypass -File scripts\package.ps1 [-SkipBuild]
param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build\pkg'

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Config Release -BuildDir $build -Clean
    if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
}

# Version from the generated header (CMakeLists.txt: GIB_VERSION_LABEL)
$hdr = Get-Content (Join-Path $build 'generated\gib_version.h') -Raw
$label = [regex]::Match($hdr, 'GIB_VERSION_LABEL "([^"]+)"').Groups[1].Value
$num = [regex]::Match($label, '^\d+\.\d+\.\d+').Value + '.0'
if (-not $label) { throw 'no version in gib_version.h' }

# Tests must pass before anything ships.
foreach ($t in 'gibdsp_tests', 'drive_tests', 'playback_tests', 'enhance_tests', 'ai_denoise_tests', 'apo_host_test') {
    & (Join-Path $build "$t.exe") | Out-Null
    if ($LASTEXITCODE) { throw "$t failed ($LASTEXITCODE)" }
}
$selftest = Join-Path $build 'selftest.txt'
Start-Process -Wait -FilePath (Join-Path $build 'gibAudio.exe') -ArgumentList '--selftest', $selftest
if (-not (Select-String -Path $selftest -Pattern 'ALL PASSED' -Quiet)) { throw "app self-test failed: see $selftest" }

# Stage
$dist = Join-Path $root 'dist'
$stage = Join-Path $dist 'stage'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force (Join-Path $stage 'apo') | Out-Null
# explicit target names: Windows keeps a file's old capitalization when it's overwritten
foreach ($f in 'gibAudio.exe', 'gibAudioApoSetup.exe') { Copy-Item (Join-Path $build $f) (Join-Path $stage $f) }
Copy-Item (Join-Path $build 'gibAudioApo.dll') (Join-Path $stage 'apo\gibAudioApo.dll')
Copy-Item -Recurse (Join-Path $build 'presets') (Join-Path $stage 'presets')
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'LICENSE.txt')
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.md') (Join-Path $stage 'THIRD_PARTY_NOTICES.md')
Copy-Item (Join-Path $root 'README.md') $stage

# Inno Setup (winget install JRSoftware.InnoSetup)
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 not found: winget install JRSoftware.InnoSetup' }
Get-ChildItem $dist -Filter '*-Setup.exe*' | Remove-Item -Force   # old outputs (and their capitalization)
& $iscc /Q "/DAppVersion=$label" "/DNumVersion=$num" "/DStage=$stage" "/O$dist" (Join-Path $root 'installer\gibAudio.iss')
if ($LASTEXITCODE) { throw "ISCC failed ($LASTEXITCODE)" }

$out = Join-Path $dist "gibAudio-$label-Setup.exe"
$hash = (Get-FileHash $out -Algorithm SHA256).Hash
"$hash  gibAudio-$label-Setup.exe" | Set-Content -Encoding ascii "$out.sha256"
Write-Host ("Built {0} ({1:N1} MB)`nSHA256 {2}" -f $out, ((Get-Item $out).Length / 1MB), $hash)
