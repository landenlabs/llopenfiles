# Copyright (c) 2026 LanDen Labs - Dennis Lang
#
# Authenticode-sign one or more executables with a .pfx certificate.
#
#   pwsh .github/scripts/sign-exe.ps1 -Path llopenfiles.exe -PfxPath cert.pfx -PfxPassword secret
#   pwsh .github/scripts/sign-exe.ps1 -Path llopenfiles.exe -PfxPath cert.pfx -PfxPassword secret -TimestampUrl http://timestamp.digicert.com
#
# A timestamp keeps the signature valid after the certificate expires. If the timestamp server
# is unreachable the file is signed without one (with a warning) rather than failing the build.

param(
    [Parameter(Mandatory)] [string[]] $Path,
    [Parameter(Mandatory)] [string] $PfxPath,
    [string] $PfxPassword = '',
    [string] $TimestampUrl = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'

# Locate signtool (newest Windows SDK first)
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" -ErrorAction SilentlyContinue |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending |
    Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { throw 'Windows SDK signtool.exe not found' }

foreach ($file in $Path) {
    $file = (Resolve-Path $file).Path
    $base = @('sign', '/fd', 'SHA256', '/f', $PfxPath)
    if ($PfxPassword) { $base += @('/p', $PfxPassword) }

    $signed = $false
    if ($TimestampUrl) {
        & $signtool @base /tr $TimestampUrl /td SHA256 $file
        $signed = ($LASTEXITCODE -eq 0)
        if (-not $signed) { Write-Warning "Timestamped signing failed for $file - signing without timestamp" }
    }
    if (-not $signed) {
        & $signtool @base $file
        if ($LASTEXITCODE) { throw "signtool failed on $file ($LASTEXITCODE)" }
    }

    $sig = Get-AuthenticodeSignature -FilePath $file
    if (-not $sig.SignerCertificate) { throw "No signature found on $file after signing" }
    Write-Host "Signed $file  [$($sig.SignerCertificate.Subject)  $($sig.SignerCertificate.Thumbprint)]  status=$($sig.Status)"
}
