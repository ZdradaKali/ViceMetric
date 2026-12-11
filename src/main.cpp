// ViceMetric: digital vehicle dashboards in km/h (GTA VI, ViceHook).
//
// The game sends each dashboard screen an array of values (Flash method
// "UpdateInstruments", game+0x233D420). Probing showed that value [0] is the
// displayed speed, in mph. ViceMetric multiplies it by Factor right before it is
// sent, then restores the original value: only the display changes.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>

#include "inline_hook.h"
#include "vicehook.h"

namespace vh { Api api; }

namespace {

constexpr const char* kVersion = "0.3.0";

// Supported build: Xbox Series 1.0.2.1 (getGameVersion()).
constexpr uint32_t kGameBuild = 1794606036u;

// Dashboard screen class method that calls "UpdateInstruments"
// (game_scarlett_master.exe 0x14233D420).
constexpr uint64_t kRvaInstrumentsUpdate = 0x233D420;
// Player vehicle speed in mph as computed by the game (0x147B97AA4), used by the probe.
constexpr uint64_t kRvaPlayerSpeedMph = 0x7B97AA4;

constexpr uint8_t kInstrumentsPrologue[16] = {
    0x41, 0x57,                    // push r15
    0x41, 0x56,                    // push r14
    0x56,                          // push rsi
    0x57,                          // push rdi
    0x53,                          // push rbx
    0x48, 0x83, 0xEC, 0x30,        // sub rsp, 30h
    0x48, 0x8D, 0x5C, 0x24, 0x28,  // lea rbx, [rsp+28h]
};

// Fields of the dashboard screen object.
constexpr size_t kOffValues = 0x188;  // float*
constexpr size_t kOffCount  = 0x194;  // uint32
constexpr size_t kOffIndex  = 0x198;  // int32*
constexpr size_t kOffDirty  = 0x1A0;  // uint8: 1 = the array is sent during this call

constexpr int kMaxExcluded = 64;
constexpr int kMaxCaps = 64;

// Display cap for one model: the needle stops at the end of the dial instead of wrapping around.
struct Cap {
    uint64_t model;
    float max;  // in the displayed unit (km/h after conversion)
};

struct Settings {
    bool enabled = true;
    double factor = 1.609344;
    int speedIndex = 0;
    char label[32] = "KM/H";
    bool probe = false;
    int probeIntervalMs = 250;
    uint64_t excluded[kMaxExcluded] = {};
    int excludedCount = 0;
    Cap caps[kMaxCaps] = {};
    int capCount = 0;
};

HMODULE g_module = nullptr;
Settings g_settings;
char g_dir[MAX_PATH] = {};
uint64_t g_base = 0;

CRITICAL_SECTION g_logLock;
HANDLE g_log = INVALID_HANDLE_VALUE;

InlineHook g_hook;
using FnInstrumentsUpdate = void (*)(void* self, void* msg);
FnInstrumentsUpdate g_original = nullptr;

volatile LONG g_active = 0;              // 1 = conversion active
volatile float g_nativeSpeedMs = -1.0f;  // vehicle GET_ENTITY_SPEED (m/s), -1 on foot
volatile uint64_t g_vehicleModel = 0;    // player vehicle model, 0 on foot
volatile LONG g_vehicleExcluded = 0;     // 1 = model listed in ExcludeModels
volatile float g_vehicleCap = 0.0f;      // MaxSpeed cap of the current vehicle, 0 = none
volatile LONG g_converted = 0;           // converted sends (for the log)
bool g_started = false;

// ---------------------------------------------------------------- log

void logf(const char* fmt, ...) {
    char line[2048];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = std::snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute,
                          st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    int m = std::vsnprintf(line + n, sizeof(line) - n - 2, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof(line) - 3) len = sizeof(line) - 3;
    line[len++] = '\r';
    line[len++] = '\n';
    EnterCriticalSection(&g_logLock);
    if (g_log != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(g_log, line, (DWORD)len, &w, nullptr);
    }
    LeaveCriticalSection(&g_logLock);
}

void openLog() {
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%sViceMetric.log", g_dir);
    g_log = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
}

void closeLog() {
    EnterCriticalSection(&g_logLock);
    if (g_log != INVALID_HANDLE_VALUE) CloseHandle(g_log);
    g_log = INVALID_HANDLE_VALUE;
    LeaveCriticalSection(&g_logLock);
}

// ---------------------------------------------------------------- ini

void parseExcluded(const char* text) {
    const char* p = text;
    while (*p && g_settings.excludedCount < kMaxExcluded) {
        while (*p == ' ' || *p == ',' || *p == ';' || *p == '\t') ++p;
        if (!*p) break;
        char* end = nullptr;
        unsigned long long v = std::strtoull(p, &end, 0);  // 0x... or decimal
        if (end == p) {
            while (*p && *p != ',') ++p;  // unreadable entry: skip it
            continue;
        }
        if (v) g_settings.excluded[g_settings.excludedCount++] = v;
        p = end;
    }
}

// MaxSpeed=0xMODEL:180, 0xMODEL2:200
void parseCaps(const char* text) {
    const char* p = text;
    while (*p && g_settings.capCount < kMaxCaps) {
        while (*p == ' ' || *p == ',' || *p == ';' || *p == '\t') ++p;
        if (!*p) break;
        const char* item = p;
        char* end = nullptr;
        unsigned long long model = std::strtoull(p, &end, 0);
        bool ok = end != p && model != 0;
        double max = 0.0;
        if (ok) {
            p = end;
            while (*p == ' ') ++p;
            ok = *p == ':' || *p == '=';
            if (ok) {
                ++p;
                max = std::strtod(p, &end);
                ok = end != p && max > 0.0 && max < 10000.0;
                if (ok) p = end;
            }
        }
        if (ok) {
            g_settings.caps[g_settings.capCount].model = model;
            g_settings.caps[g_settings.capCount].max = (float)max;
            ++g_settings.capCount;
        } else {
            while (*p && *p != ',' && *p != ';') ++p;  // unreadable entry: skip it
            logf("MaxSpeed: ignoring unreadable entry \"%.*s\", expected 0xMODEL:180", (int)(p - item), item);
        }
    }
}

void loadSettings() {
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%sViceMetric.ini", g_dir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        logf("ViceMetric.ini not found: using defaults");

    g_settings.enabled = GetPrivateProfileIntA("ViceMetric", "Enabled", 1, path) != 0;
    g_settings.speedIndex = (int)GetPrivateProfileIntA("ViceMetric", "SpeedIndex", 0, path);
    g_settings.probe = GetPrivateProfileIntA("ViceMetric", "Probe", 0, path) != 0;
    g_settings.probeIntervalMs = (int)GetPrivateProfileIntA("ViceMetric", "ProbeIntervalMs", 250, path);
    if (g_settings.probeIntervalMs < 50) g_settings.probeIntervalMs = 50;

    char buf[1024];
    GetPrivateProfileStringA("ViceMetric", "Factor", "1.609344", buf, sizeof(buf), path);
    char* end = nullptr;
    double f = std::strtod(buf, &end);
    if (end == buf || f <= 0.0 || f > 100.0) {
        logf("Factor=%s is invalid: using 1.609344", buf);
        f = 1.609344;
    }
    g_settings.factor = f;

    GetPrivateProfileStringA("ViceMetric", "Label", "KM/H", g_settings.label, sizeof(g_settings.label), path);

    GetPrivateProfileStringA("ViceMetric", "ExcludeModels", "", buf, sizeof(buf), path);
    parseExcluded(buf);

    GetPrivateProfileStringA("ViceMetric", "MaxSpeed", "", buf, sizeof(buf), path);
    parseCaps(buf);
}

bool isExcluded(uint64_t model) {
    for (int i = 0; i < g_settings.excludedCount; ++i)
        if (g_settings.excluded[i] == model) return true;
    return false;
}

float capFor(uint64_t model) {
    for (int i = 0; i < g_settings.capCount; ++i)
        if (g_settings.caps[i].model == model) return g_settings.caps[i].max;
    return 0.0f;
}

// ---------------------------------------------------------------- screens

bool readable(const void* p, size_t n) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const uint8_t* end = (const uint8_t*)mbi.BaseAddress + mbi.RegionSize;
    return (const uint8_t*)p + n <= end;
}

struct Screen {
    void* self;
    int id;
    DWORD lastLog;
};
constexpr int kMaxScreens = 64;
Screen g_screens[kMaxScreens];
int g_screenCount = 0;
CRITICAL_SECTION g_screenLock;

// Returns the screen (created when first seen) and tells whether it is new.
Screen* screenFor(void* self, bool* first) {
    *first = false;
    EnterCriticalSection(&g_screenLock);
    Screen* s = nullptr;
    for (int i = 0; i < g_screenCount; ++i)
        if (g_screens[i].self == self) s = &g_screens[i];
    if (!s && g_screenCount < kMaxScreens) {
        s = &g_screens[g_screenCount];
        s->self = self;
        s->id = g_screenCount++;
        s->lastLog = 0;
        *first = true;
    }
    LeaveCriticalSection(&g_screenLock);
    return s;
}

void logNewScreen(const Screen* s, uint32_t count, const int32_t* index) {
    char buf[1024];
    char cap[32] = "";
    const float c = g_vehicleCap;
    if (c > 0.0f && !g_vehicleExcluded) std::snprintf(cap, sizeof(cap), ", capped at %.0f", c);
    int n = std::snprintf(buf, sizeof(buf), "screen #%d seen (object %p, %u values, vehicle 0x%016llX%s%s), source index =",
                          s->id, s->self, count, (unsigned long long)g_vehicleModel,
                          g_vehicleExcluded ? ", EXCLUDED" : "", cap);
    if (readable(index, count * sizeof(int32_t)))
        for (uint32_t i = 0; i < count && n < (int)sizeof(buf) - 16; ++i)
            n += std::snprintf(buf + n, sizeof(buf) - n, " %d", index[i]);
    logf("%s", buf);
}

void logProbe(const Screen* s, uint32_t count, const float* values, float original) {
    float mph = -1.0f;
    const float* mphGlobal = (const float*)(g_base + kRvaPlayerSpeedMph);
    if (readable(mphGlobal, sizeof(float))) mph = *mphGlobal;
    const float ms = g_nativeSpeedMs;
    char buf[2048];
    int n = std::snprintf(buf, sizeof(buf), "#%d  game_mph=%.2f  native=%.2f km/h  original_sent=%.2f  |", s->id,
                          mph, ms * 3.6f, original);
    for (uint32_t i = 0; i < count && n < (int)sizeof(buf) - 24; ++i)
        n += std::snprintf(buf + n, sizeof(buf) - n, " [%u]%.3f", i, values[i]);
    logf("%s", buf);
}

void detourInstrumentsUpdate(void* self, void* msg) {
    uint8_t* obj = (uint8_t*)self;
    float* slot = nullptr;
    float original = 0.0f;

    if (g_active && obj && obj[kOffDirty] == 1) {
        const uint32_t count = *(const uint32_t*)(obj + kOffCount);
        float* values = *(float**)(obj + kOffValues);
        const int idx = g_settings.speedIndex;
        if (values && count > 0 && count <= 128 && idx >= 0 && (uint32_t)idx < count) {
            bool first = false;
            Screen* s = screenFor(self, &first);
            if (s && first) logNewScreen(s, count, *(int32_t* const*)(obj + kOffIndex));

            original = values[idx];
            if (!g_vehicleExcluded) {
                slot = &values[idx];
                *slot = (float)(original * g_settings.factor);
                const float cap = g_vehicleCap;
                if (cap > 0.0f && *slot > cap) *slot = cap;  // needle pinned at the end of the dial
                InterlockedIncrement(&g_converted);
            }
            if (g_settings.probe && s) {
                const DWORD now = GetTickCount();
                if (first || now - s->lastLog >= (DWORD)g_settings.probeIntervalMs) {
                    s->lastLog = now;
                    logProbe(s, count, values, original);
                }
            }
        }
    }

    g_original(self, msg);

    // Put the game's value back so its next comparison works as usual.
    if (slot) *slot = original;
}

// ---------------------------------------------------------------- natives

void updateVehicle() {
    vh::api.nativeInit(vh::native::PLAYER_PED_ID);
    uint64_t* r = vh::api.nativeCall();
    vh::Entity ped;
    if (r) { ped.a = r[0]; ped.b = r[1]; }

    vh::Entity veh;
    if (!ped.null()) {
        vh::api.nativeInit(vh::native::GET_VEHICLE_PED_IS_USING);
        vh::api.nativePush64(ped.a);
        vh::api.nativePush64(ped.b);
        vh::api.nativePush64(0);
        r = vh::api.nativeCall();
        if (r) { veh.a = r[0]; veh.b = r[1]; }
    }

    if (veh.null()) {
        g_nativeSpeedMs = -1.0f;
        if (g_vehicleModel) logf("on foot");
        g_vehicleModel = 0;
        g_vehicleExcluded = 0;
        g_vehicleCap = 0.0f;
        return;
    }

    vh::api.nativeInit(vh::native::GET_ENTITY_MODEL);
    vh::api.nativePush64(veh.a);
    vh::api.nativePush64(veh.b);
    r = vh::api.nativeCall();
    const uint64_t model = r ? r[0] : 0;
    if (model != g_vehicleModel) {
        const bool excl = isExcluded(model);
        const float cap = capFor(model);
        g_vehicleExcluded = excl ? 1 : 0;
        g_vehicleCap = cap;
        g_vehicleModel = model;
        char extra[96] = "";
        if (excl)
            std::snprintf(extra, sizeof(extra), " (in ExcludeModels: not converted)");
        else if (cap > 0.0f)
            std::snprintf(extra, sizeof(extra), " (MaxSpeed: display capped at %.0f)", cap);
        logf("vehicle: model 0x%016llX%s", (unsigned long long)model, extra);
    }

    if (g_settings.probe) {
        vh::api.nativeInit(vh::native::GET_ENTITY_SPEED);
        vh::api.nativePush64(veh.a);
        vh::api.nativePush64(veh.b);
        r = vh::api.nativeCall();
        float speed = -1.0f;
        if (r) std::memcpy(&speed, r, sizeof(float));
        g_nativeSpeedMs = speed;
    }
}

// ---------------------------------------------------------------- startup

void start() {
    g_started = true;
    const uint32_t build = vh::api.getGameVersion();
    g_base = vh::api.getGameBase();
    const uint32_t hookVer = vh::api.getHookVersion ? vh::api.getHookVersion() : 0;
    logf("ViceMetric %s, ViceHook %06X, game build %u, image at %p", kVersion, hookVer, build, (void*)g_base);
    logf("settings: Enabled=%d Factor=%.6f SpeedIndex=%d Label=%s Probe=%d ExcludeModels=%d model(s) "
         "MaxSpeed=%d model(s)",
         g_settings.enabled, g_settings.factor, g_settings.speedIndex, g_settings.label, g_settings.probe,
         g_settings.excludedCount, g_settings.capCount);

    if (!g_settings.enabled) {
        logf("Enabled=0: no hook installed, the game is untouched");
        return;
    }
    if (build != kGameBuild) {
        logf("build %u is not supported (expected %u): ViceMetric disables itself", build, kGameBuild);
        return;
    }
    if (!g_base) {
        logf("no game image: ViceMetric disables itself");
        return;
    }

    void* target = (void*)(g_base + kRvaInstrumentsUpdate);
    const char* err = g_hook.install(target, (void*)&detourInstrumentsUpdate, kInstrumentsPrologue,
                                     sizeof(kInstrumentsPrologue));
    if (err) {
        logf("dashboard hook (game+0x%llX) failed: %s. ViceMetric disables itself",
             (unsigned long long)kRvaInstrumentsUpdate, err);
        return;
    }
    g_original = (FnInstrumentsUpdate)g_hook.trampoline();
    g_active = 1;
    logf("dashboard hook installed (game+0x%llX): value [%d] is multiplied by %.6f",
         (unsigned long long)kRvaInstrumentsUpdate, g_settings.speedIndex, g_settings.factor);
    logf("label: the screen still reads \"MPH\" (drawn in the game files), Label=%s is not applied yet",
         g_settings.label);
    if (g_settings.probe) logf("Probe=1: values sent to the screens are logged here too");
}

void scriptMain() {
    if (!g_started) start();
    DWORD lastStat = GetTickCount();
    for (;;) {
        if (g_active) {
            updateVehicle();
            const DWORD now = GetTickCount();
            if (now - lastStat >= 60000) {  // one summary per minute
                lastStat = now;
                const LONG n = InterlockedExchange(&g_converted, 0);
                if (n) logf("summary: %ld sends converted in 1 min, %d screen(s) seen", (long)n, g_screenCount);
            }
        }
        vh::api.scriptWait(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    switch (reason) {
        case DLL_PROCESS_ATTACH: {
            g_module = module;
            DisableThreadLibraryCalls(module);
            InitializeCriticalSection(&g_logLock);
            InitializeCriticalSection(&g_screenLock);
            char path[MAX_PATH];
            DWORD n = GetModuleFileNameA(module, path, MAX_PATH);
            if (n && n < MAX_PATH) {
                char* slash = std::strrchr(path, '\\');
                if (slash) slash[1] = '\0';
                std::snprintf(g_dir, sizeof(g_dir), "%s", path);
            }
            openLog();
            loadSettings();
            if (!vh::api.load()) {
                logf("ViceMetric %s: ViceHook.dll missing or incomplete, doing nothing", kVersion);
                return TRUE;
            }
            vh::api.scriptRegister(module, &scriptMain);
            break;
        }
        case DLL_PROCESS_DETACH:
            g_active = 0;
            if (g_hook.installed()) {
                g_hook.remove();
                logf("hook removed (unloading)");
            }
            if (vh::api.scriptUnregister) vh::api.scriptUnregister(g_module);
            closeLog();
            break;
    }
    return TRUE;
}
