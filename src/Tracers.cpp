// Standalone bullet tracers (port of the idea in core/Tracers.inl, no plugin-sdk / server config).
// Reads GTA SA 1.0 US's CBulletTraces table, draws a fast glowing streak along each shot.
#include "Tracers.h"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <vector>

#include "gta_min.h"
#include "spike_abi.h"

namespace tracers {
namespace {

constexpr uintptr_t kTraces = 0xC7C748;   // CBulletTraces::aTraces[16]
constexpr int       kCount = 16, kStride = 0x28;
constexpr int       kStart = 0x00, kEnd = 0x0C, kExists = 0x18, kBorn = 0x1C;
constexpr uintptr_t kCamPos = 0xB6F9CC;

constexpr int   kMax = 96;
constexpr float kSpeed = 0.26f;      // m per game ms
constexpr float kLen = 4.0f;         // m
constexpr float kMaxDist = 350.0f;
constexpr float kMinDist = 1.0f;

struct Tracer { float a[3], dir[3], dist; unsigned born; bool on; };
struct Vtx { float x, y, z, rhw; DWORD c; };

Tracer   g_t[kMax];
int      g_next = 0;
unsigned g_seen[kCount] = {};
bool     g_logged = false, g_reported = false;

template <typename T> bool Rd(uintptr_t a, T& o) { return SafeRead(reinterpret_cast<const void*>(a), o); }

bool Sane(const float* v) {
    for (int i = 0; i < 3; ++i) if (!std::isfinite(v[i]) || std::fabs(v[i]) > 20000.0f) return false;
    return true;
}

void Collect(bool hideStock) {
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    for (int i = 0; i < kCount; ++i) {
        const uintptr_t e = kTraces + i * kStride;
        uint8_t exists = 0;
        unsigned born = 0;
        float a[3], b[3];
        if (!Rd(e + kExists, exists) || !exists || !Rd(e + kBorn, born) || born == g_seen[i]) continue;
        if (!Rd(e + kStart, a) || !Rd(e + kEnd, b) || !Sane(a) || !Sane(b)) continue;
        if (born > now + 1000 || now - born > 500) { g_seen[i] = born; continue; }   // not a fresh shot
        g_seen[i] = born;
        const float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < kMinDist) continue;
        Tracer& t = g_t[g_next];
        g_next = (g_next + 1) % kMax;
        t = { { a[0], a[1], a[2] }, { dx / dist, dy / dist, dz / dist }, dist > kMaxDist ? kMaxDist : dist, now, true };
        if (hideStock) { const uint8_t zero = 0; SafeCopy(&zero, reinterpret_cast<void*>(e + kExists), 1); }
        g_logged = true;
    }
}

}

bool TakeFirstSeen() { const bool r = g_logged && !g_reported; if (r) g_reported = true; return r; }

void Draw(IDirect3DDevice9* dev, ProjectFn project, bool hideStock) {
    if (!dev || !project) return;
    Collect(hideStock);

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;
    float cam[3] = {};
    Rd(kCamPos, cam);
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    const float px = vp.Height / 1080.0f;

    static std::vector<Vtx> verts;
    verts.clear();
    for (Tracer& t : g_t) {
        if (!t.on) continue;
        const float head = kSpeed * static_cast<float>(now - t.born);
        const float tail = head - kLen;
        if (tail >= t.dist || now < t.born) { t.on = false; continue; }
        const float h = head > t.dist ? t.dist : head, l = tail < 0.0f ? 0.0f : tail;
        if (h <= l) continue;
        const float wh[3] = { t.a[0] + t.dir[0] * h, t.a[1] + t.dir[1] * h, t.a[2] + t.dir[2] * h };
        const float wl[3] = { t.a[0] + t.dir[0] * l, t.a[1] + t.dir[1] * l, t.a[2] + t.dir[2] * l };
        float sh[3], sl[3];
        if (!project(wh, sh) || !project(wl, sl)) continue;
        float dx = sh[0] - sl[0], dy = sh[1] - sl[1];
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.5f) continue;
        dx /= len; dy /= len;
        const float cx = wh[0] - cam[0], cy = wh[1] - cam[1], cz = wh[2] - cam[2];
        const float cd = std::sqrt(cx * cx + cy * cy + cz * cz);
        float w = (40.0f / (cd > 4.0f ? cd : 4.0f)) * 1.6f * px;
        w = w < 0.8f ? 0.8f : (w > 3.0f ? 3.0f : w);
        const float nx = -dy * w * 0.5f, ny = dx * w * 0.5f;
        const DWORD ch = 0xFFFFF0B4, ct = 0x00FFC060;   // bright head, fading tail
        const Vtx a0{ sh[0] + nx, sh[1] + ny, 0, 1, ch }, a1{ sh[0] - nx, sh[1] - ny, 0, 1, ch };
        const Vtx b0{ sl[0] + nx, sl[1] + ny, 0, 1, ct }, b1{ sl[0] - nx, sl[1] - ny, 0, 1, ct };
        verts.insert(verts.end(), { a0, a1, b1, a0, b1, b0 });
    }
    if (verts.empty()) return;

    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    sb->Capture();
    dev->SetTexture(0, nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);   // additive glow
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(verts.size() / 3), verts.data(), sizeof(Vtx));
    sb->Apply();
    sb->Release();
}

}
