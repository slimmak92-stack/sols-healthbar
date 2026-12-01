constexpr int kBodyKickPeds = 64, kBodyKickBones = 5;
const int kBodyKickBoneIds[kBodyKickBones] = { 2, 22, 32, 24, 5 };   // spine, R / L upper arm, R hand, head
struct BodyKickBone { RtQuat before, wrote; bool on; };
struct BodyKick {
    CPed* ped; RpClump* clump; unsigned lastAt, shotAt;
    float x, v;                     // 1 = one shot's top
    float arms, torso, wrist;       // degrees at x = 1
    BodyKickBone b[kBodyKickBones];
};
BodyKick g_bodyKick[kBodyKickPeds];
unsigned g_bodyKickFrame = 0xFFFFFFFFu, g_bodyKickTickAt = 0;
int g_bodyKickLogged = 0;
constexpr float kBodyKickW   = 26.0f;   // rad/s, critically damped
constexpr float kBodyKickMax = 1.5f;

struct BodyKickCfg { float arms, torso, wrist; };
BodyKickCfg BodyKickCfgFor(int type) {
    // SA's pistol fire anims already flip the wrist, so pistols get little wrist and half the arms.
    switch (type) {
        case 22: return { 3.5f, 1.5f, 1.0f };    case 23: return { 2.5f, 1.0f, 0.8f };    // pistols
        case 24: return { 6.0f, 2.5f, 1.5f };                                             // Deagle
        case 25: return { 6.0f, 3.5f, 1.5f };    case 26: return { 7.0f, 3.0f, 2.0f };    // shotguns
        case 27: return { 5.0f, 3.0f, 1.0f };
        case 28: case 32: return { 2.5f, 0.8f, 1.0f };                                    // Uzi, TEC-9
        case 29: return { 2.2f, 0.9f, 0.8f };                                             // MP5
        case 30: return { 3.2f, 1.4f, 0.8f };    case 31: return { 2.8f, 1.2f, 0.6f };    // AK, M4
        case 33: return { 6.0f, 3.0f, 1.0f };    case 34: return { 6.5f, 3.5f, 1.0f };    // rifle, sniper
        case 38: return { 0.8f, 0.8f, 0.0f };                                             // minigun
    }
    return { 0.0f, 0.0f, 0.0f };
}

BodyKick* BodyKickSlot(CPed* ped, bool make) {
    BodyKick* freeSlot = nullptr;
    for (BodyKick& k : g_bodyKick) {
        if (k.ped == ped) return &k;
        if (!k.ped && !freeSlot) freeSlot = &k;
    }
    if (!make || !freeSlot) return nullptr;
    std::memset(freeSlot, 0, sizeof(*freeSlot));
    freeSlot->ped = ped;
    return freeSlot;
}

void BodyKickShot(void* parent, int weaponType) {
    if (!AimOn()) return;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    if (now - g_bodyKickTickAt > 500u) return;
    CPed* ped = PedIfValid(parent);
    if (!ped || ped->bInVehicle || ped->m_fHealth <= 0.0f || !ped->m_pRwClump) return;
    const BodyKickCfg c = BodyKickCfgFor(KickType(ped, weaponType));
    if (c.arms <= 0.0f && c.torso <= 0.0f) return;
    BodyKick* k = BodyKickSlot(ped, true);
    if (!k) return;
    if (k->clump != ped->m_pRwClump) {
        std::memset(k->b, 0, sizeof(k->b));
        k->clump = ped->m_pRwClump;
        k->x = k->v = 0.0f;
    }
    if (k->x == 0.0f && k->v == 0.0f) k->lastAt = g_bodyKickTickAt;
    k->arms = c.arms; k->torso = c.torso; k->wrist = c.wrist;
    k->v += kBodyKickW * 2.71828f;               // x(t) = v t e^-wt tops at v / (w e) = 1
    k->shotAt = now ? now : 1u;
    if (g_bodyKickLogged < 8) {
        g_bodyKickLogged++;
        Log("body kick: weapon %d shot by ped %p%s", weaponType, (void*)ped,
            ped == reinterpret_cast<CPed*>(LocalPed()) ? " (local)" : "");
    }
}

struct V3Kick { float x, y, z; };

RtQuat QuatAxisAngle(V3Kick a, float rad) {
    const float s = std::sin(rad * 0.5f);
    RtQuat q;
    q.imag.x = a.x * s; q.imag.y = a.y * s; q.imag.z = a.z * s;
    q.real = std::cos(rad * 0.5f);
    return q;
}

void BodyKickUndo(BodyKickBone& s, RpHAnimBlendInterpFrame* f) {
    if (s.on && f && std::memcmp(&f->orientation, &s.wrote, sizeof(RtQuat)) == 0) f->orientation = s.before;
    s.on = false;
}

void BodyKickApply(BodyKick& k, bool show) {
    RpHAnimHierarchy* h = GetAnimHierarchyFromSkinClump(k.clump);
    CAnimBlendClumpData* bd = RpClumpGetAnimBlendClumpData(k.clump);
    if (!h || !bd || !bd->m_pFrames || !h->pMatrixArray || !h->pNodeInfo || h->numNodes <= 0 || h->numNodes > 64
        || bd->m_nNumFrames != h->numNodes) { k.ped = nullptr; return; }
    int parent[64], idx[kBodyKickBones];
    const int n = h->numNodes;
    {
        int stack[64], top = 0, cur = -1;
        for (int i = 0; i < n; i++) {
            const int fl = h->pNodeInfo[i].flags;
            if ((fl & rpHANIMPUSHPARENTMATRIX) && top < 64) stack[top++] = cur;
            parent[i] = cur;
            if (fl & rpHANIMPOPPARENTMATRIX) cur = top > 0 ? stack[--top] : -1;
            else cur = i;
        }
    }
    for (int j = 0; j < kBodyKickBones; j++) {
        idx[j] = -1;
        for (int i = 0; i < n; i++) if (h->pNodeInfo[i].nodeID == kBodyKickBoneIds[j]) { idx[j] = i; break; }
    }
    auto frameOf = [&](int j) -> RpHAnimBlendInterpFrame* {
        return idx[j] >= 0 ? reinterpret_cast<RpHAnimBlendInterpFrame*>(bd->m_pFrames[idx[j]].m_pIFrame) : nullptr;
    };
    for (int j = 0; j < kBodyKickBones; j++) BodyKickUndo(k.b[j], frameOf(j));
    if (!show || idx[1] < 0 || idx[2] < 0) return;
    const RwMatrix* M = h->pMatrixArray;
    const RwV3d& r = M[idx[1]].pos;
    const RwV3d& l = M[idx[2]].pos;
    V3Kick axis{ r.x - l.x, r.y - l.y, r.z - l.z };
    const float len = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    if (!std::isfinite(len) || len < 0.05f || len > 2.0f) return;
    axis = { axis.x / len, axis.y / len, axis.z / len };
    const float deg[kBodyKickBones] = { k.torso * k.x, k.arms * k.x, k.arms * k.x, k.wrist * k.x, -0.6f * k.torso * k.x };
    for (int j = 0; j < kBodyKickBones; j++) {
        RpHAnimBlendInterpFrame* f = frameOf(j);
        if (!f || parent[idx[j]] < 0 || std::fabs(deg[j]) < 0.01f) continue;
        const RwMatrix& P = M[parent[idx[j]]];
        V3Kick al{ axis.x * P.right.x + axis.y * P.right.y + axis.z * P.right.z,
                   axis.x * P.up.x    + axis.y * P.up.y    + axis.z * P.up.z,
                   axis.x * P.at.x    + axis.y * P.at.y    + axis.z * P.at.z };
        const float ll = std::sqrt(al.x * al.x + al.y * al.y + al.z * al.z);
        if (!std::isfinite(ll) || ll < 1e-4f) continue;
        al = { al.x / ll, al.y / ll, al.z / ll };
        const RtQuat d = QuatAxisAngle(al, deg[j] * 0.0174533f), q = f->orientation;
        RtQuat o;
        o.real   = d.real * q.real   - d.imag.x * q.imag.x - d.imag.y * q.imag.y - d.imag.z * q.imag.z;
        o.imag.x = d.real * q.imag.x + d.imag.x * q.real   + d.imag.y * q.imag.z - d.imag.z * q.imag.y;
        o.imag.y = d.real * q.imag.y - d.imag.x * q.imag.z + d.imag.y * q.real   + d.imag.z * q.imag.x;
        o.imag.z = d.real * q.imag.z + d.imag.x * q.imag.y - d.imag.y * q.imag.x + d.imag.z * q.real;
        if (!std::isfinite(o.real) || !std::isfinite(o.imag.x) || !std::isfinite(o.imag.y) || !std::isfinite(o.imag.z)) continue;
        BodyKickBone& s = k.b[j];
        s.before = q;
        f->orientation = o;
        s.wrote = o;
        s.on = true;
    }
}

void BodyKickTick() {
    const unsigned frame = GameFrame();
    if (frame == g_bodyKickFrame) return;
    g_bodyKickFrame = frame;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    g_bodyKickTickAt = now;
    const bool on = AimOn();
    for (BodyKick& k : g_bodyKick) {
        if (!k.ped) continue;
        CPed* p = PedIfValid(k.ped);
        if (!p || p->m_pRwClump != k.clump) { k.ped = nullptr; continue; }
        float dt = static_cast<float>(now - k.lastAt) / 1000.0f;
        k.lastAt = now;
        if (dt > 0.1f) dt = 0.1f;
        while (dt > 0.0f) {
            const float st = dt > 0.004f ? 0.004f : dt;
            dt -= st;
            k.v += (-2.0f * kBodyKickW * k.v - kBodyKickW * kBodyKickW * k.x) * st;
            k.x += k.v * st;
        }
        if (k.x > kBodyKickMax) { k.x = kBodyKickMax; if (k.v > 0.0f) k.v = 0.0f; }
        const bool settled = std::fabs(k.x) < 0.002f && std::fabs(k.v) < 0.05f;
        const bool show = on && !settled && !p->bInVehicle && p->m_fHealth > 0.0f;
        __try { BodyKickApply(k, show); } __except (EXCEPTION_EXECUTE_HANDLER) { k.ped = nullptr; continue; }
        if (settled) {
            bool any = false;
            for (const BodyKickBone& s : k.b) any = any || s.on;
            if (!any) k.ped = nullptr;
        }
    }
}

void BodyKickShutdown() {
    for (BodyKick& k : g_bodyKick) {
        if (k.ped && PedIfValid(k.ped) && k.ped->m_pRwClump == k.clump) {
            __try { BodyKickApply(k, false); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        k.ped = nullptr;
    }
}

constexpr int kHandBones = 9, kHandIkPeds = 256;
const int kHandBoneIds[kHandBones] = { 4, 31, 32, 33, 34, 21, 22, 23, 24 };   // neck; L clav, up, fore, hand; R clav, up, fore, hand
constexpr float kHandIkMaxDist = 70.0f;
struct HV { float x, y, z; };
struct HandIkBone { RtQuat before, wrote; bool on; };
struct HandIkState { RpClump* clump; CAnimBlendClumpData* bd; RpHAnimHierarchy* h; int frames; int idx[kHandBones]; bool ok; HandIkBone b[3]; HV capAt; unsigned capFrame; };
HandIkState g_handIk[kHandIkPeds];
constexpr float kHandSwapSpeed = 2.0f;   // m/s
unsigned g_handIkFrame = 0xFFFFFFFFu, g_handIkLogged = 0;

inline HV HAdd(HV a, HV b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline HV HSub(HV a, HV b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline HV HMul(HV a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float HDot(HV a, HV b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline HV HCross(HV a, HV b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float HLen(HV a) { return std::sqrt(HDot(a, a)); }
inline HV HUnit(HV a) { const float l = HLen(a); return l > 1e-6f ? HMul(a, 1.0f / l) : HV{ 1.0f, 0.0f, 0.0f }; }
RtQuat QMul(const RtQuat& a, const RtQuat& b) {
    RtQuat o;
    o.real   = a.real * b.real   - a.imag.x * b.imag.x - a.imag.y * b.imag.y - a.imag.z * b.imag.z;
    o.imag.x = a.real * b.imag.x + a.imag.x * b.real   + a.imag.y * b.imag.z - a.imag.z * b.imag.y;
    o.imag.y = a.real * b.imag.y - a.imag.x * b.imag.z + a.imag.y * b.real   + a.imag.z * b.imag.x;
    o.imag.z = a.real * b.imag.z + a.imag.x * b.imag.y - a.imag.y * b.imag.x + a.imag.z * b.real;
    return o;
}
RtQuat QConj(RtQuat q) { q.imag.x = -q.imag.x; q.imag.y = -q.imag.y; q.imag.z = -q.imag.z; return q; }
HV HRot(const RtQuat& q, HV v) {
    RtQuat p; p.imag.x = v.x; p.imag.y = v.y; p.imag.z = v.z; p.real = 0.0f;
    const RtQuat r = QMul(QMul(q, p), QConj(q));
    return { r.imag.x, r.imag.y, r.imag.z };
}
RtQuat QFromTo(HV a, HV b) {
    const HV c = HCross(a, b);
    RtQuat q; q.imag.x = c.x; q.imag.y = c.y; q.imag.z = c.z; q.real = 1.0f + HDot(a, b);
    const float l = std::sqrt(q.imag.x * q.imag.x + q.imag.y * q.imag.y + q.imag.z * q.imag.z + q.real * q.real);
    if (l < 1e-5f) { q.imag.x = q.imag.y = q.imag.z = 0.0f; q.real = 1.0f; return q; }
    q.imag.x /= l; q.imag.y /= l; q.imag.z /= l; q.real /= l;
    return q;
}

void HandIkUndo(HandIkState& st, CAnimBlendClumpData* bd) {
    for (int i = 0; i < 3; i++) {
        HandIkBone& s = st.b[i];
        if (!s.on) continue;
        s.on = false;
        const int at = st.idx[2 + i];
        if (bd != st.bd || !bd->m_pFrames || at < 0 || at >= bd->m_nNumFrames) continue;
        RpHAnimBlendInterpFrame* f = reinterpret_cast<RpHAnimBlendInterpFrame*>(bd->m_pFrames[at].m_pIFrame);
        if (f && std::memcmp(&f->orientation, &s.wrote, sizeof(RtQuat)) == 0) f->orientation = s.before;
    }
}

void HandIkOne(int slot, CPed* ped, const CVector& cam) {
    HandIkState& st = g_handIk[slot];
    RpClump* clump = ped->m_pRwClump;
    if (!clump) { st.clump = nullptr; return; }
    RpHAnimHierarchy* h = GetAnimHierarchyFromSkinClump(clump);
    CAnimBlendClumpData* bd = RpClumpGetAnimBlendClumpData(clump);
    if (!h || !bd || !bd->m_pFrames || !h->pNodeInfo || h->numNodes <= 0 || h->numNodes > 64 || bd->m_nNumFrames != h->numNodes) { st.clump = nullptr; return; }
    if (st.clump != clump || st.bd != bd || st.h != h || st.frames != bd->m_nNumFrames) {
        std::memset(&st, 0, sizeof(st));
        st.clump = clump;
        st.bd = bd;
        st.h = h;
        st.frames = bd->m_nNumFrames;
        st.ok = true;
        for (int j = 0; j < kHandBones; j++) {
            st.idx[j] = -1;
            for (int i = 0; i < h->numNodes; i++) if (h->pNodeInfo[i].nodeID == kHandBoneIds[j]) { st.idx[j] = i; break; }
            if (st.idx[j] < 0) st.ok = false;
        }
    }
    if (!st.ok) return;
    HandIkUndo(st, bd);
    if (!ped->m_pWeaponObject || ped->bInVehicle) return;
    const CVector& pp = ped->GetPosition();
    const float cx = pp.x - cam.x, cy = pp.y - cam.y, cz = pp.z - cam.z;
    if (cx * cx + cy * cy + cz * cz > kHandIkMaxDist * kHandIkMaxDist) return;

    RpHAnimBlendInterpFrame* f[kHandBones];
    for (int j = 0; j < kHandBones; j++) {
        f[j] = reinterpret_cast<RpHAnimBlendInterpFrame*>(bd->m_pFrames[st.idx[j]].m_pIFrame);
        if (!f[j]) return;
    }
    auto T = [&f](int i) { const RwV3d& t = f[i]->translation; return HV{ t.x, t.y, t.z }; };
    HV swapRel{ 0.0f, 0.0f, 0.0f }, swapBody{ 0.0f, 0.0f, 0.0f };
    float swapW = 0.0f, swapMix = 1.0f;
    if (const GunAnim* ga = GunAnimFor(ped, false)) {
        if (ga->clump == reinterpret_cast<RpClump*>(ped->m_pWeaponObject) && ga->mag.wristW > 0.0f) {
            swapRel = HV{ ga->mag.wrist[0], ga->mag.wrist[1], ga->mag.wrist[2] };
            swapBody = HV{ ga->mag.body[0], ga->mag.body[1], ga->mag.body[2] };
            swapMix = ga->mag.mix;
            swapW = ga->mag.wristW;
        }
    }
    const bool capped = st.capFrame + 1u == GameFrame();
    bool hands = false;
    if (swapW <= 0.0f && (g_fxFlags & kFxHands)) {
        hands = !(std::fabs(HLen(T(2)) - 0.1668f) < 0.004f && std::fabs(HLen(T(3)) - 0.2950f) < 0.004f && std::fabs(HLen(T(4)) - 0.2811f) < 0.004f
            && std::fabs(HLen(T(6)) - 0.1668f) < 0.004f && std::fabs(HLen(T(7)) - 0.2950f) < 0.004f && std::fabs(HLen(T(8)) - 0.2811f) < 0.004f
            && std::fabs(T(1).z - 0.0318f) < 0.004f && std::fabs(T(5).z + 0.0318f) < 0.004f);
    }
    if (swapW <= 0.0f && !hands && !capped) return;

    const RtQuat qn = f[0]->orientation;
    HV  sL = HRot(qn, HV{ 0.0f, 0.0001f, 0.0318f }), pC = HRot(qn, T(1));
    const RtQuat qC = QMul(qn, f[1]->orientation);
    const HV S = HAdd(pC, HRot(qC, T(2)));         sL = HAdd(sL, HRot(qC, HV{ 0.1668f, 0.0f, 0.0f }));
    const RtQuat qU = QMul(qC, f[2]->orientation);
    const HV E = HAdd(S, HRot(qU, T(3)));          sL = HAdd(sL, HRot(qU, HV{ 0.2950f, 0.0f, 0.0f }));
    const RtQuat qF = QMul(qU, f[3]->orientation);
    const HV H = HAdd(E, HRot(qF, T(4)));          sL = HAdd(sL, HRot(qF, HV{ 0.2811f, 0.0f, 0.0f }));
    const RtQuat qH = QMul(qF, f[4]->orientation);

    HV  sR = HRot(qn, HV{ 0.0f, 0.0001f, -0.0318f }), pR = HRot(qn, T(5));
    RtQuat q = QMul(qn, f[5]->orientation);
    pR = HAdd(pR, HRot(q, T(6)));                  sR = HAdd(sR, HRot(q, HV{ 0.1668f, 0.0f, 0.0f }));
    q = QMul(q, f[6]->orientation);
    pR = HAdd(pR, HRot(q, T(7)));                  sR = HAdd(sR, HRot(q, HV{ 0.2950f, 0.0f, 0.0f }));
    q = QMul(q, f[7]->orientation);
    pR = HAdd(pR, HRot(q, T(8)));                  sR = HAdd(sR, HRot(q, HV{ 0.2811f, 0.0f, 0.0f }));
    const RtQuat qR = QMul(q, f[8]->orientation);

    HV target = H;
    if (swapW > 0.0f) {
        const HV onBody = HAdd(pC, HRot(qC, swapBody)), onGun = HAdd(pR, HRot(qR, swapRel));
        target = HAdd(onBody, HMul(HSub(onGun, onBody), swapMix));
        target = HAdd(H, HMul(HSub(target, H), swapW));
#ifdef SPIKE_TEST_IKPROBE
        target = pR;
#endif
    } else if (hands) {
        const HV rel = HRot(QConj(qR), HSub(sL, sR));
        if (rel.x < 0.05f || rel.x > 0.75f || std::fabs(rel.y) > 0.25f || std::fabs(rel.z) > 0.25f) {
            if (!capped) return;
        } else target = HAdd(pR, HRot(qR, rel));
    }
    if (swapW > 0.0f || capped) {
        const float step = kHandSwapSpeed * CTimer::ms_fTimeStep * 0.02f;
        bool back = false;
#ifdef SPIKE_TEST_MAGS
        const unsigned lastFrame = st.capFrame;
        float lagL = 0.0f;
#endif
        if (capped) {
            const HV d = HSub(target, st.capAt);
            const float L = HLen(d);
#ifdef SPIKE_TEST_MAGS
            lagL = L;
#endif
            if (L > step) target = HAdd(st.capAt, HMul(d, step / L));
            else back = swapW <= 0.0f;
        }
#ifdef SPIKE_TEST_MAGS
        if (ped == reinterpret_cast<CPed*>(LocalPed()))
            Log("handdiag: frame %u last %u capped %d swapW %.2f step %.1f cm want %.1f cm reach %.1f cm", GameFrame(), lastFrame, capped ? 1 : 0, swapW,
                step * 100.0f, lagL * 100.0f, (HLen(HSub(target, S)) - (HLen(T(3)) + HLen(T(4)))) * 100.0f);
#endif
        if (!back) { st.capAt = target; st.capFrame = GameFrame(); }
    }
    if (HLen(HSub(target, H)) < 0.004f) return;

    const float l1 = HLen(T(3)), l2 = HLen(T(4));
    const HV v = HSub(target, S);
    float D = HLen(v);
    if (D < 1e-3f || l1 < 1e-3f || l2 < 1e-3f) return;
    if (D > l1 + l2 - 0.001f) D = l1 + l2 - 0.001f;
    const HV u = HUnit(v);
    const HV es = HSub(E, S);
    const HV pole = HUnit(HSub(es, HMul(u, HDot(es, u))));
    const float a = (l1 * l1 - l2 * l2 + D * D) / (2.0f * D), b2 = l1 * l1 - a * a;
    const HV E2 = HAdd(HAdd(S, HMul(u, a)), HMul(pole, b2 > 0.0f ? std::sqrt(b2) : 0.0f));
    const HV wrist = HAdd(S, HMul(u, D));
#ifdef SPIKE_TEST_MAGS
    if (swapW > 0.0f && ped == reinterpret_cast<CPed*>(LocalPed())) {
        const HV ic = HRot(QConj(qC), HSub(wrist, pC)), tc = HRot(QConj(qC), HSub(target, pC)), hc = HRot(QConj(qC), HSub(H, pC));
        Log("handdiag: solved-in-clav %.3f %.3f %.3f target-in-clav %.3f %.3f %.3f anim-in-clav %.3f %.3f %.3f", ic.x, ic.y, ic.z, tc.x, tc.y, tc.z, hc.x, hc.y, hc.z);
    }
#endif
    const RtQuat r1 = QFromTo(HRot(qU, HUnit(T(3))), HUnit(HSub(E2, S)));
    const RtQuat qU2 = QMul(r1, qU), qF1 = QMul(r1, qF);
    const RtQuat r2 = QFromTo(HRot(qF1, HUnit(T(4))), HUnit(HSub(wrist, E2)));
    const RtQuat qF2 = QMul(r2, qF1);
    const RtQuat out[3] = { QMul(QConj(qC), qU2), QMul(QConj(qU2), qF2), QMul(QConj(qF2), qH) };
    for (const RtQuat& o : out)
        if (!std::isfinite(o.real) || !std::isfinite(o.imag.x) || !std::isfinite(o.imag.y) || !std::isfinite(o.imag.z)) return;
    for (int i = 0; i < 3; i++) {
        HandIkBone& s = st.b[i];
        s.before = f[2 + i]->orientation;
        f[2 + i]->orientation = out[i];
        s.wrote = out[i];
        s.on = true;
    }
    if (g_handIkLogged < 8) {
        g_handIkLogged++;
        Log("hands: ped %p, arm %.3f + %.3f: left wrist moved %.1f cm onto the gun", (void*)ped, l1, l2, HLen(HSub(target, H)) * 100.0f);
    }
}

void HandIkTick() {
    if (!(g_fxFlags & (kFxHands | kFxMagSwap))) return;
    const unsigned frame = GameFrame();
    if (frame == g_handIkFrame) return;
    g_handIkFrame = frame;
    auto* pool = CPools::ms_pPedPool;
    if (!pool || !pool->m_pObjects) return;
    const CVector cam = TheCamera.GetPosition();
    const int n = pool->m_nSize < kHandIkPeds ? pool->m_nSize : kHandIkPeds;
    for (int i = 0; i < n; i++) {
        if (pool->m_byteMap[i].bEmpty) continue;
        __try { HandIkOne(i, &pool->m_pObjects[i], cam); } __except (EXCEPTION_EXECUTE_HANDLER) { g_handIk[i].clump = nullptr; }
    }
}

void HandIkShutdown() {
    auto* pool = CPools::ms_pPedPool;
    if (pool && pool->m_pObjects) {
        const int n = pool->m_nSize < kHandIkPeds ? pool->m_nSize : kHandIkPeds;
        for (int i = 0; i < n; i++) {
            if (pool->m_byteMap[i].bEmpty || !g_handIk[i].clump || pool->m_pObjects[i].m_pRwClump != g_handIk[i].clump) continue;
            __try {
                if (CAnimBlendClumpData* bd = RpClumpGetAnimBlendClumpData(g_handIk[i].clump)) HandIkUndo(g_handIk[i], bd);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    std::memset(g_handIk, 0, sizeof(g_handIk));
}
