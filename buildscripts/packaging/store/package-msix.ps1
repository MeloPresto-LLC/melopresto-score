# SPDX-License-Identifier: GPL-3.0-only
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$version = (Get-Content MELOPRESTO_VERSION -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid Score product version' }
$stage = Join-Path $PWD 'build.store-msix/stage'
$build = Join-Path $PWD 'build.store-msix'
$out = Join-Path $PWD 'store-artifacts'
if (Test-Path $stage) { throw 'Expected a clean MSIX staging directory' }
New-Item -ItemType Directory -Path $out -Force | Out-Null

cmake -S . -B $build -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl `
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$stage" `
    -DMUSESCORE_BUILD_CONFIGURATION=app -DMELO_SCORE_STORE_BUILD=ON `
    -DMUE_RUN_WINDEPLOYQT=ON -DMUE_DOWNLOAD_SOUNDFONT=OFF -DMUSE_MODULE_AUDIO_EXPORT=OFF
bash buildscripts/packaging/store/check-store-linkage.sh build.store-msix
cmake --build $build
cmake --install $build

# The Windows executable uses the engine major, independent of package version.
$executables = @(Get-ChildItem (Join-Path $stage 'bin') -File |
    Where-Object { $_.Name -match '^MuseScore[0-9]+\.exe$' })
if ($executables.Count -ne 1) { throw 'Expected exactly one installed MuseScore engine executable' }
$exe = $executables[0]
$relativeExe = "bin\$($exe.Name)"
bash tools/check-store-profile.sh build.store-msix "build.store-msix/stage/bin/$($exe.Name)"
bash buildscripts/packaging/store/check-staged-package.sh build.store-msix/stage
& $exe.FullName --long-version
Copy-Item LICENSE.txt (Join-Path $stage 'LICENSE.txt')

$assets = Join-Path $stage 'Assets'
New-Item -ItemType Directory -Path $assets | Out-Null
Add-Type -AssemblyName System.Drawing
$image = [System.Drawing.Image]::FromFile((Resolve-Path 'share/icons/melopresto/MeloPrestoScore.png').Path)
try {
    foreach ($item in @(@('Square44x44Logo.png',44),@('Square150x150Logo.png',150),@('StoreLogo.png',50))) {
        $bitmap = [System.Drawing.Bitmap]::new($image, [int]$item[1], [int]$item[1])
        try { $bitmap.Save((Join-Path $assets $item[0]), [System.Drawing.Imaging.ImageFormat]::Png) }
        finally { $bitmap.Dispose() }
    }
} finally { $image.Dispose() }

$template = Get-Content buildscripts/packaging/store/AppxManifest.xml.in -Raw
$template.Replace('@VERSION@', "$version.0").Replace('@EXECUTABLE@', $relativeExe) | Set-Content (Join-Path $stage 'AppxManifest.xml') -Encoding utf8NoBOM
$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$makeappx = Get-ChildItem $sdk -Filter MakeAppx.exe -Recurse |
    Where-Object { $_.Directory.Name -eq 'x64' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (-not $makeappx) { throw 'Windows SDK x64 MakeAppx.exe not found' }
$package = Join-Path $out "MeloPrestoScore-$version-x64-unsigned.msix"
& $makeappx.FullName pack /d $stage /p $package
& $makeappx.FullName unpack /p $package /d (Join-Path $build 'unpacked')
$manifestPath = Join-Path $build 'unpacked/AppxManifest.xml'
[xml]$manifest = Get-Content $manifestPath -Raw
if ($manifest.Package.Identity.Version -ne "$version.0" -or
    $manifest.Package.Identity.ProcessorArchitecture -ne 'x64' -or
    $manifest.Package.Applications.Application.Executable -ne $relativeExe -or
    (-not (Test-Path (Join-Path (Join-Path $build 'unpacked') $relativeExe))) -or
    (Test-Path (Join-Path $build 'unpacked/AppxSignature.p7x'))) {
    throw 'Extracted MSIX failed identity, payload, or unsigned-candidate checks'
}
