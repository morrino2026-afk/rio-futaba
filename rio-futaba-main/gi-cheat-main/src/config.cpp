#include "hack.h"

static std::string CfgPath(const char* path) {
    if (path && *path) return path;
    std::wstring d = ExeDir();
    std::string s(d.begin(), d.end());
    return s + "\\cheat.cfg";
}

bool ConfigLoad(const char* path) {
    std::string p = CfgPath(path);
    auto b = [&](const char* k, bool d) {
        char v[16]{};
        GetPrivateProfileStringA("features", k, d ? "1" : "0", v, sizeof v, p.c_str());
        return std::stoi(v) != 0;
    };
    auto f = [&](const char* k, float d) {
        char v[32]{};
        snprintf(v, sizeof v, "%.3f", d);
        GetPrivateProfileStringA("features", k, v, v, sizeof v, p.c_str());
        return std::stof(v);
    };
    FeatureState& c = g_feat;
    c.esp_enabled = b("esp_enabled", c.esp_enabled);
    c.esp_monster = b("esp_monster", c.esp_monster);
    c.esp_chest   = b("esp_chest", c.esp_chest);
    c.esp_ore     = b("esp_ore", c.esp_ore);
    c.esp_oculi   = b("esp_oculi", c.esp_oculi);
    c.esp_fruit   = b("esp_fruit", c.esp_fruit);
    c.esp_player  = b("esp_player", c.esp_player);
    c.esp_max_dist = f("esp_max_dist", c.esp_max_dist);
    c.loot_enabled = b("loot_enabled", c.loot_enabled);
    c.loot_chest   = b("loot_chest", c.loot_chest);
    c.loot_ore     = b("loot_ore", c.loot_ore);
    c.loot_oculi   = b("loot_oculi", c.loot_oculi);
    c.loot_fruit   = b("loot_fruit", c.loot_fruit);
    c.loot_radius   = f("loot_radius", c.loot_radius);
    c.loot_delay_ms = (int)f("loot_delay_ms", (float)c.loot_delay_ms);
    c.attack_enabled = b("attack_enabled", c.attack_enabled);
    c.attack_radius  = f("attack_radius", c.attack_radius);
    c.speed_on   = b("speed_on", c.speed_on);
    c.speed_mul  = f("speed_mul", c.speed_mul);
    c.fly_on     = b("fly_on", c.fly_on);
    c.fly_speed  = f("fly_speed", c.fly_speed);
    c.noclip_on  = b("noclip_on", c.noclip_on);
    c.damage_on  = b("damage_on", c.damage_on);
    c.damage_mul = f("damage_mul", c.damage_mul);
    return true;
}

bool ConfigSave(const char* path) {
    std::string p = CfgPath(path);
    FeatureState& c = g_feat;
    auto s = [&](const char* k, bool v) {
        WritePrivateProfileStringA("features", k, v ? "1" : "0", p.c_str());
    };
    auto w = [&](const char* k, float v) {
        char b[32]; snprintf(b, sizeof b, "%.3f", v);
        WritePrivateProfileStringA("features", k, b, p.c_str());
    };
    s("esp_enabled", c.esp_enabled); s("esp_monster", c.esp_monster);
    s("esp_chest", c.esp_chest); s("esp_ore", c.esp_ore);
    s("esp_oculi", c.esp_oculi); s("esp_fruit", c.esp_fruit);
    s("esp_player", c.esp_player); w("esp_max_dist", c.esp_max_dist);
    s("loot_enabled", c.loot_enabled); s("loot_chest", c.loot_chest);
    s("loot_ore", c.loot_ore); s("loot_oculi", c.loot_oculi);
    s("loot_fruit", c.loot_fruit); w("loot_radius", c.loot_radius);
    w("loot_delay_ms", (float)c.loot_delay_ms);
    s("attack_enabled", c.attack_enabled); w("attack_radius", c.attack_radius);
    s("speed_on", c.speed_on); w("speed_mul", c.speed_mul);
    s("fly_on", c.fly_on); w("fly_speed", c.fly_speed);
    s("noclip_on", c.noclip_on); s("damage_on", c.damage_on);
    w("damage_mul", c.damage_mul);
    return true;
}
