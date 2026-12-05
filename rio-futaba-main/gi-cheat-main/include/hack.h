// hack.h — the whole client surface in one header.
// Split across TUs by concern: drv (ring0 link), access (target I/O),
// il2cpp (metadata), game (layout/entity/features), overlay, config, main.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <array>
#include <unordered_map>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>
#include <algorithm>

#include "proto.h"

// ── numeric aliases ──────────────────────────────────────────────────────────
using u8   = uint8_t;
using u16  = uint16_t;
using u32  = uint32_t;
using u64  = uint64_t;
using i32  = int32_t;
using i64  = int64_t;
using f32  = float;
using f64  = double;
using uptr = uintptr_t;

struct Vec2 { f32 x, y; };
struct Vec3 {
    f32 x, y, z;
    f32 len2() const { return x*x + y*y + z*z; }
    f32 dist(const Vec3& o) const {
        f32 dx = x-o.x, dy = y-o.y, dz = z-o.z;
        return sqrtf(dx*dx + dy*dy + dz*dz);
    }
    Vec3 operator-(const Vec3& o) const { return {x-o.x, y-o.y, z-o.z}; }
    Vec3 operator+(const Vec3& o) const { return {x+o.x, y+o.y, z+o.z}; }
    Vec3 operator*(f32 s)         const { return {x*s, y*s, z*s}; }
};
struct Mat4 { f32 m[4][4]; };

// ── logging ──────────────────────────────────────────────────────────────────
namespace Log {
    void init(const char* path);
    void info(const char* fmt, ...);
    void warn(const char* fmt, ...);
    void err (const char* fmt, ...);
}

constexpr const char* TARGET_EXE = "GenshinImpact.exe";
constexpr const char* TARGET_DLL = "GameAssembly.dll";

// ── ring-0 client ────────────────────────────────────────────────────────────
namespace Drv {
    bool  Open();            // open the device, no load attempt
    void  Close();
    bool  Ready();
    bool  Ping(KM_PING* out);

    bool  Read (u32 pid, uptr addr, void* buf, size_t len);
    bool  Write(u32 pid, uptr addr, const void* buf, size_t len);

    bool  Module(u32 pid, const char* name, uptr* base, uptr* size);
    int   Regions(u32 pid, uptr start, int max, KM_REGION* out);

    bool  EnsureLoaded();    // open, or install + NtLoadDriver + open
    bool  Unload();          // NtUnloadDriver + delete service key
    bool  Loaded();
    bool  Elevated();
}

// ── layout ───────────────────────────────────────────────────────────────────
struct Layout {
    uptr emPtrRva     = 0;
    uptr camPtrRva    = 0;
    uptr playerPtrRva = 0;

    u32 emEntityList  = 0;
    u32 emEntityCount = 0;

    u32 eType         = 0;
    u32 eActive       = 0;
    u32 ePosition     = 0;
    u32 eName         = 0;
    u32 eHealth       = 0;
    u32 eMaxHealth    = 0;
    u32 eTransform    = 0;

    u32 tLocalPosition = 0;
    u32 tLocalRotation = 0;

    u32 camViewMatrix = 0;
    u32 camPosition   = 0;

    u32 pSpeed        = 0;
    u32 pGravity      = 0;
    u32 pDamageBonus  = 0;

    u32 sLength       = 0x10;
    u32 sChars        = 0x14;

    i32 kindPlayer  = 0;
    i32 kindMonster = 1;
    i32 kindChest   = 2;
    i32 kindOre     = 3;
    i32 kindOculi   = 4;
    i32 kindFruit   = 5;

    bool absStatics = false;   // the three *PtrRva fields are absolute object addresses
    bool flatList   = false;   // emPtrRva IS the list base

    uptr gaBase = 0;
    uptr gaSize = 0;

    bool NeedsResolve() const {
        return !ePosition || !eType || !eName || !camViewMatrix ||
               !camPtrRva || !pSpeed || !pGravity || !pDamageBonus;
    }
    bool CanEntityWalk() const {
        if (!emPtrRva) return false;
        if (flatList) return emEntityCount != 0;
        return emEntityList && emEntityCount && eType && ePosition;
    }
    bool CanCamera()  const { return camPtrRva && camViewMatrix; }
    bool CanPlayer()  const { return playerPtrRva != 0; }
    bool CanSpeed()   const { return CanPlayer() && pSpeed; }
    bool CanNoclip()  const { return CanPlayer() && pGravity; }
    bool CanDamage()  const { return CanPlayer() && pDamageBonus; }
    bool CanFly()     const { return CanPlayer() && ePosition && CanCamera(); }
};
extern Layout g_layout;
bool LayoutLoad(const char* path, Layout& out);
bool LayoutSave(const char* path, const Layout& l);
void LayoutCheck(const Layout& l);

// ── target access ────────────────────────────────────────────────────────────
namespace Access {
    bool  Open();                 // find the pid that owns GameAssembly.dll
    void  Close();
    bool  IsAttached();
    DWORD Pid();
    bool  UsingDriver();

    bool  ReadBuf(uptr addr, void* buf, size_t len);
    bool  WriteBuf(uptr addr, const void* buf, size_t len);

    template <typename T> bool Read(uptr addr, T* out) {
        return addr && out && ReadBuf(addr, out, sizeof(T));
    }
    template <typename T> bool Write(uptr addr, const T& v) {
        return addr && WriteBuf(addr, &v, sizeof(T));
    }
    inline bool ReadU32(uptr a, u32* v)  { return Read(a, v); }
    inline bool ReadU64(uptr a, u64* v)  { return Read(a, v); }
    inline bool ReadF32(uptr a, f32* v)  { return Read(a, v); }
    inline bool ReadVec3(uptr a, Vec3* v){ return Read(a, v); }
    inline bool ReadPtr(uptr a, uptr* v) { return Read(a, v); }
    inline bool WriteF32(uptr a, f32 v)  { return Write(a, v); }
    inline bool WriteVec3(uptr a, Vec3 v){ return Write(a, v); }

    bool  Module(const char* dll, uptr* base, uptr* size);
    int   Regions(uptr start, int max, KM_REGION* out);

    bool  ReadIl2cppString(uptr addr, std::string& out);
    void  SetStringOffsets(u32 length_off, u32 chars_off);
}

// ── il2cpp metadata ──────────────────────────────────────────────────────────
namespace IL2CPP {
    struct FieldInfo {
        std::string name;
        u32         offset   = 0xFFFFFFFF;
        u32         type_idx = 0;
    };
    struct ClassInfo {
        std::string            full_name;
        uptr                   klass_ptr = 0;
        std::vector<FieldInfo> fields;
    };

    bool Init();
    void Reset();
    bool Ready();
    uptr ImageBase();
    uptr ImageSize();

    const ClassInfo* FindClass(const std::string& name);
    u32  FieldOffset(const std::string& cls, const std::string& field);
    void DumpToFile(const char* path);

    uptr ResolveSingleton(uptr rva, uptr ga_base);
    void AutoResolveLayout(uptr ga_base, uptr ga_size, Layout& lay);
}

// ── entities ─────────────────────────────────────────────────────────────────
enum class EntityKind : i32 {
    Unknown = -1, Player = 0, Monster = 1, Chest = 2, Ore = 3, Oculi = 4, Fruit = 5,
};

struct Entity {
    uptr       addr   = 0;
    EntityKind kind   = EntityKind::Unknown;
    bool       active = false;
    Vec3       pos    = {};
    std::string name;
    f32        hp     = 0.f;
    f32        hp_max = 0.f;
    Vec2       screen = {};
    bool       on_screen = false;
};

namespace Entities {
    int  Refresh(std::vector<Entity>& out, uptr ga_base);
    bool WorldToScreen(const Vec3& world, const Mat4& view_proj, int sw, int sh, Vec2& out);
    Mat4 ReadViewMatrix(uptr ga_base);
}

// ── features ─────────────────────────────────────────────────────────────────
struct FeatureState {
    bool esp_enabled  = false;
    bool esp_monster  = true;
    bool esp_chest    = true;
    bool esp_ore      = false;
    bool esp_oculi    = true;
    bool esp_fruit    = false;
    bool esp_player   = false;
    f32  esp_max_dist = 200.f;
    bool hl_chest  = false;
    bool hl_oculi  = false;

    bool loot_enabled  = false;
    bool loot_chest    = true;
    bool loot_ore      = true;
    bool loot_oculi    = false;
    bool loot_fruit    = false;
    f32  loot_radius   = 25.f;
    int  loot_delay_ms = 150;

    bool attack_enabled = false;
    f32  attack_radius  = 12.f;

    bool speed_on   = false;
    f32  speed_mul  = 2.f;
    f32  speed_base = 0.f;

    bool fly_on    = false;
    f32  fly_speed = 12.f;

    bool noclip_on    = false;
    f32  gravity_base = 0.f;

    bool damage_on   = false;
    f32  damage_mul  = 2.f;
    f32  damage_base = 0.f;

    bool tele_to_nearest   = false;
    bool tele_to_crosshair = false;

    bool vacuum_on     = false;
    f32  vacuum_radius = 15.f;
};
extern FeatureState g_feat;

namespace Features {
    void Tick(std::vector<Entity>& entities, uptr ga_base, int sw, int sh);
    void RestoreAll(uptr ga_base);
}

// ── config ───────────────────────────────────────────────────────────────────
bool ConfigLoad(const char* path);
bool ConfigSave(const char* path);

// ── overlay ──────────────────────────────────────────────────────────────────
namespace Overlay {
    bool Init(HINSTANCE hInst);
    void Shutdown();
    bool Frame(std::vector<Entity>& entities, int sw, int sh);
    bool Alive();
    void SetInitDone(std::atomic<bool>* flag);
}

// ── paths / process helpers ──────────────────────────────────────────────────
std::wstring ExeDir();
std::wstring ExePath();
bool FileExists(const std::wstring& p);
