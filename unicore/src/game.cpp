// game.cpp — module/manager discovery, entity walk, world-to-screen, writes.
#include "unicore.h"
#include <unordered_map>

GameState g_game;

namespace {
    std::mutex g_entMutex;
    std::atomic<u64> g_nudgeOk{ 0 };
    std::atomic<u64> g_nudgeFail{ 0 };

    u64 now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    u64  rd64(uptr addr) { u64 v = 0; Access::Read(addr, &v); return v; }
    u32  rd32(uptr addr) { u32 v = 0; Access::Read(addr, &v); return v; }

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

    // The cached +0x354/+0x4D0 fields are only shadows: the physics tick
    // overwrites them from the Unity transform. Nudging the transform's local
    // position by the same delta keeps the write alive through that tick.
    // Bounded to 200 m of world delta. The local vector is small (the parent
    // holds the translation), so a raw delta is safe for teleports too; the
    // cap only stops a garbage world position from corrupting the hierarchy.
    bool nudge_transform(uptr addr, const Vec3& delta) {
        auto fail = []() -> bool { ++g_nudgeFail; return false; };
        if (!addr || delta.len2() < 1e-8f || delta.len2() > 40000.f) return fail();
        uptr tr = rd64(addr + Off::kTransform);
        if (!tr) return fail();
        Vec3 local{};
        if (!Game::ReadTransformPos(tr, local) || !local.finite()) return fail();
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
    // +0x4D0 tracks the authoritative position; +0x354 is a cached copy that
    // can lag after a teleport.
    if (Access::ReadVec3(g_game.localPlayer + Off::kWorldPosAlt, &p) && plausible_pos(p))
        return p;
    if (Access::ReadVec3(g_game.localPlayer + Off::kWorldPos, &p) && plausible_pos(p))
        return p;
    return {};
}

bool Game::ReadTransformPos(uptr transform, Vec3& out) {
    if (!transform) return false;
    uptr native = rd64(transform + 0x10);
    if (!native) return false;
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
    if (!transform) return false;
    uptr native = rd64(transform + 0x10);
    if (!native) return false;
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
    if (ok) nudge_transform(g_game.localPlayer, delta);
    return ok;
}

bool Game::TeleportTo(const Vec3& p) {
    return SetLocalPos(p);
}

bool Game::MoveEntity(uptr addr, const Vec3& target) {
    if (!addr) return false;
    Vec3 cur{};
    if (!read_cached_pos(addr, cur)) return false;
    Vec3 delta = target - cur;
    if (!delta.finite() || delta.len2() > 64.f) return false;
    bool ok = Access::WriteVec3(addr + Off::kWorldPosAlt, target);
    ok = Access::WriteVec3(addr + Off::kWorldPos, target) && ok;
    if (ok) nudge_transform(addr, delta);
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
    if (!force && now - g_game.lastRefreshMs < 90) return;
    g_game.lastRefreshMs = now;

    if (!g_game.moduleBase) {
        if (!Access::Module(TARGET_EXE, &g_game.moduleBase, &g_game.moduleSize))
            return;
    }

    uptr statics = rd64(g_game.moduleBase + Off::kGlobalSlot);
    g_game.statics = statics;
    if (!statics) { g_game.inWorld = false; return; }

    uptr em = rd64(statics + Off::kEntityManager);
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
        if (got.size() > addrs.size()) {
            addrs = std::move(got);
            player = gotPlayer;
        }
        if (addrs.size() >= 4) break;
    }
    // The live dictionary keys avatars by a different runtime id, so the
    // em+0x268 key match is not always present. Resolve the local player
    // below from the avatar nearest the camera and fix isLocal afterwards.

    if (addrs.empty()) { g_game.inWorld = true; return; }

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

    if (!player || std::find(addrs.begin(), addrs.end(), player) == addrs.end()) {
        f32 best = 1e9f;
        uptr bestAddr = 0;
        for (const auto& e : out) {
            if (e.type != ET_Avatar || !e.hasPos) continue;
            f32 d = e.pos.dist(g_game.cameraPos);
            if (d < best && d < 200.f) { best = d; bestAddr = e.addr; }
        }
        player = bestAddr;
    }
    for (auto& e : out) e.isLocal = (e.addr == player);
    g_game.localPlayer = player;

    {
        std::lock_guard<std::mutex> lk(g_entMutex);
        g_game.entities.swap(out);
    }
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
    // 7.2 keeps a zeroed Matrix4x4 at em+0x270. Reconstruct a third-person
    // projection from the live camera position and the local player as the
    // look-at target when that matrix is unusable.
    if (!g_game.matrixValid) {
        Vec3 cam = g_game.cameraPos;
        Vec3 focus = LocalPos();
        Vec3 fwd = focus - cam;
        if (fwd.len2() < 0.01f) {
            f32 yaw = g_game.cameraEuler.y * 3.14159265f / 180.f;
            fwd = { sinf(yaw), 0, cosf(yaw) };
        }
        if (fwd.len2() < 1e-6f) return false;
        f32 fl = fwd.len();
        fwd = fwd * (1.f / fl);
        Vec3 upWorld{ 0.f, 1.f, 0.f };
        auto cross = [](const Vec3& a, const Vec3& b) -> Vec3 {
            return { a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x };
        };
        auto dot = [](const Vec3& a, const Vec3& b) -> f32 {
            return a.x*b.x + a.y*b.y + a.z*b.z;
        };
        Vec3 right = cross(fwd, upWorld);
        if (right.len2() < 1e-6f) return false;
        right = right * (1.f / right.len());
        Vec3 up = cross(right, fwd);
        Vec3 rel = p - cam;
        f32 z = dot(rel, fwd);
        if (z <= 0.05f) return false;
        f32 aspect = sh ? (f32)sw / (f32)sh : 1.7778f;
        f32 tanY = tanf(g_game.fovY * 3.14159265f / 360.f);
        if (!(tanY > 0.f) || !std::isfinite(tanY)) return false;
        f32 nx = dot(rel, right) / (z * tanY * aspect);
        f32 ny = dot(rel, up) / (z * tanY);
        if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
        out.x = (nx * 0.5f + 0.5f) * (f32)sw;
        out.y = (1.f - (ny * 0.5f + 0.5f)) * (f32)sh;
        return nx > -2.f && nx < 2.f && ny > -2.f && ny < 2.f;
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
    if (cw <= 0.0001f || !std::isfinite(cw)) return false;
    f32 nx = cx / cw, ny = cy / cw;
    if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
    out.x = (nx * 0.5f + 0.5f) * (f32)sw;
    out.y = (1.f - (ny * 0.5f + 0.5f)) * (f32)sh;
    return nx > -1.6f && nx < 1.6f && ny > -1.6f && ny < 1.6f;
}

void Game::NudgeStats(u64* ok, u64* fail) {
    if (ok) *ok = g_nudgeOk.load();
    if (fail) *fail = g_nudgeFail.load();
}
