// ---------------------------------------------------------------------------
// bh_render.h -- the LUT renderer
// ---------------------------------------------------------------------------
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "bh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// Per-frame state the inner loop needs.  Kept in one struct so the host test
// harness (test/host_render) can drive exactly the same code as the firmware.
typedef struct {
    uint8_t  phase[256];                                   // -Omega(r)*t, u8
    uint8_t  overlay[BH_OVERLAY_NR * BH_OVERLAY_NPHI];     // feed, disk (r,psi)
    uint8_t  glow_ang[256];                                // bezel glow by angle
    uint8_t  glow_rad[256];                                // ... by screen radius
    uint16_t fade_q8;      // global software gain, 0..256 (screensaver fade)
    bool     glow_active;
} bh_frame_t;

// The internal-SRAM index buffer.  One byte per render pixel: 0 means "no disk
// here, show the baked sky", anything else indexes the shading ramp.  Holding
// an index rather than RGB565 halves the buffer (57.6 KB instead of 115.2 KB)
// and, more importantly, leaves enough precision to dither at *destination*
// resolution during the blit.
extern uint8_t *bh_index_buf;

// The acoustic layer, one byte per render pixel: bit 7 is the tint (0 = outer
// teal, 1 = the plunging orange inside r=2), bits 0..6 the intensity.  The byte
// indexes bh_snd_ramp_data directly, so the blit needs no branch beyond "is it
// nonzero".  NULL when the acoustic layer is compiled out.
extern uint8_t *bh_snd_buf;

// Returns false and logs if the embedded blobs disagree with bh_meta.h, or if
// the internal-SRAM allocation fails.
bool bh_render_init(void);
void bh_render_deinit(void);

// Rebuild the 256-entry differential-rotation phase table for time `t_ms`.
void bh_render_phase(bh_frame_t *f, uint32_t t_ms);

// Render rows [y0, y1) of the index buffer.  Safe to call concurrently from
// both cores with disjoint row ranges: it touches only internal SRAM and flash.
void bh_render_rows(const bh_frame_t *f, int y0, int y1);

// Whole frame, splitting across cores when BH_DUAL_CORE is set.
void bh_render_frame(const bh_frame_t *f);

// March the acoustic wavefronts to time `t_ms` and scale them by `gain`
// (0..256, driven by the microphone).  gain == 0 clears the layer and costs
// almost nothing, so silence is free.
void bh_render_acoustic(uint32_t t_ms, uint16_t gain);

#ifdef __cplusplus
}
#endif
