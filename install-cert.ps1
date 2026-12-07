# Copyright (c) 2026 LanDen Labs - Dennis Lang
#
# Trust the self-signed certificate that signed llopenfiles.exe, so Windows reports the
# signature as valid on this machine, and clear the "downloaded from the internet" mark.
#
# Put this script in the same folder as the downloaded llopenfiles.exe (and optional
# llopenfiles.cer), then from a normal (non-admin) PowerShell:
#
#   powershell -ExecutionPolicy Bypass -File .\install-cert.ps1
#   powershell -ExecutionPolicy Bypass -File .\install-cert.ps1 -ExePath C:\opt\bin\llopenfiles.exe
#
# Only the certificate import is elevated (one UAC prompt).
#
# The certificate is added to LocalMachine\Root (so the signature chain is trusted) and
# LocalMachine\TrustedPublisher (so the publisher is trusted). It is a code-signing-only
# certificate whose private key was discarded after the release build, so it cannot be used
# to sign anything else. Remove it any time with uninstall-cert.ps1.

param(
    [string] $ExePath = '',
    [string] $CerPath = ''
)

$ErrorActionPreference = 'Stop'
$here = if ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
$stores = 'Root', 'TrustedPublisher'

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    (New-Object Security.Principal.WindowsPrincipal $id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# 1. Locate the exe
if (-not $ExePath) { $ExePath = Join-Path $here 'llopenfiles.exe' }
$haveExe = Test-Path $ExePath
if ($haveExe) {
    $ExePath = (Resolve-Path $ExePath).Path
    Write-Host "Program: $ExePath"
}

# 2. Get the signing certificate - prefer the one embedded in the exe so it always matches
$cert = $null
$sig = $null
if ($haveExe) {
    $sig = Get-AuthenticodeSignature -FilePath $ExePath
    if ($sig.SignerCertificate) { $cert = $sig.SignerCertificate }
}
if (-not $cert) {
    if (-not $CerPath) { $CerPath = Join-Path $here 'llopenfiles.cer' }
    if (-not (Test-Path $CerPath)) {
        throw "llopenfiles.exe is not signed (or not found) and $CerPath was not found."
    }
    $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 (Resolve-Path $CerPath).Path
}
Write-Host "Signer:  $($cert.Subject)  [$($cert.Thumbprint)]"
if ($cert.Subject -ne $cert.Issuer) {
    Write-Host 'Certificate is CA-issued, not self-signed - no need to trust it manually.'
}

# 3. Trust it unless already trusted
$missing = @($stores | Where-Object { -not (Test-Path "Cert:\LocalMachine\$_\$($cert.Thumbprint)") })
if ($cert.Subject -eq $cert.Issuer -and $missing.Count -gt 0) {
    $tmpCer = Join-Path $env:TEMP "llopenfiles-$($cert.Thumbprint).cer"
    [IO.File]::WriteAllBytes($tmpCer, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    $importCmd = ($missing | ForEach-Object {
        "Import-Certificate -FilePath '$tmpCer' -CertStoreLocation Cert:\LocalMachine\$_ | Out-Null"
    }) -join '; '
    try {
        if (Test-IsAdmin) {
            Invoke-Expression $importCmd
        } else {
            Write-Host 'Requesting administrator rights to trust the certificate...'
            $enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes("`$ErrorActionPreference='Stop'; $importCmd"))
            $p = Start-Process powershell.exe -Verb RunAs -Wait -PassThru `
                -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-EncodedCommand', $enc
            if ($p.ExitCode -ne 0) { throw "Certificate import failed (exit $($p.ExitCode))." }
        }
    } finally {
        Remove-Item $tmpCer -ErrorAction SilentlyContinue
    }
    foreach ($s in $stores) {
        if (-not (Test-Path "Cert:\LocalMachine\$s\$($cert.Thumbprint)")) {
            throw "Certificate was not added to LocalMachine\$s."
        }
    }
    Write-Host "Certificate trusted (LocalMachine\$($stores -join ', LocalMachine\'))."
} elseif ($missing.Count -eq 0) {
    Write-Host 'Certificate already trusted.'
}

# 4. Remove the Mark-of-the-Web so SmartScreen does not block the downloaded files
if ($haveExe) {
    Unblock-File -Path $ExePath
    $sig = Get-AuthenticodeSignature -FilePath $ExePath
    $color = if ($sig.Status -eq 'Valid') { 'Green' } else { 'Yellow' }
    Write-Host "Signature status: $($sig.Status)" -ForegroundColor $color
}
