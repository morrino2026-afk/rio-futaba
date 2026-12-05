// features.cpp — ESP drawing and movement/teleport features.
#include "unicore.h"
#include <imgui.h>

FeatureState g_feat;

namespace {
    const char* TypeName(u32 t) {
        switch (t) {
            case ET_Avatar: return "Avatar";
            case ET_Monster: return "Monster";
            case ET_NPC: return "NPC";
            case ET_Chest: return "Chest";
            case ET_Gadget: return "Gadget";
            case ET_DropItem: return "Drop";
            case ET_GatherObject: return "Gather";
            case ET_ElemCrystal: return "Oculus";
            case ET_Gear: return "Gear";
            case ET_RewardPoint: return "Reward";
            case ET_RewardStatue: return "Statue";
            case ET_ViewPoint: return "Viewpoint";
            case ET_EyePoint: return "EyePoint";
            case ET_MiracleRing: return "Ring";
            case ET_RemoteAvatar: return "Player";
            case ET_EnvAnimal: return "Animal";
            case ET_Vehicle: return "Vehicle";
            case ET_FishPool: return "FishPool";
            case ET_BlackMud: return "BlackMud";
            case ET_Tree: return "Tree";
            case ET_Bush: return "Bush";
            case ET_QuestGadget: return "Quest";
            case ET_TransPointFirst:
            case ET_TransPointSecond: return "Teleport";
            default: return "Entity";
        }
    }

    ImU32 TypeColor(u32 t) {
        switch (t) {
            case ET_Avatar:
            case ET_RemoteAvatar: return IM_COL32(120, 200, 255, 255);
            case ET_Monster:      return IM_COL32(255, 75, 75, 255);
            case ET_NPC:          return IM_COL32(90, 230, 200, 255);
            case ET_Chest:        return IM_COL32(255, 195, 60, 255);
            case ET_Gadget:       return IM_COL32(190, 190, 200, 255);
            case ET_DropItem:     return IM_COL32(140, 255, 120, 255);
            case ET_GatherObject: return IM_COL32(160, 255, 140, 255);
            case ET_ElemCrystal:  return IM_COL32(170, 130, 255, 255);
            case ET_Gear:         return IM_COL32(255, 140, 200, 255);
            case ET_RewardPoint:
            case ET_RewardStatue: return IM_COL32(255, 220, 90, 255);
            case ET_EnvAnimal:    return IM_COL32(255, 160, 90, 255);
            case ET_Tree:
            case ET_Bush:         return IM_COL32(110, 220, 130, 255);
            case ET_QuestGadget:  return IM_COL32(255, 140, 220, 255);
            case ET_ViewPoint:
            case ET_EyePoint:     return IM_COL32(120, 230, 255, 255);
            default:              return IM_COL32(230, 230, 230, 255);
        }
    }

    f32 TypeHeight(u32 t) {
        switch (t) {
            case ET_Monster:   return 2.2f;
            case ET_Avatar:
            case ET_RemoteAvatar:
            case ET_NPC:       return 1.6f;
            case ET_Chest:     return 1.0f;
            case ET_DropItem:  return 0.5f;
            case ET_ElemCrystal: return 0.7f;
            default:           return 0.9f;
        }
    }

    bool Wanted(u32 t) {
        switch (t) {
            case ET_Monster:      return g_feat.esp_monster;
            case ET_Chest:        return g_feat.esp_chest;
            case ET_Gadget:       return g_feat.esp_gadget;
            case ET_ElemCrystal:  return g_feat.esp_oculi;
            case ET_DropItem:     return g_feat.esp_drop;
            case ET_GatherObject: return g_feat.esp_flower;
            case ET_EnvAnimal:    return g_feat.esp_animal;
            case ET_RewardPoint:
            case ET_RewardStatue: return g_feat.esp_statue;
            case ET_ViewPoint:
            case ET_EyePoint:     return g_feat.esp_view;
            case ET_Tree:
            case ET_Bush:         return g_feat.esp_tree;
            case ET_QuestGadget:  return g_feat.esp_quest;
            case ET_NPC:          return g_feat.esp_npc;
            case ET_Avatar:
            case ET_RemoteAvatar: return g_feat.esp_local;
            default:              return g_feat.esp_other;
        }
    }

    bool Pressed(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

    Vec3 g_lastPos{};
    bool g_haveLast = false;
    u64  g_lastTick = 0;
    u64  g_lastLoot = 0;
    u64  g_ticks = 0;

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void DoSpeed(Vec3 cur, f32 dt) {
        if (!g_feat.speed || g_feat.speed_mul <= 1.01f) { g_lastPos = cur; g_haveLast = true; return; }
        if (!g_haveLast || cur.dist(g_lastPos) > 8.f) { g_lastPos = cur; g_haveLast = true; return; }
        Vec3 d = cur - g_lastPos;
        d.y = 0;
        if (d.len2() > 1e-8f && d.len2() < 36.f) {
            Vec3 target = g_lastPos + d * g_feat.speed_mul;
            target.y = cur.y;
            if (Game::SetLocalPos(target)) cur = target;
        }
        g_lastPos = cur;
    }

    void DoFly(Vec3 cur, f32 dt) {
        Vec3 cam = g_game.cameraPos;
        Vec3 fwd = cur - cam;
        fwd.y = 0;
        if (fwd.len2() < 1e-4f) {
            f32 yaw = g_game.cameraEuler.y * 3.14159265f / 180.f;
            fwd = { sinf(yaw), 0, cosf(yaw) };
        } else {
            f32 l = fwd.len();
            fwd = fwd * (1.f / l);
        }
        Vec3 right = { fwd.z, 0, -fwd.x };
        Vec3 mv{};
        if (Pressed('W')) mv = mv + fwd;
        if (Pressed('S')) mv = mv - fwd;
        if (Pressed('D')) mv = mv + right;
        if (Pressed('A')) mv = mv - right;
        // SPACE is the climb key only. Releasing it holds altitude; WASD
        // steers in the camera plane. No automatic descent.
        if (Pressed(VK_SPACE)) mv.y += 1.f;
        if (mv.len2() > 0) {
            if (mv.len2() > 1.f) { f32 l = mv.len(); mv = mv * (1.f / l); }
            Vec3 target = cur + mv * (g_feat.fly_speed * dt);
            Game::SetLocalPos(target);
        }
    }
}

void Features::Tick(int sw, int sh) {
    ++g_ticks;
    u64 now = now_ms();
    f32 dt = g_lastTick ? (f32)(now - g_lastTick) / 1000.f : 0.016f;
    if (dt > 0.12f) dt = 0.12f;
    g_lastTick = now;

    // The menu used to short-circuit this whole tick, which made toggles
    // clicked inside it appear dead. Features run with the menu open; the
    // speed baseline is still carried across frames, so closing it cannot
    // apply one giant movement delta.

    if (!g_game.inWorld || !g_game.localPlayer) return;
    Vec3 cur = Game::LocalPos();
    if (cur.len2() < 0.01f) return;

    if (g_feat.fly || g_feat.noclip) DoFly(cur, dt);
    DoSpeed(cur, dt);

    if (g_feat.teleport_nearest) {
        g_feat.teleport_nearest = false;
        Entity e{};
        if (Game::FindNearest(g_feat.teleport_mask, g_feat.teleport_max_dist, e)) {
            Game::SetLocalPos({ e.pos.x, e.pos.y + 0.5f, e.pos.z });
            Log::info("teleport: nearest type=%u cfg=%u at (%.1f %.1f %.1f)",
                      e.type, e.configId, e.pos.x, e.pos.y, e.pos.z);
        }
    }
    if (g_feat.tp_to_coords) {
        g_feat.tp_to_coords = false;
        Game::SetLocalPos({ g_feat.tp_x, g_feat.tp_y, g_feat.tp_z });
    }
    if (g_feat.teleport_cursor) {
        // Aim teleport: 12 m in front of the camera on the horizontal plane.
        g_feat.teleport_cursor = false;
        Vec3 cam = g_game.cameraPos;
        Vec3 fwd = cur - cam;
        fwd.y = 0;
        if (fwd.len2() > 0.01f) {
            f32 l = fwd.len();
            fwd = fwd * (1.f / l);
            Vec3 target = cur + fwd * 12.f;
            Game::SetLocalPos(target);
        }
    }
    if (g_feat.tp_safe) {
        g_feat.tp_safe = false;
        if (g_game.haveSafe) {
            Game::SetLocalPos(g_game.safePos);
            Log::info("teleport: safe position (%.1f %.1f %.1f)",
                      g_game.safePos.x, g_game.safePos.y, g_game.safePos.z);
        }
    }
    // Auto loot follows the same idea as UNICORE/Akebi's "vacuum": pull the
    // loot to the player instead of teleporting the player to each item. This
    // keeps the character's physics tick intact and lets the game's normal
    // proximity pickup run.
    if (g_feat.auto_loot && now - g_lastLoot > g_feat.loot_delay_ms) {
        g_lastLoot = now;
        static std::vector<Entity> loot;
        Game::Snapshot(loot);
        if (!loot.empty()) {
            Vec3 focus = Game::LocalPos();
            Vec3 fwd = focus - g_game.cameraPos;
            fwd.y = 0;
            if (fwd.len2() < 0.01f) fwd = { 0.f, 0.f, 1.f };
            else fwd = fwd * (1.f / fwd.len());
            Vec3 target = focus + fwd * 1.4f;
            target.y += 0.3f;

            int moved = 0;
            for (auto& e : loot) {
                if (e.isLocal || !e.hasPos) continue;
                bool want = false;
                switch (e.type) {
                    case ET_DropItem:    want = g_feat.loot_drop;   break;
                    case ET_GatherObject:want = g_feat.loot_flower; break;
                    case ET_ElemCrystal: want = g_feat.loot_oculi;  break;
                    case ET_EnvAnimal:   want = g_feat.loot_animal; break;
                    case ET_Chest:       want = g_feat.loot_chest;  break;
                    default: break;
                }
                if (!want || e.dist > g_feat.loot_radius) continue;
                if (Game::MoveEntity(e.addr, target)) ++moved;
                if (moved >= 12) break;
            }
        }
    }
}

void Features::DrawESP(int sw, int sh) {
    if (!g_feat.esp || !g_game.inWorld) return;
    static std::vector<Entity> ents;
    Game::Snapshot(ents);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    for (auto& e : ents) {
        if (!e.hasPos) continue;
        if (e.isLocal && !g_feat.esp_local) continue;
        if (!Wanted(e.type)) continue;
        if (e.dist > g_feat.esp_max_dist) continue;

        // The cached position sits around the character's waist. Drop to the
        // feet before projecting so boxes line up with the model.
        Vec3 base = e.pos;
        if (e.type == ET_Avatar || e.type == ET_RemoteAvatar || e.type == ET_NPC)
            base.y -= 1.0f;

        Vec2 feet{}, head{};
        if (!Game::W2S(base, feet, sw, sh)) continue;
        Vec3 top = base;
        top.y += TypeHeight(e.type);
        bool haveHead = Game::W2S(top, head, sw, sh);
        if (!haveHead) head = { feet.x, feet.y - 40.f };

        f32 h = feet.y - head.y;
        if (h < 6.f) h = 6.f;
        f32 w = h * 0.45f;
        if (w > 120.f) w = 120.f;
        ImU32 col = TypeColor(e.type);

        if (g_feat.esp_boxes) {
            dl->AddRect(ImVec2(feet.x - w * 0.5f, head.y),
                        ImVec2(feet.x + w * 0.5f, feet.y),
                        col, 1.f, 0, 1.6f);
            dl->AddRect(ImVec2(feet.x - w * 0.5f - 1, head.y - 1),
                        ImVec2(feet.x + w * 0.5f + 1, feet.y + 1),
                        IM_COL32(0, 0, 0, 90), 1.f, 0, 1.f);
        }
        if (g_feat.esp_labels) {
            char label[160];
            if (g_feat.esp_local && e.type == ET_Avatar) {
                snprintf(label, sizeof label, "%s", "YOU");
            } else {
                snprintf(label, sizeof label, "%s  %.0fm", TypeName(e.type), e.dist);
            }
            ImVec2 ts = ImGui::CalcTextSize(label);
            f32 lx = feet.x - ts.x * 0.5f;
            f32 ly = head.y - ts.y - 4.f;
            dl->AddRectFilled(ImVec2(lx - 3, ly - 1), ImVec2(lx + ts.x + 3, ly + ts.y + 1),
                              IM_COL32(0, 0, 0, 140));
            dl->AddText(ImVec2(lx, ly), col, label);
        }
        if (g_feat.esp_lines) {
            dl->AddLine(ImVec2((f32)sw * 0.5f, (f32)sh),
                        ImVec2(feet.x, feet.y), col, 1.f);
        }
        dl->AddCircleFilled(ImVec2(feet.x, feet.y), 2.5f, col);
    }
}

u64 Features::Ticks() { return g_ticks; }
