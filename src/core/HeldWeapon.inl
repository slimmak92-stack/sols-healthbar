void DoPedEquip(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    (void)op;
    if (off + 2 > n) { Log("rpc213: ped map truncated"); return; }
    const uint16_t count = static_cast<uint16_t>(d[off] | (d[off + 1] << 8)); off += 2;

    std::memset(g_pedWidx, 0, sizeof(g_pedWidx));
    for (uint16_t i = 0; i < count; i++) {
        if (off + 3 > n) { Log("rpc213: ped map truncated at %u", i); return; }
        const uint16_t pid  = static_cast<uint16_t>(d[off] | (d[off + 1] << 8)); off += 2;
        const uint8_t  widx = d[off++];
        if (pid < kMaxSampPlayers) g_pedWidx[pid] = widx;
        if (widx && !CatalogFor(widx)) AskCatalogue(widx);
    }
    g_pedIdEpoch++;
    Log("peds: %u holder(s)", count);
}

void HealHandling() {
    if (!g_equipMode) return;

    __try {
        CPed* p = reinterpret_cast<CPed*>(LocalPed());
        if (!p) return;

        const int slot = static_cast<int>(p->m_nSelectedWepSlot);
        if (slot < 0 || slot >= kNumWeaponSlots) return;

        const CatalogEntry* c = CatalogFor(g_equipWidx[slot]);
        if (!c || (c->donor <= 0 && c->clip == 0 && c->spread < 0.0f && c->accuracy < 0.0f)) return;

        const int wtype = static_cast<int>(p->m_aWeapons[slot].m_eWeaponType);
        if (c->carrier != wtype) return;

        bool lost = (g_liveCarrier != wtype);

        if (!lost && c->donor > 0 && g_liveGroup >= 0) {
            CWeaponInfo* dst = WeaponInfoFor(wtype);
            if (dst && static_cast<int>(dst->m_nAnimToPlay) != g_liveGroup) lost = true;
        }

        if (!lost) return;

        static int s_healCount = 0;
        if (s_healCount < 20) {
            s_healCount++;
            Log("heal: carrier %d lost its borrowed handling (liveCarrier %d) -- re-applying and re-selecting slot %d",
                wtype, g_liveCarrier, slot);
        }

        const bool drawn = p->m_pWeaponObject != nullptr;
        OnSetCurrentWeapon(reinterpret_cast<void*>(p), slot);
        PutAwayInCar(p, drawn);

    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("heal: faulted");
    }
}

void ClampHeldClip() {
    if (!(g_policy & kPolicyPreserveClip)) return;

    __try {
        CPed* p = reinterpret_cast<CPed*>(LocalPed());
        if (!p) return;

        const int slot = static_cast<int>(p->m_nSelectedWepSlot);
        if (slot < 0 || slot >= kNumWeaponSlots) return;

        CWeapon* w = &p->m_aWeapons[slot];
        const int wtype = static_cast<int>(w->m_eWeaponType);
        if (wtype <= 0) return;

        const CatalogEntry* c = CatalogFor(g_equipWidx[slot]);
        if (!c || c->carrier != wtype || c->clip == 0) return;

        CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
        const unsigned int mag = wi ? wi->m_nAmmoClip : 0;
        if (!mag || w->m_nAmmoInClip <= mag) return;

        static int s_clamped = 0;
        if (s_clamped < 20) {
            s_clamped++;
            Log("clip: held magazine was %u on a %u-round gun (weapon %d) -- clamped",
                w->m_nAmmoInClip, mag, wtype);
        }
        w->m_nAmmoInClip = mag;
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("clip: clamp faulted"); }
}

// samp.dll 0.3.7-DL (sha1 5bd6ec25...), the only build the shim adopts.
constexpr uintptr_t kSampInputEnabled = 0x14E0;     // CInput::m_bEnabled
constexpr uintptr_t kSampDialogActive = 0x28;       // CDialog::m_bIsActive

constexpr unsigned kWeaponFlagTwinPistol = 0x800;
constexpr unsigned kWeaponFlagReload     = 0x1000;

constexpr short kAnimIdFire       = 224;
constexpr short kAnimIdCrouchFire = 225;

bool SampTyping() {
    const uintptr_t base = g_host->SampBase();
    if (!base) return false;
    void* ptr = nullptr;
    int   on  = 0;
    if (SafeRead(reinterpret_cast<const void*>(base + kSampRefInputBox), ptr) && ptr
        && SafeRead(reinterpret_cast<const char*>(ptr) + kSampInputEnabled, on) && on) return true;
    ptr = nullptr; on = 0;
    if (SafeRead(reinterpret_cast<const void*>(base + kSampRefDialog), ptr) && ptr
        && SafeRead(reinterpret_cast<const char*>(ptr) + kSampDialogActive, on) && on) return true;
    return false;
}

bool GameHasFocus() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

void ReloadSnapNote(const CPed* p, int slot);

void PollManualReload(CPed* p) {
    static bool s_down = false;
    const bool down = (GetAsyncKeyState('R') & 0x8000) != 0;
    const bool pressed = down && !s_down;
    s_down = down;
    if (!pressed || !(g_policy & kPolicyManualReload)) return;

    if (!GameHasFocus() || SampTyping()) return;
    if (FrontEndMenuManager.m_bMenuActive) return;
    CPad* pad = CPad::GetPad(0);
    if (pad && pad->DisablePlayerControls) return;
    if (p->m_fHealth <= 0.0f) return;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) return;
    CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    if (wtype <= 0) return;
    CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
    if (!wi) return;

    const unsigned flags = ReadWeaponFlags(wi);
    if (!(flags & kWeaponFlagReload)) return;
    const unsigned mag = wi->m_nAmmoClip;
    if (mag <= 1) return;
    if (w->m_nState != WEAPONSTATE_READY && w->m_nState != WEAPONSTATE_FIRING) return;
    if (w->m_nAmmoInClip >= mag) return;
    if (w->m_nAmmoTotal <= w->m_nAmmoInClip) return;

    w->m_nState = WEAPONSTATE_RELOADING;
    w->m_nTimeForNextShot = CTimer::m_snTimeInMilliseconds
                          + ((flags & kWeaponFlagTwinPistol) ? 2000u : 1000u);   // GetWeaponReloadTime, bReload branch
    ReloadSnapNote(p, slot);
    Log("reload: manual (R) weapon %d, clip %u/%u, total %u", wtype, w->m_nAmmoInClip, mag, w->m_nAmmoTotal);
}

void GuardHeldClip(CPed* p) {
    static int      s_slot  = -1;
    static int      s_type  = -1;
    static unsigned s_state = 0;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) { s_slot = -1; return; }
    CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    const unsigned state = static_cast<unsigned>(w->m_nState);

    if (slot == s_slot && wtype == s_type && s_state == WEAPONSTATE_RELOADING && state != WEAPONSTATE_RELOADING) {
        const CatalogEntry* c = CatalogFor(g_equipWidx[slot]);
        if (c && c->carrier == wtype && c->clip > 0) {
            CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
            const unsigned mag = wi ? wi->m_nAmmoClip : 0;
            if (mag) {
                const unsigned want = (w->m_nAmmoTotal < mag) ? w->m_nAmmoTotal : mag;
                if (w->m_nAmmoInClip != want) {
                    static int s_fixed = 0;
                    if (s_fixed < 20) {
                        s_fixed++;
                        Log("clip: reload of weapon %d finished at %u, custom magazine %u -> set %u (total %u)",
                            wtype, w->m_nAmmoInClip, mag, want, w->m_nAmmoTotal);
                    }
                    w->m_nAmmoInClip = want;
                }
            }
        }
    }
    s_slot = slot; s_type = wtype; s_state = state;
    ClampHeldClip();
}

float HeldFireRate(int slot, int wtype) {
    const CatalogEntry* c = CatalogFor(g_equipWidx[slot]);
    if (c && c->carrier == wtype && c->rof > 0.0f) return c->rof * g_buffRof;
    if (wtype > 0 && wtype <= 46 && g_vanillaRof[wtype] > 0.0f) return g_vanillaRof[wtype] * g_buffRof;
    return g_buffRof;
}

void ApplyFireRate(CPed* p) {
    static CAnimBlendAssociation* s_touched = nullptr;   // compared, never dereferenced

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots || !p->m_pIntelligence) { s_touched = nullptr; return; }
    const int wtype = static_cast<int>(p->m_aWeapons[slot].m_eWeaponType);

    CTaskSimpleUseGun* task = p->m_pIntelligence->GetTaskUseGun();
    CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
    if (!a) { s_touched = nullptr; return; }
    if (a->m_nAnimId != kAnimIdFire && a->m_nAnimId != kAnimIdCrouchFire) return;

    const float rof = HeldFireRate(slot, wtype);
    if (rof != 1.0f) {
        a->m_fSpeed = rof;
        s_touched = a;
    } else if (s_touched == a) {
        a->m_fSpeed = 1.0f;
        s_touched = nullptr;
    }
}

bool HeldIsSemi(int slot, int wtype) {
    const CatalogEntry* c = CatalogFor(g_equipWidx[slot]);
    if (c && c->carrier == wtype) return c->semi;
    return wtype > 0 && wtype <= 46 && g_vanillaSemi[wtype];
}

bool g_semiBlocked = false;
bool g_cbugPull = false;
bool g_cbugWaiting = false;
constexpr unsigned kSemiPullMs = 300;
constexpr int kSemiShotRetries = 2;
CTask* DriveByOf(CPed* p);

void SemiThaw(CPed* p, float rate) {
    if (!p || !p->m_pRwClump) return;
    if (CAnimBlendAssociation* f = RpAnimBlendClumpGetAssociation(p->m_pRwClump, static_cast<unsigned>(kAnimIdFire))) if (f->m_fSpeed == 0.0f) f->m_fSpeed = rate;
    if (CAnimBlendAssociation* f = RpAnimBlendClumpGetAssociation(p->m_pRwClump, static_cast<unsigned>(kAnimIdCrouchFire))) if (f->m_fSpeed == 0.0f) f->m_fSpeed = rate;
}

void SemiRelease(CPed* p = nullptr, float rate = 1.0f) {
    if (!g_semiBlocked) return;
    if (CPad* pad = CPad::GetPad(0)) pad->bDisablePlayerFireWeapon = 0;
    __try { SemiThaw(p ? p : reinterpret_cast<CPed*>(LocalPed()), rate); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_semiBlocked = false;
}

void ApplySemiAuto(CPed* p) {
    static int  s_slot = -1, s_type = -1;
    static unsigned s_clip = 0;

    CPad* pad = CPad::GetPad(0);
    g_cbugWaiting = false;
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (!pad || slot < 0 || slot >= kNumWeaponSlots) { s_slot = -1; SemiRelease(p); return; }
    CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    const unsigned clip = w->m_nAmmoInClip;
    const bool fireHeld = pad->NewState.ButtonCircle != 0;     // raw button, unaffected by the switch
    if (slot != s_slot || wtype != s_type) {
        SemiRelease(p, HeldFireRate(s_slot >= 0 ? s_slot : slot, s_type > 0 ? s_type : wtype));
        s_slot = slot; s_type = wtype; s_clip = clip;
        return;
    }
    const bool shot = clip < s_clip;
    s_clip = clip;

    // Armed just short of the loop start, not weapon.dat's fire frame (Deagle 0.200 vs 0.267): crossing the fire frame fires nothing.
    static bool s_held = false, s_cbugHold = false;
    static unsigned s_pullAt = 0, s_shotAt = 0, s_shotFrame = 0, s_armedFrame = 0;
    static int s_retries = 0;
    const unsigned now = CTimer::m_snTimeInMilliseconds, frame = GameFrame();
    if (g_cbugPull) {
        g_cbugPull = false;
        if (fireHeld && g_semiBlocked) { SemiRelease(p, HeldFireRate(slot, wtype)); s_held = false; s_cbugHold = true; }
    }
    if (shot) { s_shotAt = now ? now : 1u; s_shotFrame = frame; }
    if (fireHeld && !s_held) s_pullAt = now ? now : 1u;
    s_held = fireHeld;
    if (shot || !fireHeld) s_cbugHold = false;
    g_cbugWaiting = s_cbugHold;
    // Told to fire while reloading, the task jams the gun until another is drawn.
    const bool canFire = (w->m_nState == WEAPONSTATE_READY || w->m_nState == WEAPONSTATE_FIRING) && clip > 0;
    if (shot || !canFire || (s_pullAt && now - s_pullAt > kSemiPullMs && !s_cbugHold)) { s_pullAt = 0; s_armedFrame = 0; }
    if (s_pullAt && !g_semiBlocked && !pad->bDisablePlayerFireWeapon && !p->bInVehicle && HeldIsSemi(slot, wtype) && p->m_pIntelligence) {
        CTaskSimpleUseGun* task = p->m_pIntelligence->GetTaskUseGun();
        CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
        const CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
        if (task && a && wi && (a->m_nAnimId == kAnimIdFire || a->m_nAnimId == kAnimIdCrouchFire)) {
            // Loop start, end, fire frame, then the crouched loop's; plugin-sdk types the last four as ints.
            const float* lp = &wi->m_fAnimLoopStart;
            const bool crouch = a->m_nAnimId == kAnimIdCrouchFire;
            const float loopS = lp[crouch ? 3 : 0], loopE = lp[crouch ? 4 : 1];
            const float rate = HeldFireRate(slot, wtype);
            float interval = (loopE - loopS) * 1000.0f / (rate > 0.1f ? rate : 1.0f);
            if (interval < 80.0f) interval = 80.0f;
            const float frameMs = CTimer::ms_fTimeStep * 20.0f < 10.0f ? CTimer::ms_fTimeStep * 20.0f : 10.0f;
            if (loopS > 0.01f && a->m_fBlendAmount >= 0.99f && (!s_shotAt || static_cast<float>(now - s_shotAt) + 1.5f * frameMs >= interval)) {
                const bool retry = s_armedFrame && frame > s_armedFrame && s_shotFrame <= s_armedFrame && s_retries < kSemiShotRetries;
                if (!s_armedFrame || retry) {
                    a->SetCurrentTime(loopS - 0.001f);
                    a->m_bPlaying = 1;
                    if (a->m_fSpeed < rate) a->m_fSpeed = rate;
                    // Parked on AIM (1), a gun that comes due ignores FIRE with the button up; mid-burst (2) fires.
                    if (task->m_nLastCommand == 1) task->m_nLastCommand = 2;
                    s_retries = retry ? s_retries + 1 : 0;
                    s_armedFrame = frame;
                }
                if (task->m_nNextCommand < 2) task->m_nNextCommand = 2;   // FIRE
            }
        }
    }

    if (!fireHeld || (p->bInVehicle && !DriveByOf(p)) || !HeldIsSemi(slot, wtype)) {
        SemiRelease(p, HeldFireRate(slot, wtype));
        return;
    }
    if (shot && !g_semiBlocked && !pad->bDisablePlayerFireWeapon) {
        pad->bDisablePlayerFireWeapon = 1;
        g_semiBlocked = true;
    }
    if (g_semiBlocked && p->m_pIntelligence) {
        CTaskSimpleUseGun* task = p->m_pIntelligence->GetTaskUseGun();
        CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
        // Left playing while RELOADING, or CWeapon::Update holds the reload timer at now while fire is held.
        if (a && (a->m_nAnimId == kAnimIdFire || a->m_nAnimId == kAnimIdCrouchFire))
            a->m_fSpeed = w->m_nState == WEAPONSTATE_RELOADING ? HeldFireRate(slot, wtype) : 0.0f;
    }
}

constexpr float kLoopSlack = 0.006f;

void SteadyFireRate(CPed* p) {
    static CAnimBlendAssociation* s_anim = nullptr;
    static float s_prev = 0.0f, s_owed = 0.0f;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots || !p->m_pIntelligence || p->bInVehicle) { s_anim = nullptr; return; }
    const int wtype = static_cast<int>(p->m_aWeapons[slot].m_eWeaponType);
    if (wtype < 28 || wtype > 32 || HeldIsSemi(slot, wtype)) { s_anim = nullptr; return; }

    CTaskSimpleUseGun* task = p->m_pIntelligence->GetTaskUseGun();
    CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
    const CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
    if (!a || !wi || (a->m_nAnimId != kAnimIdFire && a->m_nAnimId != kAnimIdCrouchFire)) { s_anim = nullptr; return; }
    const float* lp = &wi->m_fAnimLoopStart;
    const int k = a->m_nAnimId == kAnimIdCrouchFire ? 3 : 0;
    const float loopS = lp[k], loopE = lp[k + 1], fireT = lp[k + 2];
    if (!(loopS > 0.01f && loopE > fireT && fireT >= loopS)) { s_anim = nullptr; return; }

    float cur = a->m_fCurrentTime;
    if (a != s_anim) { s_anim = a; s_owed = -kLoopSlack; }
    else if (cur < s_prev - 0.0001f) {
        const float over = s_prev + a->fTimeStep - loopE;
        s_owed = (over >= 0.0f && over <= a->fTimeStep + 0.001f) ? s_owed + over - kLoopSlack : -kLoopSlack;
        if (s_owed < -0.03f) s_owed = -0.03f;
        if (s_owed > 0.06f) s_owed = 0.06f;
    }
    if (s_owed != 0.0f && cur < loopE) {
        float t = cur + s_owed;
        if (cur <= fireT) { if (t >= fireT - 0.0005f) t = cur; }
        else if (t < fireT + 0.001f) t = fireT + 0.001f;
        if (t > loopE) t = loopE;
        if (t != cur) { s_owed -= t - cur; a->SetCurrentTime(t); cur = t; }
    }
    s_prev = cur;
}

bool CbugGun(int wtype) { return wtype == 24 || wtype == 25 || wtype == 27; }

void CrouchGuard() {
#ifdef SPIKE_MONOLITH
    static int s_slot = -1, s_type = -1;
    static unsigned s_clip = 0, s_until = 0, s_keptAt = 0;
    static bool s_down = false, s_kept = false;
    CPed* p = LocalPed();
    CPad* pad = CPad::GetPad(0);
    const bool on = p && pad && !p->bInVehicle && servertrust::Get() == servertrust::Trusted && flags::On("no_cbug");
    const int slot = on ? static_cast<int>(p->m_nSelectedWepSlot) : -1;
    if (!on || slot < 0 || slot >= kNumWeaponSlots) { s_slot = -1; s_until = 0; s_kept = false; s_down = false; return; }
    const CWeapon& w = p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w.m_eWeaponType);
    const unsigned now = CTimer::m_snTimeInMilliseconds, clip = w.m_nAmmoInClip;
    if (slot != s_slot || wtype != s_type) { s_slot = slot; s_type = wtype; s_clip = clip; s_until = 0; s_kept = false; }
    if (clip < s_clip && CbugGun(wtype)) {
        if (const CWeaponInfo* wi = WeaponInfoForPed(p, wtype)) {
            const float* lp = &wi->m_fAnimLoopStart;
            const bool crouch = p->bIsDucking;
            const float rate = HeldFireRate(slot, wtype);
            float ms = (lp[crouch ? 4 : 1] - lp[crouch ? 3 : 0]) * 1000.0f / (rate > 0.1f ? rate : 1.0f);
            if (ms < 80.0f) ms = 80.0f;
            if (ms > 2000.0f) ms = 2000.0f;
            s_until = now + static_cast<unsigned>(ms);
        }
    }
    s_clip = clip;
    const bool down = pad->NewState.ShockButtonL != 0;
    const bool press = down && !s_down;
    s_down = down;
    if (press && CbugGun(wtype)) g_cbugPull = true;
    const bool waitShot = s_kept && g_cbugWaiting && now - s_keptAt < 2000u;
    if ((s_until && static_cast<int>(s_until - now) > 0) || waitShot) {
        if (press && !s_kept) { s_kept = true; s_keptAt = now; }
        pad->NewState.ShockButtonL = 0;
        return;
    }
    s_until = 0;
    if (s_kept) {
        s_kept = false;
        pad->NewState.ShockButtonL = 255;
        pad->OldState.ShockButtonL = 0;
    }
#endif
}

constexpr unsigned kAnimIdReload       = 226;
constexpr unsigned kAnimIdCrouchReload = 227;

void ApplyReloadBuff(CPed* p) {
    static int      s_slot  = -1;
    static int      s_type  = -1;
    static unsigned s_state = 0;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) { s_slot = -1; return; }
    CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    const unsigned state = static_cast<unsigned>(w->m_nState);
    const bool began = state == WEAPONSTATE_RELOADING
                    && !(slot == s_slot && wtype == s_type && s_state == WEAPONSTATE_RELOADING);
    s_slot = slot; s_type = wtype; s_state = state;

    if (g_buffReload >= 1.0f || state != WEAPONSTATE_RELOADING || !p->m_pRwClump) return;

    if (began) {
        const unsigned now = CTimer::m_snTimeInMilliseconds;
        if (w->m_nTimeForNextShot > now)
            w->m_nTimeForNextShot = now + static_cast<unsigned>((w->m_nTimeForNextShot - now) * g_buffReload);
    }
    const float speed = 1.0f / g_buffReload;
    for (unsigned id : { kAnimIdReload, kAnimIdCrouchReload }) {
        CAnimBlendAssociation* a = RpAnimBlendClumpGetAssociation(p->m_pRwClump, id);
        if (a) a->m_fSpeed = speed;
    }
}

void ReloadHandover(CPed* p) {
    static int   s_slot = -1, s_type = -1;
    static bool  s_on = false;
    static float s_frac = 0.0f;
    static int   s_logged = 0;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots || !p->m_pRwClump || p->bInVehicle || p->m_fHealth <= 0.0f) { s_on = false; return; }
    const CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    if (w->m_nState != WEAPONSTATE_RELOADING) { s_on = false; return; }
    if (!s_on || slot != s_slot || wtype != s_type) { s_on = true; s_slot = slot; s_type = wtype; s_frac = 0.0f; }

    CAnimBlendAssociation* stand  = RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdReload);
    CAnimBlendAssociation* crouch = RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdCrouchReload);
    if (stand && crouch) return;
    CAnimBlendAssociation* a = stand ? stand : crouch;
    if (!a || !a->m_pHierarchy || a->m_pHierarchy->m_fTotalTime <= 0.0f) return;
    const float total = a->m_pHierarchy->m_fTotalTime;
    const float frac = a->m_fCurrentTime / total;

    if (frac + 0.04f < s_frac) {
        if (s_frac < 0.9f) {
            a->SetCurrentTime(s_frac * total);
            if (s_logged < 12) {
                s_logged++;
                Log("reload: weapon %d's reload anim went back to %.2f, put back at %.2f", wtype, frac, s_frac);
            }
            return;
        }
        s_frac = frac;                           // the twin pistols' second pass
    } else if (frac > s_frac) {
        s_frac = frac;
    }

    if (a->m_fBlendDelta < 0.0f && frac < 0.9f) {
        CTaskSimpleUseGun* task = p->m_pIntelligence ? p->m_pIntelligence->GetTaskUseGun() : nullptr;
        if (!task || task->m_pAnim != a) {
            a->m_fBlendDelta = a->m_fBlendAmount < 1.0f ? 8.0f : 0.0f;
            if (s_logged < 12) {
                s_logged++;
                Log("reload: weapon %d's reload anim kept on at %.2f (blend %.2f) -- %s", wtype, frac, a->m_fBlendAmount,
                    task ? "the aim took over" : "no gun task");
            }
        }
    }
}

constexpr unsigned kReloadStuckMs = 3500, kReloadAgainMs = 2500, kReloadUnjamMs = 400;

void ReloadWatch(CPed* p) {
    static int      s_slot = -1, s_type = -1, s_again = 0, s_logged = 0;
    static unsigned s_began = 0, s_ended = 0, s_clip = 0xFFFFFFFFu, s_endClip = 0xFFFFFFFFu;
    static bool     s_on = false;
    static float    s_best = 0.0f;

    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) { s_on = false; s_again = 0; return; }
    CWeapon* w = &p->m_aWeapons[slot];
    const int wtype = static_cast<int>(w->m_eWeaponType);
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    const bool same = slot == s_slot && wtype == s_type;
    if (w->m_nState != WEAPONSTATE_RELOADING) {
        if (s_on && same) { s_ended = now; s_endClip = w->m_nAmmoInClip; }
        if (!same) s_again = 0;
        s_on = false;
        return;
    }

    const auto say = [&](const char* what) {
        if (s_logged >= 40) return;
        s_logged++;
        CPad* pad = CPad::GetPad(0);
        CTaskSimpleUseGun* task = p->m_pIntelligence ? p->m_pIntelligence->GetTaskUseGun() : nullptr;
        CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
        CAnimBlendAssociation* r = p->m_pRwClump ? RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdReload) : nullptr;
        if (!r && p->m_pRwClump) r = RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdCrouchReload);
        const CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
        Log("reload watch: weapon %d (widx %d) %s: clip %u, total %u, mag %u, fire %d, no-fire flag %d, task %d (cmd %d/%d, anim %d), reload anim %s %.2f, timer %+d ms, fps %.0f",
            wtype, g_equipWidx[slot], what, w->m_nAmmoInClip, w->m_nAmmoTotal, wi ? wi->m_nAmmoClip : 0,
            pad ? pad->NewState.ButtonCircle != 0 : -1, pad ? pad->bDisablePlayerFireWeapon != 0 : -1,
            task != nullptr, task ? task->m_nLastCommand : -1, task ? task->m_nNextCommand : -1, a ? a->m_nAnimId : -1,
            r ? "at" : "none", r && r->m_pHierarchy && r->m_pHierarchy->m_fTotalTime > 0.0f ? r->m_fCurrentTime / r->m_pHierarchy->m_fTotalTime : 0.0f,
            static_cast<int>(w->m_nTimeForNextShot - now), CTimer::ms_fTimeStep > 0.0f ? 50.0f / CTimer::ms_fTimeStep : 0.0f);
    };
    const auto finish = [&](const char* why) {
        say(why);
        const CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
        const unsigned mag = wi ? wi->m_nAmmoClip : 0;
        if (mag && w->m_nAmmoTotal > 0) {
            w->m_nAmmoInClip = w->m_nAmmoTotal < mag ? w->m_nAmmoTotal : mag;
            w->m_nState = WEAPONSTATE_READY;
            w->m_nTimeForNextShot = now;
        }
        s_on = false; s_again = 0;
    };

    if (s_on && same && p->m_pRwClump) {
        CAnimBlendAssociation* r = RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdReload);
        if (!r) r = RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdCrouchReload);
        if (r && r->m_pHierarchy && r->m_pHierarchy->m_fTotalTime > 0.0f && r->m_fCurrentTime / r->m_pHierarchy->m_fTotalTime > s_best)
            s_best = r->m_fCurrentTime / r->m_pHierarchy->m_fTotalTime;
    }

    if (!s_on || !same) {
        const bool again = same && w->m_nAmmoInClip == s_clip && s_endClip == s_clip && now - s_ended < kReloadAgainMs;
        s_again = again ? s_again + 1 : 0;
        s_on = true; s_slot = slot; s_type = wtype; s_began = now; s_clip = w->m_nAmmoInClip; s_best = 0.0f;
        if (s_again >= 2)      finish("third reload in a row with nothing put in, finished");
        else if (s_again == 1) say("reloading again, the last one put nothing in");
    } else if (now - s_began > kReloadStuckMs && !p->bInVehicle) {
        finish("still reloading after 3.5 s, finished");
    } else if (s_best >= 0.9f && now > w->m_nTimeForNextShot && !p->bInVehicle
               && !(ReadWeaponFlags(WeaponInfoForPed(p, wtype)) & kWeaponFlagTwinPistol)) {
        finish("the reload anim played through and the game didn't end it, finished");
    } else if (now - s_began > kReloadUnjamMs && !p->bInVehicle && p->m_pIntelligence && p->m_pRwClump) {
        CTaskSimpleUseGun* task = p->m_pIntelligence->GetTaskUseGun();
        CAnimBlendAssociation* a = task ? task->m_pAnim : nullptr;
        if (a && (a->m_nAnimId == kAnimIdFire || a->m_nAnimId == kAnimIdCrouchFire)
            && (task->m_nLastCommand == 2 || task->m_nLastCommand == 3) && task->m_nNextCommand == 4
            && !RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdReload)
            && !RpAnimBlendClumpGetAssociation(p->m_pRwClump, kAnimIdCrouchReload)) {
            say("the fire anim was in the reload's way, cleared");
            reinterpret_cast<void(__thiscall*)(CTaskSimpleUseGun*, CPed*)>(kFnUseGunClearAnim)(task, p);
        }
    }
}

constexpr int kMaxBinds = 32;
constexpr uint8_t kModShift = 1, kModCtrl = 2, kModAlt = 4;
uint8_t g_bindMode  = 0;
uint8_t g_bindVk[kMaxBinds] = {};
uint8_t g_bindMods[kMaxBinds] = {};
int     g_bindCount = 0;
bool    g_bindDown[kMaxBinds] = {};
bool    g_bindCapture = false;
bool    g_capAny = false;
int     g_capMod = 0;
bool    g_capDown[256] = {};

bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool CapturableKey(int vk) {
    return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')
        || (vk >= VK_F1 && vk <= VK_F12) || (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        || vk == VK_XBUTTON1 || vk == VK_XBUTTON2 || vk == VK_ESCAPE;
}

bool AnyCapturableKey(int vk) {
    return vk > 0 && vk < 255 && vk != VK_SHIFT && vk != VK_CONTROL && vk != VK_MENU;
}

uint8_t ModOf(int vk) {
    switch (vk) {
    case VK_LSHIFT:   case VK_RSHIFT:   return kModShift;
    case VK_LCONTROL: case VK_RCONTROL: return kModCtrl;
    case VK_LMENU:    case VK_RMENU:    return kModAlt;
    }
    return 0;
}

uint8_t HeldMods(int self) {
    uint8_t m = 0;
    if (KeyDown(VK_LSHIFT) || KeyDown(VK_RSHIFT))     m |= kModShift;
    if (KeyDown(VK_LCONTROL) || KeyDown(VK_RCONTROL)) m |= kModCtrl;
    if (KeyDown(VK_LMENU) || KeyDown(VK_RMENU))       m |= kModAlt;
    return m & ~ModOf(self);
}

bool BindAckAllowed() {
    static DWORD s_window = 0;
    static int   s_sent   = 0;
    const DWORD now = GetTickCount();
    if (now - s_window >= 1000) { s_window = now; s_sent = 0; }
    if (s_sent >= 8) return false;
    s_sent++;
    return true;
}

void DoBinds(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    if (off + 2 > n) { ReplyVer(g_host->wireVer, op, kAckFail, "binds: truncated"); return; }
    const uint8_t mode  = d[off++];
    const uint8_t count = d[off++];

    if (mode == 2 || mode == 4) {
        g_capAny = (mode == 4);
        g_capMod = 0;
        for (int vk = 1; vk < 256; vk++) g_capDown[vk] = (g_capAny ? AnyCapturableKey(vk) : CapturableKey(vk)) && KeyDown(vk);
        g_bindCapture = true;
        Log("binds: capturing the next key%s", g_capAny ? " (any key, with modifiers)" : "");
        return;
    }
    const size_t width = (mode == 3) ? 2 : 1;
    if (mode > 3 || count > kMaxBinds || off + count * width > n) {
        ReplyVer(g_host->wireVer, op, kAckFail, "binds: bad mode %u / %u keys", mode, count);
        return;
    }

    g_bindCapture = false;
    g_bindCount   = (mode == 1 || mode == 3) ? count : 0;
    for (int i = 0; i < g_bindCount; i++) {
        const uint8_t vk = d[off + i * width];
        g_bindVk[i]   = (vk > 0 && vk < 255) ? vk : 0;
        g_bindMods[i] = (mode == 3) ? (d[off + i * width + 1] & 7) : 0;
        g_bindDown[i] = g_bindVk[i] && KeyDown(g_bindVk[i]);
    }
    g_bindMode = (g_bindCount > 0) ? 1 : 0;
    ReplyVer(g_host->wireVer, op, 3, "%d", g_bindCount);
}

void CaptureDone(int vk, int mods) {
    g_bindCapture = false;
    for (int i = 0; i < g_bindCount; i++) g_bindDown[i] = g_bindVk[i] && KeyDown(g_bindVk[i]);
    if (g_capAny) ReplyVer(g_host->wireVer, 14, 2, "%d %d", vk, mods);
    else          ReplyVer(g_host->wireVer, 14, 2, "%d", vk);
}

void PollBinds() {
    if (!g_bindCapture && g_bindMode != 1) return;

    const bool blocked = !GameHasFocus() || SampTyping();

    if (g_bindCapture) {
        for (int vk = 1; vk < 256; vk++) {
            if (!(g_capAny ? AnyCapturableKey(vk) : CapturableKey(vk))) continue;
            const SHORT s = GetAsyncKeyState(vk);
            const bool down = (s & 0x8000) != 0;
            const bool was = g_capDown[vk];
            const bool fresh = !was && (down || (s & 1));
            g_capDown[vk] = down;
            if (blocked) continue;
            if (g_capAny && ModOf(vk)) {
                if (fresh && !down) { CaptureDone(vk, 0); return; }
                if (fresh) { if (!g_capMod) g_capMod = vk; continue; }
                if (vk == g_capMod && was && !down) { CaptureDone(vk, 0); return; }
                continue;
            }
            if (!fresh) continue;
            CaptureDone(vk, g_capAny ? HeldMods(vk) : 0);
            return;
        }
        return;
    }

    const bool noPress = blocked || FrontEndMenuManager.m_bMenuActive;
    for (int i = 0; i < g_bindCount; i++) {
        const int vk = g_bindVk[i];
        if (!vk) continue;
        const bool down = KeyDown(vk);
        const bool fresh = down && !g_bindDown[i];
        g_bindDown[i] = down;
        if (!fresh || noPress) continue;

        bool first = true;
        for (int k = 0; k < i && first; k++) first = (g_bindVk[k] != vk);
        if (!first) continue;

        const uint8_t held = HeldMods(vk);
        int pick = -1, plain = -1;
        for (int j = i; j < g_bindCount; j++) {
            if (g_bindVk[j] != vk) continue;
            if (g_bindMods[j] == held) { pick = j; break; }
            if (g_bindMods[j] == 0 && plain < 0) plain = j;
        }
        if (pick < 0) pick = plain;
        if (pick >= 0 && BindAckAllowed()) ReplyVer(g_host->wireVer, 14, 1, "%d", pick);
    }
}

void AimTrackShots(CPed* p);
void CarAimTick(CPed* p);
void RemoteGunsTick();
void LocalGunTick(CPed* p);
void GunAnimTick();
void BodyKickTick();
void HandIkTick();
void CustomAnimsTick();
void HitboxTick();

void FrameTick(CPed* p) {
    static unsigned s_frame = 0xFFFFFFFFu;
    const unsigned frame = GameFrame();
    if (frame == s_frame) return;
    s_frame = frame;

    __try { PollBinds();         } __except (EXCEPTION_EXECUTE_HANDLER) {}
#ifdef SPIKE_MONOLITH
    __try { click::Frame();      } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { uitex::Tick();       } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
    __try { PollManualReload(p); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { GuardHeldClip(p);    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ApplyFireRate(p);    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ApplySemiAuto(p);    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { SteadyFireRate(p);   } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ApplyReloadBuff(p);  } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ReloadHandover(p);   } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ReloadWatch(p);      } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { AimTrackShots(p);    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { CarAimTick(p);       } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { RemoteGunsTick();    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { LocalGunTick(p);     } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { GunAnimTick();       } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { HitboxTick();        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    CustomAnimsTick();
}
