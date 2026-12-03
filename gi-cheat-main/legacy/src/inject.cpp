#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <string>

static DWORD FindPid(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe{ sizeof pe };
    DWORD pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_wcsicmp(pe.szExeFile, name)) {
            HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
            if (h) {
                wchar_t path[MAX_PATH]{};
                DWORD n = MAX_PATH;
                if (QueryFullProcessImageNameW(h, 0, path, &n) && wcsstr(path, L"HoYoPlay")) {
                    pid = pe.th32ProcessID;
                    CloseHandle(h);
                    break;
                }
                CloseHandle(h);
            }
        }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

int main() {
    DWORD pid = FindPid(L"GenshinImpact.exe");
    if (!pid) { printf("game not running\n"); return 1; }
    wchar_t dll[MAX_PATH]{};
    GetModuleFileNameW(nullptr, dll, MAX_PATH);
    wchar_t* s = wcsrchr(dll, L'\\');
    if (s) wcscpy_s(s + 1, MAX_PATH - (s + 1 - dll), L"hack.dll");
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!proc) { printf("open failed %lu\n", GetLastError()); return 2; }
    size_t len = (wcslen(dll) + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(proc, nullptr, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) { printf("alloc failed\n"); CloseHandle(proc); return 3; }
    if (!WriteProcessMemory(proc, mem, dll, len, nullptr)) {
        printf("write failed\n"); VirtualFreeEx(proc, mem, 0, MEM_RELEASE); CloseHandle(proc); return 4;
    }
    auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(proc, nullptr, 0, load, mem, 0, nullptr);
    if (!th) { printf("inject failed %lu\n", GetLastError()); VirtualFreeEx(proc, mem, 0, MEM_RELEASE); CloseHandle(proc); return 5; }
    WaitForSingleObject(th, 5000);
    DWORD code = 0; GetExitCodeThread(th, &code);
    printf("injected module=0x%llX\n", (unsigned long long)code);
    CloseHandle(th); VirtualFreeEx(proc, mem, 0, MEM_RELEASE); CloseHandle(proc);
    return code ? 0 : 6;
}
