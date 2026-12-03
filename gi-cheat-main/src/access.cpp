// access.cpp — target selection and every byte that crosses the boundary.
//
// Two backends, one interface:
//   ring0  — kmem.sys. No handle on the game exists anywhere, so the AC's
//            ObRegisterCallbacks handler has nothing to strip. This is the
//            path that works against HoYoKProtect.
//   user   — OpenProcess + RPM. Kept for development on a machine where the
//            driver is not loaded yet; the protected client will refuse it.
#include "hack.h"
#include <psapi.h>

namespace {
    HANDLE  g_proc   = nullptr;
    DWORD   g_pid    = 0;
    bool    g_driver = false;
    u32     s_slen   = 0x10;
    u32     s_schars = 0x14;

    std::vector<DWORD> find_pids(const char* name) {
        std::vector<DWORD> out;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return out;
        PROCESSENTRY32 pe{ sizeof pe };
        if (Process32First(snap, &pe)) {
            do {
                if (!_wcsicmp(pe.szExeFile, L"GenshinImpact.exe"))
                    out.push_back(pe.th32ProcessID);
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
        return out;
    }

    bool alive(HANDLE h) {
        DWORD code = 0;
        return h && GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    }
}

bool Access::UsingDriver() { return g_driver; }
DWORD Access::Pid() { return g_pid; }

bool Access::Open() {
    if (IsAttached()) return true;

    auto pids = find_pids(TARGET_EXE);
    if (pids.empty()) return false;

    // ── ring0 backend ─────────────────────────────────────────────────────
    if (Drv::Ready()) {
        uptr b = 0, s = 0;
        DWORD fallback = 0;
        for (DWORD pid : pids) {
            if (!fallback) fallback = pid;
            if (Drv::Module(pid, TARGET_DLL, &b, &s)) {
                g_pid = pid;
                g_driver = true;
                Log::info("access: pid %lu via kmem.sys  %s @ 0x%llX (%llu MB)",
                          (unsigned long)pid, TARGET_DLL,
                          (unsigned long long)b,
                          (unsigned long long)(s >> 20));
                return true;
            }
        }
        // Client still booting — the module appears a few seconds in. Holding
        // the pid now lets the caller poll Module() instead of re-attaching.
        g_pid = fallback;
        g_driver = true;
        Log::warn("access: pid %lu via kmem.sys — %s not mapped yet",
                  (unsigned long)fallback, TARGET_DLL);
        return true;
    }

    // ── user-mode fallback ────────────────────────────────────────────────
    Log::warn("access: kmem.sys unavailable, falling back to OpenProcess");
    for (DWORD pid : pids) {
        HANDLE h = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE |
                               PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
                               FALSE, pid);
        if (!h) {
            Log::warn("access: OpenProcess(%lu) denied (%lu)",
                      (unsigned long)pid, GetLastError());
            continue;
        }
        if (g_proc) CloseHandle(g_proc);
        g_proc = h;
        g_pid = pid;
        g_driver = false;
        Log::warn("access: pid %lu via user-mode handle", (unsigned long)pid);
        return true;
    }
    return false;
}

void Access::Close() {
    if (g_proc) { CloseHandle(g_proc); g_proc = nullptr; }
    g_pid = 0;
    g_driver = false;
}

bool Access::IsAttached() {
    if (g_driver) return g_pid != 0 && Drv::Ready();
    return alive(g_proc);
}

bool Access::ReadBuf(uptr addr, void* buf, size_t len) {
    if (!addr || !buf || !len) return false;
    if (g_driver) return Drv::Read(g_pid, addr, buf, len);
    if (!g_proc) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(addr), buf, len, &got)
           && got == len;
}

bool Access::WriteBuf(uptr addr, const void* buf, size_t len) {
    if (!addr || !buf || !len) return false;
    if (g_driver) return Drv::Write(g_pid, addr, buf, len);
    if (!g_proc) return false;
    SIZE_T put = 0;
    return WriteProcessMemory(g_proc, reinterpret_cast<LPVOID>(addr), buf, len, &put)
           && put == len;
}

bool Access::Module(const char* dll, uptr* base, uptr* size) {
    if (base) *base = 0;
    if (size) *size = 0;
    if (!dll || !g_pid) return false;

    if (g_driver) {
        uptr b = 0, s = 0;
        if (!Drv::Module(g_pid, dll, &b, &s) || !b) return false;
        if (base) *base = b;
        if (size) *size = s;
        return true;
    }

    // Fallback: toolhelp. HoYoKProtect blinds this API on the live client, so
    // this only works on an unprotected build.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                           g_pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32 me{ sizeof me };
    bool ok = false;
    if (Module32First(snap, &me)) {
        do {
            if (!_wcsicmp(me.szModule, L"GameAssembly.dll")) {
                if (base) *base = reinterpret_cast<uptr>(me.modBaseAddr);
                if (size) *size = me.modBaseSize;
                ok = true;
                break;
            }
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    return ok;
}

int Access::Regions(uptr start, int max, KM_REGION* out) {
    if (!out || max <= 0) return 0;

    if (g_driver) return Drv::Regions(g_pid, start, max, out);

    if (!g_proc) return 0;
    const uptr kStop = 0x00007FFFFFFEFFFFull;
    uptr addr = start ? start : 0x10000;
    int n = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    while (addr < kStop && n < max) {
        if (VirtualQueryEx(g_proc, reinterpret_cast<LPCVOID>(addr),
                           &mbi, sizeof mbi) != sizeof mbi)
            break;
        uptr base = reinterpret_cast<uptr>(mbi.BaseAddress);
        uptr size = mbi.RegionSize;
        if (!size) break;
        out[n].base    = base;
        out[n].size    = size;
        out[n].protect = mbi.Protect;
        out[n].type    = mbi.Type;
        ++n;
        uptr next = base + size;
        if (next <= addr) break;
        addr = next;
    }
    return n;
}

void Access::SetStringOffsets(u32 lo, u32 co) { s_slen = lo; s_schars = co; }

bool Access::ReadIl2cppString(uptr addr, std::string& out) {
    if (!addr) return false;
    i32 len = 0;
    if (!Read(addr + s_slen, &len) || len <= 0 || len > 512) return false;
    std::vector<u16> buf(static_cast<size_t>(len));
    if (!ReadBuf(addr + s_schars, buf.data(), static_cast<size_t>(len) * 2))
        return false;
    out.clear();
    out.reserve(static_cast<size_t>(len));
    for (u16 c : buf) out += (c < 0x80) ? static_cast<char>(c) : '?';
    return true;
}
