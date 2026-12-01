constexpr int kRingPieces = 72;

void RingPiece(float cx, float cy, float a0, float a1, float r0, float r1, const CRGBA& c) {
    const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
    // Draw2DPolygon fans its corners 3, 4, 2, 1: outer a0, outer a1, inner a0, inner a1.
    CSprite2d::Draw2DPolygon(cx + c0 * r1, cy + s0 * r1, cx + c1 * r1, cy + s1 * r1,
                             cx + c0 * r0, cy + s0 * r0, cx + c1 * r0, cy + s1 * r0, c);
}

bool ReloadingMag(CPed* me) {
    if (!me || me->m_fHealth <= 0.0f) return false;
    const int slot = static_cast<int>(me->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) return false;
    const CWeapon& w = me->m_aWeapons[slot];
    const int wtype = static_cast<int>(w.m_eWeaponType);
    if (wtype <= 0 || w.m_nState != WEAPONSTATE_RELOADING) return false;
    CWeaponInfo* wi = WeaponInfoForPed(me, wtype);
    return wi && wi->m_nAmmoClip > 1;
}

float ReloadProgress(CPed* me, bool reloading) {
    static bool s_on = false;
    static unsigned s_from = 0, s_timerEnd = 0;
    static int s_type = -1;
    static float s_shown = 0.0f;
    static unsigned s_lastLen[47] = {};   // ms, per weapon type
    static int s_logged = 0;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    const CWeapon* w = me ? &me->m_aWeapons[me->m_nSelectedWepSlot] : nullptr;
    const int wtype = w ? static_cast<int>(w->m_eWeaponType) : -1;
    if (!reloading) {
        if (s_on && w && wtype == s_type && w->m_nState == WEAPONSTATE_READY && s_type > 0 && s_type < 47 && now > s_from) {
            s_lastLen[s_type] = now - s_from;
            if (s_logged < 12) {
                s_logged++;
                Log("ring: reload of weapon %d took %u ms, the ring stood at %.2f", s_type, now - s_from, s_shown);
            }
        }
        s_on = false;
        return 0.0f;
    }
    if (!s_on || wtype != s_type) { s_on = true; s_from = now; s_timerEnd = w->m_nTimeForNextShot; s_type = wtype; s_shown = 0.0f; }

    unsigned end = s_timerEnd > s_from ? s_timerEnd : s_from;
    bool anim = false;
    if (me->m_pRwClump) {
        for (unsigned id : { kAnimIdReload, kAnimIdCrouchReload }) {
            CAnimBlendAssociation* an = RpAnimBlendClumpGetAssociation(me->m_pRwClump, id);
            if (an && an->m_pHierarchy && an->m_pHierarchy->m_fTotalTime > 0.0f && an->m_fSpeed > 0.0f) {
                float left = (0.9f * an->m_pHierarchy->m_fTotalTime - an->m_fCurrentTime) / an->m_fSpeed;   // s; SA ends a reload at 90% of its anim (CWeapon::Update)
                if (left < 0.0f) left = 0.0f;
                const unsigned animEnd = now + static_cast<unsigned>(left * 1000.0f);
                if (animEnd > end) end = animEnd;
                anim = true;
                break;
            }
        }
    }
    if (!anim && wtype > 0 && wtype < 47 && s_lastLen[wtype] && s_from + s_lastLen[wtype] > end)
        end = s_from + s_lastLen[wtype];
    float f = end > s_from ? static_cast<float>(now - s_from) / static_cast<float>(end - s_from) : 1.0f;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    if (f > s_shown) s_shown = f;
    return s_shown;
}

void DrawReloadRing() {
    CPed* me = reinterpret_cast<CPed*>(LocalPed());
    const bool reloading = ReloadingMag(me);
    const float done = me ? ReloadProgress(me, reloading) : 0.0f;
    if (!reloading) return;
#ifdef SPIKE_MONOLITH
    if (!flags::Int("reload_ring", 1)) return;
#endif

    const float sw = static_cast<float>(RsGlobal.maximumWidth), sh = static_cast<float>(RsGlobal.maximumHeight);
    float cx = sw * 0.5f, cy = sh * 0.5f;
    const CCam& c = TheCamera.m_aCams[TheCamera.m_nActiveCam];
    const int mode = static_cast<int>(c.m_nMode);
    if ((mode == 53 || mode == 55 || mode == 65) && c.m_pCamTargetEntity == reinterpret_cast<CEntity*>(me)) {
        cx = sw * CCamera::m_f3rdPersonCHairMultX;
        cy = sh * CCamera::m_f3rdPersonCHairMultY;
    }
    const float s = sh / 1080.0f, k = s < 1.0f ? 1.0f : s;
    const float r0 = 15.0f * s, r1 = r0 + 4.2f * k, edge = 1.4f * k;
    const float step = 6.2831853f / kRingPieces, top = -1.5707963f, end = top + 6.2831853f * done;
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(FALSE));
    for (int pass = 0; pass < 3; pass++) {      // outline, track, fill
        for (int i = 0; i < kRingPieces; i++) {
            const float a0 = top + step * static_cast<float>(i);
            const float stop = pass == 2 ? end : top + 6.2831853f;
            if (a0 >= stop) break;
            const float a1 = i + 1 < kRingPieces && top + step * static_cast<float>(i + 1) < stop ? top + step * static_cast<float>(i + 1) : stop;
            if (pass == 0)      RingPiece(cx, cy, a0, a1, r0 - edge, r1 + edge, CRGBA(0, 0, 0, 255));
            else if (pass == 1) RingPiece(cx, cy, a0, a1, r0, r1, CRGBA(70, 70, 70, 255));
            else                RingPiece(cx, cy, a0, a1, r0, r1, CRGBA(255, 255, 255, 255));
        }
    }
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, reinterpret_cast<void*>(TRUE));
}
