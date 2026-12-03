#include "il2cpp.hpp"
#include <tlhelp32.h>
#include <cstring>
#include <algorithm>

using FnDomainGet = void* (*)();
using FnDomainAssemblies = void** (*)(void*, size_t*);
using FnAssemblyImage = void* (*)(void*);
using FnImageClassCount = int (*)(void*);
using FnImageClass = void* (*)(void*, int);
using FnClassName = const char* (*)(void*);
using FnMethod = void* (*)(void*, const char*, int);
using FnField = void* (*)(void*, const char*);
using FnFieldGet = void (*)(void*, void*, void*);
using FnFieldSet = void (*)(void*, void*, void*);
using FnInvoke = void* (*)(void*, void*, void**, void**);
using FnObjClass = void* (*)(void*);
using FnThreadAttach = void* (*)(void*);
using FnClassType = void* (*)(void*);
using FnTypeObject = void* (*)(void*);
using FnStringNew = void* (*)(const char*);
using FnArrayLen = size_t (*)(void*);

namespace Il2Cpp {
void* g_camera = nullptr;
Vec3 g_cameraPos{};

static HMODULE g_ga = nullptr;
static bool g_ready = false;
static FnDomainGet f_domain = nullptr;
static FnDomainAssemblies f_assemblies = nullptr;
static FnAssemblyImage f_image = nullptr;
static FnImageClassCount f_classcount = nullptr;
static FnImageClass f_getclass = nullptr;
static FnClassName f_classname = nullptr;
static FnClassName f_namespace = nullptr;
static FnMethod f_method = nullptr;
static FnField f_field = nullptr;
static FnFieldGet f_fieldget = nullptr;
static FnFieldSet f_fieldset = nullptr;
static FnInvoke f_invoke = nullptr;
static FnObjClass f_objclass = nullptr;
static FnThreadAttach f_attach = nullptr;
static FnClassType f_classtype = nullptr;
static FnTypeObject f_typeobject = nullptr;
static FnStringNew f_stringnew = nullptr;
static FnArrayLen f_arraylen = nullptr;

template <typename T> static T Sym(const char* n) {
    return reinterpret_cast<T>(GetProcAddress(g_ga, n));
}

bool Init() {
    if (g_ready) return true;
    g_ga = GetModuleHandleW(L"GameAssembly.dll");
    if (!g_ga) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap != INVALID_HANDLE_VALUE) {
            MODULEENTRY32 me{ sizeof me };
            if (Module32First(snap, &me)) do {
                if (!_wcsicmp(me.szModule, L"GameAssembly.dll")) {
                    g_ga = me.hModule; break;
                }
            } while (Module32Next(snap, &me));
            CloseHandle(snap);
        }
    }
    if (!g_ga) return false;

    f_domain = Sym<FnDomainGet>("il2cpp_domain_get");
    f_assemblies = Sym<FnDomainAssemblies>("il2cpp_domain_get_assemblies");
    f_image = Sym<FnAssemblyImage>("il2cpp_assembly_get_image");
    f_classcount = Sym<FnImageClassCount>("il2cpp_image_get_class_count");
    f_getclass = Sym<FnImageClass>("il2cpp_image_get_class");
    f_classname = Sym<FnClassName>("il2cpp_class_get_name");
    f_namespace = Sym<FnClassName>("il2cpp_class_get_namespace");
    f_method = Sym<FnMethod>("il2cpp_class_get_method_from_name");
    f_field = Sym<FnField>("il2cpp_class_get_field_from_name");
    f_fieldget = Sym<FnFieldGet>("il2cpp_field_get_value");
    f_fieldset = Sym<FnFieldSet>("il2cpp_field_set_value");
    f_invoke = Sym<FnInvoke>("il2cpp_runtime_invoke");
    f_objclass = Sym<FnObjClass>("il2cpp_object_get_class");
    f_attach = Sym<FnThreadAttach>("il2cpp_thread_attach");
    f_classtype = Sym<FnClassType>("il2cpp_class_get_type");
    f_typeobject = Sym<FnTypeObject>("il2cpp_type_get_object");
    f_stringnew = Sym<FnStringNew>("il2cpp_string_new");
    f_arraylen = Sym<FnArrayLen>("il2cpp_array_length");

    if (!f_domain || !f_assemblies || !f_method || !f_invoke || !f_classname) return false;
    void* dom = f_domain();
    if (f_attach && dom) f_attach(dom);
    g_ready = true;
    return true;
}

bool Ready() { return g_ready; }

void* Class(const char* ns, const char* name) {
    if (!g_ready) return nullptr;
    size_t n = 0;
    void** asms = f_assemblies(f_domain(), &n);
    if (!asms) return nullptr;
    for (size_t i = 0; i < n; ++i) {
        void* img = f_image ? f_image(asms[i]) : nullptr;
        if (!img || !f_classcount || !f_getclass) continue;
        int cnt = f_classcount(img);
        for (int j = 0; j < cnt; ++j) {
            void* k = f_getclass(img, j);
            if (!k) continue;
            const char* kn = f_classname(k);
            if (!kn || strcmp(kn, name)) continue;
            if (ns && f_namespace) {
                const char* kns = f_namespace(k);
                if (kns && strcmp(kns, ns)) continue;
            }
            return k;
        }
    }
    return nullptr;
}

void* ClassByName(const char* name) { return Class(nullptr, name); }

const char* ClassName(void* obj) {
    if (!obj || !f_objclass) return "";
    void* k = f_objclass(obj);
    return k && f_classname ? f_classname(k) : "";
}

void* Method(void* klass, const char* name, int params) {
    return g_ready && klass ? f_method(klass, name, params) : nullptr;
}

void* Field(void* klass, const char* name) {
    return g_ready && klass ? f_field(klass, name) : nullptr;
}

void* Invoke(void* method, void* obj, void** args) {
    if (!g_ready || !method) return nullptr;
    return f_invoke(method, obj, args, nullptr);
}

void* NewString(const char* text) { return f_stringnew ? f_stringnew(text) : nullptr; }

void* TypeObject(void* klass) {
    if (!klass || !f_classtype || !f_typeobject) return nullptr;
    return f_typeobject(f_classtype(klass));
}

std::vector<void*> ObjectsOfType(void* klass) {
    std::vector<void*> out;
    if (!g_ready || !klass) return out;
    void* objCls = Class("UnityEngine", "Object");
    void* m = Method(objCls, "FindObjectsOfType", 1);
    if (!m) return out;
    void* type = TypeObject(klass);
    if (!type) return out;
    void* args[1] = { type };
    void* arr = Invoke(m, nullptr, args);
    if (!arr) return out;
    size_t n = f_arraylen ? f_arraylen(arr) : 0;
    if (!n) n = *reinterpret_cast<size_t*>(reinterpret_cast<char*>(arr) + 0x18);
    if (n > 20000) n = 20000;
    for (size_t i = 0; i < n; ++i) {
        void* slot = reinterpret_cast<char*>(arr) + 0x20 + i * sizeof(void*);
        out.push_back(*reinterpret_cast<void**>(slot));
    }
    return out;
}

static void* Transform(void* obj) {
    void* k = f_objclass ? f_objclass(obj) : nullptr;
    void* m = Method(k, "get_transform", 0);
    if (!m) {
        k = Class("UnityEngine", "Component");
        m = Method(k, "get_transform", 0);
    }
    return Invoke(m, obj, nullptr);
}

bool Pos(void* obj, Vec3* out) {
    if (!obj) return false;
    void* tr = Transform(obj);
    if (!tr) return false;
    void* m = Method(f_objclass(tr), "get_position", 0);
    if (!m) {
        void* tk = Class("UnityEngine", "Transform");
        m = Method(tk, "get_position", 0);
    }
    void* r = Invoke(m, tr, nullptr);
    if (!r) return false;
    *out = *reinterpret_cast<Vec3*>(r);
    return true;
}

static void* FindFieldObject(void* obj, const char* name) {
    void* k = f_objclass ? f_objclass(obj) : nullptr;
    void* fld = Field(k, name);
    if (!fld) {
        k = Class("MoleMole", "Avatar");
        fld = Field(k, name);
    }
    return fld;
}

bool GetF32(void* obj, const char* field, float* out) {
    if (!g_ready || !obj || !f_fieldget) return false;
    void* fld = FindFieldObject(obj, field);
    if (!fld) return false;
    f_fieldget(fld, obj, out);
    return true;
}

void SetF32(void* obj, const char* field, float value) {
    if (!g_ready || !obj || !f_fieldset) return;
    void* fld = FindFieldObject(obj, field);
    if (fld) f_fieldset(fld, obj, &value);
}

void SetBool(void* obj, const char* field, bool value) {
    if (!g_ready || !obj || !f_fieldset) return;
    void* fld = FindFieldObject(obj, field);
    char v = value ? 1 : 0;
    if (fld) f_fieldset(fld, obj, &v);
}
}
