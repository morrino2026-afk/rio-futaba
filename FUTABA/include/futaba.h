// futaba.h — shared surface for the 7.2 client
#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <unordered_map>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <array>
#include <mutex>
#include <atomic>

// ==========================================
// BASIC TYPES
// ==========================================
using u8  = unsigned char;
using u16 = unsigned short;
using u32 = unsigned int;
using u64 = unsigned long long;
using i32 = int;
using uptr = unsigned long long;
using f32 = float;

struct Vec2 {
    float x, y;
};

struct Vec3 {
    float x, y, z;
    
    bool finite() const {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    float len2() const {
        return x*x + y*y + z*z;
    }
    float len() const {
        return std::sqrt(len2());
    }
    float dist(const Vec3& o) const {
        float dx = x - o.x, dy = y - o.y, dz = z - o.z;
        return std::sqrt(dx*dx + dy*dy + dz*dz);
    }
    Vec3 operator+(const Vec3& o) const { return {x+o.x, y+o.y, z+o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x-o.x, y-o.y, z-o.z}; }
    Vec3 operator*(float s) const { return {x*s, y*s, z*s}; }
};

struct Mat4 {
    float m[16];
};

// ==========================================
// TERMINAL & APP
// ==========================================
namespace Console {
    bool  Start();
    bool  Open();
    void  Shutdown();
    void  Toggle();
    bool  IsOpen();
}

namespace App {
    void Quit();
    bool Running();
}

// ==========================================
// ACCESS & DRIVER
// ==========================================
namespace Access {
    bool  Open();
    void  Close();
    bool  Ready();
    DWORD Pid();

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
    inline bool ReadPtr(uptr a, uptr* v) { return Read(a, v); }
    inline bool ReadVec3(uptr a, Vec3* v){ return Read(a, v); }
    inline bool WriteVec3(uptr a, Vec3 v){ return Write(a, v); }

    bool  Module(const char* name, uptr* base, uptr* size);
    bool  ReadString(uptr addr, std::string& out, size_t max = 96);
}

namespace Drv {
    bool EnsureLoaded();
}

namespace Log {
    void info(const char* fmt, ...);
    void warn(const char* fmt, ...);
}

std::wstring ExeDir();

// ==========================================
// OFFSETS (Giữ nguyên từ file gốc của mày)
// ==========================================
namespace Off {
    constexpr uptr kGlobalSlot   = 0x586b480;
    constexpr uptr kCameraPos    = 0x5892c24;
    constexpr uptr kCameraEuler  = 0x58a0c38;

    constexpr uptr kEntityManager   = 0xa2e0;
    constexpr uptr kLocalAvatarId   = 0x268;
    constexpr uptr kCameraEntity    = 0x118;
    constexpr uptr kEntityList      = 0x18;
    constexpr uptr kEntityDict      = 0x130;
    constexpr uptr kEntityDictAlt   = 0x28;
    constexpr uptr kViewProjection  = 0x270;
    constexpr uptr kCameraPosEM     = 0x2d4;

    constexpr uptr kTransform   = 0x100;
    constexpr uptr kConfigId    = 0x48c;
    constexpr uptr kEntityType  = 0x490;
    constexpr uptr kWorldPos    = 0x354;
    constexpr uptr kWorldPosAlt = 0x4d0;
    constexpr uptr kPosition    = 0x508;
    constexpr uptr kRotation    = 0x520;
}

enum EType : u32 {
    ET_None = 0, ET_Avatar = 1, ET_Monster = 2, ET_Bullet = 3,
    ET_AttackUnit = 4, ET_AOE = 5, ET_Camera = 6, ET_EnviroArea = 7,
    ET_Equip = 8, ET_MonsterEquip = 9, ET_Grass = 10, ET_Level = 11,
    ET_NPC = 12, ET_TransPointFirst = 13, ET_TransPointFirstGadget = 14,
    ET_TransPointSecond = 15, ET_TransPointSecondGadget = 16,
    ET_DropItem = 17, ET_Field = 18, ET_Gadget = 19, ET_Water = 20,
    ET_GatherPoint = 21, ET_GatherObject = 22, ET_AirflowField = 23,
    ET_SpeedupField = 24, ET_Gear = 25, ET_Chest = 26, ET_EnergyBall = 27,
    ET_ElemCrystal = 28, ET_Timeline = 29, ET_Worktop = 30, ET_Team = 31,
    ET_Platform = 32, ET_EnvAnimal = 34, ET_SealGadget = 35,
    ET_Tree = 36, ET_Bush = 37, ET_QuestGadget = 38, ET_Lightning = 39,
    ET_RewardPoint = 40, ET_RewardStatue = 41, ET_ViewPoint = 45,
    ET_RemoteAvatar = 46, ET_GeneralRewardPoint = 47, ET_PlayTeam = 48,
    ET_OfferingGadget = 49, ET_EyePoint = 50, ET_MiracleRing = 51,
    ET_Foundation = 52, ET_WidgetGadget = 53, ET_Vehicle = 54,
    ET_EchoShell = 56, ET_HomeGatherObject = 57, ET_Projector = 58,
    ET_Screen = 59, ET_FishPool = 61, ET_CustomGadget = 63,
    ET_ActivityInteractGadget = 65, ET_BlackMud = 66,
    ET_NightCrowGadget = 69, ET_Partner = 70,
};

struct Entity {
    uptr       addr = 0;
    u32        type = 0;
    u32        configId = 0;
    u32        runtimeId = 0;
    Vec3       pos{};
    f32        dist = 0;
    Vec2       screen{};
    bool       onScreen = false;
    bool       isLocal = false;
    bool       hasPos = false;
    std::string cls;
};

// ==========================================
// GAME STATE (Đã thêm Cache)
// ==========================================
struct GameState {
    uptr  moduleBase = 0;
    uptr  moduleSize = 0;
    uptr  statics = 0;
    uptr  em = 0;
    u32   localId = 0;
    uptr  localPlayer = 0;
    Vec3  cameraPos{};
    Vec3  cameraEuler{};
    Vec3  camForward{};
    Vec3  camUp{};
    Vec3  camRight{};
    Vec3  safePos{};
    bool  haveSafe = false;
    Mat4  viewProj{};
    bool  matrixValid = false;
    f32   fovY = 60.f;
    int   matrixLayout = 0;
    bool  colMajor = true;
    bool  inWorld = false;
    std::vector<Entity> entities;
    u64     lastRefreshMs = 0;
        
    // === CACHE CHO ESP ===
    struct CachedEntity {
        Entity ent;
        u64 lastSeenMs = 0;
    };
    std::unordered_map<uptr, CachedEntity> entityCache;
};
extern GameState g_game;

// ==========================================
// GAME NAMESPACE
// ==========================================
namespace Game {
    bool  Attach();
    void  Detach();
    void  Refresh(bool force = false);
    bool  W2S(const Vec3& world, Vec2& out, int sw, int sh);
    Vec3  LocalPos();
    bool  SetLocalPos(const Vec3& p);
    bool  TeleportTo(const Vec3& p);
    bool  MoveEntity(uptr addr, const Vec3& target);
    bool  NudgeLocal(uptr addr, const Vec3& delta);
    bool  KeepAlive();
    void  ClearTransformCache(uptr addr);
    void  NudgeStats(u64* ok, u64* fail);
    bool  FindNearest(u32 typeMask, f32 maxDist, Entity& out);
    void  Snapshot(std::vector<Entity>& out);
    void  DumpEntities(const char* path);
    uptr  ResolveTransform(uptr entity, Vec3* posOut = nullptr);
    bool  ReadTransformPos(uptr transform, Vec3& out, const Vec3* expected = nullptr);
    bool  WriteTransformPos(uptr transform, const Vec3& p);
}

// ==========================================
// FEATURE STATE & OVERLAY
// ==========================================
struct FeatureState {
    bool esp = true;
    bool esp_monster = true;
    bool esp_chest = true;
    bool esp_gadget = false;
    bool esp_oculi = true;
    bool esp_drop = false;
    bool esp_npc = false;
    bool esp_other = false;
    bool esp_flower = true;
    bool esp_animal = false;
    bool esp_statue = false;
    bool esp_view = false;
    bool esp_tree = false;
    bool esp_quest = false;
    bool esp_boxes = true;
    bool esp_labels = true;
    bool esp_lines = false;
    bool esp_local = true;
    bool esp_visible_only = false;
    f32  esp_max_dist = 200.f;
    f32  esp_text_scale = 1.0f;

    bool speed = false;
    f32  speed_mul = 2.0f;
    f32  run_speed = 6.0f;
    bool fly = false;
    f32  fly_speed = 14.f;
    bool noclip = false;

    bool  teleport_nearest = false;
    u32   teleport_mask = (1u << ET_Chest) | (1u << ET_Monster) | (1u << ET_Gadget);
    f32   teleport_max_dist = 200.f;
    bool  teleport_cursor = false;
    bool  tp_safe = false;
    f32   tp_x = 0, tp_y = 0, tp_z = 0;
    bool  tp_to_coords = false;

    bool  auto_loot = false;
    f32   loot_radius = 100.f;
    u32   loot_delay_ms = 250;
    bool  loot_drop = true;
    bool  loot_flower = true;
    bool  loot_oculi = false;
    bool  loot_animal = false;
    bool  loot_chest = true;
    bool  open_chests = true;
    bool  godMode = false;
    u64   itemModuleAddr = 0x50001ab7340ull;
    u64   pickItemOffset = 0x14dfd70ull;

    bool  damage = false;
    f32   damage_mul = 2.f;

    bool  menu_open = true;
    int   language = 0;
};
extern FeatureState g_feat;

namespace Features {
    void Tick(int sw, int sh);
    void DrawESP(int sw, int sh, const std::vector<Entity>& ents);
    u64  Ticks();
    const char* TypeName(u32 type);
    unsigned int TypeColor(u32 type);
}

namespace Overlay {
    bool Init(HINSTANCE inst);
    void Shutdown();
    bool Frame();
    bool Alive();
    bool Active();
    HWND Window();
}