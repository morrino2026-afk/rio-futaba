// main.cpp — entry point, log, target scan thread and overlay loop.
#include "futaba.h"
#include <cstdarg>

namespace Log {
    static FILE* fp = nullptr;
    static std::mutex mtx;

    static std::string log_path(const char* name) {
        std::wstring dir = ExeDir();
        std::string s(dir.begin(), dir.end());
        s += "\\";
        s += name ? name : "futaba.log";
        return s;
    }

    void init(const char* path) {
        std::lock_guard<std::mutex> lk(mtx);
        if (fp) fclose(fp);
        fp = fopen(log_path(path).c_str(), "w");
    }

    static void write(const char* tag, const char* fmt, va_list ap) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!fp) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        fprintf(fp, "[%02u:%02u:%02u.%03u] [%s] ", st.wHour, st.wMinute,
                st.wSecond, st.wMilliseconds, tag);
        vfprintf(fp, fmt, ap);
        fputc('\n', fp);
        fflush(fp);
    }

    void info(const char* fmt, ...) {
        va_list ap; va_start(ap, fmt); write("INFO", fmt, ap); va_end(ap);
    }
    void warn(const char* fmt, ...) {
        va_list ap; va_start(ap, fmt); write("WARN", fmt, ap); va_end(ap);
    }
    void err(const char* fmt, ...) {
        va_list ap; va_start(ap, fmt); write("ERR ", fmt, ap); va_end(ap);
    }
}

namespace {
    std::atomic<bool> g_appRun{ true };

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
}

namespace App {
    void Quit() { g_appRun.store(false); }
    bool Running() { return g_appRun.load(std::memory_order_relaxed); }
}

namespace {
    void scan_loop() {
        u64 lastProbe = 0;
        u64 lastAttach = 0;
        u64 lastProtect = 0;
        DWORD lastPid = 0;
        bool sawTarget = false;

        while (g_appRun.load(std::memory_order_relaxed)) {
            u64 now = now_ms();

            if (now - lastProtect > 1000) {
                lastProtect = now;
                Protect::Tick();
            }

            // Re-read the process table occasionally so a game restart does not
            // leave us talking to a stale PID.
            if (now - lastProbe > 1000) {
                lastProbe = now;
                Access::Open();
                DWORD pid = Access::Pid();
                if (!pid) {
                    if (lastPid) {
                        lastPid = 0;
                        g_game.moduleBase = 0;
                        g_game.moduleSize = 0;
                        g_game.statics = 0;
                        g_game.em = 0;
                        g_game.localPlayer = 0;
                        g_game.inWorld = false;
                        Log::warn("scan: target exited");
                    }
                    // The cheat only lives while the game lives. Once the
                    // target has been seen, closing the game must fully
                    // terminate futaba — no hidden overlay, no background
                    // process.
                    if (sawTarget) {
                        Log::info("scan: game closed — futaba exit");
                        App::Quit();
                        break;
                    }
                } else if (pid != lastPid) {
                    sawTarget = true;
                    lastPid = pid;
                    g_game.moduleBase = 0;
                    g_game.moduleSize = 0;
                    g_game.statics = 0;
                    g_game.em = 0;
                    g_game.localPlayer = 0;
                    g_game.inWorld = false;
                    g_game.matrixLayout = 0;
                    Log::info("scan: target pid=%lu", pid);
                    if (Game::Attach()) {
                        Game::Refresh(true);
                    } else {
                        Log::warn("scan: attach failed for pid=%lu", pid);
                    }
                }
            }

            if (Access::Ready()) {
                Game::Refresh();   // 60 Hz feed; forces only on attach above
            } else if (now - lastAttach > 2500) {
                lastAttach = now;
                if (Game::Attach()) {
                    lastPid = Access::Pid();
                    Game::Refresh(true);
                } else {
                    Log::warn("scan: waiting for %s", TARGET_EXE);
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDPIAware();
    Log::init("futaba.log");
    Log::info("futaba start");

    std::wstring dir = ExeDir();
    SetCurrentDirectoryW(dir.c_str());

    if (!Drv::EnsureLoaded()) {
        Log::warn("driver unavailable at startup; will retry in scan thread");
    } else {
        Log::info("driver online");
    }

    if (!Overlay::Init(inst)) {
        MessageBoxW(nullptr, L"Could not create the overlay window.\n"
                             L"See futaba.log for details.",
                    L"FUTABA", MB_ICONERROR | MB_OK);
        return 1;
    }

    Console::Start();

    // Auto-disable at launch: the cheat is useless with the AC driver live.
    // Restore is still available through `protect on` for a normal launch.
    {
        std::string msg;
        Protect::Disable(&msg);
        Log::info("startup: %s", msg.c_str());
    }

    std::thread scan(scan_loop);

    while (App::Running() && Overlay::Alive()) {
        if (!Overlay::Frame()) break;
        Sleep(1);
    }

    App::Quit();
    if (scan.joinable()) scan.join();
    Console::Shutdown();

    // Put HoYoProtect back the way it was before futaba started. The game's
    // current session stays AC-free, but the next normal launch is unaffected.
    if (Protect::Disabled()) {
        std::string msg;
        Protect::Restore(&msg);
        Log::info("shutdown: %s", msg.c_str());
    }

    Overlay::Shutdown();
    Access::Close();
    Drv::Close();
    Log::info("futaba exit");
    return 0;
}
