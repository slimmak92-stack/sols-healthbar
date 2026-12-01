/*
SOLS.asi core: the weapon logic. In the split build it is its own dll,
loaded by the resident shim (SOLS.asi) and swapped live on a core update; under
SPIKE_MONOLITH it is compiled into the .asi.

The shim owns everything resident: samp's RPC handler, the detours, the download
worker and the model-slot registry. It calls in through CoreApi/CoreExt (spike_abi.h);
the core reaches the shim only through the HostApi handed to Init. A hook body is either a
sandwich, logic around the shim's Orig* trampoline, or an argument rewrite that only
returns. DoTick runs once a second; per-frame work rides the HUD weapon icon draw.

The core installs no hooks, starts no threads and patches no code, so it all runs on
the game thread. Core and shim have separate static CRTs and heaps: only POD, raw
pointers and caller-owned buffers cross. Game memory is read and written under SEH. Every
CWeaponInfo write is snapshotted and put back on holster, re-push and Shutdown, so a
swapped-in core never snapshots a patched value as the original.

The monolith keeps its mutable globals in .spkd/.spkb, which SpikeCoreStateRestore
resets for each connection. It never loads a dll, starts an exe or closes the game, as
Smart App Control and antivirus block those: its .asi update renames the running .asi to .old
(allowed for a loaded image) and moves the signed download into its place.

*/

#include "CWeaponInfo.h"
#include "CPed.h"
#include "CWeapon.h"
#include "CStreaming.h"
#include "CStreamingInfo.h"
#include "CAnimManager.h"
#include "CAnimBlendAssocGroup.h"
#include "CAnimBlock.h"
#include "common.h"
#include "CTimer.h"
#include "CPad.h"
#include "CMenuManager.h"
#include "CPedIntelligence.h"
#include "CTaskSimpleUseGun.h"
#include "CTaskSimpleGangDriveBy.h"
#include "CAnimBlendNode.h"
#include "StartupUpdate.h"
#include "CAnimBlendAssociation.h"
#include "CPools.h"
#include "CTxdStore.h"
#include "CSprite.h"
#include "CSprite2d.h"
#include "CCamera.h"
#include "CWorld.h"
#include "CColPoint.h"
#include "CRect.h"
#include "CRGBA.h"
#include "CAnimBlendHierarchy.h"
#include "CAnimBlendClumpData.h"
#include "RpHAnimBlendInterpFrame.h"
#include "NodeName.h"
#include "CKeyGen.h"
#include "CCutsceneMgr.h"
#include "RenderWare.h"
#include <cmath>

#include <windows.h>
#include "spike_abi.h"
#include "FileW.h"
#include "modpath.h"
#include <shlobj.h>
#ifdef SPIKE_MONOLITH
#include "MapIpl.h"
#include "MapSvc.h"
#include "Rows.h"
#include "Health.h"
#include "FairPlay.h"
#include "Hint.h"
#include "Click.h"
#include "WalkStyle.h"
#include "Downed.h"
#include "MeleeSync.h"
#include "NetPeds.h"
#include "Dirt.h"
#include "Occluders.h"
#include "OwnBubble.h"
#include "ModelEvict.h"
#include "PaintParts.h"
#include "DevLog.h"
#include "PreviewSpin.h"
#include "CmdHints.h"
#include "CarGun.h"
#include "EmptyGun.h"
#include "UiTex.h"
#include "Minimap.h"
#include "Radar.h"
#include "Flags.h"
#include "ServerTrust.h"
#include "RemoveCap.h"
#include "acoustics/Acoustics.h"
#ifdef SPIKE_NIGHTLY
#include "Gps.h"
#endif
#endif

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <vector>
#include <new>

#ifndef SPIKE_MONOLITH
#include "relaunch_blob.h"
#endif

#ifdef SPIKE_MONOLITH
#ifdef SPIKE_MONOLITH
void SpikeFairPlayTick(const HostApi* host, bool on);
bool SpikeAutoUpdateOn();
bool SpikeSwapStopping();
void SpikeSndPark(const void* data, unsigned size);
unsigned SpikeSndTake(void* out, unsigned cap);
#endif

#pragma data_seg(".spkd")
#pragma bss_seg(".spkb")
#endif

namespace {

#include "core/Addresses.h"

static const HostApi* g_host = nullptr;

unsigned GameFrame() {
    static unsigned s_fc = 0xFFFFFFFFu, s_ms = 0xFFFFFFFFu, s_id = 0;
    // m_FrameCounter alone stalls on clients that hold it back (30 ticks a second at 200 fps).
    if (CTimer::m_FrameCounter != s_fc || CTimer::m_snTimeInMilliseconds != s_ms) {
        s_fc = CTimer::m_FrameCounter;
        s_ms = CTimer::m_snTimeInMilliseconds;
        s_id++;
    }
    return s_id;
}

namespace perf {
enum Slot { kRpc, kSetWeapon, kAddModel, kIcon, kFire, kReload, kGive, kMakeChanges, kTick, kCross, kCopyCam, kAimGuard, kSlots };
enum Sub { kSubAnims, kSubs };
constexpr int kDepth = 16, kHist = 200, kHistUs = 25;
struct Stack { int64_t t0, excl; };
struct Stats {
    unsigned frames = 0, lost = 0, carLoads = 0;
    int64_t  carLoadSum = 0, carLoadMax = 0;
    int64_t  selfSum = 0, selfMax = 0, frameSum = 0, frameMax = 0;
    int64_t  slot[kSlots] = {}, sub[kSubs] = {};
    unsigned calls[kSlots] = {};
    unsigned hist[kHist + 1] = {};
};
Stack    g_stack[kDepth];
int      g_depth = 0;
DWORD    g_thread = 0;
unsigned g_frame = 0xFFFFFFFFu;
int64_t  g_frameT0 = 0, g_frameSelf = 0, g_freq = 0, g_lastLog = 0;
Stats    g_st;

inline int64_t Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
void FrameClose(int64_t now);
void Slow(int slot, int64_t self);
int g_rpcOp = -1;

inline bool Enter() {
    const DWORD tid = GetCurrentThreadId();
    if (!g_thread) g_thread = tid;
    if (tid != g_thread) return false;
    if (GameFrame() != g_frame) {
        if (g_depth) { g_st.lost++; g_depth = 0; }
        FrameClose(Now());
    }
    if (g_depth < kDepth) g_stack[g_depth] = { Now(), 0 };
    g_depth++;
    return true;
}
inline void Leave(int slot) {
    if (g_depth <= 0) return;
    g_depth--;
    if (g_depth >= kDepth) return;
    const int64_t self = Now() - g_stack[g_depth].t0 - g_stack[g_depth].excl;
    g_st.slot[slot] += self;
    g_st.calls[slot]++;
    g_frameSelf += self;
    if (g_freq && self * 1000 > 30 * g_freq) Slow(slot, self);
}
inline int64_t OrigBegin() { return (g_depth > 0 && GetCurrentThreadId() == g_thread) ? Now() : 0; }
inline void OrigEnd(int64_t t0) { if (t0 && g_depth > 0 && g_depth <= kDepth) g_stack[g_depth - 1].excl += Now() - t0; }
inline int64_t SubBegin() { return Now(); }
inline void SubEnd(int sub, int64_t t0) { g_st.sub[sub] += Now() - t0; }
} // namespace perf

static const char kCoreVersion[] = "core.2026.11.10.1";

constexpr uint8_t kWireVerAny = 0;

constexpr uint8_t kAckFail = 0, kAckInfo = 1, kAckAction = 2;

enum MfStatus { MF_IDLE = 0, MF_BUSY = 1, MF_READY = 2, MF_FAILED = 3 };

const char* FetchWhy(const char* keyOrTag) {
    static char s[64];
    s[0] = '\0';
    if (g_host && g_host->MfWhy && keyOrTag) g_host->MfWhy(keyOrTag, s, sizeof s);
    return s[0] ? s : "no reason";
}

constexpr int kNumWeaponSlots = 13;
constexpr int kMaxCatalog     = 64;

constexpr uint8_t kPolicyPreserveClip = 1 << 0;
constexpr uint8_t kPolicyClipDiag     = 1 << 1;
constexpr uint8_t kPolicyForceRestart = 1 << 2;
constexpr uint8_t kPolicyManualReload = 1 << 3;
constexpr uint8_t kPolicyGtaV         = 1 << 4;
constexpr uint8_t kPolicyAimGuard     = 1 << 5;
constexpr uint8_t kPolicyCustomAnims  = 1 << 6;

constexpr int kNumSkills = 4;   // POOR / STD / PRO / COP

constexpr int kAnimRateDonor   = 0;
constexpr int kAnimRateCarrier = 1;
constexpr int kAnimRateGroupOnly = 2;   // donor's anim group only
constexpr int kAnimRateStanceLevel = 3;   // donor's stance with its POOR anim group

constexpr int kIfpStreamBase = 25575;
constexpr int kMaxAnimBlocks = 180;

struct AnimSnapshot {
    unsigned int  animToPlay;
    float         loopStart, loopEnd;
    unsigned int  loopFire;
    unsigned int  loop2Start, loop2End, loop2Fire;
    float         breakoutTime;
    unsigned int  flags;
    float         moveSpeed;
    unsigned short aimOffsetIndex;
    unsigned short ammoClip;
    float         accuracy;
    float         spread;
};

struct AnimAssocDefRaw {
    char         GroupName[16];
    char         BlockName[16];
    int          ModelIndex;
    int          NumAnims;
    const char** AnimNames;
    void*        AnimDescr;
};
static_assert(sizeof(AnimAssocDefRaw) == 0x30, "AnimAssocDefinition must be 0x30");

struct CatalogEntry {
    bool     used;
    uint8_t  widx;
    uint8_t  carrier;
    uint8_t  donor;
    uint8_t  animSkill;   // 0 = auto (player's donor stat), else 1+WEAPSKILL_*
    uint8_t  animRate;
    uint16_t clip;
    uint8_t  soundDonor;
    float    spread;
    float    accuracy;
    float    rof;
    bool     semi;
    bool     sndSet;
    uint8_t  sndPitch;
    int8_t   sndVol;
    uint8_t  sndLow;
    uint8_t  sndTail;
    uint8_t  sndMix;
    char     key[32];
    char     dffSha[80];
    char     txdSha[80];
    uint32_t dffSize;
    uint32_t txdSize;
    int      modelSlot;
    bool     modelFailed;
};

struct LivePatch {
    CWeaponInfo* wi;
    AnimSnapshot orig;
};

struct ModelSwap {
    CWeaponInfo* wi[kNumSkills];
    int          saved[kNumSkills];
    int          count;
};

struct PedMemo { void* ped; int id; unsigned int epoch; unsigned frame; };

CatalogEntry g_catalog[kMaxCatalog] = {};
int          g_catalogCount = 0;

uint8_t g_policy = 0;

constexpr uint8_t kFxTracers   = 1 << 0;
constexpr uint8_t kFxBuckshot  = 1 << 2;
constexpr uint8_t kFxHands     = 1 << 3;
constexpr uint8_t kFxMagSwap   = 1 << 4;
constexpr uint8_t kFxAutoSound = 1 << 1;
uint8_t g_fxFlags = 0;
uint8_t g_caliberWidx[256] = {};   // mm x 10 by widx, 0 = the carrier's
uint8_t g_traceChance = 100;

uint8_t g_equipWidx[kNumWeaponSlots] = {};
bool    g_equipMode = false;

uint8_t g_pedWidx[kMaxSampPlayers] = {};

inline CPed* LocalPed() { return reinterpret_cast<CPed*>(FindPlayerPed(0)); }

LivePatch g_livePatch[kNumSkills] = {};
int       g_livePatchCount = 0;
int       g_liveBlocks[kNumSkills] = {};
int       g_liveBlockCount = 0;
int       g_liveCarrier    = -1;
int       g_liveGroup      = -1;

bool g_s2Applied  = false;
int  g_s2Carrier  = -1;
int  g_s2OrigClip = -1;

int g_giveWeaponDbg = 0;
int g_makeChangesDbg = 0;
int g_addModelDbg = 0;

unsigned int g_pedIdEpoch = 0;
constexpr int kPedMemo = 256;
PedMemo g_pedMemo[kPedMemo] = {};

char     g_wantVersion[40] = {};
char     g_wantUrl    [512] = {};
char     g_wantSha    [80]  = {};
uint32_t g_wantSize   = 0;
bool     g_updateWanted = false;
bool     g_updateDone   = false;
bool     g_updateFailed = false;

char     g_coreWantVersion[40]  = {};
char     g_coreWantUrl    [512] = {};
char     g_coreWantSha    [80]  = {};
uint32_t g_coreWantSize   = 0;
bool     g_coreUpdWanted  = false;
bool     g_coreUpdDone    = false;
bool     g_coreUpdFailed  = false;

void Log(const char* fmt, ...) {
    if (!g_host) return;
    char buf[512];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_host->Log(buf);
}

namespace perf {
void Slow(int slot, int64_t self) {
    static const char* const kNames[kSlots] = { "rpc", "set weapon", "add model", "icon", "fire", "reload", "give", "make changes",
                                                "tick", "cross", "copycam", "aimguard" };
    static DWORD s_saidAt = 0;
    const DWORD now = GetTickCount();
    if (s_saidAt && now - s_saidAt < 1000) return;
    s_saidAt = now;
    char what[24] = "";
    if (slot == kRpc && g_rpcOp >= 0) _snprintf_s(what, sizeof(what), _TRUNCATE, " op %d", g_rpcOp);
    Log("slow: %s%s took %.1f ms of one frame", slot >= 0 && slot < kSlots ? kNames[slot] : "?", what,
        static_cast<double>(self) * 1000.0 / static_cast<double>(g_freq));
}

void FrameClose(int64_t now) {
    if (!g_freq) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_freq = f.QuadPart > 0 ? f.QuadPart : 1; g_lastLog = now; }
    if (g_frame != 0xFFFFFFFFu && g_frameT0) {
        const int64_t ft = now - g_frameT0;
        if (ft > 0 && ft < g_freq) {
            g_st.frames++;
            g_st.frameSum += ft;
            if (ft > g_st.frameMax) g_st.frameMax = ft;
            g_st.selfSum += g_frameSelf;
            if (g_frameSelf > g_st.selfMax) g_st.selfMax = g_frameSelf;
            const int64_t us = g_frameSelf * 1000000 / g_freq;
            g_st.hist[us / kHistUs < kHist ? static_cast<int>(us / kHistUs) : kHist]++;
        }
    }
    g_frame = GameFrame();
    g_frameT0 = now;
    g_frameSelf = 0;
    if (now - g_lastLog < 60 * g_freq) return;
    g_lastLog = now;
    const Stats& t = g_st;
    if (t.frames) {
        const double f = static_cast<double>(t.frames), us = 1000000.0 / static_cast<double>(g_freq);
        const auto pf = [&](int64_t v) { return static_cast<double>(v) * us / f; };
        const auto pct = [&](double q) {
            const unsigned want = static_cast<unsigned>(q * f);
            unsigned run = 0;
            for (int k = 0; k <= kHist; k++) { run += t.hist[k]; if (run > want) return (k + 1) * kHistUs; }
            return (kHist + 1) * kHistUs;
        };
        const int64_t other = t.slot[kSetWeapon] + t.slot[kAddModel] + t.slot[kFire] + t.slot[kReload] + t.slot[kGive] + t.slot[kMakeChanges];
        const double frameUs = pf(t.frameSum);
        Log("perf: %u frames %.1f fps (frame avg %.2f max %.1f ms) | core %.0f us/frame = %.2f%% of the frame, p50 <%d p99 <%d max %.0f us"
            " | us/frame: aimguard %.1f (anims %.1f) copycam %.1f icon %.1f cross %.1f tick %.1f rpc %.1f other %.1f"
            " | car loads %u avg %.1f max %.1f ms | lost %u",
            t.frames, frameUs > 0 ? 1000000.0 / frameUs : 0.0, frameUs / 1000.0, static_cast<double>(t.frameMax) * us / 1000.0,
            pf(t.selfSum), frameUs > 0 ? 100.0 * pf(t.selfSum) / frameUs : 0.0, pct(0.5), pct(0.99), static_cast<double>(t.selfMax) * us,
            pf(t.slot[kAimGuard]), pf(t.sub[kSubAnims]), pf(t.slot[kCopyCam]),
            pf(t.slot[kIcon]), pf(t.slot[kCross]), pf(t.slot[kTick]), pf(t.slot[kRpc]), pf(other),
            t.carLoads, t.carLoads ? static_cast<double>(t.carLoadSum) * us / 1000.0 / t.carLoads : 0.0, static_cast<double>(t.carLoadMax) * us / 1000.0, t.lost);
    }
    g_st = Stats();
}
} // namespace perf

constexpr int kFaultFrames = 10;
struct FaultInfo { unsigned code; uintptr_t at, data; unsigned rw; uintptr_t ret[kFaultFrames]; int nret; };

bool FaultCode(uintptr_t a) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (a < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi)) return false;
    return mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE
        && (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool FaultReturn(uintptr_t r) {
    if (!FaultCode(r - 8) || !FaultCode(r - 1)) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(r);
    if (p[-5] == 0xE8) return true;
    static const int kLens[] = { 2, 3, 4, 6, 7 };
    for (const int k : kLens)
        if (p[-k] == 0xFF && (p[-k + 1] & 0x38) == 0x10) return true;
    return false;
}

int NoteFault(EXCEPTION_POINTERS* ep, FaultInfo& fi) {
    if (ep && ep->ExceptionRecord) {
        fi.code = ep->ExceptionRecord->ExceptionCode;
        fi.at = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        fi.rw = ep->ExceptionRecord->NumberParameters >= 1 ? static_cast<unsigned>(ep->ExceptionRecord->ExceptionInformation[0]) : 0;
        fi.data = ep->ExceptionRecord->NumberParameters >= 2 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    }
    fi.nret = 0;
    if (ep && ep->ContextRecord) {
        const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
        const uintptr_t top = reinterpret_cast<uintptr_t>(tib->StackBase);
        uintptr_t sp = ep->ContextRecord->Esp;
        for (int i = 0; i < 1024 && sp + 4 <= top && fi.nret < kFaultFrames; i++, sp += 4) {
            const uintptr_t v = *reinterpret_cast<const uintptr_t*>(sp);
            if (FaultReturn(v)) fi.ret[fi.nret++] = v;
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void FaultName(uintptr_t a, char* out, size_t cap) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(a), &m) && m) {
        GetModuleFileNameA(m, path, sizeof(path));
        const char* b = std::strrchr(path, '\\');
        _snprintf_s(out, cap, _TRUNCATE, "%s+0x%X", b ? b + 1 : path, static_cast<unsigned>(a - reinterpret_cast<uintptr_t>(m)));
    } else {
        _snprintf_s(out, cap, _TRUNCATE, "%p", reinterpret_cast<void*>(a));
    }
}

void LogFault(const char* what, const FaultInfo& fi) {
    char at[96];
    FaultName(fi.at, at, sizeof(at));
    char stack[kFaultFrames * 48] = "-";
    size_t len = 0;
    for (int i = 0; i < fi.nret && len + 1 < sizeof(stack); i++) {
        char n[96];
        FaultName(fi.ret[i], n, sizeof(n));
        const int w = _snprintf_s(stack + len, sizeof(stack) - len, _TRUNCATE, "%s%s", i ? " < " : "", n);
        if (w < 0) break;
        len += static_cast<size_t>(w);
    }
    const char* how = fi.code != 0xC0000005u ? "data" : fi.rw == 0 ? "reading" : fi.rw == 1 ? "writing" : fi.rw == 8 ? "executing" : "touching";
    Log("%s: code %08X at %s, %s %p | stack %s", what, fi.code, at, how, reinterpret_cast<void*>(fi.data), stack);
}

void ReplyVer(uint8_t ver, uint8_t op, uint8_t code, const char* fmt, ...) {
    char msg[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    Log("%s: %s", code == kAckFail ? "ERR" : "OK ", msg);
    if (g_host) g_host->SendAck(ver, op, code, msg);
}

void Reply(uint8_t op, bool ok, const char* fmt, ...) {
    char msg[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    Log("%s: %s", ok ? "OK " : "ERR", msg);
    if (g_host) g_host->SendAck(g_host->wireVer, op, ok ? kAckAction : kAckFail, msg);
}

constexpr int kMaxGunId = 46;
inline bool ValidGunId(int id)  { return id >= 1 && id <= kMaxGunId; }
inline int  GunIdOrNone(int id) { return ValidGunId(id) ? id : 0; }

// GetWeaponInfo adds the skill offset unchecked: outside guns 22-32, skills 0, 2 and 3 are another gun's entry.
inline bool HasSkillLevels(int gun) { return gun >= 22 && gun <= 32; }
inline int  RealSkill(int gun, int skill) { return HasSkillLevels(gun) ? skill : 1; }

inline float SaneTuning(float v) { return (v >= 0.0f && v <= 100.0f) ? v : -1.0f; }

inline float SaneRof(float v) {
    if (!(v > 0.0f && v < 1000.0f)) return -1.0f;
    return v < 0.25f ? 0.25f : (v > 4.0f ? 4.0f : v);
}

bool IsHex64(const char* s) {
    if (!s) return false;
    size_t n = 0;
    for (; s[n]; n++) {
        const char c = s[n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return n == 64;
}

int CompareVersions(const char* a, const char* b) {
    for (;;) {
        while (*a && (*a < '0' || *a > '9')) a++;
        while (*b && (*b < '0' || *b > '9')) b++;
        if (!*a && !*b) return 0;
        if (!*a) return -1;
        if (!*b) return 1;
        unsigned long long x = 0, y = 0;
        for (; *a >= '0' && *a <= '9'; a++) if (x < 100000000000000ULL) x = x * 10 + unsigned(*a - '0');
        for (; *b >= '0' && *b <= '9'; b++) if (y < 100000000000000ULL) y = y * 10 + unsigned(*b - '0');
        if (x != y) return x < y ? -1 : 1;
    }
}

bool ReleaseVersionShape(const char* v, const char* prefix) {
    const size_t pl = strlen(prefix);
    if (strncmp(v, prefix, pl) != 0) return false;
    v += pl;
    static const int kDigits[] = { 4, 2, 2, -1 };
    for (int part = 0; part < 4; part++) {
        int n = 0;
        while (v[n] >= '0' && v[n] <= '9') n++;
        if (n == 0 || n > 9 || (kDigits[part] > 0 && n != kDigits[part])) return false;
        v += n;
        if (part < 3) { if (*v != '.') return false; v++; }
    }
    return *v == '\0';
}

bool FileCarriesVersion(const char* path, const char* version, const char* prefix) {
    if (!ReleaseVersionShape(version, prefix)) return false;
    HANDLE f = CreateFileAnsi(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    bool found = false;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart <= 48ll * 1024 * 1024) {
        const DWORD len = static_cast<DWORD>(sz.QuadPart);
        uint8_t* buf = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), 0, len));
        DWORD got = 0;
        if (buf && ReadFile(f, buf, len, &got, nullptr) && got == len) {
            const size_t vl = strlen(version);
            for (size_t i = 1; !found && i + vl < got; i++)
                found = (buf[i - 1] < '0' || buf[i - 1] > '9') && buf[i - 1] != '.' && buf[i + vl] == 0
                     && std::memcmp(buf + i, version, vl) == 0;
        }
        if (buf) HeapFree(GetProcessHeap(), 0, buf);
    }
    CloseHandle(f);
    return found;
}

bool SigPaths(const char* url, const char* dest, char* sigUrl, size_t urlCap, char* sigDest, size_t destCap) {
    return _snprintf_s(sigUrl,  urlCap,  _TRUNCATE, "%s.sig", url)  > 0
        && _snprintf_s(sigDest, destCap, _TRUNCATE, "%s.sig", dest) > 0;
}

bool TxdLoadFile(int slot, const char* path) {
    typedef void*(__cdecl* OpenFn)(int, int, const void*);
    typedef int(__cdecl* CloseFn)(void*, void*);
    typedef bool(__cdecl* LoadFn)(int, void*);
    void* stream = reinterpret_cast<OpenFn>(kFnRwStreamOpen)(2, 1, path);
    if (!stream) return false;
    const bool ok = reinterpret_cast<LoadFn>(kFnTxdLoadStream)(slot, stream);
    reinterpret_cast<CloseFn>(kFnRwStreamClose)(stream, nullptr);
    return ok;
}

#include "core/Weapons.inl"

#include "core/Update.inl"

#include "core/HeldWeapon.inl"

#include "core/GunModels.inl"

#include "core/Vehicles.inl"

#include "core/HudIcons.inl"

void AimGuardReport();
bool AimGuardOn();
void XhairHookCheck();
void ReloadGuardReport();
void CustomAnimsTick();

void SndTick();
void SndFrame();
#include "GangArt.inl"


void DoTick() {
#ifdef SPIKE_TEST_NOCAT
    TestDropCatalogue();
#endif
    PollAsiUpdate();
    AimGuardReport();
    XhairHookCheck();
    ReloadGuardReport();
    CustomAnimsTick();
    HealHandling();
    ClampHeldClip();
    g_host->DrainClipEvents();

    if (g_bindCapture) {
        __try { PollBinds(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    if (g_policy & kPolicyClipDiag) {
        __try {
            CPed* p = reinterpret_cast<CPed*>(LocalPed());
            if (p) {
                const int slot = static_cast<int>(p->m_nSelectedWepSlot);
                if (slot >= 0 && slot < kNumWeaponSlots
                    && static_cast<int>(p->m_aWeapons[slot].m_eWeaponType) > 0) {
                    CWeapon* w = &p->m_aWeapons[slot];
                    g_host->SetClipWatchAddr(&w->m_nAmmoInClip, w->m_nAmmoInClip);
                    static unsigned s_lastClip = 0xFFFFFFFF;
                    static int      s_lastSlot = -1;
                    if (w->m_nAmmoInClip != s_lastClip || slot != s_lastSlot) {
                        s_lastClip = w->m_nAmmoInClip;
                        s_lastSlot = slot;
                        Log("clipdiag: slot %d weapon %d clip %u total %u (info clip %u)",
                            slot, (int)w->m_eWeaponType, w->m_nAmmoInClip, w->m_nAmmoTotal,
                            WeaponInfoFor((int)w->m_eWeaponType) ? WeaponInfoFor((int)w->m_eWeaponType)->m_nAmmoClip : 0);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    for (int i = 0; i < kMaxCatalog; i++) {
        CatalogEntry& e = g_catalog[i];
        if (!e.used || !e.key[0] || e.modelSlot >= 0 || e.modelFailed) continue;

        char dff[MAX_PATH] = {}, txd[MAX_PATH] = {};
        const int st = g_host->MfEnsure(e.key, e.dffSha, e.dffSize,
                                        e.txdSha, e.txdSize,
                                        dff, txd, MAX_PATH);
        if (st == MF_BUSY || st == MF_IDLE) continue;
        if (st == MF_FAILED) {
            e.modelFailed = true;
            Log("tick: '%s' unavailable -- widx %u keeps the stock model", e.key, e.widx);
            continue;
        }

        const int slot = g_host->RegisterWeaponModel(e.key, dff, txd);
        if (slot < 0) { e.modelFailed = true; continue; }
        e.modelSlot = slot;
        Log("tick: widx %u model '%s' ready in slot %d", e.widx, e.key, slot);

        __try {
            CPed* p = reinterpret_cast<CPed*>(LocalPed());
            if (p) {
                const int held = static_cast<int>(p->m_nSelectedWepSlot);
                if (held >= 0 && held < kNumWeaponSlots && g_equipWidx[held] == e.widx) {
                    const bool drawn = p->m_pWeaponObject != nullptr;
                    OnSetCurrentWeapon(reinterpret_cast<void*>(p), held);
                    PutAwayInCar(p, drawn);
                    Log("tick: redrew slot %d now that '%s' is loaded", held, e.key);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("tick: cold-start redraw faulted");
        }
    }

    {
        FaultInfo fi{};
        __try { StockArtTick(); } __except (NoteFault(GetExceptionInformation(), fi)) {
            Log("stock art: tick faulted (code %08X at %p, data %p)", fi.code, reinterpret_cast<void*>(fi.at), reinterpret_cast<void*>(fi.data));
        }
    }
    CarsTick();
    __try { IconsTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("hud icons: tick faulted"); }
    GangArtTick();
    __try { SndTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("gun sounds: tick faulted"); }
#ifdef SPIKE_MONOLITH
    health::Tick(g_host);
    SpikeFairPlayTick(g_host, AimGuardOn());
    hint::Tick();
    dirt::Tick();
    occluders::Tick();
    evict::Tick(g_host);
    flags::Tick();
    minimap::Tick(g_host);
    radar::Tick(g_host);
#ifdef SPIKE_NIGHTLY
    gps::Tick(g_host);
#endif
#endif
}

void DoSeatAim(const uint8_t* d, size_t n, size_t off, uint8_t op);
void DoPedSay(const uint8_t* d, size_t n, size_t off, uint8_t op);
void DoDryClick(const uint8_t* d, size_t n, size_t off);
void DoGunSounds(const uint8_t* d, size_t n, size_t off, uint8_t op);
void DoHitbox(const uint8_t* d, size_t n, size_t off, uint8_t op);

void SafeTick() {
    FaultInfo fi{};
    __try { DoTick(); } __except (NoteFault(GetExceptionInformation(), fi)) {
        static DWORD s_said = 0;
        static unsigned s_n = 0;
        s_n++;
        if (!s_said || GetTickCount() - s_said >= 60000) {
            s_said = GetTickCount();
            HMODULE mod = nullptr;
            char path[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(fi.at), &mod) && mod)
                GetModuleFileNameA(mod, path, sizeof(path));
            const char* base = std::strrchr(path, '\\');
            Log("tick: faulted (code %08X at %s+0x%X, data %p), %u time(s) so far", fi.code, base ? base + 1 : path,
                static_cast<unsigned>(fi.at - reinterpret_cast<uintptr_t>(mod)), reinterpret_cast<void*>(fi.data), s_n);
        }
    }
}

void BeatEcho(const uint8_t* d, size_t n, size_t off) {
    static int32_t s_nonce = 0;
    static DWORD s_got = 0, s_sent = 0;
    static bool s_due = false;
    const DWORD now = GetTickCount();
    if (off + 4 <= n) { std::memcpy(&s_nonce, d + off, 4); s_got = now; s_due = true; return; }
    if (!s_due || now - s_got < 500 || now - s_sent < 1000 || !g_host || !g_host->SendAck) return;
    s_due = false;
    s_sent = now;
    char msg[24];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "beat %ld", static_cast<long>(s_nonce));
    g_host->SendAck(g_host->wireVer, 9, kAckInfo, msg);
}

void OnRpc(const uint8_t* d, unsigned bits) {
    const size_t n = bits / 8;

    size_t off = 0;
    #define NEED(k) if (off + (k) > n) { Log("rpc213: truncated at %u", (unsigned)off); return; }

    NEED(1); const uint8_t ver = d[off++];
    NEED(1); const uint8_t op  = d[off++];

    if (ver == kWireVerAny && op == 10) { DoAsiUpdate(d, n, off, op); return; }

    if (ver != g_host->wireVer) {
        static uint8_t s_saidVer = 0xFF;
        if (s_saidVer != ver) {
            s_saidVer = ver;
            Log("rpc213: wire ver %u != %u -- this build is %s and needs updating", ver, g_host->wireVer, g_host->asiVersion);
        }
        return;
    }

    if (op == 6)  { DoEquipMap  (d, n, off, op); return; }
    if (op == 7)  { DoCatalogue (d, n, off, op); return; }
    if (op == 8)  { DoPedEquip  (d, n, off, op); return; }
    if (op == 9)  { BeatEcho(d, n, off); SafeTick(); return; }
    if (op == 11) { DoCoreUpdate(d, n, off, op); return; }
    if (op == 12) { DoWeaponTuning(d, n, off, op); return; }
    if (op == 17) { DoSeatAim(d, n, off, op); return; }
    if (op == 13) { DoBuffs(d, n, off, op); return; }
    if (op == 14) { DoBinds(d, n, off, op); return; }
    if (op == 15) { DoCarModels(d, n, off, op); return; }
#ifdef SPIKE_TEST_NOART
    if (op == 16 || op == 21 || op == 22 || op == 25) {
        static bool s_dropped[4];
        bool& once = s_dropped[op == 16 ? 0 : op == 21 ? 1 : op == 22 ? 2 : 3];
        if (!once) { once = true; Log("TEST: op %u dropped unanswered", op); return; }
    }
#endif
    if (op == 16) { DoHudIcons(d, n, off, op); return; }
    if (op == 21) { DoGunSounds(d, n, off, op); return; }
    if (op == 22) { DoStockArt(d, n, off, op); return; }
    if (op == 23) { DoHitbox(d, n, off, op); return; }
    if (op == 24) { DoSprayColours(d, n, off, op); return; }
    if (op == 25) { DoTagIcons(d, n, off, op); return; }
    if (op == 26) { DoPaintDesigns(d, n, off, op); return; }
    if (op == 27) { DoVehiclePaint(d, n, off, op); return; }
    if (op == 35) { DoPedSay(d, n, off, op); return; }
#ifdef SPIKE_MONOLITH
    if (op == 28) { char dir[MAX_PATH]; CoreCacheDir(dir, sizeof(dir)); mapsvc::OnOp(d, n, off, g_host, g_artBase, dir); return; }
    if (op == 45) { char dir[MAX_PATH]; CoreCacheDir(dir, sizeof(dir)); rows::OnOp(d, n, off, g_host, g_artBase, dir); return; }
    if (op == 31) { hint::OnOp(d, n, off, g_host); return; }
    if (op == 38) { flags::OnOp(d, n, off, op, g_host); return; }
    if (op == 41) { ReplyVer(g_host->wireVer, op, kAckInfo, "rbcap %d %s", rbcap::Cap(), rbcap::How()); return; }
    if (op == 90 || op == 91) { acoustics::OnOp(op, d, n, off, g_host); return; }
#ifdef SPIKE_NIGHTLY
    if (op == 39) { gps::OnOp(d, n, off, g_host); return; }
    if (op == 40) { char dir[MAX_PATH]; CoreCacheDir(dir, sizeof(dir)); gps::OnRoadsOp(d, n, off, g_host, dir); return; }
#endif
    if (op == 33) { click::OnOp(d, n, off, g_host); return; }
    if (op == 43) { walkstyle::OnOp(d, n, off, g_host); return; }
    if (op == 44) { netpeds::OnOp(d, n, off, g_host); return; }
    if (op == 46) { dirt::OnOp(d, n, off, g_host); return; }
    if (op == 59) { occluders::OnOp(d, n, off, g_host); return; }
    if (op == 61) { ownbubble::OnOp(d, n, off, g_host); return; }
    if (op == 56) { DoVehicleParts(d, n, off, op); return; }
    if (op == 50) { previewspin::OnOp(d, n, off, g_host); return; }
    if (op == 53) { cmdhints::OnOp(d, n, off, g_host); return; }
    if (op == 55) { downed::OnOp(d, n, off, g_host); return; }
    if (op == 57) { meleesync::OnOp(d, n, off, g_host); return; }
    if (op == 47) { DoDryClick(d, n, off); return; }
    if (op == 49 || op == 51) { devlog::OnOp(d, n, off, g_host); return; }
    if (op == 34) { char dir[MAX_PATH]; CoreCacheDir(dir, sizeof(dir)); uitex::OnOp(d, n, off, g_host, g_artBase, dir); return; }
    if (op == 62) { radar::OnOp(d, n, off, g_host); return; }
#endif
    if (op == 20) return;   // retired movement mask, still sent by older servers

    NEED(1); const uint8_t carrier = d[off++];
    NEED(2); const uint16_t clip   = static_cast<uint16_t>(d[off] | (d[off + 1] << 8)); off += 2;
    NEED(1); const uint8_t nameLen = d[off++];
    NEED(nameLen);
    char name[64] = {};
    const size_t copyLen = nameLen < sizeof(name) - 1 ? nameLen : sizeof(name) - 1;
    std::memcpy(name, d + off, copyLen);
    #undef NEED

    Log("rpc213: op=%u carrier=%u clip=%u name='%s'", op, carrier, clip, name);

    switch (op) {
        case 3: DoClip(carrier, clip, op);         break;
        case 4: DoDump(carrier, op);               break;
        default: Log("rpc213: unknown op %u", op); break;
    }
}

#include "core/Recoil.inl"

#include "core/DriveBy.inl"

#include "core/AimCamera.inl"

#include "core/GunAnim.inl"

#include "core/BodyAnim.inl"

#include "core/CustomAnims.inl"

#include "core/ReloadRing.inl"

#include "core/GunSounds.inl"

#include "core/Tracers.inl"

void T_OnBulletTrace(const float* from, const float* to, int w, void* by) {
    __try { OnBulletTrace(from, to, w, by); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void FrameTickIfIconGone() {
    if (GameFrame() - g_iconTickFrame < 3u || TheCamera.m_bWideScreenOn || !*reinterpret_cast<const bool*>(kDisplayHud) || FrontEndMenuManager.m_bMenuActive) return;   // CTheScripts::bDisplayHud
    CPed* me = reinterpret_cast<CPed*>(LocalPed());
    if (me) FrameTick(me);
}

void T_OnRenderTraces() {
    __try { FrameTickIfIconGone(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { OnRenderTraces(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void T_OnPadsUpdated() {
    __try { OnPadsUpdated(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
#ifdef SPIKE_MONOLITH
    __try { DryTrigger(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { CrouchGuard(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
}
void OnBulletTest();
void T_OnBulletTest() {
    __try { OnBulletTest(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

float OnVehicleBulletDamage(void* vehicle, void* damager, int weapon, float intensity) {
    if (g_reachX10 <= 10 || weapon < 22 || weapon > 34 || !vehicle) return intensity;
    CPed* ped = PedIfValid(damager);
    if (!ped) return intensity;
    float range = 0.0f;
    if (weapon <= 33 && g_rangeSaved[weapon]) range = g_rangeStock[weapon][1];
    else if (const CWeaponInfo* wi = RangeEntry(weapon, 1)) range = wi->m_fWeaponRange;
    if (range <= 0.0f) return intensity;
    const CVector& a = ped->GetPosition();
    const CVector& b = reinterpret_cast<CEntity*>(vehicle)->GetPosition();
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist <= range) return intensity;
    return intensity * std::exp(-(dist - range) / range);
}
float T_OnVehicleBulletDamage(void* vehicle, void* damager, int weapon, float intensity) {
    __try { return OnVehicleBulletDamage(vehicle, damager, weapon, intensity); } __except (EXCEPTION_EXECUTE_HANDLER) { return intensity; }
}

void OnDrawCrossHairs() {
    g_xhairCallAt = GetTickCount();
    bool mine = false;
    if (AimOn()) {
        __try { mine = DrawAimDot(); } __except (EXCEPTION_EXECUTE_HANDLER) { mine = false; }
    }
    LogXhair(mine);
    if (!mine && g_hostExt) { const int64_t po = perf::OrigBegin(); g_hostExt->OrigDrawCrossHairs(); perf::OrigEnd(po); }
    __try { DrawReloadRing(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { DrawXhairPreview(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void AttachExt(const HostExt* host) {
    g_hostExt = (host && host->extVersion >= 1) ? host : nullptr;
    Log("core: GTA V aim extension %s (shim ext %u)", g_hostExt ? "attached" : "refused", host ? host->extVersion : 0u);
}

int Init(const HostApi* host) {
    if (!host || host->abiVersion != SPIKE_ABI_VERSION) return 0;
    g_host = host;
#ifdef SPIKE_MONOLITH
    cargun::SetDrawnTest(&HeldDrawnFor);
#endif
    Log("core: SOLS.asi core %s adopted (abi %u, wire %u, asi %s)",
        kCoreVersion, host->abiVersion, host->wireVer, host->asiVersion);
    return 1;
}

#define SLOW_STEP(name, ...) do { const ULONGLONG t0_ = GetTickCount64(); __VA_ARGS__; const ULONGLONG d_ = GetTickCount64() - t0_; if (d_ >= 100) Log("stop: %s took %llu ms", name, d_); } while (0)

void Shutdown() {
    // Everything back to stock, or the next core snapshots our values as its originals.
    SemiRelease();
    g_fxFlags = 0;
    RevertReach();
    for (Tracer& t : g_traces) t.on = false;
    __try { GunAnimShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { BodyKickShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { HandIkShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    SLOW_STEP("custom anims", CustomAnimsShutdown());
    __try { CarAimDrop(); KickAimTakeOff(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { DriveByAnimsRelease(); SeatPoseDrop(reinterpret_cast<CPed*>(LocalPed())); SeatAimShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { HitboxRelease(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
#ifdef SPIKE_MONOLITH
    SLOW_STEP("map", __try { mapsvc::Shutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {});
    flags::Reset();
    click::Reset();
    uitex::Reset();
    radar::Reset();
#ifdef SPIKE_NIGHTLY
    __try { gps::Shutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
    SLOW_STEP("sound", __try { acoustics::Shutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("sound: shutdown faulted"); });
#endif
    g_hitboxFlags = 0;
    SLOW_STEP("weapon info", RestoreLive());
    SLOW_STEP("vanilla anims", RevertVanillaAnims());
    SLOW_STEP("vanilla", RevertVanilla());
    SLOW_STEP("cars", __try { CarsShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("cars: shutdown faulted"); });
    SLOW_STEP("hud icons", __try { IconsShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("hud icons: shutdown faulted"); });
    SLOW_STEP("gang art", GangArtShutdown());
    SLOW_STEP("gun sounds", __try { SndShutdown(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("gun sounds: shutdown faulted"); });
    g_bindMode = 0; g_bindCount = 0; g_bindCapture = false;
    if (g_s2Applied) {
        __try {
            CWeaponInfo* orig = WeaponInfoFor(g_s2Carrier);
            if (orig) orig->m_nAmmoClip = static_cast<unsigned short>(g_s2OrigClip);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        g_s2Applied = false;
    }
}

void T_OnRpc(const uint8_t* d, unsigned bits) {
    const bool t = perf::Enter();
    perf::g_rpcOp = d && bits >= 16 ? d[1] : -1;
    OnRpc(d, bits);
    if (t) perf::Leave(perf::kRpc);
    perf::g_rpcOp = -1;
}
void T_OnSetCurrentWeapon(void* ped, int slot) { const bool t = perf::Enter(); OnSetCurrentWeapon(ped, slot); if (t) perf::Leave(perf::kSetWeapon); }
int  T_OnAddWeaponModel(void* ped, int m) { const bool t = perf::Enter(); const int r = OnAddWeaponModel(ped, m); if (t) perf::Leave(perf::kAddModel); return r; }
void T_OnDrawWeaponIcon(void* ped, int x, int y, float a) { g_iconCallAt = GetTickCount(); const bool t = perf::Enter(); OnDrawWeaponIcon(ped, x, y, a); if (t) perf::Leave(perf::kIcon); }
int  T_OnWeaponFire(void* self, int w, void* parent, int ae) { const bool t = perf::Enter(); const int r = OnWeaponFire(self, w, parent, ae); if (t) perf::Leave(perf::kFire); return r; }
int  T_OnWeaponReload(void* self, int w, void* parent, int ae) { const bool t = perf::Enter(); const int r = OnWeaponReload(self, w, parent, ae); if (t) perf::Leave(perf::kReload); return r; }
int  T_OnGiveWeapon(void* ped, int w, unsigned ammo, int lu) { const bool t = perf::Enter(); const int r = OnGiveWeapon(ped, w, ammo, lu); if (t) perf::Leave(perf::kGive); return r; }
void T_OnMakeChanges(void* ped, int w) { const bool t = perf::Enter(); OnMakeChanges(ped, w); if (t) perf::Leave(perf::kMakeChanges); }
void T_DoTick() { const bool t = perf::Enter(); DoTick(); if (t) perf::Leave(perf::kTick); }
void T_OnDrawCrossHairs() { const bool t = perf::Enter(); OnDrawCrossHairs(); if (t) perf::Leave(perf::kCross); }
void T_OnCopyCameraMatrix(void* cam, int u) { const bool t = perf::Enter(); OnCopyCameraMatrix(cam, u); if (t) perf::Leave(perf::kCopyCam); }
void T_OnAimGuard(int where) { const bool t = perf::Enter(); OnAimGuard(where); if (t) perf::Leave(perf::kAimGuard); }

const CoreApi g_coreApi = {
    SPIKE_ABI_VERSION,
    kCoreVersion,
    Init,
    T_OnRpc,
    T_OnSetCurrentWeapon,
    T_OnAddWeaponModel,
    T_OnDrawWeaponIcon,
    T_OnWeaponFire,
    T_OnWeaponReload,
    T_OnGiveWeapon,
    T_OnMakeChanges,
    T_DoTick,
    Shutdown,
};

} // namespace

SPIKE_CORE_EXPORT const CoreApi* SpikeGetCore(void) { return &g_coreApi; }

#if defined(SPIKE_MONOLITH) && !defined(SPIKE_LITE)
int  SpikeCompareVersions(const char* a, const char* b) { return CompareVersions(a, b); }
bool SpikeFileCarriesVersion(const char* path, const char* version) { return FileCarriesVersion(path, version, ""); }
bool SpikeInstallStagedAsi(const char* selfNew, char* why, size_t cap) { return InstallStagedAsi(selfNew, why, cap); }
#endif

namespace {
const CoreExt g_coreExtApi = {
    SPIKE_EXT_VERSION,
    AttachExt,
    T_OnDrawCrossHairs,
    T_OnCopyCameraMatrix,
    T_OnAimGuard,
    {},             // ext 3, retired: null for older shims
    T_OnBulletTrace,
    T_OnRenderTraces,
    T_OnPadsUpdated,
    T_OnBulletTest,
    T_OnVehicleBulletDamage,
    T_OnFxParticle,
    OnBulletHit,
    OnPedTasks,
};
} // namespace

SPIKE_CORE_EXPORT const CoreExt* SpikeGetCoreExt(void) { return &g_coreExtApi; }

#ifdef SPIKE_MONOLITH
// Outside .spkd/.spkb from here on, so this state survives restores.
#pragma data_seg()
#pragma bss_seg()

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {
struct StateSection { uint8_t* base; size_t size; uint8_t* copy; };
StateSection s_state[2] = {};
bool         s_stateSaved = false;

// VirtualSize, not SizeOfRawData: it covers the zeroed tail of .spkb.
bool FindSection(const char* name, uint8_t*& base, size_t& size) {
    uint8_t* image = reinterpret_cast<uint8_t*>(&__ImageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        char nm[IMAGE_SIZEOF_SHORT_NAME + 1] = {};
        std::memcpy(nm, s->Name, IMAGE_SIZEOF_SHORT_NAME);
        if (strcmp(nm, name) != 0) continue;
        base = image + s->VirtualAddress;
        size = s->Misc.VirtualSize;
        return size != 0;
    }
    return false;
}
} // namespace

extern "C" unsigned SpikeCoreStateSave(void) {
    if (!s_stateSaved) {
        s_stateSaved = true;
        const char* names[2] = { ".spkd", ".spkb" };
        for (int i = 0; i < 2; i++) {
            StateSection& st = s_state[i];
            if (!FindSection(names[i], st.base, st.size)) { st.base = nullptr; st.size = 0; continue; }
            st.copy = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), 0, st.size));
            if (st.copy) std::memcpy(st.copy, st.base, st.size);
            else { st.base = nullptr; st.size = 0; }
        }
    }
    return static_cast<unsigned>(s_state[0].size + s_state[1].size);
}

extern "C" void SpikeCoreStateRestore(void) {
    if (!s_stateSaved) return;
    // Freed first: the restore would orphan the anim keys' heap buffer.
    std::vector<AnimKeys>().swap(g_animEmb);
    for (StateSection& st : s_state)
        if (st.base && st.copy) std::memcpy(st.base, st.copy, st.size);
}
#endif  // SPIKE_MONOLITH
