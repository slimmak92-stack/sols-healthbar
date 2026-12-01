// Standalone port of the dirt module: no plugin-sdk, no server protocol. GTA SA 1.0 US offsets.
#include "Dirt.h"

#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "spike_abi.h"

namespace dirt {
namespace {

constexpr uintptr_t kFnRender = 0x6D0E60, kFnSetDirtTextures = 0x5D5DB0;
constexpr uintptr_t kDirtTextures = 0xC02BD0;      // RwTexture*[16]
constexpr uintptr_t kModelInfoPtrs = 0xA9B0C8;     // CModelInfo::ms_modelInfoPtrs
constexpr uintptr_t kFnRasterLock = 0x7FB2D0, kFnRasterUnlock = 0x7FAEC0;
constexpr int kGrimeLevels = 16, kMaxModels = 20000;
constexpr int kVehModelIndex = 0x22, kVehDirtLevel = 0x4B0;   // CEntity::m_nModelIndex, CVehicle::m_fDirtLevel
constexpr int kLockWrite = 1, kLockRead = 2, kLockNoFetch = 4;
const uint8_t kRenderHead[9] = { 0x56, 0x8B, 0xF1, 0xD9, 0x86, 0xB0, 0x04, 0x00, 0x00 };

struct RwRaster { RwRaster* parent; uint8_t* pixels; uint8_t* palette; int32_t width, height, depth, stride; };
struct RwTexture { RwRaster* raster; };

using RasterLock_t = uint8_t*(__cdecl*)(RwRaster*, int, int);
using RasterUnlock_t = RwRaster*(__cdecl*)(RwRaster*);
using SetDirtTextures_t = void(__cdecl*)(void*, int);

void (*g_log)(const char*) = nullptr;
SafetyHookInline g_render{};
bool g_grimeChecked = false;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[320];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

uint8_t* Lock(RwRaster* r, int mode) { return reinterpret_cast<RasterLock_t>(kFnRasterLock)(r, 0, mode); }
void Unlock(RwRaster* r) { reinterpret_cast<RasterUnlock_t>(kFnRasterUnlock)(r); }

bool Blank(RwTexture* t) {
    RwRaster* r = t ? t->raster : nullptr;
    uint8_t* px = r ? Lock(r, kLockRead) : nullptr;
    if (!px) return false;
    const int pitch = r->stride ? r->stride : r->width * 4;
    bool blank = true;
    for (int y = 0; y < r->height && blank; y += 8)
        for (int x = 0; x < r->width; x += 8) {
            const uint8_t* q = px + y * pitch + x * 4;
            if (q[0] < 250 || q[1] < 250 || q[2] < 250) { blank = false; break; }
        }
    Unlock(r);
    return blank;
}

// Finds "vehiclegrunge256" (32-bit) inside models/generic/vehicle.txd.
bool ReadGrunge(std::vector<uint8_t>& px, int& w, int& h) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    while (n && path[n - 1] != '\\' && path[n - 1] != '/') --n;
    if (!n || n + 32 >= MAX_PATH) return false;
    strcpy_s(path + n, MAX_PATH - n, "models\\generic\\vehicle.txd");

    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    std::vector<uint8_t> b(size == INVALID_FILE_SIZE ? 0 : size);
    DWORD got = 0;
    const bool read = !b.empty() && ReadFile(f, b.data(), size, &got, nullptr) && got == size;
    CloseHandle(f);
    if (!read) return false;

    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &b[o], 4); return v; };
    for (size_t off = 12; off + 12 <= b.size();) {
        const uint32_t type = u32(off), chunk = u32(off + 4);
        const size_t body = off + 12, st = body + 12;
        if (type == 0x15 && st + 92 <= b.size() && _strnicmp(reinterpret_cast<const char*>(&b[st + 8]), "vehiclegrunge256", 32) == 0) {
            const uint32_t d3d = u32(st + 76), bytes = u32(st + 88);
            w = b[st + 80] | (b[st + 81] << 8);
            h = b[st + 82] | (b[st + 83] << 8);
            if (b[st + 84] != 32 || (d3d != 0x15 && d3d != 0x16) || bytes != static_cast<uint32_t>(w * h * 4) || st + 92 + bytes > b.size()) return false;
            px.assign(b.begin() + st + 92, b.begin() + st + 92 + bytes);
            return true;
        }
        off = (type == 0x16) ? body : body + chunk;   // 0x16 = texture dictionary: step inside it
    }
    return false;
}

void FixGrime() {
    RwTexture** tex = reinterpret_cast<RwTexture**>(kDirtTextures);
    if (!tex[kGrimeLevels - 1]) { g_grimeChecked = false; return; }   // textures not loaded yet, retry next frame
    if (!Blank(tex[kGrimeLevels - 1])) { Logf("dirt: grime textures already have grime -- left as they are"); return; }

    std::vector<uint8_t> src;
    int w = 0, h = 0;
    if (!ReadGrunge(src, w, h)) { Logf("dirt: grime textures are blank and vehicle.txd's grunge could not be read"); return; }

    int done = 0;
    for (int i = 0; i < kGrimeLevels; ++i) {
        RwRaster* r = tex[i] ? tex[i]->raster : nullptr;
        if (!r || r->width != w || r->height != h) continue;
        uint8_t* px = Lock(r, kLockWrite | kLockNoFetch);
        if (!px) continue;
        const int pitch = r->stride ? r->stride : w * 4;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t* s = &src[(y * w + x) * 4];
                uint8_t* d = px + y * pitch + x * 4;
                for (int c = 0; c < 3; ++c)
                    d[c] = static_cast<uint8_t>(s[c] * i / kGrimeLevels + (255 * kGrimeLevels - 255 * i) / kGrimeLevels);
                d[3] = s[3];
            }
        Unlock(r);
        ++done;
    }
    Logf("dirt: rebuilt %d of %d grime textures, level 15 has grime now: %s", done, kGrimeLevels,
         Blank(tex[kGrimeLevels - 1]) ? "NO" : "yes");
}

void __fastcall HookRender(void* veh, void*) {
    if (!g_grimeChecked) { g_grimeChecked = true; FixGrime(); }

    uint16_t model = 0; float dirt = 0.0f;
    const auto* v = static_cast<const uint8_t*>(veh);
    if (SafeRead(v + kVehModelIndex, model) && SafeRead(v + kVehDirtLevel, dirt) && model < kMaxModels) {
        void* mi = nullptr;
        if (SafeRead(reinterpret_cast<const void*>(kModelInfoPtrs + model * 4), mi) && mi)
            reinterpret_cast<SetDirtTextures_t>(kFnSetDirtTextures)(mi, static_cast<int>(dirt) & 0xF);
    }
    g_render.unsafe_thiscall<void>(veh);
}

}  // namespace

void Install(void (*log)(const char* line)) {
    static bool s_tried = false;
    if (s_tried) return;
    s_tried = true;
    g_log = log;

    uint8_t head[sizeof kRenderHead] = {}, jmp = 0;
    if (!SafeCopy(reinterpret_cast<const void*>(kFnRender), head, sizeof head) || std::memcmp(head, kRenderHead, sizeof head) != 0) {
        Logf("dirt: CVehicle::Render is not the 1.0 US code -- skipped");
        return;
    }
    if (!SafeRead(reinterpret_cast<const void*>(kFnSetDirtTextures), jmp) || jmp != 0xE9) {
        Logf("dirt: SetDirtTextures is the stock one (no SilentPatch) -- skipped");
        return;
    }
    g_render = safetyhook::create_inline(reinterpret_cast<void*>(kFnRender), reinterpret_cast<void*>(&HookRender));
    Logf("dirt: Render hook %s", static_cast<bool>(g_render) ? "ok" : "FAILED");
}

}  // namespace dirt
