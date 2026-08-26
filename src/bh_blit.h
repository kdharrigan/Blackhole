#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "bh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// 2x upscale + ordered dither of the index buffer into an RGB565 framebuffer.
// `dst` must hold BH_PANEL_W * BH_PANEL_H uint16_t.  `frame` animates the Bayer
// matrix offset.
//
// Call this from ONE core only.  PLAN_2 sec.3 rule 3: touching PSRAM from both
// cores during a frame is a documented cause of a permanent horizontal image
// shift on the ESP32-S3 RGB peripheral.
void bh_blit(uint16_t *dst, uint32_t frame);

// Interpolate the index across the 2x upscale instead of repeating it, so the
// disk's filaments stop stair-stepping.  Costs blit time and no flash; see the
// note above blit_smooth() in bh_blit.cpp.  Compile-time default is
// BH_BLIT_SMOOTH; this switches it at runtime so one build can measure both.
void bh_blit_set_smooth(bool on);
bool bh_blit_smooth(void);

#ifdef __cplusplus
}
#endif
