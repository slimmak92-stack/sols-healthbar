/*
Moving gun parts, frames under "body" in a custom gun's DFF:

    slide_NN, bolt_NN   NN mm back along -X on each shot (a slide stays back on empty)
    pump_NN             racked NN mm back and home after the shot
    break_NN            a break-open's barrels drop NN degrees about Y over a reload
    mag_PP_RR           pulled PP mm in a magazine change, grab point RR mm out
    magnew              hidden copy of mag, the magazine going in
    mag                 drops out and slides back in during a reload
    body                kicks the whole gun back and up
*/
constexpr int kGunPartsMax = 6, kGunAnimMax = 48;
constexpr float kSlideTravelScale = 2.0f, kPumpTravelScale = 1.5f;   // real travel barely shows at game speed
enum GunPartKind { kPartBody, kPartSlide, kPartMag, kPartPump, kPartMagNew, kPartBreak };
struct GunPart { RwFrame* f; RwMatrix rest; int kind; float travel, reach; bool moved, locksEmpty; };
struct MagSwap { float p; bool gripped, falling, animSeen; RwMatrix grip, fallW; RwV3d fallDir; unsigned fallAt, at; float wrist[3], body[3], mix, wristW; };
struct GunAnim { CPed* ped; RpClump* clump; RwFrame* root; int model; unsigned shotAt, reloadAt, seenFrame; int n; GunPart part[kGunPartsMax]; MagSwap mag; float brk; };
GunAnim g_gunAnim[kGunAnimMax];
unsigned g_gunAnimFrame = 0xFFFFFFFFu, g_gunAnimTickAt = 0;

struct GunPartScan { GunAnim* a; };
RwFrame* GunPartFindCB(RwFrame* f, void* data) {
    GunAnim* a = static_cast<GunPartScan*>(data)->a;
    const char* name = GetFrameNodeName(f);
    if (name && a->n < kGunPartsMax) {
        int kind = -1;
        float travel = 0.0f, reach = 0.0f;
        if (!_strnicmp(name, "body", 4) && !name[4]) kind = kPartBody;
        else if (!_strnicmp(name, "slide", 5) || !_strnicmp(name, "bolt", 4)) {
            kind = kPartSlide;
            const char* u = std::strchr(name, '_');
            const int mm = u ? std::atoi(u + 1) : 0;
            travel = (mm > 0 && mm < 200 ? mm : (name[0] == 'b' || name[0] == 'B' ? 35 : 20)) / 1000.0f * kSlideTravelScale;
        } else if (!_strnicmp(name, "pump", 4)) {
            kind = kPartPump;
            const char* u = std::strchr(name, '_');
            const int mm = u ? std::atoi(u + 1) : 0;
            travel = (mm > 0 && mm < 200 ? mm : 70) / 1000.0f * kPumpTravelScale;
        } else if (!_strnicmp(name, "break", 5)) {
            kind = kPartBreak;
            const char* u = std::strchr(name, '_');
            const int deg = u ? std::atoi(u + 1) : 0;
            travel = (deg > 0 && deg < 80 ? deg : 35) * 3.14159265f / 180.0f;
        } else if (!_strnicmp(name, "magnew", 6)) kind = kPartMagNew;
        else if (!_strnicmp(name, "mag", 3)) {
            kind = kPartMag;
            const char* u = std::strchr(name, '_');
            const char* u2 = u ? std::strchr(u + 1, '_') : nullptr;
            const int pull = u ? std::atoi(u + 1) : 0, end = u2 ? std::atoi(u2 + 1) : 0;
            travel = (pull > 0 && pull < 400 ? pull : 70) / 1000.0f;
            reach  = (end > 0 && end < 400 ? end : 60) / 1000.0f;
        }
        if (kind >= 0) {
            GunPart& gp = a->part[a->n++];
            gp.f = f; gp.rest = *RwFrameGetMatrix(f); gp.kind = kind; gp.travel = travel; gp.reach = reach; gp.moved = false;
            gp.locksEmpty = kind == kPartSlide && (name[0] == 's' || name[0] == 'S');
        }
    }
    RwFrameForAllChildren(f, GunPartFindCB, data);
    return f;
}

GunAnim* GunAnimFor(CPed* ped, bool make) {
    GunAnim* freeSlot = nullptr;
    for (GunAnim& a : g_gunAnim) {
        if (a.ped == ped) return &a;
        if (!a.ped && !freeSlot) freeSlot = &a;
    }
    if (!make || !freeSlot) return nullptr;
    *freeSlot = GunAnim{};
    freeSlot->ped = ped;
    return freeSlot;
}

void GunPartSet(GunPart& gp, float dx, float dz, float pitch, bool hide) {
    const RwMatrix& r = gp.rest;
    RwMatrix m = r;
    auto L = [&r](float x, float y, float z) {
        return RwV3d{ x * r.right.x + y * r.up.x + z * r.at.x, x * r.right.y + y * r.up.y + z * r.at.y, x * r.right.z + y * r.up.z + z * r.at.z };
    };
    if (hide) {
        m.right = RwV3d{ 0.0f, 0.0f, 0.0f }; m.up = m.right; m.at = m.right;
    } else if (pitch != 0.0f) {
        const float c = std::cos(pitch), sn = std::sin(pitch);
        m.right = L(c, 0.0f, sn);
        m.at    = L(-sn, 0.0f, c);
    }
    const RwV3d off = L(dx, 0.0f, dz);
    m.pos = RwV3d{ r.pos.x + off.x, r.pos.y + off.y, r.pos.z + off.z };
    *RwFrameGetMatrix(gp.f) = m;
    RwMatrixUpdate(RwFrameGetMatrix(gp.f));
    RwFrameUpdateObjects(gp.f);
    gp.moved = dx != 0.0f || dz != 0.0f || pitch != 0.0f || hide;
}

void GunPartRest(GunPart& gp) {
    if (!gp.moved) return;
    *RwFrameGetMatrix(gp.f) = gp.rest;
    RwMatrixUpdate(RwFrameGetMatrix(gp.f));
    RwFrameUpdateObjects(gp.f);
    gp.moved = false;
}

float Smooth01(float t) { t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); return t * t * (3.0f - 2.0f * t); }

void GunPartSetM(GunPart& gp, const RwMatrix& m) {
    *RwFrameGetMatrix(gp.f) = m;
    RwMatrixUpdate(RwFrameGetMatrix(gp.f));
    RwFrameUpdateObjects(gp.f);
    gp.moved = true;
}

constexpr float kMagDropP = 0.06f, kMagPouchP = 0.38f, kMagUnderP = 0.66f, kMagSeatP = 0.78f;
constexpr float kMagTurnP = 0.10f;
constexpr float kMagMaxRate = 2.5f;
constexpr float kMagFallG = 9.81f, kMagFallSecs = 0.62f, kMagFallSpin = 6.0f, kMagFallPush = 0.7f;
constexpr int kBonePelvis = 1, kBoneLClavicle = 31, kBoneRHand = 24, kBoneLHand = 34;

inline RwV3d MgAdd(RwV3d a, RwV3d b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline RwV3d MgMul(RwV3d a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float MgDot(RwV3d a, RwV3d b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline RwV3d MgLerp(RwV3d a, RwV3d b, float k) { return MgAdd(MgMul(a, 1.0f - k), MgMul(b, k)); }
inline RwV3d MgDir(const RwMatrix& m, RwV3d v) { return MgAdd(MgAdd(MgMul(m.right, v.x), MgMul(m.up, v.y)), MgMul(m.at, v.z)); }
inline RwV3d MgPoint(const RwMatrix& m, RwV3d v) { return MgAdd(MgDir(m, v), m.pos); }
inline RwV3d MgUndoDir(const RwMatrix& m, RwV3d v) { return { MgDot(v, m.right), MgDot(v, m.up), MgDot(v, m.at) }; }
inline RwV3d MgUndoPoint(const RwMatrix& m, RwV3d v) { return MgUndoDir(m, MgAdd(v, MgMul(m.pos, -1.0f))); }
RwMatrix MgCompose(const RwMatrix& a, const RwMatrix& b) {
    RwMatrix o = b;
    o.right = MgDir(a, b.right); o.up = MgDir(a, b.up); o.at = MgDir(a, b.at); o.pos = MgPoint(a, b.pos);
    return o;
}
RwMatrix MgRelative(const RwMatrix& a, const RwMatrix& w) {
    RwMatrix o = w;
    o.right = MgUndoDir(a, w.right); o.up = MgUndoDir(a, w.up); o.at = MgUndoDir(a, w.at); o.pos = MgUndoPoint(a, w.pos);
    return o;
}
RwV3d MgUnit(RwV3d a) { const float l = std::sqrt(MgDot(a, a)); return l > 1e-6f ? MgMul(a, 1.0f / l) : RwV3d{ 1.0f, 0.0f, 0.0f }; }
RwMatrix MgBlend(const RwMatrix& a, const RwMatrix& b, float k) {
    RwMatrix o = b;
    o.pos = MgLerp(a.pos, b.pos, k);
    o.right = MgUnit(MgLerp(a.right, b.right, k));
    const RwV3d up = MgLerp(a.up, b.up, k);
    o.up = MgUnit(MgAdd(up, MgMul(o.right, -MgDot(up, o.right))));
    o.at = { o.right.y * o.up.z - o.right.z * o.up.y, o.right.z * o.up.x - o.right.x * o.up.z, o.right.x * o.up.y - o.right.y * o.up.x };
    return o;
}

const RwMatrix* PedBoneMatrix(CPed* ped, int boneId) {
    RpHAnimHierarchy* h = ped->m_pRwClump ? GetAnimHierarchyFromSkinClump(ped->m_pRwClump) : nullptr;
    if (!h || !h->pNodeInfo || !h->pMatrixArray || h->numNodes <= 0 || h->numNodes > 64) return nullptr;
    for (int i = 0; i < h->numNodes; i++) if (h->pNodeInfo[i].nodeID == boneId) return &h->pMatrixArray[i];
    return nullptr;
}

float ReloadAnimFrac(CPed* ped) {
    if (!ped->m_pRwClump) return -1.0f;
    for (unsigned id : { kAnimIdReload, kAnimIdCrouchReload }) {
        CAnimBlendAssociation* r = RpAnimBlendClumpGetAssociation(ped->m_pRwClump, id);
        if (r && r->m_pHierarchy && r->m_pHierarchy->m_fTotalTime > 0.0f) {
            const float f = r->m_fCurrentTime / r->m_pHierarchy->m_fTotalTime;
            return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
        }
    }
    return -1.0f;
}

GunPart* GunPartOf(GunAnim& a, int kind) {
    for (int i = 0; i < a.n; i++) if (a.part[i].kind == kind) return &a.part[i];
    return nullptr;
}

float MagSwapPhase(GunAnim& a, int weaponType, bool reloading, unsigned now) {
    if (!(g_fxFlags & kFxMagSwap) || !GunPartOf(a, kPartMag) || !GunPartOf(a, kPartMagNew)) return -1.0f;
    float p = ReloadAnimFrac(a.ped);
    if (p < 0.0f && !reloading) { a.mag = MagSwap{}; return -1.0f; }
    const CWeaponInfo* wi = WeaponInfoForPed(a.ped, weaponType);
    if (wi && wi->m_nFlags.bTwinPistol) { a.mag = MagSwap{}; return -1.0f; }
#ifdef SPIKE_TEST_MAGS
    const float rawAnim = p;
#endif
    // Once the anim has shown up, a frame without it holds the change; the clock ran ahead of the hand.
    if (p >= 0.0f) a.mag.animSeen = true;
    else if (!a.mag.animSeen) { p = static_cast<float>(now - a.reloadAt) / 1000.0f; if (p > 1.0f) p = 1.0f; }
    else p = a.mag.p;
    if (a.mag.at && p > a.mag.p) {
        const float cap = a.mag.p + kMagMaxRate * static_cast<float>(now - a.mag.at) * 0.001f;
        if (p > cap) p = cap;
    }
    a.mag.at = now ? now : 1u;
#ifdef SPIKE_TEST_MAGS
    if (a.ped == reinterpret_cast<CPed*>(LocalPed()))
        Log("magdiag: t %u p %.3f anim %.3f clock %.3f rel %d", now - a.reloadAt, a.mag.p, rawAnim, static_cast<float>(now - a.reloadAt) / 1000.0f, reloading ? 1 : 0);
#endif
    if (p > a.mag.p) a.mag.p = p;
    return a.mag.p;
}

void MagSwapApply(GunAnim& a, float p, unsigned now) {
    a.mag.wristW = 0.0f;
    GunPart* mag = GunPartOf(a, kPartMag), *fresh = GunPartOf(a, kPartMagNew), *body = GunPartOf(a, kPartBody);
    const RwMatrix* bodyM = body ? RwFrameGetLTM(body->f) : nullptr;
    const RwMatrix* lh = PedBoneMatrix(a.ped, kBoneLHand), *rh = PedBoneMatrix(a.ped, kBoneRHand), *pelvis = PedBoneMatrix(a.ped, kBonePelvis);
    if (!mag || !fresh || !bodyM || !lh || !rh || !pelvis) return;
    const RwMatrix& rest = mag->rest;
    const RwV3d pull = rest.right.z > 0.0f ? MgMul(rest.right, -1.0f) : rest.right;
    const RwMatrix restW = MgCompose(*bodyM, rest);
    const RwV3d pullW = MgDir(*bodyM, pull);
    const RwV3d grab = MgPoint(*bodyM, MgAdd(rest.pos, MgMul(pull, mag->reach)));
    const RwV3d out = MgAdd(grab, MgMul(pullW, mag->travel));

    if (p < kMagDropP) GunPartRest(*mag);
    else {
        if (!a.mag.falling) { a.mag.falling = true; a.mag.fallW = restW; a.mag.fallDir = pullW; a.mag.fallAt = now; }
        const float t = static_cast<float>(now - a.mag.fallAt) * 0.001f;
        RwV3d pos = MgAdd(a.mag.fallW.pos, MgMul(a.mag.fallDir, kMagFallPush * t));
        pos.z -= 0.5f * kMagFallG * t * t;
        if (t > kMagFallSecs || pos.z < a.ped->GetPosition().z - 0.95f) GunPartSet(*mag, 0.0f, 0.0f, 0.0f, true);
        else {
            const float c = std::cos(kMagFallSpin * t), s = std::sin(kMagFallSpin * t);
            RwMatrix w = a.mag.fallW;
            w.right = MgAdd(MgMul(a.mag.fallW.right, c), MgMul(a.mag.fallW.at, s));
            w.at    = MgAdd(MgMul(a.mag.fallW.at, c), MgMul(a.mag.fallW.right, -s));
            w.pos = pos;
            GunPartSetM(*mag, MgRelative(*bodyM, w));
        }
    }

    if (p >= kMagPouchP && !a.mag.gripped) {
        RwMatrix inHand = restW;
        inHand.pos = MgAdd(restW.pos, MgAdd(lh->pos, MgMul(grab, -1.0f)));
        a.mag.grip = MgRelative(*lh, inHand);
        a.mag.gripped = true;
    }
    if (!a.mag.gripped) GunPartSet(*fresh, 0.0f, 0.0f, 0.0f, true);
    else {
        RwMatrix under = rest;
        under.pos = MgAdd(rest.pos, MgMul(pull, mag->travel));
        const RwMatrix heldL = MgRelative(*bodyM, MgCompose(*lh, a.mag.grip));
        RwMatrix seat = rest;
        if (p < kMagUnderP - kMagTurnP) seat = heldL;
        else if (p < kMagUnderP) seat = MgBlend(heldL, under, Smooth01((p - (kMagUnderP - kMagTurnP)) / kMagTurnP));
        else if (p < kMagSeatP) seat.pos = MgAdd(rest.pos, MgMul(pull, mag->travel * (1.0f - Smooth01((p - kMagUnderP) / (kMagSeatP - kMagUnderP)))));
        GunPartSetM(*fresh, seat);
    }

    // The hip is held in the collarbone's frame: in the gun hand's it swung round with the gun.
    const RwMatrix* clav = PedBoneMatrix(a.ped, kBoneLClavicle);
    if (!clav) return;
    const CVector& pr = a.ped->GetRight(), &pf = a.ped->GetForward(), &pu = a.ped->GetUp();
    const RwV3d pouch = { pelvis->pos.x - 0.20f * pr.x + 0.06f * pf.x - 0.02f * pu.x,
                          pelvis->pos.y - 0.20f * pr.y + 0.06f * pf.y - 0.02f * pu.y,
                          pelvis->pos.z - 0.20f * pr.z + 0.06f * pf.z - 0.02f * pu.z };
    RwV3d onGun = out;
    float mix = 0.0f, w = 1.0f;
    if (p < kMagPouchP) w = Smooth01(p / kMagPouchP);
    else if (p < kMagUnderP) mix = Smooth01((p - kMagPouchP) / (kMagUnderP - kMagPouchP));
    else if (p < kMagSeatP) { mix = 1.0f; onGun = MgLerp(out, grab, Smooth01((p - kMagUnderP) / (kMagSeatP - kMagUnderP))); }
    else { mix = 1.0f; onGun = grab; w = 1.0f - Smooth01((p - kMagSeatP) / (1.0f - kMagSeatP)); }
    const RwV3d gunRel = MgUndoPoint(*rh, onGun), bodyRel = MgUndoPoint(*clav, pouch);
    a.mag.wrist[0] = gunRel.x; a.mag.wrist[1] = gunRel.y; a.mag.wrist[2] = gunRel.z;
    a.mag.body[0] = bodyRel.x; a.mag.body[1] = bodyRel.y; a.mag.body[2] = bodyRel.z;
    a.mag.mix = mix;
    a.mag.wristW = w;
    const RwV3d target = MgLerp(pouch, onGun, mix);
#ifdef SPIKE_TEST_MAGS
    if (a.ped == reinterpret_cast<CPed*>(LocalPed())) {
        const RwV3d e = MgAdd(lh->pos, MgMul(target, -1.0f)), wp = MgUndoPoint(*pelvis, lh->pos);
        Log("magdiag:   p %.3f w %.2f wrist %.3f %.3f %.3f wrist-target %.1f cm gripped %d falling %d", p, w, wp.x, wp.y, wp.z,
            100.0f * std::sqrt(MgDot(e, e)), a.mag.gripped ? 1 : 0, a.mag.falling ? 1 : 0);
        const RwV3d lc = MgUndoPoint(*clav, lh->pos);
        Log("magdiag:   drawn-in-clav %.3f %.3f %.3f pouch-in-clav %.3f %.3f %.3f", lc.x, lc.y, lc.z, bodyRel.x, bodyRel.y, bodyRel.z);
    }
#endif
}

float PumpRackAt(float a) {
    if (a < 0.62f || a >= 0.92f) return 0.0f;
    if (a < 0.74f) { const float u = 1.0f - (a - 0.62f) / 0.12f; return 1.0f - u * u * u; }
    if (a < 0.80f) return 1.0f;
    const float u = (a - 0.80f) / 0.12f;
    return 1.0f - u * u;
}

float BreakOpenAt(float p) {
    if (p < 0.05f || p >= 0.84f) return 0.0f;
    if (p < 0.17f) return Smooth01((p - 0.05f) / 0.12f);
    if (p < 0.76f) return 1.0f;
    const float u = (p - 0.76f) / 0.08f;
    return 1.0f - u * u;
}

void GunAnimShot(void* parent) {
    CPed* ped = PedIfValid(parent);
    if (!ped || !ped->m_pWeaponObject) return;
    if (CTimer::m_snTimeInMilliseconds - g_gunAnimTickAt > 500u) return;
    if (GunAnim* a = GunAnimFor(ped, true)) a->shotAt = CTimer::m_snTimeInMilliseconds ? CTimer::m_snTimeInMilliseconds : 1u;
}

void GunAnimApply(GunAnim& a, unsigned now) {
    CPed* ped = a.ped;
    const int slot = static_cast<int>(ped->m_nSelectedWepSlot);
    const CWeapon* w = (slot >= 0 && slot < kNumWeaponSlots) ? &ped->m_aWeapons[slot] : nullptr;
    const bool reloading = w && w->m_nState == WEAPONSTATE_RELOADING;
    if (reloading && !a.reloadAt) a.reloadAt = now ? now : 1u;
    if (!reloading) a.reloadAt = 0;
    const bool emptyLocal = w && ped == reinterpret_cast<CPed*>(LocalPed()) && w->m_nAmmoInClip == 0 && !reloading && w->m_nAmmoTotal > 0;
    const float t = a.shotAt ? static_cast<float>(now - a.shotAt) : 1e9f;
    const float swapP = w ? MagSwapPhase(a, static_cast<int>(w->m_eWeaponType), reloading, now) : -1.0f;
    if (!reloading) a.brk = 0.0f;
    else if (const float r = ReloadAnimFrac(ped); r > a.brk) a.brk = r;
    if (swapP >= 0.0f) MagSwapApply(a, swapP, now);
    else a.mag.wristW = 0.0f;
    for (int i = 0; i < a.n; i++) {
        GunPart& gp = a.part[i];
        if (gp.kind == kPartMagNew) {
            const RwV3d& r = RwFrameGetMatrix(gp.f)->right;
            if (swapP < 0.0f && (r.x != 0.0f || r.y != 0.0f || r.z != 0.0f))
                GunPartSet(gp, 0.0f, 0.0f, 0.0f, true);
            continue;
        }
        if (gp.kind == kPartSlide) {
            float k = 0.0f;
            if (emptyLocal && gp.locksEmpty) k = 1.0f;
            else if (t < 24.0f) k = t / 24.0f;
            else if (t < 45.0f) k = 1.0f;
            else if (t < 125.0f) k = 1.0f - Smooth01((t - 45.0f) / 80.0f);
            if (k > 0.0f) GunPartSet(gp, -gp.travel * k, 0.0f, 0.0f, false); else GunPartRest(gp);
        } else if (gp.kind == kPartPump) {
            float k = 0.0f;
            CAnimBlendAssociation* fire = nullptr;
            if (w && static_cast<int>(w->m_eWeaponType) == 25 && ped->m_pRwClump) {
                fire = RpAnimBlendClumpGetAssociation(ped->m_pRwClump, static_cast<unsigned>(kAnimIdFire));
                if (!fire) fire = RpAnimBlendClumpGetAssociation(ped->m_pRwClump, static_cast<unsigned>(kAnimIdCrouchFire));
            }
            if (fire) k = PumpRackAt(fire->m_fCurrentTime);
            else if (t >= 150.0f && t < 300.0f) k = Smooth01((t - 150.0f) / 150.0f);
            else if (t >= 300.0f && t < 360.0f) k = 1.0f;
            else if (t >= 360.0f && t < 540.0f) k = 1.0f - Smooth01((t - 360.0f) / 180.0f);
            if (k > 0.0f) GunPartSet(gp, -gp.travel * k, 0.0f, 0.0f, false); else GunPartRest(gp);
        } else if (gp.kind == kPartBody) {
            float k = 0.0f;
            if (t < 15.0f) k = t / 15.0f;
            else if (t < 100.0f) k = 1.0f - Smooth01((t - 15.0f) / 85.0f);
            if (k > 0.0f) GunPartSet(gp, -0.008f * k, 0.0f, 0.0384f * k, false); else GunPartRest(gp);   // 8 mm, 2.2 deg
        } else if (gp.kind == kPartBreak) {
            const float k = BreakOpenAt(a.brk);
            if (k > 0.0f) GunPartSet(gp, 0.0f, 0.0f, -gp.travel * k, false); else GunPartRest(gp);
        } else if (gp.kind == kPartMag) {
            if (swapP >= 0.0f) continue;
            if (!reloading) { GunPartRest(gp); continue; }
            const float p = static_cast<float>(now - a.reloadAt) / 1000.0f;
            if (p < 0.15f)      GunPartSet(gp, 0.0f, -0.10f * Smooth01(p / 0.15f), 0.0f, false);
            else if (p < 0.60f) GunPartSet(gp, 0.0f, 0.0f, 0.0f, true);
            else if (p < 0.85f) GunPartSet(gp, 0.0f, -0.10f * (1.0f - Smooth01((p - 0.60f) / 0.25f)), 0.0f, false);
            else                GunPartRest(gp);
        }
    }
}

// A weapon switch can hand the new clump the old one's address, so the pointer alone proves nothing.
struct GunTreeCheck { RwFrame* want[kGunPartsMax]; int n, found; };
RwFrame* GunTreeCheckCB(RwFrame* f, void* data) {
    GunTreeCheck* c = static_cast<GunTreeCheck*>(data);
    for (int i = 0; i < c->n; i++) if (c->want[i] == f) c->found++;
    RwFrameForAllChildren(f, GunTreeCheckCB, data);
    return f;
}

bool GunAnimStillHeld(const GunAnim& a, RpClump* clump, int model) {
    if (a.clump != clump || a.model != model) return false;
    RwFrame* root = RpClumpGetFrame(clump);
    if (!root || root != a.root) return false;
    if (!a.n) return true;
    GunTreeCheck c{};
    for (int i = 0; i < a.n; i++) c.want[c.n++] = a.part[i].f;
    RwFrameForAllChildren(root, GunTreeCheckCB, &c);
    return c.found == a.n;
}

void GunAnimScan(GunAnim& a, RpClump* clump, int model) {
    static int s_logged = 0;
    a.clump = clump;
    a.model = model;
    a.root = RpClumpGetFrame(clump);
    a.n = 0;
    GunPartScan scan{ &a };
    if (a.root) RwFrameForAllChildren(a.root, GunPartFindCB, &scan);
    if (a.n && s_logged < 12) {
        s_logged++;
        Log("gun parts: model %d in a ped's hand has %d moving part(s)%s", model, a.n,
            a.ped == reinterpret_cast<CPed*>(LocalPed()) ? " (local)" : "");
    }
}

void GunAnimTick() {
    const unsigned frame = GameFrame();
    if (frame == g_gunAnimFrame) return;
    g_gunAnimFrame = frame;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    g_gunAnimTickAt = now;
    auto* pool = CPools::ms_pPedPool;
    if (!pool || !pool->m_pObjects) return;
    for (int i = 0; i < pool->m_nSize; i++) {
        if (pool->m_byteMap[i].bEmpty) continue;
        CPed* ped = &pool->m_pObjects[i];
        RpClump* clump = reinterpret_cast<RpClump*>(ped->m_pWeaponObject);
        GunAnim* a = GunAnimFor(ped, false);
        if (!clump) { if (a) a->ped = nullptr; continue; }
        const int model = ped->m_nWeaponModelId;
        if (a && a->clump && !GunAnimStillHeld(*a, clump, model)) {
            const unsigned shotAt = a->shotAt;
            a->ped = nullptr;
            a = GunAnimFor(ped, true);
            if (a) a->shotAt = shotAt;
        }
        if (!a) a = GunAnimFor(ped, true);
        if (!a) continue;
        if (!a->clump) GunAnimScan(*a, clump, model);
        a->seenFrame = frame;
        if (a->n) GunAnimApply(*a, now);
    }
    for (GunAnim& a : g_gunAnim)
        if (a.ped && a.seenFrame != frame) a.ped = nullptr;
}

void GunAnimShutdown() {
    auto* pool = CPools::ms_pPedPool;
    for (GunAnim& a : g_gunAnim) {
        if (!a.ped || !a.n) { a.ped = nullptr; continue; }
        if (PedIfValid(a.ped) && a.ped->m_pWeaponObject
            && GunAnimStillHeld(a, reinterpret_cast<RpClump*>(a.ped->m_pWeaponObject), a.ped->m_nWeaponModelId))
            for (int i = 0; i < a.n; i++) GunPartRest(a.part[i]);
        a.ped = nullptr;
    }
    (void)pool;
}
