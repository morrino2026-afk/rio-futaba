#include "hack.h"

static bool Pressed(int vk) { return (GetAsyncKeyState(vk) & 1) != 0; }

static uptr Player(uptr ga_base) {
    if (!g_layout.playerPtrRva) return 0;
    uptr slot = g_layout.absStatics ? g_layout.playerPtrRva : ga_base + g_layout.playerPtrRva;
    if (g_layout.absStatics) return slot;
    uptr obj = 0;
    if (!Access::ReadPtr(slot, &obj)) return 0;
    return obj;
}

static void FieldAdd(uptr player, u32 off, f32 mul, f32* base, bool restore) {
    if (!player || !off) return;
    f32 cur = 0;
    if (!Access::ReadF32(player + off, &cur)) return;
    if (restore) {
        if (*base <= 0.f) *base = cur;
        Access::WriteF32(player + off, *base * mul);
    } else if (*base > 0.f) {
        Access::WriteF32(player + off, *base);
        *base = 0.f;
    }
}

static void Loot(const std::vector<Entity>& ents) {
    static DWORD last = 0;
    if (!g_feat.loot_enabled) return;
    DWORD now = GetTickCount();
    if (now - last < (DWORD)g_feat.loot_delay_ms) return;
    uptr player = Player(0);
    Vec3 pp{};
    if (!player || !g_layout.ePosition || !Access::ReadVec3(player + g_layout.ePosition, &pp)) return;
    Entity* best = nullptr;
    float bd = g_feat.loot_radius;
    for (auto& e : const_cast<std::vector<Entity>&>(ents)) {
        if (!e.active) continue;
        bool want = false;
        if (g_feat.loot_chest  && e.kind == EntityKind::Chest)  want = true;
        if (g_feat.loot_ore    && e.kind == EntityKind::Ore)    want = true;
        if (g_feat.loot_oculi  && e.kind == EntityKind::Oculi)  want = true;
        if (g_feat.loot_fruit  && e.kind == EntityKind::Fruit)  want = true;
        if (!want) continue;
        float d = e.pos.dist(pp);
        if (d < bd) { bd = d; best = &e; }
    }
    if (!best) return;
    last = now;
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = 'F';
    SendInput(1, &in, sizeof in);
    Sleep(15);
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof in);
}

void Features::Tick(std::vector<Entity>& entities, uptr ga_base, int sw, int sh) {
    if (Pressed(VK_F1))  g_feat.esp_enabled = !g_feat.esp_enabled;
    if (Pressed(VK_F2))  g_feat.loot_enabled = !g_feat.loot_enabled;
    if (Pressed(VK_F3))  g_feat.speed_on = !g_feat.speed_on;
    if (Pressed(VK_F4))  g_feat.fly_on = !g_feat.fly_on;
    if (Pressed(VK_F5))  g_feat.noclip_on = !g_feat.noclip_on;
    if (Pressed(VK_F6))  g_feat.damage_on = !g_feat.damage_on;

    uptr player = Player(ga_base);
    if (player) {
        FieldAdd(player, g_layout.pSpeed, g_feat.speed_mul, &g_feat.speed_base, g_feat.speed_on);
        FieldAdd(player, g_layout.pGravity, 0.f, &g_feat.gravity_base, g_feat.noclip_on || g_feat.fly_on);
        FieldAdd(player, g_layout.pDamageBonus, g_feat.damage_mul, &g_feat.damage_base, g_feat.damage_on);
    }
    Loot(entities);
}

void Features::RestoreAll(uptr ga_base) {
    uptr player = Player(ga_base);
    if (!player) return;
    FieldAdd(player, g_layout.pSpeed, g_feat.speed_mul, &g_feat.speed_base, false);
    FieldAdd(player, g_layout.pGravity, 0.f, &g_feat.gravity_base, false);
    FieldAdd(player, g_layout.pDamageBonus, g_feat.damage_mul, &g_feat.damage_base, false);
}
