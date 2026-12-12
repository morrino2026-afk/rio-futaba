// overlay.cpp — layered D3D11/ImGui window, menu and frame pump.
#include "futaba.h"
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
    bool                    g_overlayActive = false;
    bool                    g_prevMenu = true;
    bool                    g_requestExit = false;
    u64                     g_lastFit = 0;
    char                    g_toast[192] = {};
    int                     g_menuTab = 0;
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

    void set_visible(bool show);

    void toggle_menu() {
        // Never steal focus: Genshin leaves the screen when it loses foreground.
        g_feat.menu_open = !g_feat.menu_open;
        if (g_feat.menu_open) set_visible(true);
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
        DWORD pid = Access::Pid();
        if (!pid) {
            g_gameHwnd = nullptr;
            return nullptr;
        }
        if (g_gameHwnd && IsWindow(g_gameHwnd) && pid == g_gamePid) return g_gameHwnd;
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

        // The cheat only exists while the game is actually on the main screen.
        // No process / minimized / off-screen window => hide everything.
        if (!gw || !IsWindow(gw) || IsIconic(gw)) {
            g_overlayActive = false;
            // Only a real process exit closes the menu. A transient window
            // change during scene loads must not kill an open menu.
            if (g_gamePid && !Access::Pid() && g_feat.menu_open) {
                g_feat.menu_open = false;
                Log::info("game exited: menu closed");
            }
            set_visible(false);
            return;
        }

        RECT rc{};
        POINT tl{ 0, 0 };
        if (!GetClientRect(gw, &rc) || rc.right <= 0 || rc.bottom <= 0) {
            g_overlayActive = false;
            set_visible(false);
            return;
        }
        ClientToScreen(gw, &tl);
        g_x = tl.x;
        g_y = tl.y;

        // "không nằm ngoài màn hình chính" — require the game window to overlap
        // the primary monitor, otherwise hide the overlay entirely.
        RECT screen{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        RECT gameScreen{ tl.x, tl.y, tl.x + rc.right, tl.y + rc.bottom };
        RECT overlap{};
        if (!IntersectRect(&overlap, &gameScreen, &screen) || IsRectEmpty(&overlap)) {
            g_overlayActive = false;
            set_visible(false);
            return;
        }

        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 64 || h < 64) {
            g_overlayActive = false;
            set_visible(false);
            return;
        }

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
        g_overlayActive = true;
        set_visible(g_feat.menu_open || fg);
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

    const char* T(const char* vi, const char* en) {
        return g_feat.language ? en : vi;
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

    void save_screenshot() {
        int w = GetSystemMetrics(SM_CXSCREEN);
        int h = GetSystemMetrics(SM_CYSCREEN);
        if (w <= 0 || h <= 0) return;
        HDC dc = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bm = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ old = SelectObject(mem, bm);
        BitBlt(mem, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        std::vector<u8> px((size_t)w * (size_t)h * 4u);
        BITMAPINFOHEADER bi{};
        bi.biSize = sizeof bi;
        bi.biWidth = w;
        bi.biHeight = -h;          // top-down rows
        bi.biPlanes = 1;
        bi.biBitCount = 32;
        bi.biCompression = BI_RGB;
        GetDIBits(mem, bm, 0, h, px.data(),
                  reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS);
        SelectObject(mem, old);
        DeleteObject(bm);
        DeleteDC(mem);
        ReleaseDC(nullptr, dc);

        std::wstring dir = ExeDir() + L"\\screenshots";
        CreateDirectoryW(dir.c_str(), nullptr);
        char name[64];
        snprintf(name, sizeof name, "shot-%llu.bmp",
                 (unsigned long long)now_ms());
        std::wstring wp = dir + L"\\";
        wp += std::wstring(name, name + strlen(name));
        std::string np(wp.begin(), wp.end());
        FILE* f = fopen(np.c_str(), "wb");
        if (!f) return;
        BITMAPFILEHEADER bf{};
        bf.bfType = 0x4D42;
        bf.bfOffBits = sizeof bf + sizeof bi;
        bf.bfSize = bf.bfOffBits + (DWORD)px.size();
        fwrite(&bf, sizeof bf, 1, f);
        fwrite(&bi, sizeof bi, 1, f);
        fwrite(px.data(), 1, px.size(), f);
        fclose(f);
        toast(T("Đã lưu ảnh", "Screenshot saved"));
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

        ImGui::SetNextWindowSize(ImVec2(660, 640), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(70, 70), ImGuiCond_FirstUseEver);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.065f, 0.080f, 0.98f));
        ImGui::Begin("FUTABA  |  Genshin Impact 7.2", &g_feat.menu_open,
                     ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleColor();

        // Language toggle in the top-left corner of the menu.
        if (ImGui::Button(g_feat.language ? "VI" : "EN", ImVec2(44, 22)))
            g_feat.language = !g_feat.language;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(T("Chuyển sang tiếng Việt", "Switch to English"));
        ImGui::SameLine();

        // Shika puts the name centered above the two panes.
        {
            const char* title = "FUTABA";
            float tw = ImGui::CalcTextSize(title).x;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - tw) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
            ImGui::TextUnformatted(title);
            ImGui::PopStyleColor();
        }
        ImGui::Separator();
        ImGui::TextDisabled("%s", "7.2.0.1-stable");
        ImGui::TextDisabled(T("ESP (%.0fm)", "ESP (%.0fm)"), g_feat.esp_max_dist);
        ImGui::TextDisabled(T("Bật từ", "Auto loot"));
        ImGui::TextDisabled(T("Tự giải đố (%.0fm)", "Auto pickup (%.0fm)"), g_feat.loot_radius);
        ImGui::TextDisabled(T("%d thực thể", "%d entities"), (int)ents.size());
        if (g_toast[0] && now_ms() < g_toastUntil)
            ImGui::TextColored(kAccent, "%s", g_toast);

        ImGui::Separator();
        // Shika-style layout: button column on the left, content on the right.
        ImGui::BeginChild("sidebar", ImVec2(130, 0), true);
        const char* tabs[] = {
            T("Người chơi", "Player"), T("Thế Giới", "World"),
            T("Dịch Chuyển", "Teleport"), T("ESP", "ESP"),
            T("Hình Ảnh", "Images"), T("Cài Đặt", "Settings"),
            T("Về", "About")
        };
        for (int i = 0; i < 7; ++i) {
            if (g_menuTab == i)
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.26f, 0.34f, 1.f));
            if (ImGui::Button(tabs[i], ImVec2(118, 32))) g_menuTab = i;
            if (g_menuTab == i) ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("content", ImVec2(0, 0), false);

            if (g_menuTab == 0) {
                if (ImGui::CollapsingHeader(T("Bất tử / God mode", "God mode"),
                                            ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Checkbox(T("Bất tử", "Immortality"), &g_feat.godMode);
                    ImGui::TextDisabled("%s", T("Ghi HP về max mỗi frame.",
                                                "Writes HP to max each frame."));
                }
                if (ImGui::CollapsingHeader(T("Di Chuyển Xuyên Vật Thể", "No-clip movement"),
                                            ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Checkbox(T("Bay / Fly", "Fly / free move"), &g_feat.fly);
                    ImGui::SameLine(230);
                    ImGui::SetNextItemWidth(180);
                    ImGui::SliderFloat("##fly", &g_feat.fly_speed, 1.f, 50.f, "%.0f m/s");
                    ImGui::Checkbox(T("Xuyên tường / Noclip", "Noclip"), &g_feat.noclip);
                    ImGui::TextDisabled("%s", T("WASD theo camera, Space bay lên.",
                                                "WASD follows camera, Space climbs."));
                }
                if (ImGui::CollapsingHeader(T("Hệ số vô hạn", "Unlimited multiplier"),
                                            ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Checkbox(T("Tốc độ / Speed", "Speed multiplier"), &g_feat.speed);
                    ImGui::SameLine(230);
                    ImGui::SetNextItemWidth(180);
                    ImGui::SliderFloat("##speed", &g_feat.speed_mul, 1.1f, 10.f, "x%.1f");
                }
                if (ImGui::CollapsingHeader(T("Hiệu ứng tấn công", "Attack effect")))
                    ImGui::TextDisabled("%s", T("Chưa nối.", "Not wired."));
                if (ImGui::CollapsingHeader(T("Hồi chiêu hiệu ứng", "Effect cooldown")))
                    ImGui::TextDisabled("%s", T("Chưa nối.", "Not wired."));
            }
            if (g_menuTab == 1) {
                section(T("Dịch đến gần nhất", "Teleport to nearest"));
                mask_checkbox(T("Quái / Monster", "Monster"), ET_Monster);
                mask_checkbox(T("Rương / Chest", "Chest"), ET_Chest, true);
                mask_checkbox(T("Thiết bị / Gadget", "Gadget"), ET_Gadget, true);
                mask_checkbox(T("Mắt / Oculus", "Oculus"), ET_ElemCrystal);
                mask_checkbox(T("Thu hoạch / Gather", "Gather"), ET_GatherObject, true);
                mask_checkbox(T("Vật phẩm / Drop", "Drop"), ET_DropItem, true);

                ImGui::SetNextItemWidth(260);
                ImGui::SliderFloat(T("Phạm vi / Max distance", "Max distance"), &g_feat.teleport_max_dist, 5.f, 1000.f, "%.0f m");
                if (ImGui::Button(T("Dịch đến gần nhất", "Teleport to nearest"), ImVec2(260, 30))) {
                    g_feat.teleport_nearest = true;
                }
                ImGui::SameLine();
                if (ImGui::Button(T("Xuất danh sách", "Dump entities"), ImVec2(180, 30))) {
                    Game::DumpEntities("entities.txt");
                    toast(T("Đã ghi entities.txt", "Entity list written"));
                }

                section(T("Tự nhặt", "Auto loot"));
                ImGui::Checkbox(T("Bật tự nhặt", "Enable auto loot"), &g_feat.auto_loot);
                ImGui::SetNextItemWidth(260);
                ImGui::SliderFloat(T("Bán kính / Radius", "Radius"), &g_feat.loot_radius, 20.f, 2000.f, "%.0f m");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160);
                ImGui::SliderInt(T("Độ trễ / Delay", "Delay"), reinterpret_cast<int*>(&g_feat.loot_delay_ms), 50, 2000, "%d ms");

                ImGui::TextColored(kMuted, "%s", T("Hút đồ về phía người chơi:", "Vacuums loot to player:"));
                ImGui::Checkbox(T("Đồ rơi", "Drops"), &g_feat.loot_drop);
                ImGui::SameLine();
                ImGui::Checkbox(T("Hoa / Gather", "Flowers"), &g_feat.loot_flower);
                ImGui::SameLine();
                ImGui::Checkbox(T("Mắt / Oculus", "Oculi"), &g_feat.loot_oculi);
                ImGui::Checkbox(T("Thú / Animal", "Animals"), &g_feat.loot_animal);
                ImGui::SameLine();
                ImGui::Checkbox(T("Rương / Chest", "Chests"), &g_feat.loot_chest);
                ImGui::SameLine();
                ImGui::Checkbox(T("Tự mở rương", "Open chests"), &g_feat.open_chests);
                ImGui::TextDisabled("%s", T("Không dịch người chơi, không giật lại.",
                                            "No player teleport, no rubber-band."));

                section(T("Gần đây theo loại", "Nearby by type"));
                ImGui::Text(T("Quái %d    Rương %d    Thiết bị %d    Vật phẩm %d",
                              "Monsters %d    Chests %d    Gadgets %d    Drops %d"),
                            monsters, chests, gadgets, drops);

            }
            if (g_menuTab == 2) {
                section(T("Tọa độ", "Coordinates"));
                float coords[3] = { g_feat.tp_x, g_feat.tp_y, g_feat.tp_z };
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("X", &coords[0], 0.f, 0.f, "%.2f")) g_feat.tp_x = coords[0];
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("Y", &coords[1], 0.f, 0.f, "%.2f")) g_feat.tp_y = coords[1];
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110);
                if (ImGui::InputFloat("Z", &coords[2], 0.f, 0.f, "%.2f")) g_feat.tp_z = coords[2];
                if (ImGui::Button(T("Đến tọa độ", "Teleport to coords"), ImVec2(260, 30))) {
                    g_feat.tp_to_coords = true;
                    toast(T("Đã xếp dịch chuyển", "Teleport queued"));
                }
                ImGui::SameLine();
                if (ImGui::Button(T("Vị trí hiện tại", "Use current position"), ImVec2(220, 30))) {
                    Vec3 p = Game::LocalPos();
                    g_feat.tp_x = p.x; g_feat.tp_y = p.y; g_feat.tp_z = p.z;
                }
                if (ImGui::Button(T("12m về trước", "12 m forward"), ImVec2(240, 30)))
                    g_feat.teleport_cursor = true;
                ImGui::SameLine();
                if (ImGui::Button(T("Vị trí an toàn", "Safe position"), ImVec2(240, 30)))
                    g_feat.tp_safe = true;

                section(T("Gần nhất", "Nearest"));
                mask_checkbox(T("Rương / Chest", "Chest"), ET_Chest, true);
                ImGui::SameLine(220);
                mask_checkbox(T("Quái / Monster", "Monster"), ET_Monster);
                ImGui::SetNextItemWidth(260);
                ImGui::SliderFloat(T("Phạm vi", "Max distance"),
                                   &g_feat.teleport_max_dist, 5.f, 1000.f, "%.0f m");
                if (ImGui::Button(T("Dịch đến gần nhất", "Teleport to nearest"), ImVec2(260, 30)))
                    g_feat.teleport_nearest = true;

            }
            if (g_menuTab == 3) {
                section(T("ESP / Hiển thị", "ESP / Visuals"));
                ImGui::Checkbox(T("Bật ESP", "Enable ESP"), &g_feat.esp);
                ImGui::SameLine();
                ImGui::Checkbox(T("Hộp", "Boxes"), &g_feat.esp_boxes);
                ImGui::SameLine();
                ImGui::Checkbox(T("Nhãn", "Labels"), &g_feat.esp_labels);
                ImGui::SameLine();
                ImGui::Checkbox(T("Đường ngắm", "Snaplines"), &g_feat.esp_lines);

                ImGui::Checkbox(T("Hiện người chơi", "Show local player"), &g_feat.esp_local);
                ImGui::SameLine();
                ImGui::Checkbox(T("Chỉ vật thấy được", "Visible only"), &g_feat.esp_visible_only);
                ImGui::SliderFloat(T("Khoảng cách", "Render distance"), &g_feat.esp_max_dist, 10.f, 1500.f, "%.0f m");

                section(T("Bộ lọc ESP", "ESP filters"));
                ImGui::Checkbox(T("Quái / Monster", "Monster"), &g_feat.esp_monster);
                ImGui::SameLine();
                ImGui::Checkbox(T("Rương / Chest", "Chest"), &g_feat.esp_chest);
                ImGui::SameLine();
                ImGui::Checkbox(T("Mắt / Oculi", "Oculus"), &g_feat.esp_oculi);
                ImGui::SameLine();
                ImGui::Checkbox(T("Hoa / Gather", "Flower / Gather"), &g_feat.esp_flower);

                ImGui::Checkbox(T("Đồ rơi", "Drop item"), &g_feat.esp_drop);
                ImGui::SameLine();
                ImGui::Checkbox(T("Thiết bị", "Gadget"), &g_feat.esp_gadget);
                ImGui::SameLine();
                ImGui::Checkbox(T("NPC", "NPC"), &g_feat.esp_npc);
                ImGui::SameLine();
                ImGui::Checkbox(T("Thú", "Animal"), &g_feat.esp_animal);

                ImGui::Checkbox(T("Tượng / Statue", "Statue"), &g_feat.esp_statue);
                ImGui::SameLine();
                ImGui::Checkbox(T("Điểm nhìn", "Viewpoint"), &g_feat.esp_view);
                ImGui::SameLine();
                ImGui::Checkbox(T("Cây", "Tree"), &g_feat.esp_tree);
                ImGui::SameLine();
                ImGui::Checkbox(T("Nhiệm vụ", "Quest"), &g_feat.esp_quest);

                ImGui::Checkbox(T("Khác / Other", "Other"), &g_feat.esp_other);

                if (ImGui::CollapsingHeader(T("Chọn mục tiêu", "Choose target"),
                                            ImGuiTreeNodeFlags_DefaultOpen)) {
                    auto item = [](u32 t, const char* vi, const char* en, bool* on) {
                        ImGui::Checkbox(T(vi, en), on);
                        ImGui::SameLine();
                        ImVec4 c = ImGui::ColorConvertU32ToFloat4(
                            static_cast<ImU32>(Features::TypeColor(t)));
                        ImGui::ColorButton("##c", c,
                            ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoInputs,
                            ImVec2(14.f, 14.f));
                    };
                    item(ET_Monster, "Quái / Monster", "Monster", &g_feat.esp_monster);
                    ImGui::SameLine(300);
                    item(ET_Chest, "Rương / Chest", "Chest", &g_feat.esp_chest);
                    item(ET_ElemCrystal, "Mắt / Oculi", "Oculus", &g_feat.esp_oculi);
                    ImGui::SameLine(300);
                    item(ET_GatherObject, "Hoa / Gather", "Flower / Gather", &g_feat.esp_flower);
                    item(ET_DropItem, "Đồ rơi", "Drop item", &g_feat.esp_drop);
                    ImGui::SameLine(300);
                    item(ET_Gadget, "Thiết bị", "Gadget", &g_feat.esp_gadget);
                    item(ET_NPC, "NPC", "NPC", &g_feat.esp_npc);
                    ImGui::SameLine(300);
                    item(ET_EnvAnimal, "Thú", "Animal", &g_feat.esp_animal);
                    item(ET_RewardPoint, "Thần đồng / Statue", "Statue", &g_feat.esp_statue);
                    ImGui::SameLine(300);
                    item(ET_ViewPoint, "Điểm nhìn", "Viewpoint", &g_feat.esp_view);
                    item(ET_Tree, "Gỗ / Tree", "Tree", &g_feat.esp_tree);
                    ImGui::SameLine(300);
                    item(ET_QuestGadget, "Nhiệm vụ", "Quest", &g_feat.esp_quest);
                    item(ET_Avatar, "Nhân vật", "Avatar", &g_feat.esp_local);
                    ImGui::SameLine(300);
                    item(ET_RemoteAvatar, "Người chơi", "Player", &g_feat.esp_local);
                    item(ET_GeneralRewardPoint, "Khác / Other", "Other", &g_feat.esp_other);
                }

                section(T("Xem trước", "Preview"));
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), T("Quái / Monster", "Monster"));
                ImGui::SameLine(160);
                ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.25f, 1.0f), T("Rương / Chest", "Chest"));
                ImGui::SameLine(350);
                ImGui::TextColored(ImVec4(0.70f, 0.55f, 1.00f, 1.0f), T("Mắt / Oculus", "Oculus"));
                ImGui::SameLine(510);
                ImGui::TextColored(ImVec4(0.60f, 1.00f, 0.50f, 1.0f), T("Thu hoạch", "Gather"));

            }
            if (g_menuTab == 4) {
                section(T("Chụp màn hình", "Screenshot"));
                if (ImGui::Button(T("Chụp", "Capture"), ImVec2(180, 32)))
                    save_screenshot();
                ImGui::TextDisabled("%s", T("Lưu vào thư mục screenshots cạnh futaba.exe.",
                                            "Saved to the screenshots folder next to futaba.exe."));

            }
            if (g_menuTab == 5) {
                section(T("Chẩn đoán", "Diagnostics"));
                ImGui::Text("%s   %s", T("trình điều khiển / driver", "driver"), Drv::Ready() ? "online" : "offline");
                ImGui::Text("%s      %lu", T("pid mục tiêu / target", "target pid"), Access::Pid());
                ImGui::Text("%s            0x%llX  size 0x%llX", T("mô-đun / module", "module"),
                            (unsigned long long)g_game.moduleBase,
                            (unsigned long long)g_game.moduleSize);
                ImGui::Text("statics                    0x%llX", (unsigned long long)g_game.statics);
                ImGui::Text("%s          0x%llX", T("quản lý / manager", "manager"), (unsigned long long)g_game.em);
                ImGui::Text("%s           0x%llX  id %u", T("nhân vật / local", "local"),
                            (unsigned long long)g_game.localPlayer, g_game.localId);
                ImGui::Text("%s           (%.2f, %.2f, %.2f)", T("máy ảnh / camera", "camera"),
                            g_game.cameraPos.x, g_game.cameraPos.y, g_game.cameraPos.z);
                ImGui::Text("%s                (%.2f, %.2f, %.2f)", T("góc / euler", "euler"),
                            g_game.cameraEuler.x, g_game.cameraEuler.y, g_game.cameraEuler.z);

                section(T("Ma trận", "Matrix"));
                const char* layouts[] = {
                    T("Tự động", "Auto"), T("Cột", "Column-major"), T("Hàng", "Row-major")
                };
                ImGui::SetNextItemWidth(220);
                ImGui::Combo(T("Bố cục / Layout", "Layout"), &g_game.matrixLayout, layouts, 3);
                ImGui::TextDisabled("%s: %s", T("Ma trận VP", "VP matrix"),
                                    g_game.matrixValid ? T("hợp lệ", "valid") : T("dự phòng máy ảnh", "camera fallback"));
                ImGui::SetNextItemWidth(220);
                ImGui::SliderFloat(T("FOV dự phòng", "Fallback FOV"), &g_game.fovY, 20.f, 100.f, "%.0f deg");
                if (ImGui::Button(T("Làm mới", "Refresh"))) Game::Refresh(true);
                ImGui::SameLine();
                if (ImGui::Button(T("Gắn lại", "Re-attach"))) {
                    g_game.moduleBase = 0;
                    Game::Attach();
                    Game::Refresh(true);
                }

                section(T("Phiên", "Session"));
                if (ImGui::Button(T("Thoát", "Exit"), ImVec2(140, 30))) {
                    g_requestExit = true;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("%s", T("F12 thoát hẳn cheat.", "F12 exits the cheat."));

            }
            if (g_menuTab == 6) {
                section(T("FUTABA", "FUTABA"));
                ImGui::Text("FUTABA 7.2.0.1-stable");
                ImGui::TextDisabled("%s", T("ring0 external // Genshin Impact 7.2",
                                            "ring0 external // Genshin Impact 7.2"));
                ImGui::TextDisabled("%s", T("Menu lấy cảm hứng từ Shika; tên và code là FUTABA.",
                                            "Menu inspired by Shika; name and code are FUTABA."));
                ImGui::TextDisabled("%s", T("Tên vật liệu: shika-resources / AnimeGameData (GPL-3.0).",
                                            "Item names: shika-resources / AnimeGameData (GPL-3.0)."));

            }
        ImGui::EndChild();

        ImGui::Separator();
        ImGui::TextDisabled("%s", T("F1 menu   F2 terminal   F12 thoát cheat",
                                    "F1 menu   F2 terminal   F12 exit cheat"));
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
    wc.lpszClassName = L"futaba_overlay";
    if (!RegisterClassExW(&wc)) {
        Log::err("overlay: RegisterClassEx failed %lu", GetLastError());
        return false;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    g_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName, L"FUTABA",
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

    // F12 always kills the cheat; F1 only works while the game is on screen.
    if (key_pressed(VK_F12)) {
        g_requestExit = true;
        g_alive = false;
        PostQuitMessage(0);
        return false;
    }
    if (g_overlayActive && key_pressed(VK_F1)) {
        toggle_menu();
        if (g_feat.menu_open) set_visible(true);
    }
    // F2 toggles the order terminal. It is global so it still works when the
    // console has focus and the game window is not foreground.
    if (key_pressed(VK_F2)) Console::Toggle();

    set_click_through(!g_feat.menu_open || !g_overlayActive);
    g_prevMenu = g_feat.menu_open;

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

    static std::vector<Entity> ents;
    // Features must not depend on the overlay being on screen. A minimized
    // game still has a live world, so loot/movement keep running; only ESP
    // drawing needs the window.
    if (Access::Pid() && g_game.moduleBase) {
        Features::Tick(g_width, g_height);
    }
    if (g_overlayActive && Access::Pid() && g_game.moduleBase) {
        Game::Snapshot(ents);
        Features::DrawESP(g_width, g_height, ents);
    } else {
        ents.clear();
    }

    if (g_overlayActive && g_feat.menu_open) draw_menu(ents);

    if (g_overlayActive && !g_feat.menu_open && g_feat.esp) {
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        char wm[96];
        snprintf(wm, sizeof wm, "FUTABA  //  %d entities", (int)ents.size());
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
bool Overlay::Active() { return g_overlayActive; }
HWND Overlay::Window() { return g_hwnd; }
