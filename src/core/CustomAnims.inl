#include "anim_embed.h"

/*
SA 1.0 US anim layout:

    CAnimBlendHierarchy  +0 hash, +4 sequences, +8 count (int16), +0xA compressed,
                         +0x10 total time (0 while key times are absolute)
    CAnimBlendSequence   +0 bone id (with flag 0x10), +4 flags (2 translation,
                         4 compressed keys, 8 keys in the hierarchy's shared block),
                         +6 key count, +8 keys

Compressed keys are int16: rotation x4096, time x60, translation x1024. Times are absolute
until the first Uncompress, then each is relative to the previous key.
*/
struct RawAnimSeq  { uint16_t bone; uint16_t hashHi; uint16_t flags; uint16_t n; void* keys; };
struct RawAnimHier { uint32_t hash; RawAnimSeq* seq; int16_t count; uint8_t compressed, keepCompressed; int32_t block; float total; void* link; };
static_assert(sizeof(RawAnimSeq) == 0xC && sizeof(RawAnimHier) == 0x18, "SA anim layout");

constexpr uint16_t kSeqTrans = 2, kSeqCompressed = 4, kSeqShared = 8, kSeqBone = 0x10;
constexpr int kAnimMaxSeqs = 64;

struct AnimBone { uint16_t bone = 0; bool trans = false; int n = 0; std::vector<int16_t> k; };   // k: rotation x,y,z,w, absolute time, then x,y,z if trans
struct AnimKeys {
    std::vector<AnimBone> bones;
    const AnimBone* Find(uint16_t bone) const {
        for (const AnimBone& b : bones) if (b.bone == bone) return &b;
        return nullptr;
    }
};

struct AnimTarget { const char* block; const char* anim; int src; };
const AnimTarget kAnimTargets[] = {
    { "colt45",   "colt45_reload",       0 }, { "colt45",   "colt45_crouchreload", 1 },
    { "silenced", "Silence_reload",      0 }, { "silenced", "CrouchReload",        1 },
    { "python",   "python_reload",       0 }, { "python",   "python_crouchreload", 1 },
    // shotgun_fire without the upward throw, on SA's unused poor-skill fire anim
    { "shotgun",  "shotgun_fire_poor",   2 },
};
constexpr int kAnimTargetCount = sizeof(kAnimTargets) / sizeof(kAnimTargets[0]);

struct AnimSwapState {
    bool have = false;
    AnimKeys orig;
    int logged = 0;             // 1 ours, 2 the game's, -1 refused, -2 faulted
};
AnimSwapState g_animSwap[kAnimTargetCount];
std::vector<AnimKeys> g_animEmb;
unsigned g_animSwapFrame = 0xFFFFFFFFu;

void* GameMalloc(unsigned n) { return reinterpret_cast<void*(__cdecl*)(unsigned)>(kFnGameMalloc)(n); }   // CMemoryMgr::Malloc
void  GameFree(void* p)      { reinterpret_cast<void(__cdecl*)(void*)>(kFnGameFree)(p); }   // CMemoryMgr::Free

int AnimKeyWidth(uint16_t flags) { return (flags & kSeqTrans) ? 8 : 5; }
unsigned AnimKeyBytes(uint16_t flags) {
    return static_cast<unsigned>(AnimKeyWidth(flags)) * ((flags & kSeqCompressed) ? 2u : 4u);
}

const float kAnimKeyScale[8] = { 4096, 4096, 4096, 4096, 60, 1024, 1024, 1024 };

void AnimKeyRead(const RawAnimSeq& s, int i, int16_t out[8]) {
    const int w = AnimKeyWidth(s.flags);
    if (s.flags & kSeqCompressed) {
        std::memcpy(out, static_cast<const int16_t*>(s.keys) + i * w, w * sizeof(int16_t));
        return;
    }
    const float* p = static_cast<const float*>(s.keys) + i * w;
    for (int j = 0; j < w; j++) out[j] = static_cast<int16_t>(std::lround(p[j] * kAnimKeyScale[j]));
}

void AnimKeyWrite(uint16_t flags, void* dst, int i, const int16_t in[8]) {
    const int w = AnimKeyWidth(flags);
    if (flags & kSeqCompressed) { std::memcpy(static_cast<int16_t*>(dst) + i * w, in, w * sizeof(int16_t)); return; }
    float* p = static_cast<float*>(dst) + i * w;
    for (int j = 0; j < w; j++) p[j] = in[j] / kAnimKeyScale[j];
}

void AnimEmbLoad() {
    if (!g_animEmb.empty()) return;
    for (const EmbAnim& a : kEmbAnims) {
        AnimKeys ks;
        for (int s = 0; s < a.seqs; s++) {
            const EmbAnimSeq& e = kEmbAnimSeqs[a.first + s];
            AnimBone b;
            b.bone = e.bone; b.trans = e.trans != 0; b.n = e.frames;
            const int w = b.trans ? 8 : 5;
            b.k.assign(kEmbAnimData + e.off, kEmbAnimData + e.off + e.frames * w);
            ks.bones.push_back(std::move(b));
        }
        g_animEmb.push_back(std::move(ks));
    }
}

AnimKeys AnimCapture(const RawAnimHier& h) {
    AnimKeys ks;
    const bool rel = h.total != 0.0f;
    for (int i = 0; i < h.count; i++) {
        const RawAnimSeq& s = h.seq[i];
        if (!(s.flags & kSeqBone)) continue;
        AnimBone b;
        b.bone = s.bone; b.trans = (s.flags & kSeqTrans) != 0; b.n = s.n;
        const int w = AnimKeyWidth(s.flags);
        b.k.resize(static_cast<size_t>(s.n) * w);
        int t = 0;
        for (int j = 0; j < s.n; j++) {
            int16_t* k = &b.k[static_cast<size_t>(j) * w];
            AnimKeyRead(s, j, k);
            if (rel) { t += k[4]; k[4] = static_cast<int16_t>(t); }
        }
        ks.bones.push_back(std::move(b));
    }
    return ks;
}

const AnimBone* AnimPlan(const RawAnimSeq& s, const AnimKeys& want) {
    if (!(s.flags & kSeqBone)) return nullptr;
    const AnimBone* b = want.Find(s.bone);
    if (!b || b->n <= 0 || b->trans != ((s.flags & kSeqTrans) != 0)) return nullptr;
    return b;
}

bool SameRot(const int16_t* a, const int16_t* b) {   // q and -q are the same turn
    bool same = true, neg = true;
    for (int j = 0; j < 4; j++) {
        if (std::abs(a[j] - b[j]) > 2) same = false;
        if (std::abs(a[j] + b[j]) > 2) neg = false;
    }
    return same || neg;
}

bool AnimHas(const RawAnimHier& h, const AnimKeys& want) {
    for (int i = 0; i < h.count; i++) {
        const RawAnimSeq& s = h.seq[i];
        const AnimBone* b = AnimPlan(s, want);
        if (!b) continue;
        if (s.n != b->n) return false;
        const int w = AnimKeyWidth(s.flags);
        int16_t k[8];
        AnimKeyRead(s, 0, k);
        if (!SameRot(k, &b->k[0])) return false;
        AnimKeyRead(s, s.n - 1, k);
        if (!SameRot(k, &b->k[static_cast<size_t>(b->n - 1) * w])) return false;
    }
    return true;
}

bool AnimInUse(const RawAnimHier* h) {
    auto* pool = CPools::ms_pPedPool;
    if (!pool || !pool->m_pObjects) return true;
    for (int i = 0; i < pool->m_nSize; i++) {
        if (pool->m_byteMap[i].bEmpty) continue;
        RpClump* c = pool->m_pObjects[i].m_pRwClump;
        if (!c) continue;
        for (CAnimBlendAssociation* a = RpAnimBlendClumpGetFirstAssociation(c); a; a = RpAnimBlendGetNextAssociation(a))
            if (reinterpret_cast<const void*>(a->m_pHierarchy) == h) return true;
    }
    return false;
}

bool AnimPut(RawAnimHier& h, const AnimKeys& want) {
    const int n = h.count;
    if (n <= 0 || n > kAnimMaxSeqs || !h.seq) return false;
    const AnimBone* plan[kAnimMaxSeqs];
    unsigned bytes = 0;
    for (int i = 0; i < n; i++) {
        const RawAnimSeq& s = h.seq[i];
        if (!(s.flags & kSeqShared)) return false;
        plan[i] = AnimPlan(s, want);
        bytes += static_cast<unsigned>(plan[i] ? plan[i]->n : s.n) * AnimKeyBytes(s.flags);
    }
    if (!bytes) return false;
    uint8_t* block = static_cast<uint8_t*>(GameMalloc(bytes));
    if (!block) return false;
    const bool rel = h.total != 0.0f;
    void* keys[kAnimMaxSeqs];
    uint16_t counts[kAnimMaxSeqs];
    float total = 0.0f;
    uint8_t* w = block;
    for (int i = 0; i < n; i++) {
        const RawAnimSeq& s = h.seq[i];
        const int width = AnimKeyWidth(s.flags);
        keys[i] = w;
        if (const AnimBone* b = plan[i]) {
            int16_t prev[8] = {};
            for (int j = 0; j < b->n; j++) {
                int16_t k[8];
                std::memcpy(k, &b->k[static_cast<size_t>(j) * width], width * sizeof(int16_t));
                const int16_t abs = k[4];
                if (rel) {
                    if (j > 0) {
                        long long dot = 0;
                        for (int q = 0; q < 4; q++) dot += static_cast<long long>(prev[q]) * k[q];
                        if (dot < 0) for (int q = 0; q < 4; q++) k[q] = static_cast<int16_t>(-k[q]);
                        k[4] = static_cast<int16_t>(abs - prev[4]);
                    }
                    std::memcpy(prev, k, sizeof(prev));
                    prev[4] = abs;
                }
                AnimKeyWrite(s.flags, w, j, k);
            }
            counts[i] = static_cast<uint16_t>(b->n);
            total = (std::max)(total, b->k[static_cast<size_t>(b->n - 1) * width + 4] / 60.0f);
        } else {
            std::memcpy(w, s.keys, static_cast<size_t>(s.n) * AnimKeyBytes(s.flags));
            counts[i] = s.n;
            if (rel) {
                int t = 0;
                int16_t k[8];
                for (int j = 0; j < s.n; j++) { AnimKeyRead(s, j, k); t += k[4]; }
                total = (std::max)(total, t / 60.0f);
            }
        }
        w += static_cast<size_t>(counts[i]) * AnimKeyBytes(s.flags);
    }
    void* old = h.seq[0].keys;                          // the block starts with the first sequence's keys
    for (int i = 0; i < n; i++) { h.seq[i].keys = keys[i]; h.seq[i].n = counts[i]; }
    if (rel) h.total = total;
    GameFree(old);
    return true;
}

RawAnimHier* AnimFind(const AnimTarget& t) {
    for (int b = 0; b < CAnimManager::ms_numAnimBlocks; b++) {
        CAnimBlock& blk = CAnimManager::ms_aAnimBlocks[b];
        if (_stricmp(blk.szName, t.block) != 0) continue;
        if (!blk.bLoaded) return nullptr;
        const uint32_t hash = CKeyGen::GetUppercaseKey(t.anim);
        for (int a = 0; a < blk.animationCount; a++) {
            auto* h = reinterpret_cast<RawAnimHier*>(&CAnimManager::ms_aAnimations[blk.startAnimation + a]);
            if (h->hash == hash) return h;
        }
        return nullptr;
    }
    return nullptr;
}

// The __try is in the caller: this one has C++ objects to unwind.
void CustomAnimsStep(int i, bool on) {
    const AnimTarget& t = kAnimTargets[i];
    AnimSwapState& st = g_animSwap[i];
    RawAnimHier* h = AnimFind(t);
    if (!h || h->count <= 0 || !h->seq) return;
    const AnimKeys& ours = g_animEmb[t.src];
    if (on) {
        if (AnimHas(*h, ours) || AnimInUse(h)) return;
        AnimKeys orig = AnimCapture(*h);
        if (!AnimPut(*h, ours)) {
            if (st.logged != -1) Log("custom anims: %s/%s is not laid out as expected, left as it is", t.block, t.anim);
            st.logged = -1;
            return;
        }
        st.orig = std::move(orig);
        st.have = true;
        if (st.logged != 1) Log("custom anims: %s/%s now plays the server's %s", t.block, t.anim, kEmbAnims[t.src].name);
        st.logged = 1;
    } else {
        if (!AnimHas(*h, ours) || AnimInUse(h)) return;
        if (AnimPut(*h, st.orig)) {
            if (st.logged != 2) Log("custom anims: %s/%s plays the game's own reload again", t.block, t.anim);
            st.logged = 2;
        }
    }
}

bool CustomAnimsStepSafe(int i, bool on) {
    __try { CustomAnimsStep(i, on); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void CustomAnimsTick() {
    const unsigned frame = GameFrame();
    if (frame == g_animSwapFrame) return;
    g_animSwapFrame = frame;
    const bool on = (g_policy & kPolicyCustomAnims) != 0;
    AnimEmbLoad();
    for (int i = 0; i < kAnimTargetCount; i++) {
        AnimSwapState& st = g_animSwap[i];
        if (!on && !st.have) continue;
        if (st.logged < 0) continue;
        if (!CustomAnimsStepSafe(i, on)) {
            Log("custom anims: %s/%s faulted, left as it is", kAnimTargets[i].block, kAnimTargets[i].anim);
            st.logged = -2;
        }
    }
}

bool CustomAnimsStillOurs(int i) {
    __try {
        RawAnimHier* h = AnimFind(kAnimTargets[i]);
        return h && h->count > 0 && h->seq && AnimHas(*h, g_animEmb[kAnimTargets[i].src]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void CustomAnimsShutdown() {
    for (int i = 0; i < kAnimTargetCount; i++) {
        AnimSwapState& st = g_animSwap[i];
        if (st.have && st.logged != -2) CustomAnimsStepSafe(i, false);
        if (st.have && st.logged != -2 && CustomAnimsStillOurs(i)) {
            Log("custom anims: %s/%s is still playing -- kept until it stops", kAnimTargets[i].block, kAnimTargets[i].anim);
            continue;
        }
        st.have = false;
        std::vector<AnimBone>().swap(st.orig.bones);
    }
}
