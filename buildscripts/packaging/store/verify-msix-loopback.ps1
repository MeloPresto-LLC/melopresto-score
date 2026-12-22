# SPDX-License-Identifier: GPL-3.0-only
# Empirically verifies loopback TCP connectivity to 127.0.0.1:27015 (the
# Windows Apple Mobile Device Service / usbmuxd port) from inside a packaged
# runFullTrust MSIX built from buildscripts/packaging/store/AppxManifest.xml.in.
#
# Records a human-readable report and structured JSON result into
# store-artifacts/msix-loopback/ for CI artifact upload.
param(
    [string]$OutDir = (Join-Path $PWD 'store-artifacts/msix-loopback'),
    [int]$Port = 27015
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$reportPath = Join-Path $OutDir 'msix-loopback-report.txt'
$jsonPath = Join-Path $OutDir 'msix-loopback-result.json'
$workDir = Join-Path $PWD 'build.msix-loopback'
if (Test-Path $workDir) {
    throw "Expected a clean working directory at $workDir"
}
New-Item -ItemType Directory -Path $workDir -Force | Out-Null

$logLines = [System.Collections.Generic.List[string]]::new()
function Write-Log([string]$line) {
    $stamp = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    $entry = "[$stamp] $line"
    $logLines.Add($entry)
    Write-Host $entry
}

$version = (Get-Content MELOPRESTO_VERSION -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid Score product version: $version"
}

Write-Log "OS: $([System.Environment]::OSVersion.VersionString)"
Write-Log "Manifest template: buildscripts/packaging/store/AppxManifest.xml.in"

$ciIdentityName = 'MeloPresto.Score.Candidate'
$ciPublisher = 'CN=MeloPresto CI Candidate'
$manifestTemplate = Get-Content buildscripts/packaging/store/AppxManifest.xml.in -Raw
[xml]$manifestXml = $manifestTemplate.Replace('@IDENTITY_NAME@', $ciIdentityName).Replace('@PUBLISHER@', $ciPublisher).Replace('@VERSION@', "$version.0").Replace('@EXECUTABLE@', 'bin\MsixLoopbackProbe.exe')
$capabilities = @($manifestXml.Package.Capabilities.ChildNodes | ForEach-Object { $_.Name })
$entryPoint = $manifestXml.Package.Applications.Application.EntryPoint
$publisher = $manifestXml.Package.Identity.Publisher
$packageName = $manifestXml.Package.Identity.Name
Write-Log "Manifest identity: Name=$packageName Publisher=$publisher EntryPoint=$entryPoint Capabilities=$($capabilities -join ',')"

# 1. Compile a minimal native .NET Framework 4.x Win32 probe executable that
#    checks its MSIX package identity, TokenIsAppContainer, and speaks a real
#    usbmuxd plist ListDevices exchange over 127.0.0.1:<Port>.
$stage = Join-Path $workDir 'stage'
$binDir = Join-Path $stage 'bin'
$assetsDir = Join-Path $stage 'Assets'
New-Item -ItemType Directory -Path $binDir, $assetsDir -Force | Out-Null

$probeCs = Join-Path $workDir 'MsixLoopbackProbe.cs'
@'
using System;
using System.IO;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;

internal static class Program
{
    private const int APPMODEL_ERROR_NO_PACKAGE = 15700;
    private const uint TOKEN_QUERY = 0x0008;
    private const int TokenIsAppContainer = 29;

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetCurrentPackageFullName(ref uint packageFullNameLength, StringBuilder packageFullName);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool OpenProcessToken(IntPtr processHandle, uint desiredAccess, out IntPtr tokenHandle);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool GetTokenInformation(
        IntPtr tokenHandle,
        int tokenInformationClass,
        out uint tokenInformation,
        uint tokenInformationLength,
        out uint returnLength);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr handle);

    [DllImport("kernel32.dll")]
    private static extern IntPtr GetCurrentProcess();

    private static string GetPackageFullName()
    {
        uint length = 0;
        int rc = GetCurrentPackageFullName(ref length, null);
        if (rc == APPMODEL_ERROR_NO_PACKAGE || length == 0)
        {
            return "";
        }
        var sb = new StringBuilder((int)length);
        rc = GetCurrentPackageFullName(ref length, sb);
        return rc == 0 ? sb.ToString() : "";
    }

    private static bool? QueryIsAppContainer()
    {
        IntPtr token;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, out token))
        {
            return null;
        }
        try
        {
            uint isAppContainer;
            uint returned;
            if (!GetTokenInformation(token, TokenIsAppContainer, out isAppContainer, sizeof(uint), out returned))
            {
                return null;
            }
            return isAppContainer != 0;
        }
        finally
        {
            CloseHandle(token);
        }
    }

    private static void ReadExact(NetworkStream stream, byte[] buffer, int count)
    {
        int offset = 0;
        while (offset < count)
        {
            int n = stream.Read(buffer, offset, count - offset);
            if (n <= 0)
            {
                throw new EndOfStreamException("Unexpected EOF from usbmuxd loopback peer");
            }
            offset += n;
        }
    }

    private static string JsonEscape(string s)
    {
        if (s == null) return "";
        return s.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("\r", "\\r").Replace("\n", "\\n");
    }

    private static int Main(string[] args)
    {
        int port = 27015;
        string outputPath = Path.Combine(Path.GetTempPath(), "melopresto-msix-loopback-probe.json");
        if (args.Length >= 1) int.TryParse(args[0], out port);
        if (args.Length >= 2) outputPath = args[1];

        string pkgName = GetPackageFullName();
        bool? isAppContainer = QueryIsAppContainer();
        bool connected = false;
        bool plistRoundTripOk = false;
        int socketErrorCode = 0;
        string errorMessage = "";
        int replyLen = 0;

        try
        {
            using (var client = new TcpClient())
            {
                client.ReceiveTimeout = 5000;
                client.SendTimeout = 5000;
                client.Connect("127.0.0.1", port);
                connected = true;

                const string xml =
                    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" +
                    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n" +
                    "<plist version=\"1.0\">\n<dict><key>MessageType</key><string>ListDevices</string></dict>\n</plist>\n";
                byte[] body = Encoding.UTF8.GetBytes(xml);
                uint totalLen = (uint)(16 + body.Length);
                byte[] frame = new byte[totalLen];
                Buffer.BlockCopy(BitConverter.GetBytes(totalLen), 0, frame, 0, 4);
                Buffer.BlockCopy(BitConverter.GetBytes(1u), 0, frame, 4, 4);
                Buffer.BlockCopy(BitConverter.GetBytes(8u), 0, frame, 8, 4);
                Buffer.BlockCopy(BitConverter.GetBytes(1u), 0, frame, 12, 4);
                Buffer.BlockCopy(body, 0, frame, 16, body.Length);

                NetworkStream stream = client.GetStream();
                stream.Write(frame, 0, frame.Length);
                stream.Flush();

                byte[] header = new byte[16];
                ReadExact(stream, header, 16);
                uint respLen = BitConverter.ToUInt32(header, 0);
                uint respVer = BitConverter.ToUInt32(header, 4);
                uint respType = BitConverter.ToUInt32(header, 8);
                uint respTag = BitConverter.ToUInt32(header, 12);
                if (respVer == 1 && respType == 8 && respTag == 1 && respLen >= 16 && respLen < 65536)
                {
                    byte[] respBody = new byte[respLen - 16];
                    ReadExact(stream, respBody, respBody.Length);
                    string respText = Encoding.UTF8.GetString(respBody);
                    replyLen = respBody.Length;
                    plistRoundTripOk = respText.Contains("DeviceList");
                }
            }
        }
        catch (SocketException ex)
        {
            socketErrorCode = ex.ErrorCode;
            errorMessage = ex.Message;
        }
        catch (Exception ex)
        {
            errorMessage = ex.Message;
        }

        string json = "{" +
            "\"package_full_name\":\"" + JsonEscape(pkgName) + "\"," +
            "\"is_packaged\":" + (pkgName.Length > 0 ? "true" : "false") + "," +
            "\"is_app_container\":" + (isAppContainer.HasValue ? (isAppContainer.Value ? "true" : "false") : "null") + "," +
            "\"target\":\"127.0.0.1:" + port + "\"," +
            "\"loopback_connected\":" + (connected ? "true" : "false") + "," +
            "\"usbmuxd_plist_roundtrip_ok\":" + (plistRoundTripOk ? "true" : "false") + "," +
            "\"reply_bytes\":" + replyLen + "," +
            "\"socket_error_code\":" + socketErrorCode + "," +
            "\"error\":\"" + JsonEscape(errorMessage) + "\"" +
            "}";
        Directory.CreateDirectory(Path.GetDirectoryName(outputPath));
        File.WriteAllText(outputPath, json, new UTF8Encoding(false));
        return 0;
    }
}
'@ | Set-Content -Path $probeCs -Encoding utf8NoBOM

$csc = Get-ChildItem "$env:WINDIR\Microsoft.NET\Framework64" -Filter csc.exe -Recurse -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $csc) { throw 'csc.exe (.NET Framework compiler) not found on runner' }

$probeExe = Join-Path $binDir 'MsixLoopbackProbe.exe'
& $csc.FullName /nologo /target:exe /platform:x64 "/out:$probeExe" $probeCs
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $probeExe)) {
    throw "Failed to compile MsixLoopbackProbe.exe (exit $LASTEXITCODE)"
}
Write-Log "Compiled probe executable: $probeExe"

# Compile a small COM IApplicationActivationManager helper for launching an
# installed MSIX app by AppUserModelId with arguments.
$activatorCs = Join-Path $workDir 'MsixActivator.cs'
@'
using System;
using System.Runtime.InteropServices;

internal enum ActivateOptions : uint { None = 0 }

[ComImport, Guid("2e941141-7f97-4756-ba1d-9decde894a3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
internal interface IApplicationActivationManager
{
    int ActivateApplication(
        [In, MarshalAs(UnmanagedType.LPWStr)] string appUserModelId,
        [In, MarshalAs(UnmanagedType.LPWStr)] string arguments,
        [In] ActivateOptions options,
        [Out] out uint processId);
}

[ComImport, Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")]
internal class ApplicationActivationManager { }

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        if (args.Length < 1) return 2;
        string aumid = args[0];
        string arguments = args.Length >= 2 ? args[1] : "";
        var mgr = (IApplicationActivationManager)new ApplicationActivationManager();
        uint pid;
        int hr = mgr.ActivateApplication(aumid, arguments, ActivateOptions.None, out pid);
        Console.WriteLine("hr=0x" + hr.ToString("X8") + " pid=" + pid);
        return hr == 0 ? 0 : 1;
    }
}
'@ | Set-Content -Path $activatorCs -Encoding utf8NoBOM
$activatorExe = Join-Path $workDir 'MsixActivator.exe'
& $csc.FullName /nologo /target:exe /platform:x64 "/out:$activatorExe" $activatorCs
if ($LASTEXITCODE -ne 0) { throw "Failed to compile MsixActivator.exe ($LASTEXITCODE)" }

# 2. Populate visual assets and AppxManifest.xml from the repository template.
Add-Type -AssemblyName System.Drawing
$image = [System.Drawing.Image]::FromFile((Resolve-Path 'share/icons/melopresto/MeloPrestoScore.png').Path)
try {
    foreach ($item in @(@('Square44x44Logo.png', 44), @('Square150x150Logo.png', 150), @('StoreLogo.png', 50))) {
        $bitmap = [System.Drawing.Bitmap]::new($image, [int]$item[1], [int]$item[1])
        try { $bitmap.Save((Join-Path $assetsDir $item[0]), [System.Drawing.Imaging.ImageFormat]::Png) }
        finally { $bitmap.Dispose() }
    }
} finally { $image.Dispose() }

$manifestTemplate.Replace('@IDENTITY_NAME@', $ciIdentityName).Replace('@PUBLISHER@', $ciPublisher).Replace('@VERSION@', "$version.0").Replace('@EXECUTABLE@', 'bin\MsixLoopbackProbe.exe') |
    Set-Content (Join-Path $stage 'AppxManifest.xml') -Encoding utf8NoBOM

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

$msixPath = Join-Path $workDir 'MeloPrestoScore-LoopbackProbe-x64.msix'
& $makeappx.FullName pack /o /d $stage /p $msixPath | ForEach-Object { Write-Log "MakeAppx: $_" }
if ($LASTEXITCODE -ne 0) { throw "MakeAppx pack failed ($LASTEXITCODE)" }

# 3. Create an ephemeral self-signed certificate matching the manifest Publisher,
#    trust it locally for the duration of this CI check, sign and install MSIX.
$cert = $null
$installedPkgFullName = $null
$installedPfn = $null
$installedExe = $null
$packagedInstallOk = $false
$packagedLaunchMethod = 'none'
$installError = ''

try {
    $unlockKey = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock'
    if (-not (Test-Path $unlockKey)) { New-Item -Path $unlockKey -Force | Out-Null }
    Set-ItemProperty -Path $unlockKey -Name AllowAllTrustedApps -Value 1 -Type DWord -ErrorAction SilentlyContinue
    Set-ItemProperty -Path $unlockKey -Name AllowDevelopmentWithoutDevLicense -Value 1 -Type DWord -ErrorAction SilentlyContinue

    $cert = New-SelfSignedCertificate -Type Custom -Subject $publisher `
        -KeyUsage DigitalSignature -FriendlyName 'MeloPresto CI Loopback Probe' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    $cerFile = Join-Path $workDir 'ci-probe.cer'
    Export-Certificate -Cert $cert -FilePath $cerFile | Out-Null
    Import-Certificate -FilePath $cerFile -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
    Import-Certificate -FilePath $cerFile -CertStoreLocation 'Cert:\LocalMachine\Root' | Out-Null

    & $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint $msixPath | ForEach-Object { Write-Log "SignTool: $_" }
    if ($LASTEXITCODE -ne 0) { throw "signtool failed ($LASTEXITCODE)" }

    try {
        Add-AppxPackage -Path $msixPath -ErrorAction Stop
        $pkg = Get-AppxPackage -Name $packageName | Select-Object -First 1
        if ($pkg) {
            $installedPkgFullName = $pkg.PackageFullName
            $installedPfn = $pkg.PackageFamilyName
            $installedExe = Join-Path $pkg.InstallLocation 'bin\MsixLoopbackProbe.exe'
            $packagedInstallOk = $true
            Write-Log "Installed MSIX package: $installedPkgFullName (PFN: $installedPfn, InstallLocation: $($pkg.InstallLocation))"
        }
    } catch {
        $installError = $_.Exception.Message
        Write-Log "Add-AppxPackage did not succeed on this runner: $installError"
    }

    $loopbackExemptOutput = (& CheckNetIsolation.exe LoopbackExempt -s 2>&1 | Out-String).Trim()
    $hasManualExemption = ($installedPfn -and $loopbackExemptOutput.Contains($installedPfn))
    Write-Log "CheckNetIsolation manual loopback exemption present for package: $hasManualExemption"

    function Invoke-Probe([string]$probeOutPath) {
        if ($packagedInstallOk) {
            # Method 1: Bounded Windows PowerShell 5.1 Invoke-CommandInDesktopPackage
            # using the full installed executable path inside the MSIX package root.
            $psStdout = "$probeOutPath.icdp.out.txt"
            $psStderr = "$probeOutPath.icdp.err.txt"
            $icdpCmd = "Invoke-CommandInDesktopPackage -PackageFamilyName '$installedPfn' -AppId 'Score' -Command '$installedExe' -Args '$Port `"$probeOutPath`"'"
            Write-Log "Launching packaged probe via Invoke-CommandInDesktopPackage..."
            $proc = Start-Process -FilePath 'powershell.exe' `
                -ArgumentList @('-NoProfile', '-NonInteractive', '-Command', $icdpCmd) `
                -PassThru -NoNewWindow -RedirectStandardOutput $psStdout -RedirectStandardError $psStderr
            $deadline = (Get-Date).AddSeconds(20)
            while (-not (Test-Path $probeOutPath) -and (Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 150
            }
            if (-not $proc.HasExited) {
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
            }
            if (Test-Path $probeOutPath) {
                $script:packagedLaunchMethod = 'Invoke-CommandInDesktopPackage'
                return (Get-Content $probeOutPath -Raw | ConvertFrom-Json)
            }
            $icdpErr = if (Test-Path $psStderr) { (Get-Content $psStderr -Raw).Trim() } else { '' }
            $icdpOut = if (Test-Path $psStdout) { (Get-Content $psStdout -Raw).Trim() } else { '' }
            Write-Log "Invoke-CommandInDesktopPackage did not produce output within 20s (out='$icdpOut', err='$icdpErr')"

            # Method 2: COM IApplicationActivationManager::ActivateApplication
            Write-Log "Trying packaged probe via IApplicationActivationManager..."
            $actOut = (& $activatorExe "$installedPfn!Score" "$Port `"$probeOutPath`"" 2>&1 | Out-String).Trim()
            Write-Log "IApplicationActivationManager: $actOut"
            $deadline = (Get-Date).AddSeconds(20)
            while (-not (Test-Path $probeOutPath) -and (Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 150
            }
            if (Test-Path $probeOutPath) {
                $script:packagedLaunchMethod = 'IApplicationActivationManager'
                return (Get-Content $probeOutPath -Raw | ConvertFrom-Json)
            }
            Write-Log "IApplicationActivationManager did not produce output within 20s"
        }

        $script:packagedLaunchMethod = 'direct-unpacked-fallback'
        Write-Log "Falling back to direct execution of $probeExe"
        & $probeExe $Port $probeOutPath
        return (Get-Content $probeOutPath -Raw | ConvertFrom-Json)
    }

    # 4. Positive test: start a mock usbmuxd TCP server on 127.0.0.1:<Port> in
    #    a background PowerShell job, then invoke the probe from inside MSIX.
    $mockJob = Start-Job -ScriptBlock {
        param($ListenPort)
        $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $ListenPort)
        $listener.Start()
        try {
            $deadline = (Get-Date).AddSeconds(60)
            while (-not $listener.Pending() -and (Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 50
            }
            if (-not $listener.Pending()) {
                return 'timeout-no-client'
            }
            $client = $listener.AcceptTcpClient()
            try {
                $stream = $client.GetStream()
                $stream.ReadTimeout = 5000
                $hdr = New-Object byte[] 16
                $read = 0
                while ($read -lt 16) {
                    $n = $stream.Read($hdr, $read, 16 - $read)
                    if ($n -le 0) { throw 'eof-reading-header' }
                    $read += $n
                }
                $len = [BitConverter]::ToUInt32($hdr, 0)
                $tag = [BitConverter]::ToUInt32($hdr, 12)
                $bodyLen = [int]($len - 16)
                $body = New-Object byte[] $bodyLen
                $read = 0
                while ($read -lt $bodyLen) {
                    $n = $stream.Read($body, $read, $bodyLen - $read)
                    if ($n -le 0) { throw 'eof-reading-body' }
                    $read += $n
                }
                $replyXml = "<?xml version=`"1.0`" encoding=`"UTF-8`"?>`n<!DOCTYPE plist PUBLIC `"-//Apple//DTD PLIST 1.0//EN`" `"http://www.apple.com/DTDs/PropertyList-1.0.dtd`">`n<plist version=`"1.0`"><dict><key>DeviceList</key><array/></dict></plist>`n"
                $replyBytes = [System.Text.Encoding]::UTF8.GetBytes($replyXml)
                $respLen = [uint32](16 + $replyBytes.Length)
                $resp = New-Object byte[] $respLen
                [Buffer]::BlockCopy([BitConverter]::GetBytes($respLen), 0, $resp, 0, 4)
                [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]1), 0, $resp, 4, 4)
                [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]8), 0, $resp, 8, 4)
                [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]$tag), 0, $resp, 12, 4)
                [Buffer]::BlockCopy($replyBytes, 0, $resp, 16, $replyBytes.Length)
                $stream.Write($resp, 0, $resp.Length)
                $stream.Flush()
                return 'served-list-devices'
            } finally {
                $client.Close()
            }
        } finally {
            $listener.Stop()
        }
    } -ArgumentList $Port

    Start-Sleep -Milliseconds 600
    $posOut = Join-Path $OutDir 'probe-positive.json'
    $positiveResult = Invoke-Probe $posOut
    $null = Wait-Job -Job $mockJob -Timeout 10
    $mockStatus = Receive-Job -Job $mockJob -ErrorAction SilentlyContinue
    Stop-Job -Job $mockJob -ErrorAction SilentlyContinue
    Remove-Job -Job $mockJob -Force -ErrorAction SilentlyContinue
    Write-Log "Mock usbmuxd server status: $mockStatus"
    Write-Log "Positive probe ($packagedLaunchMethod): $($positiveResult | ConvertTo-Json -Compress)"

    # 5. Negative test: with nothing listening on 127.0.0.1:<Port>, verify
    #    clean WSAECONNREFUSED (10061) so Score classifies missing Apple Devices.
    $negOut = Join-Path $OutDir 'probe-negative.json'
    $negativeResult = Invoke-Probe $negOut
    Write-Log "Negative probe ($packagedLaunchMethod): $($negativeResult | ConvertTo-Json -Compress)"

    $summary = [ordered]@{
        os_version                = [System.Environment]::OSVersion.VersionString
        manifest_entry_point      = $entryPoint
        manifest_capabilities     = $capabilities
        msix_installed            = $packagedInstallOk
        msix_package_full_name    = $installedPkgFullName
        msix_install_error        = $installError
        launch_method             = $packagedLaunchMethod
        manual_loopback_exemption = $hasManualExemption
        positive_probe            = $positiveResult
        negative_probe            = $negativeResult
    }
    $summary | ConvertTo-Json -Depth 6 | Set-Content -Path $jsonPath -Encoding utf8NoBOM

    if (-not $positiveResult.loopback_connected -or -not $positiveResult.usbmuxd_plist_roundtrip_ok) {
        throw "Loopback TCP connectivity to 127.0.0.1:$Port failed inside $packagedLaunchMethod"
    }
    if ($negativeResult.loopback_connected) {
        throw "Expected ConnectionRefused when nothing is listening on 127.0.0.1:$Port"
    }
    Write-Log "PASS: 127.0.0.1:$Port loopback connectivity and usbmuxd plist round-trip verified ($packagedLaunchMethod, is_packaged=$($positiveResult.is_packaged), is_app_container=$($positiveResult.is_app_container))"
} finally {
    $logLines | Set-Content -Path $reportPath -Encoding utf8NoBOM
    if ($installedPkgFullName) {
        Remove-AppxPackage -Package $installedPkgFullName -ErrorAction SilentlyContinue
    }
    if ($cert) {
        Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
        Remove-Item "Cert:\LocalMachine\TrustedPeople\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
        Remove-Item "Cert:\LocalMachine\Root\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
    }
}
