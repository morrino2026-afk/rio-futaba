// console.cpp — F2 terminal for live orders. No shell, no CreateProcess:
// commands are dispatched in-process so nothing can be spoofed by the game.
#include "futaba.h"
#include "remote.h"
#include <sstream>
#include <cctype>

namespace {
    std::atomic<bool> g_run{ false };
    std::atomic<bool> g_open{ false };
    HANDLE g_in = nullptr;
    HANDLE g_out = nullptr;
    bool   g_ownsConsole = false;
    std::thread g_thread;
    std::thread g_fileThread;
    std::atomic<bool> g_fileRun{ false };
    std::atomic<bool> g_fileStarted{ false };

    void print(const std::string& text) {
        if (g_out && g_out != INVALID_HANDLE_VALUE) {
            std::string line = text;
            if (line.empty() || line.back() != '\n') line += '\n';
            DWORD wrote = 0;
            WriteConsoleA(g_out, line.data(), (DWORD)line.size(), &wrote, nullptr);
        }
        Log::info("terminal: %s", text.c_str());
    }

    std::string lower(std::string s) {
        for (char& c : s) c = (char)tolower((unsigned char)c);
        return s;
    }

    std::string diagnostics() {
        std::vector<Entity> ents;
        Game::Snapshot(ents);
        size_t withPos = 0;
        u32 counts[80]{};
        for (const auto& e : ents) {
            if (e.hasPos) ++withPos;
            if (e.type < 80) ++counts[e.type];
        }
        char buf[1400];
        snprintf(buf, sizeof buf,
                 "inWorld=%d player=0x%llX localId=%u statics=0x%llX "
                 "em=0x%llX entities=%zu withPos=%zu "
                 "cam=(%.1f %.1f %.1f) euler=(%.1f %.1f %.1f) "
                 "matrixValid=%d matrixLayout=%d colMajor=%d overlay=%d "
                 "ticks=%llu",
                 g_game.inWorld ? 1 : 0,
                 (unsigned long long)g_game.localPlayer, g_game.localId,
                 (unsigned long long)g_game.statics, (unsigned long long)g_game.em,
                 ents.size(), withPos,
                 g_game.cameraPos.x, g_game.cameraPos.y, g_game.cameraPos.z,
                 g_game.cameraEuler.x, g_game.cameraEuler.y, g_game.cameraEuler.z,
                 g_game.matrixValid ? 1 : 0, g_game.matrixLayout,
                 g_game.colMajor ? 1 : 0, Overlay::Active() ? 1 : 0,
                 (unsigned long long)Features::Ticks());
        std::string out(buf);
        Vec3 pp = Game::LocalPos();
        char ppbuf[96];
        snprintf(ppbuf, sizeof ppbuf, "\nplayerPos=(%.1f %.1f %.1f)",
                 pp.x, pp.y, pp.z);
        out += ppbuf;
        u64 nok = 0, nfail = 0;
        Game::NudgeStats(&nok, &nfail);
        char nbuf[64];
        snprintf(nbuf, sizeof nbuf, "\nnudge=%llu/%llu",
                 (unsigned long long)nok, (unsigned long long)nfail);
        out += nbuf;
        char bbuf[160];
        snprintf(bbuf, sizeof bbuf,
                 "\nfwd=(%.2f %.2f %.2f) up=(%.2f %.2f %.2f)",
                 g_game.camForward.x, g_game.camForward.y, g_game.camForward.z,
                 g_game.camUp.x, g_game.camUp.y, g_game.camUp.z);
        out += bbuf;
        out += "\ntypes:";
        for (u32 t = 1; t < 80; ++t) {
            if (counts[t]) {
                char part[32];
                snprintf(part, sizeof part, " %u=%u", t, counts[t]);
                out += part;
            }
        }
        return out;
    }

    void run_command(const std::string& raw) {
        std::istringstream in(raw);
        std::string word, arg;
        if (!(in >> word)) return;
        in >> arg;
        word = lower(word);
        arg = lower(arg);

        if (word == "help" || word == "?") {
            print("commands:  status | diag | proj | chest | protect off | protect on | quit");
            print("F2 closes this terminal. 'protect off' kills HoYoKProtect now;");
            print("'protect on' restores the service Start values for next launch.");
        } else if (word == "tp") {
            std::istringstream p(raw);
            std::string skip, sx, sy, sz;
            p >> skip >> sx >> sy >> sz;
            try {
                g_feat.tp_x = std::stof(sx);
                g_feat.tp_y = std::stof(sy);
                g_feat.tp_z = std::stof(sz);
                g_feat.tp_to_coords = true;
                print("tp queued");
            } catch (...) {
                print("tp needs: tp x y z");
            }
        } else if (word == "diag") {
            print(diagnostics());
        } else if (word == "dump") {
            Game::DumpEntities("entities.txt");
            print("dump: entities.txt");
        } else if (word == "move") {
            std::istringstream p(raw);
            std::string skip, sx, sy, sz;
            p >> skip >> sx >> sy >> sz;
            try {
                Vec3 target{ std::stof(sx), std::stof(sy), std::stof(sz) };
                bool ok = Game::SetLocalPos(target);
                print(std::string("move ok=") + (ok ? "1" : "0"));
                print(diagnostics());
            } catch (...) {
                print("move needs: move x y z");
            }
        } else if (word == "proj") {
            std::vector<Entity> ents;
            Game::Snapshot(ents);
            int sw = GetSystemMetrics(SM_CXSCREEN);
            int sh = GetSystemMetrics(SM_CYSCREEN);
            int shown = 0;
            for (const auto& e : ents) {
                if (!e.hasPos || e.isLocal || shown >= 24) continue;
                Vec2 s{};
                bool ok = Game::W2S(e.pos, s, sw, sh);
                print("proj type=" + std::to_string(e.type) +
                      " d=" + std::to_string((int)e.dist) +
                      (ok ? " OK xy=" : " FAIL xy=") +
                      std::to_string((int)s.x) + "," + std::to_string((int)s.y));
                ++shown;
            }
        } else if (word == "ids") {
            std::vector<Entity> ents;
            Game::Snapshot(ents);
            int shown = 0;
            for (const auto& e : ents) {
                if (e.isLocal || shown >= 60) continue;
                print("id type=" + std::to_string(e.type) +
                      " rid=" + std::to_string(e.runtimeId) +
                      " d=" + std::to_string((int)e.dist));
                ++shown;
            }
        } else if (word == "setmodule") {
            g_feat.itemModuleAddr = strtoull(arg.c_str(), nullptr, 0);
            print("itemModule=0x" + std::to_string(g_feat.itemModuleAddr));
        } else if (word == "setpick") {
            g_feat.pickItemOffset = strtoull(arg.c_str(), nullptr, 0);
            print("pickOffset=0x" + std::to_string(g_feat.pickItemOffset));
        } else if (word == "pick") {
            u32 rid = (u32)strtoul(arg.c_str(), nullptr, 0);
            bool ok = (g_feat.itemModuleAddr && g_feat.pickItemOffset)
                ? Remote::CallPickItem(g_game.moduleBase, g_feat.itemModuleAddr,
                                       rid, g_feat.pickItemOffset)
                : false;
            print(std::string("pick rid=") + std::to_string(rid) +
                  (ok ? " ok" : " fail"));
        } else if (word == "god") {
            bool on = arg == "on" || arg == "1" || arg == "true";
            bool off = arg == "off" || arg == "0" || arg == "false";
            if (on || off) {
                g_feat.godMode = on;
                print(std::string("god=") + (on ? "on" : "off"));
            } else {
                print(std::string("god=") + (g_feat.godMode ? "on" : "off") +
                      "  (use: god on|off)");
            }
        } else if (word == "chest") {
            std::vector<Entity> ents;
            Game::Snapshot(ents);
            std::wstring wd = ExeDir();
            std::string path(wd.begin(), wd.end());
            path += "\\chests.txt";
            FILE* f = fopen(path.c_str(), "w");
            if (!f) { print("chest: cannot write chests.txt"); return; }
            int n = 0;
            for (const auto& e : ents) {
                if (e.type != ET_Chest || !e.hasPos) continue;
                fprintf(f, "0x%llX\t%.2f\t%.2f\t%.2f\t%.1f\n",
                        (unsigned long long)e.addr, e.pos.x, e.pos.y, e.pos.z, e.dist);
                ++n;
            }
            fclose(f);
            print("chest: " + std::to_string(n) + " -> chests.txt");
        } else if (word == "fly" || word == "speed" ||
                   word == "loot" || word == "esp") {
            bool on  = arg == "on" || arg == "1" || arg == "true";
            bool off = arg == "off" || arg == "0" || arg == "false";
            if (on || off) {
                bool v = on;
                if (word == "fly") g_feat.fly = v;
                else if (word == "speed") g_feat.speed = v;
                else if (word == "loot") g_feat.auto_loot = v;
                else g_feat.esp = v;
                print(word + "=" + (v ? "on" : "off"));
            } else {
                bool v = word == "fly" ? g_feat.fly
                       : word == "speed" ? g_feat.speed
                       : word == "loot" ? g_feat.auto_loot : g_feat.esp;
                print(word + "=" + (v ? "on" : "off") +
                      "  (use: " + word + " on|off)");
            }
        } else if (word == "status" || word == "drivers" || word == "protect") {
            if (arg == "off" || arg == "disable") {
                std::string msg;
                Protect::Disable(&msg);
                print(msg);
            } else if (arg == "on" || arg == "restore") {
                std::string msg;
                Protect::Restore(&msg);
                print(msg);
            } else {
                print("HoYoProtect status:\n" + Protect::Status());
            }
        } else if (word == "disable" || (word == "ac" && arg == "off")) {
            std::string msg;
            Protect::Disable(&msg);
            print(msg);
        } else if (word == "restore" || (word == "ac" && arg == "on")) {
            std::string msg;
            Protect::Restore(&msg);
            print(msg);
        } else if (word == "quit") {
            print("exiting futaba");
            App::Quit();
        } else if (word == "clear") {
            if (g_out) {
                CONSOLE_SCREEN_BUFFER_INFO csbi{};
                if (GetConsoleScreenBufferInfo(g_out, &csbi)) {
                    DWORD wrote = 0;
                    COORD origin{ 0, 0 };
                    FillConsoleOutputCharacterA(g_out, ' ',
                        csbi.dwSize.X * csbi.dwSize.Y, origin, &wrote);
                    SetConsoleCursorPosition(g_out, origin);
                }
            }
        } else {
            print("unknown command: " + word + "  (type help)");
        }
    }

    void thread_main() {
        char buf[512];
        DWORD got = 0;
        while (g_run.load(std::memory_order_relaxed)) {
            BOOL ok = ReadConsoleA(g_in, buf, (DWORD)sizeof buf - 1, &got, nullptr);
            if (!ok || got == 0) {
                if (!g_run.load(std::memory_order_relaxed)) break;
                continue;   // transient console resize / control event
            }
            buf[got] = '\0';
            std::string line(buf);
            while (!line.empty() &&
                   (line.back() == '\n' || line.back() == '\r')) line.pop_back();
            run_command(line);
        }
    }

    // Commands can also arrive as lines in futaba-commands.txt. This keeps the
    // game focused — write a line from any script and the bench picks it up.
    void file_watch_main() {
        std::wstring path = ExeDir() + L"\\futaba-commands.txt";
        while (g_fileRun.load(std::memory_order_relaxed)) {
            Sleep(250);
            HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) continue;
            DWORD size = GetFileSize(f, nullptr);
            if (size && size <= 8192) {
                std::string raw(size, '\0');
                DWORD got = 0;
                SetFilePointer(f, 0, nullptr, FILE_BEGIN);
                if (ReadFile(f, raw.data(), size, &got, nullptr) && got) {
                    SetFilePointer(f, 0, nullptr, FILE_BEGIN);
                    SetEndOfFile(f);
                    std::istringstream in(raw);
                    std::string line;
                    while (std::getline(in, line)) {
                        while (!line.empty() &&
                               (line.back() == '\r' || line.back() == '\n'))
                            line.pop_back();
                        if (!line.empty()) run_command(line);
                    }
                }
            }
            CloseHandle(f);
        }
    }

    void start_file_channel() {
        if (g_fileStarted.exchange(true)) return;
        g_fileRun = true;
        g_fileThread = std::thread(file_watch_main);
    }
}

bool Console::Start() {
    start_file_channel();
    return true;
}

bool Console::Open() {
    if (g_open.load()) return true;
    g_ownsConsole = AllocConsole() != FALSE;
    if (!g_ownsConsole) {
        // Launched from cmd/powershell: reuse that console instead of dying.
        DWORD err = GetLastError();
        g_in  = GetStdHandle(STD_INPUT_HANDLE);
        g_out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (err != ERROR_ACCESS_DENIED || !g_in || g_in == INVALID_HANDLE_VALUE ||
            !GetConsoleMode(g_in, &mode)) {
            Log::warn("terminal: no console available (%lu)", err);
            g_in = g_out = nullptr;
            return false;
        }
    } else {
        g_out = GetStdHandle(STD_OUTPUT_HANDLE);
        g_in  = GetStdHandle(STD_INPUT_HANDLE);
    }
    if (g_in && g_in != INVALID_HANDLE_VALUE)
        SetConsoleMode(g_in, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                             ENABLE_PROCESSED_INPUT);
    if (g_ownsConsole) SetConsoleTitleA("FUTABA terminal");
    g_run = true;
    g_open = true;
    start_file_channel();
    g_thread = std::thread(thread_main);
    print("FUTABA terminal — type help. F2 closes this window.");
    print(Protect::Status());
    return true;
}

void Console::Shutdown() {
    g_run = false;
    g_fileRun = false;
    g_fileStarted = false;
    if (g_in && g_in != INVALID_HANDLE_VALUE) CancelIoEx(g_in, nullptr);
    if (g_ownsConsole) FreeConsole();
    if (g_thread.joinable()) g_thread.join();
    if (g_fileThread.joinable()) g_fileThread.join();
    g_thread = std::thread();
    g_fileThread = std::thread();
    g_in = nullptr;
    g_out = nullptr;
    g_open = false;
    g_ownsConsole = false;
}

void Console::Toggle() {
    if (g_open.load()) Shutdown();
    else Open();
}

bool Console::IsOpen() { return g_open.load(); }
