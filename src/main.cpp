// chabar.asi - circle health/armour bars over player heads
// GTA SA 1.0 US + SA-MP 0.3.7-R1 / 0.3.7-R3-1
// Style: always 10 circles. Filled = bright, empty = dark. Health 50 -> 5 bright + 5 dark.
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
#include <cstring>

namespace {

// ================= CONFIG (tune here) =================
constexpr float kOuterSize  = 7.0f;   // outline circle diameter (px)
constexpr float kInnerSize  = 5.0f;   // fill circle diameter (px)
constexpr float kStep       = 7.0f;   // distance between circle centers (px)
constexpr float kBaseY      = 21.0f;  // bar offset below nametag point (px)
constexpr float kArmourGap  = 9.0f;   // gap between armour bar and health bar (px)

constexpr float kFadeStart  = 25.0f;  // fully visible up to here (meters)
constexpr float kFadeEnd    = 50.0f;  // invisible from here (meters)
constexpr float kScaleNear  = 1.00f;  // size at close range
constexpr float kScaleFar   = 0.60f;  // size at kFadeEnd
constexpr float kScaleFrom  = 10.0f;  // meters where shrinking begins

constexpr DWORD kHealthFill  = 0xB22222; // bright red
constexpr DWORD kHealthEmpty = 0x3B0D0D; // dark red
constexpr DWORD kArmourFill  = 0xDDDDDD; // light gray
constexpr DWORD kArmourEmpty = 0x333333; // dark gray
constexpr DWORD kOutline     = 0x000000;

constexpr int kSegments = 14; // circle smoothness (small circles: 14 is plenty)
// ======================================================

constexpr uintptr_t kGameDevicePtr   = 0xC97C28;
constexpr uintptr_t kCalcScreenCoors = 0x70CE30;
constexpr DWORD kEP_R1 = 0x31DF13, kEP_R3_1 = 0xCC4D0;
constexpr DWORD kOff_R1 = 0x689C0, kOff_R3_1 = 0x6C930;
constexpr float kPi = 3.14159265358979323846f;
constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr int kCircles = 10;

struct Vec3 { float x, y, z; };
struct TLVertex { float x, y, z, rhw; D3DCOLOR color; };
using CalcScreenCoors_t = bool(__cdecl*)(const Vec3*, Vec3*, float*, float*, bool, bool);

std::array<float, kSegments + 1> g_cos{}, g_sin{};
// 2 bars * 10 circles * 2 layers * segments * 3 verts
std::array<TLVertex, 2 * kCircles * 2 * kSegments * 3> g_buf{};
size_t g_n = 0;
HMODULE g_self = nullptr;
HANDLE g_initThread = nullptr;
volatile LONG g_running = 1;
bool g_hooked = false;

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

void PushCircle(float cx, float cy, float diameter, D3DCOLOR c) {
    if (g_n + kSegments * 3 > g_buf.size()) return;
    const float r = diameter * 0.5f;
    for (int i = 0; i < kSegments; ++i) {
        g_buf[g_n++] = {cx, cy, 0.0f, 1.0f, c};
        g_buf[g_n++] = {cx + g_cos[i] * r, cy + g_sin[i] * r, 0.0f, 1.0f, c};
        g_buf[g_n++] = {cx + g_cos[i + 1] * r, cy + g_sin[i + 1] * r, 0.0f, 1.0f, c};
    }
}

// Always 10 circles. filled = ceil(amount/10).
void PushBar(float x, float y, float amount, D3DCOLOR fill, D3DCOLOR empty, D3DCOLOR outline, float s) {
    amount = std::max(0.0f, std::min(amount, 100.0f));
    const int filled = static_cast<int>(std::ceil(amount / 10.0f));
    const float step = kStep * s;
    float cx = std::floor(x - (step * kCircles) * 0.5f + step * 0.5f) + 0.5f;
    const float cy = std::floor(y) + 0.5f;
    for (int i = 0; i < kCircles; ++i) {
        PushCircle(cx, cy, kOuterSize * s, outline);
        PushCircle(cx, cy, kInnerSize * s, i < filled ? fill : empty);
        cx += step;
    }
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
        d->SetVertexShader(nullptr); d->SetPixelShader(nullptr); d->SetTexture(0, nullptr);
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
        d->SetTexture(0, tex); if (tex) tex->Release();
        d->SetFVF(fvf);
        d->SetVertexShader(vs); if (vs) vs->Release();
        d->SetPixelShader(ps); if (ps) ps->Release();
    }
};

// Replaces CPlayerTags::DrawHealthBar (thiscall). Original not called.
void __fastcall Hooked_DrawHealthBar(void*, void*, Vec3* pos, float health, float armour, float dist) {
    if (!pos || !std::isfinite(dist) || dist >= kFadeEnd) return;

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

    const DWORD A = a << 24;
    g_n = 0;
    float y = scr.y + kBaseY * s;
    if (armour > 0.0f) {
        PushBar(scr.x, y, armour, A | kArmourFill, A | kArmourEmpty, A | kOutline, s);
        y += kArmourGap * s;
    }
    if (health > 0.0f) {
        PushBar(scr.x, y, health, A | kHealthFill, A | kHealthEmpty, A | kOutline, s);
    }
    if (g_n == 0) return;

    StateGuard guard(dev);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(g_n / 3), g_buf.data(), sizeof(TLVertex));
}

DWORD WINAPI InitThread(LPVOID) {
    Log("chabar: init thread start");
    for (int i = 0; i <= kSegments; ++i) {
        const float ang = 2.0f * kPi * (float)i / (float)kSegments;
        g_cos[i] = std::cos(ang);
        g_sin[i] = std::sin(ang);
    }

    HMODULE samp = nullptr;
    while (InterlockedCompareExchange(&g_running, 1, 1)) {
        samp = GetModuleHandleA("samp.dll");
        if (samp && GetDevice()) break;
        Sleep(100);
    }
    if (!samp) { Log("chabar: samp.dll not found"); return 0; }
    Sleep(1000);

    auto base = reinterpret_cast<uintptr_t>(samp);
    const LONG ntOff = *reinterpret_cast<LONG*>(base + 0x3C);
    const DWORD ep = *reinterpret_cast<DWORD*>(base + ntOff + 0x28);
    Log("chabar: samp.dll entry point 0x%X", ep);

    DWORD off = 0;
    if (ep == kEP_R1) off = kOff_R1;
    else if (ep == kEP_R3_1) off = kOff_R3_1;
    else { Log("chabar: unsupported SA-MP version"); return 0; }

    if (MH_Initialize() != MH_OK) { Log("chabar: MH_Initialize failed"); return 0; }
    MH_STATUS st = MH_CreateHook(reinterpret_cast<LPVOID>(base + off), reinterpret_cast<LPVOID>(&Hooked_DrawHealthBar), nullptr);
    if (st != MH_OK) { Log("chabar: MH_CreateHook failed: %s", MH_StatusToString(st)); MH_Uninitialize(); return 0; }
    st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) { Log("chabar: MH_EnableHook failed: %s", MH_StatusToString(st)); MH_Uninitialize(); return 0; }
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
        if (g_hooked) { MH_DisableHook(MH_ALL_HOOKS); MH_Uninitialize(); g_hooked = false; }
        if (g_initThread) { CloseHandle(g_initThread); g_initThread = nullptr; }
    }
    return TRUE;
}
