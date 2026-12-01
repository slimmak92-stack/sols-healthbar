constexpr int kTaskGangDriveBy = 1022;
constexpr unsigned kCarAimWaitMs = 400;

CTask* DriveByOf(CPed* p) {
    if (!p || !p->m_pIntelligence) return nullptr;
    CTask* t = p->m_pIntelligence->m_TaskMgr.m_aPrimaryTasks[3];   // TASK_PRIMARY_PRIMARY
    return (t && static_cast<int>(t->GetId()) == kTaskGangDriveBy) ? t : nullptr;
}

bool CarGunOk(int type, bool driver) {
    if (driver) return false;
    switch (type) {
        case 22: case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 31: case 32: case 33: return true;
    }
    return false;
}

int CarGunSlot(CPed* p, bool driver) {
    const int cur = static_cast<int>(p->m_nSelectedWepSlot);
    if (cur >= 0 && cur < kNumWeaponSlots && CarGunOk(static_cast<int>(p->m_aWeapons[cur].m_eWeaponType), driver)) return cur;
    for (int slot : { 4, 2, 5, 3, 6 }) {
        const CWeapon& w = p->m_aWeapons[slot];
        if (CarGunOk(static_cast<int>(w.m_eWeaponType), driver) && w.m_nAmmoTotal > 0) return slot;
    }
    return -1;
}

bool NoCarGun(CPed* p, CPad* pad) { return p->m_fHealth <= 0.0f || (pad && pad->DisablePlayerControls); }

void OnPadsUpdated() {
    CPed* p = reinterpret_cast<CPed*>(LocalPed());
    if (!p || !p->bInVehicle || !p->m_pVehicle) return;
    CPad* pad = CPad::GetPad(0);
    if (!pad) return;
    if (NoCarGun(p, pad)) { pad->NewState.ButtonCircle = 0; return; }
    if (p->m_pVehicle->m_pDriver != p) { if (AimOn()) pad->NewState.ShockButtonL = 0; return; }
    if (*reinterpret_cast<const volatile uint8_t*>(kFnDoDriveByShootings) == 0xE9) return;
    const unsigned sub = p->m_pVehicle->m_nVehicleSubClass;
    const int wslot = static_cast<int>(p->m_nSelectedWepSlot);
    const int wtype = (wslot >= 0 && wslot < kNumWeaponSlots) ? static_cast<int>(p->m_aWeapons[wslot].m_eWeaponType) : 0;
    const bool gunOut = wtype >= 22 && wtype <= 38;
    if (sub == VEHICLE_BIKE || sub == VEHICLE_BMX || gunOut) pad->NewState.ButtonCircle = 0;
}

void GiveDriveBy(CPed* p) {
    void* mem = CTask::operator new(0x44);
    if (!mem) return;
    // CTaskSimpleGangDriveBy(target, target point, abort range, fire %, style 8 = every direction, seat RHS)
    reinterpret_cast<void(__thiscall*)(void*, CEntity*, const CVector*, float, int, int, int)>(kFnGangDriveByCtor)(mem, nullptr, nullptr, 100.0f, 100, 8, 0);
    alignas(8) unsigned char ev[0x20] = {};
    reinterpret_cast<void(__thiscall*)(void*, int, CTask*, int)>(kFnScriptCommandEventCtor)(ev, 3, static_cast<CTask*>(mem), 0);   // CEventScriptCommand
    reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kFnEventGroupAdd)(&p->m_pIntelligence->m_eventGroup, ev, 0);   // CEventGroup::Add keeps a clone
    reinterpret_cast<void(__thiscall*)(void*)>(kFnScriptCommandEventDtor)(ev);   // and this frees the task
}

constexpr unsigned short kAnimBlendAutoRemove = 0x4;
constexpr float kGangAimAt = 0.2667f;   // 0x8D2E7C

struct PoseSet {
    int   group = -1, n = 0, ids[4] = {};
    float w[4] = {};
};
PoseSet g_seatPose;

CAnimBlendAssociation* FindAnim(RpClump* c, int group, int id) {
    for (CAnimBlendAssociation* a = RpAnimBlendClumpGetFirstAssociation(c); a; a = RpAnimBlendGetNextAssociation(a))
        if (a->m_nAnimGroup == group && a->m_nAnimId == id) return a;
    return nullptr;
}

void PoseDrop(CPed* p, PoseSet& ps) {
    if (ps.group >= 0 && p && p->m_pRwClump)
        for (int i = 0; i < ps.n; i++)
            if (CAnimBlendAssociation* a = FindAnim(p->m_pRwClump, ps.group, ps.ids[i])) {
                a->m_nFlags |= kAnimBlendAutoRemove;
                a->m_fBlendDelta = -8.0f;
            }
    ps.group = -1; ps.n = 0;
}

void PoseApply(CPed* p, PoseSet& ps, int group, const int* ids, const float* want, int n, float holdAt) {
    bool same = group == ps.group && n == ps.n;
    for (int i = 0; same && i < n; i++) same = ids[i] == ps.ids[i];
    if (!same) {
        PoseDrop(p, ps);
        ps.group = group; ps.n = n;
        for (int i = 0; i < n; i++) { ps.ids[i] = ids[i]; ps.w[i] = 0.0f; }
    }
    float k = CTimer::ms_fTimeStep / 50.0f * 12.0f;
    if (k > 1.0f) k = 1.0f;
    for (int i = 0; i < n; i++) {
        ps.w[i] += (want[i] - ps.w[i]) * k;
        CAnimBlendAssociation* a = FindAnim(p->m_pRwClump, group, ids[i]);
        if (!a) {
            if (ps.w[i] < 0.01f) continue;
            a = CAnimManager::AddAnimation(p->m_pRwClump, group, ids[i]);
            if (!a) continue;
            if (holdAt >= 0.0f) { a->SetCurrentTime(holdAt); a->m_bPlaying = 0; }
        }
        a->m_fBlendAmount = ps.w[i];
        a->m_fBlendDelta  = 0.0f;
    }
}

int BikeGroupOf(CPed* p) {
    for (CAnimBlendAssociation* a = RpAnimBlendClumpGetFirstAssociation(p->m_pRwClump); a; a = RpAnimBlendGetNextAssociation(a))
        if (a->m_nAnimGroup >= 2 && a->m_nAnimGroup <= 10) return a->m_nAnimGroup;
    return -1;
}

const CVector& CamFront() { return TheCamera.m_aCams[TheCamera.m_nActiveCam].m_vecFront; }

// Degrees off the vehicle's nose, + = right.
float AimDeg(CVehicle* v, const CVector& f) {
    const CVector& r = v->GetRight();
    const CVector& fw = v->GetForward();
    return atan2f(f.x * r.x + f.y * r.y + f.z * r.z, f.x * fw.x + f.y * fw.y + f.z * fw.z) * 57.2958f;
}

constexpr int   kSeatBehindGroup = 72, kSeatBehindAnim = 234;
constexpr float kSeatBehindDeg = 120.0f, kSeatBehindOutDeg = 108.0f;
int AnimBlockOf(int group);

int SeatSet(CPed* p, CVehicle* v, float deg, bool behindNow, int& group, int* ids, float* want, float& hold) {
    hold = -1.0f;
    float s = deg / 90.0f;
    s = s < -1.0f ? -1.0f : (s > 1.0f ? 1.0f : s);
    const int bike = BikeGroupOf(p);
    const float edge = behindNow ? kSeatBehindOutDeg : kSeatBehindDeg;
    if (bike < 0 && (deg > edge || deg < -edge)) {
        const int blk = AnimBlockOf(kSeatBehindGroup);
        if (blk >= 0 && CAnimManager::ms_aAnimBlocks[blk].bLoaded) {
            group = kSeatBehindGroup; ids[0] = kSeatBehindAnim; want[0] = 1.0f; hold = kGangAimAt;   // Pass_Driveby_BWD
            return 1;
        }
        if (blk >= 0) CStreaming::RequestModel(kIfpStreamBase + blk, GAME_REQUIRED | PRIORITY_REQUEST);
    }
    if (bike >= 0) {
        group = bike; ids[0] = 202; ids[1] = 204; ids[2] = 203;
        want[0] = s < 0.0f ? -s : 0.0f; want[2] = s > 0.0f ? s : 0.0f; want[1] = 1.0f - want[0] - want[2];
        return 3;
    }
    group = 0; ids[0] = v->bLowVehicle ? 76 : 74; ids[1] = v->bLowVehicle ? 77 : 75;
    want[1] = (s + 1.0f) * 0.5f; want[0] = 1.0f - want[1];
    return 2;
}

int LeanSet(CPed* p, CVehicle* v, float deg, int& group, int* ids, float* want) {
    const int q = (deg >= -45.0f && deg <= 45.0f) ? 0 : (deg > 45.0f && deg <= 135.0f) ? 1 : (deg < -45.0f && deg >= -135.0f) ? 3 : 2;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(v);
    const bool quad = *reinterpret_cast<const int*>(b + 0x594) == 2, bike = *reinterpret_cast<const int*>(b + 0x590) == 9;
    // ahead, right, back, left
    if (quad || bike) { group = quad ? 75 : 73; ids[0] = 233; ids[1] = 232; ids[2] = 234; ids[3] = 231; }   // Pass_Driveby_*
    else {
        group = 72;
        const CVector d = p->GetPosition() - v->GetPosition();
        const CVector& r = v->GetRight();
        if (d.x * r.x + d.y * r.y + d.z * r.z > 0.0f) { ids[0] = 237; ids[1] = 235; ids[2] = 238; ids[3] = 236; }
        else                                          { ids[0] = 233; ids[1] = 232; ids[2] = 234; ids[3] = 231; }
    }
    for (int i = 0; i < 4; i++) want[i] = i == q ? 1.0f : 0.0f;
    return 4;
}

bool GunUp(CPed* p) {
    if (p->m_pWeaponObject) return false;
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) return false;
    const int type = static_cast<int>(p->m_aWeapons[slot].m_eWeaponType);
    if (type < 22 || type > 38) return false;
    CWeaponInfo* wi = CWeaponInfo::GetWeaponInfo(static_cast<eWeaponType>(type), 1);
    if (!wi || wi->m_nModelId <= 0) return false;
    p->AddWeaponModel(wi->m_nModelId);
    return p->m_pWeaponObject != nullptr;
}

bool g_seatGun = false;

void SeatPoseDrop(CPed* p) {
    PoseDrop(p, g_seatPose);
    if (g_seatGun && p && p->m_pWeaponObject) p->RemoveWeaponModel(-1);
    g_seatGun = false;
}

void SeatPoseTick(CPed* p, CVehicle* veh, CTask* t) {
    CTaskSimpleGangDriveBy* dby = static_cast<CTaskSimpleGangDriveBy*>(t);
    if (!dby || dby->m_bIsFinished || !veh || !p->m_pRwClump) { SeatPoseDrop(p); return; }
    if (GunUp(p)) g_seatGun = true;
    if (veh->m_pDriver != p) { PoseDrop(p, g_seatPose); return; }
    if (CAnimBlendAssociation* own = dby->m_pAnim)
        if (own->m_pNodeArray && !(own->m_nAnimGroup == kSeatBehindGroup && own->m_nAnimId == kSeatBehindAnim))
            for (int i = 0; i < own->m_nNumBlendNodes; i++) own->m_pNodeArray[i].field_10 = 0;   // CAnimBlendNode::m_Seq
    int group = 0, ids[4] = {};
    float want[4] = {}, hold = -1.0f;
    const int n = SeatSet(p, veh, AimDeg(veh, CamFront()), g_seatPose.group == kSeatBehindGroup, group, ids, want, hold);
    PoseApply(p, g_seatPose, group, ids, want, n, hold);
}

constexpr unsigned kClickKeepMs = 350;

void DriveByClicks(CPed* p, CTask* t) {
    static bool s_down = false;
    static unsigned s_at = 0, s_clip = 0;
    CPad* pad = CPad::GetPad(0);
    const bool down = pad && pad->NewState.ButtonCircle != 0;
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (!t || slot < 0 || slot >= kNumWeaponSlots) { s_at = 0; s_down = down; return; }
    const unsigned now = CTimer::m_snTimeInMilliseconds, clip = p->m_aWeapons[slot].m_nAmmoInClip;
    if (down && !s_down) { s_at = now ? now : 1; s_clip = clip; }
    s_down = down;
    if (!s_at) return;
    if (clip != s_clip || now - s_at > kClickKeepMs) { s_at = 0; return; }
    static_cast<CTaskSimpleGangDriveBy*>(t)->m_nNextCommand = 2;   // fire
}

int g_dbyBlock = -1;

int DriveByGroupFor(CPed* p, CVehicle* v) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(v);
    if (*reinterpret_cast<const int*>(b + 0x594) == 2) return 75;                      // QUAD_DBZ
    if (*reinterpret_cast<const int*>(b + 0x590) == 9)                                 // a bike
        return (*reinterpret_cast<const int*>(b + 0x640) == 2 && v->m_pDriver == p) ? 74 : 73;   // COP_DBZ, BIKE_DBZ
    return 72;                                                                         // DRIVEBYS
}

int AnimBlockOf(int group) {
    CAnimBlock* blk = CAnimManager::ms_aAnimAssocGroups[group].m_pAnimBlock;
    if (!blk) blk = CAnimManager::GetAnimationBlock(CAnimManager::GetAnimBlockName(group));
    return blk ? static_cast<int>(blk - CAnimManager::ms_aAnimBlocks) : -1;
}

void DriveByAnimsRelease() {
    if (g_dbyBlock >= 0) CAnimManager::RemoveAnimBlockRef(g_dbyBlock);
    g_dbyBlock = -1;
}

void KeepDriveByAnims(CPed* p, CVehicle* veh) {
    const int want = (AimOn() && veh) ? AnimBlockOf(DriveByGroupFor(p, veh)) : -1;
    if (want == g_dbyBlock) return;
    DriveByAnimsRelease();
    if (want < 0) return;
    if (CAnimManager::ms_aAnimBlocks[want].bLoaded) { CAnimManager::AddAnimBlockRef(want); g_dbyBlock = want; }
    else CStreaming::RequestModel(kIfpStreamBase + want, GAME_REQUIRED | PRIORITY_REQUEST);
}

constexpr float kDbyAimAt = 0.2667f, kDbyShotAt = 0.300f, kDbyLoopAt = 0.4333f;   // 0x8D2E7C, 0x8D2E84, 0x8D2E80
constexpr float kDbyBlendIn = 12.0f;
constexpr float kDbySemiMinMs = 280.0f;

float DriveByIntervalMs(CPed* p, int slot, int wtype) {
    const CWeaponInfo* wi = WeaponInfoForPed(p, wtype);
    const float loop = wi ? wi->m_fAnimLoopEnd - wi->m_fAnimLoopStart : 0.0f;
    const float rate = HeldFireRate(slot, wtype);
    float ms = (loop > 0.01f ? loop : kDbyLoopAt - kDbyAimAt) * 1000.0f / (rate > 0.1f ? rate : 1.0f);
    if (HeldIsSemi(slot, wtype) && ms < kDbySemiMinMs) ms = kDbySemiMinMs;
    return ms < 40.0f ? 40.0f : (ms > 1500.0f ? 1500.0f : ms);
}

constexpr int kDbyShotRetries = 2;

void DriveByPace(CPed* p, CVehicle* veh, CTask* t) {
    static int      s_slot = -1, s_retries = 0;
    static unsigned s_clip = 0, s_state = 0, s_shotAt = 0, s_shotFrame = 0, s_armedFrame = 0;
    static CAnimBlendAssociation* s_touched = nullptr;   // compared, never dereferenced
    CTaskSimpleGangDriveBy* d = static_cast<CTaskSimpleGangDriveBy*>(t);
    CAnimBlendAssociation* a = (d && !d->m_bIsFinished && veh) ? d->m_pAnim : nullptr;
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (!a || slot < 0 || slot >= kNumWeaponSlots) { s_slot = -1; s_touched = nullptr; s_armedFrame = 0; return; }

    const unsigned now = CTimer::m_snTimeInMilliseconds, frame = GameFrame();
    const unsigned clip = p->m_aWeapons[slot].m_nAmmoInClip, state = static_cast<unsigned>(p->m_aWeapons[slot].m_nState);
    if (slot == s_slot && (clip < s_clip || (state == 1 && s_state != 1))) { s_shotAt = now ? now : 1; s_shotFrame = frame; }
    if (slot != s_slot) { s_shotAt = 0; s_armedFrame = 0; }
    s_slot = slot; s_clip = clip; s_state = state;

    const bool driver = veh->m_pDriver == p;
    if (a->m_fBlendDelta > 0.0f && a->m_fBlendAmount < 1.0f) {
        if (driver) { a->m_fBlendAmount = 1.0f; a->m_fBlendDelta = 0.0f; }
        else if (a->m_fBlendDelta < kDbyBlendIn) a->m_fBlendDelta = kDbyBlendIn;
    }
    if (a->m_nAnimId != d->m_nRequiredAnimID) return;

    const bool firing = a->m_bPlaying && (d->m_nLastCommand == 2 || d->m_nLastCommand == 3) && a->m_fCurrentTime >= kDbyAimAt - 0.001f;
    if (!firing) {
        if (driver && a->m_bPlaying && d->m_nLastCommand == 1 && a->m_fCurrentTime < kDbyAimAt - 0.01f)
            a->SetCurrentTime(kDbyAimAt - 0.005f);
        if (s_touched == a) { a->m_fSpeed = 1.0f; s_touched = nullptr; }
        s_armedFrame = 0;
        return;
    }
    const int wtype = static_cast<int>(p->m_aWeapons[slot].m_eWeaponType);
    const float interval = DriveByIntervalMs(p, slot, wtype);
    const float speed = (kDbyLoopAt - kDbyAimAt) * 1000.0f / interval;
    const float frameMs = CTimer::ms_fTimeStep * 20.0f < 10.0f ? CTimer::ms_fTimeStep * 20.0f : 10.0f;
    s_touched = a;
    if (a->m_fCurrentTime < kDbyShotAt) {
        if (d->m_nNextCommand != 2 && d->m_nNextCommand != 3) {
            a->m_fSpeed = 1.0f;
            a->SetCurrentTime(kDbyAimAt);
            a->m_bPlaying = 0;
            d->m_nLastCommand = 1;
            s_touched = nullptr;
            s_armedFrame = 0;
            return;
        }
        if (!s_shotAt || static_cast<float>(now - s_shotAt) + 1.5f * frameMs >= interval) {
            if (a->m_fCurrentTime < kDbyShotAt - 0.002f) a->SetCurrentTime(kDbyShotAt - 0.001f);
            a->m_fSpeed = speed > 1.0f ? speed : 1.0f;
            if (s_armedFrame == 0) { s_armedFrame = frame; s_retries = 0; }
        } else {
            a->m_fSpeed = 0.0f;
        }
        return;
    }
    a->m_fSpeed = speed > 1.0f ? speed : 1.0f;
    if (s_armedFrame && s_shotFrame <= s_armedFrame && s_retries < kDbyShotRetries && a->m_fCurrentTime < kDbyShotAt + 0.06f) {
        a->SetCurrentTime(kDbyShotAt - 0.001f);
        s_armedFrame = frame;
        s_retries++;
        return;
    }
    s_armedFrame = 0;
}

constexpr int kRpcSeatAim = 215;
constexpr unsigned kSeatAimSendMs = 100, kSeatAimStaleMs = 700;
bool g_carAimOurs = false;

void SendSeatAim(bool on, const CVector& f) {
    void* rak = g_host ? g_host->RakClient() : nullptr;
    if (!rak) return;
    void* fn = nullptr;
    __try { fn = (*reinterpret_cast<void***>(rak))[25]; }       // RPC(int*, BitStream*, prio, rel, ch, bool)
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!fn) return;
    struct RakBitStream {
        int numberOfBitsUsed; int numberOfBitsAllocated; int readOffset;
        uint8_t* data; bool copyData; uint8_t stackData[32];
    } bs{};
    uint8_t* d = bs.stackData;
    size_t n = 0;
    d[n++] = g_host->wireVer;
    d[n++] = on ? 1 : 0;
    for (float c : { f.x, f.y, f.z }) {
        const float k = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
        const int16_t v = static_cast<int16_t>(k * 32767.0f);
        d[n++] = static_cast<uint8_t>(v & 0xFF);
        d[n++] = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    bs.numberOfBitsUsed      = static_cast<int>(n * 8);
    bs.numberOfBitsAllocated = static_cast<int>(sizeof(bs.stackData) * 8);
    bs.data                  = bs.stackData;
    bs.copyData              = true;
    typedef bool(__thiscall* RpcFn)(void*, int*, void*, int, int, char, bool);
    int id = kRpcSeatAim;
    __try { reinterpret_cast<RpcFn>(fn)(rak, &id, &bs, 1, 10, 2, false); }   // high, reliable sequenced, channel 2
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("seat aim: RPC send faulted"); }
}

void SeatAimSendTick(CTask* t) {
    static bool s_on = false;
    static unsigned s_at = 0;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    const bool on = t && g_carAimOurs;
    if (on == s_on && (!on || now - s_at < kSeatAimSendMs)) return;
    s_on = on; s_at = now;
    SendSeatAim(on, CamFront());
}

struct SeatAimIn {
    int      id = -1;
    bool     on = false, gun = false;
    float    f[3] = {};
    unsigned at = 0;
    CPed*    ped = nullptr;
    PoseSet  pose;
};
constexpr int kSeatAimSlots = 32;
SeatAimIn g_seatIn[kSeatAimSlots];

CPed* PedIfValid(void* q) {
    auto* pool = CPools::ms_pPedPool;
    if (!pool || !q || !pool->m_pObjects) return nullptr;
    const uintptr_t base = reinterpret_cast<uintptr_t>(pool->m_pObjects), a = reinterpret_cast<uintptr_t>(q);
    const uintptr_t size = sizeof(*pool->m_pObjects);
    if (a < base || (a - base) % size) return nullptr;
    const uintptr_t i = (a - base) / size;
    if (i >= static_cast<uintptr_t>(pool->m_nSize) || pool->m_byteMap[i].bEmpty) return nullptr;
    return static_cast<CPed*>(q);
}

CPed* PedOfPlayer(int id) {
    if (id < 0 || id >= kMaxSampPlayers || !g_host->SampReady()) return nullptr;
    SampPlayerPool* pool = reinterpret_cast<SampPlayerPool*>(g_host->SampPlayerPool());
    if (!pool) return nullptr;
    __try {
        SampRemotePlayer* rp = reinterpret_cast<SampRemotePlayer*>(pool->pRemotePlayer[id]);
        if (!rp || !rp->pPlayerData) return nullptr;
        void* actor = reinterpret_cast<SampRemotePlayerDataHead*>(rp->pPlayerData)->pSAMP_Actor;
        if (!actor) return nullptr;
        const uintptr_t a = reinterpret_cast<uintptr_t>(actor);
        if (CPed* p = PedIfValid(*reinterpret_cast<void**>(a + 0x2A4))) return p;
        if (CPed* p = PedIfValid(*reinterpret_cast<void**>(a + 0x40)))  return p;
        return PedIfValid(actor);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

constexpr uint16_t kSayProbe = 0xFFFF;
constexpr uint16_t kSayMaxContext = 400;
constexpr float    kSayFindRange = 2.0f;

void DoPedSay(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    if (off + 4 > n) return;
    const uint16_t actorid = static_cast<uint16_t>(d[off] | (d[off + 1] << 8));
    const uint16_t ctx     = static_cast<uint16_t>(d[off + 2] | (d[off + 3] << 8));
    off += 4;
    if (actorid == kSayProbe) { ReplyVer(g_host->wireVer, op, kAckInfo, "ped speech ready"); return; }
    if (off + 12 > n || ctx == 0 || ctx > kSayMaxContext) return;

    float at[3];
    std::memcpy(at, d + off, sizeof(at));
    auto* pool = CPools::ms_pPedPool;
    CPed* me = LocalPed();
    if (!pool || !pool->m_pObjects) return;

    CPed* best = nullptr;
    float bestD = kSayFindRange * kSayFindRange;
    for (int i = 0; i < pool->m_nSize; i++) {
        if (pool->m_byteMap[i].bEmpty) continue;
        CPed* p = &pool->m_pObjects[i];
        if (p == me || p->bInVehicle || !p->m_pRwClump) continue;
        const CVector& v = p->GetPosition();
        const float dx = v.x - at[0], dy = v.y - at[1], dz = v.z - at[2], d2 = dx * dx + dy * dy + dz * dz;
        if (d2 >= bestD || PlayerIdForPed(p) >= 0) continue;
        bestD = d2;
        best = p;
    }
    if (!best) return;
    __try { best->Say(ctx, 0, 1.0f, 0, 0, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("op35: Say(%u) on actor %u faulted", ctx, actorid); }
}

void DoSeatAim(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    (void)op;
    if (off + 9 > n) return;
    const int id = d[off] | (d[off + 1] << 8);
    SeatAimIn* s = nullptr;
    for (SeatAimIn& e : g_seatIn) if (e.id == id) { s = &e; break; }
    if (!s) for (SeatAimIn& e : g_seatIn) if (e.id < 0) { s = &e; break; }
    if (!s) return;
    s->id = id;
    s->on = (d[off + 2] & 1) != 0;
    for (int i = 0; i < 3; i++)
        s->f[i] = static_cast<float>(static_cast<int16_t>(d[off + 3 + 2 * i] | (d[off + 4 + 2 * i] << 8))) / 32767.0f;
    s->at = CTimer::m_snTimeInMilliseconds;
}

void SeatAimLetGo(SeatAimIn& s, CPed* p) {
    if (p && p == s.ped) {
        PoseDrop(p, s.pose);
        if (s.gun && p->m_pWeaponObject) p->RemoveWeaponModel(-1);
    }
    s.pose = PoseSet{};
    s.gun = false;
}

void SeatAimRemoteTick() {
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    for (SeatAimIn& s : g_seatIn) {
        if (s.id < 0) continue;
        CPed* p = PedOfPlayer(s.id);
        const bool fresh = s.on && now - s.at < kSeatAimStaleMs && AimOn();
        CVehicle* v = (p && p->bInVehicle) ? p->m_pVehicle : nullptr;
        if (p != s.ped) { SeatAimLetGo(s, nullptr); s.ped = p; }
        if (!fresh || !v || !p->m_pRwClump || DriveByOf(p)) {
            SeatAimLetGo(s, p);
            if (!s.on || now - s.at >= kSeatAimStaleMs) s.id = -1;
            continue;
        }
        const CVector f(s.f[0], s.f[1], s.f[2]);
        const float deg = AimDeg(v, f);
        int group = 0, ids[4] = {}, n;
        float want[4] = {}, hold = -1.0f;
        if (v->m_pDriver == p) n = SeatSet(p, v, deg, s.pose.group == kSeatBehindGroup, group, ids, want, hold);
        else {
            n = LeanSet(p, v, deg, group, ids, want);
            hold = kGangAimAt;
            const int blk = AnimBlockOf(group);
            if (blk < 0) continue;
            if (!CAnimManager::ms_aAnimBlocks[blk].bLoaded) {
                CStreaming::RequestModel(kIfpStreamBase + blk, GAME_REQUIRED | PRIORITY_REQUEST);
                continue;
            }
        }
        PoseApply(p, s.pose, group, ids, want, n, hold);
        if (GunUp(p)) s.gun = true;
    }
}

void SeatAimShutdown() {
    for (SeatAimIn& s : g_seatIn) {
        if (s.id >= 0) SeatAimLetGo(s, PedOfPlayer(s.id));
        s.id = -1;
    }
}

constexpr uint8_t  kHitboxDriveBy  = 1 << 0;   // a drive-by, or the seat aim
constexpr uint8_t  kHitboxGetInOut = 1 << 1;   // getting in or out, jacked, dragged out
constexpr uintptr_t kPedShotInVehOff = 0x478;
constexpr uint32_t kPedShotInVehBit = 0x100000;
// SA clears the flag on every ped each frame, so it goes on just before each bullet test
uint8_t g_hitboxFlags = 0;
constexpr int kHitboxMax = 64;
CPed* g_hitboxWant[kHitboxMax] = {};
int g_hitboxCount = 0;
bool g_hitboxWas[kMaxSampPlayers] = {};

uint32_t& PedShotInVeh(CPed* p) { return *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(p) + kPedShotInVehOff); }

// The active task chain: 1 a drive-by, 2 getting in or out, 0 neither.
int CarTaskOf(CPed* p) {
    if (!p->m_pIntelligence) return 0;
    CTaskManager& tm = p->m_pIntelligence->m_TaskMgr;
    CTask* t = nullptr;
    for (CTask* q : tm.m_aPrimaryTasks) if (q) { t = q; break; }
    for (int depth = 0; t && depth < 10; depth++, t = t->GetSubTask()) {
        const int id = static_cast<int>(t->GetId());
        if (id == kTaskGangDriveBy) return 1;
        // enter/steal/drag out/leave, timed enters/boats, door/align/get in, get out/jump out
        if ((id >= 700 && id <= 708) || (id >= 712 && id <= 718) || (id >= 800 && id <= 807) || (id >= 813 && id <= 826)) return 2;
    }
    return 0;
}

bool SeatAimFresh(int id) {
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    for (const SeatAimIn& s : g_seatIn)
        if (s.id == id) return s.on && now - s.at < kSeatAimStaleMs && AimOn();
    return false;
}

void HitboxTick() {
    if (!g_hitboxFlags || !g_host->SampReady()) { g_hitboxCount = 0; return; }
    SampPlayerPool* pool = reinterpret_cast<SampPlayerPool*>(g_host->SampPlayerPool());
    if (!pool) return;
    const uint32_t maxId = pool->ulMaxPlayerID;
    const int lim = (maxId < kMaxSampPlayers) ? static_cast<int>(maxId) + 1 : kMaxSampPlayers;
    static unsigned s_logged = 0;
    int n = 0;
    for (int id = 0; id < lim; id++) {
        CPed* p = PedOfPlayer(id);
        bool want = false;
        int task = 0;
        if (p) {
            task = CarTaskOf(p);
            if ((g_hitboxFlags & kHitboxDriveBy) && p->bInVehicle && p->m_pVehicle) want = task == 1 || SeatAimFresh(id);
            if (!want && (g_hitboxFlags & kHitboxGetInOut)) want = task == 2;
        }
        if (want && n < kHitboxMax) {
            g_hitboxWant[n++] = p;
            PedShotInVeh(p) |= kPedShotInVehBit;
        }
        if (want && !g_hitboxWas[id] && s_logged < 12) { s_logged++; Log("hitbox: player %d body on (%s)", id, task == 2 ? "getting in/out" : "shooting from the car"); }
        g_hitboxWas[id] = want;
    }
    g_hitboxCount = n;
}

void OnBulletTest() {
    for (int i = 0; i < g_hitboxCount; i++)
        if (CPed* p = PedIfValid(g_hitboxWant[i])) PedShotInVeh(p) |= kPedShotInVehBit;
}

constexpr float kGlassBelt   = 0.62f;
constexpr float kGlassRoofUp = 0.97f;
constexpr float kGlassStep   = 0.02f;
bool g_glassBusy = false;
unsigned g_glassLogged = 0;

bool GlassFlagOn() {
#ifdef SPIKE_MONOLITH
    return servertrust::Get() == servertrust::Trusted && flags::On("glass_shots");
#else
    return false;
#endif
}

bool GlassAt(CVehicle* car, const CColPoint& cp) {
    __try {
        const uint8_t surface = ColByte(&cp, kColSurfaceB);
        if (surface >= 45 && surface <= 47) return true;
        if (!car->m_matrix) return false;
        const uint8_t* mi = CarMi(car->m_nModelIndex);
        const CColModel* col = mi ? *reinterpret_cast<CColModel* const*>(mi + 0x14) : nullptr;
        if (!col) return false;
        const CVector& up = car->GetUp();
        const CVector& at = car->GetPosition();
        const float z = (cp.m_vecPoint.x - at.x) * up.x + (cp.m_vecPoint.y - at.y) * up.y + (cp.m_vecPoint.z - at.z) * up.z;
        const float facing = cp.m_vecNormal.x * up.x + cp.m_vecNormal.y * up.y + cp.m_vecNormal.z * up.z;
        const float lo = col->m_boundBox.m_vecMin.z, hi = col->m_boundBox.m_vecMax.z;
        return z >= lo + kGlassBelt * (hi - lo) && facing < kGlassRoofUp;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

CVehicle* GlassCar(CPed* me, CVehicle* car, const CColPoint& cp) {
    __try {
        CEntity* const by = CWorld::pIgnoreEntity;
        if (by != me && !(me->bInVehicle && me->m_pVehicle && by == me->m_pVehicle && by != car)) return nullptr;
        const int model = CarStockModel(car->m_nModelIndex);
        if (model == 428 || model == 432 || model == 528 || model == 601) return nullptr;
        if (!GlassAt(car, cp)) return nullptr;
        if (CPed* p = PedIfValid(car->m_pDriver)) PedShotInVeh(p) |= kPedShotInVehBit;
        for (int i = 0; i < car->m_nMaxPassengers && i < 8; i++)
            if (CPed* p = PedIfValid(car->m_apPassengers[i])) PedShotInVeh(p) |= kPedShotInVehBit;
        return car;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

int PastGlass(CEntity* hit, CVehicle* car, CPed* me) {
    __try {
        if (!hit || hit == car || hit == me) return 0;
        if (CPed* p = PedIfValid(hit)) if (p->bInVehicle && p->m_pVehicle == car) return 1;
        return 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool OnBulletHit(const void* from, const void* to, void* cpv, void** ent) {
    if (g_glassBusy || !cpv || !ent || !*ent || static_cast<CEntity*>(*ent)->m_nType != 2 || !GlassFlagOn()) return false;
    CPed* me = LocalPed();
    if (!me) return false;
    CColPoint& cp = *static_cast<CColPoint*>(cpv);
    CVehicle* car = GlassCar(me, static_cast<CVehicle*>(*ent), cp);
    if (!car) return false;
    const CVector& a = *static_cast<const CVector*>(from);
    const CVector& b = *static_cast<const CVector*>(to);
    float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-3f) return false;
    dx /= len; dy /= len; dz /= len;
    const CVector src(cp.m_vecPoint.x + dx * kGlassStep, cp.m_vecPoint.y + dy * kGlassStep, cp.m_vecPoint.z + dz * kGlassStep);
    CColPoint cp2, out;
    CEntity* hit = nullptr;
    CEntity* back = nullptr;
    CEntity* const ignore = CWorld::pIgnoreEntity;
    g_glassBusy = true;
    CWorld::pIgnoreEntity = car;
    const bool any = CWorld::ProcessLineOfSight(src, b, cp2, hit, true, true, true, true, true, false, false, true);
    int kind = any ? PastGlass(hit, car, me) : 0;
    bool outGlass = false;
    if (kind == 2) {
        CWorld::pIgnoreEntity = nullptr;
        outGlass = CWorld::ProcessLineOfSight(cp2.m_vecPoint, src, out, back, false, true, false, false, false, false, false, true) && back == car;
    }
    CWorld::pIgnoreEntity = ignore;
    g_glassBusy = false;
    if (kind == 2 && !(outGlass && GlassAt(car, out))) kind = 0;
    if (!kind) return false;
    const unsigned surface = ColByte(&cp, kColSurfaceB);
    cp = cp2;
    *ent = hit;
    if (g_glassLogged < 12) {
        g_glassLogged++;
        Log("glass: shot through car %d (surface %u) to %s %d (type %u), part %u", car->m_nModelIndex, surface, kind == 1 ? "rider" : "past the car",
            PlayerIdForPed(hit), static_cast<unsigned>(hit->m_nType), static_cast<unsigned>(ColByte(&cp2, kColPieceB)));
    }
    return true;
}

void HitboxRelease() {
    g_hitboxCount = 0;
    std::memset(g_hitboxWas, 0, sizeof(g_hitboxWas));
}

void DoHitbox(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    if (off + 1 > n) { Reply(op, false, "hitbox: truncated"); return; }
    const uint8_t f = d[off] & (kHitboxDriveBy | kHitboxGetInOut);
    if (f != g_hitboxFlags) {
        __try { HitboxRelease(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        g_hitboxFlags = f;
    }
    Reply(op, true, "hitbox: shooting from a car %s, getting in/out %s",
          (f & kHitboxDriveBy) ? "on" : "off", (f & kHitboxGetInOut) ? "on" : "off");
}

void CarAimTick(CPed* p);
void CarAimLogic(CPed* p);

void SeatSpreadTick(CPed* p, CVehicle* veh, CTask* t) {
    static float s_bloom = 0.0f;
    static int s_slot = -1;
    static unsigned s_clip = 0;
    CPlayerData* pd = p->m_pPlayerData;
    if (!pd || !veh) { s_bloom = 0.0f; s_slot = -1; return; }
    if (!t || veh->m_pDriver == p) { s_bloom = 0.0f; s_slot = -1; pd->m_fAttackButtonCounter = 0.0f; return; }
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 0 || slot >= kNumWeaponSlots) return;
    const CWeapon& w = p->m_aWeapons[slot];
    const unsigned clip = w.m_nAmmoInClip;
    if (slot == s_slot && clip < s_clip) {
        if (const CWeaponInfo* wi = WeaponInfoForPed(p, static_cast<int>(w.m_eWeaponType)))
            s_bloom += static_cast<float>(s_clip - clip) * static_cast<float>(wi->m_nDamage) * 0.04f;
    }
    s_slot = slot;
    s_clip = clip;
    s_bloom *= std::pow(0.96f, CTimer::ms_fTimeStep);
    p->m_nWeaponAccuracy = 95;
    pd->m_fAttackButtonCounter = s_bloom;
}

void SeatGunSwitch(CPed* p, CVehicle* veh, CTask* t) {
    static bool s_l = false, s_r = false;
    CPad* pad = CPad::GetPad(0);
    const bool l = pad && pad->NewState.LeftShoulder2 != 0, r = pad && pad->NewState.RightShoulder2 != 0;
    const bool lDown = l && !s_l, rDown = r && !s_r;
    s_l = l; s_r = r;
    if (!veh || veh->m_pDriver == p || lDown == rDown || NoCarGun(p, pad) || (t && !g_carAimOurs)) return;
    const int dir = lDown ? -1 : 1, cur = static_cast<int>(p->m_nSelectedWepSlot);
    for (int k = 1; k < kNumWeaponSlots; k++) {
        const int slot = ((cur + dir * k) % kNumWeaponSlots + kNumWeaponSlots) % kNumWeaponSlots;
        const CWeapon& w = p->m_aWeapons[slot];
        if (slot == 0 ? t != nullptr : !(CarGunOk(static_cast<int>(w.m_eWeaponType), false) && w.m_nAmmoTotal > 0)) continue;
        if (t) t->MakeAbortable(p, ABORT_PRIORITY_URGENT, nullptr);
        p->SetCurrentWeapon(slot);
        p->m_nSavedWeapon = w.m_eWeaponType;
        return;
    }
}

void CarAimTick(CPed* p) {
    CarAimLogic(p);
    CVehicle* veh = p->bInVehicle ? p->m_pVehicle : nullptr;
    SeatGunSwitch(p, veh, DriveByOf(p));
    SeatSpreadTick(p, veh, DriveByOf(p));
    KeepDriveByAnims(p, veh);
    CTask* t = AimOn() ? DriveByOf(p) : nullptr;
    if (t && veh && veh->m_pDriver == p) *reinterpret_cast<int*>(kDriverCentreMs) = 0;
    SeatPoseTick(p, veh, t);
    DriveByClicks(p, t);
    DriveByPace(p, veh, t);
    SeatAimSendTick(t);
    __try { SeatAimRemoteTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void CarAimDrop() {
    CPed* p = reinterpret_cast<CPed*>(LocalPed());
    if (CTask* t = g_carAimOurs ? DriveByOf(p) : nullptr) t->MakeAbortable(p, ABORT_PRIORITY_IMMEDIATE, nullptr);
    g_carAimOurs = false;
}

void CarAimLogic(CPed* p) {
    bool& s_ours = g_carAimOurs;
    static unsigned s_askedAt = 0;
    static int      s_fails = 0;
    const unsigned now = CTimer::m_snTimeInMilliseconds;
    CTask* t = DriveByOf(p);
    const bool frozen = NoCarGun(p, CPad::GetPad(0));
    const bool held = CPad::NewMouseControllerState.rmb != 0 && !frozen;
    CVehicle* veh = p->bInVehicle ? p->m_pVehicle : nullptr;

    if (!AimOn() || !veh || !held) {
        if (t && (s_ours || frozen)) t->MakeAbortable(p, ABORT_PRIORITY_URGENT, nullptr);
        s_ours = false; s_askedAt = 0;
        if (!held) s_fails = 0;
        return;
    }
    if (t) { s_askedAt = 0; return; }
    if (s_askedAt) {
        if (now - s_askedAt < kCarAimWaitMs) return;
        s_askedAt = 0; s_ours = false;
        if (++s_fails == 3) Log("car aim: the drive-by keeps going away, not given again until the button is let go");
    }
    if (s_fails >= 3 || !veh->CanPedLeanOut(p)) return;
    const bool driver = veh->m_pDriver == p;
    const int slot = CarGunSlot(p, driver);
    if (slot < 0) return;
    if (slot != static_cast<int>(p->m_nSelectedWepSlot)) p->SetCurrentWeapon(slot);
    GiveDriveBy(p);
    s_ours = true; s_askedAt = now;
}
