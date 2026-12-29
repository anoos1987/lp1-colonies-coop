#pragma once
#include <windows.h>
#include <stdint.h>

// Live hot-module API (version 1). A hot module is any x86 DLL exporting:
//   extern "C" __declspec(dllexport) int HotInit(HotApi* api);
//   extern "C" __declspec(dllexport) void HotShutdown(); // optional
// It can install extra hooks through api->InstallHook (host removes them on next reload)
// and read/write game memory directly. Drop the DLL as lp1hot.bin into each instance's exe dir
// (Instance0/Instance1 folder) and the running game loads it live, no restart.
struct HotApi {
    uint32_t version;       // 1
    uint32_t gameBase;      // module base of game exe

    uint32_t (*Resolve)(uint32_t va);              // map static VA (base 0x400000) -> runtime addr
    void     (*Log)(const char* msg);              // append line to lp1coop.log
    void     (*Toast)(const char* msg, DWORD ms);  // on-screen toast
    int      (*InstallHook)(uint32_t va, void* detour, void** orig); // MinHook via host, auto-removed on reload
    void     (*PatchBytes)(uint32_t va, const void* bytes, uint32_t len); // raw write to game memory (VA static)

    uint32_t (*GetChar0)();     // local player char (slot 0)
    uint32_t (*GetChar1)();     // remote puppet char (slot 1)
    uint32_t (*GetCtrl1)();
    uint32_t (*GetCam0)();
    uint32_t (*GetAreaMgr)();   // sAreaManager*
    uint32_t (*GetUnitMgr)();   // sPlanetUnit*
    int      (*IsHost)();       // 1 = host (lower sender id), 0 = client
    void     (*ForceRevive)();  // doRespawn(true) on game thread (if called from a game-thread hook)
};
