# How to build, sign and run llopenfiles

`llopenfiles.exe` is a Windows x64 command-line tool. Release builds are Authenticode-signed
with a self-signed **LanDen Labs Code Signing** certificate. Windows only treats that signature
as valid after the certificate has been trusted on the machine (see [Install certificate](#install-certificate)).

---

## Build

### Requirements
- Windows 10/11 x64
- Visual Studio 2022 or newer with the **Desktop development with C++** workload (MSVC v143+)
- Windows 10/11 SDK (provides `signtool.exe`, needed only for signing)

### Option 1 - Visual Studio
1. Open `llopenfiles-ms\llopenfiles.sln`.
2. Select **Release** / **x64**.
3. Build > Build Solution.

Output: `llopenfiles-ms\x64\Release\llopenfiles.exe`

### Option 2 - Command line
From a *Developer PowerShell / Command Prompt for VS*:

```bat
msbuild llopenfiles-ms\llopenfiles.sln /p:Configuration=Release /p:Platform=x64
```

### Option 3 - install.bat
`install.bat` builds Release x64 and copies the exe to `%bindir%` (or `c:\opt\bin` / `d:\opt\bin`).
Set `msbuild` to the full path of `MSBuild.exe` first if it is not at the fallback location:

```bat
set msbuild=C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe
install.bat
```

### Option 4 - GitHub release (signed)
Pushing a tag `v*` runs `.github/workflows/build.yml`, which builds, signs, and publishes a
GitHub release containing:

| File                 | Purpose                                         |
|----------------------|-------------------------------------------------|
| `llopenfiles.exe`    | Signed program                                  |
| `llopenfiles.cer`    | Public certificate that signed it               |
| `install-cert.ps1`   | Trusts the certificate on this machine          |
| `uninstall-cert.ps1` | Removes the trusted certificate(s)              |

```bat
git tag v6.12.06
git push origin v6.12.06
```

If repo secrets `CODESIGN_CERT_BASE64` (base64 `.pfx`) and `CODESIGN_CERT_PASSWORD` are set,
that certificate is used. Otherwise a new self-signed certificate is generated for each build
(its private key is discarded after signing).

---

## Sign a local build (optional)

Local builds are unsigned. To sign one yourself with a self-signed certificate, run in PowerShell
from the repo root:

```powershell
$pfx  = "$env:TEMP\codesign.pfx"
$pass = [guid]::NewGuid().ToString('N')
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=LanDen Labs Code Signing' `
          -KeyUsage DigitalSignature -CertStoreLocation Cert:\CurrentUser\My `
          -NotAfter (Get-Date).AddYears(5) -TextExtension @('2.5.29.19={text}')
Export-PfxCertificate -Cert $cert -FilePath $pfx -Password (ConvertTo-SecureString $pass -AsPlainText -Force) | Out-Null
Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey

.\.github\scripts\sign-exe.ps1 -Path llopenfiles-ms\x64\Release\llopenfiles.exe -PfxPath $pfx -PfxPassword $pass
Remove-Item $pfx
```

Then trust it with `install-cert.ps1 -ExePath llopenfiles-ms\x64\Release\llopenfiles.exe`.

---

## Install certificate

Put `llopenfiles.exe`, `install-cert.ps1` (and optionally `llopenfiles.cer`) in the same folder.
From a **normal (non-admin)** PowerShell in that folder:

```powershell
powershell -ExecutionPolicy Bypass -File .\install-cert.ps1
```

Or point it at an exe elsewhere:

```powershell
powershell -ExecutionPolicy Bypass -File .\install-cert.ps1 -ExePath C:\opt\bin\llopenfiles.exe
```

What it does:
1. Reads the signing certificate from the exe (or from `llopenfiles.cer` if the exe is not signed).
2. Imports it into `LocalMachine\Root` and `LocalMachine\TrustedPublisher` (one UAC prompt).
3. Runs `Unblock-File` on the exe to remove the "downloaded from the internet" mark.
4. Prints the signature status.

Verify:

```powershell
Get-AuthenticodeSignature .\llopenfiles.exe | Format-List Status, SignerCertificate
```

`Status` should be `Valid`. Before the certificate is trusted it shows `UnknownError`
(untrusted root). The program runs either way.

> Each self-signed CI build uses a new certificate, so run `install-cert.ps1` again for each
> new release.

---

## Uninstall certificate

From a **normal (non-admin)** PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File .\uninstall-cert.ps1           # remove certificate(s)
powershell -ExecutionPolicy Bypass -File .\uninstall-cert.ps1 -WhatIf   # list only, remove nothing
```

It removes **every** self-signed certificate with subject `CN=LanDen Labs Code Signing` from
the LocalMachine and CurrentUser `Root` and `TrustedPublisher` stores (UAC prompt for
LocalMachine). CA-issued certificates and the LanDen Labs widget MSIX certificates
(`CN=LanDen Labs`) are not touched.

After removal, `llopenfiles.exe` still runs; its signature just shows as untrusted again. Other
LanDen Labs command-line tools signed with the same subject are affected the same way.

---

## Run

`llopenfiles` needs an elevated (Administrator) prompt to see handles from other users'
and system processes.

```bat
llopenfiles -?                              ; Help
llopenfiles                                 ; Show all open files
llopenfiles file1.txt file2pat              ; Only show open file matches
llopenfiles .*File.*                        ; Full regExp on full path
llopenfiles -pid=123 -pid=345               ; Show files of matched process ids
llopenfiles -close my_text_file.txt         ; If matched, try and close it
llopenfiles -terminate my_text_file.txt     ; If matched, try and terminate process
```
