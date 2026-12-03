#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace esp {

// Everything that moves between game versions lives here.
// A "chain" is a list of relative offsets: each step dereferences a pointer
// at (current + offset). The last element is the field read on the final node.
struct Offsets {
    std::string module = "GameAssembly.dll";

    std::vector<uintptr_t> view_chain;   // -> float[16], Unity column-major VP matrix
    std::vector<uintptr_t> list_chain;   // -> entity-list holder
    std::vector<uintptr_t> pos_chain;    // from entity -> Vec3 position
    std::vector<uintptr_t> local_chain;  // -> local player Vec3 position

    uintptr_t count_offset = 0;   // holder + count_offset -> int32 count
    uintptr_t array_offset = 0;   // holder + array_offset -> pointer array
    uintptr_t stride = 8;         // bytes between entity pointers
    uintptr_t valid_offset = 0;   // entity + valid_offset -> nonzero = alive
    uintptr_t name_offset = 0;    // entity + name_offset -> IL2CPP String*
    uintptr_t max_entities = 512;
};

namespace detail {

struct JVal {
    enum Type { NUL, NUM, STR, ARR, OBJ } type = NUL;
    uint64_t num = 0;
    std::string str;
    std::vector<uint64_t> arr;
    std::unordered_map<std::string, JVal> obj;
};

struct JParser {
    const char* s;
    explicit JParser(const char* text) : s(text) {}

    void ws() {
        while (*s && static_cast<unsigned char>(*s) <= 32) ++s;
    }

    bool take(char c) {
        ws();
        if (*s == c) { ++s; return true; }
        return false;
    }

    std::string parse_string() {
        ws();
        std::string out;
        if (*s != '"') return out;
        ++s;
        while (*s && *s != '"') {
            if (*s == '\\' && s[1]) {
                ++s;
                switch (*s) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case '\\': out += '\\'; break;
                    case '"': out += '"'; break;
                    default: out += *s; break;
                }
                ++s;
            } else {
                out += *s++;
            }
        }
        if (*s == '"') ++s;
        return out;
    }

    uint64_t parse_num() {
        ws();
        char* end = nullptr;
        uint64_t v = strtoull(s, &end, 0);   // base 0: handles 0x hex and decimal
        if (end) s = end;
        return v;
    }

    JVal value() {
        ws();
        JVal v;
        if (*s == '"') {
            v.type = JVal::STR;
            v.str = parse_string();
        } else if (*s == '[') {
            v.type = JVal::ARR;
            ++s;
            while (true) {
                ws();
                if (*s == ']') { ++s; break; }
                v.arr.push_back(parse_num());
                ws();
                if (*s == ',') { ++s; continue; }
                if (*s == ']') { ++s; break; }
                break;
            }
        } else if (*s == '{') {
            v.type = JVal::OBJ;
            ++s;
            while (true) {
                ws();
                if (*s == '}') { ++s; break; }
                std::string key = parse_string();
                ws();
                if (*s == ':') ++s;
                v.obj[key] = value();
                ws();
                if (*s == ',') { ++s; continue; }
                if (*s == '}') { ++s; break; }
                break;
            }
        } else if (std::isdigit(static_cast<unsigned char>(*s)) || *s == '-' || *s == '+') {
            v.type = JVal::NUM;
            v.num = parse_num();
        } else if (std::strncmp(s, "true", 4) == 0) {
            v.type = JVal::NUM; v.num = 1; s += 4;
        } else if (std::strncmp(s, "false", 5) == 0) {
            v.type = JVal::NUM; v.num = 0; s += 5;
        } else if (std::strncmp(s, "null", 4) == 0) {
            v.type = JVal::NUL; s += 4;
        } else {
            ++s;   // unknown byte: skip, fail closed via validation below
        }
        return v;
    }
};

inline uintptr_t as_num(const JVal& v) {
    if (v.type == JVal::NUM) return static_cast<uintptr_t>(v.num);
    if (v.type == JVal::STR) return static_cast<uintptr_t>(strtoull(v.str.c_str(), nullptr, 0));
    return 0;
}

inline std::vector<uintptr_t> as_chain(const JVal& v) {
    std::vector<uintptr_t> out;
    if (v.type == JVal::ARR) {
        for (uint64_t x : v.arr) out.push_back(static_cast<uintptr_t>(x));
    } else if (v.type == JVal::NUM || v.type == JVal::STR) {
        out.push_back(as_num(v));
    }
    return out;
}

} // namespace detail

inline bool load_offsets(const std::string& path, Offsets& o) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();

    detail::JParser parser(text.c_str());
    detail::JVal root = parser.value();
    if (root.type != detail::JVal::OBJ) return false;

    auto get = [&](const char* key) -> const detail::JVal* {
        auto it = root.obj.find(key);
        return it == root.obj.end() ? nullptr : &it->second;
    };

    if (auto* v = get("module")) if (v->type == detail::JVal::STR) o.module = v->str;
    if (auto* v = get("view_chain")) o.view_chain = detail::as_chain(*v);
    if (auto* v = get("list_chain")) o.list_chain = detail::as_chain(*v);
    if (auto* v = get("pos_chain")) o.pos_chain = detail::as_chain(*v);
    if (auto* v = get("local_chain")) o.local_chain = detail::as_chain(*v);
    if (auto* v = get("count_offset")) o.count_offset = detail::as_num(*v);
    if (auto* v = get("array_offset")) o.array_offset = detail::as_num(*v);
    if (auto* v = get("stride")) o.stride = detail::as_num(*v);
    if (auto* v = get("valid_offset")) o.valid_offset = detail::as_num(*v);
    if (auto* v = get("name_offset")) o.name_offset = detail::as_num(*v);
    if (auto* v = get("max_entities")) o.max_entities = detail::as_num(*v);

    return !o.view_chain.empty() && !o.list_chain.empty() &&
           !o.pos_chain.empty() && !o.local_chain.empty() && o.stride != 0;
}

} // namespace esp
