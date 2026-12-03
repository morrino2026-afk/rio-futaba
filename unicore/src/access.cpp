// access.cpp — target selection and byte transfer through kmem.sys.
#include "unicore.h"

namespace {
    DWORD g_pid = 0;
    bool  g_driver = false;

    DWORD find_pid() {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{ sizeof pe };
        DWORD pid = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"GenshinImpact.exe") == 0) {
                    pid = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return pid;
    }
}

bool Access::Ready() { return g_driver && g_pid != 0 && Drv::Ready(); }
DWORD Access::Pid() { return g_pid; }

bool Access::Open() {
    DWORD pid = find_pid();
    if (!pid) {
        // Keep the driver flag but drop the stale PID so the scan loop retries.
        if (g_pid) Log::warn("access: target exited");
        g_pid = 0;
        g_driver = Drv::Ready();
        return false;
    }
    if (pid != g_pid) Log::info("access: pid %lu -> %lu", g_pid, pid);
    g_pid = pid;
    g_driver = Drv::Ready();
    if (!g_driver) Log::warn("access: kmem.sys not ready");
    return g_driver;
}

void Access::Close() {
    g_pid = 0;
    g_driver = false;
}

bool Access::ReadBuf(uptr addr, void* buf, size_t len) {
    if (!g_driver || !addr || !buf || !len) return false;
    return Drv::Read(g_pid, addr, buf, len);
}

bool Access::WriteBuf(uptr addr, const void* buf, size_t len) {
    if (!g_driver || !addr || !buf || !len) return false;
    return Drv::Write(g_pid, addr, buf, len);
}

bool Access::Module(const char* name, uptr* base, uptr* size) {
    if (!g_driver || !name) return false;
    return Drv::Module(g_pid, name, base, size);
}

bool Access::ReadString(uptr addr, std::string& out, size_t max) {
    out.clear();
    if (!addr || !max) return false;
    char buf[128]{};
    if (max > sizeof buf - 1) max = sizeof buf - 1;
    if (!ReadBuf(addr, buf, max)) return false;
    buf[max] = 0;
    out.assign(buf);
    return true;
}
