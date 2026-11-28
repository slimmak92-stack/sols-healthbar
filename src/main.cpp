#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>
#include <MinHook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace {

constexpr int kCircleSegments = 50;
constexpr size_t kMaxQueuedBars = 256;
constexpr float kPi = 3.14159265358979323846f;

struct CVector {
    float x;
    float y;
    float z;
};

struct D3DTLVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
};

struct QueuedTag {
    float x;
    float y;
    float health;
    float armour;
    uint8_t alpha;
};

constexpr DWORD kFVF_TLVertex = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

struct Config {
    static constexpr float kGlobalSize   = 65.0f;
    static constexpr float kInnerSize    = (65.0f / 10.0f) - 2.0f;
    static constexpr float kOuterOffset  = 2.0f;
    static constexpr float kOuterSize    = kInnerSize + kOuterOffset;

    static constexpr D3DCOLOR kHealthColor = 0xFFB22222u;
    static constexpr D3DCOLOR kArmourColor = 0xFFAAAAAAu;
    static constexpr D3DCOLOR kBgColor     = 0xFF000000u;

    static constexpr float kBaseY        = 21.0f;
    static constexpr float kArmourGap    = 10.0f;
    static constexpr float kMaxDistance  = 45.0f;
};

enum SampVersion : int {
    SAMP_VERSION_UNKNOWN = -1,
    SAMP_VERSION_037R1   = 0,
    SAMP_VERSION_037R3_1 = 1,
    SAMP_VERSION_037R5_1 = 2
};

using DrawHealthBar_t = void(__thiscall*)(void* self, CVector* pos, float health, float armour, float distanceToCamera);
using EndScene_t        = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* pDevice);
using Reset_t           = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters);

// GTA SA 1.0 US:
// bool CSprite::CalcScreenCoors(RwV3d const& posn, RwV3d* out, float* w, float* h, bool checkMaxVisible, bool checkMinVisible)
using CalcScreenCoors_t = bool(__cdecl*)(const CVector* posn, CVector* out, float* w, float* h, bool checkMaxVisible, bool checkMinVisible);

CalcScreenCoors_t g_CalcScreenCoors = reinterpret_cast<CalcScreenCoors_t>(0x71DA20);

DrawHealthBar_t g_OrigDrawHealthBar = nullptr;
EndScene_t        g_OrigEndScene      = nullptr;
Reset_t           g_OrigReset         = nullptr;
void*             g_DrawHealthBarAddr = nullptr;
void*             g_EndSceneAddr      = nullptr;
void*             g_ResetAddr         = nullptr;

std::atomic<bool> g_running{true};
std::atomic<bool> g_hooksInstalled{false};
std::atomic<bool> g_deviceReady{false};
HANDLE            g_initThread = nullptr;

std::array<float, kCircleSegments + 1> g_unitCos{};
std::array<float, kCircleSegments + 1> g_unitSin{};
std::array<D3DTLVertex, kCircleSegments + 2> g_polyVerts{};

std::array<QueuedTag, kMaxQueuedBars> g_tagQueue{};
size_t g_tagQueueCount = 0;

void InitUnitCircleTable() {
    for (int i = 0; i <= kCircleSegments; ++i) {
        const float angle = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kCircleSegments);
        g_unitCos[i] = std::cos(angle) * 0.5f;
        g_unitSin[i] = std::sin(angle) * 0.5f;
    }
}

__forceinline D3DCOLOR ApplyAlpha(D3DCOLOR hexColor, uint8_t alpha) noexcept {
    return (static_cast<D3DCOLOR>(alpha) << 24) | (hexColor & 0x00FFFFFFu);
}

__forceinline bool IsFiniteVec2(float x, float y) noexcept {
    return std::isfinite(x) && std::isfinite(y);
}

SampVersion DetectSampVersion(HMODULE hSamp) noexcept {
    if (!hSamp) return SAMP_VERSION_UNKNOWN;

    const auto base = reinterpret_cast<uintptr_t>(hSamp);
    const auto e_lfanew = *reinterpret_cast<const LONG*>(base + 0x3C);
    const auto ntHeader = base + static_cast<uintptr_t>(e_lfanew);
    const DWORD entryPoint = *reinterpret_cast<const DWORD*>(ntHeader + 0x28);

    switch (entryPoint) {
    case 0x31DF13u: return SAMP_VERSION_037R1;
    case 0xCC4D0u:  return SAMP_VERSION_037R3_1;
    case 0xCBC90u:  return SAMP_VERSION_037R5_1;
    default:        return SAMP_VERSION_UNKNOWN;
    }
}

void DrawPolygonD3D9(IDirect3DDevice9* dev, float cx, float cy, float width, float height, D3DCOLOR color) {
    if (!IsFiniteVec2(cx, cy)) return;

    g_polyVerts[0].x = cx;
    g_polyVerts[0].y = cy;
    g_polyVerts[0].z = 0.0f;
    g_polyVerts[0].rhw = 1.0f;
    g_polyVerts[0].color = color;

    for (int i = 0; i <= kCircleSegments; ++i) {
        g_polyVerts[i + 1].x = cx + (g_unitCos[i] * width);
        g_polyVerts[i + 1].y = cy + (g_unitSin[i] * height);
        g_polyVerts[i + 1].z = 0.0f;
        g_polyVerts[i + 1].rhw = 1.0f;
        g_polyVerts[i + 1].color = color;
    }

    dev->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, kCircleSegments, g_polyVerts.data(), sizeof(D3DTLVertex));
}

void DrawCircleBar(IDirect3DDevice9* dev, float x, float y, float amount, D3DCOLOR fgColor, D3DCOLOR bgColor) {
    amount = std::clamp(amount, 0.0f, 100.0f);
    if (amount <= 0.0f) return;

    const int circles = static_cast<int>(std::ceil(amount / 10.0f));
    const float totalSize = Config::kGlobalSize * (static_cast<float>(circles) / 10.0f);
    float currentX = x - (totalSize * 0.5f);

    for (int i = 0; i < circles; ++i) {
        DrawPolygonD3D9(dev, currentX, y, Config::kOuterSize, Config::kOuterSize, bgColor);
        DrawPolygonD3D9(dev, currentX, y, Config::kInnerSize, Config::kInnerSize, fgColor);
        currentX += Config::kOuterSize;
    }
}

void __fastcall Hooked_DrawHealthBar(void* self, void* /*edx*/, CVector* vector, float health, float armour, float distanceToCamera) {
    (void)self;
    if (!g_deviceReady.load(std::memory_order_acquire) || vector == nullptr || g_tagQueueCount >= kMaxQueuedBars) {
        return;
    }
    if (!std::isfinite(vector->x) || !std::isfinite(vector->y) || !std::isfinite(vector->z) || !std::isfinite(distanceToCamera)) {
        return;
    }

    const float rawMod = 1.0f - (distanceToCamera / Config::kMaxDistance);
    const float alphaMod = std::clamp(rawMod, 0.0f, 1.0f);
    const auto currentAlpha = static_cast<uint8_t>(alphaMod * 255.0f);
    if (currentAlpha == 0) {
        return;
    }

    CVector worldPos = *vector;
    worldPos.z += (distanceToCamera * 0.047499999f) + 0.2f;

    CVector screenPos{};
    float w = 0.0f;
    float h = 0.0f;
    if (g_CalcScreenCoors(&worldPos, &screenPos, &w, &h, true, true) &&
        screenPos.z > 0.0f &&
        IsFiniteVec2(screenPos.x, screenPos.y)) {
        g_tagQueue[g_tagQueueCount++] = QueuedTag{
            screenPos.x,
            screenPos.y + Config::kBaseY,
            health,
            armour,
            currentAlpha
        };
    }
}

void RenderQueuedTags(IDirect3DDevice9* pDevice) {
    if (g_tagQueueCount == 0 || pDevice == nullptr) {
        g_tagQueueCount = 0;
        return;
    }

    DWORD prevFVF = 0;
    DWORD prevAlphaBlend = FALSE;
    DWORD prevSrcBlend = D3DBLEND_ONE;
    DWORD prevDstBlend = D3DBLEND_ZERO;
    DWORD prevZEnable = D3DZB_TRUE;
    DWORD prevLighting = TRUE;
    IDirect3DBaseTexture9* prevTex0 = nullptr;

    pDevice->GetFVF(&prevFVF);
    pDevice->GetRenderState(D3DRS_ALPHABLENDENABLE, &prevAlphaBlend);
    pDevice->GetRenderState(D3DRS_SRCBLEND, &prevSrcBlend);
    pDevice->GetRenderState(D3DRS_DESTBLEND, &prevDstBlend);
    pDevice->GetRenderState(D3DRS_ZENABLE, &prevZEnable);
    pDevice->GetRenderState(D3DRS_LIGHTING, &prevLighting);
    pDevice->GetTexture(0, &prevTex0);

    pDevice->SetTexture(0, nullptr);
    pDevice->SetFVF(kFVF_TLVertex);
    pDevice->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    pDevice->SetRenderState(D3DRS_LIGHTING, FALSE);
    pDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    pDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    pDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

    for (size_t i = 0; i < g_tagQueueCount; ++i) {
        const QueuedTag& tag = g_tagQueue[i];
        const D3DCOLOR activeHealth = ApplyAlpha(Config::kHealthColor, tag.alpha);
        const D3DCOLOR activeArmour = ApplyAlpha(Config::kArmourColor, tag.alpha);
        const D3DCOLOR activeBg     = ApplyAlpha(Config::kBgColor,     tag.alpha);

        float y = tag.y;
        if (tag.armour > 0.0f) {
            DrawCircleBar(pDevice, tag.x, y, tag.armour, activeArmour, activeBg);
            y += Config::kArmourGap;
        }
        if (tag.health > 0.0f) {
            DrawCircleBar(pDevice, tag.x, y, tag.health, activeHealth, activeBg);
        }
    }

    g_tagQueueCount = 0;

    pDevice->SetTexture(0, prevTex0);
    if (prevTex0 != nullptr) {
        prevTex0->Release();
    }
    pDevice->SetFVF(prevFVF);
    pDevice->SetRenderState(D3DRS_ZENABLE, prevZEnable);
    pDevice->SetRenderState(D3DRS_LIGHTING, prevLighting);
    pDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, prevAlphaBlend);
    pDevice->SetRenderState(D3DRS_SRCBLEND, prevSrcBlend);
    pDevice->SetRenderState(D3DRS_DESTBLEND, prevDstBlend);
}

HRESULT STDMETHODCALLTYPE Hooked_EndScene(IDirect3DDevice9* pDevice) {
    if (pDevice != nullptr && g_deviceReady.load(std::memory_order_acquire)) {
        RenderQueuedTags(pDevice);
    }
    return g_OrigEndScene(pDevice);
}

HRESULT STDMETHODCALLTYPE Hooked_Reset(IDirect3DDevice9* pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters) {
    g_deviceReady.store(false, std::memory_order_release);
    g_tagQueueCount = 0;
    const HRESULT hr = g_OrigReset(pDevice, pPresentationParameters);
    if (SUCCEEDED(hr)) {
        g_deviceReady.store(true, std::memory_order_release);
    }
    return hr;
}

DWORD WINAPI InitThread(LPVOID) {
    InitUnitCircleTable();

    HMODULE hSamp = nullptr;
    IDirect3DDevice9* pGameDevice = nullptr;

    while (g_running.load(std::memory_order_relaxed)) {
        if (hSamp == nullptr) {
            hSamp = GetModuleHandleA("samp.dll");
        }
        if (pGameDevice == nullptr) {
            pGameDevice = *reinterpret_cast<IDirect3DDevice9**>(0xC97C28);
        }
        if (hSamp != nullptr && pGameDevice != nullptr) {
            break;
        }
        Sleep(100);
    }

    if (!g_running.load(std::memory_order_relaxed) || hSamp == nullptr || pGameDevice == nullptr) {
        return 0;
    }

    const SampVersion ver = DetectSampVersion(hSamp);
    uintptr_t tagOffset = 0;
    if (ver == SAMP_VERSION_037R1) {
        tagOffset = 0x689C0u;
    } else if (ver == SAMP_VERSION_037R3_1) {
        tagOffset = 0x6C930u;
    } else {
        return 0;
    }

    auto** vtable = *reinterpret_cast<void***>(pGameDevice);
    g_ResetAddr         = vtable[16];
    g_EndSceneAddr      = vtable[42];
    g_DrawHealthBarAddr = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(hSamp) + tagOffset);

    if (MH_Initialize() != MH_OK) {
        return 0;
    }

    if (MH_CreateHook(g_ResetAddr, reinterpret_cast<LPVOID>(&Hooked_Reset), reinterpret_cast<LPVOID*>(&g_OrigReset)) != MH_OK ||
        MH_CreateHook(g_EndSceneAddr, reinterpret_cast<LPVOID>(&Hooked_EndScene), reinterpret_cast<LPVOID*>(&g_OrigEndScene)) != MH_OK ||
        MH_CreateHook(g_DrawHealthBarAddr, reinterpret_cast<LPVOID>(&Hooked_DrawHealthBar), reinterpret_cast<LPVOID*>(&g_OrigDrawHealthBar)) != MH_OK) {
        MH_Uninitialize();
        return 0;
    }

    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_Uninitialize();
        return 0;
    }

    g_deviceReady.store(true, std::memory_order_release);
    g_hooksInstalled.store(true, std::memory_order_release);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reasonForCall, LPVOID) {
    switch (reasonForCall) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        g_initThread = CreateThread(nullptr, 0, InitThread, hModule, 0, nullptr);
        break;

    case DLL_PROCESS_DETACH:
        g_deviceReady.store(false, std::memory_order_release);
        g_running.store(false, std::memory_order_release);
        if (g_initThread != nullptr) {
            WaitForSingleObject(g_initThread, 2000);
            CloseHandle(g_initThread);
            g_initThread = nullptr;
        }
        if (g_hooksInstalled.load(std::memory_order_acquire)) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
            g_hooksInstalled.store(false, std::memory_order_release);
        }
        break;
    }
    return TRUE;
}