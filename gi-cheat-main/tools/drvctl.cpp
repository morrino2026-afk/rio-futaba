#include <windows.h>
#include <winternl.h>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
NTSTATUS NTAPI NtLoadDriver(PUNICODE_STRING);
NTSTATUS NTAPI NtUnloadDriver(PUNICODE_STRING);
VOID NTAPI RtlInitUnicodeString(PUNICODE_STRING, PCWSTR);
}

static const wchar_t* kKey = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\GxKmd2";
static const wchar_t* kReg = L"SYSTEM\\CurrentControlSet\\Services\\GxKmd2";

static bool enable_priv() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, L"SeLoadDriverPrivilege",
                                    &tp.Privileges[0].Luid) &&
              AdjustTokenPrivileges(tok, FALSE, &tp, sizeof tp, nullptr, nullptr) &&
              GetLastError() == ERROR_SUCCESS;
    CloseHandle(tok);
    return ok;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("drvctl load <sys> | unload\n"); return 1; }
    if (!enable_priv()) std::printf("SeLoadDriverPrivilege not held\n");
    if (!std::strcmp(argv[1], "unload")) {
        UNICODE_STRING us;
        RtlInitUnicodeString(&us, kKey);
        NTSTATUS st = NtUnloadDriver(&us);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, kReg);
        std::printf("unload 0x%lX\n", (unsigned long)st);
        return NT_SUCCESS(st) ? 0 : 1;
    }
    if (!std::strcmp(argv[1], "load") && argc > 2) {
        HKEY hk = nullptr;
        LONG ls = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kReg, 0, nullptr,
                                  REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                                  nullptr, &hk, nullptr);
        if (ls != ERROR_SUCCESS) { std::printf("reg failed %ld\n", ls); return 1; }
        char full[MAX_PATH]{};
        GetFullPathNameA(argv[2], sizeof full, full, nullptr);
        std::wstring image = L"\\??\\";
        for (char* p = full; *p; ++p) image += (wchar_t)*p;
        DWORD type = 1, start = 3, err = 0;
        RegSetValueExW(hk, L"ImagePath", 0, REG_EXPAND_SZ,
                       (const BYTE*)image.c_str(), (DWORD)((image.size()+1)*2));
        RegSetValueExW(hk, L"Type", 0, REG_DWORD, (const BYTE*)&type, sizeof type);
        RegSetValueExW(hk, L"Start", 0, REG_DWORD, (const BYTE*)&start, sizeof start);
        RegSetValueExW(hk, L"ErrorControl", 0, REG_DWORD, (const BYTE*)&err, sizeof err);
        RegCloseKey(hk);
        UNICODE_STRING us;
        RtlInitUnicodeString(&us, kKey);
        NTSTATUS st = NtLoadDriver(&us);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, kReg);
        std::printf("load 0x%lX\n", (unsigned long)st);
        return (NT_SUCCESS(st) || st == (NTSTATUS)0xC000010E) ? 0 : 1;
    }
    return 1;
}
