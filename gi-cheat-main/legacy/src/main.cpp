#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include "il2cpp.hpp"
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

struct Config {
    bool esp = true, autoloot = true, godmode = false, damage = false;
    bool noclip = false, fly = false, speed = false;
    float radius = 7.f, espRadius = 220.f, speedValue = 12.f, damageValue = 100000.f;
    std::string player = "Avatar";
    std::vector<std::string> loot, interact, speedF, gravF, collF, hpF, maxF, dmgF;
    int kMenu = VK_F12, kEsp = VK_F5, kLoot = VK_F6, kGod = VK_F7,
        kDmg = VK_F8, kClip = VK_F9, kFly = VK_F10, kSpeed = VK_F11;
};

static Config cfg;
static HMODULE g_dll = nullptr;

static void Trace(const char* msg) {
    char p[MAX_PATH]{};
    GetModuleFileNameA(g_dll, p, MAX_PATH);
    char* s = strrchr(p, '\\');
    if (s) *(s + 1) = 0;
    strcat_s(p, "hack.log");
    FILE* f = nullptr;
    if (fopen_s(&f, p, "a") == 0 && f) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
}
static WNDPROC g_oldWnd = nullptr;

static LRESULT CALLBACK HackWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    ImGui_ImplWin32_WndProcHandler(h, m, w, l);
    return CallWindowProcW(g_oldWnd, h, m, w, l);
}
static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static bool g_init = false, g_show = true;
using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
static PresentFn g_present = nullptr;

static void Split(const char* s, std::vector<std::string>& out) {
    out.clear();
    std::string cur;
    for (; *s; ++s) {
        if (*s == ',') { if (!cur.empty()) out.push_back(cur); cur.clear(); }
        else cur += *s;
    }
    if (!cur.empty()) out.push_back(cur);
}

static std::string IniPath() {
    char p[MAX_PATH]{};
    GetModuleFileNameA(g_dll, p, MAX_PATH);
    char* s = strrchr(p, '\\');
    if (s) *(s + 1) = 0;
    return std::string(p) + "config.ini";
}

static void LoadConfig() {
    std::string p = IniPath();
    auto get = [&](const char* k, const char* d) {
        char b[256]{}; GetPrivateProfileStringA("features", k, d, b, sizeof b, p.c_str()); return std::string(b);
    };
    cfg.esp = std::stoi(get("esp", "1")) != 0;
    cfg.autoloot = std::stoi(get("autoloot", "1")) != 0;
    cfg.godmode = std::stoi(get("godmode", "0")) != 0;
    cfg.damage = std::stoi(get("damage", "0")) != 0;
    cfg.noclip = std::stoi(get("noclip", "0")) != 0;
    cfg.fly = std::stoi(get("fly", "0")) != 0;
    cfg.speed = std::stoi(get("speed", "0")) != 0;
    cfg.radius = std::stof(get("lootradius", "7"));
    cfg.espRadius = std::stof(get("espradius", "220"));
    cfg.speedValue = std::stof(get("speedvalue", "12"));
    cfg.damageValue = std::stof(get("damagevalue", "100000"));

    char b[512]{};
    GetPrivateProfileStringA("classes", "player", "Avatar", b, sizeof b, p.c_str()); cfg.player = b;
    GetPrivateProfileStringA("classes", "loot", "", b, sizeof b, p.c_str()); Split(b, cfg.loot);
    GetPrivateProfileStringA("classes", "interact", "", b, sizeof b, p.c_str()); Split(b, cfg.interact);
    GetPrivateProfileStringA("fields", "speed", "", b, sizeof b, p.c_str()); Split(b, cfg.speedF);
    GetPrivateProfileStringA("fields", "gravity", "", b, sizeof b, p.c_str()); Split(b, cfg.gravF);
    GetPrivateProfileStringA("fields", "collision", "", b, sizeof b, p.c_str()); Split(b, cfg.collF);
    GetPrivateProfileStringA("fields", "health", "", b, sizeof b, p.c_str()); Split(b, cfg.hpF);
    GetPrivateProfileStringA("fields", "maxhealth", "", b, sizeof b, p.c_str()); Split(b, cfg.maxF);
    GetPrivateProfileStringA("fields", "damage", "", b, sizeof b, p.c_str()); Split(b, cfg.dmgF);

    auto key = [&](const char* n, int d) {
        char k[32]{}; GetPrivateProfileStringA("keys", n, std::to_string(d).c_str(), k, sizeof k, p.c_str());
        return std::stoi(k);
    };
    cfg.kMenu = key("menu", VK_F12); cfg.kEsp = key("esp", VK_F5);
    cfg.kLoot = key("autoloot", VK_F6); cfg.kGod = key("godmode", VK_F7);
    cfg.kDmg = key("damage", VK_F8); cfg.kClip = key("noclip", VK_F9);
    cfg.kFly = key("fly", VK_F10); cfg.kSpeed = key("speed", VK_F11);
}

static bool Pressed(int key) { return (GetAsyncKeyState(key) & 1) != 0; }

template <class T> static T Vtable(void* obj, int index) {
    return (*reinterpret_cast<T**>(obj))[index];
}

static void InitOverlay(IDXGISwapChain* swap) {
    DXGI_SWAP_CHAIN_DESC desc{};
    swap->GetDesc(&desc);
    desc.BufferDesc.Width = 0; desc.BufferDesc.Height = 0;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev)))) return;
    g_dev->GetImmediateContext(&g_ctx);
    g_swap = swap;
    Trace("overlay: device ok");
    ID3D11Texture2D* back = nullptr;
    swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    if (back) {
        g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
    ImGui::CreateContext();
    ImGui_ImplWin32_Init(desc.OutputWindow);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    g_oldWnd = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(desc.OutputWindow, GWLP_WNDPROC,
        reinterpret_cast<LONG_PTR>(HackWndProc)));
    g_init = true;
}

static void Shutdown() {
    if (!g_init) return;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_rtv) g_rtv->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    g_init = false;
}

static void* FindPlayer() {
    void* cls = Il2Cpp::ClassByName(cfg.player.c_str());
    if (!cls) {
        cls = Il2Cpp::Class("MoleMole", cfg.player.c_str());
    }
    auto objs = Il2Cpp::ObjectsOfType(cls);
    return objs.empty() ? nullptr : objs[0];
}

static void ApplyField(void* player, const std::vector<std::string>& names, float v) {
    for (auto& n : names) {
        float cur = 0;
        if (Il2Cpp::GetF32(player, n.c_str(), &cur)) {
            Il2Cpp::SetF32(player, n.c_str(), v);
            return;
        }
    }
}

struct EspItem { std::string name; ImVec2 screen; float dist; };
static std::vector<EspItem> g_esp;

static void Features() {
    if (!Il2Cpp::Ready()) return;
    void* player = FindPlayer();
    if (!player) return;
    Vec3 pp{};
    if (!Il2Cpp::Pos(player, &pp)) return;

    if (cfg.godmode) {
        float mx = 0;
        for (auto& n : cfg.maxF)
            if (Il2Cpp::GetF32(player, n.c_str(), &mx) && mx > 0.f) {
                for (auto& h : cfg.hpF) Il2Cpp::SetF32(player, h.c_str(), mx);
                break;
            }
    }
    if (cfg.damage) ApplyField(player, cfg.dmgF, cfg.damageValue);
    if (cfg.speed) ApplyField(player, cfg.speedF, cfg.speedValue);
    if (cfg.fly) ApplyField(player, cfg.gravF, 0.f);
    if (cfg.noclip) {
        for (auto& n : cfg.collF) Il2Cpp::SetBool(player, n.c_str(), false);
        if (cfg.fly) ApplyField(player, cfg.gravF, 0.f);
    }

    void* w2s = nullptr;
    if (cfg.esp && Il2Cpp::g_camera) {
        void* camCls = Il2Cpp::Class("UnityEngine", "Camera");
        w2s = Il2Cpp::Method(camCls, "WorldToScreenPoint", 1);
    }
    float h = ImGui::GetIO().DisplaySize.y;
    g_esp.clear();
    void* best = nullptr;
    float bestDist = cfg.autoloot ? cfg.radius : 0.f;
    for (auto& name : cfg.loot) {
        void* cls = Il2Cpp::ClassByName(name.c_str());
        if (!cls) continue;
        for (void* obj : Il2Cpp::ObjectsOfType(cls)) {
            Vec3 p{};
            if (!Il2Cpp::Pos(obj, &p)) continue;
            float d = std::sqrt((p.x - pp.x) * (p.x - pp.x) +
                                (p.y - pp.y) * (p.y - pp.y) +
                                (p.z - pp.z) * (p.z - pp.z));
            if (cfg.autoloot && d < bestDist) { bestDist = d; best = obj; }
            if (!w2s || d > cfg.espRadius) continue;
            Vec3 arg = p;
            void* args[1] = { &arg };
            void* r = Il2Cpp::Invoke(w2s, Il2Cpp::g_camera, args);
            if (!r) continue;
            Vec3 s = *reinterpret_cast<Vec3*>(r);
            if (s.z < 0.f) continue;
            g_esp.push_back({ name, ImVec2(s.x, h - s.y), d });
        }
    }
    if (g_esp.size() > 400) g_esp.resize(400);

    if (best) {
        void* k = Il2Cpp::ClassByName(Il2Cpp::ClassName(best));
        for (auto& name : cfg.interact) {
            void* m = Il2Cpp::Method(k, name.c_str(), 0);
            if (m) { Il2Cpp::Invoke(m, best, nullptr); break; }
        }
    }
}

static void DrawEsp() {
    if (!cfg.esp || g_esp.empty()) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (auto& it : g_esp) {
        char label[128];
        snprintf(label, sizeof label, "%s %.0fm", it.name.c_str(), it.dist);
        dl->AddText(ImVec2(it.screen.x + 8, it.screen.y - 8),
                    IM_COL32(0, 255, 170, 255), label);
        dl->AddCircle(it.screen, 4.f, IM_COL32(255, 60, 160, 255), 12, 1.5f);
    }
}

static void Menu() {
    if (!g_show) return;
    ImGui::SetNextWindowSize(ImVec2(300, 290), ImGuiCond_FirstUseEver);
    ImGui::Begin("hack - GI", &g_show);
    ImGui::Text("ofx / three eyes");
    ImGui::Separator();
    ImGui::Checkbox("ESP", &cfg.esp);
    ImGui::Checkbox("Auto loot", &cfg.autoloot);
    ImGui::Checkbox("Godmode", &cfg.godmode);
    ImGui::Checkbox("Damage", &cfg.damage);
    ImGui::Checkbox("Noclip", &cfg.noclip);
    ImGui::Checkbox("Fly", &cfg.fly);
    ImGui::Checkbox("Speed", &cfg.speed);
    ImGui::SliderFloat("Speed value", &cfg.speedValue, 1.f, 40.f);
    ImGui::SliderFloat("Damage value", &cfg.damageValue, 1.f, 1e6f);
    ImGui::SliderFloat("Loot radius", &cfg.radius, 1.f, 30.f);
    ImGui::SliderFloat("ESP radius", &cfg.espRadius, 20.f, 500.f);
    ImGui::Text("il2cpp: %s", Il2Cpp::Ready() ? "ready" : "waiting");
    ImGui::End();
}

static DWORD g_lastTick = 0;

static HRESULT __stdcall HookPresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
    if (!g_init) InitOverlay(swap);
    if (g_init) {
        if (Pressed(cfg.kMenu)) g_show = !g_show;
        if (Pressed(cfg.kEsp)) cfg.esp = !cfg.esp;
        if (Pressed(cfg.kLoot)) cfg.autoloot = !cfg.autoloot;
        if (Pressed(cfg.kGod)) cfg.godmode = !cfg.godmode;
        if (Pressed(cfg.kDmg)) cfg.damage = !cfg.damage;
        if (Pressed(cfg.kClip)) cfg.noclip = !cfg.noclip;
        if (Pressed(cfg.kFly)) cfg.fly = !cfg.fly;
        if (Pressed(cfg.kSpeed)) cfg.speed = !cfg.speed;
        DWORD now = GetTickCount();
        if (now - g_lastTick >= 150) {
            g_lastTick = now;
            Features();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawEsp();
        Menu();
        ImGui::Render();
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    return g_present(swap, sync, flags);
}

static void InstallHook() {
    WNDCLASSEXW wc{ sizeof wc };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_dll;
    wc.lpszClassName = L"hack_dummy";
    RegisterClassExW(&wc);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 1, 1, nullptr, nullptr, g_dll, nullptr);
    ID3D11Device* dev = nullptr;
    IDXGISwapChain* swap = nullptr;
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SampleDesc.Count = 1;
    sd.OutputWindow = hw;
    sd.Windowed = TRUE;
    D3D_FEATURE_LEVEL lvl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            0, &lvl, 1, D3D11_SDK_VERSION, &sd, &swap, &dev, nullptr, nullptr))) {
        Trace("hook: device FAILED");
        DestroyWindow(hw);
        return;
    }
    void** vt = *reinterpret_cast<void***>(swap);
    g_present = reinterpret_cast<PresentFn>(vt[8]);
    DWORD old = 0;
    VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &old);
    vt[8] = reinterpret_cast<void*>(HookPresent);
    VirtualProtect(&vt[8], sizeof(void*), old, &old);
    dev->Release();
}

static DWORD WINAPI InitThread(LPVOID) {
    Trace("thread: start");
    Il2Cpp::Init();
    Trace(Il2Cpp::Ready() ? "il2cpp: ready" : "il2cpp: NOT ready");
    if (Il2Cpp::Ready()) {
        void* camCls = Il2Cpp::Class("UnityEngine", "Camera");
        void* m = Il2Cpp::Method(camCls, "get_main", 0);
        Il2Cpp::g_camera = Il2Cpp::Invoke(m, nullptr, nullptr);
        Trace(Il2Cpp::g_camera ? "camera: ok" : "camera: null");
    }
    InstallHook();
    Trace("hook: installed");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        g_dll = h;
        Trace("dll: attach");
        LoadConfig();
        Trace("config: loaded");
        CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    }
    if (reason == DLL_PROCESS_DETACH) Shutdown();
    return TRUE;
}
