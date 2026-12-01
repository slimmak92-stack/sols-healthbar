#pragma once
#include <cstdint>
// Minimal host interface OwnBubble expects. ownbubble::OnOp is fed by the exports Chabar_OwnBubble /
// Chabar_OwnBubbleClear in main.cpp (SendAck stays null there: nobody to answer).
struct HostApi {
    uint32_t wireVer = 0;
    void (*SendAck)(uint32_t wireVer, uint8_t op, uint8_t code, const char* msg) = nullptr;
};
