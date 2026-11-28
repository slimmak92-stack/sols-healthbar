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
constexpr float kPi = 3.14159265358979323846f;
constexpr DWORD kFVF_TLVertex = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

struct D3DTLVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
};

using EndScene_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* pDevice);
using Reset_t    = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters);

EndScene_t g_OrigEndScene = nullptr;
Reset_t    g_OrigReset    = nullptr;
void*      g_EndSceneAddr = nullptr;
void*      g_ResetAddr    = nullptr;

std::atomic<bool> g_running{true};
std::atomic<bool> g_hooksInstalled{false};
std::atomic<bool> g_deviceReady{false};
HANDLE            g_initThread = nullptr;

std::array<float, kCircleSegments + 1> g_unitCos{};
std::array<float, kCircleSegments + 1> g_unitSin{};
std::array<D3DTLVertex, kCircleSegments + 2> g_polyVerts{};

void InitUnitCircleTable() {
    for (int i = 0; i <= kCircleSegments; ++i) {
        const float angle = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kCircleSegments);
        g_unitCos[i] = std::cos(angle) * 0.5f;
        g_unitSin[i] = std::sin(angle) * 0.5f;
    }
}

void DrawPolygonD3D9(IDirect3DDevice9* dev, float cx, float cy, float width, float height, D3DCOLOR color) {
    if (!dev || !std::isfinite(cx) || !std::isfinite(cy)) return;

    g_polyVerts[0] = D3DTLVertex{cx, cy, 0.0f, 1.0f, color};
    for (int i = 0; i <= kCircleSegments; ++i) {
        g_polyVerts[i + 1] = D3DTLVertex{
            cx + (g_unitCos[i] * width),
            cy + (g_unitSin[i] * height),
            0.0f,
            1.0f,
            color
        };
    }

    dev->SetFVF(kFVF_TLVertex);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, kCircleSegments, g_polyVerts.data(), sizeof(D3DTLVertex));
}

HRESULT STDMETHODCALLTYPE Hooked_EndScene(IDirect3DDevice9* pDevice) {
    if (pDevice != nullptr && g_deviceReady.load(std::memory_order_acquire)) {
        // Safe D3D9 rendering hook point on 0.3.7-R1
        (void)DrawPolygonD3D9;
    }
    return g_OrigEndScene(pDevice);
}

HRESULT STDMETHODCALLTYPE Hooked_Reset(IDirect3DDevice9* pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters) {
    g_deviceReady.store(false, std::memory_order_release);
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

    auto** vtable = *reinterpret_cast<void***>(pGameDevice);
    g_ResetAddr    = vtable[16];
    g_EndSceneAddr = vtable[42];

    if (MH_Initialize() != MH_OK) {
        return 0;
    }

    if (MH_CreateHook(g_ResetAddr, reinterpret_cast<LPVOID>(&Hooked_Reset), reinterpret_cast<LPVOID*>(&g_OrigReset)) != MH_OK ||
        MH_CreateHook(g_EndSceneAddr, reinterpret_cast<LPVOID>(&Hooked_EndScene), reinterpret_cast<LPVOID*>(&g_OrigEndScene)) != MH_OK) {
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