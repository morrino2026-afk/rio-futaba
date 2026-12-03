// Injects a DLL using a full-access handle granted by kmem.sys.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include "C:/Project/gi-cheat-main/include/proto.h"

static std::wstring utf8_to_wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring out;
    if (n <= 0) return out;
    out.resize((size_t)n);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    out.resize((size_t)n - 1);
    return out;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: inject_grant <pid> <dll>\n"); return 1; }
    DWORD pid = (DWORD)std::strtoul(argv[1], nullptr, 10);
    const char* dll = argv[2];

    HANDLE dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE, 0,
                             nullptr, OPEN_EXISTING, 0, nullptr);
    if (dev == INVALID_HANDLE_VALUE) { std::printf("device failed %lu\n", GetLastError()); return 1; }

    KM_REQ req{};
    req.pid = pid;
    HANDLE proc = nullptr;
    DWORD ret = 0;
    if (!DeviceIoControl(dev, KM_IOCTL_HANDLE, &req, sizeof req,
                         &proc, sizeof proc, &ret, nullptr) || !proc) {
        std::printf("grant failed %lu\n", GetLastError());
        CloseHandle(dev);
        return 1;
    }
    std::printf("granted handle 0x%p\n", proc);

    wchar_t full[MAX_PATH]{};
    GetFullPathNameW(utf8_to_wide(dll).c_str(), MAX_PATH, full, nullptr);
    size_t len = (std::wcslen(full) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc, nullptr, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { std::printf("alloc failed %lu\n", GetLastError()); return 1; }
    if (!WriteProcessMemory(proc, remote, full, len, nullptr)) {
        std::printf("write failed %lu\n", GetLastError());
        return 1;
    }
    FARPROC load = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HANDLE th = CreateRemoteThread(proc, nullptr, 0,
                                   reinterpret_cast<LPTHREAD_START_ROUTINE>(load),
                                   remote, 0, nullptr);
    if (!th) { std::printf("thread failed %lu\n", GetLastError()); return 1; }
    WaitForSingleObject(th, 10000);
    DWORD code = 0;
    GetExitCodeThread(th, &code);
    std::printf("module base 0x%llX\n", (unsigned long long)code);
    CloseHandle(th);
    CloseHandle(proc);
    CloseHandle(dev);
    return code ? 0 : 1;
}
