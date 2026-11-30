#pragma once
// Small helpers shared by EarlyPatches / FpsFixes / SampDamageFix.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstring>
#include <tlhelp32.h>
#include <vector>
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

// Suspends every other thread of this process, reports each one's CONTEXT to on_freeze,
// runs `run`, then resumes them (this safetyhook version has no execute_while_frozen).
namespace spike {
using ThreadId = DWORD;
using ThreadHandle = HANDLE;
using ThreadContext = void*;  // really a CONTEXT*

template <typename Run, typename Freeze>
void execute_while_frozen(const Run& run, const Freeze& on_freeze) {
    struct T { DWORD id; HANDLE h; };
    std::vector<T> ts;
    const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 e{};
        e.dwSize = sizeof e;
        if (Thread32First(snap, &e)) {
            do {
                if (e.th32OwnerProcessID == pid && e.th32ThreadID != me) {
                    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, e.th32ThreadID);
                    if (h) {
                        if (SuspendThread(h) != static_cast<DWORD>(-1)) ts.push_back({e.th32ThreadID, h});
                        else CloseHandle(h);
                    }
                }
                e.dwSize = sizeof e;
            } while (Thread32Next(snap, &e));
        }
        CloseHandle(snap);
    }
    for (auto& t : ts) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(t.h, &ctx)) on_freeze(t.id, t.h, static_cast<ThreadContext>(&ctx));
    }
    run();
    for (auto& t : ts) { ResumeThread(t.h); CloseHandle(t.h); }
}
}
