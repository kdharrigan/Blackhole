// ---------------------------------------------------------------------------
// bh_assets.h -- the baked lookup tables, resident in flash .rodata
//
// PLAN_2 sec.3 rule 2: LUTs live in flash, never PSRAM.  Flash is on a separate
// SPI bus from the octal PSRAM, so a const LUT read does not compete with the
// LCD peripheral's continuous scan-out of the framebuffer.  Never memcpy these
// into PSRAM "to make them faster" -- it does the opposite.
//
// The arrays themselves are generated from assets/*.bin by tools/bin2header.py
// (run automatically by the PlatformIO pre-build script; run it by hand for the
// Arduino IDE).  Regenerate both the binaries and these headers together --
// bh_render_init() checks the sizes and refuses to start if they disagree.
// ---------------------------------------------------------------------------
#pragma once

#include <stdint.h>
#include "bh_config.h"   // pulls in bh_meta.h and BH_FEED_GLOW

#ifdef __cplusplus
extern "C" {
#endif

// r, phi, gain per hit slot.  r == BH_R_MISS means the ray missed the disk.
typedef struct __attribute__((packed)) {
    uint8_t r;
    uint8_t phi;
    uint8_t gain;      // quantised g * Tn, scaled by sub-pixel coverage
} bh_hit_t;

typedef struct __attribute__((packed)) {
    bh_hit_t hit[BH_HIT_SLOTS];
} bh_ray_t;

// One baked stream-fan row: azimuth offset from the fan's entry azimuth, the
// sheet's gaussian width in overlay bins, and its amplitude.
typedef struct __attribute__((packed)) {
    uint8_t phi;
    uint8_t sigma;
    uint8_t amp;
} bh_traj_row_t;

// One step of the tidal-disruption path: where a distant star APPEARS as it
// falls in.  Baked by inverting the escape map, so the double image, its
// separation and the Einstein ring come from the same geodesics as the disk.
// One lensed image, as an arc.  A point image, a stretched arc and a full
// Einstein ring differ only in `span`, so there is no special case anywhere.
typedef struct __attribute__((packed)) {
    uint8_t r;     // radius from frame centre, render-grid pixels
    uint8_t a;     // centre angle, 0..255 over a full turn
    uint8_t span;  // half-extent, 0..255 over pi.  small = a point
    uint8_t b;     // brightness
} bh_star_img_t;

typedef struct __attribute__((packed)) {
    bh_star_img_t img[2];
} bh_star_step_t;

// Pointers rather than arrays: the firmware points them at the embedded
// .rodata blobs at static-init time, and test/host_render points them at the
// same assets/*.bin loaded from disk.  That is what lets the host harness
// exercise the *actual* firmware inner loop instead of a re-implementation.
extern const uint8_t  *bh_ray_data;      // BH_RENDER_W*H*BH_RAY_STRIDE
extern const uint16_t *bh_sky_data;      // BH_RENDER_W*H, RGB565
extern const uint8_t  *bh_turb_data;     // BH_TURB_N * BH_TURB_N
extern const uint8_t  *bh_ramp_data;     // BH_RAMP_N * 3, RGB888
extern const uint8_t  *bh_traj_data;     // BH_N_TRAJ * BH_TRAJ_ROWS * 3
extern const uint8_t  *bh_snd_data;      // BH_RENDER_W*H*2  (phase, amp|tint)
extern const uint8_t  *bh_snd_front_data;// 256, wavefront x packet envelope
extern const uint8_t  *bh_snd_ramp_data; // 256*3, additive acoustic ramp
extern const uint8_t  *bh_star_data;     // BH_STAR_STEPS * 8, TDE image path
#if BH_FEED_GLOW
extern const uint16_t *bh_screen_data;   // BH_RENDER_W*H, (angle<<8)|radius
#endif

// Sizes as generated, so bh_render_init() can prove the blobs match bh_meta.h.
extern uint32_t bh_ray_size;
extern uint32_t bh_sky_size;
extern uint32_t bh_turb_size;
extern uint32_t bh_ramp_size;
extern uint32_t bh_traj_size;
extern uint32_t bh_snd_size;
extern uint32_t bh_snd_front_size;
extern uint32_t bh_snd_ramp_size;
extern uint32_t bh_star_size;
#if BH_FEED_GLOW
extern uint32_t bh_screen_size;
#endif

#define BH_RAY_AT(i)  ((const bh_ray_t *)(bh_ray_data + (size_t)(i) * BH_RAY_STRIDE))
#define BH_TRAJ_AT(t) ((const bh_traj_row_t *)(bh_traj_data + \
                       (size_t)(t) * BH_TRAJ_ROWS * 3))

#ifdef __cplusplus
}
#endif
