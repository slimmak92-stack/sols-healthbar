#pragma once
#include <cstdint>
// Minimal host interface OwnBubble expects. Nothing in this project calls ownbubble::OnOp yet,
// so SendAck is only used if you wire an op source in.
struct HostApi {
    uint32_t wireVer = 0;
    void (*SendAck)(uint32_t wireVer, uint8_t op, uint8_t code, const char* msg) = nullptr;
};
