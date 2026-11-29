// chabar.asi - C++ port of chabar.lua (circle health/armour bars over player heads)
// GTA SA 1.0 US + SA-MP 0.3.7-R1 / 0.3.7-R3-1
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

namespace {

// ---------------- Config (same values as chabar.lua) ----------------
constexpr float kInnerSize   = 65.0f / 10.0f - 2.0f; // 4.5
constexpr float kOuterOffset = 2.0f;
constexpr float kOuterSize   = kInnerSize + kOuterOffset; // 6.5
constexpr float kBaseY       = 21.0f;
constexpr float kArmourGap   = 10.0f;
constexpr float kMaxDistance = 45.0f;
constexpr DWORD kHealthRGB   = 0xB22222;
constexpr DWORD kArmourRGB   = 0xAAAAAA;
constexpr DWORD kBgRGB       = 0x000000;

// ---------------- Game / SA-MP addresses ----------------
constexpr uintptr_t kGameDevicePtr   = 0xC97C28; // IDirect3DDevice9*
constexpr uintptr_t kCalcScreenCoors = 0x70CE30; // CSprite::CalcScreenCoors (1.0 US)
constexpr DWORD kEP_R1   = 0x31DF13;
constexpr DWORD kEP_R3_1 = 0xCC4D0;
constexpr DWORD kOff_R1   = 0x689C0; // CPlayerTags::DrawHealthBar
constexpr DWORD kOff_R3_1 = 0x6C930;

constexpr int   kSegments = 50;
constexpr float kPi = 3.14159265358979323846f;
constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

struct Vec3 { float x, y, z; };
struct TLVertex { float x, y, z, rhw; D3DCOLOR color; };

using CalcScreenCoors_t = bool(__cdecl*)(const Vec3* in, Vec3* out, float* w, float* h, bool farClip, bool nearClip);
using DrawHealthBar_t   = void(__fastcall*)(void* self, void* edx, Vec3* pos, float health, float armour, float dist);

std::array<float, kSegments + 1> g_cos{};
std::array<float, kSegments + 1> g_sin{};
std::array<TLVertex, kSegments + 2> g_verts{};
HANDLE g_initThread = nullptr;
volatile LONG g_running = 1;
bool g_hooked = false;

IDirect3DDevice9* GetDevice() {
    return *reinterpret_cast<IDirect3DDevice9**>(kGameDevicePtr);
}

void DrawCircle(IDirect3DDevice9* dev, float cx, float cy, float diameter, D3DCOLOR color) {
    g_verts[0] = TLVertex{cx, cy, 0.0f, 1.0f, color};
    for (int i = 0; i <= kSegments; ++i) {
        g_verts[i + 1] = TLVertex{cx + g_cos[i] * diameter, cy + g_sin[i] * diameter, 0.0f, 1.0f, color};
    }
    dev->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, kSegments, g_verts.data(), sizeof(TLVertex));
}

void DrawCircleBar(IDirect3DDevice9* dev, float x, float y, float amount, D3DCOLOR fg, D3DCOLOR bg) {
    amount = std::max(0.0f, std::min(amount, 100.0f));
    if (amount <= 0.0f) return;

    const int circles = static_cast<int>(std::ceil(amount / 10.0f));
    // lua: totalSize = Global * (circles/10) = 6.5 * circles
    float curX = x - (kOuterSize * static_cast<float>(circles)) / 2.0f;
    for (int i = 0; i < circles; ++i) {
        DrawCircle(dev, curX, y, kOuterSize, bg);
        DrawCircle(dev, curX, y, kInnerSize, fg);
        curX += kOuterSize;
    }
}

// Saves the few states we touch, restores them on scope exit.
struct StateGuard {
    IDirect3DDevice9* d;
    DWORD rs[11]{};
    DWORD tss[4]{};
    IDirect3DBaseTexture9* tex = nullptr;
    DWORD fvf = 0;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    static constexpr D3DRENDERSTATETYPE kRS[11] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
        D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE,
        D3DRS_SCISSORTESTENABLE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[4] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};

    explicit StateGuard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 11; ++i) d->GetRenderState(kRS[i], &rs[i]);
        for (int i = 0; i < 4; ++i) d->GetTextureStageState(0, kTSS[i], &tss[i]);
        d->GetTexture(0, &tex);
        d->GetFVF(&fvf);
        d->GetVertexShader(&vs);
        d->GetPixelShader(&ps);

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

// Replaces CPlayerTags::DrawHealthBar (thiscall). Original is NOT called, like the lua.
void __fastcall Hooked_DrawHealthBar(void*, void*, Vec3* pos, float health, float armour, float dist) {
    if (!pos || !std::isfinite(dist)) return;

    const float alphaMod = std::max(0.0f, std::min(1.0f, 1.0f - (dist / kMaxDistance)));
    const DWORD a = static_cast<DWORD>(std::floor(alphaMod * 255.0f));
    if (a == 0) return;

    IDirect3DDevice9* dev = GetDevice();
    if (!dev) return;

    Vec3 world{pos->x, pos->y, dist * 0.047499999f + pos->z + 0.2f};
    Vec3 scr{};
    float w = 0.0f, h = 0.0f;
    auto calc = reinterpret_cast<CalcScreenCoors_t>(kCalcScreenCoors);
    if (!calc(&world, &scr, &w, &h, false, true)) return; // behind camera

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp))) return;
    if (scr.x < 0.0f || scr.y < 0.0f || scr.x > static_cast<float>(vp.Width) || scr.y > static_cast<float>(vp.Height)) return;

    const D3DCOLOR hp = (a << 24) | kHealthRGB;
    const D3DCOLOR ar = (a << 24) | kArmourRGB;
    const D3DCOLOR bg = (a << 24) | kBgRGB;

    float y = scr.y + kBaseY;
    StateGuard guard(dev);
    if (armour > 0.0f) {
        DrawCircleBar(dev, scr.x, y, armour, ar, bg);
        y += kArmourGap;
    }
    if (health > 0.0f) {
        DrawCircleBar(dev, scr.x, y, health, hp, bg);
    }
}

DWORD WINAPI InitThread(LPVOID) {
    for (int i = 0; i <= kSegments; ++i) {
        const float ang = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kSegments);
        g_cos[i] = std::cos(ang) * 0.5f; // diameter -> radius
        g_sin[i] = std::sin(ang) * 0.5f;
    }

    HMODULE samp = nullptr;
    while (InterlockedCompareExchange(&g_running, 1, 1)) {
        samp = GetModuleHandleA("samp.dll");
        if (samp && GetDevice()) break;
        Sleep(100);
    }
    if (!samp) return 0;
    Sleep(1000); // let samp.dll finish its own init

    auto base = reinterpret_cast<uintptr_t>(samp);
    const LONG ntOff = *reinterpret_cast<LONG*>(base + 0x3C);
    const DWORD ep = *reinterpret_cast<DWORD*>(base + ntOff + 0x28);

    DWORD off = 0;
    if (ep == kEP_R1) off = kOff_R1;
    else if (ep == kEP_R3_1) off = kOff_R3_1;
    else return 0; // unsupported SA-MP version

    if (MH_Initialize() != MH_OK) return 0;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(base + off), reinterpret_cast<LPVOID>(&Hooked_DrawHealthBar), nullptr) != MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_Uninitialize();
        return 0;
    }
    g_hooked = true;
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_initThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_running, 0);
        if (g_hooked) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
            g_hooked = false;
        }
        if (g_initThread) { CloseHandle(g_initThread); g_initThread = nullptr; }
    }
    return TRUE;
}
