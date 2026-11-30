#pragma once

// this file exists to cross the arm/thumb boundary - allowing the arm code to see the GMA object leads to multi
// definitions
#include <cstdint>
[[nodiscard]] void* allocMaxSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr);

[[nodiscard]] void* allocLowSpeed(uint32_t requiredSize, void* thingNotToStealFrom = nullptr);

extern "C" {
[[nodiscard]] void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam);
void delugeDealloc(void* address);
}
