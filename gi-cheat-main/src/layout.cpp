#include "hack.h"
#include <cctype>

static std::string IniPath(const char* path) {
    if (path && *path) return path;
    std::wstring d = ExeDir();
    std::string s(d.begin(), d.end());
    return s + "\\layout.ini";
}

static u64 Num(const char* v) { return strtoull(v, nullptr, 0); }

bool LayoutLoad(const char* path, Layout& o) {
    std::string p = IniPath(path);
    auto get = [&](const char* k, const char* d) {
        char b[128] = {};
        GetPrivateProfileStringA("layout", k, d, b, sizeof b, p.c_str());
        return std::string(b);
    };
    o.absStatics = std::stoi(get("absStatics", "0")) != 0;
    o.flatList   = std::stoi(get("flatList", "0")) != 0;
    o.emPtrRva     = Num(get("emPtrRva", "0").c_str());
    o.camPtrRva    = Num(get("camPtrRva", "0").c_str());
    o.playerPtrRva = Num(get("playerPtrRva", "0").c_str());
    o.emEntityList  = Num(get("emEntityList", "0").c_str());
    o.emEntityCount = Num(get("emEntityCount", "0").c_str());
    o.eType        = Num(get("eType", "0").c_str());
    o.eActive      = Num(get("eActive", "0").c_str());
    o.ePosition    = Num(get("ePosition", "0").c_str());
    o.eName        = Num(get("eName", "0").c_str());
    o.eHealth      = Num(get("eHealth", "0").c_str());
    o.eMaxHealth   = Num(get("eMaxHealth", "0").c_str());
    o.eTransform   = Num(get("eTransform", "0").c_str());
    o.tLocalPosition  = Num(get("tLocalPosition", "0").c_str());
    o.tLocalRotation  = Num(get("tLocalRotation", "0").c_str());
    o.camViewMatrix   = Num(get("camViewMatrix", "0").c_str());
    o.camPosition     = Num(get("camPosition", "0").c_str());
    o.pSpeed       = Num(get("pSpeed", "0").c_str());
    o.pGravity     = Num(get("pGravity", "0").c_str());
    o.pDamageBonus = Num(get("pDamageBonus", "0").c_str());
    o.sLength      = Num(get("sLength", "10").c_str());
    o.sChars       = Num(get("sChars", "14").c_str());
    o.kindPlayer  = (i32)Num(get("kindPlayer", "0").c_str());
    o.kindMonster = (i32)Num(get("kindMonster", "1").c_str());
    o.kindChest   = (i32)Num(get("kindChest", "2").c_str());
    o.kindOre     = (i32)Num(get("kindOre", "3").c_str());
    o.kindOculi   = (i32)Num(get("kindOculi", "4").c_str());
    o.kindFruit   = (i32)Num(get("kindFruit", "5").c_str());
    o.gaBase      = Num(get("gaBase", "0").c_str());
    o.gaSize      = Num(get("gaSize", "0").c_str());
    return true;
}

bool LayoutSave(const char* path, const Layout& l) {
    std::string p = IniPath(path);
    auto set = [&](const char* k, u64 v) {
        char b[64];
        snprintf(b, sizeof b, "0x%llX", (unsigned long long)v);
        WritePrivateProfileStringA("layout", k, b, p.c_str());
    };
    set("absStatics", l.absStatics ? 1 : 0);
    set("flatList", l.flatList ? 1 : 0);
    set("emPtrRva", l.emPtrRva);
    set("camPtrRva", l.camPtrRva);
    set("playerPtrRva", l.playerPtrRva);
    set("emEntityList", l.emEntityList);
    set("emEntityCount", l.emEntityCount);
    set("eType", l.eType);
    set("eActive", l.eActive);
    set("ePosition", l.ePosition);
    set("eName", l.eName);
    set("eHealth", l.eHealth);
    set("eMaxHealth", l.eMaxHealth);
    set("eTransform", l.eTransform);
    set("camViewMatrix", l.camViewMatrix);
    set("camPosition", l.camPosition);
    set("pSpeed", l.pSpeed);
    set("pGravity", l.pGravity);
    set("pDamageBonus", l.pDamageBonus);
    set("gaBase", l.gaBase);
    set("gaSize", l.gaSize);
    return true;
}

void LayoutCheck(const Layout& l) {
    Log::info("layout: entity=%s camera=%s player=%s speed=%s noclip=%s damage=%s",
        l.CanEntityWalk() ? "READY" : "NEEDS offsets",
        l.CanCamera() ? "READY" : "NEEDS offsets",
        l.CanPlayer() ? "READY" : "NEEDS offsets",
        l.CanSpeed() ? "READY" : "NEEDS offsets",
        l.CanNoclip() ? "READY" : "NEEDS offsets",
        l.CanDamage() ? "READY" : "NEEDS offsets");
}
