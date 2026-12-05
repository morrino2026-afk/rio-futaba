// ginspect — ring0 live inspector for the 7.2 client.
// Dumps the EntityManager, entity list, class names, and candidate offsets.
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <string>

#define KM_DOS_PATH L"\\\\.\\GLOBALROOT\\Device\\GxKmd2"
#define KM_CTL(fn) (0x00220000u | ((uint32_t)(fn) << 2))
#define KM_IOCTL_READ    KM_CTL(0x801)
#define KM_IOCTL_WRITE   KM_CTL(0x802)
#define KM_IOCTL_MODULE  KM_CTL(0x803)
#define KM_IOCTL_REGIONS KM_CTL(0x804)
#define KM_REGION_IMAGE  0x1000000u

#pragma pack(push, 8)
typedef struct _KM_REQ {
    uint32_t pid; uint32_t flags; uint64_t addr; uint64_t size;
    uint64_t aux0; uint64_t aux1; char name[96];
} KM_REQ;
typedef struct _KM_MODULE { uint64_t base, size; } KM_MODULE;
typedef struct _KM_REGION { uint64_t base, size; uint32_t protect, type; } KM_REGION;
#pragma pack(pop)

static HANDLE g_dev = INVALID_HANDLE_VALUE;

static bool dev_open() {
    g_dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    return g_dev != INVALID_HANDLE_VALUE;
}

static bool km_read(uint32_t pid, uint64_t addr, void* buf, uint32_t len) {
    if (!addr || !len) return false;
    KM_REQ req{};
    req.pid = pid; req.addr = addr; req.size = len;
    DWORD ret = 0;
    if (!DeviceIoControl(g_dev, KM_IOCTL_READ, &req, sizeof req, buf, len, &ret, nullptr))
        return false;
    return ret == len;
}

template <typename T>
static bool rd(uint32_t pid, uint64_t addr, T& out) {
    return km_read(pid, addr, &out, sizeof(T));
}

static uint64_t rd64(uint32_t pid, uint64_t addr) {
    uint64_t v = 0; rd(pid, addr, v); return v;
}
static uint32_t rd32(uint32_t pid, uint64_t addr) {
    uint32_t v = 0; rd(pid, addr, v); return v;
}
static float rdf(uint32_t pid, uint64_t addr) {
    float v = 0; rd(pid, addr, v); return v;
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

static bool km_module(uint32_t pid, const char* name, KM_MODULE& out) {
    KM_REQ req{};
    req.pid = pid;
    strncpy_s(req.name, name, _TRUNCATE);
    DWORD ret = 0;
    return DeviceIoControl(g_dev, KM_IOCTL_MODULE, &req, sizeof req,
                           &out, sizeof out, &ret, nullptr) && ret == sizeof out;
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

static std::string read_cstr(uint32_t pid, uint64_t addr, int maxlen = 128) {
    if (!addr) return {};
    char buf[256]{};
    if (maxlen > 255) maxlen = 255;
    if (!km_read(pid, addr, buf, maxlen)) return {};
    buf[maxlen] = 0;
    return std::string(buf);
}

struct Vec3 { float x, y, z; };
struct Quat { float x, y, z, w; };

static bool transform_local_pos(uint32_t pid, uint64_t transform, Vec3& out) {
    if (!transform) return false;
    uint64_t native = rd64(pid, transform + 0x10);
    if (!native) return false;
    uint8_t hdr[0x18]{};
    if (!km_read(pid, native + 0x48, hdr, sizeof hdr)) return false;
    uint64_t hierarchy = *reinterpret_cast<uint64_t*>(hdr);
    uint32_t index = *reinterpret_cast<uint32_t*>(hdr + 8);
    if (!hierarchy) return false;
    uint64_t data = rd64(pid, hierarchy + 8);
    if (!data) return false;
    return rd(pid, data + (uint64_t)index * 0x30, out);
}

static void print_vec3(uint32_t pid, uint64_t base, uint64_t off, const char* label) {
    Vec3 v{};
    if (rd(pid, base + off, v))
        printf("    %-10s +0x%03llX = (%9.3f, %9.3f, %9.3f)\n", label,
               (unsigned long long)off, v.x, v.y, v.z);
}

static void print_quat(uint32_t pid, uint64_t base, uint64_t off, const char* label) {
    Quat q{};
    if (rd(pid, base + off, q))
        printf("    %-10s +0x%03llX = (%7.3f, %7.3f, %7.3f, %7.3f)\n", label,
               (unsigned long long)off, q.x, q.y, q.z, q.w);
}

static void dump_obj(uint32_t pid, uint64_t addr, uint64_t len, const char* label) {
    if (!addr) { printf("  %s = null\n", label); return; }
    printf("  --- %s @ 0x%llX ---\n", label, (unsigned long long)addr);
    for (uint64_t off = 0; off < len; off += 8) {
        uint64_t v = rd64(pid, addr + off);
        printf("    +0x%03llX: 0x%016llX  %u\n", (unsigned long long)off,
               (unsigned long long)v, (unsigned long)v);
    }
}

static void print_floats(uint32_t pid, uint64_t base, uint64_t from, uint64_t to, const char* label) {
    printf("  --- %s floats ---\n", label);
    for (uint64_t off = from; off <= to; off += 4) {
        float v = rdf(pid, base + off);
        printf("    +0x%03llX: %12.5f\n", (unsigned long long)off, v);
    }
}

static void print_matrix(uint32_t pid, uint64_t addr) {
    float m[16]{};
    if (!km_read(pid, addr, m, sizeof m)) { printf("    matrix read failed\n"); return; }
    for (int r = 0; r < 4; ++r)
        printf("    [%7.3f %7.3f %7.3f %7.3f]\n",
               m[r * 4 + 0], m[r * 4 + 1], m[r * 4 + 2], m[r * 4 + 3]);
}

static uint64_t find_image_base(uint32_t pid) {
    std::vector<KM_REGION> rs(4096);
    uint64_t cursor = 0;
    uint64_t best = 0, best_size = 0;
    for (;;) {
        int n = km_regions(pid, cursor, (int)rs.size(), rs.data());
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) {
            const KM_REGION& r = rs[i];
            cursor = r.base + r.size;
            if (!(r.type & KM_REGION_IMAGE) || r.size < 0x100000) continue;
            uint16_t mz = 0;
            if (rd(pid, r.base, mz) && mz == 0x5A4D && r.size > best_size) {
                best = r.base; best_size = r.size;
            }
        }
        if (n < (int)rs.size()) break;
    }
    return best;
}

int main(int argc, char** argv) {
    const uint32_t pid = find_pid();
    if (!pid) { printf("GenshinImpact.exe not running\n"); return 1; }
    if (!dev_open()) { printf("GxKmd2 open failed: %lu\n", GetLastError()); return 1; }
    printf("pid %u\n", pid);

    KM_MODULE mod{};
    bool have_mod = km_module(pid, "GenshinImpact.exe", mod);
    if (have_mod) {
        printf("module ioctl: base 0x%llX size 0x%llX\n",
               (unsigned long long)mod.base, (unsigned long long)mod.size);
    } else {
        printf("module ioctl failed\n");
    }

    uint64_t base = 0;
    if (argc > 1 && argv[1][0] == '0') base = _strtoui64(argv[1], nullptr, 0);
    if (!base && have_mod) base = mod.base;
    if (!base) base = find_image_base(pid);
    printf("image base 0x%llX\n", (unsigned long long)base);
    if (!base) return 2;

    const uint64_t global_slot = base + 0x586b480;
    const uint64_t statics = rd64(pid, global_slot);
    printf("global slot 0x%llX -> 0x%llX\n",
           (unsigned long long)global_slot, (unsigned long long)statics);
    if (!statics) return 3;

    const uint64_t em = rd64(pid, statics + 0xa2e0);
    printf("EntityManager [statics+0xA2E0] = 0x%llX\n", (unsigned long long)em);

    Vec3 camPos{}, camEuler{};
    rd(pid, base + 0x5892c24, camPos);
    rd(pid, base + 0x58a0c38, camEuler);
    printf("camera pos   = (%9.3f, %9.3f, %9.3f)\n", camPos.x, camPos.y, camPos.z);
    printf("camera euler = (%9.3f, %9.3f, %9.3f)\n", camEuler.x, camEuler.y, camEuler.z);

    if (!em) { printf("EntityManager is null (not in world)\n"); return 0; }

    if (argc > 3 && strcmp(argv[3], "dump") == 0) {
        uint64_t l1 = rd64(pid, em + 0x10);
        uint64_t l2 = rd64(pid, em + 0x18);
        uint64_t l3 = rd64(pid, em + 0x20);
        uint64_t dict = rd64(pid, em + 0x28);
        dump_obj(pid, em, 0x300, "EntityManager");
        dump_obj(pid, l1, 0x40, "em+0x10");
        dump_obj(pid, l2, 0x40, "em+0x18");
        dump_obj(pid, l3, 0x40, "em+0x20");
        dump_obj(pid, dict, 0x40, "em+0x28");
        dump_obj(pid, rd64(pid, l1 + 0x10), 0x40, "em+0x10.items");
        dump_obj(pid, rd64(pid, l2 + 0x10), 0x40, "em+0x18.items");
        dump_obj(pid, rd64(pid, l3 + 0x10), 0x40, "em+0x20.items");
        dump_obj(pid, rd64(pid, dict + 0x20), 0x20, "dict.buckets");
        dump_obj(pid, rd64(pid, dict + 0x30), 0x60, "dict.entries");
        uint64_t camEnt = rd64(pid, em + 0x118);
        dump_obj(pid, camEnt, 0x40, "em+0x118");
        dump_obj(pid, camEnt + 0x4f8, 0x50, "cameraEntity+0x4F8");
        print_floats(pid, camEnt, 0x2c0, 0x330, "cameraEntity");
        print_floats(pid, camEnt, 0x500, 0x548, "cameraEntity tail");
        Vec3 ce0{}, ce1{}, ce2{};
        rd(pid, camEnt + 0x354, ce0);
        rd(pid, camEnt + 0x4d0, ce1);
        rd(pid, camEnt + 0x508, ce2);
        printf("  cameraEntity pos354=(%.3f, %.3f, %.3f) pos4D0=(%.3f, %.3f, %.3f) pos508=(%.3f, %.3f, %.3f)\n",
               ce0.x, ce0.y, ce0.z, ce1.x, ce1.y, ce1.z, ce2.x, ce2.y, ce2.z);
        uint64_t ucam = rd64(pid, camEnt + 0x508);
        printf("  unity camera managed=0x%llX native=0x%llX\n",
               (unsigned long long)ucam, (unsigned long long)rd64(pid, ucam + 0x10));
        dump_obj(pid, ucam, 0x40, "UnityEngine.Camera");
    }

    printf("em+0x268 localAvatarId = %llu (0x%llX)\n",
           (unsigned long long)rd64(pid, em + 0x268),
           (unsigned long long)rd64(pid, em + 0x268));
    printf("em+0x118 camera/ctrl   = 0x%llX\n", (unsigned long long)rd64(pid, em + 0x118));
    print_vec3(pid, em, 0x230, "vec");
    print_vec3(pid, em, 0x2d4, "vec");
    printf("  em+0x270 matrix:\n");
    print_matrix(pid, em + 0x270);

    uint64_t list = rd64(pid, em + 0x18);
    uint32_t count = list ? rd32(pid, list + 0x18) : 0;
    printf("entity list 0x%llX count %u\n", (unsigned long long)list, count);
    if (!list || count > 100000) count = 0;

    uint64_t items = list ? rd64(pid, list + 0x10) : 0;
    printf("entity items 0x%llX\n", (unsigned long long)items);

    std::vector<uint64_t> entities;
    if (items && count) {
        for (uint32_t i = 0; i < count && i < 200000; ++i) {
            uint64_t e = rd64(pid, items + 0x20 + (uint64_t)i * 8);
            if (e) entities.push_back(e);
        }
    }

    uint64_t dict = rd64(pid, em + 0x28);
    uint64_t entriesArr = dict ? rd64(pid, dict + 0x30) : 0;
    uint32_t dcount = entriesArr ? rd32(pid, entriesArr + 0x18) : 0;
    printf("entity dict 0x%llX entries array 0x%llX count %u\n",
           (unsigned long long)dict, (unsigned long long)entriesArr, dcount);
    if (entriesArr && dcount && dcount < 200000) {
        for (uint32_t i = 0; i < dcount; ++i) {
            uint64_t entry = entriesArr + 0x20 + (uint64_t)i * 0x18;
            int32_t hash = 0;
            rd(pid, entry, hash);
            if (hash < 0) continue;
            uint32_t key = rd32(pid, entry + 0x8);
            uint64_t val = rd64(pid, entry + 0x10);
            if (!val) continue;
            bool dup = false;
            for (uint64_t e : entities) if (e == val) { dup = true; break; }
            if (!dup) entities.push_back(val);
            if (i < 8)
                printf("  dict[%u] hash=%d key=%u val=0x%llX\n", i, hash, key,
                       (unsigned long long)val);
        }
    }
    printf("total unique entities %zu\n", entities.size());

    const int max_show = argc > 2 ? atoi(argv[2]) : 40;
    int shown = 0;
    for (size_t ei = 0; ei < entities.size() && shown < max_show; ++ei) {
        uint64_t e = entities[ei];
        uint32_t i = (uint32_t)ei;
        uint64_t klass = rd64(pid, e);
        std::string ns = read_cstr(pid, klass ? rd64(pid, klass + 0x18) : 0, 96);
        std::string nm = read_cstr(pid, klass ? rd64(pid, klass + 0x10) : 0, 96);
        printf("-- [%u] entity 0x%llX klass 0x%llX %s%s\n", i,
               (unsigned long long)e, (unsigned long long)klass,
               ns.empty() ? "" : (ns + ".").c_str(), nm.c_str());
        Vec3 p508{}; rd(pid, e + 0x508, p508);
        printf("    type=%u cfg=%u pos508=(%.3f, %.3f, %.3f)\n",
               rd32(pid, e + 0x490), rd32(pid, e + 0x48c), p508.x, p508.y, p508.z);
        printf("    ids: 344=%llu 34C=%llu 37C=%llu 3D4=%llu\n",
               (unsigned long long)rd64(pid, e + 0x344),
               (unsigned long long)rd64(pid, e + 0x34c),
               (unsigned long long)rd64(pid, e + 0x37c),
               (unsigned long long)rd64(pid, e + 0x3d4));
        uint64_t transform = rd64(pid, e + 0x100);
        Vec3 tpos{};
        bool haveT = transform_local_pos(pid, transform, tpos);
        printf("    transform=0x%llX localPos=(%.3f, %.3f, %.3f) %s\n",
               (unsigned long long)transform, tpos.x, tpos.y, tpos.z,
               haveT ? "" : "(unreadable)");
        printf("    go28=0x%llX goE8=0x%llX go120=0x%llX\n",
               (unsigned long long)rd64(pid, e + 0x28),
               (unsigned long long)rd64(pid, e + 0xe8),
               (unsigned long long)rd64(pid, e + 0x120));
        uint64_t visual = rd64(pid, e + 0x320);
        printf("    visual=0x%llX", (unsigned long long)visual);
        if (visual) {
            uint64_t vk = rd64(pid, visual);
            std::string vns = read_cstr(pid, vk ? rd64(pid, vk + 0x18) : 0, 96);
            std::string vnm = read_cstr(pid, vk ? rd64(pid, vk + 0x10) : 0, 96);
            printf(" class=%s%s", vns.empty() ? "" : (vns + ".").c_str(), vnm.c_str());
        }
        printf("\n");
        for (uint64_t off : {0x138ULL, 0x1a8ULL, 0x28ULL}) {
            uint64_t sp = rd64(pid, e + off);
            std::string s = read_cstr(pid, sp, 96);
            if (!s.empty()) printf("    str@0x%llX = \"%s\"\n", (unsigned long long)off, s.c_str());
        }
        printf("    floats 330..370:");
        for (uint64_t off = 0x330; off <= 0x370; off += 4)
            printf(" %.3f", rdf(pid, e + off));
        printf("\n    floats 500..530:");
        for (uint64_t off = 0x500; off <= 0x530; off += 4)
            printf(" %.3f", rdf(pid, e + off));
        printf("\n");
        print_vec3(pid, e, 0x354, "v354");
        print_vec3(pid, e, 0x3c8, "v3C8");
        print_vec3(pid, e, 0x3d8, "v3D8");
        print_vec3(pid, e, 0x3f0, "v3F0");
        print_vec3(pid, e, 0x400, "v400");
        print_vec3(pid, e, 0x40c, "v40C");
        print_vec3(pid, e, 0x45c, "v45C");
        print_vec3(pid, e, 0x49c, "v49C");
        print_vec3(pid, e, 0x4d0, "v4D0");
        print_quat(pid, e, 0x36c, "q36C");
        ++shown;
    }
    return 0;
}
