// Standalone bullet tracers (port of the idea in core/Tracers.inl, no plugin-sdk / server config).
// Reads GTA SA 1.0 US's CBulletTraces table, draws a fast glowing streak along each shot.
#include "Tracers.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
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
constexpr float kMinLifeMs = 160.0f;   // a short shot still stays on screen this long (else it lasts one frame)

inline float LenFor(float dist) { const float l = dist * 0.45f; return l < kLen ? l : kLen; }   // short shots get a short streak
inline float SpeedFor(float dist) { const float v = (dist + LenFor(dist)) / kMinLifeMs; return v < kSpeed ? v : kSpeed; }

struct Tracer { float a[3], dir[3], dist; unsigned born; bool on; float speed, len; };
struct Vtx { float x, y, z, rhw; DWORD c; };

Tracer   g_t[kMax];
int      g_next = 0;
unsigned g_seen[kCount] = {};
bool     g_logged = false, g_reported = false;
void (*g_log)(const char*) = nullptr;
int      g_lines = 0;
bool     g_test = false;   // chabar.ini [debug] TestDraw=1: a fake shot straight ahead of the camera every 1.5 s

void Logf(const char* fmt, ...) {
    if (!g_log || g_lines >= 30) return;
    ++g_lines;
    char line[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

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
        if (!Rd(e + kStart, a) || !Rd(e + kEnd, b) || !Sane(a) || !Sane(b)) { Logf("tracers: slot %d exists but start/end not sane", i); continue; }
        if (born > now + 1000 || now - born > 500) { Logf("tracers: slot %d skipped, born %u vs game time %u", i, born, now); g_seen[i] = born; continue; }   // not a fresh shot
        g_seen[i] = born;
        const float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < kMinDist) continue;
        Tracer& t = g_t[g_next];
        g_next = (g_next + 1) % kMax;
        t = { { a[0], a[1], a[2] }, { dx / dist, dy / dist, dz / dist }, dist > kMaxDist ? kMaxDist : dist, now, true, SpeedFor(dist > kMaxDist ? kMaxDist : dist), LenFor(dist > kMaxDist ? kMaxDist : dist) };
        if (hideStock) { const uint8_t zero = 0; SafeCopy(&zero, reinterpret_cast<void*>(e + kExists), 1); }
        g_logged = true;
        Logf("tracers: shot in slot %d, %.1f m, born %u now %u", i, static_cast<double>(dist), born, now);
    }
}

}

void SetLog(void (*log)(const char* line)) { g_log = log; }
void SetTest(bool on) { g_test = on; }

bool TakeFirstSeen() { const bool r = g_logged && !g_reported; if (r) g_reported = true; return r; }

void Draw(IDirect3DDevice9* dev, ProjectFn project, bool hideStock) {
    if (!dev || !project) return;
    Collect(hideStock);
    if (g_test) {
        static unsigned s_lastFake = 0;
        const unsigned t0 = CTimer::m_snTimeInMilliseconds;
        float c[3] = {}, f[3] = {};
        if (t0 - s_lastFake > 1500 && Rd(kCamPos, c) && Rd(kCamPos - 0x30 + 0x10, f) && Sane(c) && Sane(f)) {
            s_lastFake = t0;
            Tracer& t = g_t[g_next];
            g_next = (g_next + 1) % kMax;
            t = { { c[0] + f[0] * 3.0f, c[1] + f[1] * 3.0f, c[2] + f[2] * 3.0f }, { f[0], f[1], f[2] }, 80.0f, t0, true, SpeedFor(80.0f), LenFor(80.0f) };
            Logf("tracers: TestDraw fake shot");
        }
    }

    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) return;
    float cam[3] = {};
    Rd(kCamPos, cam);
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    const float px = vp.Height / 1080.0f;

    static std::vector<Vtx> verts;
    verts.clear();
    // Same look as the SOLS core's ribbons: an orange glow under a cream core, soft edges, bright head, tail fades to nothing,
    // alpha grows over the first 4 m. Screen-space here (no plugin-sdk / RwIm3D), so it is not hidden behind walls.
    auto ribbon = [&](const float* T, const float* H, float nx, float ny, float hw, uint8_t r, uint8_t g, uint8_t b, uint8_t aHead) {
        const Vtx vT{ T[0], T[1], 0, 1, D3DCOLOR_ARGB(0, r, g, b) }, vH{ H[0], H[1], 0, 1, D3DCOLOR_ARGB(aHead, r, g, b) };
        const Vtx vTp{ T[0] + nx * hw, T[1] + ny * hw, 0, 1, D3DCOLOR_ARGB(0, r, g, b) }, vHp{ H[0] + nx * hw, H[1] + ny * hw, 0, 1, D3DCOLOR_ARGB(0, r, g, b) };
        const Vtx vTm{ T[0] - nx * hw, T[1] - ny * hw, 0, 1, D3DCOLOR_ARGB(0, r, g, b) }, vHm{ H[0] - nx * hw, H[1] - ny * hw, 0, 1, D3DCOLOR_ARGB(0, r, g, b) };
        verts.insert(verts.end(), { vT, vH, vHp,  vT, vHp, vTp,  vT, vHm, vH,  vT, vTm, vHm });
    };
    for (Tracer& t : g_t) {
        if (!t.on) continue;
        const float head = t.speed * static_cast<float>(now - t.born);
        const float tail = head - t.len;
        if (tail >= t.dist || now < t.born) { t.on = false; continue; }
        const float h = head > t.dist ? t.dist : head, l = tail < 0.0f ? 0.0f : tail;
        if (h - l < 0.05f) continue;
        const float wh[3] = { t.a[0] + t.dir[0] * h, t.a[1] + t.dir[1] * h, t.a[2] + t.dir[2] * h };
        const float wl[3] = { t.a[0] + t.dir[0] * l, t.a[1] + t.dir[1] * l, t.a[2] + t.dir[2] * l };
        float sh[3], sl[3];
        if (!project(wh, sh) || !project(wl, sl)) { static int s_failed = 0; if (s_failed++ < 3) Logf("tracers: projection failed (head %.0f %.0f %.0f)", static_cast<double>(wh[0]), static_cast<double>(wh[1]), static_cast<double>(wh[2])); continue; }
        float dx = sh[0] - sl[0], dy = sh[1] - sl[1];
        const float slen = std::sqrt(dx * dx + dy * dy);
        if (slen < 0.5f) continue;
        dx /= slen; dy /= slen;
        const float nx = -dy, ny = dx;
        const float grow = h / 4.0f < 1.0f ? h / 4.0f : 1.0f;
        const float glowHw = 4.2f * (px < 1.0f ? 1.0f : px), coreHw = 1.2f * (px < 1.0f ? 1.0f : px);
        ribbon(sl, sh, nx, ny, glowHw, 255, 165, 60, static_cast<uint8_t>(115.0f * grow));
        ribbon(sl, sh, nx, ny, coreHw, 255, 242, 205, static_cast<uint8_t>(255.0f * grow));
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
