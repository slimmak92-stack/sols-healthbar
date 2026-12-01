
#include "OwnBubble.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "spike_abi.h"
#include "ServerTrust.h"
#include "HostApi.h"

namespace ownbubble {
namespace {

constexpr uint8_t   kOp = 61, kAckInfo = 1;
constexpr uintptr_t kBubbleDraw = 0x66950, kLabelBegin = 0x6B6B0, kLabelEnd = 0x6B6C0, kLabelDraw = 0x6B6D0;
constexpr uintptr_t kWrap = 0x171A0, kLabel = 0x2AC9EC;
constexpr uintptr_t kKBase = 0x11BCC8, kKLine = 0x1181C0, kKLineCam = 0x11BCD0, kKCam = 0x11BCCC;
const uint8_t kBubbleDrawHead[6] = { 0x83, 0xEC, 0x28, 0x56, 0x8B, 0xF1 };
constexpr uintptr_t kPlayerPed = 0xB6F5F0;
constexpr uintptr_t kFnBonePos = 0x5E4280;
constexpr uintptr_t kCamPos = 0xB6F9CC;
constexpr size_t    kMaxText = 144;

struct Vec3 { float x, y, z; };

void (*g_log)(const char*) = nullptr;
const HostApi* g_host = nullptr;
uintptr_t g_samp = 0;
safetyhook::InlineHook g_hook;

bool     g_active = false, g_wrapped = false;
char     g_text[256] = {};
uint32_t g_argb = 0, g_start = 0, g_expire = 0;
int      g_lines = 1;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

void Ack(uint8_t code, const char* msg) {
    if (g_host && g_host->SendAck) g_host->SendAck(g_host->wireVer, kOp, code, msg);
}

float SampF(uintptr_t rva) { return *reinterpret_cast<const float*>(g_samp + rva); }

void DrawOwn() {
    if (!g_active || !g_samp || servertrust::Get() != servertrust::Trusted) return;
    if (GetTickCount() - g_start > g_expire) { g_active = false; return; }
    void* label = *reinterpret_cast<void**>(g_samp + kLabel);
    uint8_t* ped = *reinterpret_cast<uint8_t**>(kPlayerPed);
    if (!label || !ped || !*reinterpret_cast<void**>(ped + 0x18) || !(ped[0x1C] & 0x80)) return;
    if (!g_wrapped) {
        g_lines = reinterpret_cast<int(__cdecl*)(char*, int, int)>(g_samp + kWrap)(g_text, 0x24, 0xC);
        if (g_lines < 1) g_lines = 1;
        g_wrapped = true;
    }
    Vec3 head{};
    reinterpret_cast<void(__thiscall*)(void*, Vec3*, unsigned, bool)>(kFnBonePos)(ped, &head, 8, false);
    const Vec3 cam = *reinterpret_cast<const Vec3*>(kCamPos);
    const float dx = head.x - cam.x, dy = head.y - cam.y, dz = head.z - cam.z;
    const float camDist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (camDist < 1.5f) return;
    const float n = static_cast<float>(g_lines - 1);
    Vec3 pos = head;
    pos.z += SampF(kKBase) + n * SampF(kKLine) + camDist * (n * SampF(kKLineCam) + SampF(kKCam));
    reinterpret_cast<void(__thiscall*)(void*)>(g_samp + kLabelBegin)(label);
    reinterpret_cast<void(__thiscall*)(void*, Vec3*, char*, uint32_t, BOOL, BOOL)>(g_samp + kLabelDraw)(label, &pos, g_text, g_argb, TRUE, FALSE);
    reinterpret_cast<void(__thiscall*)(void*)>(g_samp + kLabelEnd)(label);
}

void DrawOwnSafe() {
    __try {
        DrawOwn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_active = false;
        static DWORD s_said = 0;
        if (!s_said || GetTickCount() - s_said >= 60000) { s_said = GetTickCount(); Logf("own bubble: the draw faulted"); }
    }
}

void __fastcall HookBubbleDraw(void* bubbles, void*) {
    g_hook.thiscall<void>(bubbles);
    DrawOwnSafe();
}

}

void OnOp(const uint8_t* d, size_t n, size_t off, const HostApi* host) {
    g_host = host;
    if (off >= n) return;
    const uint8_t action = d[off++];
    if (action == 0) {
        Ack(kAckInfo, "bubble ready");
        return;
    }
    if (action == 2) { g_active = false; return; }
    if (action != 1 || off + 13 > n) return;
    uint32_t rgba = 0, expire = 0;
    float distance = 0.0f;
    std::memcpy(&rgba, d + off, 4);
    std::memcpy(&distance, d + off + 4, 4);
    std::memcpy(&expire, d + off + 8, 4);
    const size_t len = d[off + 12];
    off += 13;
    if (len > kMaxText || off + len > n) return;
    std::memcpy(g_text, d + off, len);
    g_text[len] = '\0';
    g_argb = (rgba >> 8) | 0xFF000000u;
    g_expire = expire;
    g_start = GetTickCount();
    g_wrapped = false;
    g_lines = 1;
    g_active = true;
    (void)distance;
}

void Reset() {
    g_active = false;
}

void Install(uintptr_t sampBase, void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried || !sampBase) return;
    s_tried = true;
    g_samp = sampBase;
    g_log = log;
    uint8_t head[sizeof kBubbleDrawHead] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(sampBase + kBubbleDraw), head, sizeof head) || std::memcmp(head, kBubbleDrawHead, sizeof head) != 0) {
        Logf("own bubble: samp's chat bubble draw is not where 0.3DL R1 has it -- no own bubble");
        return;
    }
    g_hook = safetyhook::create_inline(reinterpret_cast<void*>(sampBase + kBubbleDraw), reinterpret_cast<void*>(&HookBubbleDraw));
    Logf("own bubble: chat bubble draw hook %s", static_cast<bool>(g_hook) ? "ok" : "FAILED");
}

void Uninstall() {
    g_hook.reset();
}

}
