// Access to ViceHook.dll, resolved at load time with GetProcAddress.
// Signatures inferred from ViceHook 0.3.2's exports and disassembly.
#pragma once
#include <windows.h>
#include <cstdint>

namespace vh {

using FnScriptRegister   = void (*)(HMODULE module, void (*main)());
using FnScriptUnregister = void (*)(HMODULE module);
using FnScriptWait       = void (*)(DWORD ms);
using FnNativeInit       = void (*)(uint64_t hash);
using FnNativePush64     = void (*)(uint64_t value);
using FnNativeCall       = uint64_t* (*)();
using FnGetGameBase      = uint64_t (*)();
using FnGetGameVersion   = uint32_t (*)();
using FnGetHookVersion   = uint32_t (*)();
using FnLogLine          = void (*)(const char* text);
using FnShowNotification = void (*)(const char* text);  // on-screen message (queue of 5 at most)

template <class T>
T proc(HMODULE h, const char* name) {
    return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(h, name)));
}

struct Api {
    FnScriptRegister   scriptRegister   = nullptr;
    FnScriptUnregister scriptUnregister = nullptr;
    FnScriptWait       scriptWait       = nullptr;
    FnNativeInit       nativeInit       = nullptr;
    FnNativePush64     nativePush64     = nullptr;
    FnNativeCall       nativeCall       = nullptr;
    FnGetGameBase      getGameBase      = nullptr;
    FnGetGameVersion   getGameVersion   = nullptr;
    FnGetHookVersion   getHookVersion   = nullptr;
    FnLogLine          logLine          = nullptr;
    FnShowNotification showNotification = nullptr;

    // Returns false if a required function is missing.
    bool load() {
        HMODULE h = GetModuleHandleA("ViceHook.dll");
        if (!h) return false;
        scriptRegister   = proc<FnScriptRegister>(h, "scriptRegister");
        scriptUnregister = proc<FnScriptUnregister>(h, "scriptUnregister");
        scriptWait       = proc<FnScriptWait>(h, "scriptWait");
        nativeInit       = proc<FnNativeInit>(h, "nativeInit");
        nativePush64     = proc<FnNativePush64>(h, "nativePush64");
        nativeCall       = proc<FnNativeCall>(h, "nativeCall");
        getGameBase      = proc<FnGetGameBase>(h, "getGameBase");
        getGameVersion   = proc<FnGetGameVersion>(h, "getGameVersion");
        getHookVersion   = proc<FnGetHookVersion>(h, "getHookVersion");
        logLine          = proc<FnLogLine>(h, "logLine");
        showNotification = proc<FnShowNotification>(h, "showNotification");
        return scriptRegister && scriptUnregister && scriptWait && nativeInit &&
               nativePush64 && nativeCall && getGameBase && getGameVersion;
    }
};

extern Api api;

// Native ids (from the NativeDB table built into ViceHook 0.3.2).
// In GTA VI an entity takes two 64-bit argument cells ("entity a:b" in ViceTrace.log).
namespace native {
constexpr uint64_t PLAYER_PED_ID            = 0x6471F11FF69D8A77ull; // () -> entity
constexpr uint64_t GET_VEHICLE_PED_IS_USING = 0xE5D157829F6B52FEull; // (entity, bool) -> entity
constexpr uint64_t GET_ENTITY_SPEED         = 0x5ACC207E04945AEFull; // (entity) -> float (m/s)
constexpr uint64_t GET_ENTITY_MODEL         = 0x6DEF2C9A2589560Cull; // (entity) -> 64-bit model key
constexpr uint64_t DOES_ENTITY_EXIST        = 0xD1F0E9882BD42914ull; // (entity) -> bool
}

struct Entity {
    uint64_t a = 0, b = 0;
    bool null() const { return a == 0 && b == 0; }
};

}  // namespace vh
