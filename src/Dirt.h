#pragma once

namespace dirt {

// Standalone client-side vehicle dirt fix (GTA SA 1.0 US):
//  - rebuilds the blank grime textures from models/generic/vehicle.txd
//  - makes every car render its own dirt level (needs SilentPatch's SetDirtTextures)
void Install(void (*log)(const char* line));

}
