#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "bh_config.h"
#include "bh_render.h"

#ifdef __cplusplus
extern "C" {
#endif

// One resolved light source around the bezel, as reconstructed by the sensor
// ring (or synthesised for testing).
typedef struct {
    float theta;    // bezel angle in radians, 0 = top of the panel, clockwise
    float weight;   // 0..1 feed rate
    float conc;     // angular concentration -> stream width
} bh_lobe_t;

void bh_feed_init(bh_frame_t *f);

// Decay the overlay one frame's worth.  The stream fades on its own, so a lamp
// that stops shining stops feeding without any extra bookkeeping.
void bh_feed_decay(bh_frame_t *f);

// Play the baked fan for each active lobe into the overlay at time `t_ms`.
void bh_feed_deposit(bh_frame_t *f, const bh_lobe_t *lobes, int n, uint32_t t_ms);

// Rebuild the two 256-entry bezel-glow tables.  Cheap; call it per frame.
void bh_feed_glow(bh_frame_t *f, const bh_lobe_t *lobes, int n);

#ifdef __cplusplus
}
#endif
