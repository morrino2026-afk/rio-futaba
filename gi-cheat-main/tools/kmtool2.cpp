#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <algorithm>
#include "C:/Project/gi-cheat-main/include/proto.h"

static HANDLE dev = INVALID_HANDLE_VALUE;

static bool rd(DWORD pid, unsigned long long addr, void* buf, size_t len) {
    KM_REQ req{};
    req.pid = pid; req.addr = addr; req.size = len;
    DWORD ret = 0;
    return DeviceIoControl(dev, KM_IOCTL_READ, &req, sizeof req, buf, (DWORD)len, &ret, nullptr)
        && ret == len;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: kmtool2 <pid> [search <string> | read <hex>]\n"); return 1; }
    DWORD pid = (DWORD)std::strtoul(argv[1], nullptr, 10);
    dev = CreateFileW(KM_DOS_PATH, GENERIC_READ | GENERIC_WRITE, 0,
                      nullptr, OPEN_EXISTING, 0, nullptr);
    if (dev == INVALID_HANDLE_VALUE) { std::printf("device failed %lu\n", GetLastError()); return 1; }

    if (argc > 3 && std::strcmp(argv[2], "read") == 0) {
        unsigned long long a = strtoull(argv[3], nullptr, 16);
        unsigned char b[64]{};
        bool ok = rd(pid, a, b, sizeof b);
        std::printf("read 0x%llX ok=%d err=%lu: ", a, ok, ok ? 0 : GetLastError());
        for (int i = 0; i < 32; ++i) std::printf("%02X", b[i]);
        std::printf("\n");
        CloseHandle(dev);
        return 0;
    }

    const char* needle = (argc > 3 && std::strcmp(argv[2], "search") == 0)
                         ? argv[3] : nullptr;
    std::vector<KM_REGION> regs(8192);
    std::vector<unsigned char> chunk(2 * 1024 * 1024);
    unsigned long long cur = 0;
    int hits = 0;
    for (int batch = 0; batch < 600; ++batch) {
        KM_REQ q{}; q.pid = pid; q.addr = cur; q.size = (unsigned long long)regs.size();
        DWORD ret = 0;
        if (!DeviceIoControl(dev, KM_IOCTL_REGIONS, &q, sizeof q,
                             regs.data(), (DWORD)(regs.size() * sizeof(KM_REGION)),
                             &ret, nullptr) || ret < sizeof(KM_REGION)) break;
        DWORD cnt = (DWORD)(ret / sizeof(KM_REGION));
        for (DWORD i = 0; i < cnt; ++i) {
            const KM_REGION& r = regs[i];
            cur = r.base + r.size;
            if (r.protect & 0x81) continue;
            if (!needle && r.type != 0x1000000) continue;
            if (needle && r.type == 0) continue;
            for (unsigned long long o = 0; o < r.size; o += chunk.size()) {
                size_t want = (size_t)std::min<unsigned long long>(chunk.size(), r.size - o);
                if (!rd(pid, r.base + o, chunk.data(), want)) break;
                if (!needle) {
                    if (chunk[0] == 'M' && chunk[1] == 'Z') {
                        DWORD e = *(DWORD*)(chunk.data() + 0x3c);
                        if (e > 0x40 && e < 0x800 && e + 8 <= want &&
                            !memcmp(chunk.data() + e, "PE\0\0", 4)) {
                            unsigned short ns = *(unsigned short*)(chunk.data() + e + 6);
                            std::printf("PE 0x%llX nsec=%u type=0x%X\n", r.base + o, ns, r.type);
                        }
                    }
                    continue;
                }
                size_t nlen = std::strlen(needle);
                for (size_t k = 0; k + nlen <= want; ++k) {
                    if (!memcmp(chunk.data() + k, needle, nlen)) {
                        std::printf("HIT 0x%llX\n", r.base + o + k);
                        if (++hits > 40) { CloseHandle(dev); return 0; }
                    }
                }
            }
        }
    }
    std::printf("done hits=%d\n", hits);
    CloseHandle(dev);
    return 0;
}
