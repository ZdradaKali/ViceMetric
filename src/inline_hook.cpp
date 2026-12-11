#include "inline_hook.h"
#include <tlhelp32.h>
#include <cstring>

namespace {

// Suspends every other thread of the process while patching, and moves any thread
// sitting inside the patched bytes (same approach as MinHook).
class ThreadFreezer {
public:
    ThreadFreezer(uint8_t* from, uint8_t* to, size_t size)
        : from_(from), to_(to), size_(size) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 te;
        te.dwSize = sizeof(te);
        const DWORD pid = GetCurrentProcessId();
        const DWORD self = GetCurrentThreadId();
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
                if (count_ >= kMax) break;
                HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT,
                                      FALSE, te.th32ThreadID);
                if (!t) continue;
                if (SuspendThread(t) == (DWORD)-1) { CloseHandle(t); continue; }
                threads_[count_++] = t;
                moveOut(t);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }
    ~ThreadFreezer() {
        for (size_t i = 0; i < count_; ++i) {
            ResumeThread(threads_[i]);
            CloseHandle(threads_[i]);
        }
    }

private:
    void moveOut(HANDLE t) {
        if (!to_) return;
        CONTEXT ctx;
        std::memset(&ctx, 0, sizeof(ctx));
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(t, &ctx)) return;
        const uint64_t rip = ctx.Rip;
        const uint64_t lo = (uint64_t)from_;
        if (rip >= lo && rip < lo + size_) {
            ctx.Rip = (uint64_t)to_ + (rip - lo);
            SetThreadContext(t, &ctx);
        }
    }

    static constexpr size_t kMax = 1024;
    HANDLE threads_[kMax] = {};
    size_t count_ = 0;
    uint8_t* from_;
    uint8_t* to_;
    size_t size_;
};

}  // namespace

void InlineHook::writeAbsJump(uint8_t* at, const void* to) {
    // jmp qword ptr [rip+0] ; dq to
    at[0] = 0xFF;
    at[1] = 0x25;
    at[2] = at[3] = at[4] = at[5] = 0x00;
    std::memcpy(at + 6, &to, sizeof(to));
}

bool InlineHook::patch(const uint8_t* bytes) {
    DWORD old = 0;
    if (!VirtualProtect(target_, size_, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(target_, bytes, size_);
    DWORD tmp = 0;
    VirtualProtect(target_, size_, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), target_, size_);
    return true;
}

const char* InlineHook::install(void* target, void* detour, const uint8_t* expected, size_t size) {
    if (installed_) return "already installed";
    if (!target || !detour) return "null address";
    if (size < 14 || size > sizeof(original_)) return "invalid patch size";

    target_ = (uint8_t*)target;
    size_ = size;

    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(target_, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT)
        return "target function is not in memory";
    if (std::memcmp(target_, expected, size_) != 0)
        return "target bytes do not match (different game version?)";
    std::memcpy(original_, target_, size_);

    // Trampoline: original bytes, then a jump back to the rest of the function.
    trampoline_ = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!trampoline_) return "VirtualAlloc failed";
    std::memcpy(trampoline_, original_, size_);
    writeAbsJump(trampoline_ + size_, target_ + size_);
    FlushInstructionCache(GetCurrentProcess(), trampoline_, 64);

    uint8_t jump[32];
    std::memset(jump, 0x90, sizeof(jump));  // NOPs after the jump
    writeAbsJump(jump, detour);

    {
        ThreadFreezer freeze(target_, trampoline_, size_);
        if (!patch(jump)) return "VirtualProtect failed";
    }
    installed_ = true;
    return nullptr;
}

void InlineHook::remove() {
    if (!installed_) return;
    {
        // A thread stopped inside our jump is moved to the same offset in the trampoline.
        ThreadFreezer freeze(target_, trampoline_, size_);
        patch(original_);
    }
    installed_ = false;
}
