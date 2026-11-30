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
- `spike_abi.h` – `SafeRead` / `SafeCopy` helpers
- `TypingBubble.h` – 15x15 alpha bitmap for a typing bubble (data only, not drawn yet)

These need **plugin-sdk** (DK22Pac) built for GTA SA 1.0 US. Pass its folder with
`-DPLUGIN_SDK_DIR=...` or the `PLUGIN_SDK_DIR` env var, and put `plugin.lib` in `<PLUGIN_SDK_DIR>/output/lib/`.

## Typing bubble
`TypingBubble.h` is drawn above a player's nametag by `main.cpp` while that player is marked as typing.
Marks come from the exported `Chabar_MarkTyping(x, y, z)` (call it about every 0.2s per typing player; a mark lasts `kBubbleHoldSec`).
Set `kBubbleDebugAll = true` to preview the bubble above every player.
