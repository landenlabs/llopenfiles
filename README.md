<table border="0">
  <tr>
    <td>
      <!-- VERSION -->v6.12.06<br>
      <!-- DATE -->06-Dec-2026<br>
      Windows<br>
      <a href="https://landenlabs.com">Home</a>
    </td>
    <td>
      <a href="https://landenlabs.com">
        <img src="screens/landen_labs_300.webp" width="300" alt="LanDen Labs">
      </a>
    </td>
  </tr>
</table>

# llopenfiles
DOS / Windows command line list openfiles

[![Build status](https://github.com/landenlabs/llopenfiles/actions/workflows/build.yml/badge.svg)](https://github.com/landenlabs/llopenfiles/actions/workflows/build.yml)
[![License: Apache 2.0](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)

Visit home website

[https://landenlabs.com](https://landenlabs.com)


## Introduction

Command line utility to list or find open files. Default is to list all open files preceded with the process name and id. 
Optionally you can pass a process id to limit output to just that process
or pass part of a file name to isolate individual files. 

Code is all C++ with MS Visual Studio solution.

## Install (signed release)

Release builds of `llopenfiles.exe` are Authenticode-signed with a self-signed LanDen Labs
code-signing certificate. To have Windows trust the signature (and clear the "downloaded from
the internet" block), download `llopenfiles.exe`, `install-cert.ps1` (and optionally
`llopenfiles.cer`) from the [release](https://github.com/landenlabs/llopenfiles/releases) into
one folder, then from a normal PowerShell run:

```powershell
powershell -ExecutionPolicy Bypass -File .\install-cert.ps1      # trust certificate (one UAC prompt)
powershell -ExecutionPolicy Bypass -File .\uninstall-cert.ps1    # remove it again
```

Check with `Get-AuthenticodeSignature .\llopenfiles.exe` - status should be `Valid`.

## Help Banner:
<pre>
llopenfiles.exe -?

List open files v6.05.05 Jan 25 2026
llopenfiles
  -pid=<pid>   ; Limit scan to this pid
  -closeHandle ; When matching open handle found, try and close it
  -terminate   ; When matching open handle found, try and terminate process
  -verbose     ; Show extra information

  partOfFileName ...

Examples:
  llopenfiles                              ; Show all open files
  llopenfiles file1.txt file2pat           ; Only show open file matches
  llopenfiles .*File.*                     ; Full regExp on full path
  llopenfiles -pid=123 -pid=345            ; Show files of matched process ids
  llopenfiles -pid=123 -pid=345 filepat1 filepat2
  llopenfiles -close my_text_file.txt      ; If matched, try and close it
  llopenfiles -terminate my_text_file.txt  ; If matched, try and terminate process
</pre>

### Code based off of work from these github projects
 
- https://github.com/AlSch092/DetectOpenHandles
- https://github.com/yihleego/handle-tools/tree/master/src

### Win32 API

- [NtQuerySystemInformation function](https://docs.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntquerysysteminformation)
- [NtQueryObject function](https://docs.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntqueryobject)
- [ZwDuplicateObject function](https://docs.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwduplicateobject)

### Process Utilities

- [Handle](https://docs.microsoft.com/en-us/sysinternals/downloads/handle)
- [Process Explorer](https://docs.microsoft.com/en-us/sysinternals/downloads/process-explorer)

## License

```
Copyright 2026 Dennis Lang

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

 http://www.apache.org/licenses/LICENSE-2.0
Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
```
See [LICENSE](LICENSE) for the full license text.
