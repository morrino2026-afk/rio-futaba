// features.cpp — ESP drawing and movement/teleport features.
#include "futaba.h"
#include "remote.h"
#include <imgui.h>
#include <unordered_map>
#include <unordered_set>
#include <fstream>

FeatureState g_feat;

namespace {
    const char* TypeNameImpl(u32 t) {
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

    ImU32 TypeColorImpl(u32 t) {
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

    HWND focus_game();

    void tap_key(WORD vk) {
        HWND hwnd = focus_game();
        UINT scan = MapVirtualKey(vk, MAPVK_VK_TO_VSC);
        keybd_event((BYTE)vk, (BYTE)scan, 0, 0);
        Sleep(35);
        keybd_event((BYTE)vk, (BYTE)scan, KEYEVENTF_KEYUP, 0);
        if (hwnd) {
            LPARAM lp = (LPARAM)(1u | (scan << 16));
            PostMessageW(hwnd, WM_KEYDOWN, vk, lp);
            Sleep(20);
            PostMessageW(hwnd, WM_KEYUP, vk, lp | (1u << 31));
        }
    }

    std::unordered_map<WORD, bool> g_heldKeys;

    void set_key(WORD vk, bool down) {
        auto it = g_heldKeys.find(vk);
        bool was = it != g_heldKeys.end() && it->second;
        if (was == down) return;
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        if (!down) in.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &in, sizeof in);
        g_heldKeys[vk] = down;
    }

    void release_keys() {
        for (auto& kv : g_heldKeys)
            if (kv.second) set_key(kv.first, false);
    }

    struct FocusCtx { DWORD pid; HWND best; };
    BOOL CALLBACK focus_proc(HWND h, LPARAM lp) {
        auto* c = reinterpret_cast<FocusCtx*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != c->pid || !IsWindowVisible(h) || IsIconic(h)) return TRUE;
        c->best = h;
        return FALSE;
    }

    HWND focus_game() {
        FocusCtx c{ Access::Pid(), nullptr };
        EnumWindows(focus_proc, reinterpret_cast<LPARAM>(&c));
        if (c.best) {
            DWORD gameThread = GetWindowThreadProcessId(c.best, nullptr);
            DWORD ourThread = GetCurrentThreadId();
            AttachThreadInput(ourThread, gameThread, TRUE);
            ShowWindow(c.best, SW_RESTORE);
            BringWindowToTop(c.best);
            SetForegroundWindow(c.best);
            AttachThreadInput(ourThread, gameThread, FALSE);
        }
        return c.best;
    }

    u64  g_lastTick = 0;
    u64  g_lastLoot = 0;
    u64  g_ticks = 0;
    f32  g_flyY = 0.f;
    bool g_flyActive = false;
    bool g_flyClimbing = false;
    u64  g_lastMoveApply = 0;
    // Copied from shika-hub/shika-resources (AnimeGameData, GPL-3.0).
    std::unordered_map<u32, std::string> g_itemNames;
    bool g_itemNamesLoaded = false;

    void load_item_names() {
        if (g_itemNamesLoaded) return;
        g_itemNamesLoaded = true;
        std::wstring wp = ExeDir() + L"\\shika\\VI.txt";
        std::string np(wp.begin(), wp.end());
        std::ifstream f(np);
        if (!f) return;
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '/' || line[0] == '#') continue;
            size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            try {
                u32 id = (u32)std::stoul(line.substr(0, colon));
                std::string name = line.substr(colon + 1);
                size_t lb = name.find('[');
                if (lb != std::string::npos) name = name.substr(0, lb);
                while (!name.empty() && name.back() == ' ') name.pop_back();
                if (!name.empty()) g_itemNames[id] = name;
            } catch (...) { continue; }
        }
        Log::info("shika VI.txt: %zu item names", g_itemNames.size());
    }

    std::string ItemName(u32 cfg) {
        auto it = g_itemNames.find(cfg);
        return it == g_itemNames.end() ? std::string() : it->second;
    }

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    // Let the game own WASD. Every direction bug came from us reconstructing
    // the camera basis and writing positions; the game already knows its own
    // camera. We only mirror the held keys, hold Shift for speed, and write
    // the vertical component for fly.
    void DoMove(Vec3 cur, f32 dt) {
        bool fly = g_feat.fly || g_feat.noclip;
        bool speed = g_feat.speed;
        if (!fly && !speed) {
            release_keys();
            return;
        }

        bool w = Pressed('W'), s = Pressed('S');
        bool a = Pressed('A'), d = Pressed('D');
        bool moving = w || s || a || d;
        set_key('W', w);
        set_key('S', s);
        set_key('A', a);
        set_key('D', d);
        set_key(VK_SHIFT, speed && moving);
        // Hold SPACE to climb; release it to hover. No Y coordinate input.
        bool climb = fly && Pressed(VK_SPACE);
        if (climb && !g_flyClimbing) {
            Game::ClearTransformCache(g_game.localPlayer);
            g_flyClimbing = true;
            g_lastMoveApply = 0;
        }
        if (climb) {
            u64 t = now_ms();
            if (g_lastMoveApply && t - g_lastMoveApply < 16) return;
            f32 step = g_lastMoveApply ? (f32)(t - g_lastMoveApply) / 1000.f : 0.016f;
            g_lastMoveApply = t;
            if (step > 0.05f) step = 0.05f;
            f32 spd = g_feat.fly_speed * (speed ? g_feat.speed_mul : 1.f);
            g_flyY += spd * step;
            // Transform-only nudge: no cached-field write for physics to undo.
            Game::NudgeLocal(g_game.localPlayer, { 0.f, spd * step, 0.f });
        } else {
            g_flyActive = false;
            g_flyClimbing = false;
            g_lastMoveApply = 0;
        }
    }

}

void Features::Tick(int sw, int sh) {
    ++g_ticks;
    load_item_names();
    u64 now = now_ms();
    f32 dt = g_lastTick ? (f32)(now - g_lastTick) / 1000.f : 0.016f;
    if (dt > 0.12f) dt = 0.12f;
    g_lastTick = now;

    static u64 lastState = 0;
    if (now - lastState > 1500) {
        lastState = now;
        u64 nok = 0, nfail = 0;
        Game::NudgeStats(&nok, &nfail);
        Vec3 p = Game::LocalPos();
        Log::info("tick: world=%d player=0x%llX pos=(%.1f %.1f %.1f) "
                  "nudge=%llu/%llu fly=%d loot=%d",
                  g_game.inWorld ? 1 : 0,
                  (unsigned long long)g_game.localPlayer,
                  p.x, p.y, p.z,
                  (unsigned long long)nok, (unsigned long long)nfail,
                  g_feat.fly ? 1 : 0, g_feat.auto_loot ? 1 : 0);
    }

    // The menu used to short-circuit this whole tick, which made toggles
    // clicked inside it appear dead. Features run with the menu open; the
    // speed baseline is still carried across frames, so closing it cannot
    // apply one giant movement delta.

    if (!g_game.inWorld || !g_game.localPlayer) return;
    Vec3 cur = Game::LocalPos();
    if (cur.len2() < 0.01f) return;

    DoMove(cur, dt);
    if (g_feat.godMode) Game::KeepAlive();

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
    // Shika parity: call the game's own ItemModule.PickItem(runtimeId) for
    // every wanted loot entity. No teleport, no field write, no F key — the
    // game performs its real pickup/pop-up/chest-open path in its own thread.
    if (g_feat.auto_loot && now - g_lastLoot > g_feat.loot_delay_ms) {
        g_lastLoot = now;
        static std::vector<Entity> loot;
        static std::unordered_map<uptr, u64> lastLootAt;
        static std::unordered_set<u32> pickedIds;
        Game::Snapshot(loot);
        int acted = 0, candidates = 0;
        if (!g_feat.itemModuleAddr)
            Log::warn("loot: itemModule=0 — use F2 terminal 'setmodule <addr>'");
        if (!loot.empty() && g_feat.itemModuleAddr) {
            for (const auto& e : loot) {
                if (e.isLocal || !e.hasPos || !e.addr || !e.runtimeId) continue;
                bool want = false;
                switch (e.type) {
                    case ET_DropItem:     want = g_feat.loot_drop;   break;
                    case ET_GatherObject: want = g_feat.loot_flower; break;
                    case ET_ElemCrystal:  want = g_feat.loot_oculi;  break;
                    case ET_EnvAnimal:    want = g_feat.loot_animal; break;
                    case ET_Chest:        want = g_feat.loot_chest || g_feat.open_chests; break;
                    default: break;
                }
                if (!want || e.dist > g_feat.loot_radius) continue;
                if (pickedIds.count(e.runtimeId)) continue;
                ++candidates;
                auto it = lastLootAt.find(e.addr);
                if (it != lastLootAt.end() && now - it->second < 1000) continue;

                if (Remote::CallPickItem(g_game.moduleBase,
                                         g_feat.itemModuleAddr,
                                         e.runtimeId,
                                         g_feat.pickItemOffset)) {
                    lastLootAt[e.addr] = now;
                    pickedIds.insert(e.runtimeId);
                    ++acted;
                    Log::info("loot: PickItem type=%u rid=%u at (%.1f %.1f %.1f)",
                              e.type, e.runtimeId, e.pos.x, e.pos.y, e.pos.z);
                    if (acted >= 4) break;   // bounded remote threads per tick
                }
            }
        }
        static u64 lastLog = 0;
        if (now - lastLog > 2000) {
            lastLog = now;
            Log::info("loot: snap=%u candidates=%d picked=%d (%.0fm)",
                      (unsigned)loot.size(), candidates, acted, g_feat.loot_radius);
        }
        if (pickedIds.size() > 2048) pickedIds.clear();
        if (lastLootAt.size() > 512) {
            for (auto it = lastLootAt.begin(); it != lastLootAt.end(); )
                if (now - it->second > 4000) it = lastLootAt.erase(it);
            else ++it;
        }
    }
}

void Features::DrawESP(int sw, int sh, const std::vector<Entity>& ents) {
    if (!g_feat.esp || !g_game.inWorld) return;
    load_item_names();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    for (const auto& e : ents) {
        if (!e.hasPos) continue;
        if (e.isLocal && !g_feat.esp_local) continue;
        if (!Wanted(e.type)) continue;
        if (e.dist > g_feat.esp_max_dist) continue;

        // +0x4D0 is the entity origin/feet for grounded entities (verified
        // against the local avatar: pos.y is the ground under the character).
        // Floating pickups keep their position at the model centre.
        f32 height = TypeHeight(e.type);
        Vec3 base = e.pos;
        if (e.type == ET_ElemCrystal || e.type == ET_ViewPoint ||
            e.type == ET_EyePoint)
            base.y -= height * 0.5f;

        Vec2 feet{}, head{};
        if (!Game::W2S(base, feet, sw, sh)) continue;
        Vec3 top = base;
        top.y += height;
        if (!Game::W2S(top, head, sw, sh)) {
            // Only the very close/inside-camera case lands here.
            if (g_feat.esp_visible_only) continue;
            head = { feet.x, feet.y - height * 2.f };
        }
        if (feet.y <= head.y) continue;

        // W2S no longer rejects anything in front of the camera, so clip
        // fully off-screen boxes here instead of making them pop out at the
        // viewport edge. Partially visible boxes are left for ImGui to clip.
        const f32 m = 48.f;
        if ((feet.x < -m && head.x < -m) || (feet.x > sw + m && head.x > sw + m) ||
            (feet.y < -m && head.y < -m) || (feet.y > sh + m && head.y > sh + m))
            continue;
        if (g_feat.esp_visible_only) {
            bool vis = (feet.x >= 0 && feet.x <= sw && feet.y >= 0 && feet.y <= sh) ||
                       (head.x >= 0 && head.x <= sw && head.y >= 0 && head.y <= sh);
            if (!vis) continue;
        }

        f32 h = feet.y - head.y;
        if (h < 8.f) h = 8.f;
        if (h > (f32)sh * 0.8f) h = (f32)sh * 0.8f;
        f32 w = h * 0.5f;
        if (w > 180.f) w = 180.f;
        ImU32 col = TypeColorImpl(e.type);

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
                std::string item = ItemName(e.configId);
                if (item.empty()) item = TypeNameImpl(e.type);
                snprintf(label, sizeof label, "%s  %.0fm", item.c_str(), e.dist);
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
const char* Features::TypeName(u32 t) { return TypeNameImpl(t); }
unsigned int Features::TypeColor(u32 t) { return TypeColorImpl(t); }
