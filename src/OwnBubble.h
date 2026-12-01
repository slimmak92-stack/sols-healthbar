#pragma once
#include <cstddef>
#include <cstdint>

struct HostApi;

namespace ownbubble {
void Install(uintptr_t sampBase, void (*log)(const char* line));
void Uninstall();
void OnOp(const uint8_t* d, size_t n, size_t off, const HostApi* host);
void Reset();
}
