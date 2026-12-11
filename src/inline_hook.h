// Minimal x64 inline hook: overwrites the start of a function with an absolute jump
// to our detour, and builds a trampoline that replays the original bytes.
// Only valid when the overwritten bytes contain no RIP-relative instruction
// (checked before patching by comparing with the expected bytes).
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>

class InlineHook {
public:
    // target  : address of the game function
    // detour  : our function
    // expected: bytes expected at the start of the target (at least 14)
    // size    : number of bytes overwritten (instruction boundary, >= 14)
    // Returns an error message, or nullptr once the hook is installed.
    const char* install(void* target, void* detour, const uint8_t* expected, size_t size);

    // Restores the original bytes. The trampoline is deliberately not freed:
    // a game thread could still be running inside it.
    void remove();

    bool installed() const { return installed_; }
    void* trampoline() const { return trampoline_; }

private:
    static void writeAbsJump(uint8_t* at, const void* to);
    bool patch(const uint8_t* bytes);

    uint8_t* target_ = nullptr;
    uint8_t* trampoline_ = nullptr;
    uint8_t original_[32] = {};
    size_t size_ = 0;
    bool installed_ = false;
};
