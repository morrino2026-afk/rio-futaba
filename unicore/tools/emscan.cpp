// emscan — find dictionary/list fields on EntityManager that actually hold
// world entities. Ring0 read only; prints candidates with entry counts.
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <initializer_list>

#define KM_DOS_PATH L"\\\\.\\GLOBALROOT\\Device\\GxKmd2"
#define KM_CTL(fn) (0x00220000u | ((uint32_t)(fn) << 2))
#define KM_IOCTL_READ    KM_CTL(0x801)
#define KM_IOCTL_MODULE  KM_CTL(0x803)

#pragma pack(push, 8)
typedef struct _KM_REQ { uint32_t pid, flags; uint64_t addr, size, aux0, aux1; char name[96]; } KM_REQ;
typedef struct _KM_MODULE { uint64_t base, size; } KM_MODULE;
#pragma pack(pop)

static HANDLE g_dev = INVALID_HANDLE_VALUE;

static bool rd(uint32_t pid, uint64_t addr, void* buf, uint32_t len) {
    if (!addr || !len) return false;
    KM_REQ req{};
    req.pid = pid; req.addr = addr; req.size = len;
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_READ, &req, sizeof req, buf, len, &ret, nullptr))
        return false;
    return ret == len;
}
static uint64_t rd64(uint32_t pid, uint64_t addr) { uint64_t v = 0; rd(pid, addr, &v, 8); return v; }
static uint32_t rd32(uint32_t pid, uint64_t addr) { uint32_t v = 0; rd(pid, addr, &v, 4); return v; }

static bool ptr_ok(uint64_t v) { return v > 0x10000000000ull && v < 0x800000000000ull; }

static uint32_t find_pid() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof pe;
    uint32_t pid = 0;
    for (BOOL ok = Process32FirstW(s, &pe); ok; ok = Process32NextW(s, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"GenshinImpact.exe") == 0) { pid = pe.th32ProcessID; break; }
    }
    CloseHandle(s);
    return pid;
}

int main(int argc, char** argv) {
    g_dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    if (g_dev == INVALID_HANDLE_VALUE) { printf("driver open failed %lu\n", GetLastError()); return 1; }
    uint32_t pid = find_pid();
    if (!pid) { printf("game not running\n"); return 1; }
    KM_MODULE mod{};
    KM_REQ req{}; req.pid = pid; strcpy_s(req.name, "GenshinImpact.exe");
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_MODULE, &req, sizeof req, &mod, sizeof mod, &ret, nullptr)) {
        printf("module failed\n"); return 1;
    }
    uint64_t statics = rd64(pid, mod.base + 0x586b480);
    uint64_t em = rd64(pid, statics + 0xa2e0);
    printf("pid=%u base=0x%llX statics=0x%llX em=0x%llX\n",
           pid, (unsigned long long)mod.base, (unsigned long long)statics,
           (unsigned long long)em);

    for (uint64_t off = 0; off <= 0x340; off += 8) {
        uint64_t p = rd64(pid, em + off);
        if (!ptr_ok(p)) continue;
        // Dictionary: +0x30 -> entries, entries+0x18 -> count.
        uint64_t e = rd64(pid, p + 0x30);
        if (ptr_ok(e)) {
            uint32_t n = rd32(pid, e + 0x18);
            if (n >= 3 && n <= 200000) {
                printf("DICT em+0x%03llX p=0x%llX entries=0x%llX count=%u\n",
                       (unsigned long long)off, (unsigned long long)p,
                       (unsigned long long)e, n);
                if (n >= 4 && n <= 2000 && e >= 0x70000000000ull && e < 0x70100000000ull) {
                    for (uint32_t i = 0; i < 3 && i < n; ++i) {
                        uint64_t val = rd64(pid, e + 0x20 + (uint64_t)i * 0x18 + 0x10);
                        uint32_t key = rd32(pid, e + 0x20 + (uint64_t)i * 0x18 + 0x8);
                        uint32_t t = rd32(pid, val + 0x490);
                        uint64_t tr = rd64(pid, val + 0x100);
                        float x = 0, y = 0, z = 0;
                        rd(pid, val + 0x4d0, &x, 4);
                        rd(pid, val + 0x4d4, &y, 4);
                        rd(pid, val + 0x4d8, &z, 4);
                        printf("    [%u] key=%u val=0x%llX type=%u tr=0x%llX pos=(%.1f %.1f %.1f)\n",
                               i, key, (unsigned long long)val, t, (unsigned long long)tr, x, y, z);
                    }
                }
            }
        }
        // List: p+0x18 low word is count.
        uint64_t cw = rd64(pid, p + 0x18);
        uint32_t n2 = (uint32_t)cw;
        if (n2 >= 3 && n2 <= 200000) {
            printf("LIST em+0x%03llX p=0x%llX count=%u items=0x%llX\n",
                   (unsigned long long)off, (unsigned long long)p, n2,
                   (unsigned long long)rd64(pid, p + 0x10));
        }
    }
    if (argc > 1 && strcmp(argv[1], "near") == 0) {
        float cx = 0, cy = 0, cz = 0;
        rd(pid, em + 0x2d4, &cx, 4);
        rd(pid, em + 0x2d8, &cy, 4);
        rd(pid, em + 0x2dc, &cz, 4);
        uint64_t camEnt = rd64(pid, em + 0x118);
        printf("CAM pos=(%.1f %.1f %.1f) ent=0x%llX\n",
               cx, cy, cz, (unsigned long long)camEnt);
        for (uint64_t o : {0x354ull, 0x4d0ull, 0x3c8ull, 0x3d8ull, 0x508ull}) {
            float a = 0, b = 0, c = 0;
            rd(pid, camEnt + o, &a, 4);
            rd(pid, camEnt + o + 4, &b, 4);
            rd(pid, camEnt + o + 8, &c, 4);
            printf("  camEnt+0x%03llX = (%.3f %.3f %.3f)\n",
                   (unsigned long long)o, a, b, c);
        }
        uint64_t dict = rd64(pid, em + 0x130);
        uint64_t arr = dict ? rd64(pid, dict + 0x30) : 0;
        uint32_t n = arr ? rd32(pid, arr + 0x18) : 0;
        for (uint32_t i = 0; i < n && i < 200000; ++i) {
            uint64_t e = arr + 0x20 + (uint64_t)i * 0x18;
            uint64_t val = rd64(pid, e + 0x10);
            if (!ptr_ok(val)) continue;
            uint32_t t = rd32(pid, val + 0x490);
            if (t != 1 && t != 2 && t != 17 && t != 19 && t != 22 && t != 26) continue;
            float x = 0, y = 0, z = 0;
            rd(pid, val + 0x4d0, &x, 4);
            rd(pid, val + 0x4d4, &y, 4);
            rd(pid, val + 0x4d8, &z, 4);
            float d = (x-cx)*(x-cx) + (y-cy)*(y-cy) + (z-cz)*(z-cz);
            if (d > 300.f * 300.f) continue;
            float x3 = 0, y3 = 0, z3 = 0;
            rd(pid, val + 0x354, &x3, 4);
            rd(pid, val + 0x358, &y3, 4);
            rd(pid, val + 0x35c, &z3, 4);
            float x5 = 0, y5 = 0, z5 = 0;
            rd(pid, val + 0x508, &x5, 4);
            rd(pid, val + 0x50c, &y5, 4);
            rd(pid, val + 0x510, &z5, 4);
            uint64_t tr = rd64(pid, val + 0x100);
            uint64_t native = tr ? rd64(pid, tr + 0x10) : 0;
            uint64_t hdr0 = native ? rd64(pid, native + 0x48) : 0;
            uint32_t idx = native ? rd32(pid, native + 0x50) : 0;
            uint64_t data = hdr0 ? rd64(pid, hdr0 + 8) : 0;
            float lx = 0, ly = 0, lz = 0;
            if (data) {
                rd(pid, data + (uint64_t)idx * 0x30, &lx, 4);
                rd(pid, data + (uint64_t)idx * 0x30 + 4, &ly, 4);
                rd(pid, data + (uint64_t)idx * 0x30 + 8, &lz, 4);
            }
            printf("type=%2u val=0x%llX d=%.1f pos4D0=(%.1f %.1f %.1f) "
                   "pos354=(%.1f %.1f %.1f) pos508=(%.3f %.3f %.3f) "
                   "local=(%.3f %.3f %.3f)\n",
                   t, (unsigned long long)val, sqrtf(d), x, y, z,
                   x3, y3, z3, x5, y5, z5, lx, ly, lz);
        }
    }
    CloseHandle(g_dev);
    return 0;
}
