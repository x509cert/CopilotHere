<#
  uninstall.ps1 - remove the package and binaries.
  -RemoveCert also deletes the signing cert (TrustedPeople removal needs UAC).
#>
param(
    [string]$Publisher  = 'CN=CopilotHere Dev',
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'Programs\CopilotHere'),
    [switch]$RemoveCert
)
$ErrorActionPreference = 'Stop'

Get-AppxPackage -Name CopilotHere | Remove-AppxPackage
Stop-Process -Name explorer -Force -ErrorAction SilentlyContinue   # release the DLL
Start-Sleep -Seconds 2
Remove-Item $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
if (-not (Get-Process explorer -ErrorAction SilentlyContinue)) { Start-Process explorer.exe }

if ($RemoveCert) {
    $certs = Get-ChildItem Cert:\CurrentUser\My | Where-Object Subject -eq $Publisher
    foreach ($c in $certs) {
        $cmd = "Get-ChildItem Cert:\LocalMachine\TrustedPeople | Where-Object Thumbprint -eq '$($c.Thumbprint)' | Remove-Item"
        $powerShell = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe'
        Start-Process -FilePath $powerShell -Verb RunAs -Wait -ArgumentList '-NoProfile','-Command',$cmd
        Remove-Item $c.PSPath
    }
}
Write-Host 'Uninstalled.'
