
#include "LightPools.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace lightpools {
namespace {

constexpr uintptr_t kCallGenPolys = 0x70BC2C;
constexpr uintptr_t kFnGenPolys = 0x70B730;
constexpr uintptr_t kFnCastList = 0x70A470;
constexpr uintptr_t kFnShadowFree = 0x707670;
constexpr int       kStaticSize = 0x40, kMaxStatic = 4096;
constexpr uintptr_t kLeaStatic = 0x70B73E;
constexpr uintptr_t kMovStart = 0x707F41;
constexpr uintptr_t kCmpEnd = 0x707F96;
constexpr uintptr_t kSectors = 0xB7D0B8;
constexpr uintptr_t kRepeat = 0xB992B8;
constexpr uintptr_t kModelPtrsOperand = 0x408897;
constexpr uintptr_t kCurrArea = 0xB72914;
constexpr uintptr_t kEmptyBunches = 0xC403D8;
constexpr int       kMaxNodes = 192;
constexpr float     kMinThin = 2.0f, kMinLong = 6.0f;
constexpr DWORD     kPollMs = 250, kReportMs = 60000;
constexpr unsigned  kMinFreeBunches = 64;

// CPhysical::m_pAttachedTo is at +0xFC (read directly below).

struct Node { const uint8_t* item; Node* next; };
struct Box { float minX, minY, maxX, maxY; int sx0, sy0, sx1, sy1; float z, zDist; };

void (*g_log)(const char*) = nullptr;
bool      g_on = false;
uintptr_t g_static = 0;
int       g_count = 0;
uint32_t  g_sig[kMaxStatic] = {};
void*     g_bunch[kMaxStatic] = {};
DWORD     g_nextPoll = 0, g_nextReport = 0;
unsigned  g_built = 0, g_withObjects = 0, g_objects = 0, g_freed = 0, g_skipped = 0, g_minFree = 0xFFFFFFFFu;
uint8_t   g_skipNoted[kMaxStatic] = {};

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(line);
}

uint8_t* Shadow(int i) { return reinterpret_cast<uint8_t*>(g_static + i * kStaticSize); }
void* Bunch(int i) { return *reinterpret_cast<void**>(Shadow(i) + 0x04); }

template <typename T> T At(const uint8_t* p, int off) { return *reinterpret_cast<const T*>(p + off); }
template <typename T> T Lo(T a, T b) { return a < b ? a : b; }
template <typename T> T Hi(T a, T b) { return a < b ? b : a; }

Box BoxOf(int i) {
    const uint8_t* s = Shadow(i);
    const float x = At<float>(s, 0x0C), y = At<float>(s, 0x10);
    const float ex = std::fabs(At<float>(s, 0x20)) + std::fabs(At<float>(s, 0x18));
    const float ey = std::fabs(At<float>(s, 0x24)) + std::fabs(At<float>(s, 0x1C));
    Box b{ x - ex, y - ey, x + ex, y + ey, 0, 0, 0, 0, At<float>(s, 0x14), At<float>(s, 0x28) };
    auto sector = [](float c) { return static_cast<int>(std::floor(c * 0.02f + 60.0f)); };
    b.sx0 = Hi(sector(b.minX), 0);
    b.sy0 = Hi(sector(b.minY), 0);
    b.sx1 = Lo(sector(b.maxX), 119);
    b.sy1 = Lo(sector(b.maxY), 119);
    return b;
}

const uint8_t* ColOf(const uint8_t* e) {
    const uint8_t* const* table = *reinterpret_cast<const uint8_t* const* const*>(kModelPtrsOperand);
    const uint8_t* mi = table ? table[At<int16_t>(e, 0x22)] : nullptr;
    return mi ? At<const uint8_t*>(mi, 0x14) : nullptr;
}

bool HasTriangles(const uint8_t* col) {
    const uint8_t* data = col ? At<const uint8_t*>(col, 0x2C) : nullptr;
    return data && At<uint16_t>(data, 0x04) != 0;
}

bool Under(const uint8_t* e, const Box& b, const uint8_t* col) {
    if (!(At<uint8_t>(e, 0x1C) & 1) || (At<uint8_t>(e, 0x1E) & 1)) return false;
    const uint8_t area = At<uint8_t>(e, 0x2F);
    if (area != static_cast<uint8_t>(*reinterpret_cast<const int*>(kCurrArea)) && area != 13) return false;
    const uint8_t* m = At<const uint8_t*>(e, 0x14);
    const float* p = reinterpret_cast<const float*>(m ? m + 0x30 : e + 0x04);
    const float r = At<float>(col, 0x24) + std::sqrt(At<float>(col, 0x18) * At<float>(col, 0x18) + At<float>(col, 0x1C) * At<float>(col, 0x1C));
    if (p[0] + r < b.minX || p[0] - r > b.maxX || p[1] + r < b.minY || p[1] - r > b.maxY) return false;
    return At<float>(col, 0x14) + p[2] > b.z - b.zDist && At<float>(col, 0x08) + p[2] < b.z;
}

bool Ground(const uint8_t* e, const uint8_t* col) {
    if (!col || !HasTriangles(col) || At<const void*>(e, 0xFC)) return false;
    const float dx = At<float>(col, 0x0C) - At<float>(col, 0x00), dy = At<float>(col, 0x10) - At<float>(col, 0x04);
    return Lo(dx, dy) >= kMinThin && Hi(dx, dy) >= kMinLong;
}

const Node* ObjectsHead(int sx, int sy) {
    return *reinterpret_cast<const Node* const*>(kRepeat + ((sy & 15) * 16 + (sx & 15)) * 12 + 8);
}
const Node* BuildingsHead(int sx, int sy) {
    return *reinterpret_cast<const Node* const*>(kSectors + (sy * 120 + sx) * 8);
}

uint32_t Fingerprint(int i) {
    const Box b = BoxOf(i);
    uint32_t h = 2166136261u;
    for (int sy = b.sy0; sy <= b.sy1; sy++)
        for (int sx = b.sx0; sx <= b.sx1; sx++) {
            for (const Node* n = BuildingsHead(sx, sy); n; n = n->next) {
                const uint8_t* col = n->item ? ColOf(n->item) : nullptr;
                if (col && HasTriangles(col) && Under(n->item, b, col)) h = (h ^ static_cast<uint32_t>(reinterpret_cast<uintptr_t>(n->item))) * 16777619u;
            }
            for (const Node* n = ObjectsHead(sx, sy); n; n = n->next) {
                const uint8_t* col = n->item ? ColOf(n->item) : nullptr;
                if (Ground(n->item, col) && Under(n->item, b, col)) h = (h ^ static_cast<uint32_t>(reinterpret_cast<uintptr_t>(n->item)) ^ 0x9E3779B9u) * 16777619u;
            }
        }
    return h;
}

unsigned FreeBunches();

int CastOnObjects(int i) {
    const Box b = BoxOf(i);
    Node nodes[kMaxNodes];
    int n = 0;
    for (int sy = b.sy0; sy <= b.sy1 && n < kMaxNodes; sy++)
        for (int sx = b.sx0; sx <= b.sx1 && n < kMaxNodes; sx++)
            for (const Node* o = ObjectsHead(sx, sy); o && n < kMaxNodes; o = o->next) {
                const uint8_t* col = o->item ? ColOf(o->item) : nullptr;
                if (Ground(o->item, col) && Under(o->item, b, col)) nodes[n++] = { o->item, nullptr };
            }
    if (!n) return 0;
    if (FreeBunches() < kMinFreeBunches) {
        if (!g_skipNoted[i]) { g_skipNoted[i] = 1; g_skipped++; }
        return 0;
    }
    for (int k = 0; k + 1 < n; k++) nodes[k].next = &nodes[k + 1];
    Node* head = &nodes[0];
    uint8_t* s = Shadow(i);
    void* const before = Bunch(i);
    float posn[3] = { At<float>(s, 0x0C), At<float>(s, 0x10), At<float>(s, 0x14) };
    using CastFn = void(__cdecl*)(Node**, float, float, float, float, float*, float, float, float, float, int, int, int, int,
                                  float, float, void**, uint8_t*, int);
    reinterpret_cast<CastFn>(kFnCastList)(&head, b.minX, b.minY, b.maxX, b.maxY, posn, At<float>(s, 0x18), At<float>(s, 0x1C),
                                          At<float>(s, 0x20), At<float>(s, 0x24), 0, 0, 0, 0, At<float>(s, 0x28), At<float>(s, 0x2C),
                                          reinterpret_cast<void**>(s + 0x04), s + 0x3D, 0);
    return Bunch(i) != before ? n : 0;
}

void __cdecl GeneratePolys(int index) {
    reinterpret_cast<void(__cdecl*)(int)>(kFnGenPolys)(index);
    const int i = static_cast<int16_t>(index);
    if (!g_on || i < 0 || i >= g_count) return;
    const int objects = CastOnObjects(i);
    g_bunch[i] = Bunch(i);
    if (!g_bunch[i]) return;
    g_sig[i] = Fingerprint(i);
    g_skipNoted[i] = 0;
    g_built++;
    if (objects) { g_withObjects++; g_objects += static_cast<unsigned>(objects); }
}

void FreeAll() {
    for (int i = 0; i < g_count; i++) {
        if (Bunch(i)) reinterpret_cast<void(__thiscall*)(void*)>(kFnShadowFree)(Shadow(i));
        g_bunch[i] = nullptr;
    }
}

bool FindTable() {
    const uint8_t* lea = reinterpret_cast<const uint8_t*>(kLeaStatic);
    const uint8_t* mov = reinterpret_cast<const uint8_t*>(kMovStart);
    const uint8_t* cmp = reinterpret_cast<const uint8_t*>(kCmpEnd);
    if (lea[0] != 0x8D || lea[1] != 0x86 || mov[0] != 0xB9 || cmp[0] != 0x81 || cmp[1] != 0xF9) return false;
    const uintptr_t start = *reinterpret_cast<const uint32_t*>(mov + 1), end = *reinterpret_cast<const uint32_t*>(cmp + 2);
    if (*reinterpret_cast<const uint32_t*>(lea + 2) != start + 8 || end <= start || (end - start) % kStaticSize) return false;
    const uintptr_t count = (end - start) / kStaticSize;
    if (count > kMaxStatic) return false;
    g_static = start - 4;
    g_count = static_cast<int>(count);
    return true;
}

bool Patch(bool on) {
    static bool s_foreign = false;
    if (s_foreign) return false;
    auto* p = reinterpret_cast<uint8_t*>(kCallGenPolys);
    const uintptr_t ours = reinterpret_cast<uintptr_t>(&GeneratePolys);
    const uintptr_t target = p[0] == 0xE8 ? kCallGenPolys + 5 + *reinterpret_cast<const int32_t*>(p + 1) : 0;
    if (target != ours && target != kFnGenPolys) {
        s_foreign = true;
        Logf("light pools: the call at %08X goes to %08X -- another mod's, left alone", static_cast<unsigned>(kCallGenPolys), static_cast<unsigned>(target));
        return false;
    }
    if ((target == ours) == on) return true;
    const int32_t rel = static_cast<int32_t>((on ? ours : kFnGenPolys) - (kCallGenPolys + 5));
    DWORD old = 0;
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(p + 1, &rel, 4);
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

unsigned FreeBunches() {
    unsigned n = 0;
    for (const uint8_t* b = *reinterpret_cast<const uint8_t* const*>(kEmptyBunches); b && n < 50000; b = At<const uint8_t*>(b, 0x54)) n++;
    return n;
}

}

void Set(bool on, void (*log)(const char* line)) {
    g_log = log;
    if (on != g_on) {
        static bool s_noTable = false;
        if (on && !g_count && !FindTable()) {
            if (!s_noTable) Logf("light pools: the static shadow table is not one this knows -- left off");
            s_noTable = true;
            return;
        }
        if (on && !Patch(true)) return;
        if (!on) Patch(false);
        g_on = on;
        FreeAll();
        if (on) Logf("light pools: on -- lamp pools also fall on large static objects (light_pools); %d static shadows at %08X", g_count, static_cast<unsigned>(g_static));
        else Logf("light pools: stock");
    }
    if (!g_on) return;
    const DWORD now = GetTickCount();
    if (now - g_nextPoll < 0x80000000u) {
        g_nextPoll = now + kPollMs;
        for (int i = 0; i < g_count; i++) {
            void* b = Bunch(i);
            if (!b) { g_bunch[i] = nullptr; continue; }
            if (b != g_bunch[i]) { g_bunch[i] = b; g_sig[i] = Fingerprint(i); continue; }
            if (Fingerprint(i) == g_sig[i]) continue;
            reinterpret_cast<void(__thiscall*)(void*)>(kFnShadowFree)(Shadow(i));
            g_bunch[i] = nullptr;
            g_freed++;
        }
        const unsigned free = FreeBunches();
        if (free < g_minFree) g_minFree = free;
    }
    if (now - g_nextReport < 0x80000000u) {
        if (g_nextReport && g_built)
            Logf("light pools: %u built, %u of them with polygons on objects (%u objects), %u rebuilt for new ground, %u left without objects (few poly bunches), fewest free poly bunches %u",
                 g_built, g_withObjects, g_objects, g_freed, g_skipped, g_minFree);
        g_nextReport = now + kReportMs;
        g_built = g_withObjects = g_objects = g_freed = g_skipped = 0;
        std::memset(g_skipNoted, 0, sizeof(g_skipNoted));
        g_minFree = 0xFFFFFFFFu;
    }
}

}
