#pragma once

#include <windows.h>
#include <tlhelp32.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "offsets.hpp"

namespace esp {

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct Mat4 {
    float m[16]{};
};

class Process {
public:
    explicit Process(DWORD pid)
        : handle_(OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid)) {}

    ~Process() {
        if (handle_) CloseHandle(handle_);
    }

    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    bool ok() const { return handle_ != nullptr; }

    bool read(uintptr_t addr, void* dst, size_t len) const {
        if (!addr || !dst || len == 0) return false;
        SIZE_T got = 0;
        if (!ReadProcessMemory(handle_, reinterpret_cast<LPCVOID>(addr), dst, len, &got)) return false;
        return got == len;
    }

    template <typename T>
    bool read(uintptr_t addr, T& out) const {
        return read(addr, &out, sizeof(T));
    }

    // Runtime discovery, never a hard-coded base.
    uintptr_t module_base(const std::string& name) const {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                               GetProcessId(handle_));
        if (snap == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        uintptr_t base = 0;
        if (Module32FirstW(snap, &me)) {
            do {
                std::wstring wide(me.szModule);
                std::string narrow(wide.begin(), wide.end());
                if (_stricmp(narrow.c_str(), name.c_str()) == 0) {
                    base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return base;
    }

private:
    HANDLE handle_;
};

inline uintptr_t walk_chain(const Process& p, uintptr_t base,
                            const std::vector<uintptr_t>& chain) {
    uintptr_t cur = base;
    for (uintptr_t off : chain) {
        uintptr_t next = 0;
        if (!p.read(cur + off, next) || next == 0) return 0;   // fail closed
        cur = next;
    }
    return cur;
}

// IL2CPP System.String: +0x10 int32 length, +0x14 UTF-16 data.
inline std::string read_il2cpp_string(const Process& p, uintptr_t addr) {
    int32_t len = 0;
    if (!p.read(addr + 0x10, len) || len <= 0 || len > 512) return {};
    std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, 0);
    if (!p.read(addr + 0x14, buf.data(), static_cast<size_t>(len) * sizeof(wchar_t))) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, buf.data(), len, nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf.data(), len, out.data(), need, nullptr, nullptr);
    return out;
}

struct Entity {
    uintptr_t address = 0;
    Vec3 position;
    std::string name;
    float distance = 0.f;
};

inline bool collect_entities(const Process& p, const Offsets& o, uintptr_t module_base,
                             const Vec3& local_pos, std::vector<Entity>& out) {
    out.clear();
    uintptr_t holder = walk_chain(p, module_base, o.list_chain);
    if (!holder) return false;

    int32_t count = 0;
    uintptr_t array = 0;
    if (!p.read(holder + o.count_offset, count)) return false;
    if (!p.read(holder + o.array_offset, array)) return false;
    if (count <= 0 || !array) return false;
    // Bounded traversal: a corrupted count can never turn into a hang.
    if (static_cast<uintptr_t>(count) > o.max_entities)
        count = static_cast<int32_t>(o.max_entities);

    out.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        uintptr_t ent = 0;
        if (!p.read(array + static_cast<uintptr_t>(i) * o.stride, ent) || ent == 0) continue;

        if (o.valid_offset) {
            uint8_t alive = 0;
            if (!p.read(ent + o.valid_offset, alive) || alive == 0) continue;
        }

        Vec3 pos{};
        bool got_pos = false;
        if (o.pos_chain.empty()) {
            got_pos = p.read(ent, pos);
        } else {
            uintptr_t node = ent;
            bool ok = true;
            for (size_t k = 0; k + 1 < o.pos_chain.size(); ++k) {
                uintptr_t next = 0;
                if (!p.read(node + o.pos_chain[k], next) || next == 0) { ok = false; break; }
                node = next;
            }
            if (ok) got_pos = p.read(node + o.pos_chain.back(), pos);
        }
        if (!got_pos) continue;
        if (pos.x == 0.f && pos.y == 0.f && pos.z == 0.f) continue;

        Entity e;
        e.address = ent;
        e.position = pos;
        if (o.name_offset) e.name = read_il2cpp_string(p, ent + o.name_offset);

        const float dx = pos.x - local_pos.x;
        const float dy = pos.y - local_pos.y;
        const float dz = pos.z - local_pos.z;
        e.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        out.push_back(std::move(e));
    }
    return true;
}

inline bool read_view_matrix(const Process& p, const Offsets& o,
                             uintptr_t base, Mat4& out) {
    uintptr_t holder = walk_chain(p, base, o.view_chain);
    if (!holder) return false;
    return p.read(holder, out);   // keeps previous matrix on a failed read
}

// Unity Matrix4x4 is column-major: m[col * 4 + row].
inline bool world_to_screen(const Mat4& vp, const Vec3& world, float& sx, float& sy,
                            int width, int height) {
    const float* m = vp.m;
    const float x = world.x, y = world.y, z = world.z;
    const float cx = m[0] * x + m[4] * y + m[8] * z + m[12];
    const float cy = m[1] * x + m[5] * y + m[9] * z + m[13];
    const float cw = m[3] * x + m[7] * y + m[11] * z + m[15];

    if (cw < 0.0001f) return false;   // behind camera / degenerate projection

    const float ndc_x = cx / cw;
    const float ndc_y = cy / cw;
    if (ndc_x < -1.2f || ndc_x > 1.2f || ndc_y < -1.2f || ndc_y > 1.2f) return false;

    sx = (ndc_x * 0.5f + 0.5f) * static_cast<float>(width);
    sy = (0.5f - ndc_y * 0.5f) * static_cast<float>(height);   // Unity origin bottom-left
    return true;
}

} // namespace esp
