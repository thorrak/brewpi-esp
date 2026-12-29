#pragma once
#include <cstdint>
struct NativeTicks {
    uint16_t seconds() const { return 0; }
    uint16_t timeSince(uint16_t) const { return 0; }
};
inline NativeTicks ticks;
