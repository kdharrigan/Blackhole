#pragma once
#include <stdint.h>
#include "bh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t render_us, blit_us, frame_us;
    uint32_t frames;
    float    fps;
    uint32_t free_internal, free_psram;
    uint32_t p50_us, p99_us;
} bh_perf_t;

void bh_hud_frame(uint32_t render_us, uint32_t blit_us, uint32_t frame_us);
const bh_perf_t *bh_hud_stats(void);
void bh_hud_report(uint32_t now_ms);   // periodic serial line; no-op if BH_HUD=0
void bh_hud_reset(void);

#ifdef __cplusplus
}
#endif
