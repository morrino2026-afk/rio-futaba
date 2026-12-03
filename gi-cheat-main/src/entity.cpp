#include "hack.h"

static u32 KindOf(i32 raw) {
    if (raw == g_layout.kindPlayer)  return (u32)EntityKind::Player;
    if (raw == g_layout.kindMonster) return (u32)EntityKind::Monster;
    if (raw == g_layout.kindChest)   return (u32)EntityKind::Chest;
    if (raw == g_layout.kindOre)     return (u32)EntityKind::Ore;
    if (raw == g_layout.kindOculi)   return (u32)EntityKind::Oculi;
    if (raw == g_layout.kindFruit)   return (u32)EntityKind::Fruit;
    return (u32)EntityKind::Unknown;
}

bool Entities::WorldToScreen(const Vec3& p, const Mat4& m, int sw, int sh, Vec2& out) {
    float x = m.m[0][0]*p.x + m.m[0][1]*p.y + m.m[0][2]*p.z + m.m[0][3];
    float y = m.m[1][0]*p.x + m.m[1][1]*p.y + m.m[1][2]*p.z + m.m[1][3];
    float w = m.m[3][0]*p.x + m.m[3][1]*p.y + m.m[3][2]*p.z + m.m[3][3];
    if (w <= 0.001f) return false;
    out.x = (x / w * 0.5f + 0.5f) * sw;
    out.y = (1.f - (y / w * 0.5f + 0.5f)) * sh;
    return out.x >= 0 && out.x <= sw && out.y >= 0 && out.y <= sh;
}

Mat4 Entities::ReadViewMatrix(uptr ga_base) {
    Mat4 m{};
    if (!g_layout.camPtrRva || !g_layout.camViewMatrix) return m;
    uptr cam = g_layout.absStatics ? g_layout.camPtrRva : ga_base + g_layout.camPtrRva;
    uptr inst = 0;
    if (g_layout.absStatics) inst = cam;
    else if (!Access::ReadPtr(cam, &inst) || !inst) return m;
    Access::ReadBuf(inst + g_layout.camViewMatrix, m.m, sizeof m.m);
    return m;
}

int Entities::Refresh(std::vector<Entity>& out, uptr ga_base) {
    out.clear();
    if (!g_layout.CanEntityWalk()) return 0;

    uptr em = g_layout.absStatics ? g_layout.emPtrRva : ga_base + g_layout.emPtrRva;
    uptr emInst = em;
    if (!g_layout.absStatics && !g_layout.flatList) {
        if (!Access::ReadPtr(em, &emInst) || !emInst) return 0;
    }
    if (g_layout.flatList) emInst = em;

    uptr list = 0;
    int count = 0;
    if (g_layout.flatList) {
        list = emInst;
        count = (int)g_layout.emEntityCount;
    } else {
        if (!Access::ReadPtr(emInst + g_layout.emEntityList, &list)) return 0;
        if (!Access::ReadU32(emInst + g_layout.emEntityCount, (u32*)&count)) return 0;
    }
    if (!list || count <= 0 || count > 8192) return 0;

    Mat4 vp = ReadViewMatrix(ga_base);
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);

    for (int i = 0; i < count; ++i) {
        uptr obj = 0;
        if (!Access::ReadPtr(list + i * sizeof(uptr), &obj) || !obj) continue;
        Entity e;
        e.addr = obj;
        i32 raw = 0;
        if (g_layout.eType) Access::ReadBuf(obj + g_layout.eType, &raw, sizeof raw);
        e.kind = (EntityKind)KindOf(raw);
        if (g_layout.eActive) {
            u8 active = 0;
            Access::ReadBuf(obj + g_layout.eActive, &active, 1);
            e.active = active != 0;
        } else e.active = true;
        if (g_layout.ePosition)
            Access::ReadVec3(obj + g_layout.ePosition, &e.pos);
        else if (g_layout.eTransform) {
            uptr tr = 0;
            if (Access::ReadPtr(obj + g_layout.eTransform, &tr) && tr)
                Access::ReadVec3(tr + g_layout.tLocalPosition, &e.pos);
        }
        if (g_layout.eHealth)   Access::ReadF32(obj + g_layout.eHealth, &e.hp);
        if (g_layout.eMaxHealth) Access::ReadF32(obj + g_layout.eMaxHealth, &e.hp_max);
        if (g_layout.eName) {
            uptr s = 0;
            if (Access::ReadPtr(obj + g_layout.eName, &s) && s)
                Access::ReadIl2cppString(s, e.name);
        }
        e.on_screen = Entities::WorldToScreen(e.pos, vp, sw, sh, e.screen);
        out.push_back(e);
    }
    return (int)out.size();
}
