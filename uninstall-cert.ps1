# Copyright (c) 2026 LanDen Labs - Dennis Lang
#
# Remove the self-signed code-signing certificate(s) that install-cert.ps1 added.
#
#   powershell -ExecutionPolicy Bypass -File .\uninstall-cert.ps1           # remove certificate(s)
#   powershell -ExecutionPolicy Bypass -File .\uninstall-cert.ps1 -WhatIf   # show what would be removed
#
# Run from a normal (non-admin) PowerShell; only the LocalMachine removal is elevated (one UAC prompt).
#
# Self-signed releases generate a new certificate per build, so every release you trusted left its
# own certificate behind. This removes ALL certificates whose Subject equals -Subject (default
# 'CN=LanDen Labs Code Signing') AND that are self-signed (Issuer == Subject). CA-issued
# certificates are never touched. The LanDen Labs widget MSIX certificates ('CN=LanDen Labs')
# use a different subject and are not affected.
#
# Note: other LanDen Labs command-line tools may be signed with the same subject; after removal
# their signatures will show as untrusted again (they still run).

[CmdletBinding(SupportsShouldProcess)]
param(
    [string] $Subject = 'CN=LanDen Labs Code Signing'
)

$ErrorActionPreference = 'Stop'

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    (New-Object Security.Principal.WindowsPrincipal $id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# 1. Find matching self-signed certificates in the stores an install could have used
$stores = 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher',
          'Cert:\CurrentUser\Root', 'Cert:\CurrentUser\TrustedPublisher'
$found = foreach ($s in $stores) {
    Get-ChildItem -Path $s -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $Subject -and $_.Issuer -eq $_.Subject } |
        ForEach-Object { [pscustomobject]@{ Store = $s; Thumbprint = $_.Thumbprint; NotAfter = $_.NotAfter } }
}
$found = @($found)
if ($found.Count -eq 0) {
    Write-Host "No self-signed '$Subject' certificates found. Nothing to remove."
    exit 0
}
$found | ForEach-Object { Write-Host "Found:   $($_.Store)\$($_.Thumbprint)  (expires $($_.NotAfter.ToString('yyyy-MM-dd')))" }

if (-not $PSCmdlet.ShouldProcess("$($found.Count) certificate(s)", 'Remove')) { exit 0 }

# 2. Remove them. CurrentUser stores need no elevation; LocalMachine stores do.
$userCerts    = @($found | Where-Object { $_.Store -like 'Cert:\CurrentUser\*' })
$machineCerts = @($found | Where-Object { $_.Store -like 'Cert:\LocalMachine\*' })

foreach ($c in $userCerts) {
    Remove-Item -Path "$($c.Store)\$($c.Thumbprint)" -Force
}

if ($machineCerts.Count -gt 0) {
    $paths = ($machineCerts | ForEach-Object { "'$($_.Store)\$($_.Thumbprint)'" }) -join ','
    $removeCmd = "`$ErrorActionPreference='Stop'; foreach (`$p in @($paths)) { Remove-Item -Path `$p -Force }"
    if (Test-IsAdmin) {
        Invoke-Expression $removeCmd
    } else {
        Write-Host 'Requesting administrator rights to remove the certificate...'
        $enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($removeCmd))
        $p = Start-Process powershell.exe -Verb RunAs -Wait -PassThru `
            -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-EncodedCommand', $enc
        if ($p.ExitCode -ne 0) { throw "Certificate removal failed (exit $($p.ExitCode))." }
    }
}

# 3. Verify
$left = @($found | Where-Object { Test-Path "$($_.Store)\$($_.Thumbprint)" })
if ($left.Count -gt 0) {
    $left | ForEach-Object { Write-Host "Still present: $($_.Store)\$($_.Thumbprint)" -ForegroundColor Red }
    exit 1
}
Write-Host "Removed $($found.Count) certificate(s)." -ForegroundColor Green
