constexpr int   kTraceMax       = 96;
constexpr int   kPelletsShown   = 9;
constexpr int   kRpcBuckshot    = 216;
constexpr float kPelletBack     = 0.5f;     // m, the muzzle can be inside the target
constexpr float kPelletOver     = 3.0f;     // m, past where the centre line stopped (a body's front surface)
constexpr float kPelletWidth    = 0.93f;    // 00 buck, 8.4 mm
constexpr float kPelletFade     = 0.6f;
constexpr float kTraceSpeed     = 0.26f;    // m per game ms
constexpr float kTraceLen       = 4.0f;     // m
constexpr float kTraceMaxDist   = 350.0f;
struct Tracer { float a[3], dir[3], dist, len, wide, fade; unsigned born; bool on; };
Tracer   g_traces[kTraceMax];
int      g_traceNext = 0;
struct TraceShooter { void* who; unsigned at; };
TraceShooter g_traceShooter[16];
unsigned g_traceLogged = 0, g_traceLoggedMine = 0;

RwFrame* FindGunflashCB(RwFrame* f, void* data) {
    RwFrame** found = static_cast<RwFrame**>(data);
    if (*found) return nullptr;
    const char* name = GetFrameNodeName(f);
    if (name && !_stricmp(name, "gunflash")) { *found = f; return nullptr; }
    RwFrameForAllChildren(f, FindGunflashCB, data);
    return f;
}

bool MuzzleOf(CPed* ped, int weaponType, const float* from, float out[3]) {
    CWeaponInfo* wi = nullptr;
    __try { wi = CWeaponInfo::GetWeaponInfo(static_cast<eWeaponType>(weaponType), 1); } __except (EXCEPTION_EXECUTE_HANDLER) { wi = nullptr; }
    if (!wi || !ped->bCalledPreRender) return false;
    const CWeaponInfo* cur = WeaponInfoForPed(ped, weaponType);
    const bool pair = cur && cur->m_nFlags.bTwinPistol;
    if (!pair && ped->m_pWeaponObject) {
        RwFrame* flash = nullptr;
        if (RwFrame* root = RpClumpGetFrame(reinterpret_cast<RpClump*>(ped->m_pWeaponObject))) RwFrameForAllChildren(root, FindGunflashCB, &flash);
        if (flash) {
            if (const RwMatrix* m = RwFrameGetLTM(flash)) {
                const CVector& c = ped->GetPosition();
                const float qx = m->pos.x - c.x, qy = m->pos.y - c.y, qz = m->pos.z - c.z;
                if (qx * qx + qy * qy + qz * qz <= 9.0f) { out[0] = m->pos.x; out[1] = m->pos.y; out[2] = m->pos.z; return true; }
            }
        }
    }
    RwV3d r = { wi->m_vecFireOffset.x, wi->m_vecFireOffset.y, wi->m_vecFireOffset.z }, l = r;
    ped->GetTransformedBonePosition(r, 24, false);   // BONE_R_HAND
    ped->GetTransformedBonePosition(l, 34, false);   // BONE_L_HAND
    auto d2 = [from](const RwV3d& v) { const float x = v.x - from[0], y = v.y - from[1], z = v.z - from[2]; return x * x + y * y + z * z; };
    const RwV3d& m = (pair && d2(l) + 0.25f < d2(r)) ? l : r;
    const CVector& p = ped->GetPosition();
    const float px = m.x - p.x, py = m.y - p.y, pz = m.z - p.z;
    if (px * px + py * py + pz * pz > 9.0f) return false;
    out[0] = m.x; out[1] = m.y; out[2] = m.z;
    return true;
}

constexpr uint8_t kCaliberOfGun[12] = { 114, 114, 127,  185, 185, 185,  90, 90,  76, 56,  90,  76 };   // guns 22..33, calibre in mm x 10

float TraceWidthOf(CPed* ped, int weaponType) {
    int cal = 0;
    if (ped) {
        const int widx = WidxForPed(ped);
        if (widx > 0 && widx < 256) cal = g_caliberWidx[widx];
    }
    if (!cal && weaponType >= 22 && weaponType <= 33) cal = kCaliberOfGun[weaponType - 22];
    return cal ? static_cast<float>(cal) / 90.0f : 1.0f;
}

float PelletSpreadOf(CPed* shooter, int weaponType) {
    float s = 0.0f;
    if (CWeaponInfo* wi = WeaponInfoForPed(shooter, weaponType)) {
        __try { s = wi->m_fSpread; } __except (EXCEPTION_EXECUTE_HANDLER) { s = 0.0f; }
    }
    if (s > 0.0f && s <= 0.5f) return s;
    return weaponType == 26 ? 0.065f : (weaponType == 27 ? 0.042f : 0.038f);
}

struct PelletHit { int pid; int n; uint8_t part[kPelletsShown]; };

void SendBuckshot(int weaponType, const PelletHit* hits, int nh) {
    void* rak = g_host ? g_host->RakClient() : nullptr;
    if (!rak || nh <= 0) return;
    void* fn = nullptr;
    __try { fn = (*reinterpret_cast<void***>(rak))[25]; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!fn) return;
    struct RakBitStream {
        int numberOfBitsUsed; int numberOfBitsAllocated; int readOffset;
        uint8_t* data; bool copyData; uint8_t stackData[96];
    } bs{};
    uint8_t* d = bs.stackData;
    size_t n = 0;
    d[n++] = 1;
    d[n++] = static_cast<uint8_t>(weaponType);
    d[n++] = static_cast<uint8_t>(nh);
    for (int i = 0; i < nh; i++) {
        d[n++] = static_cast<uint8_t>(hits[i].pid & 0xFF);
        d[n++] = static_cast<uint8_t>((hits[i].pid >> 8) & 0xFF);
        d[n++] = static_cast<uint8_t>(hits[i].n);
        for (int k = 0; k < hits[i].n; k++) d[n++] = hits[i].part[k];
    }
    bs.numberOfBitsUsed      = static_cast<int>(n * 8);
    bs.numberOfBitsAllocated = static_cast<int>(sizeof(bs.stackData) * 8);
    bs.data                  = bs.stackData;
    bs.copyData              = true;
    typedef bool(__thiscall* RpcFn)(void*, int*, void*, int, int, char, bool);
    int id = kRpcBuckshot;
    __try { reinterpret_cast<RpcFn>(fn)(rak, &id, &bs, 1, 9, 2, false); }   // HIGH_PRIORITY, RELIABLE_ORDERED, channel 2
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("buckshot: RPC send faulted"); }
}

void PelletImpact(CColPoint& cp) {
    __try {
        if (!TheCamera.IsSphereVisible(cp.m_vecPoint, 1.0f)) return;
        const float dn = *reinterpret_cast<const float*>(kDNBalance);
        const uint8_t lit = ColByte(&cp, kColLightingB);
        const float day = static_cast<float>(lit & 0x0F), night = static_cast<float>(lit >> 4);
        const float light = (day + (night - day) * dn) * 0.5f / 15.0f;
        reinterpret_cast<void(__thiscall*)(void*, CVector*, CVector*, int, int, float)>(kFnFxAddBulletImpact)(
            reinterpret_cast<void*>(kFx), &cp.m_vecPoint, &cp.m_vecNormal, ColByte(&cp, kColSurfaceB), 2, light);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void AddPelletTraces(const float* a, float dx, float dy, float dz, float dist, CPed* shooter, unsigned now, int weaponType, bool draw) {
    const float len = dist > kTraceMaxDist ? kTraceMaxDist : dist;
    const float spread = PelletSpreadOf(shooter, weaponType);
    const bool real = (g_fxFlags & kFxBuckshot) && shooter && shooter == reinterpret_cast<CPed*>(LocalPed());
    PelletHit hits[kPelletsShown];
    int nh = 0;
    float rx = dy, ry = -dx, rz = 0.0f;
    float rl = std::sqrt(rx * rx + ry * ry);
    if (rl < 1e-3f) { rx = 1.0f; ry = 0.0f; rl = 1.0f; }
    rx /= rl; ry /= rl;
    const float ux = ry * dz - rz * dy, uy = rz * dx - rx * dz, uz = rx * dy - ry * dx;
    CEntity* const ignore = CWorld::pIgnoreEntity;
    for (int i = 0; i < kPelletsShown; i++) {
        const float ang = static_cast<float>(std::rand()) / RAND_MAX * 6.2831853f;
        const float off = spread * std::sqrt(static_cast<float>(std::rand()) / RAND_MAX);
        const float ca = std::cos(ang) * off, sa = std::sin(ang) * off;
        float px = dx + rx * ca + ux * sa, py = dy + ry * ca + uy * sa, pz = dz + rz * ca + uz * sa;
        const float pl = std::sqrt(px * px + py * py + pz * pz);
        px /= pl; py /= pl; pz /= pl;
        float reach = len;
        const float cast = len + kPelletOver;
        CVector src(a[0] - px * kPelletBack, a[1] - py * kPelletBack, a[2] - pz * kPelletBack), dst(a[0] + px * cast, a[1] + py * cast, a[2] + pz * cast);
        CColPoint cp;
        CEntity* hit = nullptr;
        CWorld::pIgnoreEntity = shooter;
        const bool bikers = CWorld::bIncludeBikers;
        CWorld::bIncludeBikers = true;
        const bool any = CWorld::ProcessLineOfSight(src, dst, cp, hit, true, true, true, true, true, false, false, true);
        CWorld::bIncludeBikers = bikers;
        if (any) {
            const float hx = cp.m_vecPoint.x - a[0], hy = cp.m_vecPoint.y - a[1], hz = cp.m_vecPoint.z - a[2];
            reach = std::sqrt(hx * hx + hy * hy + hz * hz);
            if (!hit || hit->m_nType != 3) PelletImpact(cp);
            if (real && hit) {
                CEntity* victim = hit;
                bool occupant = false;
                if (victim->m_nType == 2) {                 // SA's test for a hit going through a car to someone inside
                    typedef bool(__cdecl* OccFn)(CEntity**, CColPoint*, int, const CVector*, const CVector*);
                    occupant = reinterpret_cast<OccFn>(kFnShootingVehicleOccupant)(&victim, &cp, weaponType, &src, &dst) && victim != hit;
                }
                if (victim && victim->m_nType == 3 && victim != shooter) {
                    const int pid = PlayerIdForPed(victim);
                    if (pid >= 0) {
                        int part = ColByte(&cp, kColPieceB);
                        if (part < 3 || part > 9) part = occupant ? 9 : 3;
                        int h = 0;
                        while (h < nh && hits[h].pid != pid) h++;
                        if (h == nh) { hits[nh].pid = pid; hits[nh].n = 0; nh++; }
                        hits[h].part[hits[h].n++] = static_cast<uint8_t>(part);
                    }
                }
            }
        }
        if (!draw || reach < 1.2f) continue;
        Tracer& t = g_traces[g_traceNext];
        g_traceNext = (g_traceNext + 1) % kTraceMax;
        t.a[0] = a[0]; t.a[1] = a[1]; t.a[2] = a[2];
        t.dir[0] = px; t.dir[1] = py; t.dir[2] = pz;
        t.dist = reach;
        t.len  = std::min(kTraceLen, reach * 0.45f);
        t.wide = kPelletWidth;
        t.fade = kPelletFade;
        t.born = now;
        t.on   = true;
    }
    CWorld::pIgnoreEntity = ignore;
    if (nh) SendBuckshot(weaponType, hits, nh);
}

void OnBulletTrace(const float* from, const float* to, int weaponType, void* firedBy) {
    if (!(g_fxFlags & kFxTracers) || !from || !to) return;
    if (weaponType < 22 || weaponType > 33) return;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    if (weaponType >= 25 && weaponType <= 27) {        // a shotgun's pellets arrive together, one streak per shot
        TraceShooter* slot = nullptr;
        for (TraceShooter& t : g_traceShooter) {
            if (t.who == firedBy) { slot = &t; break; }
            if (!slot || t.at < slot->at) slot = &t;
        }
        if (slot->who == firedBy && now - slot->at < 60u) return;
        slot->who = firedBy; slot->at = now;
    }
    static uint32_t s_traceRng = 0;
    if (!s_traceRng) s_traceRng = GetTickCount() | 1u;
    s_traceRng = s_traceRng * 1664525u + 1013904223u;
    const bool draw = (s_traceRng >> 16) % 100u < g_traceChance;
    if (!draw && !(weaponType >= 25 && weaponType <= 27)) return;
    float a[3] = { from[0], from[1], from[2] };
    CPed* const shooter = PedIfValid(firedBy);
    if (CPed* ped = shooter) {
        float m[3];
        if (MuzzleOf(ped, weaponType, from, m)) { a[0] = m[0]; a[1] = m[1]; a[2] = m[2]; }
    }
    const bool shotgun = weaponType >= 25 && weaponType <= 27;
    float dx = to[0] - a[0], dy = to[1] - a[1], dz = to[2] - a[2];
    if (shotgun && dx * (to[0] - from[0]) + dy * (to[1] - from[1]) + dz * (to[2] - from[2]) <= 0.0f) {
        dx = to[0] - from[0]; dy = to[1] - from[1]; dz = to[2] - from[2];
    }
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < (shotgun ? 0.01f : 1.2f)) return;
    const bool mine = firedBy == reinterpret_cast<void*>(LocalPed());
    if (mine ? g_traceLoggedMine < 6 : g_traceLogged < 6) {
        (mine ? g_traceLoggedMine : g_traceLogged)++;
        const float sx = a[0] - from[0], sy = a[1] - from[1], sz = a[2] - from[2];
        Log("tracers: %s gun %d, %.1f m, width x%.2f, start moved %.2f m to the muzzle (%.2f %.2f %.2f -> %.2f %.2f %.2f)", mine ? "mine" : "other", weaponType, dist,
            TraceWidthOf(shooter, weaponType), std::sqrt(sx * sx + sy * sy + sz * sz), a[0], a[1], a[2], to[0], to[1], to[2]);
    }
    if (weaponType >= 25 && weaponType <= 27) {
        AddPelletTraces(a, dx / dist, dy / dist, dz / dist, dist, shooter, now, weaponType, draw);
        return;
    }
    Tracer& t = g_traces[g_traceNext];
    g_traceNext = (g_traceNext + 1) % kTraceMax;
    const float use = dist > kTraceMaxDist ? kTraceMaxDist : dist;
    t.a[0] = a[0]; t.a[1] = a[1]; t.a[2] = a[2];
    t.dir[0] = dx / dist; t.dir[1] = dy / dist; t.dir[2] = dz / dist;
    t.dist = use;
    t.len  = std::min(kTraceLen, use * 0.45f);
    t.wide = TraceWidthOf(shooter, weaponType);
    t.fade = 1.0f;
    t.born = now;
    t.on   = true;
}

void TraceRibbon(const float* T, const float* H, const float* side, float w, uint8_t r, uint8_t g, uint8_t b, uint8_t aHead, uint8_t aTail) {
    RwIm3DVertex v[6];
    RwIm3DVertexSetPos(&v[0], T[0], T[1], T[2]);                                           RwIm3DVertexSetRGBA(&v[0], r, g, b, aTail);
    RwIm3DVertexSetPos(&v[1], H[0], H[1], H[2]);                                           RwIm3DVertexSetRGBA(&v[1], r, g, b, aHead);
    RwIm3DVertexSetPos(&v[2], T[0] + side[0] * w, T[1] + side[1] * w, T[2] + side[2] * w); RwIm3DVertexSetRGBA(&v[2], r, g, b, 0);
    RwIm3DVertexSetPos(&v[3], H[0] + side[0] * w, H[1] + side[1] * w, H[2] + side[2] * w); RwIm3DVertexSetRGBA(&v[3], r, g, b, 0);
    RwIm3DVertexSetPos(&v[4], T[0] - side[0] * w, T[1] - side[1] * w, T[2] - side[2] * w); RwIm3DVertexSetRGBA(&v[4], r, g, b, 0);
    RwIm3DVertexSetPos(&v[5], H[0] - side[0] * w, H[1] - side[1] * w, H[2] - side[2] * w); RwIm3DVertexSetRGBA(&v[5], r, g, b, 0);
    static RwImVertexIndex idx[12] = { 0, 1, 3,  0, 3, 2,  0, 5, 1,  0, 4, 5 };
    if (RwIm3DTransform(v, 6, nullptr, rwIM3D_VERTEXXYZ | rwIM3D_VERTEXRGBA)) {
        RwIm3DRenderIndexedPrimitive(rwPRIMTYPETRILIST, idx, 12);
        RwIm3DEnd();
    }
}

void OnRenderTraces() {
    if (!(g_fxFlags & kFxTracers)) return;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    // The RW camera's frame, not TheCamera's: they differ under a script or tool camera.
    CVector cam = TheCamera.GetPosition();
    if (TheCamera.m_pRwCamera) {
        if (RwFrame* f = RwCameraGetFrame(TheCamera.m_pRwCamera)) {
            if (const RwMatrix* m = RwFrameGetLTM(f)) cam = CVector(m->pos.x, m->pos.y, m->pos.z);
        }
    }
    bool states = false;
    unsigned drawn = 0;
    for (Tracer& t : g_traces) {
        if (!t.on) continue;
        const float travel = static_cast<float>(now - t.born) * kTraceSpeed;
        const float head = travel < t.dist ? travel : t.dist;
        const float tail = travel - t.len > 0.0f ? travel - t.len : 0.0f;
        if (tail >= t.dist || now - t.born > 3000u) { t.on = false; continue; }
        if (head - tail < 0.05f) continue;
        const float H[3] = { t.a[0] + t.dir[0] * head, t.a[1] + t.dir[1] * head, t.a[2] + t.dir[2] * head };
        const float T[3] = { t.a[0] + t.dir[0] * tail, t.a[1] + t.dir[1] * tail, t.a[2] + t.dir[2] * tail };
        const float vx = (H[0] + T[0]) * 0.5f - cam.x, vy = (H[1] + T[1]) * 0.5f - cam.y, vz = (H[2] + T[2]) * 0.5f - cam.z;
        const float dc = std::sqrt(vx * vx + vy * vy + vz * vz);
        float side[3] = { t.dir[1] * vz - t.dir[2] * vy, t.dir[2] * vx - t.dir[0] * vz, t.dir[0] * vy - t.dir[1] * vx };
        const float sl = std::sqrt(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]);
        if (sl < 1e-4f || dc < 0.3f) continue;
        side[0] /= sl; side[1] /= sl; side[2] /= sl;
        const float grow = std::min(1.0f, head / 4.0f);
        const uint8_t aCore = static_cast<uint8_t>(255.0f * grow * t.fade), aGlow = static_cast<uint8_t>(115.0f * grow * t.fade);
        if (!states) {
            states = true;
            RwRenderStateSet(rwRENDERSTATEZWRITEENABLE,      reinterpret_cast<void*>(FALSE));
            RwRenderStateSet(rwRENDERSTATEZTESTENABLE,       reinterpret_cast<void*>(TRUE));
            RwRenderStateSet(rwRENDERSTATESRCBLEND,          reinterpret_cast<void*>(rwBLENDSRCALPHA));
            RwRenderStateSet(rwRENDERSTATEDESTBLEND,         reinterpret_cast<void*>(rwBLENDONE));
            RwRenderStateSet(rwRENDERSTATECULLMODE,          reinterpret_cast<void*>(rwCULLMODECULLNONE));
            RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, reinterpret_cast<void*>(TRUE));
            RwRenderStateSet(rwRENDERSTATETEXTURERASTER,     nullptr);
        }
        const float core = std::max(0.011f, dc * 0.0017f) * t.wide, glow = std::max(0.045f, dc * 0.0055f) * t.wide;
        TraceRibbon(T, H, side, glow, 255, 165,  60, aGlow, 0);
        TraceRibbon(T, H, side, core, 255, 242, 205, aCore, 0);
        drawn++;
    }
    static unsigned s_drawnLog = 0;
    if (drawn && !s_drawnLog) { s_drawnLog = 1; Log("tracers: first streak drawn"); }
    if (states) {
        RwRenderStateSet(rwRENDERSTATEZWRITEENABLE,      reinterpret_cast<void*>(TRUE));
        RwRenderStateSet(rwRENDERSTATESRCBLEND,          reinterpret_cast<void*>(rwBLENDSRCALPHA));
        RwRenderStateSet(rwRENDERSTATEDESTBLEND,         reinterpret_cast<void*>(rwBLENDINVSRCALPHA));
        RwRenderStateSet(rwRENDERSTATECULLMODE,          reinterpret_cast<void*>(rwCULLMODECULLBACK));
        RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, reinterpret_cast<void*>(FALSE));
    }
}
