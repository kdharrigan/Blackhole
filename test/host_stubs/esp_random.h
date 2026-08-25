// Stub for the syntax check: the real one comes from ESP-IDF.  bh_star.cpp
// uses esp_random() only to seed its own PRNG per boot.
#pragma once
#include <stdint.h>
static inline uint32_t esp_random(void) { return 0u; }
