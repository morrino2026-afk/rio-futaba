#include "hack.h"
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static HWND g_hwnd = nullptr;
static std::atomic<bool>* g_initDone = nullptr;
static bool g_show = true, g_alive = true;

static LRESULT CALLBACK Wnd(HWND h, UINT m, WPARAM w, LPARAM l) {
    ImGui_ImplWin32_WndProcHandler(h, m, w, l);
    if (m == WM_DESTROY) {
        Log::warn("overlay: WM_DESTROY");
        g_alive = false;
        PostQuitMessage(0);
    }
    return DefWindowProcW(h, m, w, l);
}

bool Overlay::Init(HINSTANCE inst) {
    WNDCLASSEXW wc{ sizeof wc };
    wc.lpfnWndProc = Wnd;
    wc.hInstance = inst;
    wc.lpszClassName = L"hack_overlay";
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED, wc.lpszClassName, L"hack",
        WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
        nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return false;
    SetLayeredWindowAttributes(g_hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_hwnd, SW_SHOW);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SampleDesc.Count = 1;
    sd.OutputWindow = g_hwnd;
    sd.Windowed = TRUE;
    D3D_FEATURE_LEVEL lvl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            &lvl, 1, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, nullptr, &g_ctx))) return false;
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    if (back) { g_dev->CreateRenderTargetView(back, nullptr, &g_rtv); back->Release(); }
    ImGui::CreateContext();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    return true;
}

void Overlay::Shutdown() {
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_rtv) g_rtv->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
}

bool Overlay::Alive() { return g_alive; }
void Overlay::SetInitDone(std::atomic<bool>* p) { g_initDone = p; }

static ImU32 Color(EntityKind k) {
    switch (k) {
        case EntityKind::Player:  return IM_COL32(120, 200, 255, 255);
        case EntityKind::Monster: return IM_COL32(255, 80, 80, 255);
        case EntityKind::Chest:   return IM_COL32(255, 190, 60, 255);
        case EntityKind::Ore:     return IM_COL32(180, 180, 190, 255);
        case EntityKind::Oculi:   return IM_COL32(150, 120, 255, 255);
        case EntityKind::Fruit:   return IM_COL32(140, 255, 120, 255);
        default: return IM_COL32(255, 255, 255, 255);
    }
}

bool Overlay::Frame(std::vector<Entity>& ents, int sw, int sh) {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g_feat.esp_enabled) {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        for (auto& e : ents) {
            if (!e.on_screen || !e.active) continue;
            float d = e.pos.dist(Vec3{});
            if (d > g_feat.esp_max_dist) continue;
            ImU32 c = Color(e.kind);
            char label[128];
            snprintf(label, sizeof label, "%s %d/%d", e.name.empty() ? "?" : e.name.c_str(),
                     (int)e.hp, (int)e.hp_max);
            dl->AddText(ImVec2(e.screen.x + 8, e.screen.y - 8), c, label);
            dl->AddCircle(ImVec2(e.screen.x, e.screen.y), 4.f, c, 12, 1.5f);
        }
    }
    if (g_show) {
        ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
        ImGui::Begin("hack", &g_show);
        ImGui::Text("ring0: %s", Access::UsingDriver() ? "yes" : "no");
        ImGui::Text("il2cpp: %s", IL2CPP::Ready() ? "ready" : "waiting");
        ImGui::Text("init: %s", g_initDone && g_initDone->load() ? "done" : "resolving");
        ImGui::Separator();
        ImGui::Checkbox("ESP", &g_feat.esp_enabled);
        ImGui::Checkbox("Auto loot", &g_feat.loot_enabled);
        ImGui::Checkbox("Speed", &g_feat.speed_on);
        ImGui::Checkbox("Fly", &g_feat.fly_on);
        ImGui::Checkbox("Noclip", &g_feat.noclip_on);
        ImGui::Checkbox("Damage", &g_feat.damage_on);
        ImGui::End();
    }
    ImGui::Render();
    float clear[4] = { 0,0,0,0 };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    static int present_fail = 0;
    HRESULT hr = g_swap->Present(1, 0);
    if (FAILED(hr) && (++present_fail % 120 == 1))
        Log::warn("overlay: present 0x%08lX", (unsigned long)hr);
    return true;
}
