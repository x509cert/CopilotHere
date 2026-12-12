<#
  install.ps1 - package, sign and register the sparse package (run NON-elevated).

  1. Creates a self-signed code-signing cert (CurrentUser\My, non-exportable key)
  2. Trusts it in LocalMachine\TrustedPeople  (single UAC prompt)
  3. Copies the binaries to %LOCALAPPDATA%\Programs\CopilotHere (external location)
  4. makeappx pack /nv + signtool sign the sparse .msix
  5. Add-AppxPackage -ExternalLocation
#>
param(
    [string]$Publisher  = 'CN=CopilotHere Dev',
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'Programs\CopilotHere')
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$bin  = Join-Path $root 'bin'
$out  = Join-Path $root 'out'

function Find-SdkTool([string]$name) {
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    Get-ChildItem $kits -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^10\.' } |
        Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Join-Path $_.FullName "x64\$name" } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}

function Get-BinaryArchitecture([string]$path) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($path))
    try {
        if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Invalid executable: $path" }
        $reader.BaseStream.Position = 0x3C
        $peOffset = $reader.ReadUInt32()
        $reader.BaseStream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) { throw "Invalid PE signature: $path" }
        switch ($reader.ReadUInt16()) {
            0x014C { 'x86' }
            0x8664 { 'x64' }
            0xAA64 { 'arm64' }
            default { throw "Unsupported executable architecture: $path" }
        }
    }
    finally {
        $reader.Dispose()
    }
}

$architecture = $null
foreach ($f in 'CopilotHere.dll','CopilotHere.exe') {
    $path = Join-Path $bin $f
    if (-not (Test-Path $path)) { throw "bin\$f missing - run build.cmd first." }
    $binaryArchitecture = Get-BinaryArchitecture $path
    if ($architecture -and $architecture -ne $binaryArchitecture) {
        throw 'DLL and EXE architectures differ - rebuild both with build.cmd.'
    }
    $architecture = $binaryArchitecture
}
$makeappx = Find-SdkTool 'makeappx.exe'
$signtool = Find-SdkTool 'signtool.exe'
if (-not $makeappx -or -not $signtool) { throw 'Windows SDK not found (need makeappx.exe and signtool.exe).' }

New-Item -ItemType Directory -Force $out | Out-Null

# --- 1. Signing cert -------------------------------------------------------
$cert = Get-ChildItem Cert:\CurrentUser\My |
        Where-Object { $_.Subject -eq $Publisher -and $_.NotAfter -gt (Get-Date).AddDays(7) -and $_.HasPrivateKey } |
        Select-Object -First 1
if (-not $cert) {
    Write-Host "Creating signing certificate $Publisher"
    $cert = New-SelfSignedCertificate -Type Custom -Subject $Publisher `
        -KeyUsage DigitalSignature -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 `
        -KeyExportPolicy NonExportable -FriendlyName 'CopilotHere sparse package' `
        -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(2) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
}

# --- 2. Trust it (elevated, once) -----------------------------------------
$trusted = Get-ChildItem Cert:\LocalMachine\TrustedPeople | Where-Object Thumbprint -eq $cert.Thumbprint
if (-not $trusted) {
    $cer = Join-Path $out 'CopilotHere.cer'
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    Write-Host 'Trusting certificate in LocalMachine\TrustedPeople (UAC prompt)...'
    $cerForCommand = $cer.Replace("'", "''")
    $cmd = "Import-Certificate -FilePath '$cerForCommand' -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null"
    $powerShell = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe'
    $p = Start-Process -FilePath $powerShell -Verb RunAs -Wait -PassThru `
         -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-Command',$cmd
    if ($p.ExitCode -ne 0) { throw 'Certificate import failed or was cancelled.' }
}

# --- 3. Remove old version, copy binaries ---------------------------------
$old = Get-AppxPackage -Name CopilotHere
if ($old) {
    Write-Host 'Removing previous version (Explorer will restart to release the DLL)...'
    $old | Remove-AppxPackage
    Stop-Process -Name explorer -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2
}
New-Item -ItemType Directory -Force $InstallDir | Out-Null
Copy-Item (Join-Path $bin 'CopilotHere.dll'), (Join-Path $bin 'CopilotHere.exe') $InstallDir -Force
Copy-Item (Join-Path $root 'THIRD-PARTY-NOTICES.txt') $InstallDir -Force

# --- 4. Pack + sign -------------------------------------------------------
$stage = Join-Path $out 'stage'
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $stage 'Assets') | Out-Null
Copy-Item (Join-Path $root 'package\Assets\*') (Join-Path $stage 'Assets')
Copy-Item (Join-Path $root 'THIRD-PARTY-NOTICES.txt') $stage
$manifest = (Get-Content (Join-Path $root 'package\AppxManifest.xml') -Raw).Replace('__PUBLISHER__', [Security.SecurityElement]::Escape($Publisher)).Replace('__ARCHITECTURE__', $architecture)
[IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $manifest, (New-Object Text.UTF8Encoding $false))

$msix = Join-Path $out 'CopilotHere.msix'
& $makeappx pack /d $stage /p $msix /nv /o | Out-Host
if ($LASTEXITCODE) { throw 'makeappx failed.' }
& $signtool sign /fd SHA256 /s My /sha1 $cert.Thumbprint $msix | Out-Host
if ($LASTEXITCODE) { throw 'signtool failed.' }

# --- 5. Register ----------------------------------------------------------
Add-AppxPackage -Path $msix -ExternalLocation $InstallDir
if (-not (Get-Process explorer -ErrorAction SilentlyContinue)) { Start-Process explorer.exe }

Write-Host "`nInstalled. Right-click any folder (or folder background) -> 'Open in GitHub Copilot'."
