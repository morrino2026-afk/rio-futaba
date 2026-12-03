#pragma once

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "game.hpp"

namespace esp {

struct Settings {
    std::atomic<bool> enabled{true};
    std::atomic<bool> show_boxes{true};
    std::atomic<bool> show_names{true};
    std::atomic<bool> show_distance{true};
};

class Overlay {
public:
    explicit Overlay(Settings& settings) : settings_(settings) {}
    ~Overlay() { stop(); }

    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool start() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &Overlay::wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;

        x_ = GetSystemMetrics(SM_XVIRTUALSCREEN);
        y_ = GetSystemMetrics(SM_YVIRTUALSCREEN);
        w_ = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        h_ = GetSystemMetrics(SM_CYVIRTUALSCREEN);

        // Layered, click-through, always on top, never takes focus.
        hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                                WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                kClass, L"", WS_POPUP, x_, y_, w_, h_,
                                nullptr, nullptr, wc.hInstance, this);
        if (!hwnd_) return false;

        HDC screen = GetDC(nullptr);
        mem_dc_ = CreateCompatibleDC(screen);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w_;
        bi.bmiHeader.biHeight = -h_;   // top-down rows
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        dib_ = CreateDIBSection(mem_dc_, &bi, DIB_RGB_COLORS,
                                reinterpret_cast<void**>(&bits_), nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (!dib_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
            return false;
        }
        old_bmp_ = static_cast<HBITMAP>(SelectObject(mem_dc_, dib_));

        font_ = CreateFontW(15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        SelectObject(mem_dc_, font_);
        SetBkMode(mem_dc_, TRANSPARENT);

        running_ = true;
        thread_ = std::thread(&Overlay::render_loop, this);
        return true;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        if (thread_.joinable()) thread_.join();
        if (mem_dc_) {
            SelectObject(mem_dc_, old_bmp_);
            DeleteObject(dib_);
            DeleteDC(mem_dc_);
            mem_dc_ = nullptr;
            bits_ = nullptr;
        }
        if (font_) {
            DeleteObject(font_);
            font_ = nullptr;
        }
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        UnregisterClassW(kClass, GetModuleHandleW(nullptr));
    }

    void update(const Mat4& view, const std::vector<Entity>& entities) {
        std::lock_guard<std::mutex> lk(mutex_);
        view_ = view;
        entities_ = entities;
    }

    bool running() const { return running_.load(); }

private:
    static constexpr const wchar_t* kClass = L"ofx_esp_overlay_v1";

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_DESTROY) return 0;   // F9 on the main thread does teardown
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void text(int x, int y, const char* s, COLORREF c) {
        SetTextColor(mem_dc_, c);
        TextOutA(mem_dc_, x, y, s, static_cast<int>(std::strlen(s)));
    }

    void rect(int x, int y, int w, int h, COLORREF c) {
        HPEN pen = CreatePen(PS_SOLID, 1, c);
        HGDIOBJ old = SelectObject(mem_dc_, pen);
        SelectObject(mem_dc_, GetStockObject(NULL_BRUSH));
        Rectangle(mem_dc_, x, y, x + w, y + h);
        SelectObject(mem_dc_, old);
        DeleteObject(pen);
    }

    // GDI writes colour but leaves alpha at zero. Promote any drawn pixel to
    // opaque so ULW_ALPHA composites it; untouched pixels stay transparent.
    static void mark_alpha(void* bits, size_t count) {
        uint32_t* px = static_cast<uint32_t*>(bits);
        for (size_t i = 0; i < count; ++i) {
            const uint32_t v = px[i];
            if ((v & 0x00FFFFFFu) != 0u) px[i] = v | 0xFF000000u;
        }
    }

    void frame() {
        if (!mem_dc_ || !bits_) return;
        const size_t count = static_cast<size_t>(w_) * static_cast<size_t>(h_);
        std::memset(bits_, 0, count * 4);

        std::vector<Entity> snapshot;
        Mat4 view{};
        {
            std::lock_guard<std::mutex> lk(mutex_);
            snapshot = entities_;
            view = view_;
        }

        if (settings_.enabled) {
            for (const Entity& e : snapshot) {
                float sx = 0.f, sy = 0.f;
                if (!world_to_screen(view, e.position, sx, sy, w_, h_)) continue;
                if (sx < 0.f || sy < 0.f ||
                    sx > static_cast<float>(w_) || sy > static_cast<float>(h_)) continue;

                float box_h = 140.f / (e.distance + 4.f);
                if (box_h < 8.f) box_h = 8.f;
                if (box_h > 220.f) box_h = 220.f;
                const float box_w = box_h * 0.45f;

                const int left = static_cast<int>(sx - box_w * 0.5f);
                const int top = static_cast<int>(sy - box_h);
                if (settings_.show_boxes)
                    rect(left, top, static_cast<int>(box_w), static_cast<int>(box_h),
                         RGB(0, 230, 255));

                char line[160];
                int y = top - 16;
                if (settings_.show_names && !e.name.empty()) {
                    std::snprintf(line, sizeof(line), "%s", e.name.c_str());
                    text(left, y, line, RGB(255, 120, 220));
                    y -= 16;
                }
                if (settings_.show_distance) {
                    std::snprintf(line, sizeof(line), "%.1f m", e.distance);
                    text(left, y, line, RGB(255, 255, 120));
                }
            }
        }

        int my = 12;
        text(12, my, "ofx esp | genshin", RGB(120, 255, 180)); my += 18;
        text(12, my, settings_.enabled ? "[F1] ESP ON" : "[F1] ESP OFF", RGB(255,255,255)); my += 16;
        text(12, my, settings_.show_boxes ? "[F2] BOXES ON" : "[F2] BOXES OFF", RGB(255,255,255)); my += 16;
        text(12, my, settings_.show_names ? "[F3] NAMES ON" : "[F3] NAMES OFF", RGB(255,255,255)); my += 16;
        text(12, my, settings_.show_distance ? "[F4] DIST ON" : "[F4] DIST OFF", RGB(255,255,255)); my += 16;
        text(12, my, "[F5] SAVE   [F9] EXIT", RGB(255,255,255));

        mark_alpha(bits_, count);

        POINT dst{x_, y_};
        POINT src{0, 0};
        SIZE sz{w_, h_};
        BLENDFUNCTION blend{};
        blend.BlendOp = AC_SRC_OVER;
        blend.BlendFlags = 0;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        UpdateLayeredWindow(hwnd_, nullptr, &dst, &sz, mem_dc_, &src, 0, &blend, ULW_ALPHA);
    }

    void render_loop() {
        while (running_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));   // fixed ~60 Hz tick
            frame();
        }
    }

    Settings& settings_;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex mutex_;
    Mat4 view_{};
    std::vector<Entity> entities_;
    HWND hwnd_ = nullptr;
    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP old_bmp_ = nullptr;
    HFONT font_ = nullptr;
    void* bits_ = nullptr;
    int x_ = 0, y_ = 0, w_ = 0, h_ = 0;
};

} // namespace esp
