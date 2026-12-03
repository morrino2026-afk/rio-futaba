// il2cpp.cpp — resolve class and field offsets by parsing the metadata blob
// out of the live process. No game code is executed and nothing is injected.
//
// The blob starts with the 0xFAB11BAF header and is mapped inside
// GameAssembly.dll. With the driver online the module base comes from a
// section-name walk in ring0, so a hidden loader entry does not matter.
#include "hack.h"

#pragma pack(push, 1)
struct MetaHeader {
    u32 sanity;
    i32 version;
    i32 stringLiteralOff;        i32 stringLiteralCnt;
    i32 stringLiteralDataOff;    i32 stringLiteralDataCnt;
    i32 stringOff;               i32 stringCnt;
    i32 eventsOff;               i32 eventsCnt;
    i32 propsOff;                i32 propsCnt;
    i32 methodsOff;              i32 methodsCnt;
    i32 paramDefValOff;          i32 paramDefValCnt;
    i32 fieldDefValOff;          i32 fieldDefValCnt;
    i32 fieldParamDefValDataOff; i32 fieldParamDefValDataCnt;
    i32 fieldMarshalOff;         i32 fieldMarshalCnt;
    i32 paramsOff;               i32 paramsCnt;
    i32 fieldsOff;               i32 fieldsCnt;
    i32 genericParamsOff;        i32 genericParamsCnt;
    i32 genericConstraintsOff;   i32 genericConstraintsCnt;
    i32 genericContainersOff;    i32 genericContainersCnt;
    i32 nestedTypesOff;          i32 nestedTypesCnt;
    i32 interfacesOff;           i32 interfacesCnt;
    i32 vtableMethodsOff;        i32 vtableMethodsCnt;
    i32 interfaceOffsetsOff;     i32 interfaceOffsetsCnt;
    i32 typeDefsOff;             i32 typeDefsCnt;
};
struct TypeDef {
    i32 nameIdx; i32 nsIdx;
    i32 customAttrIdx; i32 byvalTypeIdx; i32 byrefTypeIdx;
    i32 declaringTypeIdx; i32 parentIdx; i32 elemTypeIdx;
    i32 genericContainerIdx; i32 delegateWrapperIdx;
    i32 marshalingFuncsIdx; i32 ccwFuncIdx; i32 guidIdx;
    u32 flags;
    i32 fieldStart; i32 methodStart; i32 eventStart; i32 propStart;
    i32 nestedTypesStart; i32 interfacesStart; i32 vtableStart;
    i32 interfaceOffsetsStart;
    u16 method_count; u16 prop_count; u16 field_count; u16 event_count;
    u16 nested_count; u16 vtable_count; u16 iface_count; u16 iface_off_count;
    u8 bitfield; u8 _pad[3]; u32 token;
};
struct FieldDef { i32 nameIdx; i32 typeIdx; i32 customAttrIdx; u32 token; };
#pragma pack(pop)

static constexpr u32    META_MAGIC = 0xFAB11BAF;
static constexpr size_t CHUNK      = 2ull * 1024 * 1024;
static constexpr size_t META_SCAN  = 512ull * 1024 * 1024;
static constexpr size_t META_MAX   = 64ull * 1024 * 1024;

static bool                                             s_ready = false;
static std::vector<u8>                                  s_meta;
static std::unordered_map<std::string, IL2CPP::ClassInfo> s_classes;
static uptr s_img_base = 0;
static uptr s_img_size = 0;

static bool meta_header_ok(const MetaHeader* h) {
    return h->sanity == META_MAGIC
        && h->version >= 16 && h->version <= 40
        && h->typeDefsCnt > 0 && h->typeDefsCnt <= 64 * 1024 * 1024
        && h->typeDefsOff > 0 && h->fieldsOff > 0 && h->stringOff > 0;
}

// Read the blob whose header lives at va, sized from its own spans.
static bool read_meta_at(uptr va, uptr limit) {
    MetaHeader h{};
    if (!Access::ReadBuf(va, &h, sizeof h)) return false;
    if (!meta_header_ok(&h)) return false;

    uptr need = 0;
    auto bump = [&](i32 o, i32 c) {
        if (o > 0 && c > 0) need = std::max<uptr>(need, (uptr)o + (uptr)c);
    };
    bump(h.typeDefsOff, h.typeDefsCnt);   bump(h.fieldsOff, h.fieldsCnt);
    bump(h.stringOff, h.stringCnt);       bump(h.methodsOff, h.methodsCnt);
    bump(h.paramsOff, h.paramsCnt);       bump(h.propsOff, h.propsCnt);
    bump(h.eventsOff, h.eventsCnt);       bump(h.nestedTypesOff, h.nestedTypesCnt);
    bump(h.interfacesOff, h.interfacesCnt);
    bump(h.vtableMethodsOff, h.vtableMethodsCnt);
    bump(h.interfaceOffsetsOff, h.interfaceOffsetsCnt);
    bump(h.genericContainersOff, h.genericContainersCnt);
    bump(h.genericParamsOff, h.genericParamsCnt);
    bump(h.genericConstraintsOff, h.genericConstraintsCnt);

    size_t msz = std::min<size_t>(META_MAX, (size_t)need);
    if (msz < sizeof(MetaHeader) + 16) return false;
    if (limit && msz > limit) msz = (size_t)limit;
    s_meta.resize(msz);
    if (!Access::ReadBuf(va, s_meta.data(), msz)) { s_meta.clear(); return false; }
    Log::info("il2cpp: metadata at 0x%llX version=%d span=%zu MB",
              (unsigned long long)va, h.version, msz >> 20);
    return true;
}

// Fallback for a client whose il2cpp image never appears as a module: walk
// every committed region and look for the magic. The decrypted metadata is a
// file mapping, so it is MEM_MAPPED, not MEM_IMAGE — both are searched.
static bool scan_all_memory_for_meta() {
    Log::info("il2cpp: no module base — scanning committed memory");
    std::vector<KM_REGION> regions(4096);
    std::vector<u8> buf(CHUNK + sizeof(MetaHeader));
    uptr cursor = 0;
    u64 scanned = 0;
    u64 mapped_scanned = 0;
    int reported = 0;
    int region_count = 0;

    // Pass 1: the metadata mapping starts at its region base. One header read
    // per region is enough to catch the common case before any scanning.
    for (;;) {
        int n = Access::Regions(cursor, (int)regions.size(), regions.data());
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) {
            const KM_REGION& r = regions[i];
            cursor = (uptr)(r.base + r.size);
            ++region_count;
            if (!(r.type & (KM_REGION_IMAGE | KM_REGION_PRIVATE | KM_REGION_MAPPED))) continue;
            if (r.protect & (PAGE_NOACCESS | PAGE_GUARD)) continue;
            MetaHeader h{};
            if (Access::ReadBuf((uptr)r.base, &h, sizeof h) && meta_header_ok(&h)) {
                if (read_meta_at((uptr)r.base, (uptr)r.size)) {
                    s_img_base = (uptr)r.base;
                    s_img_size = (uptr)r.size;
                    return true;
                }
            }
        }
        if (n < (int)regions.size()) break;
    }

    // Pass 2: full sweep. Mapped and private regions first — that is where a
    // decrypted blob lives — then image regions if it still is not found.
    for (int pass = 0; pass < 2; ++pass) {
        cursor = 0;
        for (;;) {
            int n = Access::Regions(cursor, (int)regions.size(), regions.data());
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) {
                const KM_REGION& r = regions[i];
                cursor = (uptr)(r.base + r.size);
                if (r.protect & (PAGE_NOACCESS | PAGE_GUARD)) continue;
                const bool is_image = (r.type & KM_REGION_IMAGE) != 0;
                if (pass == 0 && is_image) continue;
                if (pass == 1 && !is_image) continue;
                if (r.size < 0x10000) continue;

                uptr limit = (uptr)std::min<u64>(r.size, 512ull * 1024 * 1024);
                for (uptr off = 0; off < limit; off += CHUNK) {
                    size_t want = (size_t)std::min<uptr>(CHUNK + sizeof(MetaHeader),
                                                         limit - off);
                    if (!Access::ReadBuf((uptr)r.base + off, buf.data(), want)) break;
                    for (size_t k = 0; k + sizeof(MetaHeader) <= want; k += 8) {
                        const auto* h = reinterpret_cast<const MetaHeader*>(buf.data() + k);
                        if (h->sanity != META_MAGIC) continue;
                        if (!meta_header_ok(h)) {
                            if (reported < 4) {
                                Log::warn("il2cpp: magic at 0x%llX version=%d rejected",
                                          (unsigned long long)(r.base + off + k),
                                          h->version);
                                ++reported;
                            }
                            continue;
                        }
                        if (read_meta_at((uptr)r.base + off + k,
                                         (uptr)(r.size - off - k))) {
                            s_img_base = (uptr)r.base;
                            s_img_size = (uptr)r.size;
                            return true;
                        }
                    }
                    scanned += want;
                }
                mapped_scanned += r.size;
            }
            if (n < (int)regions.size()) break;
        }
        if (pass == 0)
            Log::info("il2cpp: %d regions, %llu MB mapped/private, %llu MB read — "
                      "no blob yet, sweeping images", region_count,
                      (unsigned long long)(mapped_scanned >> 20),
                      (unsigned long long)(scanned >> 20));
    }
    Log::err("il2cpp: magic not found in %llu MB", (unsigned long long)(scanned >> 20));
    return false;
}

// ── string heap ──────────────────────────────────────────────────────────────
static const char* mstr(i32 idx) {
    if (s_meta.empty() || idx < 0) return "";
    const auto& h = *reinterpret_cast<const MetaHeader*>(s_meta.data());
    if (idx >= h.stringCnt) return "";
    size_t off = (size_t)h.stringOff + (size_t)idx;
    if (off >= s_meta.size()) return "";
    return reinterpret_cast<const char*>(s_meta.data() + off);
}

// ── module scan ──────────────────────────────────────────────────────────────
static bool scan_meta(uptr base, uptr size) {
    Log::info("il2cpp: scanning 0x%llX bytes at 0x%llX",
              (unsigned long long)size, (unsigned long long)base);
    std::vector<u8> chunk(CHUNK);
    uptr limit = std::min<uptr>(size, META_SCAN);
    i32 seen_ver = -1;

    for (uptr off = 0; off < limit; off += CHUNK) {
        size_t rd = (size_t)std::min<uptr>(CHUNK, limit - off);
        if (!Access::ReadBuf(base + off, chunk.data(), rd)) { Sleep(1); continue; }

        for (size_t i = 0; i + sizeof(MetaHeader) <= rd; i += 4) {
            if (*reinterpret_cast<u32*>(chunk.data() + i) != META_MAGIC) continue;
            const auto* h = reinterpret_cast<const MetaHeader*>(chunk.data() + i);
            if (!meta_header_ok(h)) {
                if (seen_ver != h->version) {
                    seen_ver = h->version;
                    Log::warn("il2cpp: header at +0x%llX version=%d rejected",
                              (unsigned long long)(off + i), h->version);
                }
                continue;
            }
            if (read_meta_at(base + off + i, limit - off - i)) return true;
        }
        Sleep(1);
    }
    Log::err("il2cpp: metadata not found in module");
    return false;
}

static void build_map() {
    const auto& h = *reinterpret_cast<const MetaHeader*>(s_meta.data());
    const auto* tdefs = reinterpret_cast<const TypeDef*>(s_meta.data() + h.typeDefsOff);
    const auto* fdefs = reinterpret_cast<const FieldDef*>(s_meta.data() + h.fieldsOff);
    int tc = h.typeDefsCnt / (int)sizeof(TypeDef);
    int fc = h.fieldsCnt / (int)sizeof(FieldDef);

    for (int ti = 0; ti < tc; ++ti) {
        const auto& td = tdefs[ti];
        const char* ns = mstr(td.nsIdx);
        const char* nm = mstr(td.nameIdx);
        if (!nm || !*nm) continue;

        std::string full;
        if (ns && *ns) { full = ns; full += '.'; }
        full += nm;

        IL2CPP::ClassInfo ci;
        ci.full_name = full;
        ci.fields.reserve(td.field_count);
        for (int fi = 0; fi < (int)td.field_count; ++fi) {
            int ai = td.fieldStart + fi;
            if (ai < 0 || ai >= fc) break;
            IL2CPP::FieldInfo f;
            f.name = mstr(fdefs[ai].nameIdx);
            f.offset = 0xFFFFFFFF;
            f.type_idx = (u32)fdefs[ai].typeIdx;
            ci.fields.push_back(std::move(f));
        }
        s_classes[full] = std::move(ci);
    }
    Log::info("il2cpp: %zu classes indexed", s_classes.size());
}

// ── static slot discovery ────────────────────────────────────────────────────
struct StaticHint { const char* cls; uptr* rva_out; };

static void scan_static_slots(uptr ga_base, uptr ga_size,
                              const std::vector<StaticHint>& hints) {
    uptr scan_sz = std::min<uptr>(ga_size, (uptr)256 * 1024 * 1024);
    std::vector<u8> buf(CHUNK);

    std::vector<uptr> kptrs(hints.size(), 0);
    for (size_t i = 0; i < hints.size(); ++i) {
        const auto* ci = IL2CPP::FindClass(hints[i].cls);
        if (ci) kptrs[i] = ci->klass_ptr;
    }

    for (uptr off = 0; off < scan_sz; off += CHUNK) {
        size_t rd = (size_t)std::min<uptr>(CHUNK, scan_sz - off);
        if (!Access::ReadBuf(ga_base + off, buf.data(), rd)) { Sleep(1); continue; }
        for (size_t i = 0; i + 8 <= rd; i += 8) {
            uptr cand = 0;
            memcpy(&cand, buf.data() + i, 8);
            if (!cand || (cand & 7)) continue;
            for (size_t hi = 0; hi < hints.size(); ++hi) {
                if (!kptrs[hi] || *hints[hi].rva_out) continue;
                uptr klass = 0;
                if (Access::ReadPtr(cand, &klass) && klass == kptrs[hi]) {
                    *hints[hi].rva_out = ga_base + off + i - ga_base;
                    Log::info("il2cpp: static slot %s RVA=0x%llX",
                              hints[hi].cls, (unsigned long long)*hints[hi].rva_out);
                }
            }
        }
        Sleep(1);
    }
}

// ── public ───────────────────────────────────────────────────────────────────
bool IL2CPP::Init() {
    if (s_ready) return true;
    if (!Access::IsAttached()) return false;

    uptr base = 0, size = 0;
    if (Access::Module(TARGET_DLL, &base, &size) && base && size) {
        if (scan_meta(base, size)) {
            s_img_base = base;
            s_img_size = size;
            build_map();
            s_ready = true;
            return true;
        }
    }
    // 7.x: il2cpp is statically linked into the game exe, so scan that image.
    if (Access::Module(TARGET_EXE, &base, &size) && base && size) {
        if (scan_meta(base, size)) {
            s_img_base = base;
            s_img_size = size;
            build_map();
            s_ready = true;
            return true;
        }
    }

    if (scan_all_memory_for_meta()) {
        build_map();
        s_ready = true;
        return true;
    }
    return false;
}

void IL2CPP::Reset() {
    s_ready = false;
    s_meta.clear();
    s_classes.clear();
    s_img_base = 0;
    s_img_size = 0;
}

bool IL2CPP::Ready() { return s_ready; }
uptr IL2CPP::ImageBase() { return s_img_base; }
uptr IL2CPP::ImageSize() { return s_img_size; }

const IL2CPP::ClassInfo* IL2CPP::FindClass(const std::string& name) {
    auto it = s_classes.find(name);
    if (it != s_classes.end()) return &it->second;
    for (auto& [k, v] : s_classes) {
        size_t d = k.rfind('.');
        if (d != std::string::npos && k.substr(d + 1) == name) return &v;
    }
    return nullptr;
}

u32 IL2CPP::FieldOffset(const std::string& cls, const std::string& field) {
    const ClassInfo* ci = FindClass(cls);
    if (!ci) return 0xFFFFFFFF;
    for (auto& f : ci->fields)
        if (f.name == field) return f.offset;
    return 0xFFFFFFFF;
}

void IL2CPP::DumpToFile(const char* path) {
    FILE* fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "{\n");
    bool first = true;
    for (auto& [cn, ci] : s_classes) {
        if (!first) fprintf(fp, ",\n");
        first = false;
        fprintf(fp, "  \"%s\": {", cn.c_str());
        bool ff = true;
        for (auto& f : ci.fields) {
            if (!ff) fprintf(fp, ", ");
            ff = false;
            if (f.offset != 0xFFFFFFFF)
                fprintf(fp, "\"%s\":\"0x%X\"", f.name.c_str(), f.offset);
            else
                fprintf(fp, "\"%s\":null", f.name.c_str());
        }
        fprintf(fp, "}");
    }
    fprintf(fp, "\n}\n");
    fclose(fp);
    Log::info("il2cpp: dumped %s", path);
}

uptr IL2CPP::ResolveSingleton(uptr rva, uptr ga_base) {
    if (!rva || !ga_base) return 0;
    uptr ptr = 0;
    return Access::ReadPtr(ga_base + rva, &ptr) ? ptr : 0;
}

void IL2CPP::AutoResolveLayout(uptr ga_base, uptr ga_size, Layout& lay) {
    if (!s_ready) return;

    struct { const char* cls; const char* field; u32* slot; } field_map[] = {
        {"MoleMole.BaseEntity",   "_position",     &lay.ePosition},
        {"MoleMole.BaseEntity",   "_hp",           &lay.eHealth},
        {"MoleMole.BaseEntity",   "_maxHp",        &lay.eMaxHealth},
        {"MoleMole.BaseEntity",   "_type",         &lay.eType},
        {"MoleMole.BaseEntity",   "_isActive",     &lay.eActive},
        {"MoleMole.BaseEntity",   "_name",         &lay.eName},
        {"MoleMole.BaseEntity",   "_transform",    &lay.eTransform},
        {"MoleMole.BaseEntity",   "_speed",        &lay.pSpeed},
        {"MoleMole.BaseEntity",   "_gravity",      &lay.pGravity},
        {"MoleMole.BaseEntity",   "_damageBonus",  &lay.pDamageBonus},
        {"MoleMole.EntityManager","_entityList",   &lay.emEntityList},
        {"MoleMole.EntityManager","_count",        &lay.emEntityCount},
        {"UnityEngine.Transform", "m_LocalPosition", &lay.tLocalPosition},
        {"UnityEngine.Transform", "m_LocalRotation", &lay.tLocalRotation},
        {"MoleMole.CameraManager","_viewMatrix",   &lay.camViewMatrix},
        {"MoleMole.CameraManager","_position",     &lay.camPosition},
        {"BaseEntity",   "_position",   &lay.ePosition},
        {"BaseEntity",   "_hp",         &lay.eHealth},
        {"EntityManager","_count",      &lay.emEntityCount},
        {"EntityManager","_entityList", &lay.emEntityList},
    };

    for (auto& m : field_map) {
        if (*m.slot) continue;
        u32 off = FieldOffset(m.cls, m.field);
        if (off != 0xFFFFFFFF) {
            *m.slot = off;
            Log::info("auto: %s.%s = 0x%X", m.cls, m.field, off);
        }
    }

    if (!lay.emPtrRva || !lay.camPtrRva || !lay.playerPtrRva) {
        std::vector<StaticHint> hints;
        if (!lay.emPtrRva)     hints.push_back({"MoleMole.EntityManager",   &lay.emPtrRva});
        if (!lay.camPtrRva)    hints.push_back({"MoleMole.CameraManager",   &lay.camPtrRva});
        if (!lay.playerPtrRva) hints.push_back({"MoleMole.CharacterEntity", &lay.playerPtrRva});
        if (!hints.empty() && ga_base && ga_size)
            scan_static_slots(ga_base, ga_size, hints);
    }
}
