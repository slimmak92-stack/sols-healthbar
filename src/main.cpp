// chabar.asi - circle health/armour bar over player heads
// GTA SA 1.0 US + SA-MP 0.3.7-R1 / 0.3.7-R3-1
// Style: one row of 10 small circles. Yellow = armour, red = health, dark red = lost. Lost health drains with a pale trail.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>
#include <MinHook.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <intrin.h>
#include <wingdi.h>
#include <cstring>

namespace {

// ================= CONFIG (tune here) =================
constexpr float kDotOuter   = 6.0f;   // black outline circle diameter (px)
constexpr float kDotInner   = 4.0f;   // colored circle diameter (px)
constexpr float kStep       = 6.0f;   // distance between circle centers (px)
constexpr float kBaseY      = 21.0f;  // bar offset below nametag point (px)

constexpr float kFadeStart  = 25.0f;  // fully visible up to here (meters)
constexpr float kFadeEnd    = 50.0f;  // invisible from here (meters)
constexpr float kScaleNear  = 1.00f;  // size at close range
constexpr float kScaleFar   = 0.60f;  // size at kFadeEnd
constexpr float kScaleFrom  = 10.0f;  // meters where shrinking begins

// colors (RGB)
constexpr DWORD kHealthFill  = 0xD21414; // bright red
constexpr DWORD kEmptyFill   = 0x4A0A0A; // dark red (lost health)
constexpr DWORD kArmourFill  = 0xF2B705; // yellow/orange (armour)
constexpr DWORD kTrailFill   = 0xFFE9C8; // pale "just lost" trail
constexpr DWORD kOutline     = 0x000000;

// drain animation
constexpr float kTrailHold   = 0.35f; // seconds the trail stays before draining
constexpr float kTrailSpeed  = 5.0f;  // drain speed (higher = faster)
constexpr float kTrailMinHps = 12.0f; // minimum drain speed (hp per second)
constexpr float kMatchRadius = 4.0f;  // meters, to re-identify a player between frames

// Set true to skip drawing healthbars while a SA-MP dialog is open
constexpr bool kSkipWhenDialogOpen = false;

// nametag font (SA-MP R1). Same as /fontsize but ONLY for the nametag font, chat stays normal.
// /fontsize -3 = 6 px smaller (SA-MP does fontsize*2). Do NOT also type /fontsize -3.
constexpr bool kShrinkNametagFont = true;
constexpr int  kNametagFontShrink = 6;
// ======================================================

constexpr uintptr_t kGameDevicePtr   = 0xC97C28;
constexpr uintptr_t kCalcScreenCoors = 0x70CE30;
constexpr DWORD kEP_R1 = 0x31DF13, kEP_R3_1 = 0xCC4D0;
constexpr DWORD kOff_R1 = 0x689C0, kOff_R3_1 = 0x6C930;

// SA-MP CDialog** pointer offsets and iIsOpen offset
constexpr DWORD kDialogPtr_R1 = 0x21A0B8, kDialogPtr_R3_1 = 0x26E898;
constexpr DWORD kDialogOpenOff_R1 = 0x28, kDialogOpenOff_R3_1 = 0x28;

constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr int kSquares = 10;
constexpr int kSeg = 12; // circle smoothness (tiny circles, 12 is plenty)
constexpr float kPi = 3.14159265358979323846f;

struct Vec3 { float x, y, z; };
struct TLVertex { float x, y, z, rhw; D3DCOLOR color; };
using CalcScreenCoors_t = bool(__cdecl*)(const Vec3*, Vec3*, float*, float*, bool, bool);

// 10 circles * 6 layers * kSeg triangles * 3 verts
std::array<TLVertex, kSquares * 6 * kSeg * 3> g_buf{};
struct Tab { float c[kSeg + 1], s[kSeg + 1]; Tab() { for (int i = 0; i <= kSeg; ++i) { c[i] = std::cos(2.0f * kPi * i / kSeg); s[i] = std::sin(2.0f * kPi * i / kSeg); } } };
const Tab g_tab;
size_t g_n = 0;
HMODULE g_self = nullptr;
uintptr_t g_sampBase = 0;
DWORD g_sampEp = 0;
HANDLE g_initThread = nullptr;
volatile LONG g_running = 1;
bool g_hooked = false;
bool g_mhInit = false;

void Log(const char* fmt, ...) {
    char path[MAX_PATH];
    if (!GetModuleFileNameA(g_self, path, MAX_PATH)) return;
    char* dot = strrchr(path, '.');
    if (dot) strcpy_s(dot, path + MAX_PATH - dot, ".log");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "a") != 0 || !f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

IDirect3DDevice9* GetDevice() { return *reinterpret_cast<IDirect3DDevice9**>(kGameDevicePtr); }

bool IsSampDialogOpen() {
    if (!g_sampBase) return false;
    DWORD ptrOff = 0, openOff = 0;
    if (g_sampEp == kEP_R1) { ptrOff = kDialogPtr_R1; openOff = kDialogOpenOff_R1; }
    else if (g_sampEp == kEP_R3_1) { ptrOff = kDialogPtr_R3_1; openOff = kDialogOpenOff_R3_1; }
    else return false;

    uintptr_t pDialogAddr = g_sampBase + ptrOff;
    if (IsBadReadPtr(reinterpret_cast<void*>(pDialogAddr), sizeof(uintptr_t))) return false;
    uintptr_t pDialog = *reinterpret_cast<uintptr_t*>(pDialogAddr);
    if (!pDialog || IsBadReadPtr(reinterpret_cast<void*>(pDialog + openOff), sizeof(int))) return false;

    int isOpen = *reinterpret_cast<int*>(pDialog + openOff);
    return isOpen != 0;
}

// Filled circle (triangle fan as triangle list). Everything right of clipX is cut off (for partial fill).
void PushCircle(float cx, float cy, float diameter, D3DCOLOR c, float clipX) {
    if (g_n + kSeg * 3 > g_buf.size()) return;
    const float r = diameter * 0.5f;
    const float ccx = std::min(cx, clipX);
    for (int i = 0; i < kSeg; ++i) {
        g_buf[g_n++] = {ccx, cy, 0, 1, c};
        g_buf[g_n++] = {std::min(cx + g_tab.c[i] * r, clipX), cy + g_tab.s[i] * r, 0, 1, c};
        g_buf[g_n++] = {std::min(cx + g_tab.c[i + 1] * r, clipX), cy + g_tab.s[i + 1] * r, 0, 1, c};
    }
}

inline float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline DWORD WithA(DWORD a, DWORD rgb) { return (a << 24) | rgb; }

// One row of 10 circles. Layers (bottom -> top):
// black outline, dark empty, pale health trail, red health, pale armour trail, yellow armour.
void PushBar(float cx0, float y, float hp, float hpShown, float ar, float arShown, DWORD alpha, float s) {
    const float step = kStep * s, outer = kDotOuter * s, inner = kDotInner * s;
    const float startX = std::floor(cx0 - step * kSquares * 0.5f + step * 0.5f);
    const float cy = std::floor(y);
    const DWORD trailA = (alpha * 217u) / 255u;
    for (int i = 0; i < kSquares; ++i) {
        const float cx = startX + std::floor(step * i);
        const float left = cx - inner * 0.5f;
        auto layer = [&](float amount, DWORD a, DWORD rgb) {
            const float f = Clamp01(amount / 10.0f - i);
            if (f > 0.0f) PushCircle(cx, cy, inner, WithA(a, rgb), left + inner * f);
        };
        PushCircle(cx, cy, outer, WithA(alpha, kOutline), 1e9f);
        PushCircle(cx, cy, inner, WithA(alpha, kEmptyFill), 1e9f);
        layer(hpShown, trailA, kTrailFill);
        layer(hp, alpha, kHealthFill);
        layer(arShown, trailA, kTrailFill);
        layer(ar, alpha, kArmourFill);
    }
}

// ---- per-player drain animation (SA-MP gives no player id, so we match by world position) ----
struct Tracked {
    Vec3 pos{}; float hp = 0, ar = 0, hpShown = 0, arShown = 0, holdHp = 0, holdAr = 0;
    double lastT = 0; unsigned lastFrame = 0; bool used = false;
};
std::array<Tracked, 64> g_tr{};
unsigned g_frame = 1;
double g_lastCallT = 0;

double NowSec() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return q; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

void StepTrail(float cur, float& prev, float& shown, float& hold, float dt) {
    if (cur < prev - 0.01f) { hold = kTrailHold; if (shown < prev) shown = prev; }
    prev = cur;
    if (cur >= shown) { shown = cur; hold = 0; return; }
    if (hold > 0) { hold -= dt; return; }
    float d = shown - cur;
    float v = std::max(d * kTrailSpeed, kTrailMinHps);
    shown = std::max(cur, shown - v * dt);
}

Tracked& GetTracked(const Vec3& p, float hp, float ar, double now) {
    if (now - g_lastCallT > 0.0015) ++g_frame; // new frame
    g_lastCallT = now;
    Tracked* best = nullptr; float bd = kMatchRadius * kMatchRadius;
    Tracked* free_ = nullptr;
    for (auto& t : g_tr) {
        if (!t.used || now - t.lastT > 2.0) { if (!free_) free_ = &t; continue; }
        if (t.lastFrame == g_frame) continue;
        float dx = t.pos.x - p.x, dy = t.pos.y - p.y, dz = t.pos.z - p.z;
        float d = dx * dx + dy * dy + dz * dz;
        if (d < bd) { bd = d; best = &t; }
    }
    if (!best) {
        if (!free_) { free_ = &g_tr[0]; for (auto& t : g_tr) if (t.lastT < free_->lastT) free_ = &t; }
        *free_ = Tracked{}; free_->used = true; free_->hp = free_->hpShown = hp; free_->ar = free_->arShown = ar;
        free_->lastT = now; best = free_;
    }
    float dt = (float)std::min(0.1, std::max(0.0, now - best->lastT));
    best->pos = p; best->lastT = now; best->lastFrame = g_frame;
    StepTrail(hp, best->hp, best->hpShown, best->holdHp, dt);
    StepTrail(ar, best->ar, best->arShown, best->holdAr, dt);
    return *best;
}

struct StateGuard {
    IDirect3DDevice9* d;
    static constexpr D3DRENDERSTATETYPE kRS[11] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
        D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE,
        D3DRS_SCISSORTESTENABLE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[4] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
    DWORD rs[11]{}, tss[4]{}, fvf = 0;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;

    explicit StateGuard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 11; ++i) d->GetRenderState(kRS[i], &rs[i]);
        for (int i = 0; i < 4; ++i) d->GetTextureStageState(0, kTSS[i], &tss[i]);
        d->GetTexture(0, &tex); d->GetFVF(&fvf); d->GetVertexShader(&vs); d->GetPixelShader(&ps);

        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetTexture(0, nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        d->SetFVF(kFVF);
    }
    ~StateGuard() {
        for (int i = 0; i < 11; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < 4; ++i) d->SetTextureStageState(0, kTSS[i], tss[i]);
        d->SetTexture(0, tex);
        if (tex) tex->Release();
        d->SetFVF(fvf);
        d->SetVertexShader(vs);
        if (vs) vs->Release();
        d->SetPixelShader(ps);
        if (ps) ps->Release();
    }
};

// Replaces CPlayerTags::DrawHealthBar (thiscall). Original not called.
void __fastcall Hooked_DrawHealthBar(void*, void*, Vec3* pos, float health, float armour, float dist) {
    if (!pos || !std::isfinite(dist) || dist >= kFadeEnd) return;
    if (kSkipWhenDialogOpen && IsSampDialogOpen()) return;

    float t = (dist <= kFadeStart) ? 1.0f : 1.0f - (dist - kFadeStart) / (kFadeEnd - kFadeStart);
    t = std::max(0.0f, std::min(1.0f, t));
    const DWORD a = static_cast<DWORD>(t * 255.0f);
    if (a == 0) return;

    float k = (dist <= kScaleFrom) ? 0.0f : (dist - kScaleFrom) / (kFadeEnd - kScaleFrom);
    k = std::max(0.0f, std::min(1.0f, k));
    const float s = kScaleNear + (kScaleFar - kScaleNear) * k;

    IDirect3DDevice9* dev = GetDevice();
    if (!dev) return;

    Vec3 world{pos->x, pos->y, dist * 0.047499999f + pos->z + 0.2f};
    Vec3 scr{};
    float w = 0.0f, h = 0.0f;
    if (!reinterpret_cast<CalcScreenCoors_t>(kCalcScreenCoors)(&world, &scr, &w, &h, false, true)) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp))) return;
    if (scr.x < 0 || scr.y < 0 || scr.x > (float)vp.Width || scr.y > (float)vp.Height) return;

    health = std::max(0.0f, std::min(health, 100.0f));
    armour = std::max(0.0f, std::min(armour, 100.0f));
    if (health <= 0.0f && armour <= 0.0f) return;

    Tracked& tr = GetTracked(*pos, health, armour, NowSec());

    g_n = 0;
    PushBar(scr.x, scr.y + kBaseY * s, health, tr.hpShown, armour, tr.arShown, a, s);
    if (g_n == 0) return;

    StateGuard guard(dev);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_n / 3), g_buf.data(), sizeof(TLVertex));
}

// ---- nametag font height (samp.dll R1: 0x100b3c60 = base(14/16/18/20 by screen width) + fontsize*2) ----
// Only caller is the function that builds the nametag/3D text fonts (0x1006728a), chat uses a different getter.
constexpr DWORD kOff_FontHeight_R1 = 0xB3C60;
using FontHeight_t = int(__cdecl*)();
FontHeight_t g_origFontHeight = nullptr;

int __cdecl Hooked_FontHeight() {
    int h = g_origFontHeight();
    if (!kShrinkNametagFont) return h;
    return std::max(6, h - kNametagFontShrink);
}

bool HookFontHeight(uintptr_t base) {
    const uintptr_t addr = base + kOff_FontHeight_R1;
    // mov eax,[0xC17044] ; cmp eax,0x400  -> makes sure this is the exact R1 function
    static const unsigned char sig[10] = {0xA1, 0x44, 0x70, 0xC1, 0x00, 0x3D, 0x00, 0x04, 0x00, 0x00};
    for (int i = 0; i < 1500 && InterlockedCompareExchange(&g_running, 1, 1); ++i) { // wait up to ~30 s
        if (!IsBadReadPtr(reinterpret_cast<void*>(addr), sizeof(sig)) && memcmp(reinterpret_cast<void*>(addr), sig, sizeof(sig)) == 0) {
            MH_STATUS st = MH_CreateHook(reinterpret_cast<LPVOID>(addr), reinterpret_cast<LPVOID>(&Hooked_FontHeight),
                                         reinterpret_cast<LPVOID*>(&g_origFontHeight));
            if (st == MH_OK) st = MH_EnableHook(reinterpret_cast<LPVOID>(addr));
            Log("chabar: nametag font height hook: %s", MH_StatusToString(st));
            return st == MH_OK;
        }
        Sleep(20);
    }
    Log("chabar: font height signature not found (not R1?)");
    return false;
}

DWORD WINAPI InitThread(LPVOID) {
    Log("chabar: init thread start");
    if (MH_Initialize() != MH_OK) { Log("chabar: MH_Initialize failed"); return 0; }
    g_mhInit = true;

    // 1) wait for samp.dll as early as possible (font is built soon after D3D starts)
    HMODULE samp = nullptr;
    while (InterlockedCompareExchange(&g_running, 1, 1)) {
        samp = GetModuleHandleA("samp.dll");
        if (samp) break;
        Sleep(2);
    }
    if (!samp) { Log("chabar: samp.dll not found"); return 0; }

    auto base = reinterpret_cast<uintptr_t>(samp);
    const LONG ntOff = *reinterpret_cast<LONG*>(base + 0x3C);
    const DWORD ep = *reinterpret_cast<DWORD*>(base + ntOff + 0x28);
    g_sampBase = base;
    g_sampEp = ep;
    Log("chabar: samp.dll entry point 0x%X", ep);

    DWORD off = 0;
    if (ep == kEP_R1) off = kOff_R1;
    else if (ep == kEP_R3_1) off = kOff_R3_1;
    else { Log("chabar: unsupported SA-MP version"); return 0; }

    // 2) nametag font height (R1 only)
    if (ep == kEP_R1) HookFontHeight(base);

    // 3) health bar hook once the game device exists
    while (InterlockedCompareExchange(&g_running, 1, 1) && !GetDevice()) Sleep(100);
    Sleep(1000);

    MH_STATUS st = MH_CreateHook(reinterpret_cast<LPVOID>(base + off), reinterpret_cast<LPVOID>(&Hooked_DrawHealthBar), nullptr);
    if (st != MH_OK) { Log("chabar: MH_CreateHook failed: %s", MH_StatusToString(st)); return 0; }
    st = MH_EnableHook(reinterpret_cast<LPVOID>(base + off));
    if (st != MH_OK) { Log("chabar: MH_EnableHook failed: %s", MH_StatusToString(st)); return 0; }
    g_hooked = true;
    Log("chabar: hook OK at samp.dll+0x%X", off);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        g_initThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_running, 0);
        if (g_mhInit) { MH_DisableHook(MH_ALL_HOOKS); MH_Uninitialize(); g_mhInit = false; g_hooked = false; }
        if (g_initThread) { CloseHandle(g_initThread); g_initThread = nullptr; }
    }
    return TRUE;
}