#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "game.hpp"
#include "overlay.hpp"

namespace {

void load_settings(esp::Settings& s) {
    FILE* f = std::fopen("settings.ini", "r");
    if (!f) return;
    int enabled = 1, boxes = 1, names = 1, dist = 1;
    if (std::fscanf(f, "%d %d %d %d", &enabled, &boxes, &names, &dist) == 4) {
        s.enabled = enabled != 0;
        s.show_boxes = boxes != 0;
        s.show_names = names != 0;
        s.show_distance = dist != 0;
    }
    std::fclose(f);
}

void save_settings(const esp::Settings& s) {
    FILE* f = std::fopen("settings.ini", "w");
    if (!f) return;
    std::fprintf(f, "%d %d %d %d\n",
                 s.enabled ? 1 : 0, s.show_boxes ? 1 : 0,
                 s.show_names ? 1 : 0, s.show_distance ? 1 : 0);
    std::fclose(f);
}

bool read_local(const esp::Process& p, const esp::Offsets& o,
                uintptr_t base, esp::Vec3& out) {
    if (o.local_chain.empty()) return false;
    uintptr_t pose = esp::walk_chain(p, base, o.local_chain);
    if (!pose) return false;
    return p.read(pose, out);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    esp::Settings settings;
    load_settings(settings);

    esp::Offsets offsets;
    if (!esp::load_offsets("offsets.json", offsets)) {
        MessageBoxW(nullptr, L"offsets.json missing or invalid - fill your version's offsets",
                    L"ofx esp", MB_ICONERROR);
        return 1;
    }

    HWND game = FindWindowW(nullptr, L"Genshin Impact");
    if (!game) game = FindWindowW(nullptr, L"GenshinImpact");
    if (!game) {
        MessageBoxW(nullptr, L"game window not found", L"ofx esp", MB_ICONERROR);
        return 1;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(game, &pid);

    esp::Process proc(pid);
    if (!proc.ok()) {
        MessageBoxW(nullptr, L"OpenProcess failed", L"ofx esp", MB_ICONERROR);
        return 1;
    }

    const uintptr_t base = proc.module_base(offsets.module);
    if (!base) {
        MessageBoxW(nullptr, L"module not found", L"ofx esp", MB_ICONERROR);
        return 1;
    }

    esp::Overlay overlay(settings);
    if (!overlay.start()) {
        MessageBoxW(nullptr, L"overlay init failed", L"ofx esp", MB_ICONERROR);
        return 1;
    }

    std::vector<esp::Entity> entities;
    esp::Mat4 view{};
    esp::Vec3 local{};
    auto last = std::chrono::steady_clock::now();

    while (overlay.running()) {
        if (GetAsyncKeyState(VK_F9) & 1) break;
        if (GetAsyncKeyState(VK_F1) & 1) settings.enabled = !settings.enabled;
        if (GetAsyncKeyState(VK_F2) & 1) settings.show_boxes = !settings.show_boxes;
        if (GetAsyncKeyState(VK_F3) & 1) settings.show_names = !settings.show_names;
        if (GetAsyncKeyState(VK_F4) & 1) settings.show_distance = !settings.show_distance;
        if (GetAsyncKeyState(VK_F5) & 1) save_settings(settings);

        const auto now = std::chrono::steady_clock::now();
        if (now - last >= std::chrono::milliseconds(33)) {
            esp::Mat4 mv{};
            if (esp::read_view_matrix(proc, offsets, base, mv)) view = mv;
            read_local(proc, offsets, base, local);
            esp::collect_entities(proc, offsets, base, local, entities);
            overlay.update(view, entities);
            last = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    save_settings(settings);
    overlay.stop();
    return 0;
}
