// protect.cpp — terminal-controlled HoYoKProtect shutdown.
// User mode owns the whole sequence: disable the driver service, unload the
// loaded image, kill the user-mode helpers, then hold the services disabled so
// the game cannot reload the AC while we are attached. Restore puts the saved
// Start values back for the next normal launch.
#include "unicore.h"
#include <winsvc.h>
#include <winternl.h>
#include <cwctype>
#include <sstream>

extern "C" {
NTSTATUS NTAPI NtUnloadDriver(PUNICODE_STRING DriverServiceName);
VOID NTAPI RtlInitUnicodeString(PUNICODE_STRING Dst, PCWSTR Src);
}

// MinGW's winternl.h omits the module-list structure; declare the ABI layout
// used by NtQuerySystemInformation(SystemModuleInformation).
struct KM_MODULE_ENTRY {
    HANDLE Section;
    PVOID  MappedBase;
    PVOID  ImageBase;
    ULONG  ImageSize;
    ULONG  Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT OffsetToFileName;
    UCHAR  FullPathName[256];
};
struct KM_MODULE_LIST {
    ULONG NumberOfModules;
    KM_MODULE_ENTRY Modules[1];
};

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

namespace {
    constexpr ULONG   kSystemModuleInformation = 11;
    constexpr NTSTATUS kInfoLengthMismatch = (NTSTATUS)0xC0000004L;

    struct AcTarget {
        const wchar_t* service;
        const char*    image;   // leaf of ImagePath, ANSI from the kernel list
    };

    // HoYoProtect is the service the game creates for HoYoKProtect.sys. The
    // older mhyprot* names are kept because launchers still ship both.
    const AcTarget kTargets[] = {
        { L"HoYoProtect",  "HoYoKProtect.sys" },
        { L"HoYoKProtect", "HoYoKProtect.sys" },
        { L"mhyprot2",     "mhyprot2.sys"     },
        { L"mhyprot3",     "mhyprot3.sys"     },
    };

    std::atomic<bool> g_disabled{ false };
    u64 g_lastTick = 0;

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    std::wstring lower_w(const wchar_t* s) {
        std::wstring r(s ? s : L"");
        for (wchar_t& c : r) c = (wchar_t)towlower(c);
        return r;
    }

    std::string narrow(const std::wstring& s) {
        return std::string(s.begin(), s.end());
    }

    bool ac_process_name(const wchar_t* exe) {
        std::wstring n = lower_w(exe);
        return n.find(L"hoyokprotect") != std::wstring::npos ||
               n.find(L"hoyoprotect")  != std::wstring::npos ||
               n.find(L"mhyprot")      != std::wstring::npos;
    }

    bool enable_se_load_driver() {
        HANDLE tok = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(),
                              TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
            return false;
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        bool ok = LookupPrivilegeValueW(nullptr, L"SeLoadDriverPrivilege",
                                        &tp.Privileges[0].Luid) &&
                  AdjustTokenPrivileges(tok, FALSE, &tp, sizeof tp,
                                        nullptr, nullptr) &&
                  GetLastError() == ERROR_SUCCESS;
        CloseHandle(tok);
        return ok;
    }

    struct SvcInfo {
        bool found = false;
        DWORD start = 3;
        std::wstring image;
    };

    std::wstring service_reg_path(const wchar_t* name) {
        return std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + name;
    }

    SvcInfo query_service(const wchar_t* name) {
        SvcInfo r{};
        SC_HANDLE mgr = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (mgr) {
            SC_HANDLE svc = OpenServiceW(mgr, name, SERVICE_QUERY_CONFIG);
            if (svc) {
                DWORD need = 0;
                QueryServiceConfigW(svc, nullptr, 0, &need);
                if (need) {
                    std::vector<u8> raw(need);
                    auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(raw.data());
                    if (QueryServiceConfigW(svc, cfg, need, &need)) {
                        r.found = true;
                        r.start = cfg->dwStartType;
                        r.image = cfg->lpBinaryPathName ? cfg->lpBinaryPathName : L"";
                    }
                }
                CloseServiceHandle(svc);
            }
            CloseServiceHandle(mgr);
        }
        if (!r.found) {
            HKEY hk = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, service_reg_path(name).c_str(),
                              0, KEY_READ, &hk) == ERROR_SUCCESS) {
                DWORD type = 0, start = 3, sz = sizeof start;
                if (RegQueryValueExW(hk, L"Start", nullptr, &type,
                                     reinterpret_cast<BYTE*>(&start), &sz) == ERROR_SUCCESS) {
                    r.found = true;
                    r.start = start;
                }
                wchar_t img[512]{};
                DWORD isz = sizeof img, itype = 0;
                if (RegQueryValueExW(hk, L"ImagePath", nullptr, &itype,
                                     reinterpret_cast<BYTE*>(img), &isz) == ERROR_SUCCESS)
                    r.image = img;
                RegCloseKey(hk);
            }
        }
        return r;
    }

    bool set_service_start(const wchar_t* name, DWORD start) {
        SC_HANDLE mgr = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        bool ok = false;
        if (mgr) {
            SC_HANDLE svc = OpenServiceW(mgr, name, SERVICE_CHANGE_CONFIG);
            if (svc) {
                ok = ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, start,
                                          SERVICE_NO_CHANGE, nullptr, nullptr,
                                          nullptr, nullptr, nullptr, nullptr,
                                          nullptr) != FALSE;
                CloseServiceHandle(svc);
            }
            CloseServiceHandle(mgr);
        }
        if (!ok) {
            HKEY hk = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, service_reg_path(name).c_str(),
                              0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
                ok = RegSetValueExW(hk, L"Start", 0, REG_DWORD,
                                    reinterpret_cast<const BYTE*>(&start),
                                    sizeof start) == ERROR_SUCCESS;
                RegCloseKey(hk);
            }
        }
        return ok;
    }

    bool stop_service(const wchar_t* name) {
        SC_HANDLE mgr = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (!mgr) return false;
        SC_HANDLE svc = OpenServiceW(mgr, name, SERVICE_STOP);
        bool ok = false;
        if (svc) {
            SERVICE_STATUS st{};
            ok = ControlService(svc, SERVICE_CONTROL_STOP, &st) != FALSE;
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(mgr);
        return ok;
    }

    NTSTATUS unload_driver(const wchar_t* name) {
        std::wstring reg = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\" +
                           std::wstring(name);
        UNICODE_STRING us{};
        RtlInitUnicodeString(&us, reg.c_str());
        return NtUnloadDriver(&us);
    }

    // SystemModuleInformation gives the kernel image list without trusting a
    // user-mode driver list the AC may have edited.
    bool module_loaded(const char* image) {
        ULONG need = 0;
        auto cls = static_cast<SYSTEM_INFORMATION_CLASS>(kSystemModuleInformation);
        NTSTATUS st = NtQuerySystemInformation(cls, nullptr, 0, &need);
        if (st != kInfoLengthMismatch || need < sizeof(void*)) return false;
        std::vector<u8> buf(need + 4096);
        st = NtQuerySystemInformation(cls, buf.data(), (ULONG)buf.size(), &need);
        if (!NT_SUCCESS(st)) return false;
        auto* mods = reinterpret_cast<KM_MODULE_LIST*>(buf.data());
        for (ULONG i = 0; i < mods->NumberOfModules; ++i) {
            const auto& m = mods->Modules[i];
            if (m.OffsetToFileName >= sizeof m.FullPathName) continue;
            const char* leaf = reinterpret_cast<const char*>(m.FullPathName) +
                               m.OffsetToFileName;
            if (_stricmp(leaf, image) == 0) return true;
        }
        return false;
    }

    int kill_helpers(bool quiet) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof pe;
        int killed = 0;
        for (BOOL ok = Process32FirstW(snap, &pe); ok;
             ok = Process32NextW(snap, &pe)) {
            if (!ac_process_name(pe.szExeFile)) continue;
            if (pe.th32ProcessID == GetCurrentProcessId()) continue;
            if (pe.th32ProcessID == Access::Pid()) continue;
            HANDLE ph = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
            if (!ph) continue;
            if (TerminateProcess(ph, 0)) {
                ++killed;
                if (!quiet)
                    Log::info("protect: killed %ls pid=%lu",
                              pe.szExeFile, pe.th32ProcessID);
            }
            CloseHandle(ph);
        }
        CloseHandle(snap);
        return killed;
    }

    std::wstring backup_path() { return ExeDir() + L"\\protect-backup.ini"; }

    bool write_backup(const std::string& text) {
        HANDLE f = CreateFileW(backup_path().c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD wrote = 0;
        bool ok = WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr) != FALSE;
        CloseHandle(f);
        return ok && wrote == text.size();
    }

    std::string read_backup() {
        HANDLE f = CreateFileW(backup_path().c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return "";
        std::string out;
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(f, buf, sizeof buf, &got, nullptr) && got)
            out.append(buf, got);
        CloseHandle(f);
        return out;
    }
}

std::string Protect::Status() {
    std::ostringstream os;
    int found = 0;
    for (const auto& t : kTargets) {
        SvcInfo s = query_service(t.service);
        if (!s.found) continue;
        ++found;
        os << "  " << narrow(t.service)
           << "  start=" << s.start
           << (s.start == 4 ? " (disabled)" : " (active)")
           << (module_loaded(t.image) ? "  loaded" : "  not-loaded")
           << "  image=" << narrow(s.image) << "\n";
    }
    if (!found) os << "  no HoYoProtect service on this machine\n";
    os << "  watchdog=" << (g_disabled.load() ? "on" : "off") << "\n";
    return os.str();
}

bool Protect::Disable(std::string* out) {
    std::ostringstream os;
    if (!Drv::Elevated()) {
        os << "not elevated — run futaba.exe as admin";
        if (out) *out = os.str();
        return false;
    }
    enable_se_load_driver();

    int changed = 0, unloaded = 0, seen = 0;
    std::string backup;
    for (const auto& t : kTargets) {
        SvcInfo s = query_service(t.service);
        if (!s.found) continue;
        ++seen;
        backup += narrow(t.service) + "=" + std::to_string(s.start) + "\n";
        if (s.start != 4 && set_service_start(t.service, 4)) ++changed;
        if (stop_service(t.service)) Log::info("protect: %ls stopped", t.service);
        if (module_loaded(t.image)) {
            NTSTATUS st = unload_driver(t.service);
            if (NT_SUCCESS(st)) {
                ++unloaded;
                Log::info("protect: %ls unloaded", t.service);
            } else {
                Log::warn("protect: unload %ls failed 0x%08lX",
                          t.service, (unsigned long)st);
            }
        }
    }
    int killed = kill_helpers(false);
    if (seen && !write_backup(backup))
        Log::warn("protect: backup write failed — Restore will use defaults");

    g_disabled = true;
    g_lastTick = now_ms();
    os << "HoYoProtect off — " << seen << " service(s), " << changed
       << " disabled, " << unloaded << " driver(s) unloaded, "
       << killed << " helper(s) killed. watchdog on.";
    Log::info("protect: disabled (%d services, %d unloaded)", seen, unloaded);
    if (out) *out = os.str();
    return seen > 0;
}

bool Protect::Restore(std::string* out) {
    std::ostringstream os;
    std::string backup = read_backup();
    std::istringstream in(backup);
    std::string line;
    int restored = 0;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string name = line.substr(0, eq);
        DWORD start = 3;
        try { start = (DWORD)std::stoul(line.substr(eq + 1)); }
        catch (...) { start = 3; }
        std::wstring wname(name.begin(), name.end());
        if (set_service_start(wname.c_str(), start)) ++restored;
    }
    if (!restored) {
        for (const auto& t : kTargets) {
            if (query_service(t.service).found) {
                if (set_service_start(t.service, 3)) ++restored;
            }
        }
    }
    g_disabled = false;
    os << "HoYoProtect on — " << restored
       << " service(s) back to their saved Start value. watchdog off. "
          "Takes effect on next game launch.";
    Log::info("protect: restored %d service(s)", restored);
    if (out) *out = os.str();
    return restored > 0;
}

void Protect::Tick() {
    if (!g_disabled.load()) return;
    u64 now = now_ms();
    if (now - g_lastTick < 1000) return;
    g_lastTick = now;

    for (const auto& t : kTargets) {
        SvcInfo s = query_service(t.service);
        if (!s.found) continue;
        if (s.start != 4) set_service_start(t.service, 4);
        if (module_loaded(t.image)) {
            NTSTATUS st = unload_driver(t.service);
            if (NT_SUCCESS(st))
                Log::info("protect: watchdog re-unloaded %ls", t.service);
        }
    }
    int killed = kill_helpers(true);
    if (killed) Log::info("protect: watchdog killed %d helper(s)", killed);
}

bool Protect::Disabled() { return g_disabled.load(); }
