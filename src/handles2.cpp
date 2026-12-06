// Handle2
//
//  Show open files for each process
//
// Based off https://github.com/AlSch092/DetectOpenHandles
//-------------------------------------------------------------------------------------------------
//
// Author: Dennis Lang - 2026
// https://landenlabs.com/
//
// This file is part of llopenfiles project.
//
// ----- License ----
//
// Copyright (c) 2026 Dennis Lang
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
// of the Software, and to permit persons to whom the Software is furnished to do
// so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.


#include "handles2.hpp"
#include "global.hpp"

#include <TlHelp32.h>
#include <RestartManager.h>
#include <iostream>
#include <regex>
#include <map>
#include <set>

#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)

static const SYSTEM_INFORMATION_CLASS SystemExtendedHandleInformation = (SYSTEM_INFORMATION_CLASS)64;
static const OBJECT_INFORMATION_CLASS ObjectNameInformation = (OBJECT_INFORMATION_CLASS)1;

static const DWORD NAME_QUERY_TIMEOUT_MS = 250;   // Max wait for a single handle's name query
static const size_t RM_MAX_DIR_FILES = 10000;     // Max files registered when RM scans a directory
static const Pid_t SYSTEM_PID = 4;

//-------------------------------------------------------------------------------------------------
// String helpers

static std::wstring Utf8ToWide(const std::string& in) {
    if (in.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, in.data(), (int)in.size(), NULL, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, in.data(), (int)in.size(), &out[0], len);
    return out;
}

static std::string WideToUtf8(const std::wstring& in) {
    if (in.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, in.data(), (int)in.size(), NULL, 0, NULL, NULL);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, in.data(), (int)in.size(), &out[0], len, NULL, NULL);
    return out;
}

static std::wstring ToLower(std::wstring str) {
    if (!str.empty())
        CharLowerBuffW(&str[0], (DWORD)str.size());
    return str;
}

static bool StartsWith(const std::wstring& str, const std::wstring& prefix) {
    return str.size() >= prefix.size() && str.compare(0, prefix.size(), prefix) == 0;
}

static std::string GetErrorMsg(DWORD error) {
    std::string msg;
    if (error != 0) {
        char* pszMessage = NULL;
        FormatMessageA(
            FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            NULL, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pszMessage, 0, NULL);
        if (pszMessage != NULL) {
            msg = pszMessage;
            LocalFree(pszMessage);
        }
        size_t eolPos = msg.find_first_of("\r\n");
        if (eolPos != std::string::npos)
            msg.resize(eolPos);
    }
    return msg;
}

//-------------------------------------------------------------------------------------------------
// If name is an existing file or directory, return its full long-name path (no trailing slash),
// which is the form handle paths are reported in. Relative and 8.3 short names are expanded.

static bool ResolveExistingPath(const std::wstring& name, std::wstring& fullPath, DWORD& attr) {
    DWORD len = GetFullPathNameW(name.c_str(), 0, NULL, NULL);
    if (len == 0)
        return false;
    fullPath.assign(len, L'\0');
    len = GetFullPathNameW(name.c_str(), len, &fullPath[0], NULL);
    fullPath.resize(len);

    attr = GetFileAttributesW(fullPath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        return false;

    len = GetLongPathNameW(fullPath.c_str(), NULL, 0);
    if (len > 0) {
        std::wstring longPath(len, L'\0');
        len = GetLongPathNameW(fullPath.c_str(), &longPath[0], len);
        if (len > 0 && len < longPath.size()) {
            longPath.resize(len);
            fullPath = longPath;
        }
    }
    while (fullPath.size() > 3 && fullPath.back() == L'\\')
        fullPath.pop_back();
    return true;
}

//-------------------------------------------------------------------------------------------------
// Case-insensitive name matcher: substring match, or full regular-expression match.
// Names that are existing paths also match on their full long path.

class Matcher {
    struct Pattern {
        std::wstring lower;
        std::wregex  re;
        bool         hasRe;
    };
    std::vector<Pattern> patterns;

public:
    explicit Matcher(const NameList& names) {
        for (const string& name : names) {
            Pattern pat;
            std::wstring wname = Utf8ToWide(name);
            pat.lower = ToLower(wname);
            pat.hasRe = false;
            try {
                pat.re = std::wregex(wname, std::regex::extended | std::regex::icase);
                pat.hasRe = true;
            } catch (const std::regex_error&) {
                // Not a valid regex (e.g. plain path with backslashes) - substring only.
            }
            patterns.push_back(pat);

            std::wstring fullPath;
            DWORD attr;
            if (ResolveExistingPath(wname, fullPath, attr) && ToLower(fullPath) != pat.lower) {
                Pattern pathPat;
                pathPat.lower = ToLower(fullPath);
                pathPat.hasRe = false;
                patterns.push_back(pathPat);
            }
        }
    }

    bool empty() const { return patterns.empty(); }

    bool Match(const std::wstring& str) const {
        std::wstring lower = ToLower(str);
        for (const Pattern& pat : patterns) {
            if (lower.find(pat.lower) != std::wstring::npos)
                return true;
            if (pat.hasRe && std::regex_match(str, pat.re))
                return true;
        }
        return false;
    }
};

//-------------------------------------------------------------------------------------------------
// Map NT device paths (\Device\HarddiskVolume3\...) to DOS paths (C:\...).

class DeviceMap {
    std::vector<std::pair<std::wstring, std::wstring>> map;   // device prefix -> dos prefix

public:
    DeviceMap() {
        wchar_t drive[3] = L"A:";
        wchar_t target[MAX_PATH];
        for (wchar_t letter = L'A'; letter <= L'Z'; letter++) {
            drive[0] = letter;
            if (QueryDosDeviceW(drive, target, MAX_PATH) != 0)
                map.push_back(std::make_pair(std::wstring(target), std::wstring(drive)));
        }
        map.push_back(std::make_pair(std::wstring(L"\\Device\\Mup"), std::wstring(L"\\")));
        map.push_back(std::make_pair(std::wstring(L"\\Device\\LanmanRedirector"), std::wstring(L"\\")));
    }

    std::wstring ToDos(const std::wstring& ntPath) const {
        for (const auto& entry : map) {
            const std::wstring& dev = entry.first;
            if (StartsWith(ntPath, dev) && (ntPath.size() == dev.size() || ntPath[dev.size()] == L'\\'))
                return entry.second + ntPath.substr(dev.size());
        }
        return ntPath;
    }
};

static DeviceMap* g_deviceMap = nullptr;

//-------------------------------------------------------------------------------------------------
// Get file path of a (duplicated) handle. May block forever on some synchronous file objects,
// so it is only called from a NameResolver worker thread.

static std::wstring QueryHandlePath(HANDLE handle) {
    std::vector<wchar_t> buf(1024);
    DWORD len = GetFinalPathNameByHandleW(handle, buf.data(), (DWORD)buf.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (len >= buf.size()) {
        buf.resize(len + 1);
        len = GetFinalPathNameByHandleW(handle, buf.data(), (DWORD)buf.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    }
    if (len > 0 && len < buf.size()) {
        std::wstring path(buf.data(), len);
        if (StartsWith(path, L"\\\\?\\UNC\\"))
            return L"\\\\" + path.substr(8);
        if (StartsWith(path, L"\\\\?\\"))
            return path.substr(4);
        return path;
    }

    // Fallback - NT object name, e.g. \Device\HarddiskVolume3\dir\file.txt
    std::vector<BYTE> obj(2048);
    ULONG retLen = 0;
    NTSTATUS status = NtQueryObject(handle, ObjectNameInformation, obj.data(), (ULONG)obj.size(), &retLen);
    if ((status == STATUS_INFO_LENGTH_MISMATCH || status == STATUS_BUFFER_OVERFLOW) && retLen > obj.size()) {
        obj.resize(retLen);
        status = NtQueryObject(handle, ObjectNameInformation, obj.data(), (ULONG)obj.size(), &retLen);
    }
    if (NT_SUCCESS(status)) {
        const UNICODE_STRING* name = (const UNICODE_STRING*)obj.data();
        if (name->Buffer != NULL && name->Length != 0) {
            std::wstring ntPath(name->Buffer, name->Length / sizeof(wchar_t));
            return g_deviceMap ? g_deviceMap->ToDos(ntPath) : ntPath;
        }
    }
    return std::wstring();
}

//-------------------------------------------------------------------------------------------------
// Runs QueryHandlePath on a worker thread with a timeout. If the worker hangs, it is abandoned
// (left blocked, its state leaked) and a new worker is started for the next query.

class NameResolver {
    struct Job {
        HANDLE thread   = NULL;
        HANDLE startEvt = NULL;
        HANDLE doneEvt  = NULL;
        HANDLE handle   = NULL;
        bool   quit     = false;
        std::wstring result;
    };
    Job* job = nullptr;

    static DWORD WINAPI WorkerProc(LPVOID param) {
        Job* pJob = (Job*)param;
        for (;;) {
            WaitForSingleObject(pJob->startEvt, INFINITE);
            if (pJob->quit)
                break;
            pJob->result = QueryHandlePath(pJob->handle);
            SetEvent(pJob->doneEvt);
        }
        return 0;
    }

    bool Start() {
        job = new Job;
        job->startEvt = CreateEventW(NULL, FALSE, FALSE, NULL);
        job->doneEvt  = CreateEventW(NULL, FALSE, FALSE, NULL);
        job->thread = CreateThread(NULL, 0, WorkerProc, job, 0, NULL);
        if (job->thread == NULL || job->startEvt == NULL || job->doneEvt == NULL) {
            delete job;   // leak any event handles, never expected
            job = nullptr;
            return false;
        }
        return true;
    }

public:
    // Returns false if the query timed out; caller must NOT close the handle in that case,
    // since the abandoned worker may still be using it.
    bool Resolve(HANDLE handle, std::wstring& path, DWORD timeoutMs) {
        path.clear();
        if (job == nullptr && !Start()) {
            path = QueryHandlePath(handle);   // no worker thread available, run inline
            return true;
        }
        job->handle = handle;
        SetEvent(job->startEvt);
        if (WaitForSingleObject(job->doneEvt, timeoutMs) == WAIT_OBJECT_0) {
            path.swap(job->result);
            return true;
        }
        job = nullptr;   // abandon hung worker
        return false;
    }

    ~NameResolver() {
        if (job != nullptr) {
            job->quit = true;
            SetEvent(job->startEvt);
            WaitForSingleObject(job->thread, 1000);
            CloseHandle(job->thread);
            CloseHandle(job->startEvt);
            CloseHandle(job->doneEvt);
            delete job;
        }
    }
};

//-------------------------------------------------------------------------------------------------
// Returns vector of all active handles on system

std::vector<Handles2::SYSTEM_HANDLE_EX> Handles2::GetHandles() {
    ULONG bufferSize = 0x100000;
    std::vector<BYTE> buffer;
    NTSTATUS status;

    for (;;) {
        buffer.resize(bufferSize);
        ULONG retLen = 0;
        status = NtQuerySystemInformation(SystemExtendedHandleInformation, buffer.data(), bufferSize, &retLen);
        if (status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        // Handle count can grow between calls, so add headroom.
        bufferSize = std::max(bufferSize * 2, retLen + 0x10000);
        if (bufferSize > 0x40000000) {
            fprintf(stderr, "Handle table too large @ Handles::GetHandles\n");
            return {};
        }
    }

    if (!NT_SUCCESS(status)) {
        fprintf(stderr, "NtQuerySystemInformation failed 0x%08lX @ Handles::GetHandles\n", (unsigned long)status);
        return {};
    }

    PSYSTEM_HANDLE_INFORMATION_EX handleInfo = (PSYSTEM_HANDLE_INFORMATION_EX)buffer.data();
    return std::vector<SYSTEM_HANDLE_EX>(
        handleInfo->Handles, handleInfo->Handles + handleInfo->NumberOfHandles);
}

//-------------------------------------------------------------------------------------------------
// Object type indexes are assigned at boot and change between Windows builds, so determine the
// "File" type index from a handle we open ourselves.

static HANDLE OpenProbeFile() {
    wchar_t exePath[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, exePath, MAX_PATH);
    HANDLE probe = INVALID_HANDLE_VALUE;
    if (len > 0 && len < MAX_PATH) {
        probe = CreateFileW(exePath, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (probe == INVALID_HANDLE_VALUE) {
        probe = CreateFileW(L"NUL", FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }
    return probe;
}

static int FindFileTypeIndex(const std::vector<Handles2::SYSTEM_HANDLE_EX>& handles, HANDLE probe) {
    if (probe == INVALID_HANDLE_VALUE)
        return -1;
    ULONG_PTR selfPid = GetCurrentProcessId();
    for (const auto& entry : handles) {
        if (entry.UniqueProcessId == selfPid && entry.HandleValue == (ULONG_PTR)probe)
            return entry.ObjectTypeIndex;
    }
    return -1;
}

//-------------------------------------------------------------------------------------------------
// Admin shells have SeDebugPrivilege, but it is disabled until enabled by the process.

static bool EnableDebugPrivilege() {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return false;

    LUID luid;
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        TOKEN_PRIVILEGES tkp;
        tkp.PrivilegeCount = 1;
        tkp.Privileges[0].Luid = luid;
        tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(hToken, FALSE, &tkp, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(hToken);
    return ok;
}

//-------------------------------------------------------------------------------------------------
// pid -> exe name for every process, works even when we can't open the process.

static std::map<Pid_t, std::wstring> GetProcessNames() {
    std::map<Pid_t, std::wstring> names;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry;
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snap, &entry)) {
            do {
                names[entry.th32ProcessID] = entry.szExeFile;
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
    }
    names[SYSTEM_PID] = L"System";
    return names;
}

//-------------------------------------------------------------------------------------------------
// Shared state for reporting matches and acting on them (close handle / terminate process).

struct Finder {
    const PidList& findPids;
    bool closeHandle;
    bool terminateProc;
    bool allowAction;
    std::map<Pid_t, std::wstring> procNames;
    std::set<Pid_t> terminated;
    std::vector<std::pair<Pid_t, std::wstring>> handleMatches;   // pid, lowercase path

    Finder(const PidList& pids, const NameList& names, bool close, bool terminate)
        : findPids(pids), closeHandle(close), terminateProc(terminate),
          allowAction(!pids.empty() || !names.empty()) {
        procNames = GetProcessNames();
    }

    bool WantPid(Pid_t pid) const {
        return findPids.empty() || findPids.find(pid) != findPids.end();
    }

    std::string ProcName(Pid_t pid) const {
        auto it = procNames.find(pid);
        return (it != procNames.end()) ? WideToUtf8(it->second) : std::string("?");
    }

    bool IsProtectedPid(Pid_t pid) const {
        return pid == 0 || pid == SYSTEM_PID || pid == GetCurrentProcessId();
    }

    void Terminate(Pid_t pid) {
        if (terminated.find(pid) != terminated.end())
            return;
        terminated.insert(pid);
        std::string name = ProcName(pid);
        if (IsProtectedPid(pid)) {
            std::cerr << "Refusing to terminate " << name << "(" << pid << ")\n";
            return;
        }
        HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (proc != NULL && TerminateProcess(proc, 1)) {
            std::cerr << "Terminated " << name << "(" << pid << ")\n";
        } else {
            std::cerr << "Failed to terminate " << name << "(" << pid << ") " << GetErrorMsg(GetLastError()) << "\n";
        }
        if (proc != NULL)
            CloseHandle(proc);
    }

    void CloseRemoteHandle(HANDLE proc, Pid_t pid, HANDLE remoteHandle, const std::string& path) {
        std::string name = ProcName(pid);
        if (IsProtectedPid(pid)) {
            // Closing kernel handles owned by drivers can crash the system.
            std::cerr << "Refusing to close handle in " << name << "(" << pid << ") " << path << "\n";
            return;
        }
        if (DuplicateHandle(proc, remoteHandle, NULL, NULL, 0, FALSE, DUPLICATE_CLOSE_SOURCE)) {
            std::cout << "Closed handle on " << name << "(" << pid << ") " << path << std::endl;
        } else {
            std::cerr << "Failed to close handle on " << name << "(" << pid << ") " << path
                      << " " << GetErrorMsg(GetLastError()) << "\n";
        }
    }
};

//-------------------------------------------------------------------------------------------------
// Restart Manager - Microsoft's supported "who is locking this file" API. Also reports
// locks with no open file handle (loaded DLL/EXE images, memory-mapped files).
// Only works on files, so a directory argument registers the files beneath it.

static void CollectFiles(const std::wstring& dir, std::vector<std::wstring>& files, size_t maxFiles) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd,
        FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do {
        if (files.size() >= maxFiles)
            break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
                CollectFiles(full, files, maxFiles);
        } else {
            files.push_back(full);
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

static bool RmGetLockers(const std::vector<std::wstring>& files, std::vector<RM_PROCESS_INFO>& lockers) {
    lockers.clear();
    DWORD session;
    WCHAR sessionKey[CCH_RM_SESSION_KEY + 1] = { 0 };
    DWORD rc = RmStartSession(&session, 0, sessionKey);
    if (rc != ERROR_SUCCESS) {
        if (verbose)
            std::cerr << "RmStartSession failed " << GetErrorMsg(rc) << "\n";
        return false;
    }

    std::vector<LPCWSTR> fileList;
    for (const auto& file : files)
        fileList.push_back(file.c_str());

    rc = RmRegisterResources(session, (UINT)fileList.size(), fileList.data(), 0, NULL, 0, NULL);
    if (rc == ERROR_SUCCESS) {
        UINT needed = 0;
        UINT count = 0;
        DWORD reason = 0;
        do {
            count = (UINT)lockers.size();
            rc = RmGetList(session, &needed, &count, lockers.empty() ? NULL : lockers.data(), &reason);
            if (rc == ERROR_MORE_DATA)
                lockers.resize(needed);
        } while (rc == ERROR_MORE_DATA);
        if (rc == ERROR_SUCCESS)
            lockers.resize(count);
    }
    if (rc != ERROR_SUCCESS && verbose)
        std::cerr << "RestartManager failed " << GetErrorMsg(rc) << "\n";

    RmEndSession(session);
    return rc == ERROR_SUCCESS;
}

static void RestartManagerScan(Finder& finder, const NameList& findNames) {
    for (const string& name : findNames) {
        std::wstring fullPath;
        DWORD attr = 0;
        if (!ResolveExistingPath(Utf8ToWide(name), fullPath, attr))
            continue;   // Not an existing path, only usable as a pattern

        bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        std::vector<std::wstring> files;
        if (isDir) {
            CollectFiles(fullPath, files, RM_MAX_DIR_FILES);
            if (files.size() >= RM_MAX_DIR_FILES)
                std::cerr << "RestartManager: only first " << RM_MAX_DIR_FILES << " files under " << name << " checked\n";
        } else {
            files.push_back(fullPath);
        }
        if (files.empty())
            continue;

        std::vector<RM_PROCESS_INFO> lockers;
        if (!RmGetLockers(files, lockers))
            continue;

        std::wstring lowerPath = ToLower(fullPath);
        std::string displayPath = WideToUtf8(fullPath) + (isDir ? "\\..." : "");

        for (const RM_PROCESS_INFO& info : lockers) {
            Pid_t pid = info.Process.dwProcessId;
            if (!finder.WantPid(pid) || pid == GetCurrentProcessId())
                continue;

            // Skip if handle scan already reported this pid for this path.
            bool seen = false;
            for (const auto& match : finder.handleMatches) {
                if (match.first == pid && StartsWith(match.second, lowerPath)) {
                    seen = true;
                    break;
                }
            }
            if (seen)
                continue;

            std::string procName = finder.ProcName(pid);
            if (procName == "?")
                procName = WideToUtf8(info.strAppName);

            std::cout << procName << ", " << pid;
            if (verbose)
                std::cout << ", app=" << WideToUtf8(info.strAppName) << ", appType=" << info.ApplicationType;
            std::cout << ", " << displayPath << " (restart-manager)" << std::endl;
            matchCnt++;

            if (finder.allowAction) {
                if (finder.terminateProc)
                    finder.Terminate(pid);
                else if (finder.closeHandle)
                    std::cerr << "Lock held by " << procName << "(" << pid
                              << ") has no closable handle (mapped image/file), use -terminate\n";
            }
        }
    }
}

//-------------------------------------------------------------------------------------------------
int Handles2::FindHandles(
        const PidList& findPids,
        const NameList& findNames,
        bool closeHandle,
        bool terminateProc) {

    BOOL isWow64 = FALSE;
    if (IsWow64Process(GetCurrentProcess(), &isWow64) && isWow64)
        std::cerr << "Warning: 32-bit build on 64-bit Windows, use the x64 build for reliable results\n";

    if (!EnableDebugPrivilege() && verbose)
        std::cerr << "Debug privilege not enabled (run from admin shell to see all processes)\n";

    // Never freed - an abandoned (hung) name worker may still reference it.
    if (g_deviceMap == nullptr)
        g_deviceMap = new DeviceMap();

    Matcher matcher(findNames);
    Finder finder(findPids, findNames, closeHandle, terminateProc);
    const Pid_t selfPid = GetCurrentProcessId();

    // Report processes whose exe name matches a pattern.
    if (!matcher.empty()) {
        for (const auto& proc : finder.procNames) {
            if (finder.WantPid(proc.first) && proc.first != selfPid && matcher.Match(proc.second)) {
                std::cout << WideToUtf8(proc.second) << ", " << proc.first << std::endl;
                matchCnt++;
            }
        }
    }

    HANDLE probe = OpenProbeFile();
    auto handles = GetHandles();
    int fileTypeIndex = FindFileTypeIndex(handles, probe);
    if (probe != INVALID_HANDLE_VALUE)
        CloseHandle(probe);
    totalHandleCnt = (unsigned int)handles.size();

    if (verbose) {
        if (fileTypeIndex >= 0)
            std::cerr << "File object type index=" << fileTypeIndex << "\n";
        else
            std::cerr << "File object type index unknown, checking all handle types\n";
    }

    DWORD openProcAccess = PROCESS_DUP_HANDLE;
    std::map<Pid_t, HANDLE> procHandles;   // NULL = failed to open
    NameResolver resolver;

    bool showProgress = GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_CHAR;
    size_t idx = 0;

    for (const auto& handle : handles) {
        if (showProgress && (++idx % 4096) == 0)
            std::cerr << (idx * 100 / handles.size()) << "% \r";

        Pid_t thisPid = (Pid_t)handle.UniqueProcessId;
        if (thisPid == selfPid || !finder.WantPid(thisPid))
            continue;
        if (fileTypeIndex >= 0 && handle.ObjectTypeIndex != fileTypeIndex)
            continue;

        HANDLE processHandle;
        auto procIt = procHandles.find(thisPid);
        if (procIt != procHandles.end()) {
            processHandle = procIt->second;
        } else {
            processHandle = OpenProcess(openProcAccess, FALSE, thisPid);
            procHandles[thisPid] = processHandle;
            if (processHandle == NULL) {
                failedOpenProcCnt++;
                if (verbose) {
                    DWORD err = GetLastError();
                    std::cerr << "Failed to open process " << finder.ProcName(thisPid) << "(" << thisPid << ") "
                              << GetErrorMsg(err) << "\n";
                }
            } else {
                goodOpenProcCnt++;
            }
        }
        if (processHandle == NULL)
            continue;

        HANDLE dupHandle = NULL;
        if (!DuplicateHandle(processHandle, (HANDLE)handle.HandleValue, GetCurrentProcess(), &dupHandle, 0, FALSE, DUPLICATE_SAME_ACCESS))
            continue;

        // GetFileType does not block; pipes/consoles/non-file objects are skipped here.
        if (GetFileType(dupHandle) != FILE_TYPE_DISK) {
            CloseHandle(dupHandle);
            continue;
        }

        std::wstring path;
        if (!resolver.Resolve(dupHandle, path, NAME_QUERY_TIMEOUT_MS)) {
            hungHandleCnt++;   // dupHandle intentionally leaked, hung worker still owns it
            if (verbose)
                std::cerr << "Timeout querying handle 0x" << hex << handle.HandleValue << dec
                          << " in " << finder.ProcName(thisPid) << "(" << thisPid << ")\n";
            continue;
        }
        CloseHandle(dupHandle);

        if (path.empty())
            continue;
        fileHandleCnt++;

        if (!matcher.empty() && !matcher.Match(path))
            continue;

        std::string pathUtf8 = WideToUtf8(path);
        std::string procName = finder.ProcName(thisPid);
        std::cout << procName << ", " << thisPid;
        if (verbose) {
            std::cout << ", access=" << hex << handle.GrantedAccess << dec;
            std::cout << ", type=" << handle.ObjectTypeIndex;
            std::cout << ", hnd=" << hex << handle.HandleValue << dec;
        }
        std::cout << ", " << pathUtf8 << std::endl;
        matchCnt++;
        finder.handleMatches.push_back(std::make_pair(thisPid, ToLower(path)));

        if (finder.allowAction) {
            if (terminateProc)
                finder.Terminate(thisPid);
            else if (closeHandle)
                finder.CloseRemoteHandle(processHandle, thisPid, (HANDLE)handle.HandleValue, pathUtf8);
        }
    }
    if (showProgress)
        std::cerr << "     \r";

    for (auto& proc : procHandles) {
        if (proc.second != NULL)
            CloseHandle(proc.second);
    }

    if (!findNames.empty())
        RestartManagerScan(finder, findNames);

    return (int)matchCnt;
}
