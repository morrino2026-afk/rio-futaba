// overlay.cpp — layered D3D11/ImGui window, menu and frame pump.
#include "unicore.h"
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
    ID3D11Device*           g_dev   = nullptr;
    ID3D11DeviceContext*    g_ctx   = nullptr;
    IDXGISwapChain*         g_swap  = nullptr;
    ID3D11RenderTargetView* g_rtv   = nullptr;
    HWND                    g_hwnd  = nullptr;
    HWND                    g_gameHwnd = nullptr;
    DWORD                   g_gamePid = 0;
    int                     g_width = 0, g_height = 0;
    int                     g_x = 0, g_y = 0;
    bool                    g_alive = true;
    bool                    g_clickThrough = false;
    bool                    g_visible = true;
    bool                    g_prevMenu = true;
    bool                    g_requestExit = false;
    u64                     g_lastFit = 0;
    char                    g_toast[192] = {};
    u64                     g_toastUntil = 0;

    ImVec4 kAccent(0.36f, 0.76f, 1.00f, 1.00f);
    ImVec4 kAccentDim(0.36f, 0.76f, 1.00f, 0.55f);
    ImVec4 kGood(0.45f, 0.95f, 0.55f, 1.00f);
    ImVec4 kBad(1.00f, 0.40f, 0.40f, 1.00f);
    ImVec4 kMuted(0.62f, 0.65f, 0.70f, 1.00f);

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void toast(const char* text) {
        if (!text) return;
        strncpy_s(g_toast, text, _TRUNCATE);
        g_toastUntil = now_ms() + 2600;
    }

    bool key_pressed(int vk) {
        static bool down[256] = {};
        if (vk < 0 || vk > 255) return false;
        bool cur = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool hit = cur && !down[vk];
        down[vk] = cur;
        return hit;
    }

    void toggle_menu() {
        g_feat.menu_open = !g_feat.menu_open;
        if (g_feat.menu_open) {
            SetForegroundWindow(g_hwnd);
            SetFocus(g_hwnd);
        } else if (g_gameHwnd && IsWindow(g_gameHwnd)) {
            SetForegroundWindow(g_gameHwnd);
        }
    }

    struct FindWindowCtx {
        DWORD pid;
        HWND  best;
        LONG  area;
    };

    BOOL CALLBACK find_window_proc(HWND h, LPARAM lp) {
        auto* ctx = reinterpret_cast<FindWindowCtx*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != ctx->pid) return TRUE;
        if (!IsWindowVisible(h)) return TRUE;
        if (GetWindow(h, GW_OWNER)) return TRUE;
        if (h == g_hwnd) return TRUE;
        RECT rc{};
        if (!GetClientRect(h, &rc)) return TRUE;
        LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
        if (area > ctx->area) {
            ctx->area = area;
            ctx->best = h;
        }
        return TRUE;
    }

    HWND game_window() {
        if (g_gameHwnd && IsWindow(g_gameHwnd)) return g_gameHwnd;
        DWORD pid = Access::Pid();
        if (!pid) return nullptr;
        FindWindowCtx ctx{ pid, nullptr, 0 };
        EnumWindows(find_window_proc, reinterpret_cast<LPARAM>(&ctx));
        g_gameHwnd = ctx.best;
        g_gamePid = pid;
        if (g_gameHwnd) Log::info("overlay: game window 0x%llX", (unsigned long long)(uptr)g_gameHwnd);
        return g_gameHwnd;
    }

    void set_click_through(bool enable) {
        if (g_clickThrough == enable) return;
        LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
        if (enable) ex |= WS_EX_TRANSPARENT;
        else        ex &= ~WS_EX_TRANSPARENT;
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex);
        g_clickThrough = enable;
    }

    void set_visible(bool show) {
        if (g_visible == show) return;
        ShowWindow(g_hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
        g_visible = show;
    }

    void fit_window() {
        HWND gw = game_window();
        RECT rc{};
        if (gw) {
            POINT tl{ 0, 0 };
            if (!GetClientRect(gw, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
            ClientToScreen(gw, &tl);
            g_x = tl.x;
            g_y = tl.y;
        } else {
            rc = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
            g_x = 0;
            g_y = 0;
        }

        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 64 || h < 64) return;

        if (w != g_width || h != g_height) {
            if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
            if (g_swap) {
                HRESULT hr = g_swap->ResizeBuffers(0, (UINT)w, (UINT)h,
                                                   DXGI_FORMAT_UNKNOWN, 0);
                if (FAILED(hr)) {
                    Log::warn("overlay: ResizeBuffers 0x%08lX", (unsigned long)hr);
                }
            }
            ID3D11Texture2D* back = nullptr;
            if (g_swap && SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                      reinterpret_cast<void**>(&back))) && back) {
                g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
                back->Release();
            }
            g_width = w;
            g_height = h;
            Log::info("overlay: viewport %dx%d at %d,%d", w, h, g_x, g_y);
        }

        SetWindowPos(g_hwnd, HWND_TOPMOST, g_x, g_y, w, h, SWP_NOACTIVATE);

        bool fg = false;
        HWND active = GetForegroundWindow();
        if (gw && active) {
            fg = (active == gw) || (active == g_hwnd);
            if (!fg && GetAncestor(active, GA_ROOT) == gw) fg = true;
        }
        set_visible(g_feat.menu_open || fg || !gw);
    }

    void apply_style() {
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 8.f;
        s.ChildRounding = 6.f;
        s.FrameRounding = 4.f;
        s.PopupRounding = 4.f;
        s.ScrollbarRounding = 4.f;
        s.GrabRounding = 4.f;
        s.TabRounding = 4.f;
        s.WindowBorderSize = 1.f;
        s.FrameBorderSize = 0.f;
        s.WindowPadding = ImVec2(14, 12);
        s.FramePadding = ImVec2(8, 5);
        s.ItemSpacing = ImVec2(8, 7);
        s.ScrollbarSize = 12.f;
        s.WindowTitleAlign = ImVec2(0.0f, 0.5f);

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text]                 = ImVec4(0.90f, 0.92f, 0.95f, 1.00f);
        c[ImGuiCol_TextDisabled]         = ImVec4(0.46f, 0.49f, 0.54f, 1.00f);
        c[ImGuiCol_WindowBg]             = ImVec4(0.055f, 0.065f, 0.080f, 0.97f);
        c[ImGuiCol_ChildBg]              = ImVec4(0.070f, 0.080f, 0.100f, 0.65f);
        c[ImGuiCol_PopupBg]              = ImVec4(0.060f, 0.070f, 0.090f, 0.98f);
        c[ImGuiCol_Border]               = ImVec4(0.19f, 0.23f, 0.30f, 0.90f);
        c[ImGuiCol_FrameBg]              = ImVec4(0.10f, 0.12f, 0.15f, 1.00f);
        c[ImGuiCol_FrameBgHovered]       = ImVec4(0.14f, 0.18f, 0.23f, 1.00f);
        c[ImGuiCol_FrameBgActive]        = ImVec4(0.16f, 0.22f, 0.29f, 1.00f);
        c[ImGuiCol_TitleBg]              = ImVec4(0.04f, 0.05f, 0.07f, 1.00f);
        c[ImGuiCol_TitleBgActive]        = ImVec4(0.07f, 0.09f, 0.12f, 1.00f);
        c[ImGuiCol_MenuBarBg]            = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);
        c[ImGuiCol_ScrollbarBg]          = ImVec4(0.04f, 0.05f, 0.06f, 0.80f);
        c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.26f, 0.31f, 0.38f, 1.00f);
        c[ImGuiCol_CheckMark]            = kAccent;
        c[ImGuiCol_SliderGrab]           = kAccent;
        c[ImGuiCol_SliderGrabActive]     = ImVec4(0.55f, 0.85f, 1.00f, 1.00f);
        c[ImGuiCol_Button]               = ImVec4(0.12f, 0.16f, 0.21f, 1.00f);
        c[ImGuiCol_ButtonHovered]        = ImVec4(0.17f, 0.24f, 0.32f, 1.00f);
        c[ImGuiCol_ButtonActive]         = ImVec4(0.20f, 0.30f, 0.40f, 1.00f);
        c[ImGuiCol_Header]               = ImVec4(0.12f, 0.17f, 0.23f, 0.85f);
        c[ImGuiCol_HeaderHovered]        = ImVec4(0.16f, 0.23f, 0.31f, 0.90f);
        c[ImGuiCol_HeaderActive]         = ImVec4(0.20f, 0.30f, 0.40f, 1.00f);
        c[ImGuiCol_Separator]            = ImVec4(0.18f, 0.22f, 0.28f, 1.00f);
        c[ImGuiCol_SeparatorHovered]     = kAccentDim;
        c[ImGuiCol_SeparatorActive]      = kAccent;
        c[ImGuiCol_Tab]                  = ImVec4(0.08f, 0.10f, 0.13f, 1.00f);
        c[ImGuiCol_TabHovered]           = ImVec4(0.17f, 0.24f, 0.32f, 1.00f);
        c[ImGuiCol_TabSelected]          = ImVec4(0.13f, 0.19f, 0.25f, 1.00f);
        c[ImGuiCol_TabDimmed]            = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);
        c[ImGuiCol_TabDimmedSelected]    = ImVec4(0.10f, 0.14f, 0.18f, 1.00f);
    }

    LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        ImGui_ImplWin32_WndProcHandler(h, msg, wp, lp);
        switch (msg) {
            case WM_CLOSE:
                g_alive = false;
                PostQuitMessage(0);
                return 0;
            case WM_DESTROY:
                g_alive = false;
                PostQuitMessage(0);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            default:
                break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    void section(const char* label) {
        ImGui::Spacing();
        ImGui::TextColored(kAccent, "%s", label);
        ImGui::Separator();
        ImGui::Spacing();
    }

    void badge(const char* text, bool good) {
        ImGui::TextColored(good ? kGood : kMuted, "%s %s", good ? "*" : "o", text);
    }

    bool mask_checkbox(const char* label, u32 bit, bool sameLine = false) {
        bool v = (g_feat.teleport_mask & (1u << bit)) != 0;
        if (sameLine) ImGui::SameLine();
        if (ImGui::Checkbox(label, &v)) {
            if (v) g_feat.teleport_mask |= (1u << bit);
            else   g_feat.teleport_mask &= ~(1u << bit);
        }
        return v;
    }

    void draw_menu(std::vector<Entity>& ents) {
        int monsters = 0, chests = 0, gadgets = 0, drops = 0;
        for (auto& e : ents) {
            switch (e.type) {
                case ET_Monster: ++monsters; break;
                case ET_Chest: ++chests; break;
                case ET_Gadget: ++gadgets; break;
                case ET_DropItem:
                case ET_GatherObject: ++drops; break;
                default: break;
            }
        }

        ImGui::SetNextWindowSize(ImVec2(640, 620), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(70, 70), ImGuiCond_FirstUseEver);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.065f, 0.080f, 0.98f));
        ImGui::Begin("UNICORE  |  Genshin Impact 7.2", &g_feat.menu_open,
                     ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleColor();

        // header
        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
        ImGui::Text("UNICORE");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextDisabled("ngoài / external // ring0 // 7.2");
        ImGui::SameLine();
        ImGui::TextColored(g_game.inWorld ? kGood : kMuted, "%s",
                           g_game.inWorld ? "TRONG THẾ GIỚI" : "ĐANG CHỜ");

        ImGui::Spacing();
        badge("ring0", Drv::Ready());
        ImGui::SameLine(150);
        badge("quản lý / manager", g_game.em != 0);
        ImGui::SameLine(360);
        badge("nhân vật / local", g_game.localPlayer != 0);
        ImGui::SameLine(560);
        ImGui::TextColored(kMuted, "%d thực thể", (int)ents.size());

        if (g_game.inWorld) {
            ImGui::TextDisabled("máy ảnh  %.1f, %.1f, %.1f    id %u    M %.1f  R %d  H %d  V %d",
                                g_game.cameraPos.x, g_game.cameraPos.y, g_game.cameraPos.z,
                                g_game.localId, g_game.localPlayer ? Game::LocalPos().x : 0.f,
                                monsters, chests, drops);
            ImGui::TextDisabled("ma trận %s    mô-đun 0x%llX    em 0x%llX",
                                g_game.colMajor ? "cột / column" : "hàng / row",
                                (unsigned long long)g_game.moduleBase,
                                (unsigned long long)g_game.em);
        }

        if (g_toast[0] && now_ms() < g_toastUntil)
            ImGui::TextColored(kAccent, "%s", g_toast);

        ImGui::Separator();
        if (ImGui::BeginTabBar("tabs")) {
            if (ImGui::BeginTabItem("Hiển thị / Visuals")) {
                section("ESP / Hiển thị");
                ImGui::Checkbox("Bật ESP / Enable", &g_feat.esp);
                ImGui::SameLine();
                ImGui::Checkbox("Hộp / Boxes", &g_feat.esp_boxes);
                ImGui::SameLine();
                ImGui::Checkbox("Nhãn / Labels", &g_feat.esp_labels);
                ImGui::SameLine();
                ImGui::Checkbox("Đường ngắm / Lines", &g_feat.esp_lines);

                ImGui::Checkbox("Hiện người chơi / Show local", &g_feat.esp_local);
                ImGui::SliderFloat("Khoảng cách / Distance", &g_feat.esp_max_dist, 10.f, 1500.f, "%.0f m");

                section("Bộ lọc ESP / ESP filters");
                ImGui::Checkbox("Quái", &g_feat.esp_monster);
                ImGui::SameLine();
                ImGui::Checkbox("Rương", &g_feat.esp_chest);
                ImGui::SameLine();
                ImGui::Checkbox("Mắt (Oculi)", &g_feat.esp_oculi);
                ImGui::SameLine();
                ImGui::Checkbox("Hoa / Gather", &g_feat.esp_flower);

                ImGui::Checkbox("Đồ rơi", &g_feat.esp_drop);
                ImGui::SameLine();
                ImGui::Checkbox("Thiết bị", &g_feat.esp_gadget);
                ImGui::SameLine();
                ImGui::Checkbox("NPC", &g_feat.esp_npc);
                ImGui::SameLine();
                ImGui::Checkbox("Thú", &g_feat.esp_animal);

                ImGui::Checkbox("Tượng", &g_feat.esp_statue);
                ImGui::SameLine();
                ImGui::Checkbox("Điểm nhìn", &g_feat.esp_view);
                ImGui::SameLine();
                ImGui::Checkbox("Cây", &g_feat.esp_tree);
                ImGui::SameLine();
                ImGui::Checkbox("Nhiệm vụ", &g_feat.esp_quest);

                ImGui::Checkbox("Khác / Other", &g_feat.esp_other);

                section("Xem trước / Preview");
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Quái / Monster");
                ImGui::SameLine(160);
                ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.25f, 1.0f), "Rương / Chest");
                ImGui::SameLine(350);
                ImGui::TextColored(ImVec4(0.70f, 0.55f, 1.00f, 1.0f), "Mắt / Oculus");
                ImGui::SameLine(510);
                ImGui::TextColored(ImVec4(0.60f, 1.00f, 0.50f, 1.0f), "Thu hoạch");
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Nhân vật / Player")) {
                section("Di chuyển / Movement");
                ImGui::Checkbox("Tốc độ / Speed", &g_feat.speed);
                ImGui::SameLine(230);
                ImGui::SetNextItemWidth(180);
                ImGui::SliderFloat("##speed", &g_feat.speed_mul, 1.1f, 10.f, "x%.1f");

                ImGui::Checkbox("Bay / Fly", &g_feat.fly);
                ImGui::SameLine(230);
                ImGui::SetNextItemWidth(180);
                ImGui::SliderFloat("##fly", &g_feat.fly_speed, 1.f, 50.f, "%.0f m/s");

                ImGui::Checkbox("Xuyên tường / Noclip", &g_feat.noclip);
                ImGui::TextDisabled("Ghi vị trí cache; có thể bị đẩy lại / position writes, may rubber-band.");

                if (g_feat.fly || g_feat.noclip) {
                    ImGui::TextDisabled("WASD di chuyển, Space / Ctrl lên / xuống.");
                }

                section("Dịch chuyển / Teleport");
                float coords[3] = { g_feat.tp_x, g_feat.tp_y, g_feat.tp_z };
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("X", &coords[0], 0.f, 0.f, "%.2f")) g_feat.tp_x = coords[0];
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("Y", &coords[1], 0.f, 0.f, "%.2f")) g_feat.tp_y = coords[1];
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("Z", &coords[2], 0.f, 0.f, "%.2f")) g_feat.tp_z = coords[2];

                if (ImGui::Button("Đến tọa độ / Coords")) {
                    g_feat.tp_to_coords = true;
                    toast("Đã xếp dịch chuyển / Teleport queued");
                }
                ImGui::SameLine();
                if (ImGui::Button("Vị trí hiện tại")) {
                    Vec3 p = Game::LocalPos();
                    g_feat.tp_x = p.x;
                    g_feat.tp_y = p.y;
                    g_feat.tp_z = p.z;
                }
                if (ImGui::Button("12m về trước")) g_feat.teleport_cursor = true;
                ImGui::SameLine();
                if (ImGui::Button("Vị trí an toàn / Safe")) g_feat.tp_safe = true;

                if (g_feat.damage) {
                    section("Chiến đấu / Combat");
                    ImGui::TextDisabled("Nhân sát chưa được nối / Damage multiplier is not wired.");
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Thế giới / World")) {
                section("Dịch đến gần nhất / Teleport nearest");
                mask_checkbox("Quái / Monster", ET_Monster);
                mask_checkbox("Rương / Chest", ET_Chest, true);
                mask_checkbox("Thiết bị / Gadget", ET_Gadget, true);
                mask_checkbox("Mắt / Oculus", ET_ElemCrystal);
                mask_checkbox("Thu hoạch / Gather", ET_GatherObject, true);
                mask_checkbox("Vật phẩm / Drop", ET_DropItem, true);

                ImGui::SetNextItemWidth(260);
                ImGui::SliderFloat("Phạm vi / Max distance", &g_feat.teleport_max_dist, 5.f, 1000.f, "%.0f m");
                if (ImGui::Button("Dịch đến gần nhất", ImVec2(260, 30))) {
                    g_feat.teleport_nearest = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Xuất danh sách / Dump", ImVec2(180, 30))) {
                    Game::DumpEntities("entities.txt");
                    toast("Đã ghi entities.txt / Entity list written");
                }

                section("Tự nhặt / Auto loot");
                ImGui::Checkbox("Bật tự nhặt / Auto collect", &g_feat.auto_loot);
                ImGui::SetNextItemWidth(260);
                ImGui::SliderFloat("Bán kính / Radius", &g_feat.loot_radius, 2.f, 60.f, "%.0f m");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160);
                ImGui::SliderInt("Độ trễ / Delay", reinterpret_cast<int*>(&g_feat.loot_delay_ms), 50, 2000, "%d ms");

                ImGui::TextColored(kMuted, "Hút đồ về phía người chơi / Vacuums loot to player:");
                ImGui::Checkbox("Đồ rơi", &g_feat.loot_drop);
                ImGui::SameLine();
                ImGui::Checkbox("Hoa / Gather", &g_feat.loot_flower);
                ImGui::SameLine();
                ImGui::Checkbox("Mắt / Oculus", &g_feat.loot_oculi);
                ImGui::Checkbox("Thú / Animal", &g_feat.loot_animal);
                ImGui::SameLine();
                ImGui::Checkbox("Rương / Chest", &g_feat.loot_chest);
                ImGui::TextDisabled("Không dịch người chơi, không giật lại / No player teleport, no rubber-band.");

                section("Gần đây theo loại / Nearby by type");
                ImGui::Text("Quái %d    Rương %d    Thiết bị %d    Vật phẩm %d",
                            monsters, chests, gadgets, drops);
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Hệ thống / System")) {
                section("Chẩn đoán / Diagnostics");
                ImGui::Text("trình điều khiển / driver   %s", Drv::Ready() ? "online" : "offline");
                ImGui::Text("pid mục tiêu / target      %lu", Access::Pid());
                ImGui::Text("mô-đun / module            0x%llX  size 0x%llX",
                            (unsigned long long)g_game.moduleBase,
                            (unsigned long long)g_game.moduleSize);
                ImGui::Text("statics                    0x%llX", (unsigned long long)g_game.statics);
                ImGui::Text("quản lý / manager          0x%llX", (unsigned long long)g_game.em);
                ImGui::Text("nhân vật / local           0x%llX  id %u",
                            (unsigned long long)g_game.localPlayer, g_game.localId);
                ImGui::Text("máy ảnh / camera           (%.2f, %.2f, %.2f)",
                            g_game.cameraPos.x, g_game.cameraPos.y, g_game.cameraPos.z);
                ImGui::Text("góc / euler                (%.2f, %.2f, %.2f)",
                            g_game.cameraEuler.x, g_game.cameraEuler.y, g_game.cameraEuler.z);

                section("Ma trận / Matrix");
                const char* layouts[] = { "Tự động / Auto", "Cột / Column", "Hàng / Row" };
                ImGui::SetNextItemWidth(220);
                ImGui::Combo("Bố cục / Layout", &g_game.matrixLayout, layouts, 3);
                ImGui::TextDisabled("Ma trận VP: %s", g_game.matrixValid ? "hợp lệ / valid" : "dự phòng máy ảnh / fallback");
                ImGui::SetNextItemWidth(220);
                ImGui::SliderFloat("FOV dự phòng / Fallback", &g_game.fovY, 20.f, 100.f, "%.0f deg");
                if (ImGui::Button("Làm mới / Refresh")) Game::Refresh(true);
                ImGui::SameLine();
                if (ImGui::Button("Gắn lại / Re-attach")) {
                    g_game.moduleBase = 0;
                    Game::Attach();
                    Game::Refresh(true);
                }

                section("Phiên / Session");
                if (ImGui::Button("Thoát / Exit", ImVec2(140, 30))) {
                    g_requestExit = true;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("F1 đóng/mở menu.");
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        ImGui::Separator();
        ImGui::TextDisabled("Ins / Num+ / F1 mở menu  F2 ESP  F6 gần nhất  F7 tọa độ  F8 tới trước  F9 an toàn  F12 xuất");
        ImGui::End();
    }
}

bool Overlay::Init(HINSTANCE inst) {
    SetProcessDPIAware();

    WNDCLASSEXW wc{ sizeof wc };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"unicore_overlay";
    if (!RegisterClassExW(&wc)) {
        Log::err("overlay: RegisterClassEx failed %lu", GetLastError());
        return false;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    g_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"UNICORE",
        WS_POPUP, 0, 0, sw, sh,
        nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) {
        Log::err("overlay: CreateWindowEx failed %lu", GetLastError());
        return false;
    }
    SetLayeredWindowAttributes(g_hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(g_hwnd);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = (UINT)sw;
    sd.BufferDesc.Height = (UINT)sh;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SampleDesc.Count = 1;
    sd.OutputWindow = g_hwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        &level, 1, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) {
        Log::err("overlay: D3D11CreateDeviceAndSwapChain 0x%08lX", (unsigned long)hr);
        return false;
    }

    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                    reinterpret_cast<void**>(&back))) && back) {
        g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
    if (!g_rtv) {
        Log::err("overlay: no render target");
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    char win[MAX_PATH]{};
    if (GetWindowsDirectoryA(win, MAX_PATH)) {
        std::string font = std::string(win) + "\\Fonts\\segoeui.ttf";
        if (GetFileAttributesA(font.c_str()) != INVALID_FILE_ATTRIBUTES)
            io.Fonts->AddFontFromFileTTF(font.c_str(), 17.0f, nullptr,
                                         io.Fonts->GetGlyphRangesVietnamese());
    }
    if (!io.Fonts->Fonts.Size)
        io.Fonts->AddFontDefault();

    apply_style();

    if (!ImGui_ImplWin32_Init(g_hwnd)) {
        Log::err("overlay: ImGui Win32 backend failed");
        return false;
    }
    if (!ImGui_ImplDX11_Init(g_dev, g_ctx)) {
        Log::err("overlay: ImGui DX11 backend failed");
        return false;
    }

    g_width = sw;
    g_height = sh;
    game_window();
    fit_window();
    g_lastFit = now_ms();
    Log::info("overlay: ready");
    return true;
}

void Overlay::Shutdown() {
    if (g_swap) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
    if (g_dev) { g_dev->Release(); g_dev = nullptr; }
    if (g_hwnd) { DestroyWindow(g_hwnd); g_hwnd = nullptr; }
    Log::info("overlay: shutdown");
}

bool Overlay::Frame() {
    if (!g_alive || !g_hwnd || !g_rtv) return false;

    // Insert, numpad Add and F1 all toggle the menu. ESP moved to F2.
    if (key_pressed(VK_INSERT) || key_pressed(VK_ADD) || key_pressed(VK_F1))
        toggle_menu();
    if (key_pressed(VK_F2)) {
        g_feat.esp = !g_feat.esp;
        toast(g_feat.esp ? "ESP on" : "ESP off");
    }
    if (key_pressed(VK_F12)) {
        Game::DumpEntities("entities.txt");
        toast("Entity list written to entities.txt");
    }
    if (key_pressed(VK_F6)) g_feat.teleport_nearest = true;
    if (key_pressed(VK_F7)) g_feat.tp_to_coords = true;
    if (key_pressed(VK_F8)) g_feat.teleport_cursor = true;
    if (key_pressed(VK_F9)) g_feat.tp_safe = true;

    set_click_through(!g_feat.menu_open);
    if (g_feat.menu_open != g_prevMenu) {
        g_prevMenu = g_feat.menu_open;
        if (g_feat.menu_open) {
            SetForegroundWindow(g_hwnd);
            SetFocus(g_hwnd);
        }
    }

    u64 tick = now_ms();
    if (tick - g_lastFit > 500) {
        fit_window();
        g_lastFit = tick;
    }

    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { g_alive = false; return false; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    Features::Tick(g_width, g_height);
    Features::DrawESP(g_width, g_height);

    static std::vector<Entity> ents;
    Game::Snapshot(ents);
    if (g_feat.menu_open) draw_menu(ents);

    if (!g_feat.menu_open && g_feat.esp) {
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        char wm[96];
        snprintf(wm, sizeof wm, "UNICORE  //  %d entities", (int)ents.size());
        dl->AddText(ImVec2(14.f, 10.f), IM_COL32(90, 195, 255, 210), wm);
    }

    ImGui::Render();
    const float clear[4] = { 0.f, 0.f, 0.f, 0.f };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    HRESULT hr = g_swap->Present(0, 0);
    if (FAILED(hr)) {
        static u64 lastWarn = 0;
        if (now_ms() - lastWarn > 5000) {
            lastWarn = now_ms();
            Log::warn("overlay: Present 0x%08lX", (unsigned long)hr);
        }
    }

    if (g_requestExit) {
        g_alive = false;
        PostQuitMessage(0);
        return false;
    }
    return true;
}

bool Overlay::Alive() { return g_alive; }
HWND Overlay::Window() { return g_hwnd; }
