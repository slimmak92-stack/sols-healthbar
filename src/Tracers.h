#pragma once
#include <d3d9.h>

namespace tracers {
// world (x,y,z) -> screen (x,y,z); false when off-screen / behind the camera
using ProjectFn = bool (*)(const float* world, float* screen);
// Once per frame (EndScene hook): picks up the game's bullet traces and draws moving tracer streaks.
// true once, after the first real shot was picked up (for the log)
bool TakeFirstSeen();
void SetTest(bool on);
void SetLog(void (*log)(const char* line));
void Draw(IDirect3DDevice9* dev, ProjectFn project, bool hideStock);
}
