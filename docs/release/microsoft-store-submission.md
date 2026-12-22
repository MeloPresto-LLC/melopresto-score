# MeloPresto Score Microsoft Store Submission Guide

This document covers Microsoft Store packaging, manifest identity and version
rules, restricted-capability justification, certification notes, Windows App
Certification Kit (WACK) verification, and clean-machine startup checks for
the Windows x64 MSIX build of MeloPresto Score.

## Package identity and display names

The manifest template at
[AppxManifest.xml.in](../../buildscripts/packaging/store/AppxManifest.xml.in)
declares `@IDENTITY_NAME@`, `@PUBLISHER@`, `@VERSION@`, and `@EXECUTABLE@`
placeholders, and sets both `Properties/DisplayName` and
`uap:VisualElements/@DisplayName` to `MeloPresto Score`.

- **Hosted CI builds (default):** running
  `buildscripts/packaging/store/package-msix.ps1` without `-StoreRelease`
  populates the CI test identity (`MeloPresto.Score.Candidate` /
  `CN=MeloPresto CI Candidate`). Never submit a package built with the CI test
  identity to Partner Center.
- **Microsoft Store submission builds:** run `package-msix.ps1` with
  `-StoreRelease`. It uses the reserved Partner Center identity by default:

| Partner Center field | Value |
| --- | --- |
| `Package/Identity/Name` | `MeloPrestoLLC.MeloPrestoScore` |
| `Package/Identity/Publisher` | `CN=435FA384-C3AB-4BF0-8C19-C9EBC389E2F6` |
| `Package/Properties/PublisherDisplayName` | `MeloPresto LLC` |
| Package Family Name | `MeloPrestoLLC.MeloPrestoScore_fdj562q59kfhg` |
| Store ID | `9NP5V5WM273T` |
| Store URL (once published) | `https://apps.microsoft.com/detail/9NP5V5WM273T` |

```powershell
./buildscripts/packaging/store/package-msix.ps1 -StoreRelease -PackageVersion "1.0.0.0"
```

  This produces the unsigned Store-upload package
  `store-artifacts/MeloPrestoScore-1.0.0.0-x64-store-unsigned.msix`.
  `-IdentityName` and `-Publisher` override the defaults if Partner Center ever
  reassigns the identity. The manifest template sets
  `Properties/PublisherDisplayName` to `MeloPresto LLC`, and `package-msix.ps1`
  verifies it in the unpacked package.

The same values can be supplied via environment variables:
`MELOPRESTO_MSIX_STORE_RELEASE=1`, `MELOPRESTO_MSIX_IDENTITY_NAME`,
`MELOPRESTO_MSIX_PUBLISHER`, and `MELOPRESTO_MSIX_PACKAGE_VERSION`.

In `-StoreRelease` mode, `package-msix.ps1` fails if either identity field
matches the CI test identity or contains `Candidate`, and verifies
the unpacked `AppxManifest.xml` inside the finished MSIX matches the supplied
values. Confirm that the reserved Microsoft Store display name matches
`MeloPresto Score` in the manifest.

## Package version rules

MSIX requires a 4-part numeric version (`Major.Minor.Build.Revision`), where
each component is an integer in `0..65535`:

- By default, `package-msix.ps1` uses `<MELOPRESTO_VERSION>.0` (for example,
  `1.0.0.0`).
- **The 4th part (revision) must be `0`** for Microsoft Store submissions
  (Partner Center reserves the revision field for Store packaging).
- **Every Partner Center upload must strictly increase the package version**
  (for example, `1.0.0.0` -> `1.0.1.0` -> `1.0.2.0`). Use `-PackageVersion`
  when re-uploading a submission package without changing `MELOPRESTO_VERSION`.
  `package-msix.ps1` validates both the 4-part numeric format and the `.0`
  revision requirement before packing.

## `runFullTrust` restricted-capability justification

Use the following text when Partner Center prompts for justification of the
restricted `runFullTrust` capability declared in `AppxManifest.xml.in`:

> MeloPresto Score is a full-trust Windows music notation editor built on Qt
> (Win32), WinMM MIDI, and a local loopback listener on `127.0.0.1` for
> optional pairing with MeloPresto Jammer. Score works as a standalone offline
> notation editor without any network or companion device attached. Full-trust
> Win32 execution is required for the Qt Win32 application runtime, WinMM
> MIDI device I/O (used for hardware MIDI controllers and optional Android
> USB-MIDI note entry), and local loopback TCP connections to `127.0.0.1` for
> optional MeloPresto Jammer pairing (including optional iPhone USB tunneling
> through the local `127.0.0.1:27015` `usbmuxd` endpoint when installed by the
> user). Score does not install drivers, elevate privileges, or run background
> services.

## Notes for certification

Include the following text in the Partner Center **Notes for certification**
field:

> MeloPresto Score is a standalone music notation editor for Windows. It starts
> and edits, saves, imports, and exports scores without any external companion
> software, network connection, or hardware attached.
>
> Optional pairing with MeloPresto Jammer is off by default and starts only
> when the user opens the Jammer Link control:
> - Local-network pairing uses a user-initiated local listener on the user's
>   LAN.
> - Optional Android USB-MIDI pairing uses standard Windows WinMM MIDI with no
>   extra driver.
> - Optional iPhone USB pairing depends on the Windows `usbmuxd` service (Apple
>   Mobile Device Service on `127.0.0.1:27015`), which is installed separately
>   by Apple's free "Apple Devices" app from the Microsoft Store (or iTunes).
>   MeloPresto Score does not bundle or install that service. When the service
>   is absent, Score starts normally without crashing; if the user explicitly
>   selects iPhone USB pairing without it, Score displays its named diagnostic
>   (`usbmux.windows-apple-devices-missing`) and offers a link to the Microsoft
>   Store page for Apple Devices.
>
> No sign-in account is required to test MeloPresto Score.

## Windows App Certification Kit (WACK) procedure (`windows-2025` runner or Windows 11)

Run WACK on the final Partner Center-identity MSIX before uploading to Partner
Center, and fix every reported failure. WACK failures usually recur during
Microsoft Store certification.

### 1. Install WACK from the Windows SDK (if not already present)

Check whether `appcert.exe` is already installed at
`C:\Program Files (x86)\Windows Kits\10\App Certification Kit\appcert.exe`. If it
is absent on a `windows-2025` GitHub Actions runner or clean Windows 11 test
machine, install the Windows App Certification Kit feature from the Windows 11
SDK:

```powershell
# Download the current Windows 11 SDK installer (winsdksetup.exe) and install
# only the Windows App Certification Kit feature silently:
.\winsdksetup.exe /features OptionId.WindowsSoftwareLogoToolkit /quiet /norestart
```

### 2. Test-sign a local copy for WACK inspection

`appcert.exe` requires the MSIX package to be installable on the test machine.
Keep the Store submission MSIX unsigned (Partner Center signs submitted
packages) and sign a **temporary copy** with an ephemeral self-signed
certificate whose Subject matches the manifest's `Publisher` value:

```powershell
$msixCopy = '.\MeloPrestoScore-wack-copy.msix'
Copy-Item '.\store-artifacts\MeloPrestoScore-1.0.0.0-x64-store-unsigned.msix' $msixCopy -Force

[xml]$manifest = Get-Content '.\build.store-msix\unpacked\AppxManifest.xml' -Raw
$publisher = $manifest.Package.Identity.Publisher

$cert = New-SelfSignedCertificate -Type Custom -Subject $publisher `
    -KeyUsage DigitalSignature -FriendlyName 'MeloPresto WACK Temp Cert' `
    -CertStoreLocation 'Cert:\CurrentUser\My' `
    -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
Export-Certificate -Cert $cert -FilePath '.\wack-temp.cer' | Out-Null
Import-Certificate -FilePath '.\wack-temp.cer' -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
Import-Certificate -FilePath '.\wack-temp.cer' -CertStoreLocation 'Cert:\LocalMachine\Root' | Out-Null

$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Filter signtool.exe -Recurse |
    Where-Object { $_.Directory.Name -eq 'x64' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
& $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint $msixCopy
```

### 3. Run `appcert.exe` and parse failures

```powershell
$appcert = "${env:ProgramFiles(x86)}\Windows Kits\10\App Certification Kit\appcert.exe"
$report = '.\wack-report.xml'
& $appcert test -appxpackagepath $msixCopy -reportoutputpath $report

[xml]$xml = Get-Content $report -Raw
Write-Host "OVERALL_RESULT: $($xml.REPORT.OVERALL_RESULT)"
$failures = @($xml.SelectNodes('//TEST[RESULT="FAIL"]'))
foreach ($test in $failures) {
    Write-Host "FAIL: $($test.NAME) (INDEX=$($test.INDEX))"
}
if ($xml.REPORT.OVERALL_RESULT -ne 'PASS' -or $failures.Count -gt 0) {
    throw "WACK failed with $($failures.Count) failing test(s); inspect $report"
}
```

Remove the temporary certificate (`Cert:\CurrentUser\My`,
`Cert:\LocalMachine\TrustedPeople`, `Cert:\LocalMachine\Root`) and `$msixCopy`
after WACK completes.

The CI workflow `.github/workflows/score-store-packages.yml` runs
[verify-msix-package.ps1](../../buildscripts/packaging/store/verify-msix-package.ps1)
on the `windows-2025` runner to perform this clean-start check and invoke
`appcert.exe` automatically whenever WACK is present on the runner, uploading
the report as the `score-windows-msix-verification-report` artifact.

## Clean-machine start check without the Apple mobile device driver

Verify the final MSIX on a clean Windows 11 machine (fresh OS install or clean
VM snapshot) that has never had iTunes or the Microsoft Store "Apple Devices"
app installed:

1. Confirm `Apple Mobile Device Service` is not installed and nothing is
   listening on `127.0.0.1:27015`:
   ```powershell
   Get-Service -Name 'Apple Mobile Device Service' -ErrorAction SilentlyContinue
   Test-NetConnection -ComputerName 127.0.0.1 -Port 27015
   ```
2. Install the test-signed copy of the MSIX (`Add-AppxPackage`) and open
   MeloPresto Score from the Start menu.
3. Confirm Score starts normally, opens and edits a `.meloscore` file, and does
   not crash or fail due to missing DLLs.
4. Confirm the Visual C++ runtime (`vcruntime140.dll`, `vcruntime140_1.dll`,
   `msvcp140.dll`) required by Qt is either bundled in the MSIX payload or
   declared via a `Microsoft.VCLibs` framework dependency (note that
   `src/app/CMakeLists.txt` passes `--no-compiler-runtime` to `windeployqt`;
   verify on a clean Windows 11 image without Visual Studio installed that
   Score starts cleanly, or bundle the VC++ runtime / add a `Microsoft.VCLibs`
   dependency if missing).
5. Open the Jammer Link control and select USB for iPhone. Confirm Score shows
   its named diagnostic (`usbmux.windows-apple-devices-missing`) telling the
   user Windows needs Apple's free "Apple Devices" app from the Microsoft Store
   rather than crashing or falling back to Wi-Fi.
