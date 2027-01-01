# SPDX-License-Identifier: GPL-3.0-only
# Packages MeloPresto Score for Windows x64 as an unsigned MSIX.
#
# By default, builds use the CI test identity (MeloPresto.Score.Candidate /
# CN=MeloPresto CI Candidate) and package version <MELOPRESTO_VERSION>.0.
#
# For Microsoft Store submissions, pass -StoreRelease (or set
# MELOPRESTO_MSIX_STORE_RELEASE=1). -StoreRelease uses the reserved Partner
# Center identity by default (Identity Name MeloPrestoLLC.MeloPrestoScore,
# Publisher CN=435FA384-C3AB-4BF0-8C19-C9EBC389E2F6); -IdentityName and
# -Publisher (or MELOPRESTO_MSIX_IDENTITY_NAME and MELOPRESTO_MSIX_PUBLISHER)
# override those defaults. Use -PackageVersion (or
# MELOPRESTO_MSIX_PACKAGE_VERSION) to supply a 4-part version when uploading a
# revised package: MSIX requires 4 numeric parts (Major.Minor.Build.Revision),
# Microsoft Store submissions require Revision to be 0, and every Partner
# Center upload must strictly increase the package version.
param(
    [switch]$StoreRelease,
    [string]$IdentityName = $env:MELOPRESTO_MSIX_IDENTITY_NAME,
    [string]$Publisher = $env:MELOPRESTO_MSIX_PUBLISHER,
    [string]$PackageVersion = $env:MELOPRESTO_MSIX_PACKAGE_VERSION
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$ciIdentityName = 'MeloPresto.Score.Candidate'
$ciPublisher = 'CN=MeloPresto CI Candidate'
$storeIdentityName = 'MeloPrestoLLC.MeloPrestoScore'
$storePublisher = 'CN=435FA384-C3AB-4BF0-8C19-C9EBC389E2F6'
# Written as a code point so that the script's own encoding cannot change it.
$expectedDisplayName = "MeloPresto$([char]0x2122) Score"
$expectedPublisherDisplayName = 'MeloPresto LLC'

$isStoreRelease = $StoreRelease.IsPresent -or (
    $env:MELOPRESTO_MSIX_STORE_RELEASE -and
    $env:MELOPRESTO_MSIX_STORE_RELEASE.Trim() -match '^(1|true|yes)$'
)

$version = (Get-Content MELOPRESTO_VERSION -Raw).Trim()
if ($version -notmatch '^(\d+)\.(\d+)\.(\d+)$') {
    throw "Invalid Score product version in MELOPRESTO_VERSION: '$version'"
}
foreach ($part in @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3])) {
    if ($part -lt 0 -or $part -gt 65535) {
        throw "Score product version component out of MSIX uint16 range (0..65535): '$version'"
    }
}

$effectivePackageVersion = if ([string]::IsNullOrWhiteSpace($PackageVersion)) {
    "$version.0"
} else {
    $PackageVersion.Trim()
}

if ($effectivePackageVersion -notmatch '^(\d+)\.(\d+)\.(\d+)\.(\d+)$') {
    throw "Invalid MSIX PackageVersion '$effectivePackageVersion': expected 4 numeric parts (Major.Minor.Build.0)"
}
$verParts = @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3], [int]$Matches[4])
foreach ($part in $verParts) {
    if ($part -lt 0 -or $part -gt 65535) {
        throw "MSIX PackageVersion component out of uint16 range (0..65535): '$effectivePackageVersion'"
    }
}
if ($verParts[3] -ne 0) {
    throw "Invalid MSIX PackageVersion '$effectivePackageVersion': the 4th part (revision) must be 0 for Microsoft Store submissions"
}

$trimmedIdentityName = if ($null -ne $IdentityName) { $IdentityName.Trim() } else { '' }
$trimmedPublisher = if ($null -ne $Publisher) { $Publisher.Trim() } else { '' }

if ($isStoreRelease) {
    if ([string]::IsNullOrWhiteSpace($trimmedIdentityName)) {
        $trimmedIdentityName = $storeIdentityName
    }
    if ([string]::IsNullOrWhiteSpace($trimmedPublisher)) {
        $trimmedPublisher = $storePublisher
    }
    if ($trimmedIdentityName -eq $ciIdentityName -or $trimmedPublisher -eq $ciPublisher) {
        throw 'StoreRelease mode rejects the CI test identity; supply the reserved Partner Center Identity Name and Publisher'
    }
    if ($trimmedIdentityName -match 'Candidate' -or $trimmedPublisher -match 'Candidate') {
        throw 'StoreRelease mode rejects any Identity Name or Publisher containing "Candidate"'
    }
    if ($trimmedPublisher -notmatch '^CN=') {
        throw "StoreRelease mode requires Publisher in X.500 DN form starting with 'CN=' (got '$trimmedPublisher')"
    }
    $effectiveIdentityName = $trimmedIdentityName
    $effectivePublisher = $trimmedPublisher
} else {
    $effectiveIdentityName = if ($trimmedIdentityName) { $trimmedIdentityName } else { $ciIdentityName }
    $effectivePublisher = if ($trimmedPublisher) { $trimmedPublisher } else { $ciPublisher }
}

$stage = Join-Path $PWD 'build.store-msix/stage'
$build = Join-Path $PWD 'build.store-msix'
$out = Join-Path $PWD 'store-artifacts'
if (Test-Path $stage) { throw 'Expected a clean MSIX staging directory' }
New-Item -ItemType Directory -Path $out -Force | Out-Null

cmake -S . -B $build -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl `
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$stage" `
    -DMUSE_APP_BUILD_MODE=release `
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
# The executable is a Windows GUI program, so redirect its standard output to a
# file and wait for it; assigning the call to a variable captures nothing.
$versionFile = Join-Path $build 'long-version.txt'
$versionRun = Start-Process -FilePath $exe.FullName -ArgumentList '--long-version' `
    -NoNewWindow -Wait -PassThru -RedirectStandardOutput $versionFile
$longVersion = [string](Get-Content $versionFile -Raw)
Write-Host $longVersion
# A development-mode build reports itself as an unstable prerelease.
if ($versionRun.ExitCode -ne 0 -or $longVersion -cmatch 'Unstable Prerelease|Development' -or
    $longVersion -cnotmatch 'Music Score Editor; Version') {
    throw "The MSIX payload is not a release-mode build (exit $($versionRun.ExitCode)): '$longVersion'"
}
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

$template = Get-Content buildscripts/packaging/store/AppxManifest.xml.in -Raw -Encoding utf8
$renderedManifest = $template.Replace('@IDENTITY_NAME@', [System.Security.SecurityElement]::Escape($effectiveIdentityName))
$renderedManifest = $renderedManifest.Replace('@PUBLISHER@', [System.Security.SecurityElement]::Escape($effectivePublisher))
$renderedManifest = $renderedManifest.Replace('@VERSION@', [System.Security.SecurityElement]::Escape($effectivePackageVersion))
$renderedManifest = $renderedManifest.Replace('@EXECUTABLE@', [System.Security.SecurityElement]::Escape($relativeExe))
if ($renderedManifest -match '@[A-Z0-9_]+@') {
    throw 'Rendered AppxManifest.xml still contains unreplaced template placeholders'
}
$renderedManifest | Set-Content (Join-Path $stage 'AppxManifest.xml') -Encoding utf8NoBOM

$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$makeappx = Get-ChildItem $sdk -Filter MakeAppx.exe -Recurse |
    Where-Object { $_.Directory.Name -eq 'x64' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (-not $makeappx) { throw 'Windows SDK x64 MakeAppx.exe not found' }

$packageFileName = if ($isStoreRelease) {
    "MeloPrestoScore-$effectivePackageVersion-x64-store-unsigned.msix"
} else {
    "MeloPrestoScore-$version-x64-unsigned.msix"
}
$package = Join-Path $out $packageFileName
& $makeappx.FullName pack /d $stage /p $package
& $makeappx.FullName unpack /p $package /d (Join-Path $build 'unpacked')

$unpackedDir = Join-Path $build 'unpacked'
$unpackedExe = Join-Path $unpackedDir $relativeExe
$networkAuthHits = @(Get-ChildItem $unpackedDir -Recurse -Filter '*NetworkAuth*' -ErrorAction SilentlyContinue)
if ($networkAuthHits.Count -gt 0) {
    throw "Unexpected QtNetworkAuth binary in unpacked MSIX: $($networkAuthHits.FullName -join ', ')"
}
$unpackedExePosix = "build.store-msix/unpacked/bin/$($exe.Name)"
bash -c "python3 tools/lib/check-store-endpoints.py '$unpackedExePosix'"
if ($LASTEXITCODE -ne 0) {
    throw "Unpacked MSIX failed cloud endpoint check"
}

$manifestPath = Join-Path $unpackedDir 'AppxManifest.xml'
[xml]$manifest = Get-Content $manifestPath -Raw -Encoding utf8
$visualElements = $manifest.Package.Applications.Application.SelectSingleNode('*[local-name()="VisualElements"]')
$visualDisplayName = if ($visualElements) { $visualElements.GetAttribute('DisplayName') } else { '' }
$propertiesDisplayName = [string]$manifest.Package.Properties.DisplayName
$publisherDisplayName = [string]$manifest.Package.Properties.PublisherDisplayName

if ($manifest.Package.Identity.Name -ne $effectiveIdentityName -or
    $manifest.Package.Identity.Publisher -ne $effectivePublisher -or
    $manifest.Package.Identity.Version -ne $effectivePackageVersion -or
    $manifest.Package.Identity.ProcessorArchitecture -ne 'x64' -or
    $propertiesDisplayName -ne $expectedDisplayName -or
    $publisherDisplayName -ne $expectedPublisherDisplayName -or
    $visualDisplayName -ne $expectedDisplayName -or
    $propertiesDisplayName -match 'candidate' -or
    $visualDisplayName -match 'candidate' -or
    $manifest.Package.Applications.Application.Executable -ne $relativeExe -or
    (-not (Test-Path (Join-Path (Join-Path $build 'unpacked') $relativeExe))) -or
    (Test-Path (Join-Path $build 'unpacked/AppxSignature.p7x'))) {
    throw 'Extracted MSIX failed identity, display-name, publisher display-name, version, payload, or unsigned-package checks'
}

if ($isStoreRelease -and (
    $manifest.Package.Identity.Name -eq $ciIdentityName -or
    $manifest.Package.Identity.Publisher -eq $ciPublisher -or
    $manifest.Package.Identity.Name -match 'Candidate' -or
    $manifest.Package.Identity.Publisher -match 'Candidate')) {
    throw 'Extracted StoreRelease MSIX still carries a CI or Candidate identity'
}

Write-Host "Packed MSIX: $package (Identity=$($manifest.Package.Identity.Name), Publisher=$($manifest.Package.Identity.Publisher), PublisherDisplayName=$publisherDisplayName, Version=$($manifest.Package.Identity.Version), StoreRelease=$isStoreRelease)"
