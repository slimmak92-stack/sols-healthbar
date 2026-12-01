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

## Modules (src/)
- `main.cpp` – circle health/armour bar, drain trail, typing bubble, nametag font shrink
- `EarlyPatches` – pool/cache enlargements, video-mode fix, load guards
- `FpsFixes` – frame-rate dependent fixes (doors, swimming, siren/horn, etc.)
- `SampDamageFix` – keeps EBX in samp's ComputeDamageResponse hook (R1)
- `Dirt` – rebuilds blank vehicle grime textures from vehicle.txd and renders each car's own dirt level (needs SilentPatch)
- `LightPools` – lamp light pools also fall on large static objects
- `ReloadRing` – ring around the screen centre while reloading (EndScene hook)
- `Labels` – hooks samp's 3D-label text draw: `{FAFA01}` in a nametag draws samp's hourglass (AFK) glyph, `{FAFA02}` marks the player as typing (chabar draws its own bubble). Needs 0.3DL R1 offsets, signature-checked
- typing bubble bitmap is embedded in `main.cpp`
- `spike_abi.h` / `gta_min.h` – `SafeRead` / `SafeCopy` helpers and the few GTA SA 1.0 US structs used

No plugin-sdk needed. MinHook and SafetyHook are fetched by CMake.

## Typing bubble
Exported `Chabar_MarkTyping(x, y, z)` (`__stdcall`, plain name): call about every 0.2 s per typing player; a mark lasts `kBubbleHoldSec`.

## chabar.ini (next to chabar.asi, optional)
```ini
[modules]
EarlyPatches=1
FpsFixes=1
SampDamageFix=1
LightPools=1
ReloadRing=1
Dirt=1
Labels=1
[labels]
HideTyping=0
[dirt]
Rate=1.0
RemoteCars=1
[fpsfixes]
DisableSiren=1
SkipGroups=
[bar]
OffsetX=0
OffsetY=0
[bubble]
OffsetX=0
OffsetY=0
ShowAll=0
[debug]
TestDraw=0
```
Crashes are written to `chabar.log` as `CRASHLOG:` lines.
