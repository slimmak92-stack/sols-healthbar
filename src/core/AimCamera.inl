void KickStep() {
    const unsigned frame = GameFrame();
    if (frame == g_kickFrame) return;
    g_kickFrame = frame;
    float dt = CTimer::ms_fTimeStep / 50.0f;
    if (dt <= 0.0f) return;
    if (dt > 0.1f) dt = 0.1f;
    // Steps of at most 2 ms keep the stiff shake spring stable.
    const int n = static_cast<int>(dt / 0.002f) + 1;
    const float h = dt / static_cast<float>(n);
    auto step = [h](KickSpring& s, float w, float z) {
        s.v += (-w * w * s.x - 2.0f * z * w * s.v) * h;
        s.x += s.v * h;
    };
    for (int i = 0; i < n; i++) {
        step(g_kickP, kKickW, 1.0f);   step(g_kickY, kKickW, 1.0f);
        step(g_shakeP, kShakeW, kShakeZ); step(g_shakeY, kShakeW, kShakeZ); step(g_shakeR, kShakeW, kShakeZ);
        step(g_climb, kClimbW, 1.0f);
    }
    if (g_kickP.x > kKickMax) g_kickP.x = kKickMax;
    if (g_climb.x > 3.0f) g_climb.x = 3.0f;
    for (KickSpring* s : { &g_kickP, &g_kickY, &g_shakeP, &g_shakeY, &g_shakeR, &g_climb })
        if (fabsf(s->x) < 0.001f && fabsf(s->v) < 0.01f) s->x = s->v = 0.0f;
}

struct KickAim { int cam = -1; float p = 0.0f, y = 0.0f, w = 0.0f; unsigned frame = 0xFFFFFFFFu; float drawP = 0.0f, drawY = 0.0f; };
KickAim g_kickAim;
constexpr float kDegToRad = 0.0174533f;

bool KickAimCam(const CCam& c) {
    const int mode = static_cast<int>(c.m_nMode);
    return (mode == 53 || mode == 55 || mode == 65 || mode == 7)    // AIMWEAPON (_FROMCAR, _ATTACHED), SNIPER
        && c.m_pCamTargetEntity == reinterpret_cast<CEntity*>(LocalPed());
}

int AimLimitAt(float a) {
    for (uintptr_t row = kCamAimPitchLimits; row < kCamAimPitchLimits + 4 * 0x1C; row += 0x1C) {   // CCam aim pitch limits: 4 rows, stride 0x1C, up at +0x10, down negated at +0x14
        if (a ==  *reinterpret_cast<const float*>(row + 0x10)) return 1;
        if (a == -*reinterpret_cast<const float*>(row + 0x14)) return -1;
    }
    uint32_t bits;
    std::memcpy(&bits, &a, sizeof(bits));
    return bits == 0x3F860A92u ? 1 : (bits == 0xBFBF0243u ? -1 : 0);   // scope limits, +60 / -85.5 deg
}

void KickAimTakeOff() {
    if (g_kickAim.cam < 0) return;
    CCam& o = TheCamera.m_aCams[g_kickAim.cam];
    o.m_fVerticalAngle   -= g_kickAim.p * kDegToRad;
    o.m_fHorizontalAngle -= g_kickAim.y * kDegToRad;
    g_kickAim.cam = -1; g_kickAim.p = g_kickAim.y = 0.0f;
}

void KickAimStep(float pitch, float yaw) {
    const unsigned frame = GameFrame();
    if (frame == g_kickAim.frame) return;
    g_kickAim.frame = frame;
    const int ci = static_cast<int>(TheCamera.m_nActiveCam);
    CCam& c = TheCamera.m_aCams[ci];
    if (ci == g_kickAim.cam) {
        const float r = c.m_fVerticalAngle, w = g_kickAim.w;
        // SA clamped part of the kick away at a pitch limit; that part must not come off twice.
        const int lim = AimLimitAt(r);
        if (lim > 0 && w > r && g_kickAim.p > 0.0f) g_kickAim.p -= fminf((w - r) / kDegToRad, g_kickAim.p);
        if (lim < 0 && w < r && g_kickAim.p < 0.0f) g_kickAim.p += fminf((r - w) / kDegToRad, -g_kickAim.p);
    }
    const float onP = g_kickAim.p, onY = g_kickAim.y;
    const bool aim = KickAimCam(c);
    if (!aim || ci != g_kickAim.cam) KickAimTakeOff();
    if (aim) {
        c.m_fVerticalAngle   += (pitch - g_kickAim.p) * kDegToRad;
        c.m_fHorizontalAngle += (yaw - g_kickAim.y) * kDegToRad;
        g_kickAim.cam = ci; g_kickAim.p = pitch; g_kickAim.y = yaw;
        g_kickAim.w = c.m_fVerticalAngle;
    }
    g_kickAim.drawP = pitch - onP;
    g_kickAim.drawY = yaw - onY;
}

struct AimSnap { bool valid; unsigned frame; int cam, mode; float a, b; CVector front, source, up; };
AimSnap g_aimSnap{};
unsigned g_aimGuardHits = 0, g_aimGuardSent = 0, g_aimGuardSince = 0, g_aimGuardSentAt = 0;
constexpr uint8_t  kOpAimGuard = 18;
constexpr unsigned kAimGuardReportMs = 5000, kAimGuardLogFirst = 5;

bool AimGuardOn() { return (g_policy & kPolicyAimGuard) != 0; }

void AimSnapTake() {
    const unsigned frame = GameFrame();
    if (g_aimSnap.valid && g_aimSnap.frame == frame) return;
    g_aimSnap.valid = false;
    if (!AimGuardOn()) return;
    const int ci = static_cast<int>(TheCamera.m_nActiveCam);
    const CCam& c = TheCamera.m_aCams[ci];
    if (!KickAimCam(c)) return;
    g_aimSnap.frame = frame; g_aimSnap.cam = ci; g_aimSnap.mode = static_cast<int>(c.m_nMode);
    g_aimSnap.a = c.m_fVerticalAngle; g_aimSnap.b = c.m_fHorizontalAngle;
    g_aimSnap.front = c.m_vecFront; g_aimSnap.source = c.m_vecSource; g_aimSnap.up = c.m_vecUp;
    g_aimSnap.valid = true;
}

bool SameBits(const void* x, const void* y, size_t n) { return std::memcmp(x, y, n) == 0; }

void ReloadGuardCheck();

constexpr float kAimSnapDeg = 2.0f, kAimSnapMissM = 0.6f;
constexpr unsigned kAimLeftLogFirst = 5;
unsigned g_aimGuardLeft = 0;

bool AimTurnLandsOnPed(float up, float round) {
    CPed* me = reinterpret_cast<CPed*>(LocalPed());
    auto* pool = CPools::ms_pPedPool;
    if (!me || !pool || !pool->m_pObjects) return false;
    const int t = static_cast<int>(me->m_aWeapons[me->m_nSelectedWepSlot].m_eWeaponType);
    const CWeaponInfo* wi = WeaponInfoForPed(me, t);
    const float range = wi && wi->m_fWeaponRange > 1.0f ? wi->m_fWeaponRange : 50.0f;
    CVector src, dst;
    TheCamera.Find3rdPersonCamTargetVector(range, me->GetPosition(), &src, &dst);
    const float dx = dst.x - src.x, dy = dst.y - src.y, dz = dst.z - src.z, len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len < 0.01f) return false;
    const float z = dz / len, az = atan2f(dy, dx) + round, el = asinf(z < -1.0f ? -1.0f : (z > 1.0f ? 1.0f : z)) + up;
    const float nx = cosf(el) * cosf(az), ny = cosf(el) * sinf(az), nz = sinf(el);
    for (int i = 0; i < pool->m_nSize; i++) {
        if (pool->m_byteMap[i].bEmpty) continue;
        CPed* p = &pool->m_pObjects[i];
        if (p == me || p->m_fHealth <= 0.0f || !p->m_pRwClump) continue;
        for (unsigned bone : { 3u, 5u }) {   // the chest and the head
            RwV3d b{};
            p->GetBonePosition(b, bone, false);
            const float wx = b.x - src.x, wy = b.y - src.y, wz = b.z - src.z;
            const float along = wx * nx + wy * ny + wz * nz;
            if (along <= 0.0f || along > range * 3.0f) continue;
            const float miss2 = wx * wx + wy * wy + wz * wz - along * along;
            if (miss2 <= kAimSnapMissM * kAimSnapMissM) return true;
        }
    }
    return false;
}

void OnAimGuard(int where) {
    if (where == 0) {
        // Re-block after the script pass, or 0881 set_player_fire_button lifts the semi-auto block.
        if (g_semiBlocked) if (CPad* pad = CPad::GetPad(0)) pad->bDisablePlayerFireWeapon = 1;
        ReloadGuardCheck();
        const int64_t pa = perf::SubBegin();
        CustomAnimsTick();
        perf::SubEnd(perf::kSubAnims, pa);
    }
    __try {
        if (!g_aimSnap.valid || !AimGuardOn() || GameFrame() != g_aimSnap.frame + 1) return;
        const int ci = static_cast<int>(TheCamera.m_nActiveCam);
        if (ci != g_aimSnap.cam) return;
        CCam& c = TheCamera.m_aCams[ci];
        if (static_cast<int>(c.m_nMode) != g_aimSnap.mode || c.m_pCamTargetEntity != reinterpret_cast<CEntity*>(LocalPed())) return;
        bool moved = !SameBits(&c.m_fVerticalAngle, &g_aimSnap.a, sizeof(float)) || !SameBits(&c.m_fHorizontalAngle, &g_aimSnap.b, sizeof(float));
        if (where == 0) moved = moved || !SameBits(&c.m_vecFront, &g_aimSnap.front, sizeof(CVector))
                                      || !SameBits(&c.m_vecSource, &g_aimSnap.source, sizeof(CVector))
                                      || !SameBits(&c.m_vecUp, &g_aimSnap.up, sizeof(CVector));
        if (!moved) return;
        const float up = c.m_fVerticalAngle - g_aimSnap.a;
        float round = c.m_fHorizontalAngle - g_aimSnap.b;
        if (round > 3.14159265f) round -= 6.2831853f; else if (round < -3.14159265f) round += 6.2831853f;
        // Only snaps onto a ped are undone: undoing every outside write fought other camera mods.
        if (sqrtf(up * up + round * round) < kAimSnapDeg * kDegToRad || !AimTurnLandsOnPed(up, round)) {
            if (g_aimGuardLeft < kAimLeftLogFirst) {
                g_aimGuardLeft++;
                Log("aim guard: the aim camera was moved from outside the game (%s; up %+.3f, round %+.3f deg), not an aimbot's move, left alone",
                    where ? "before the camera update" : "before the world update", up * 57.29578f, round * 57.29578f);
            }
            return;
        }
        if (g_aimGuardHits < kAimGuardLogFirst)
            Log("aim guard: the aim camera was snapped onto a ped from outside the game (%s; up %+.3f, round %+.3f deg), put back",
                where ? "before the camera update" : "before the world update", up * 57.29578f, round * 57.29578f);
        c.m_fVerticalAngle = g_aimSnap.a; c.m_fHorizontalAngle = g_aimSnap.b;
        if (where == 0) { c.m_vecFront = g_aimSnap.front; c.m_vecSource = g_aimSnap.source; c.m_vecUp = g_aimSnap.up; }
        if (g_aimGuardHits == g_aimGuardSent) g_aimGuardSince = GetTickCount();
        g_aimGuardHits++;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_aimSnap.valid = false; }
}

void AimGuardReport() {
    if (g_aimGuardHits == g_aimGuardSent) return;
    const unsigned now = GetTickCount();
    if (g_aimGuardSentAt && now - g_aimGuardSentAt < kAimGuardReportMs) return;
    Reply(kOpAimGuard, true, "%u %u", g_aimGuardHits - g_aimGuardSent, now - g_aimGuardSince);
    g_aimGuardSent = g_aimGuardHits;
    g_aimGuardSentAt = now;
}

struct ReloadSnap { bool valid; unsigned frame; const void* ped; int type[kNumWeaponSlots]; int state[kNumWeaponSlots]; };
ReloadSnap g_reloadSnap{};
unsigned g_reloadGuardHits = 0, g_reloadGuardSent = 0, g_reloadGuardSince = 0, g_reloadGuardSentAt = 0;
constexpr uint8_t kOpReloadGuard = 19;

void ReloadSnapTake() {
    const unsigned frame = GameFrame();
    if (g_reloadSnap.valid && g_reloadSnap.frame == frame) return;
    g_reloadSnap.valid = false;
    if (!AimGuardOn()) return;
    CPed* p = reinterpret_cast<CPed*>(LocalPed());
    if (!p) return;
    for (int i = 0; i < kNumWeaponSlots; i++) {
        g_reloadSnap.type[i] = static_cast<int>(p->m_aWeapons[i].m_eWeaponType);
        g_reloadSnap.state[i] = static_cast<int>(p->m_aWeapons[i].m_nState);
    }
    g_reloadSnap.frame = frame; g_reloadSnap.ped = p; g_reloadSnap.valid = true;
}

void ReloadSnapNote(const CPed* p, int slot) {
    if (g_reloadSnap.valid && g_reloadSnap.ped == p && slot >= 0 && slot < kNumWeaponSlots)
        g_reloadSnap.state[slot] = WEAPONSTATE_RELOADING;
}

void ReloadGuardCheck() {
    __try {
        if (!g_reloadSnap.valid || !AimGuardOn() || GameFrame() != g_reloadSnap.frame + 1) return;
        CPed* p = reinterpret_cast<CPed*>(LocalPed());
        if (!p || p != g_reloadSnap.ped) return;
        for (int i = 0; i < kNumWeaponSlots; i++) {
            CWeapon& w = p->m_aWeapons[i];
            if (static_cast<int>(w.m_eWeaponType) != g_reloadSnap.type[i]) continue;
            if (w.m_nState != WEAPONSTATE_RELOADING || g_reloadSnap.state[i] == WEAPONSTATE_RELOADING) continue;
            if (w.m_nAmmoInClip == 0) continue;   // SA's own reload of an empty magazine
            if (g_reloadGuardHits < kAimGuardLogFirst)
                Log("reload guard: weapon %d (slot %d) put into a reload from outside the game (clip %u, total %u), stopped",
                    g_reloadSnap.type[i], i, w.m_nAmmoInClip, w.m_nAmmoTotal);
            w.m_nState = static_cast<eWeaponState>(g_reloadSnap.state[i]);
            if (g_reloadGuardHits == g_reloadGuardSent) g_reloadGuardSince = GetTickCount();
            g_reloadGuardHits++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_reloadSnap.valid = false; }
}

void ReloadGuardReport() {
    if (g_reloadGuardHits == g_reloadGuardSent) return;
    const unsigned now = GetTickCount();
    if (g_reloadGuardSentAt && now - g_reloadGuardSentAt < kAimGuardReportMs) return;
    Reply(kOpReloadGuard, true, "%u %u", g_reloadGuardHits - g_reloadGuardSent, now - g_reloadGuardSince);
    g_reloadGuardSent = g_reloadGuardHits;
    g_reloadGuardSentAt = now;
}

// SA drops its seat aim camera spring on frames under 4 ms; this takes the step it skipped.
constexpr float kCamFollowMinStep = 0.2f, kCamFollowSnapSq = 9.0f;   // 0x858CC4, 0x85EED4

struct CamFollow { bool valid = false; unsigned frame = 0xFFFFFFFFu; CVector s, v; };
CamFollow g_camFollow;

void CamFollowStep(float* m) {
    const unsigned frame = GameFrame();
    if (frame == g_camFollow.frame) return;
    const bool last = g_camFollow.valid && frame == g_camFollow.frame + 1;
    g_camFollow.frame = frame;
    g_camFollow.valid = false;
    CPed* me = reinterpret_cast<CPed*>(LocalPed());
    CCam& c = TheCamera.m_aCams[TheCamera.m_nActiveCam];
    if (!me || !me->bInVehicle || static_cast<int>(c.m_nMode) != 55 || c.m_pCamTargetEntity != me) return;
    CVector& s = *reinterpret_cast<CVector*>(kCamFollowPos);
    CVector& v = *reinterpret_cast<CVector*>(kCamFollowVel);
    const CVector ped = me->GetPosition();
    const float ts = CTimer::ms_fTimeStep;
    if (last && ts > 0.0f && ts <= kCamFollowMinStep && s.x == ped.x && s.y == ped.y && s.z == ped.z
        && v.x == 0.0f && v.y == 0.0f && v.z == 0.0f) {
        const CVector d = g_camFollow.s - ped;
        if (d.x * d.x + d.y * d.y + d.z * d.z <= kCamFollowSnapSq) {
            const float a = powf(0.6f, ts), b = 1.0f - powf(0.8f, ts);
            const CVector s1 = (g_camFollow.s + g_camFollow.v * ts) * a + ped * (1.0f - a);
            CVector v1 = g_camFollow.v * (1.0f - b) + (s1 - g_camFollow.s) * b;
            v1.z = 0.0f;
            const CVector shift = s1 - ped;
            s = s1; v = v1;
            c.m_vecSource += shift;
            m[12] += shift.x; m[13] += shift.y; m[14] += shift.z;
        }
    }
    g_camFollow.s = s; g_camFollow.v = v; g_camFollow.valid = true;
}

void OnCopyCameraMatrix(void* cam, int update) {
    if (cam == &TheCamera) { __try { SndFrame(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
#ifdef SPIKE_MONOLITH
    if (cam == &TheCamera) acoustics::Frame();
#endif
    // CCamera+0x974 m_mCameraMatrix: right, forward, up rows, 16 bytes apart
    float* m = nullptr;
    float keep[12];
    __try {
        if (AimOn() && cam == &TheCamera)
            CamFollowStep(reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(cam) + 0x974));
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_camFollow.valid = false; }
    __try {
        if (AimOn() && cam == &TheCamera) {
            KickStep();
            float kick = g_kickP.x + g_shakeP.x + g_climb.x;
            if (kick > kKickMax) kick = kKickMax;
            KickAimStep(kick, g_kickY.x + g_shakeY.x);
            const float pitch = g_kickAim.drawP, yaw = g_kickAim.drawY, roll = g_shakeR.x;
            if (pitch != 0.0f || yaw != 0.0f || roll != 0.0f) {
                m = reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(cam) + 0x974);
                std::memcpy(keep, m, sizeof(keep));
                const float a = pitch * 0.0174533f, b = yaw * 0.0174533f, g = roll * 0.0174533f;
                const float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b), cg = cosf(g), sg = sinf(g);
                for (int i = 0; i < 3; i++) {
                    const float r = keep[i], f = keep[4 + i], u = keep[8 + i];
                    const float f1 = f * ca + u * sa, u1 = u * ca - f * sa;
                    const float r1 = r * cb - f1 * sb;
                    m[4 + i] = f1 * cb + r * sb;
                    m[i]     = r1 * cg + u1 * sg;
                    m[8 + i] = u1 * cg - r1 * sg;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { m = nullptr; }
    __try {
        if (cam == &TheCamera) { AimSnapTake(); ReloadSnapTake(); GunAnimTick(); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_aimSnap.valid = false; g_reloadSnap.valid = false; }
    __try {
        if (cam == &TheCamera) { BodyKickTick(); HandIkTick(); }   // before CRenderer::PreRender builds the matrices
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (g_hostExt) { const int64_t po = perf::OrigBegin(); g_hostExt->OrigCopyCameraMatrix(cam, update); perf::OrigEnd(po); }
    if (m) std::memcpy(m, keep, sizeof(keep));
}

bool DotWanted(CPed* me) {
    if (!me || me->m_pTargetedObject) return false;
    const int mode = static_cast<int>(TheCamera.m_aCams[TheCamera.m_nActiveCam].m_nMode);
    if (mode == 53 ? TheCamera.m_bTransitionState != 0 : (mode != 55 && mode != 65)) return false;   // AIMWEAPON (_FROMCAR, _ATTACHED)
    if (me->m_ePedState == PEDSTATE_ENTER_CAR || me->m_ePedState == PEDSTATE_CARJACK) return false;
    const int t = static_cast<int>(me->m_aWeapons[me->m_nSelectedWepSlot].m_eWeaponType);
    return (t >= 22 && t <= 33) || t == 37 || t == 38;
}

int PedUnderDot(CPed* me) {
    const int t = static_cast<int>(me->m_aWeapons[me->m_nSelectedWepSlot].m_eWeaponType);
    const CWeaponInfo* wi = WeaponInfoForPed(me, t);
    const float range = wi ? wi->m_fWeaponRange : 50.0f;
    CVector src, dst;
    TheCamera.Find3rdPersonCamTargetVector(range, me->GetPosition(), &src, &dst);
    CColPoint cp;
    CEntity* hit = nullptr;
    CEntity* const ignore = CWorld::pIgnoreEntity;
    CWorld::pIgnoreEntity = me;
    const bool any = CWorld::ProcessLineOfSight(src, dst, cp, hit, true, true, true, true, true, false, false, true);
    CWorld::pIgnoreEntity = ignore;
    if (!any || !hit || hit->m_nType != 3) return -1;   // ENTITY_TYPE_PED
    CPed* p = static_cast<CPed*>(hit);
    if (p == me || p->m_fHealth <= 0.0f) return -1;
    return CPools::GetPedRef(p);
}

void Bar(float x0, float y0, float x1, float y1, const CRGBA& c) {
    CRect r;
    r.left = x0; r.bottom = y0; r.right = x1; r.top = y1;
    CSprite2d::DrawRect(r, c);
}

void DrawDot(float x, float y, const CRGBA& c, float s) {
    const float r = 2.0f * s < 1.5f ? 1.5f : 2.0f * s, o = r + (s < 1.0f ? 1.0f : s);
    Bar(x - o, y - o, x + o, y + o, CRGBA(0, 0, 0, 140));
    Bar(x - r, y - r * 0.55f, x + r, y + r * 0.55f, c);
    Bar(x - r * 0.55f, y - r, x + r * 0.55f, y + r, c);
}

void DrawKillX(float x, float y, float s, unsigned char alpha) {
    const float g = 5.0f * s, len = 13.0f * s, t = 0.7071f * (s < 1.0f ? 1.0f : 1.4f * s);
    const CRGBA red(225, 30, 30, alpha);
    for (int q = 0; q < 4; q++) {
        const float dx = (q & 1) ? 0.7071f : -0.7071f, dy = (q & 2) ? 0.7071f : -0.7071f;
        const float ax = x + dx * g, ay = y + dy * g, bx = x + dx * len, by = y + dy * len, px = -dy * t, py = dx * t;
        // Draw2DPolygon fans its corners 3, 4, 2, 1: start+, end+, start-, end-.
        CSprite2d::Draw2DPolygon(ax + px, ay + py, bx + px, by + py, ax - px, ay - py, bx - px, by - py, red);
    }
}

constexpr int kXhairStyles = 5;
constexpr int kXhairGame = 1;

int XhairStyle() {
#ifdef SPIKE_MONOLITH
    const int s = flags::Int("xhair", 0);
    return s >= 0 && s < kXhairStyles ? s : 0;
#else
    return 0;
#endif
}

bool XhairExpand() {
#ifdef SPIKE_MONOLITH
    return flags::On("xhair_expand");
#else
    return false;
#endif
}

void RingPiece(float cx, float cy, float a0, float a1, float r0, float r1, const CRGBA& c);

float SpreadPx(CPed* me) {
    typedef float(__thiscall* RadiusFn)(void* self);
    const float r = reinterpret_cast<RadiusFn>(kFnWeaponRadiusOnScreen)(me);
    if (!(r > 0.2f)) return 0.0f;
    const float sh = static_cast<float>(RsGlobal.maximumHeight), px = (r - 0.2f) * 32.0f * sh / 448.0f;
    return px < 0.12f * sh ? px : 0.12f * sh;
}

void ThinRing(float x, float y, float r, float t, const CRGBA& c) {
    constexpr int kPieces = 48;
    const float step = 6.2831853f / kPieces, e = t < 1.0f ? 0.6f : 0.6f * t;
    const CRGBA edge(0, 0, 0, static_cast<unsigned char>(c.a * 150 / 255));
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < kPieces; i++) {
            const float a0 = step * static_cast<float>(i), a1 = i + 1 < kPieces ? step * static_cast<float>(i + 1) : 6.2831853f;
            if (pass == 0) RingPiece(x, y, a0, a1, r - t * 0.5f - e, r + t * 0.5f + e, edge);
            else           RingPiece(x, y, a0, a1, r - t * 0.5f, r + t * 0.5f, c);
        }
}

void DrawCross(float x, float y, const CRGBA& c, float s, float gap) {
    const float t = s < 1.0f ? 1.0f : s, len = 7.0f * s, o = s < 1.0f ? 1.0f : s;
    const CRGBA edge(0, 0, 0, static_cast<unsigned char>(c.a * 150 / 255));
    for (int pass = 0; pass < 2; pass++) {
        const float k = pass ? 0.0f : o;
        const CRGBA& col = pass ? c : edge;
        Bar(x - gap - len - k, y - t - k, x - gap + k, y + t + k, col);
        Bar(x + gap - k, y - t - k, x + gap + len + k, y + t + k, col);
        Bar(x - t - k, y - gap - len - k, x + t + k, y - gap + k, col);
        Bar(x - t - k, y + gap - k, x + t + k, y + gap + len + k, col);
    }
}

void DrawXhair(int style, float x, float y, const CRGBA& c, float s, float spread) {
    const float thin = s < 1.0f ? 1.0f : s;
    switch (style) {
        case 2: DrawCross(x, y, c, s, 4.0f * s + spread); break;
        case 3: DrawCross(x, y, c, s, 5.0f * s + spread); DrawDot(x, y, c, s * 0.75f); break;
        case 4: ThinRing(x, y, 9.0f * s + spread, 1.4f * thin, c); DrawDot(x, y, c, s * 0.75f); break;
        default:
            DrawDot(x, y, c, s);
            if (spread > 1.0f) {
                const float in = spread < 6.0f * s ? spread / (6.0f * s) : 1.0f;
                ThinRing(x, y, 3.0f * s + spread, thin, CRGBA(c.r, c.g, c.b, static_cast<unsigned char>(c.a * in)));
            }
            break;
    }
}

bool DrawAimDot() {
    CPed* me = reinterpret_cast<CPed*>(LocalPed());
    const int style = XhairStyle();
    if (!DotWanted(me) || style == kXhairGame) {
        g_aimPedRef = -1;
        return false;
    }
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    g_aimPedRef = PedUnderDot(me);
    if (g_shotPedRef != -1) {
        if (now - g_shotAt > kKillWindowMs) g_shotPedRef = -1;
        else {
            CPed* p = CPools::GetPed(g_shotPedRef);
            if (!p || p->m_fHealth <= 0.0f) {
                g_killAt = now;
                g_shotPedRef = -1;
            }
        }
    }
    const float s = static_cast<float>(RsGlobal.maximumHeight) / 1080.0f;
    const float x = static_cast<float>(RsGlobal.maximumWidth) * CCamera::m_f3rdPersonCHairMultX;
    const float y = static_cast<float>(RsGlobal.maximumHeight) * CCamera::m_f3rdPersonCHairMultY;
    const float spread = XhairExpand() ? SpreadPx(me) : 0.0f;
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(FALSE));
    DrawXhair(style, x, y, g_aimPedRef != -1 ? CRGBA(225, 30, 30, 255) : CRGBA(255, 255, 255, 235), s, spread);
    if (g_killAt && now - g_killAt < kKillShowMs)
        DrawKillX(x, y, s, static_cast<unsigned char>(255 - 200 * (now - g_killAt) / kKillShowMs));
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(TRUE));
    return true;
}

void LogXhair(bool mine) {
#ifdef SPIKE_MONOLITH
    __try {
        CPed* me = reinterpret_cast<CPed*>(LocalPed());
        const int mode = static_cast<int>(TheCamera.m_aCams[TheCamera.m_nActiveCam].m_nMode);
        if (!me || (mode != 53 && mode != 55 && mode != 65)) return;
        if (!mine && mode == 53 && TheCamera.m_bTransitionState) return;
        static int s_style = -1, s_lines = 0;
        static bool s_mine = false, s_on = false;
        static unsigned s_at = 0;
        const int style = XhairStyle();
        const bool on = AimOn();
        if (style == s_style && mine == s_mine && on == s_on) return;
        const unsigned now = GetTickCount();
        if (s_lines >= 60 || (style == s_style && now - s_at < 1000)) return;
        s_style = style; s_mine = mine; s_on = on; s_at = now; s_lines++;
        CTaskSimpleUseGun* gun = me->m_pIntelligence ? me->m_pIntelligence->GetTaskUseGun() : nullptr;
        Log("xhair: style %d (flag '%s'), drawn by %s, aim %s, camera %d transition %d, weapon %d, target %d, look %d, free aim %d, skip aim %d, ped state %d",
            style, flags::Str("xhair", "-"), mine ? "us" : "the game", on ? "on" : "off", mode, static_cast<int>(TheCamera.m_bTransitionState),
            static_cast<int>(me->m_aWeapons[me->m_nSelectedWepSlot].m_eWeaponType), me->m_pTargetedObject ? 1 : 0, me->bIsRestoringLook ? 1 : 0,
            me->m_pPlayerData && me->m_pPlayerData->m_bFreeAiming ? 1 : 0, gun && gun->m_bSkipAim ? 1 : 0, static_cast<int>(me->m_ePedState));
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
}

DWORD g_xhairCallAt = 0, g_iconCallAt = 0;

void XhairHookCheck() {
#ifdef SPIKE_MONOLITH
    static bool s_said = false;
    if (s_said || !AimOn() || !g_iconCallAt) return;
    __try {
        CPed* me = reinterpret_cast<CPed*>(LocalPed());
        const int mode = static_cast<int>(TheCamera.m_aCams[TheCamera.m_nActiveCam].m_nMode);
        if (!me || (mode != 53 && mode != 55 && mode != 65)) return;
        const int t = static_cast<int>(me->m_aWeapons[me->m_nSelectedWepSlot].m_eWeaponType);
        if (!((t >= 22 && t <= 33) || t == 37 || t == 38)) return;
        const DWORD now = GetTickCount();
        if (now - g_iconCallAt > 1000 || (g_xhairCallAt && now - g_xhairCallAt <= 1000)) return;
        s_said = true;
        char ago[32] = "never";
        if (g_xhairCallAt) _snprintf_s(ago, sizeof(ago), _TRUNCATE, "%lu ms ago", now - g_xhairCallAt);
        const uint8_t* b = reinterpret_cast<const uint8_t*>(0x58E020);
        Log("xhair: the HUD draws but our CHud::DrawCrossHairs hook last ran %s, while aiming (camera %d, weapon %d): another mod's? bytes at 0x58E020: %02X %02X %02X %02X %02X %02X %02X %02X",
            ago, mode, t, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
}

void DrawSiteQuarters(CSprite2d& spr, float cx, float cy, float r) {
    const float sx = static_cast<float>(RsGlobal.maximumWidth) / 640.0f, sy = static_cast<float>(RsGlobal.maximumHeight) / 448.0f;
    const float hx = 32.0f * r * sx, hy = 32.0f * r * sy;
    const CRGBA white(255, 255, 255, 255);
    CRect q;
    q.left = cx - hx; q.bottom = cy - hy; q.right = cx; q.top = cy;
    spr.Draw(q, white);
    q.left = cx + hx;
    spr.Draw(q, white);
    q.left = cx - hx; q.bottom = cy + hy;
    spr.Draw(q, white);
    q.left = cx + hx;
    spr.Draw(q, white);
}

void DrawXhairPreview() {
#ifdef SPIKE_MONOLITH
    static char s_stamp[64] = {};
    static unsigned s_since = 0;
    const char* stamp = flags::Str("xhair_preview", "");
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    if (!stamp[0] || strcmp(stamp, "0") == 0) { s_stamp[0] = '\0'; return; }
    if (strcmp(stamp, s_stamp) != 0) { strcpy_s(s_stamp, stamp); s_since = now; }
    if (now - s_since > 60000) return;

    const float sw = static_cast<float>(RsGlobal.maximumWidth), sh = static_cast<float>(RsGlobal.maximumHeight);
    const float s = sh / 1080.0f, cell = 64.0f * s, gapc = 10.0f * s;
    const float x0 = (sw - (kXhairStyles * cell + (kXhairStyles - 1) * gapc)) * 0.5f, cy = sh * 0.14f;
    const int cur = XhairStyle();
    float spread = 0.0f;
    if (XhairExpand()) {
        const unsigned ph = now % 1600u;
        spread = 12.0f * s * (ph < 700u ? static_cast<float>(ph) / 700.0f : 1.0f - static_cast<float>(ph - 700u) / 900.0f);
    }
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(FALSE));
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, reinterpret_cast<void*>(rwFILTERLINEAR));
    for (int k = 0; k < kXhairStyles; k++) {
        const float l = x0 + k * (cell + gapc), cx = l + cell * 0.5f;
        if (k == cur) Bar(l - 2.0f * s, cy - cell * 0.5f - 2.0f * s, l + cell + 2.0f * s, cy + cell * 0.5f + 2.0f * s, CRGBA(255, 255, 255, 230));
        Bar(l, cy - cell * 0.5f, l + cell, cy + cell * 0.5f, CRGBA(20, 20, 20, 200));
        if (k == kXhairGame) {
            CSprite2d& site = reinterpret_cast<CSprite2d*>(kHudSprites)[kHudSpriteSiteM16];
            if (site.m_pTexture) DrawSiteQuarters(site, cx, cy, 0.2f);
            else DrawDot(cx, cy, CRGBA(255, 255, 255, 235), s);
        }
        else DrawXhair(k, cx, cy, CRGBA(255, 255, 255, 235), s, spread);
    }
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(TRUE));
#endif
}
