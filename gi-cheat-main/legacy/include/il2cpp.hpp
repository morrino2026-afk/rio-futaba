#pragma once
#include <windows.h>
#include <string>
#include <vector>

using uptr = uintptr_t;

struct Vec3 { float x, y, z; };

namespace Il2Cpp {
    bool Init();
    bool Ready();

    void* Class(const char* ns, const char* name);
    void* ClassByName(const char* name);
    const char* ClassName(void* obj);
    void* Method(void* klass, const char* name, int params = -1);
    void* Field(void* klass, const char* name);
    void* Invoke(void* method, void* obj, void** args = nullptr);
    void* NewString(const char* text);

    void* TypeObject(void* klass);
    std::vector<void*> ObjectsOfType(void* klass);

    bool Pos(void* obj, Vec3* out);
    bool GetF32(void* obj, const char* field, float* out);
    void SetF32(void* obj, const char* field, float value);
    void SetBool(void* obj, const char* field, bool value);

    extern void* g_camera;
    extern Vec3 g_cameraPos;
}
