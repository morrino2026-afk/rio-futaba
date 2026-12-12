// remote.cpp — execute MoleMole_ItemModule_PickItem in the game process.
// The method offset is runtime-configurable: 7.2 builds move it. If the
// default below misses, use the F2 terminal `setpick 0x...` after resolving it
// from the live metadata (tools/find_meta.exe).
#include "remote.h"
#include <windows.h>
#include <cstring>

namespace {
    struct Scaffold {
        unsigned char pushRbp = 0x55;             // push rbp
        unsigned char movRbpRsp[3] = { 0x48,0x89,0xE5 };
        unsigned char alignRsp[4] = { 0x48,0x83,0xE4,0xF0 };
        unsigned char subRsp[4] = { 0x48,0x83,0xEC,0x20 };
        unsigned char movRax[2] = { 0x48,0xB8 };  // function address
        u64 fn = 0;
        unsigned char movRcx[2] = { 0x48,0xB9 };  // itemModule
        u64 thisPtr = 0;
        unsigned char movEdx = 0xBA;              // runtimeId
        u32 id = 0;
        unsigned char xorR8d[3] = { 0x45,0x33,0xC0 };
        unsigned char callRax[2] = { 0xFF,0xD0 };
        unsigned char movRspRbp[3] = { 0x48,0x89,0xEC };
        unsigned char popRbp = 0x5D;
        unsigned char ret = 0xC3;
    };
}

bool Remote::CallPickItem(u64 moduleBase, u64 itemModule, u32 runtimeId,
                          u64 methodOffset) {
    if (!moduleBase || !itemModule || !runtimeId || !methodOffset ||
        !Access::Pid()) return false;

    HANDLE proc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, Access::Pid());
    if (!proc) {
        Log::warn("pick: OpenProcess pid=%u err=%lu", Access::Pid(), GetLastError());
        return false;
    }

    void* mem = VirtualAllocEx(proc, nullptr, 4096,
                               MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) {
        Log::warn("pick: VirtualAllocEx err=%lu", GetLastError());
        CloseHandle(proc);
        return false;
    }

    Scaffold sc{};
    sc.fn = moduleBase + methodOffset;
    sc.thisPtr = itemModule;
    sc.id = runtimeId;
    SIZE_T wrote = 0;
    BOOL ok = WriteProcessMemory(proc, mem, &sc, sizeof sc, &wrote);
    if (!ok || wrote != sizeof sc) {
        Log::warn("pick: WriteProcessMemory err=%lu wrote=%zu",
                  GetLastError(), wrote);
        VirtualFreeEx(proc, mem, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }

    HANDLE th = CreateRemoteThread(proc, nullptr, 0,
                                   reinterpret_cast<LPTHREAD_START_ROUTINE>(mem),
                                   nullptr, 0, nullptr);
    bool result = false;
    if (th) {
        WaitForSingleObject(th, 2000);
        result = true;
        CloseHandle(th);
    } else {
        Log::warn("pick: CreateRemoteThread err=%lu fn=0x%llX module=0x%llX "
                  "rid=%u off=0x%llX",
                  GetLastError(), (unsigned long long)sc.fn,
                  (unsigned long long)itemModule, runtimeId,
                  (unsigned long long)methodOffset);
    }
    VirtualFreeEx(proc, mem, 0, MEM_RELEASE);
    CloseHandle(proc);
    return result;
}
