// drv.cpp — ring-0 link: device open, IOCTL calls, NtLoadDriver install.
#include "unicore.h"
#include <winternl.h>
#include <cstdarg>

extern "C" {
NTSTATUS NTAPI NtLoadDriver(PUNICODE_STRING DriverServiceName);
NTSTATUS NTAPI NtUnloadDriver(PUNICODE_STRING DriverServiceName);
VOID     NTAPI RtlInitUnicodeString(PUNICODE_STRING, PCWSTR);
}

#ifndef NT_SUCCESS
#define NT_SUCCESS(x) (((NTSTATUS)(x)) >= 0)
#endif

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
    std::wstring p(buf, n);
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(0, s);
}

namespace {
    HANDLE g_dev = INVALID_HANDLE_VALUE;
    const wchar_t* kSvcKey  = L"SYSTEM\\CurrentControlSet\\Services\\GxKmd2";
    const wchar_t* kSvcPath = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\GxKmd2";

    bool enable_privilege(const wchar_t* name) {
        HANDLE tok = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(),
                              TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
            return false;
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        bool ok = LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid) &&
                  AdjustTokenPrivileges(tok, FALSE, &tp, sizeof tp, nullptr, nullptr) &&
                  GetLastError() == ERROR_SUCCESS;
        CloseHandle(tok);
        return ok;
    }
}

bool Drv::Elevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION el{};
    DWORD got = 0;
    bool ok = GetTokenInformation(tok, TokenElevation, &el, sizeof el, &got) &&
              el.TokenIsElevated != 0;
    CloseHandle(tok);
    return ok;
}

bool Drv::Open() {
    if (g_dev != INVALID_HANDLE_VALUE) return true;
    g_dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE,
                        0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (g_dev == INVALID_HANDLE_VALUE) return false;
    KM_PING p{};
    if (!Ping(&p) || p.magic != KM_PING_MAGIC) {
        CloseHandle(g_dev);
        g_dev = INVALID_HANDLE_VALUE;
        return false;
    }
    return true;
}

void Drv::Close() {
    if (g_dev != INVALID_HANDLE_VALUE) {
        CloseHandle(g_dev);
        g_dev = INVALID_HANDLE_VALUE;
    }
}

bool Drv::Ready() { return g_dev != INVALID_HANDLE_VALUE; }

bool Drv::Ping(KM_PING* out) {
    if (g_dev == INVALID_HANDLE_VALUE || !out) return false;
    KM_REQ req{};
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_PING, &req, sizeof req,
                         out, sizeof *out, &ret, nullptr))
        return false;
    return ret == sizeof *out;
}

bool Drv::Read(u32 pid, uptr addr, void* buf, size_t len) {
    if (g_dev == INVALID_HANDLE_VALUE || !buf || !len || len > KM_MAX_TRANSFER)
        return false;
    KM_REQ req{};
    req.pid  = pid;
    req.addr = addr;
    req.size = len;
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_READ, &req, sizeof req,
                         buf, (DWORD)len, &ret, nullptr))
        return false;
    return ret == len;
}

bool Drv::Write(u32 pid, uptr addr, const void* buf, size_t len) {
    if (g_dev == INVALID_HANDLE_VALUE || !buf || !len || len > KM_MAX_TRANSFER)
        return false;
    std::vector<u8> in(sizeof(KM_REQ) + len);
    auto* req = reinterpret_cast<KM_REQ*>(in.data());
    req->pid  = pid;
    req->addr = addr;
    req->size = len;
    memcpy(in.data() + sizeof(KM_REQ), buf, len);

    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_WRITE, in.data(), (DWORD)in.size(),
                         nullptr, 0, &ret, nullptr))
        return false;
    return ret == len;
}

bool Drv::Module(u32 pid, const char* name, uptr* base, uptr* size) {
    if (g_dev == INVALID_HANDLE_VALUE || !name) return false;
    if (base) *base = 0;
    if (size) *size = 0;

    KM_REQ req{};
    req.pid = pid;
    strncpy_s(req.name, sizeof req.name, name, _TRUNCATE);

    KM_MODULE m{};
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_MODULE, &req, sizeof req,
                         &m, sizeof m, &ret, nullptr))
        return false;
    if (ret != sizeof m || !m.base) return false;
    if (base) *base = (uptr)m.base;
    if (size) *size = (uptr)m.size;
    return true;
}

bool Drv::EnsureLoaded() {
    if (Open()) return true;
    if (!Elevated()) {
        Log::warn("drv: not elevated — cannot install the driver");
        return false;
    }
    if (!enable_privilege(L"SeLoadDriverPrivilege")) {
        Log::warn("drv: SeLoadDriverPrivilege not granted");
        return false;
    }

    std::wstring sys = ExeDir() + L"\\driver\\kmem.sys";
    DWORD attr = GetFileAttributesW(sys.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        Log::err("drv: %ls missing", sys.c_str());
        return false;
    }

    HKEY hk = nullptr;
    LSTATUS ls = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSvcKey, 0, nullptr,
                                 REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                                 nullptr, &hk, nullptr);
    if (ls != ERROR_SUCCESS) {
        Log::err("drv: RegCreateKeyEx failed %ld", (long)ls);
        return false;
    }

    std::wstring image = L"\\??\\" + sys;
    DWORD type = 1, start = 3, err = 0;
    RegSetValueExW(hk, L"ImagePath", 0, REG_EXPAND_SZ,
                   reinterpret_cast<const BYTE*>(image.c_str()),
                   (DWORD)((image.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(hk, L"Type", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&type), sizeof type);
    RegSetValueExW(hk, L"Start", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&start), sizeof start);
    RegSetValueExW(hk, L"ErrorControl", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&err), sizeof err);
    RegCloseKey(hk);

    UNICODE_STRING us;
    RtlInitUnicodeString(&us, kSvcPath);
    NTSTATUS st = NtLoadDriver(&us);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, kSvcKey);

    constexpr NTSTATUS kAlreadyLoaded = (NTSTATUS)0xC000010EL;
    if (!NT_SUCCESS(st) && st != kAlreadyLoaded) {
        Log::err("drv: NtLoadDriver 0x%08lX", (unsigned long)st);
        return false;
    }
    if (!Open()) {
        Log::err("drv: loaded but device open failed (%lu)", GetLastError());
        return false;
    }
    Log::info("drv: kmem.sys online");
    return true;
}
