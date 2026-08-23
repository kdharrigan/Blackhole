#pragma once
#include <stdint.h>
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

#ifdef __cplusplus
}
#endif
