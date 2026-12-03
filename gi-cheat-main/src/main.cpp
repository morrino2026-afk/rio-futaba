#include "hack.h"

Layout g_layout;
FeatureState g_feat;

namespace Log {
static FILE* fp = nullptr;
static std::mutex mtx;
void init(const char* path) {
    std::wstring d = ExeDir();
    std::string s(d.begin(), d.end());
    s += "\\";
    s += path ? path : "hack.log";
    if (fp) fclose(fp);
    fp = fopen(s.c_str(), "w");
}
static void write(const char* tag, const char* fmt, va_list ap) {
    std::lock_guard<std::mutex> g(mtx);
    if (!fp) return;
    fprintf(fp, "[%s] ", tag);
    vfprintf(fp, fmt, ap);
    fputc('\n', fp);
    fflush(fp);
}
void info(const char* fmt, ...) { va_list ap; va_start(ap, fmt); write("INFO", fmt, ap); va_end(ap); }
void warn(const char* fmt, ...) { va_list ap; va_start(ap, fmt); write("WARN", fmt, ap); va_end(ap); }
void err (const char* fmt, ...) { va_list ap; va_start(ap, fmt); write("ERR ", fmt, ap); va_end(ap); }
}

static bool auto_init(uptr base, uptr size) {
    if (!g_layout.NeedsResolve()) {
        Access::SetStringOffsets(g_layout.sLength, g_layout.sChars);
        return true;
    }
    if (!IL2CPP::Ready()) IL2CPP::Init();
    if (IL2CPP::Ready()) {
        IL2CPP::AutoResolveLayout(base, size, g_layout);
        LayoutSave("layout.ini", g_layout);
    }
    Access::SetStringOffsets(g_layout.sLength, g_layout.sChars);
    return !g_layout.NeedsResolve();
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    Log::init("hack.log");
    LayoutLoad("layout.ini", g_layout);
    ConfigLoad("cheat.cfg");
    Log::info("hack start");

    // Ring0 is the only backend that survives HoYoKProtect's handle stripping.
    // EnsureLoaded opens an existing device or installs kmem.sys via NtLoadDriver.
    // Without this call Drv::Ready() is always false and Access falls back to
    // OpenProcess, which the AC strips to a read-only handle.
    if (!Drv::EnsureLoaded()) {
        Log::warn("drv: kmem.sys unavailable — user-mode fallback will be stripped");
    } else {
        Log::info("drv: kmem.sys online, ring0 reads enabled");
    }
    if (!Access::Open()) { Log::err("cannot attach target"); return 1; }
    Log::info("access: backend=%s", Access::UsingDriver() ? "ring0/kmem.sys" : "user/OpenProcess");

    uptr base = g_layout.gaBase;
    uptr size = g_layout.gaSize;
    if (!base || !size) Access::Module(TARGET_DLL, &base, &size);
    if (!base || !size) {
        // 7.x links the il2cpp runtime into the game exe; there is no
        // GameAssembly.dll image to find. Same code, different container.
        static const char* kCandidates[] = {
            TARGET_EXE, "UnityPlayer.dll", "mhypbase.dll", "GameAssembly.dll"
        };
        for (const char* name : kCandidates) {
            uptr b = 0, s = 0;
            if (Access::Module(name, &b, &s) && b && s) {
                Log::info("module: %s @ 0x%llX (%llu MB)", name,
                          (unsigned long long)b, (unsigned long long)(s >> 20));
                if (!base || !size) { base = b; size = s; }
            } else {
                Log::info("module: %s not found", name);
            }
        }
    }
    if (IL2CPP::Ready() && (!base || !size)) {
        base = IL2CPP::ImageBase(); size = IL2CPP::ImageSize();
    }
    Log::info("target pid=%lu base=0x%llX size=%llu", Access::Pid(),
              (unsigned long long)base, (unsigned long long)size);

    std::atomic<bool> done{ false };
    std::thread init([&]() { done.store(auto_init(base, size)); });
    init.detach();

    if (!Overlay::Init(inst)) { Log::err("overlay init failed"); return 2; }
    Overlay::SetInitDone(&done);

    std::vector<Entity> ents;
    while (Overlay::Alive()) {
        if (done.load()) Entities::Refresh(ents, base);
        Features::Tick(ents, base, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        if (!Overlay::Frame(ents, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN))) break;
        Sleep(10);
    }
    Features::RestoreAll(base);
    ConfigSave("cheat.cfg");
    Overlay::Shutdown();
    Access::Close();
    Log::info("clean exit");
    return 0;
}
