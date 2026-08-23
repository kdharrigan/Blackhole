#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// GT911 over I2C.  Probes 0x5D then 0x14 -- which one answers is board-dependent
// and the wiki does not say, so it is resolved at runtime rather than guessed.
bool bh_touch_init(void);

// True while a finger is down.  Latency to the fade start must stay under
// 100 ms (acceptance criterion 10), so this is polled every loop, not on a timer.
bool bh_touch_pressed(void);

// Drop any pending touch, so the press that dismissed the screensaver does not
// also reach the application UI.
void bh_touch_flush(void);

uint8_t bh_touch_address(void);

#ifdef __cplusplus
}
#endif
