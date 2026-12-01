struct GunSfx { int16_t dry, low, mainL, mainR, tail; float vol, speed, tailSpeed; };

bool GunSfxFor(int gun, GunSfx& o) {
    switch (gun) {
    case 22: o = { 52, 53,  6,  7,  8,  0.0f, 1.41421f, 1.0f }; return true;   // Colt 45: the Desert Eagle shot, pitched up
    case 23: o = { 76, 77, 24, 24, -1, -7.0f, 1.0f,     1.0f }; return true;   // silenced
    case 24: o = { 52, 53,  6,  7,  8,  0.0f, 0.94387f, 1.0f }; return true;   // Desert Eagle
    case 25:
    case 27: o = { 73, 74, 21, 22, 23,  0.0f, 1.0f,     1.0f }; return true;   // shotgun, combat shotgun
    case 26: o = { 73, 74, 21, 22, 23,  0.0f, 0.7937f,  0.93f }; return true;  // sawn-off
    case 28: o = { 29, 30,  0,  1,  2,  0.0f, 1.0f,     1.0f }; return true;   // Uzi
    case 29: o = { 29, 30, 17, 18,  2,  0.0f, 1.0f,     1.0f }; return true;   // MP5
    case 30:
    case 31: o = { 33, 53,  3,  4,  5,  0.0f, 1.0f,     1.0f }; return true;   // AK-47, M4
    case 32: o = { 29, 30,  0,  1,  2,  0.0f, 1.25992f, 1.0f }; return true;   // Tec-9
    case 33: o = { 52, 53, 26, 27, 23,  0.0f, 0.89f,    1.0f }; return true;   // rifle
    case 34: o = { 52, 53, 26, 27, 23,  0.0f, 1.0f,     1.0f }; return true;   // sniper
    }
    return false;
}

int BaseSoundOf(const CatalogEntry& o) {
    if (o.soundDonor) return o.soundDonor;
    if (o.carrier > 0 && o.carrier <= 46 && g_vanillaCfg[o.carrier].soundDonor) return g_vanillaCfg[o.carrier].soundDonor;
    return o.carrier;
}

float AutoPitch(const CatalogEntry& c, int use) {
    static const float kSpread[] = { 0.91f, 1.09f, 0.84f, 1.16f, 0.95f, 1.05f, 0.79f, 1.21f };
    int idx = 0;
    for (int i = 0; i < kMaxCatalog; i++) {
        const CatalogEntry& o = g_catalog[i];
        if (!o.used || o.widx >= c.widx) continue;
        if (BaseSoundOf(o) == use) idx++;
    }
    return kSpread[idx % 8];
}

typedef void(__thiscall* PlayGunSoundsFn)(void* self, void* entity, int16_t dry, int16_t low, int16_t mainL,
                                          int16_t mainR, int16_t tail, int audioEvent, float volDb,
                                          float speed, float tailSpeed);
uint8_t g_gunSoundLogged[256] = {};

bool GunSoundShot(void* self, void* parent, int weaponType, int use, int audioEvent) {
    if (!self || !parent) return false;
    const CatalogEntry* c = CatalogFor(WidxForPed(parent));
    if (!c || c->carrier != weaponType) return false;
    const bool row = c->sndSet;
    const bool autoPitch = !(row && c->sndPitch) && (g_fxFlags & kFxAutoSound);
    if (!row && !autoPitch) return false;
    GunSfx s{};
    if (!GunSfxFor(use, s)) return false;
    GunSfx t{};
    if (row && c->sndLow  && GunSfxFor(c->sndLow,  t)) s.low = t.low;
    if (row && c->sndTail && GunSfxFor(c->sndTail, t)) { s.tail = t.tail; s.tailSpeed = t.tailSpeed; }
    if (row && c->sndMix  && GunSfxFor(c->sndMix,  t)) s.mainR = t.mainR;
    float pitch = (row && c->sndPitch) ? static_cast<float>(c->sndPitch) / 100.0f : (autoPitch ? AutoPitch(*c, use) : 1.0f);
    pitch = std::clamp(pitch, 0.5f, 2.0f);
    const float vol = s.vol + (row ? static_cast<float>(c->sndVol) : 0.0f);
    if (g_gunSoundLogged[c->widx] < 2) {
        g_gunSoundLogged[c->widx]++;
        Log("sound: widx %u (%s) on %d: donor %d, pitch %.2f%s, vol %+.0f dB, low %u tail %u mix %u",
            c->widx, c->key, weaponType, use, pitch, autoPitch ? " (auto)" : "", vol,
            row ? c->sndLow : 0u, row ? c->sndTail : 0u, row ? c->sndMix : 0u);
    }
    reinterpret_cast<PlayGunSoundsFn>(kFnPlayGunSounds)(self, parent, s.dry, s.low, s.mainL, s.mainR, s.tail,
                                                        audioEvent, vol, s.speed * pitch, s.tailSpeed * pitch);
    return true;
}

namespace bass {
typedef DWORD(WINAPI* SampleLoadFn)(BOOL, const void*, unsigned __int64, DWORD, DWORD, DWORD);
typedef DWORD(WINAPI* SampleGetChannelFn)(DWORD, BOOL);
typedef BOOL (WINAPI* SampleFreeFn)(DWORD);
typedef BOOL (WINAPI* ChannelSetAttributeFn)(DWORD, DWORD, float);
typedef BOOL (WINAPI* ChannelSlideAttributeFn)(DWORD, DWORD, float, DWORD);
typedef BOOL (WINAPI* ChannelPlayFn)(DWORD, BOOL);
typedef DWORD(WINAPI* ChannelIsActiveFn)(DWORD);
typedef int  (WINAPI* ErrorGetCodeFn)();
typedef DWORD(WINAPI* GetVersionFn)();
typedef BOOL (WINAPI* InitFn)(int, DWORD, DWORD, HWND, const void*);
typedef DWORD(WINAPI* GetDeviceFn)();
constexpr DWORD kAttribFreq = 1, kAttribVol = 2, kAttribPan = 3;
constexpr DWORD kSampleOverPos = 0x20000;   // BASS_SAMPLE_OVER_POS
SampleLoadFn SampleLoad; SampleGetChannelFn SampleGetChannel; SampleFreeFn SampleFree;
ChannelSetAttributeFn SetAttr; ChannelSlideAttributeFn SlideAttr; ChannelPlayFn Play;
ChannelIsActiveFn IsActive; ErrorGetCodeFn Error; GetVersionFn Version;
InitFn Init; GetDeviceFn GetDevice;
int g_state = 0;   // 0 not looked for, 1 ready, -1 missing

bool Ready() {
    if (g_state) return g_state > 0;
    g_state = -1;
    HMODULE m = GetModuleHandleA("bass.dll");
    if (!m) { Log("gun sounds: bass.dll is not loaded -- the stock sounds stay"); return false; }
    SampleLoad       = reinterpret_cast<SampleLoadFn>(GetProcAddress(m, "BASS_SampleLoad"));
    SampleGetChannel = reinterpret_cast<SampleGetChannelFn>(GetProcAddress(m, "BASS_SampleGetChannel"));
    SampleFree       = reinterpret_cast<SampleFreeFn>(GetProcAddress(m, "BASS_SampleFree"));
    SetAttr          = reinterpret_cast<ChannelSetAttributeFn>(GetProcAddress(m, "BASS_ChannelSetAttribute"));
    SlideAttr        = reinterpret_cast<ChannelSlideAttributeFn>(GetProcAddress(m, "BASS_ChannelSlideAttribute"));
    Play             = reinterpret_cast<ChannelPlayFn>(GetProcAddress(m, "BASS_ChannelPlay"));
    IsActive         = reinterpret_cast<ChannelIsActiveFn>(GetProcAddress(m, "BASS_ChannelIsActive"));
    Error            = reinterpret_cast<ErrorGetCodeFn>(GetProcAddress(m, "BASS_ErrorGetCode"));
    Version          = reinterpret_cast<GetVersionFn>(GetProcAddress(m, "BASS_GetVersion"));
    Init             = reinterpret_cast<InitFn>(GetProcAddress(m, "BASS_Init"));
    GetDevice        = reinterpret_cast<GetDeviceFn>(GetProcAddress(m, "BASS_GetDevice"));
    if (!SampleLoad || !SampleGetChannel || !SampleFree || !SetAttr || !SlideAttr || !Play || !IsActive || !Error || !Version || !Init || !GetDevice) {
        Log("gun sounds: bass.dll lacks the sample calls -- the stock sounds stay"); return false;
    }
    Log("gun sounds: bass %u.%u.%u.%u", (Version() >> 24) & 0xFF, (Version() >> 16) & 0xFF, (Version() >> 8) & 0xFF, Version() & 0xFF);
    g_state = 1;
    return true;
}

// samp's BASS_Init fails with no foreground window or sound card at start, and is never retried.
bool Running() {
    if (GetDevice() != static_cast<DWORD>(-1)) return true;
    const HWND wnd = *reinterpret_cast<HWND*>(kRsGlobalWindow);   // RsGlobal.ps->window
    const BOOL ok = Init(-1, 44100, 0, wnd, nullptr);
    Log("gun sounds: SA-MP's BASS was not running (its start failed) -- started it on the game window: %s (BASS error %d)",
        ok ? "ok" : "failed", ok ? 0 : Error());
    return ok || Error() == 14;   // BASS_ERROR_ALREADY
}
} // namespace bass

constexpr int kSndLayers = 4;            // close, tail, far, far tail
constexpr int kSndVars   = 6;
constexpr int kSndGuns   = 48;
constexpr uint32_t kSndMaxBank = 24u * 1024u * 1024u;
constexpr float kSndMaxDist = 600.0f;
constexpr DWORD kSndMaxPlays[kSndLayers] = { 6, 3, 4, 2 };   // BASS_SampleLoad max

struct SndGun { char key[24]; DWORD smp[kSndLayers][kSndVars]; uint8_t n[kSndLayers]; uint8_t last[kSndLayers]; };
struct SndRow { uint8_t widx; char key[24]; int8_t db; };
enum SndFetch { SND_OFF, SND_PENDING, SND_LOADING, SND_READY, SND_FAILED };
struct SndBank {
    char key[32]; char sha[72]; char path[MAX_PATH]; uint32_t size;
    SndFetch fetch;
    SndRow rows[64]; int nRows; int8_t master;
    SndGun guns[kSndGuns]; int nGuns;
    int8_t gunOf[256]; float gainOf[256];
    uint8_t* data; uint32_t dataLen; uint32_t count, next;
    unsigned failedLoads;
};
SndBank g_snd = {};
uint8_t g_sndLogged[256] = {};

struct SndPlay { unsigned due; DWORD smp; float vol, pan, freq; void* ped; bool tail; bool on; CVector src; bool own, wet; CEntity* car; };
SndPlay g_sndQ[96] = {};
struct SndTail { void* ped; DWORD ch; };
SndTail g_sndTails[32] = {};
int g_sndTailNext = 0;
uint32_t g_sndRng = 0x9E3779B9u;

float SndRand() {
    g_sndRng ^= g_sndRng << 13; g_sndRng ^= g_sndRng >> 17; g_sndRng ^= g_sndRng << 5;
    return static_cast<float>(g_sndRng & 0xFFFFFF) / 16777216.0f;
}

void SndFreeAll() {
    for (int g = 0; g < g_snd.nGuns; g++)
        for (int l = 0; l < kSndLayers; l++)
            for (int v = 0; v < g_snd.guns[g].n[l]; v++)
                if (g_snd.guns[g].smp[l][v] && bass::g_state > 0) bass::SampleFree(g_snd.guns[g].smp[l][v]);
    std::memset(g_snd.guns, 0, sizeof(g_snd.guns));
    g_snd.nGuns = 0;
    delete[] g_snd.data;
    g_snd.data = nullptr; g_snd.dataLen = 0; g_snd.count = 0; g_snd.next = 0;
    for (SndPlay& q : g_sndQ) q.on = false;
    for (SndTail& t : g_sndTails) t = SndTail{};
#ifdef SPIKE_MONOLITH
    acoustics::GunForget();
#endif
}

#ifdef SPIKE_MONOLITH
struct SndCarry {
    uint32_t magic, layout;
    char key[32]; char sha[72]; char path[MAX_PATH]; uint32_t size;
    int nGuns;
    SndGun guns[kSndGuns];
};
constexpr uint32_t kSndCarryMagic  = 0x53444E53;
constexpr uint32_t kSndCarryLayout = (sizeof(SndGun) << 16) | (kSndLayers << 8) | kSndVars;

void SndFreeGuns(const SndGun* guns, int n) {
    if (!bass::Ready()) return;
    for (int g = 0; g < n; g++)
        for (int l = 0; l < kSndLayers; l++)
            for (int v = 0; v < guns[g].n[l] && v < kSndVars; v++)
                if (guns[g].smp[l][v]) bass::SampleFree(guns[g].smp[l][v]);
}

bool SndTakeParked(SndCarry& c) {
    if (SpikeSndTake(&c, sizeof c) != sizeof c) return false;
    if (c.magic != kSndCarryMagic || c.layout != kSndCarryLayout || c.nGuns < 0 || c.nGuns > kSndGuns) {
        Log("gun sounds: the last generation's samples are in another layout -- left to BASS");
        return false;
    }
    c.key[sizeof c.key - 1] = c.sha[sizeof c.sha - 1] = c.path[sizeof c.path - 1] = '\0';
    return true;
}

void SndDropParked() {
    SndCarry c;
    if (SndTakeParked(c)) SndFreeGuns(c.guns, c.nGuns);
}

void SndAdoptParked() {
    if (g_snd.fetch != SND_OFF) return;
    SndCarry c;
    if (!SndTakeParked(c) || !c.nGuns || !bass::Ready()) return;
    strncpy_s(g_snd.key, c.key, _TRUNCATE);
    strncpy_s(g_snd.sha, c.sha, _TRUNCATE);
    strncpy_s(g_snd.path, c.path, _TRUNCATE);
    g_snd.size = c.size;
    std::memcpy(g_snd.guns, c.guns, sizeof g_snd.guns);
    g_snd.nGuns = c.nGuns;
    g_snd.fetch = SND_READY;
    Log("gun sounds: kept '%s' (%d guns) from the last generation", g_snd.key, g_snd.nGuns);
}
#endif

int SndMap() {
    std::memset(g_snd.gunOf, -1, sizeof(g_snd.gunOf));
    int found = 0;
    for (int r = 0; r < g_snd.nRows; r++) {
        const SndRow& row = g_snd.rows[r];
        for (int g = 0; g < g_snd.nGuns; g++) {
            if (strcmp(g_snd.guns[g].key, row.key) != 0 || !g_snd.guns[g].n[0]) continue;
            g_snd.gunOf[row.widx] = static_cast<int8_t>(g);
            g_snd.gainOf[row.widx] = std::pow(10.0f, static_cast<float>(row.db) / 20.0f);
            found++;
            break;
        }
    }
    return found;
}

void DoGunSounds(const uint8_t* d, size_t n, size_t off, uint8_t op) {
    char key[32] = {}, sha[72] = {};
    if (!ReadLenStr(d, n, off, key, sizeof(key)) || !ReadLenStr(d, n, off, sha, sizeof(sha)) || off + 6 > n) {
        ReplyVer(g_host->wireVer, op, kAckFail, "gun sounds: truncated"); return;
    }
    const uint32_t size = uint32_t(d[off]) | (uint32_t(d[off + 1]) << 8) | (uint32_t(d[off + 2]) << 16) | (uint32_t(d[off + 3]) << 24); off += 4;
    const int8_t master = static_cast<int8_t>(d[off++]);
    const uint8_t count = d[off++];
    SndRow rows[64] = {};
    int nrows = 0;
    for (uint8_t i = 0; i < count; i++) {
        SndRow r{};
        if (off + 1 > n) { ReplyVer(g_host->wireVer, op, kAckFail, "gun sounds: truncated at row %u", i); return; }
        r.widx = d[off++];
        if (!ReadLenStr(d, n, off, r.key, sizeof(r.key)) || off + 1 > n) { ReplyVer(g_host->wireVer, op, kAckFail, "gun sounds: truncated at row %u", i); return; }
        r.db = static_cast<int8_t>(d[off++]);
        if (r.key[0] && nrows < 64) rows[nrows++] = r;
    }
    const bool off_ = nrows == 0 || !key[0];
    if (!off_ && (!g_host->MfValidKey(key) || !IsHex64(sha) || !size || size > kSndMaxBank)) {
        ReplyVer(g_host->wireVer, op, kAckFail, "gun sounds: bank '%s' rejected", key); return;
    }
#ifdef SPIKE_MONOLITH
    SndAdoptParked();
#endif
    const bool same = !off_ && g_snd.fetch != SND_OFF && strcmp(key, g_snd.key) == 0 && _stricmp(sha, g_snd.sha) == 0;
    std::memcpy(g_snd.rows, rows, sizeof(rows));
    g_snd.nRows = nrows;
    g_snd.master = master;
    if (!same) {
        SndFreeAll();
        std::memset(g_snd.key, 0, sizeof(g_snd.key)); std::memset(g_snd.sha, 0, sizeof(g_snd.sha));
        g_snd.path[0] = '\0'; g_snd.size = 0; g_snd.fetch = SND_OFF;
        std::memset(g_snd.gunOf, -1, sizeof(g_snd.gunOf));
    }
    if (off_) {
        SndFreeAll();
        g_snd.fetch = SND_OFF;
        std::memset(g_snd.gunOf, -1, sizeof(g_snd.gunOf));
        ReplyVer(g_host->wireVer, op, kAckInfo, "gun sounds: off");
        return;
    }
    if (same) {
        if (g_snd.fetch == SND_READY) ReplyVer(g_host->wireVer, op, kAckInfo, "gun sounds: %d/%d", SndMap(), nrows);
        if (g_snd.fetch == SND_FAILED) g_snd.fetch = SND_PENDING;
        return;
    }
    if (!bass::Ready()) { ReplyVer(g_host->wireVer, op, kAckFail, "gun sounds: no BASS in this game"); return; }
    strncpy_s(g_snd.key, key, _TRUNCATE);
    strncpy_s(g_snd.sha, sha, _TRUNCATE);
    g_snd.size = size;
    char dir[MAX_PATH];
    CoreCacheDir(dir, sizeof(dir));
    _snprintf_s(g_snd.path, sizeof(g_snd.path), _TRUNCATE, "%s\\%s_%.8s.snd", dir, key, sha);
    g_snd.fetch = SND_PENDING;
    Log("gun sounds: %d guns from '%s', master %+d dB", nrows, key, master);
}

void SndTick() {
    if (g_snd.fetch != SND_PENDING || !g_artBase[0]) return;
    char url[700];
    _snprintf_s(url, sizeof(url), _TRUNCATE, "%s%s.snd", g_artBase, g_snd.key);
    const int st = g_host->MfEnsureFile("gunsounds", url, g_snd.path, g_snd.sha, g_snd.size);
    if (st == MF_BUSY || st == MF_IDLE) return;
    if (st == MF_FAILED) {
        g_snd.fetch = SND_FAILED;
        ReplyVer(g_host->wireVer, 21, kAckFail, "gun sounds: '%s' could not be downloaded -- %s", g_snd.key, FetchWhy("gunsounds"));
        return;
    }
    HANDLE f = CreateFileAnsi(g_snd.path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, 0);
    DWORD got = 0;
    bool ok = false;
    if (f != INVALID_HANDLE_VALUE) {
        const DWORD len = GetFileSize(f, nullptr);
        if (len == g_snd.size && len >= 12) {
            g_snd.data = new (std::nothrow) uint8_t[len];
            ok = g_snd.data && ReadFile(f, g_snd.data, len, &got, nullptr) && got == len;
        }
        CloseHandle(f);
    }
    if (ok) ok = std::memcmp(g_snd.data, "SOLSSND1", 8) == 0;
    if (ok) {
        g_snd.dataLen = got;
        std::memcpy(&g_snd.count, g_snd.data + 8, 4);
        ok = g_snd.count > 0 && 12ull + 36ull * g_snd.count <= got;
    }
    if (!ok) {
        SndFreeAll();
        g_snd.fetch = SND_FAILED;
        ReplyVer(g_host->wireVer, 21, kAckFail, "gun sounds: '%s' is not a sound bank", g_snd.key);
        return;
    }
    if (!bass::Running()) {
        SndFreeAll();
        g_snd.fetch = SND_FAILED;
        ReplyVer(g_host->wireVer, 21, kAckFail, "gun sounds: no sound device for BASS");
        return;
    }
    g_snd.next = 0;
    g_snd.failedLoads = 0;
    g_snd.fetch = SND_LOADING;
}

void SndLoadOne() {
    const uint8_t* e = g_snd.data + 12 + 36u * g_snd.next;
    g_snd.next++;
    char key[25] = {};
    std::memcpy(key, e, 24);
    const uint8_t layer = e[24], var = e[25];
    uint32_t o = 0, len = 0;
    std::memcpy(&o, e + 28, 4); std::memcpy(&len, e + 32, 4);
    if (layer >= kSndLayers || var >= kSndVars || !len || o > g_snd.dataLen || len > g_snd.dataLen - o) { g_snd.failedLoads++; return; }
    int g = 0;
    while (g < g_snd.nGuns && strcmp(g_snd.guns[g].key, key) != 0) g++;
    if (g == g_snd.nGuns) {
        if (g_snd.nGuns >= kSndGuns) { g_snd.failedLoads++; return; }
        strncpy_s(g_snd.guns[g].key, key, _TRUNCATE);
        g_snd.nGuns++;
    }
    SndGun& gun = g_snd.guns[g];
    const DWORD smp = bass::SampleLoad(TRUE, g_snd.data + o, 0, len, kSndMaxPlays[layer], bass::kSampleOverPos);
    if (!smp) {
        if (g_snd.failedLoads++ < 3) Log("gun sounds: '%s' layer %u var %u would not decode (BASS error %d)", key, layer, var, bass::Error());
        return;
    }
    if (gun.n[layer] < kSndVars) gun.smp[layer][gun.n[layer]++] = smp;
    else bass::SampleFree(smp);
}

bool SndListener(CVector& pos, CVector& right) {
    CVector at = CamFront();
    pos = TheCamera.GetPosition();
    if (TheCamera.m_pRwCamera) {
        if (RwFrame* f = RwCameraGetFrame(TheCamera.m_pRwCamera)) {
            if (const RwMatrix* m = RwFrameGetLTM(f)) { pos = CVector(m->pos.x, m->pos.y, m->pos.z); at = CVector(m->at.x, m->at.y, m->at.z); }
        }
    }
    const float l = std::sqrt(at.x * at.x + at.y * at.y);
    if (l < 1e-3f) { right = CVector(1.0f, 0.0f, 0.0f); return true; }
    right = CVector(at.y / l, -at.x / l, 0.0f);
    return true;
}

constexpr DWORD kSndTailFadeMs = 120;

void SndStart(const SndPlay& p) {
    if (!p.smp || p.vol <= 0.0005f) return;
#ifdef SPIKE_MONOLITH
    if (!(p.own && p.tail)) {
        const float at[3] = { p.src.x, p.src.y, p.src.z };
        const bool took = acoustics::GunShot(p.ped, at, p.car, p.own, p.own || !p.wet, p.smp, p.vol, p.freq, p.tail);
        if (p.wet || (took && !p.own)) return;
    }
#endif
    if (p.wet) return;
    const DWORD ch = bass::SampleGetChannel(p.smp, FALSE);
    if (!ch) return;
    bass::SetAttr(ch, bass::kAttribVol, p.vol > 1.0f ? 1.0f : p.vol);
    bass::SetAttr(ch, bass::kAttribPan, p.pan);
    bass::SetAttr(ch, bass::kAttribFreq, p.freq);
    if (p.tail) {
        for (SndTail& t : g_sndTails) {
            if (t.ped == p.ped && t.ch) {
                if (bass::IsActive(t.ch)) bass::SlideAttr(t.ch, bass::kAttribVol, 0.0f, kSndTailFadeMs);
                t.ch = 0; t.ped = nullptr;
            }
        }
        g_sndTails[g_sndTailNext] = { p.ped, ch };
        g_sndTailNext = (g_sndTailNext + 1) % static_cast<int>(sizeof(g_sndTails) / sizeof(g_sndTails[0]));
    }
    bass::Play(ch, FALSE);
}

void SndQueue(const SndPlay& p, unsigned delayMs) {
    if (!delayMs) { SndStart(p); return; }
    for (SndPlay& q : g_sndQ) {
        if (q.on) continue;
        q = p; q.due = GetTickCount() + delayMs; q.on = true;
        return;
    }
    SndStart(p);
}

DWORD SndPick(SndGun& g, int layer) {
    const int n = g.n[layer];
    if (!n) return 0;
    int v = static_cast<int>(SndRand() * n) % n;
    if (n > 1 && v == g.last[layer]) v = (v + 1) % n;
    g.last[layer] = static_cast<uint8_t>(v);
    return g.smp[layer][v];
}

bool SndShot(void* parent, int weaponType) {
    if (g_snd.fetch != SND_READY || !parent) return false;
    const int widx = WidxForPed(parent);
    if (widx < 0 || widx > 255 || g_snd.gunOf[widx] < 0) return false;
    const CatalogEntry* c = CatalogFor(widx);
    static const int8_t kStockType[13] = { 22, 23, 24, 28, 32, 29, 30, 31, 25, 27, 26, 33, 34 };
    const bool echoOnly = !c && widx >= 12 && widx <= 24 && weaponType == kStockType[widx - 12];
    if (!echoOnly && (!c || c->carrier != weaponType)) return false;
    SndGun& g = g_snd.guns[g_snd.gunOf[widx]];
    if (FrontEndMenuManager.m_bMenuActive) return !echoOnly;

    CVector cam, right;
    SndListener(cam, right);
    const CVector src = reinterpret_cast<CPed*>(parent)->GetPosition();
    const CVector v(src.x - cam.x, src.y - cam.y, src.z - cam.z);
    const float d = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (d > kSndMaxDist) return !echoOnly;   // too far to hear, and no stock sample either

    float pan = d > 0.01f ? (v.x * right.x + v.y * right.y) / d : 0.0f;
    pan = std::clamp(pan, -1.0f, 1.0f) * 0.75f * std::clamp(d / 3.0f, 0.0f, 1.0f);
    // CAEAudioHardware m_fEffectMasterScalingFactor * m_fEffectsFaderScalingFactor
    const float sfx = std::clamp(*reinterpret_cast<const float*>(kAudioHardware + 0x414) * *reinterpret_cast<const float*>(kAudioHardware + 0x41C), 0.0f, 1.0f);
    const float master = sfx * std::pow(10.0f, static_cast<float>(g_snd.master) / 20.0f) * g_snd.gainOf[widx];
    const float rd = d > 5.0f ? 5.0f / d : 1.0f;
    const float x = std::clamp((d - 30.0f) / 60.0f, 0.0f, 1.0f);
    const float wFar = x * x * (3.0f - 2.0f * x);
    const float aClose = rd, aFar = std::pow(rd, 0.83f), aTail = std::pow(rd, 0.5f);
    unsigned delay = d > 20.0f ? static_cast<unsigned>(d / 343.0f * 1000.0f) : 0u;
    float tailScale = 1.0f;
    bool own = false, wetReady = false;
    CEntity* car = nullptr;
#ifdef SPIKE_MONOLITH
    own = parent == LocalPed();
    wetReady = acoustics::GunsReady();
    tailScale = acoustics::GunTail();
    CPed* shooter = reinterpret_cast<CPed*>(parent);
    car = shooter->bInVehicle ? shooter->m_pVehicle : nullptr;
    if (wetReady && !own) delay = delay > 40u ? delay - 40u : 0u;
#endif
    const float freq = 44100.0f * (0.98f + 0.04f * SndRand());

    if (g_sndLogged[widx] < 2) {
        g_sndLogged[widx]++;
        Log("gun sounds: widx %u '%s' at %.0f m: close %.2f far %.2f tail %.2f, pan %.2f, %u ms late%s",
            widx, g.key, d, master * aClose * (1 - wFar), master * aFar * wFar, master * aTail, pan, delay,
            echoOnly ? " (SA's own shot + the echo)" : "");
    }
    if (wFar < 1.0f) {
        if (!echoOnly) SndQueue({ 0, SndPick(g, 0), master * aClose * (1.0f - wFar), pan, freq, parent, false, false, src, own, false, car }, delay);
        else if (wetReady) SndQueue({ 0, SndPick(g, 0), master * aClose * (1.0f - wFar), pan, freq, parent, false, false, src, own, true, car }, delay);
        SndQueue({ 0, SndPick(g, 1), master * aTail * (1.0f - wFar) * tailScale, pan * 0.6f, freq, parent, true, false, src, own, false, car }, delay);
    }
    if (wFar > 0.0f) {
        if (!echoOnly) SndQueue({ 0, SndPick(g, 2), master * aFar * wFar, pan, freq, parent, false, false, src, own, false, car }, delay);
        SndQueue({ 0, SndPick(g, 3), master * aTail * wFar * tailScale, pan * 0.6f, freq, parent, wFar >= 1.0f, false, src, own, false, car }, delay);
    }
    return !echoOnly;
}

void SndFrame() {
    static unsigned s_frame = 0xFFFFFFFFu;
    if (GameFrame() == s_frame) return;
    s_frame = GameFrame();
    if (g_snd.fetch == SND_READY) {
#ifdef SPIKE_MONOLITH
        acoustics::GunBank();
#endif
        const unsigned now = GetTickCount();
        for (SndPlay& q : g_sndQ) {
            if (!q.on || static_cast<int>(now - q.due) < 0) continue;
            q.on = false;
            SndStart(q);
        }
        return;
    }
    if (g_snd.fetch != SND_LOADING) return;
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    do {
        if (g_snd.next >= g_snd.count) break;
        SndLoadOne();
        QueryPerformanceCounter(&b);
    } while ((b.QuadPart - a.QuadPart) * 1000 < f.QuadPart * 2);
    if (g_snd.next < g_snd.count) return;
    delete[] g_snd.data;   // BASS keeps its own decoded copy
    g_snd.data = nullptr; g_snd.dataLen = 0;
    g_snd.fetch = SND_READY;
    const int found = SndMap();
    Log("gun sounds: '%s' ready, %d guns, %u entries (%u failed)", g_snd.key, g_snd.nGuns, g_snd.count, g_snd.failedLoads);
    ReplyVer(g_host->wireVer, 21, found == g_snd.nRows && !g_snd.failedLoads ? kAckInfo : kAckFail, "gun sounds: %d/%d", found, g_snd.nRows);
}

void SndShutdown() {
#ifdef SPIKE_MONOLITH
    if (SpikeSwapStopping() && g_snd.fetch == SND_READY && g_snd.nGuns) {
        SndCarry c{};
        c.magic = kSndCarryMagic; c.layout = kSndCarryLayout;
        strncpy_s(c.key, g_snd.key, _TRUNCATE); strncpy_s(c.sha, g_snd.sha, _TRUNCATE); strncpy_s(c.path, g_snd.path, _TRUNCATE);
        c.size = g_snd.size; c.nGuns = g_snd.nGuns;
        std::memcpy(c.guns, g_snd.guns, sizeof c.guns);
        SpikeSndPark(&c, sizeof c);
        std::memset(g_snd.guns, 0, sizeof(g_snd.guns));
        g_snd.nGuns = 0;
    } else {
        SndDropParked();
    }
#endif
    SndFreeAll();
    g_snd.fetch = SND_OFF;
    g_snd.nRows = 0;
    std::memset(g_snd.gunOf, -1, sizeof(g_snd.gunOf));
}

#ifdef SPIKE_MONOLITH
constexpr int kAeWeaponFire = 145;
unsigned g_dryClicks = 0;

void DryClick(CPed* p, int type) {
    int use = type;
    if (const CatalogEntry* c = CatalogFor(WidxForPed(p))) if (c->carrier == type) use = BaseSoundOf(*c);
    GunSfx s{};
    if (!GunSfxFor(use, s) && !GunSfxFor(type, s)) return;
    if (g_dryClicks++ < 3) Log("empty gun: click, gun %d (sound of %d, dry %d)", type, use, s.dry);
    reinterpret_cast<PlayGunSoundsFn>(kFnPlayGunSounds)(&p->m_weaponAudio, p, s.dry, -1, -1, -1, -1, kAeWeaponFire, s.vol, s.speed, 1.0f);
}

constexpr uint8_t kOpDryClick = 47;
void DryReport() {
    static DWORD s_last = 0;
    const DWORD now = GetTickCount();
    if (now - s_last < 100 || !g_host || !g_host->SendAck) return;
    s_last = now;
    g_host->SendAck(g_host->wireVer, kOpDryClick, kAckAction, "click");
}

void DoDryClick(const uint8_t* d, size_t n, size_t off) {
    if (off + 2 > n) return;
    CPed* p = PedOfPlayer(d[off] | (d[off + 1] << 8));
    if (!p || p == LocalPed()) return;
    const int slot = static_cast<int>(p->m_nSelectedWepSlot);
    if (slot < 2 || slot > 6 || p->m_aWeapons[slot].m_eWeaponType == WEAPONTYPE_UNARMED) return;
    DryClick(p, static_cast<int>(p->m_aWeapons[slot].m_eWeaponType));
}

void DryTrigger() {
    static bool s_down = false;
    CPed* p = LocalPed();
    CPad* pad = CPad::GetPad(0);
    const int slot = p ? static_cast<int>(p->m_nSelectedWepSlot) : -1;
    if (!pad || slot < 2 || slot > 6 || !emptygun::On() || (p->bInVehicle && !DriveByOf(p))) { s_down = false; return; }
    const CWeapon& w = p->m_aWeapons[slot];
    if (w.m_eWeaponType == WEAPONTYPE_UNARMED || w.m_nAmmoInClip || w.m_nAmmoTotal) { s_down = false; return; }
    const bool down = pad->NewState.ButtonCircle != 0 && !pad->DisablePlayerControls;
    if (down && !s_down) {
        DryClick(p, static_cast<int>(w.m_eWeaponType));
        DryReport();
    }
    s_down = down;
    pad->NewState.ButtonCircle = 0;
}
#endif
