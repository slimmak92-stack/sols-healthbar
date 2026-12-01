# chabar.asi

Optimized C++ `.asi` port of `chabar.lua` for GTA San Andreas / SA-MP (`0.3.7-R1` & `0.3.7-R3-1`).

## Building on GitHub Actions
1. Extract this ZIP and push its contents to the root of a GitHub repository.
2. Open the **Actions** tab in your repository and select **Build chabar.asi (x86)**.
3. Download the compiled `chabar.asi` from the workflow **Artifacts** (`chabar-asi-x86`).
4. Place `chabar.asi` in your GTA San Andreas root folder (requires an ASI loader).

## Local Build (Visual Studio / CMake)
```bat
cmake -B build -A Win32
cmake --build build --config Release
```

## Extra modules (src/)
- `EarlyPatches` – pool/cache enlargements, video-mode fix, load guards (run first in the init thread)
- `FpsFixes` – frame-rate dependent fixes (doors, swimming, siren/horn, etc.)
- `SampDamageFix` – keeps EBX in samp's ComputeDamageResponse hook (R1)
- `OwnBubble` – draws your own SA-MP chat bubble when a trusted server sends op 61 (R1 only; fed by the `Chabar_OwnBubble` / `Chabar_OwnBubbleClear` exports, see below)
- `LightPools` – lamp light pools also fall on large static objects (polled from the nametag hook)
- `ReloadRing` – ring around the screen centre while you reload a magazine weapon (own D3D code, EndScene hook; `src/core/ReloadRing.inl` is the original it was ported from)
- `Tracers` – glowing bullet streaks, read from the game's bullet-trace table (own D3D code, no plugin-sdk); `[tracers] HideStock=1` hides the game's thin line
- `spike_abi.h` – `SafeRead` / `SafeCopy` helpers
- `TypingBubble.h` – 15x15 alpha bitmap for the typing bubble (drawn by `main.cpp`)

No plugin-sdk needed: `gta_min.h` holds the few GTA SA 1.0 US structs/addresses they use. SafetyHook is fetched by CMake.

## Typing bubble
`TypingBubble.h` is drawn above a player's nametag by `main.cpp` while that player is marked as typing.
Marks come from the exported `Chabar_MarkTyping(x, y, z)` (`__stdcall`, exported under that plain name) (call it about every 0.2s per typing player; a mark lasts `kBubbleHoldSec`).
Set `kBubbleDebugAll = true` to preview the bubble above every player.

## Own chat bubble
`Chabar_OwnBubble(const char* text, unsigned rgb, unsigned ms)` shows `text` (max 144 chars, `0xRRGGBB`) above your head
for `ms` milliseconds; `Chabar_OwnBubbleClear()` hides it. Both are `__stdcall`, exported by plain name, R1 only.

## chabar.ini (next to chabar.asi, optional)
```ini
[modules]
EarlyPatches=1
FpsFixes=1
SampDamageFix=1
OwnBubble=1
LightPools=1
ReloadRing=1
Tracers=1
[tracers]
HideStock=1
[fpsfixes]
DisableSiren=1          ; default 1 (off): the siren/horn hook is the riskiest patch
SkipGroups=          ; e.g. doors,coasting,turn damping,rail wheels,burnout,buoyancy,heli rotor,ped push,swimming,swim splashes
```
Test the ring and tracers without shooting: `[debug]` / `TestDraw=1` draws a spinning ring and a fake tracer every 1.5 s.
Crashes are written to `chabar.log` as `CRASHLOG:` lines (address, module+offset, registers).

Test the bubble drawing without any typing source: put `[bubble]` / `ShowAll=1` in chabar.ini (draws it above every player).

[bubble] OffsetX/OffsetY nudge the small bubble icon (left of the health bar). Y: bigger = higher.

[bar] OffsetX/OffsetY nudge the health bar (px, + = right/down) to line it up with SA-MP's hourglass icon.

## src/Core.cpp, src/core and assets/anims
- `src/Core.cpp` – the SOLS weapon-logic core that includes the `src/core/*.inl` files. NOT in `CMakeLists.txt`: it needs ~40 headers, plugin-sdk and the SOLS shim (hooks, RPC, config) that are not in this project.
- `src/core/` – `.inl` fragments (aim camera, body/gun anims, drive-by, gun sounds, held weapon, reload ring, tracers) plus `Addresses.h`. They are not in `CMakeLists.txt` yet: they expect a host file that includes them and provides `Log`, `g_host` etc. `Update.inl` (self-updater) was removed on purpose.
- `assets/anims/` – `anims.ifp`, `python.ifp` (animation data, kept out of `src/core`).
