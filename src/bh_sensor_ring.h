#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "bh_config.h"
#include "bh_feed.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float zone[RING_ZONES];    // log2(R) deviation from the ring mean
    float ambient;             // mean log2(R): drives accretion rate + backlight
    float centroid_deg;        // strongest lobe direction
    float conc;                // angular concentration of the strongest lobe
    float flux;                // total excess
    int   n_lobes;
    bh_lobe_t lobe[RING_MAX_LOBES];
    bool  valid;
} bh_ring_state_t;

// A source of raw per-zone ADC readings in millivolts.  The default
// implementation drives a CD74HC4067 mux into an ADS1115; the synthetic one
// lets the whole feed path be developed and soaked with no hardware fitted.
// Reads one zone: (out_millivolts, zone_index) -> ok
typedef bool (*bh_zone_reader_t)(float *mv_out, int zone);

void bh_ring_init(bh_zone_reader_t reader);
void bh_ring_use_synthetic(float lamp_deg, float width_deg, float amplitude);

// Non-blocking; performs at most one channel conversion per call.  Returns true
// on the call that completes a full sweep.
bool bh_ring_tick(uint32_t now_ms, float frame_mean_luminance);

const bh_ring_state_t *bh_ring_state(void);

// Calibration, both mandatory (PLAN_2 sec.6), both stored in NVS.
//   uniform: ring under a genuinely uniform source (white box, not a desk lamp)
//   selffeed: dark room, ramps the backlight and records dV/dL per channel
bool bh_ring_calibrate_uniform(void);
bool bh_ring_calibrate_selffeed(void);
bool bh_ring_load_calibration(void);

#ifdef __cplusplus
}
#endif
