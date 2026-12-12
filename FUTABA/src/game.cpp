// game.cpp — module/manager discovery, entity walk, world-to-screen, writes.
#include "futaba.h"
#include <unordered_map>
#include <unordered_set>
#include <cstring>

GameState g_game;

namespace {
    std::mutex g_entMutex;
    std::atomic<u64> g_nudgeOk{ 0 };
    std::atomic<u64> g_nudgeFail{ 0 };
    std::unordered_map<uptr, uptr> g_posField;   // native transform -> local position Vec3

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    u64  rd64(uptr addr) { u64 v = 0; Access::Read(addr, &v); return v; }
    u32  rd32(uptr addr) { u32 v = 0; Access::Read(addr, &v); return v; }

    bool plausible_pos(const Vec3& v);

    // 7.2 moved the entity dictionary around between scenes. When the typed
    // dict read yields nothing, brute-force the EntityManager neighbourhood
    // for pointers that actually look like live entities (type + world pos).
    void scan_entity_region(uptr start, u32 size, std::vector<uptr>& addrs,
                            std::unordered_set<uptr>& seen) {
        if (!start || size < 8) return;
        std::vector<u8> raw(size);
        if (!Access::ReadBuf(start, raw.data(), raw.size())) return;
        for (size_t o = 0; o + 8 <= raw.size(); o += 8) {
            uptr p = 0;
            std::memcpy(&p, raw.data() + o, sizeof p);
            if (p < 0x10000000000ull || p > 0x7FFFFFFFFFFFull) continue;
            if (seen.count(p)) continue;
            u8 buf[0x530];
            if (!Access::ReadBuf(p, buf, sizeof buf)) continue;
            u32 type = *reinterpret_cast<u32*>(buf + Off::kEntityType);
            if (!type || type > 100) continue;
            u32 runtimeId = *reinterpret_cast<u32*>(buf + 0x34C);
            if (!runtimeId) continue;
            bool have = false;
            Vec3 p1 = *reinterpret_cast<Vec3*>(buf + Off::kWorldPosAlt);
            if (plausible_pos(p1)) have = true;
            if (!have) {
                Vec3 p2 = *reinterpret_cast<Vec3*>(buf + Off::kWorldPos);
                if (plausible_pos(p2)) have = true;
            }
            if (!have) {
                Vec3 p3 = *reinterpret_cast<Vec3*>(buf + 0x49c);
                if (plausible_pos(p3)) have = true;
            }
            if (!have) continue;
            seen.insert(p);
            addrs.push_back(p);
        }
    }

    std::string class_name(uptr klass, std::unordered_map<uptr, std::string>& cache) {
        if (!klass) return {};
        auto it = cache.find(klass);
        if (it != cache.end()) return it->second;
        std::string ns, nm;
        uptr nsp = rd64(klass + 0x18);
        uptr nmp = rd64(klass + 0x10);
        Access::ReadString(nmp, nm, 64);
        Access::ReadString(nsp, ns, 64);
        std::string full = ns.empty() ? nm : (ns + "." + nm);
        cache.emplace(klass, full);
        return full;
    }

    bool plausible_pos(const Vec3& v) {
        if (!v.finite()) return false;
        if (fabsf(v.x) > 200000.f || fabsf(v.y) > 200000.f || fabsf(v.z) > 200000.f)
            return false;
        if (v.len2() < 0.01f) return false;
        return true;
    }

    bool read_cached_pos(uptr addr, Vec3& out) {
        if (Access::ReadVec3(addr + Off::kWorldPosAlt, &out) && plausible_pos(out))
            return true;
        return Access::ReadVec3(addr + Off::kWorldPos, &out) && plausible_pos(out);
    }

    // Self-calibrating transform write. The hard-coded hierarchy/index path
    // below is one Unity layout; when it is wrong the physics tick restores
    // the position and fly/teleport look dead. Find the actual Vec3 by
    // matching the live cached position inside the native transform once,
    // then reuse that address for every later write.
    uptr find_pos_field(uptr native, const Vec3& expected) {
        if (!native || !expected.finite()) return 0;
        auto it = g_posField.find(native);
        if (it != g_posField.end()) return it->second;
        u8 buf[0x40]{};
        for (uptr off = 0; off + 12 <= 0x300; off += 4) {
            if (!Access::ReadBuf(native + off, buf, 12)) continue;
            Vec3 v{};
            memcpy(&v, buf, sizeof v);
            if (!v.finite()) continue;
            if (fabsf(v.x - expected.x) < 0.35f &&
                fabsf(v.y - expected.y) < 0.35f &&
                fabsf(v.z - expected.z) < 0.35f) {
                g_posField.emplace(native, native + off);
                return native + off;
            }
        }
        return 0;
    }

    // The cached +0x354/+0x4D0 fields are only shadows: the physics tick
    // overwrites them from the Unity transform. Nudging the transform's local
    // position by the same delta keeps the write alive through that tick.
    // Bounded to 200 m of world delta. The local vector is small (the parent
    // holds the translation), so a raw delta is safe for teleports too; the
    // cap only stops a garbage world position from corrupting the hierarchy.
    bool nudge_transform(uptr addr, const Vec3& cur, const Vec3& delta) {
        auto fail = []() -> bool { ++g_nudgeFail; return false; };
        if (!addr || delta.len2() < 1e-8f || delta.len2() > 40000.f) return fail();
        uptr tr = rd64(addr + Off::kTransform);
        if (!tr) return fail();
        Vec3 local{};
        if (!Game::ReadTransformPos(tr, local, &cur) || !local.finite()) return fail();
        if (fabsf(local.x) > 50000.f || fabsf(local.y) > 50000.f ||
            fabsf(local.z) > 50000.f) return fail();
        Vec3 next = local + delta;
        if (!next.finite() || next.len2() > 2.5e9f) return fail();
        bool ok = Game::WriteTransformPos(tr, next);
        if (ok) ++g_nudgeOk; else ++g_nudgeFail;
        return ok;
    }
}

Vec3 Game::LocalPos() {
    if (!g_game.localPlayer) return {};
    Vec3 p{};
    
    // 1. Đọc vị trí từ chính Entity của Player
    if (Access::ReadVec3(g_game.localPlayer + Off::kWorldPosAlt, &p) && plausible_pos(p))
        return p;
    if (Access::ReadVec3(g_game.localPlayer + Off::kWorldPos, &p) && plausible_pos(p))
        return p;
        
    // 2. Nếu Entity lỗi, fallback đọc thẳng từ Camera (vì camera luôn bám theo player)
    if (plausible_pos(g_game.cameraPos)) {
        return g_game.cameraPos;
    }
    
    return {};
}

bool Game::ReadTransformPos(uptr transform, Vec3& out, const Vec3* expected) {
    if (!transform) return false;
    uptr native = rd64(transform + 0x10);
    if (!native) return false;

    // Prefer the field discovered from the live cached position.
    Vec3 exp{};
    if (!expected) {
        expected = &exp;
        if (!g_game.localPlayer || !read_cached_pos(g_game.localPlayer, exp))
            expected = nullptr;
    }
    if (expected) {
        uptr field = find_pos_field(native, *expected);
        if (field && Access::ReadVec3(field, &out) && out.finite()) return true;
    }

    // local position array: [native+0x48] -> hierarchy; [hierarchy+8] -> data;
    // index at native+0x50; vector at data + index*0x30.
    u8 hdr[0x18]{};
    if (!Access::ReadBuf(native + 0x48, hdr, sizeof hdr)) return false;
    uptr hierarchy = *reinterpret_cast<uptr*>(hdr + 0);
    u32  index     = *reinterpret_cast<u32*>(hdr + 8);
    if (!hierarchy) return false;
    uptr data = rd64(hierarchy + 8);
    if (!data) return false;
    return Access::ReadVec3(data + (uptr)index * 0x30, &out);
}

bool Game::WriteTransformPos(uptr transform, const Vec3& p) {
    if (!transform || !p.finite()) return false;
    uptr native = rd64(transform + 0x10);
    if (!native) return false;

    auto it = g_posField.find(native);
    if (it != g_posField.end() && it->second &&
        Access::WriteVec3(it->second, p))
        return true;

    u8 hdr[0x18]{};
    if (!Access::ReadBuf(native + 0x48, hdr, sizeof hdr)) return false;
    uptr hierarchy = *reinterpret_cast<uptr*>(hdr + 0);
    u32  index     = *reinterpret_cast<u32*>(hdr + 8);
    if (!hierarchy) return false;
    uptr data = rd64(hierarchy + 8);
    if (!data) return false;
    return Access::WriteVec3(data + (uptr)index * 0x30, p);
}

uptr Game::ResolveTransform(uptr entity, Vec3* posOut) {
    if (!entity) return 0;
    uptr transform = rd64(entity + Off::kTransform);
    if (transform && posOut) ReadTransformPos(transform, *posOut);
    return transform;
}

bool Game::SetLocalPos(const Vec3& p) {
    if (!g_game.localPlayer) return false;
    Vec3 cur{};
    Vec3 delta{};
    if (read_cached_pos(g_game.localPlayer, cur)) delta = p - cur;
    bool ok = Access::WriteVec3(g_game.localPlayer + Off::kWorldPos, p);
    ok = Access::WriteVec3(g_game.localPlayer + Off::kWorldPosAlt, p) && ok;
    if (ok) nudge_transform(g_game.localPlayer, cur, delta);
    return ok;
}

bool Game::TeleportTo(const Vec3& p) {
    return SetLocalPos(p);
}

void Game::ClearTransformCache(uptr addr) {
    if (!addr) return;
    uptr tr = rd64(addr + Off::kTransform);
    if (!tr) return;
    uptr native = rd64(tr + 0x10);
    if (native) g_posField.erase(native);
}

bool Game::NudgeLocal(uptr addr, const Vec3& delta) {
    return nudge_transform(addr, Game::LocalPos(), delta);
}

bool Game::KeepAlive() {
    if (!g_game.localPlayer) return false;
    u8 buf[0x530]{};
    if (!Access::ReadBuf(g_game.localPlayer, buf, sizeof buf)) return false;

    // CombatProperty uses SafeFloat (two qwords XOR-encoded). Find the
    // current/max HP pair by decoding each qword pair as a float.
    uptr hpOff = 0, maxOff = 0;
    float hp = 0.f, maxHp = 0.f;
    for (size_t off = 0; off + 16 <= sizeof buf; off += 8) {
        uint64_t a = 0, b = 0;
        memcpy(&a, buf + off, 8);
        memcpy(&b, buf + off + 8, 8);
        uint32_t bits = (uint32_t)(a ^ b);
        float v = 0.f;
        memcpy(&v, &bits, 4);
        if (!std::isfinite(v) || v <= 1.f || v > 100000.f) continue;
        for (size_t off2 = off + 16; off2 + 16 <= sizeof buf; off2 += 8) {
            uint64_t c = 0, d = 0;
            memcpy(&c, buf + off2, 8);
            memcpy(&d, buf + off2 + 8, 8);
            uint32_t bits2 = (uint32_t)(c ^ d);
            float m = 0.f;
            memcpy(&m, &bits2, 4);
            if (!std::isfinite(m) || m <= v || m > 100000.f) continue;
            float ratio = m / v;
            if (ratio < 1.05f || ratio > 20.f) continue;
            if (m < 100.f || m > 20000.f) continue;
            if (maxOff == 0 || m < maxHp) {
                hpOff = off; maxOff = off2;
                hp = v; maxHp = m;
            }
        }
    }
    bool plain = false;
    if (!maxOff) {
        // Fallback: some versions store plain adjacent floats.
        Vec3 lp = Game::LocalPos();
        Vec3 cp = g_game.cameraPos;
        auto near_pos = [&](float v) {
            return fabsf(v - lp.x) < 0.5f || fabsf(v - lp.y) < 0.5f ||
                   fabsf(v - lp.z) < 0.5f || fabsf(v - cp.x) < 0.5f ||
                   fabsf(v - cp.y) < 0.5f || fabsf(v - cp.z) < 0.5f;
        };
        float bestM = 0.f;
        for (size_t off = 0; off + 8 <= sizeof buf; off += 4) {
            float v = 0.f, m = 0.f;
            memcpy(&v, buf + off, 4);
            memcpy(&m, buf + off + 4, 4);
            if (!std::isfinite(v) || !std::isfinite(m)) continue;
            if (v <= 1.f || m <= v || m > 20000.f) continue;
            float ratio = m / v;
            if (ratio < 1.05f || ratio > 20.f) continue;
            if (near_pos(v) || near_pos(m)) continue;
            if (m > bestM) {
                bestM = m;
                hpOff = off;
                maxOff = off + 4;
                hp = v;
                maxHp = m;
                plain = true;
            }
        }
    }
    if (!maxOff) {
        static u64 lastWarn = 0;
        u64 t = now_ms();
        if (t - lastWarn > 5000) {
            lastWarn = t;
            Log::warn("god: HP pair not found");
        }
        return false;
    }

    static uptr cachedHp = 0, cachedMax = 0;
    static float cachedVal = 0.f;
    if (cachedHp != hpOff || cachedMax != maxOff || fabsf(cachedVal - maxHp) > 1.f) {
        cachedHp = hpOff; cachedMax = maxOff; cachedVal = maxHp;
        Log::info("god: HP %.0f/%.0f at 0x%llX/0x%llX",
                  hp, maxHp, (unsigned long long)hpOff,
                  (unsigned long long)maxOff);
    }

    bool ok = false;
    if (plain) {
        ok = Access::WriteBuf(g_game.localPlayer + hpOff, &maxHp, 4);
        ok = Access::WriteBuf(g_game.localPlayer + maxOff, &maxHp, 4) && ok;
    } else {
        uint64_t b = 0, d = 0;
        memcpy(&b, buf + hpOff + 8, 8);
        memcpy(&d, buf + maxOff + 8, 8);
        uint32_t bits = 0;
        memcpy(&bits, &maxHp, 4);
        uint64_t encoded = ((uint64_t)b & 0xFFFFFFFF00000000ull) | (uint64_t)(b ^ bits);
        uint64_t encoded2 = ((uint64_t)d & 0xFFFFFFFF00000000ull) | (uint64_t)(d ^ bits);
        ok = Access::WriteBuf(g_game.localPlayer + hpOff, &encoded, 8);
        ok = Access::WriteBuf(g_game.localPlayer + maxOff, &encoded2, 8) && ok;
    }
    return ok;
}

bool Game::MoveEntity(uptr addr, const Vec3& target) {
    if (!addr) return false;
    Vec3 cur{};
    if (!read_cached_pos(addr, cur)) return false;
    Vec3 delta = target - cur;
    if (!delta.finite() || delta.len2() > 40000.f) return false;
    bool ok = Access::WriteVec3(addr + Off::kWorldPosAlt, target);
    ok = Access::WriteVec3(addr + Off::kWorldPos, target) && ok;
    if (ok) nudge_transform(addr, cur, delta);
    return ok;
}

bool Game::FindNearest(u32 typeMask, f32 maxDist, Entity& out) {
    std::lock_guard<std::mutex> lk(g_entMutex);
    bool found = false;
    f32 bd = maxDist;
    Vec3 lp = LocalPos();
    for (auto& e : g_game.entities) {
        if (e.isLocal || !e.hasPos) continue;
        if (e.type >= 32 || !(typeMask & (1u << e.type))) continue;
        f32 d = lp.len2() > 0 ? e.pos.dist(lp) : e.dist;
        if (d < bd) { bd = d; out = e; found = true; }
    }
    return found;
}

bool Game::Attach() {
    if (!Drv::EnsureLoaded()) {
        Log::warn("attach: driver unavailable");
        return false;
    }
    if (!Access::Open()) {
        Log::warn("attach: target process not found");
        return false;
    }
    if (!Access::Module(TARGET_EXE, &g_game.moduleBase, &g_game.moduleSize)) {
        Log::warn("attach: module lookup failed");
        return false;
    }
    Log::info("attach: pid=%lu base=0x%llX size=0x%llX", Access::Pid(),
              (unsigned long long)g_game.moduleBase,
              (unsigned long long)g_game.moduleSize);
    return true;
}

void Game::Detach() {
    Access::Close();
}

void Game::Refresh(bool force) {
    if (!Access::Ready()) return;

    u64 now = now_ms();
    if (!force && now - g_game.lastRefreshMs < 16) return;   // 60 Hz entity feed
    g_game.lastRefreshMs = now;

    if (!g_game.moduleBase) {
        if (!Access::Module(TARGET_EXE, &g_game.moduleBase, &g_game.moduleSize))
            return;
    }

    uptr statics = rd64(g_game.moduleBase + Off::kGlobalSlot);
    g_game.statics = statics;
    if (!statics) { g_game.inWorld = false; return; }

    uptr em = rd64(statics + Off::kEntityManager);
    if (em != g_game.em) g_posField.clear();   // scene/game restart: native pointers moved
    g_game.em = em;
    if (!em) { g_game.inWorld = false; g_game.localPlayer = 0; return; }

    g_game.localId = rd32(em + Off::kLocalAvatarId);

    Vec3 camPos{}, camEuler{};
    Access::ReadVec3(g_game.moduleBase + Off::kCameraPos, &camPos);
    Access::ReadVec3(g_game.moduleBase + Off::kCameraEuler, &camEuler);
    Vec3 camEntityPos{};
    uptr camEnt = rd64(em + Off::kCameraEntity);
    Access::ReadVec3(camEnt + Off::kWorldPosAlt, &camEntityPos);
    if (camEntityPos.finite() && camEntityPos.len2() > 0.01f) camPos = camEntityPos;
    Vec3 emCam{};
    Access::ReadVec3(em + Off::kCameraPosEM, &emCam);
    if (!camPos.finite() || camPos.len2() < 0.01f) camPos = emCam;
    g_game.cameraPos = camPos;
    g_game.cameraEuler = camEuler;

    // Live dump proved it: camera entity +0x3C8 is FORWARD (it points from
    // the camera to the player, including pitch) and +0x3D8 is UP. Deriving
    // forward from a cross product rotated the movement axis by ~90 degrees.
    Vec3 cf{}, cu{};
    Access::ReadVec3(camEnt + 0x3C8, &cf);
    Access::ReadVec3(camEnt + 0x3D8, &cu);
    // The live dump's euler is 0, so there is no yaw to tell which way the
    // stored forward points. Orient it against the camera->player vector;
    // a reversed forward makes every W2S depth test fail and ESP draws nothing.
    Vec3 toPlayer = LocalPos() - camPos;
    auto camdot = [](const Vec3& a, const Vec3& b) {
        return a.x*b.x + a.y*b.y + a.z*b.z;
    };
    if (cf.finite() && cu.finite() && cf.len2() > 0.5f && cu.len2() > 0.5f) {
        if (toPlayer.len2() > 0.01f && camdot(cf, toPlayer) < 0.f)
            cf = cf * -1.f;
        g_game.camForward = cf;
        g_game.camUp = cu;
        g_game.camRight = {
            cu.y * cf.z - cu.z * cf.y,
            cu.z * cf.x - cu.x * cf.z,
            cu.x * cf.y - cu.y * cf.x
        };
    } else {
        g_game.camForward = LocalPos() - camPos;
        g_game.camUp = { 0.f, 1.f, 0.f };
        g_game.camRight = { 1.f, 0.f, 0.f };
    }

    Mat4 mat{};
    g_game.matrixValid = false;
    if (Access::ReadBuf(em + Off::kViewProjection, &mat, sizeof mat)) {
        g_game.viewProj = mat;
        bool sane = std::isfinite(mat.m[15]) && fabsf(mat.m[15]) > 0.0001f;
        f32 sum = 0;
        for (f32 v : mat.m) sum += fabsf(v);
        g_game.matrixValid = sane && sum > 0.001f;
    }

    // Pick the matrix layout that puts the local player near screen centre.
    if (g_game.matrixValid && g_game.matrixLayout == 0) {
        Vec3 probe{};
        bool haveProbe = false;
        if (g_game.localPlayer) {
            Vec3 p{};
            if (Access::ReadVec3(g_game.localPlayer + Off::kWorldPos, &p) && plausible_pos(p)) {
                probe = p;
                haveProbe = true;
            }
        }
        if (haveProbe) {
            auto score = [&](bool col) -> f32 {
                const Mat4& m = g_game.viewProj;
                f32 cx, cy, cw;
                if (col) {
                    cx = m.m[0]*probe.x + m.m[4]*probe.y + m.m[8]*probe.z  + m.m[12];
                    cy = m.m[1]*probe.x + m.m[5]*probe.y + m.m[9]*probe.z  + m.m[13];
                    cw = m.m[3]*probe.x + m.m[7]*probe.y + m.m[11]*probe.z + m.m[15];
                } else {
                    cx = m.m[0]*probe.x + m.m[1]*probe.y + m.m[2]*probe.z  + m.m[3];
                    cy = m.m[4]*probe.x + m.m[5]*probe.y + m.m[6]*probe.z  + m.m[7];
                    cw = m.m[12]*probe.x + m.m[13]*probe.y + m.m[14]*probe.z + m.m[15];
                }
                if (cw <= 0.0001f || !std::isfinite(cw)) return 1e9f;
                f32 nx = cx / cw, ny = cy / cw;
                if (!std::isfinite(nx) || !std::isfinite(ny)) return 1e9f;
                if (fabsf(nx) > 1.2f || fabsf(ny) > 1.2f) return 1e8f;
                return fabsf(nx) + fabsf(ny + 0.15f) * 0.5f;
            };
            g_game.colMajor = score(true) <= score(false);
        }
    }

    // Entity map: the live world dictionary sits at em+0x130 in 7.2. The old
    // em+0x28 dictionary only carries the two avatars — reading it made ESP
    // show nothing but YOU. Keep it as a fallback for earlier builds.
    uptr player = 0;
    std::vector<uptr> addrs;
    const uptr dictOffsets[] = { Off::kEntityDict, Off::kEntityDictAlt };
    for (uptr off : dictOffsets) {
        uptr dict = rd64(em + off);
        uptr entries = dict ? rd64(dict + 0x30) : 0;
        u32 dictCount = entries ? rd32(entries + 0x18) : 0;
        if (dictCount > 100000) dictCount = 0;

        std::vector<u8> raw;
        if (dictCount) {
            raw.resize((size_t)dictCount * 0x18);
            Access::ReadBuf(entries + 0x20, raw.data(), raw.size());
        }

        std::vector<uptr> got;
        got.reserve(dictCount);
        uptr gotPlayer = 0;
        for (u32 i = 0; i < dictCount; ++i) {
            const u8* e = raw.data() + (size_t)i * 0x18;
            i32 hash = *reinterpret_cast<const i32*>(e);
            if (hash < 0) continue;
            u32 key = *reinterpret_cast<const u32*>(e + 0x8);
            uptr val = *reinterpret_cast<const u64*>(e + 0x10);
            if (!val) continue;
            got.push_back(val);
            if (key == g_game.localId) gotPlayer = val;
        }
        // The small dictionary still carries the runtime-id -> avatar map.
        // Keep its player hit even when the big dictionary wins the entity
        // list — character switches change that id.
        if (gotPlayer) player = gotPlayer;
        if (got.size() > addrs.size()) addrs = std::move(got);
        // Do not break here: the small dictionary is scanned second and is
        // the one that still maps localId -> avatar after a character switch.
    }
    // The live dictionary keys avatars by a different runtime id, so the
    // em+0x268 key match is not always present. Resolve the local player
    // below from the avatar nearest the camera and fix isLocal afterwards.

    // The dictionary can still return pointers after a scene switch while
    // those pointers no longer carry an entity type. Validate before trusting
    // it; otherwise fall back to scanning the manager neighbourhood.
    bool dictGood = false;
    for (size_t i = 0; i < addrs.size() && i < 8; ++i) {
        u32 t = rd32(addrs[i] + Off::kEntityType);
        if (t && t <= 100) { dictGood = true; break; }
    }
    if (!dictGood) {
        std::unordered_set<uptr> seen;
        scan_entity_region(em + Off::kEntityList, 0x20000, addrs, seen);
        scan_entity_region(em + Off::kEntityDict, 0x20000, addrs, seen);
        uptr a18 = rd64(em + Off::kEntityList);
        uptr a130 = rd64(em + Off::kEntityDict);
        if (a18)  scan_entity_region(a18,  0x20000, addrs, seen);
        if (a130) scan_entity_region(a130, 0x20000, addrs, seen);
        static u32 lastFound = 0;
        if ((u32)addrs.size() != lastFound) {
            lastFound = (u32)addrs.size();
            Log::info("scan: brute force found %u entities", lastFound);
        }
    }
    if (addrs.empty()) { g_game.inWorld = true; return; }

    {   // the two dict paths can overlap
        std::unordered_set<uptr> seen;
        seen.reserve(addrs.size());
        std::vector<uptr> uniq;
        uniq.reserve(addrs.size());
        for (uptr a : addrs) if (a && seen.insert(a).second) uniq.push_back(a);
        addrs = std::move(uniq);
    }

    Vec3 lp = LocalPos();
    if (!g_game.haveSafe && lp.len2() > 0.01f) {
        g_game.safePos = lp;
        g_game.haveSafe = true;
        Log::info("safe position captured: (%.2f, %.2f, %.2f)", lp.x, lp.y, lp.z);
    }
    std::vector<Entity> out;
    out.reserve(addrs.size());
    std::unordered_map<uptr, std::string> nameCache;

    static u8 buf[0x530];
    for (size_t i = 0; i < addrs.size(); ++i) {
        uptr addr = addrs[i];
        if (!addr) continue;
        if (!Access::ReadBuf(addr, buf, sizeof buf)) continue;

        u32 type = *reinterpret_cast<u32*>(buf + Off::kEntityType);
        if (type == 0 || type > 100) continue;

        Entity e{};
        e.addr = addr;
        e.type = type;
        e.configId = *reinterpret_cast<u32*>(buf + Off::kConfigId);
        e.runtimeId = *reinterpret_cast<u32*>(buf + 0x34C);
        uptr klass = *reinterpret_cast<uptr*>(buf);
        e.cls = class_name(klass, nameCache);
        e.isLocal = (addr == player);

        Vec3 p{};
        bool have = false;
        // +0x4D0 is the live world-space position; +0x354 is a cached copy.
        p = *reinterpret_cast<Vec3*>(buf + Off::kWorldPosAlt);
        have = plausible_pos(p);
        if (!have) {
            p = *reinterpret_cast<Vec3*>(buf + Off::kWorldPos);
            have = plausible_pos(p);
        }
        if (!have) {
            Vec3 cand = *reinterpret_cast<Vec3*>(buf + 0x49c);
            if (plausible_pos(cand)) { p = cand; have = true; }
        }
        if (!have && klass) {
            Vec3 tp{};
            uptr tr = rd64(addr + Off::kTransform);
            if (tr && ReadTransformPos(tr, tp) && plausible_pos(tp)) {
                p = tp; have = true;
            }
        }
        e.pos = p;
        e.hasPos = have;
        e.dist = (have && lp.len2() > 0) ? p.dist(lp) : 0.f;
        out.push_back(std::move(e));
    }

    if (!player) {   // only fall back when the key match did not resolve
        f32 best = 1e9f;
        uptr bestAddr = 0;
        for (const auto& e : out) {
            if (e.type != ET_Avatar) continue;
            // The key match often misses after a character switch. Pick the
            // nearest avatar regardless of distance — there are only a few.
            Vec3 p = e.hasPos ? e.pos : Vec3{};
            if (!p.finite() || p.len2() < 0.01f) {
                Vec3 fresh{};
                if (read_cached_pos(e.addr, fresh)) p = fresh;
            }
            f32 d = (p.finite() && p.len2() > 0.01f)
                  ? p.dist(g_game.cameraPos) : 1e8f;
            if (d < best) { best = d; bestAddr = e.addr; }
        }
        player = bestAddr;
    }
    for (auto& e : out) e.isLocal = (e.addr == player);
    g_game.localPlayer = player;

        // ===== BẮT ĐẦU FIX CACHE =====
    {
        std::lock_guard<std::mutex> lk(g_entMutex);
        u64 now_ms_val = now_ms();

        for (auto& e : out) {
            g_game.entityCache[e.addr] = {e, now_ms_val};
        }

        for (auto it = g_game.entityCache.begin(); it != g_game.entityCache.end(); ) {
            if (now_ms_val - it->second.lastSeenMs > 3000) {
                it = g_game.entityCache.erase(it);
            } else {
                ++it;
            }
        }

        g_game.entities.clear();
        for (auto& pair : g_game.entityCache) {
            g_game.entities.push_back(pair.second.ent);
        }
    }
    // ===== KẾT THÚC FIX CACHE =====
    
    g_game.inWorld = true;
}

void Game::Snapshot(std::vector<Entity>& out) {
    std::lock_guard<std::mutex> lk(g_entMutex);
    out = g_game.entities;
}

void Game::DumpEntities(const char* path) {
    std::wstring dir = ExeDir();
    std::string full(dir.begin(), dir.end());
    full += "\\";
    full += path ? path : "entities.txt";
    FILE* fp = fopen(full.c_str(), "w");
    if (!fp) return;
    std::lock_guard<std::mutex> lk(g_entMutex);
    fprintf(fp, "# localId=%u player=0x%llX camera=(%.2f %.2f %.2f) euler=(%.2f %.2f %.2f) col=%d\n",
            g_game.localId, (unsigned long long)g_game.localPlayer,
            g_game.cameraPos.x, g_game.cameraPos.y, g_game.cameraPos.z,
            g_game.cameraEuler.x, g_game.cameraEuler.y, g_game.cameraEuler.z,
            g_game.colMajor ? 1 : 0);
    fprintf(fp, "# idx\taddr\ttype\tcfg\tclass\tposx\tposy\tposz\tdist\tv354x\tv354y\tv354z\tv49Cx\tv49Cy\tv49Cz\n");
    int i = 0;
    for (auto& e : g_game.entities) {
        Vec3 v354{}, v49c{};
        Access::ReadVec3(e.addr + 0x354, &v354);
        Access::ReadVec3(e.addr + 0x49c, &v49c);
        fprintf(fp, "%d\t0x%llX\t%u\t%u\t%s\t%.2f\t%.2f\t%.2f\t%.1f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\n",
                i++, (unsigned long long)e.addr, e.type, e.configId, e.cls.c_str(),
                e.pos.x, e.pos.y, e.pos.z, e.dist,
                v354.x, v354.y, v354.z, v49c.x, v49c.y, v49c.z);
    }
    fclose(fp);
    Log::info("dump: %d entities -> %s", i, full.c_str());
}

// Screen projection. EntityManager+0x270 holds a Unity Matrix4x4, which is
// stored column-major; the row-major branch is kept for auto-detection.
bool Game::W2S(const Vec3& p, Vec2& out, int sw, int sh) {
    // 7.2 keeps a zeroed Matrix4x4 at em+0x270. Project with the camera
    // entity's real forward/up vectors instead of inventing a look-at target.
    if (!g_game.matrixValid) {
        Vec3 cam = g_game.cameraPos;
        Vec3 fwd = g_game.camForward;
        Vec3 up = g_game.camUp;
        if (!fwd.finite() || !up.finite() || fwd.len2() < 0.5f || up.len2() < 0.5f) {
            fwd = LocalPos() - cam;
            up = { 0.f, 1.f, 0.f };
        }
        Vec3 tp = LocalPos() - cam;
        if (tp.len2() > 0.01f && fwd.finite() &&
            (fwd.x*tp.x + fwd.y*tp.y + fwd.z*tp.z) < 0.f)
            fwd = fwd * -1.f;
        if (fwd.len2() < 1e-6f) return false;
        fwd = fwd * (1.f / fwd.len());
        auto cross = [](const Vec3& a, const Vec3& b) -> Vec3 {
            return { a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x };
        };
        auto dot = [](const Vec3& a, const Vec3& b) -> f32 {
            return a.x*b.x + a.y*b.y + a.z*b.z;
        };
        up = up - fwd * dot(up, fwd);      // re-orthogonalise against forward
        if (up.len2() < 1e-6f) return false;
        up = up * (1.f / up.len());
        Vec3 right = cross(up, fwd);       // Unity right, not cross(fwd, up)
        if (right.len2() < 1e-6f) return false;
        right = right * (1.f / right.len());
        Vec3 rel = p - cam;
        // An entity only 0.1-0.5 m in front of the camera divides by almost
        // zero and lands in the sky. Require a real depth, not just +Z.
        f32 z = dot(rel, fwd);
        if (z <= 0.1f) return false;
        f32 aspect = sh ? (f32)sw / (f32)sh : 1.7778f;
        f32 tanY = tanf(g_game.fovY * 3.14159265f / 360.f);
        if (!(tanY > 0.f) || !std::isfinite(tanY)) return false;
        f32 nx = dot(rel, right) / (z * tanY * aspect);
        f32 ny = dot(rel, up) / (z * tanY);
        if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
        out.x = (nx * 0.5f + 0.5f) * (f32)sw;
        out.y = (1.f - (ny * 0.5f + 0.5f)) * (f32)sh;
        // Return in-front points even when they are outside the viewport.
        // The caller clips fully off-screen boxes; rejecting them here made
        // tall/close entities vanish while part of their box was still shown.
        return true;
    }

    const Mat4& m = g_game.viewProj;
    bool col = g_game.matrixLayout == 1 ? true
             : g_game.matrixLayout == 2 ? false
             : g_game.colMajor;
    f32 cx, cy, cw;
    if (col) {
        cx = m.m[0]*p.x + m.m[4]*p.y + m.m[8]*p.z  + m.m[12];
        cy = m.m[1]*p.x + m.m[5]*p.y + m.m[9]*p.z  + m.m[13];
        cw = m.m[3]*p.x + m.m[7]*p.y + m.m[11]*p.z + m.m[15];
    } else {
        cx = m.m[0]*p.x + m.m[1]*p.y + m.m[2]*p.z  + m.m[3];
        cy = m.m[4]*p.x + m.m[5]*p.y + m.m[6]*p.z  + m.m[7];
        cw = m.m[12]*p.x + m.m[13]*p.y + m.m[14]*p.z + m.m[15];
    }
    if (cw <= 0.1f || !std::isfinite(cw)) return false;
    f32 nx = cx / cw, ny = cy / cw;
    if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
    out.x = (nx * 0.5f + 0.5f) * (f32)sw;
    out.y = (1.f - (ny * 0.5f + 0.5f)) * (f32)sh;
    return true;
}
void Game::NudgeStats(u64* ok, u64* fail) {
    if (ok) *ok = g_nudgeOk.load();
    if (fail) *fail = g_nudgeFail.load();
}
