// kscan — ring0 memory pattern scanner / dumper for the live client.
// Usage:
//   kscan <ascii-pattern> [max-hits]
//   kscan --dump <hex-addr> <len>
//   kscan --refs <hex-addr> [max-hits]      find 8-byte pointers to addr
//   kscan --refs-range <hex-start> <hex-len> <hex-addr> [max-hits]
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <vector>

#define KM_DOS_PATH L"\\\\.\\GLOBALROOT\\Device\\GxKmd2"
#define KM_CTL(fn) (0x00220000u | ((uint32_t)(fn) << 2))
#define KM_IOCTL_READ    KM_CTL(0x801)
#define KM_IOCTL_REGIONS KM_CTL(0x804)
#define KM_IOCTL_PROBE   KM_CTL(0x807)
#define KM_REGION_IMAGE  0x1000000u
#define KM_REGION_MAPPED 0x40000u
#define KM_REGION_PRIVATE 0x20000u

#pragma pack(push, 8)
typedef struct _KM_REQ {
    uint32_t pid; uint32_t flags; uint64_t addr; uint64_t size;
    uint64_t aux0; uint64_t aux1; char name[96];
} KM_REQ;
typedef struct _KM_REGION {
    uint64_t base; uint64_t size; uint32_t protect; uint32_t type;
} KM_REGION;
typedef struct _KM_PROBE {
    uint64_t cr3, cr3_user, pml4e, pml4e2, pml4e3, pdpte, pde, pte, pa, span;
    uint32_t stage, status, src1, src2;
} KM_PROBE;
#pragma pack(pop)

static HANDLE g_dev = INVALID_HANDLE_VALUE;

static bool dev_open() {
    g_dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    return g_dev != INVALID_HANDLE_VALUE;
}

static bool km_read(uint32_t pid, uint64_t addr, void* buf, uint32_t len) {
    KM_REQ req{};
    req.pid = pid; req.addr = addr; req.size = len;
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_READ, &req, sizeof req, buf, len, &ret, nullptr))
        return false;
    return ret == len;
}

static int km_regions(uint32_t pid, uint64_t start, int max, KM_REGION* out) {
    KM_REQ req{};
    req.pid = pid; req.addr = start; req.size = (uint64_t)max;
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_REGIONS, &req, sizeof req,
                         out, (DWORD)(max * sizeof(KM_REGION)), &ret, nullptr))
        return 0;
    return (int)(ret / sizeof(KM_REGION));
}

static uint32_t find_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{ sizeof pe };
    uint32_t pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"GenshinImpact.exe") == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static void hexdump(uint64_t va, const uint8_t* p, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 16) {
        printf("  %016llX  ", (unsigned long long)(va + i));
        for (uint32_t j = 0; j < 16 && i + j < n; ++j) printf("%02X ", p[i + j]);
        printf(" ");
        for (uint32_t j = 0; j < 16 && i + j < n; ++j) {
            uint8_t v = p[i + j];
            putchar(v >= 32 && v < 127 ? (char)v : '.');
        }
        putchar('\n');
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("usage: kscan <pattern> [hits] | --dump <addr> <len> | --refs <addr> [hits] | "
               "--refs-range <start> <len> <addr> [hits]\n");
        return 1;
    }
    const uint32_t pid = find_pid();
    if (!pid) { printf("GenshinImpact.exe not running\n"); return 1; }
    if (!dev_open()) { printf("GxKmd2 device not open (err %lu)\n", GetLastError()); return 1; }

    const bool dump = strcmp(argv[1], "--dump") == 0;
    const bool refs = strcmp(argv[1], "--refs") == 0;
    const bool refs_range = strcmp(argv[1], "--refs-range") == 0;
    const bool region = strcmp(argv[1], "--region") == 0;
    const bool probe = strcmp(argv[1], "--probe") == 0;

    if (probe) {
        printf("pid %u\n", pid);
        for (int a = 2; a < argc; ++a) {
            uint64_t addr = _strtoui64(argv[a], nullptr, 0);
            KM_REQ req{};
            req.pid = pid; req.addr = addr;
            KM_PROBE p{};
            DWORD ret = 0;
            if (!DeviceIoControl(g_dev, KM_IOCTL_PROBE, &req, sizeof req,
                                 &p, sizeof p, &ret, nullptr)) {
                printf("va 0x%llX probe failed err=%lu ret=%lu\n",
                       (unsigned long long)addr, GetLastError(), ret);
                continue;
            }
            printf("va 0x%llX -> stage %u status 0x%08X pa 0x%llX span 0x%llX\n",
                   (unsigned long long)addr, p.stage, p.status,
                   (unsigned long long)p.pa, (unsigned long long)p.span);
            printf("   cr3 0x%llX user 0x%llX pml4e 0x%llX pdpte 0x%llX pde 0x%llX pte 0x%llX\n",
                   (unsigned long long)p.cr3, (unsigned long long)p.cr3_user,
                   (unsigned long long)p.pml4e,
                   (unsigned long long)p.pdpte, (unsigned long long)p.pde,
                   (unsigned long long)p.pte);
            printf("   reread 0x%llX / 0x%llX via %u/%u\n",
                   (unsigned long long)p.pml4e2, (unsigned long long)p.pml4e3,
                   p.src1, p.src2);
        }
        return 0;
    }

    if (region) {
        uint64_t addr = _strtoui64(argv[2], nullptr, 0);
        KM_REGION rs[8]{};
        int n = km_regions(pid, addr, 8, rs);
        printf("regions from 0x%llX: %d\n", (unsigned long long)addr, n);
        for (int i = 0; i < n; ++i)
            printf("  0x%llX + 0x%llX protect=0x%X type=0x%X\n",
                   (unsigned long long)rs[i].base, (unsigned long long)rs[i].size,
                   rs[i].protect, rs[i].type);
        return 0;
    }

    if (strcmp(argv[1], "--images") == 0) {
        std::vector<KM_REGION> rs(4096);
        uint64_t cursor = 0;
        for (;;) {
            int n = km_regions(pid, cursor, (int)rs.size(), rs.data());
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) {
                const KM_REGION& r = rs[i];
                cursor = r.base + r.size;
                if ((r.type & KM_REGION_IMAGE) && r.size >= 0x100000)
                    printf("0x%llX + 0x%llX protect=0x%X\n",
                           (unsigned long long)r.base, (unsigned long long)r.size, r.protect);
            }
            if (n < (int)rs.size()) break;
        }
        return 0;
    }

    if (dump) {
        if (argc < 4) return 1;
        uint64_t addr = _strtoui64(argv[2], nullptr, 0);
        uint32_t len = (uint32_t)strtoul(argv[3], nullptr, 0);
        std::vector<uint8_t> buf(len);
        if (!km_read(pid, addr, buf.data(), len)) { printf("read failed\n"); return 2; }
        hexdump(addr, buf.data(), len);
        return 0;
    }

    const bool find_refs = refs || refs_range;
    const bool exact = !find_refs && strcmp(argv[1], "--str") == 0;
    uint64_t target = 0;
    uint64_t range_start = 0, range_end = ~0ull;
    char pattern[256]{};
    uint32_t plen = 0;
    int pat_arg = exact ? 2 : 1;
    if (refs_range) {
        if (argc < 5) return 1;
        range_start = _strtoui64(argv[2], nullptr, 0);
        const uint64_t range_len = _strtoui64(argv[3], nullptr, 0);
        range_end = range_start + range_len;
        target = _strtoui64(argv[4], nullptr, 0);
    } else if (find_refs) {
        target = _strtoui64(argv[2], nullptr, 0);
    } else {
        if (argc <= pat_arg) return 1;
        strncpy_s(pattern, argv[pat_arg], _TRUNCATE);
        plen = (uint32_t)strlen(pattern);
        if (!plen) return 1;
    }
    const int max_arg = refs_range ? 5 : (find_refs ? 3 : pat_arg + 1);
    const int max_hits = argc > max_arg ? atoi(argv[max_arg]) : 32;

    printf("pid %u, %s\n", pid, find_refs ? "refs" : "pattern");
    const size_t chunk = 4u * 1024 * 1024;
    const uint32_t extra = find_refs ? 8 : plen + 8;
    std::vector<uint8_t> buf(chunk + 4096);
    std::vector<KM_REGION> regions(4096);
    uint64_t cursor = find_refs ? range_start : 0;
    int hits = 0;
    uint64_t committed = 0, read_ok = 0;
    uint64_t skipped_pages = 0;

    // Scan `starts` bytes of a buffer, allowing a pattern/pointer to run into the
    // trailing `n - starts` overlap bytes. Returns true once max_hits is reached.
    auto scan_buf = [&](uint64_t va, const uint8_t* p, uint32_t n, uint32_t starts) -> bool {
        if (find_refs) {
            for (uint32_t k = 0; k + 8 <= n && k < starts; k += 8) {
                uint64_t v = 0;
                memcpy(&v, p + k, 8);
                if (v != target) continue;
                printf("ref 0x%llX\n", (unsigned long long)(va + k));
                if (++hits >= max_hits) return true;
            }
        } else {
            for (uint32_t k = 2; k < starts && k + plen + 1 <= n; ++k) {
                if (p[k] != (uint8_t)pattern[0]) continue;
                if (memcmp(p + k, pattern, plen) != 0) continue;
                if (exact) {
                    uint16_t len = 0;
                    memcpy(&len, p + k - 2, 2);
                    if (len != plen || p[k + plen] != 0) continue;
                }
                printf("hit 0x%llX\n", (unsigned long long)(va + k));
                const uint64_t start = (k > 32) ? (va + k - 32) : (va + k);
                hexdump(start, p + (k > 32 ? k - 32 : k), 96);
                if (++hits >= max_hits) return true;
            }
        }
        return false;
    };

    for (;;) {
        int n = km_regions(pid, cursor, (int)regions.size(), regions.data());
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) {
            const KM_REGION& r = regions[i];
            cursor = r.base + r.size;
            if (!(r.type & (KM_REGION_IMAGE | KM_REGION_PRIVATE | KM_REGION_MAPPED))) continue;
            if (r.protect & (PAGE_NOACCESS | PAGE_GUARD)) continue;
            if (r.size < 0x1000) continue;

            uint64_t rbase = r.base, rsize = r.size;
            if (find_refs) {
                const uint64_t lo = rbase > range_start ? rbase : range_start;
                const uint64_t hi = (rbase + rsize) < range_end ? (rbase + rsize) : range_end;
                if (lo >= hi) continue;
                rbase = lo;
                rsize = hi - lo;
            }
            committed += rsize;

            const uint64_t limit = rsize > (512ull << 20) ? (512ull << 20) : rsize;
            for (uint64_t off = 0; off < limit;) {
                const uint64_t va = rbase + off;
                const uint32_t room = (uint32_t)((limit - off) < chunk ? (limit - off) : chunk);
                uint32_t want = room + extra;
                if (want > chunk + 4096) want = (uint32_t)(chunk + 4096);
                if (km_read(pid, va, buf.data(), want)) {
                    read_ok += want;
                    if (scan_buf(va, buf.data(), want, room)) goto done;
                    off += room;
                    continue;
                }
                // The chunk spans at least one unreadable page. Fall back to page
                // granularity so the rest of the region is still scanned.
                const uint32_t page_room = (uint32_t)((limit - off) < 0x1000 ? (limit - off) : 0x1000);
                uint32_t pw = page_room + extra;
                if (pw > 0x1000 + 4096) pw = 0x1000 + 4096;
                if (km_read(pid, va, buf.data(), pw)) {
                    read_ok += pw;
                    if (scan_buf(va, buf.data(), pw, page_room)) goto done;
                } else if (pw > page_room && km_read(pid, va, buf.data(), page_room)) {
                    read_ok += page_room;
                    if (scan_buf(va, buf.data(), page_room, page_room)) goto done;
                } else {
                    ++skipped_pages;
                }
                off += page_room;
            }
        }
        if (n < (int)regions.size()) break;
    }
done:
    printf("scanned %llu MB committed, %llu MB read, %llu pages skipped, %d hits\n",
           (unsigned long long)(committed >> 20), (unsigned long long)(read_ok >> 20),
           (unsigned long long)skipped_pages, hits);
    return hits ? 0 : 2;
}
