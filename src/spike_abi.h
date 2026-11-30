#pragma once
// Small helpers shared by EarlyPatches / FpsFixes / SampDamageFix.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstring>
#include <safetyhook.hpp>

// Copy n bytes from src to dst; returns false instead of crashing if src is unreadable.
inline bool SafeCopy(const void* src, void* dst, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <typename T>
inline bool SafeRead(const void* src, T& out) {
    return SafeCopy(src, &out, sizeof(T));
}
