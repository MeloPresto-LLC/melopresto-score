# SPDX-License-Identifier: GPL-3.0-only
# Informative Windows MSIX clean-start and Windows App Certification Kit (WACK)
# verification helper. Operates on a temporary copy of the unsigned MSIX so the
# original artifact remains untouched and unsigned.
param(
    [Parameter(Mandatory = $true)]
    [string]$MsixPath,
    [string]$OutDir = (Join-Path $PWD 'store-verification/msix'),
    [switch]$FailOnWackFailure
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

if (-not (Test-Path $MsixPath)) {
    throw "MSIX package not found: $MsixPath"
}

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
# appcert.exe rejects a relative /reportoutputpath, so resolve the output directory to an absolute path.
$OutDir = (Resolve-Path -LiteralPath $OutDir).ProviderPath
$summaryPath = Join-Path $OutDir 'msix-verification-summary.txt'
$wackReportPath = Join-Path $OutDir 'wack-report.xml'
$workDir = Join-Path $PWD 'build.msix-verify'
if (Test-Path $workDir) {
    Remove-Item -Path $workDir -Recurse -Force
}
New-Item -ItemType Directory -Path $workDir -Force | Out-Null

$log = [System.Collections.Generic.List[string]]::new()
function Write-Log([string]$line) {
    $stamp = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    $entry = "[$stamp] $line"
    $log.Add($entry)
    Write-Host $entry
}

$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$makeappx = Get-ChildItem $sdk -Filter MakeAppx.exe -Recurse |
    Where-Object { $_.Directory.Name -eq 'x64' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
$signtool = Get-ChildItem $sdk -Filter signtool.exe -Recurse |
    Where-Object { $_.Directory.Name -eq 'x64' } |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (-not $makeappx -or -not $signtool) {
    throw 'Windows SDK x64 MakeAppx.exe or signtool.exe not found'
}

$unpackedDir = Join-Path $workDir 'unpacked'
& $makeappx.FullName unpack /p $MsixPath /d $unpackedDir | Out-Null
if ($LASTEXITCODE -ne 0) {
    throw "MakeAppx unpack failed ($LASTEXITCODE)"
}

[xml]$manifest = Get-Content (Join-Path $unpackedDir 'AppxManifest.xml') -Raw
$pkgName = [string]$manifest.Package.Identity.Name
$publisher = [string]$manifest.Package.Identity.Publisher
$pkgVersion = [string]$manifest.Package.Identity.Version
$relativeExe = [string]$manifest.Package.Applications.Application.Executable
Write-Log "Verifying MSIX: $MsixPath"
Write-Log "Identity: Name=$pkgName Publisher=$publisher Version=$pkgVersion Executable=$relativeExe"

# 1. Confirm Apple Mobile Device Service / usbmuxd (127.0.0.1:27015) absence on this machine.
$appleService = Get-Service -Name 'Apple Mobile Device Service' -ErrorAction SilentlyContinue
$port27015Listening = $false
try {
    $tcp = [System.Net.Sockets.TcpClient]::new()
    try {
        $async = $tcp.BeginConnect('127.0.0.1', 27015, $null, $null)
        if ($async.AsyncWaitHandle.WaitOne(500, $false) -and $tcp.Connected) {
            $port27015Listening = $true
        }
    } finally {
        $tcp.Close()
    }
} catch {
    $port27015Listening = $false
}
Write-Log "Clean-machine check: Apple Mobile Device Service present=$([bool]$appleService), 127.0.0.1:27015 listening=$port27015Listening"

# 2. Check Visual C++ runtime presence in staged MSIX payload vs host System32.
$vcRuntimeDlls = @('vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll')
$bundledVcDlls = @()
$missingBundledVcDlls = @()
foreach ($dll in $vcRuntimeDlls) {
    $inBin = Join-Path (Join-Path $unpackedDir 'bin') $dll
    if (Test-Path $inBin) {
        $bundledVcDlls += $dll
    } else {
        $missingBundledVcDlls += $dll
    }
}
$vclibsDep = $manifest.Package.Dependencies.SelectSingleNode('*[local-name()="PackageDependency" and contains(@Name, "Microsoft.VCLibs")]')
Write-Log "Visual C++ runtime check: bundled in package=[$($bundledVcDlls -join ', ')], not bundled=[$($missingBundledVcDlls -join ', ')], VCLibs dependency declared=$([bool]$vclibsDep)"
if ($missingBundledVcDlls.Count -gt 0 -and -not $vclibsDep) {
    Write-Log 'NOTE: Visual C++ runtime DLLs are not bundled in the MSIX and no Microsoft.VCLibs framework dependency is declared. Confirm target Windows 11 clean machines have the runtime present or add Microsoft.VCLibs / bundle the runtime before Store submission.'
}

# 3. Sign a temporary copy with an ephemeral self-signed certificate matching
#    the manifest Publisher so Add-AppxPackage and WACK can inspect it.
$signedCopy = Join-Path $workDir 'test-signed-copy.msix'
Copy-Item -Path $MsixPath -Destination $signedCopy -Force

$cert = $null
$installedPkgFullName = $null
$wackFailed = $false

try {
    $unlockKey = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock'
    if (-not (Test-Path $unlockKey)) { New-Item -Path $unlockKey -Force | Out-Null }
    Set-ItemProperty -Path $unlockKey -Name AllowAllTrustedApps -Value 1 -Type DWord -ErrorAction SilentlyContinue
    Set-ItemProperty -Path $unlockKey -Name AllowDevelopmentWithoutDevLicense -Value 1 -Type DWord -ErrorAction SilentlyContinue

    $cert = New-SelfSignedCertificate -Type Custom -Subject $publisher `
        -KeyUsage DigitalSignature -FriendlyName 'MeloPresto CI MSIX Verification' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    $cerFile = Join-Path $workDir 'ci-verify.cer'
    Export-Certificate -Cert $cert -FilePath $cerFile | Out-Null
    Import-Certificate -FilePath $cerFile -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
    Import-Certificate -FilePath $cerFile -CertStoreLocation 'Cert:\LocalMachine\Root' | Out-Null

    & $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint $signedCopy | ForEach-Object { Write-Log "SignTool: $_" }
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed on temporary verification copy ($LASTEXITCODE)"
    }

    # 4. Install and verify clean start without the Apple Devices driver.
    try {
        Add-AppxPackage -Path $signedCopy -ErrorAction Stop
        $pkg = Get-AppxPackage -Name $pkgName | Select-Object -First 1
        if ($pkg) {
            $installedPkgFullName = $pkg.PackageFullName
            $installedExe = Join-Path $pkg.InstallLocation $relativeExe
            Write-Log "Installed temporary verification MSIX: $installedPkgFullName"
            $outFile = Join-Path $OutDir 'clean-start-version.txt'
            $errFile = Join-Path $OutDir 'clean-start-stderr.txt'
            $icdpCmd = "Invoke-CommandInDesktopPackage -PackageFamilyName '$($pkg.PackageFamilyName)' -AppId 'Score' -Command '$installedExe' -Args '--long-version'"
            $proc = Start-Process -FilePath 'powershell.exe' `
                -ArgumentList @('-NoProfile', '-NonInteractive', '-Command', $icdpCmd) `
                -PassThru -NoNewWindow -RedirectStandardOutput $outFile -RedirectStandardError $errFile
            if (-not $proc.WaitForExit(30000)) {
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
                Write-Log 'Clean-start check: Invoke-CommandInDesktopPackage timed out after 30s; running unpacked executable fallback.'
                & (Join-Path $unpackedDir $relativeExe) --long-version 2>&1 | ForEach-Object { Write-Log "Fallback --long-version: $_" }
            } else {
                Write-Log "Clean-start check completed inside packaged context (exit=$($proc.ExitCode))."
            }
        }
    } catch {
        Write-Log "Add-AppxPackage clean-start install could not complete on this runner: $($_.Exception.Message)"
        & (Join-Path $unpackedDir $relativeExe) --long-version 2>&1 | ForEach-Object { Write-Log "Unpacked --long-version: $_" }
    }

    # Remove installed package before running WACK against -appxpackagepath.
    if ($installedPkgFullName) {
        Remove-AppxPackage -Package $installedPkgFullName -ErrorAction SilentlyContinue
        $installedPkgFullName = $null
    }

    # 5. Run Windows App Certification Kit (WACK) if installed on this runner.
    $appcert = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\App Certification Kit\appcert.exe'
    if (Test-Path $appcert) {
        Write-Log "Running WACK: $appcert test -appxpackagepath $signedCopy -reportoutputpath $wackReportPath"
        & $appcert test -appxpackagepath $signedCopy -reportoutputpath $wackReportPath 2>&1 |
            ForEach-Object { Write-Log "WACK: $_" }
        $wackExit = $LASTEXITCODE
        Write-Log "WACK exit code: $wackExit"
        if (Test-Path $wackReportPath) {
            [xml]$wackXml = Get-Content $wackReportPath -Raw
            $overall = $wackXml.REPORT.OVERALL_RESULT
            Write-Log "WACK OVERALL_RESULT: $overall"
            # WACK reports each test result as a <RESULT> child element, not an attribute.
            # WACK writes each result as <RESULT><![CDATA[PASS|FAIL]]></RESULT>; compare the
            # trimmed inner text so CDATA-wrapped results are detected reliably.
            $failedTests = @($wackXml.SelectNodes('//TEST') | Where-Object { "$($_.RESULT)".Trim() -eq 'FAIL' })
            # Tests marked OPTIONAL="TRUE" are informative: WACK can still report
            # OVERALL_RESULT PASS when only optional tests fail.
            $optionalFailedTests = @($failedTests | Where-Object { "$($_.OPTIONAL)".Trim() -ieq 'TRUE' })
            $requiredFailedTests = @($failedTests | Where-Object { "$($_.OPTIONAL)".Trim() -ine 'TRUE' })
            Write-Log "WACK failed test count: $($failedTests.Count) (required: $($requiredFailedTests.Count), optional: $($optionalFailedTests.Count))"
            foreach ($t in $failedTests) {
                $kind = if ("$($t.OPTIONAL)".Trim() -ieq 'TRUE') { 'optional' } else { 'required' }
                Write-Log "WACK FAIL ($kind): $($t.NAME) (ID=$($t.INDEX), OPTIONAL=$($t.OPTIONAL))"
                foreach ($m in @($t.SelectNodes('MESSAGES/MESSAGE'))) {
                    Write-Log "WACK FAIL message: $($m.GetAttribute('TEXT'))"
                }
            }
            if ($overall -ne 'PASS' -or $requiredFailedTests.Count -gt 0) {
                $wackFailed = $true
            } elseif ($optionalFailedTests.Count -gt 0) {
                Write-Log "WACK OVERALL_RESULT is PASS; only optional tests failed, recorded as informative findings."
            }
        } else {
            Write-Log 'WACK did not produce an XML report file.'
            $wackFailed = $true
        }
    } else {
        Write-Log "WACK not preinstalled at '$appcert'; skipping automated WACK run on this runner. See docs/release/microsoft-store-submission.md for the Windows SDK installation and appcert.exe procedure."
    }
} finally {
    $log | Set-Content -Path $summaryPath -Encoding utf8NoBOM
    if ($installedPkgFullName) {
        Remove-AppxPackage -Package $installedPkgFullName -ErrorAction SilentlyContinue
    }
    if ($cert) {
        Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
        Remove-Item "Cert:\LocalMachine\TrustedPeople\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
        Remove-Item "Cert:\LocalMachine\Root\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
    }
    if (Test-Path $signedCopy) {
        Remove-Item -Path $signedCopy -Force -ErrorAction SilentlyContinue
    }
}

if ($FailOnWackFailure -and $wackFailed) {
    throw "WACK reported failures; inspect $wackReportPath and $summaryPath"
}
# This check is informative: do not leak appcert.exe's native exit code to the caller.
if ($wackFailed) {
    Write-Warning "WACK did not pass or did not produce a report; inspect $summaryPath"
} elseif (Test-Path $wackReportPath) {
    [xml]$finalWackXml = Get-Content $wackReportPath -Raw
    if ($finalWackXml.REPORT.OVERALL_RESULT -eq 'PASS') {
        $optionalFailures = @($finalWackXml.SelectNodes('//TEST') | Where-Object { "$($_.RESULT)".Trim() -eq 'FAIL' } | Where-Object { "$($_.OPTIONAL)".Trim() -ieq 'TRUE' })
        if ($optionalFailures.Count -gt 0) {
            Write-Host "WACK passed (OVERALL_RESULT PASS) with $($optionalFailures.Count) optional test finding(s); see $summaryPath"
        }
    }
}
exit 0
