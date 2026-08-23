// ---------------------------------------------------------------------------
// bh_star.h -- a distant star wanders in and is torn apart.
//
// The event runs in four acts:
//
//   APPROACH  a point source sweeps inward.  Its images are not faked: the
//             bake inverted the escape map, so the star genuinely doubles,
//             the two images separate, brighten, and merge into an Einstein
//             ring, all from the geodesics that draw the disk.
//   DISRUPT   inside the tidal radius it comes apart, in a flash.
//   FEED      the debris is handed to the ordinary stream machinery -- so it
//             is lensed, beamed and sheared by differential rotation for free.
//   RELAX     the disk settles back.
//
// Costs one baked table of BH_STAR_STEPS * 8 bytes and a few hundred pixels of
// splatting per frame.
// ---------------------------------------------------------------------------
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "bh_render.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_STAR_IDLE = 0,
    BH_STAR_APPROACH,
    BH_STAR_DISRUPT,
    BH_STAR_FEED,
    BH_STAR_RELAX,
} bh_star_phase_t;

void bh_star_init(void);

// Start an event now.  Called automatically on a timer; exposed so a touch or
// a loud enough sound could set one off.
void bh_star_trigger(uint32_t now_ms);

// Advances the state machine and deposits debris into the feed overlay.
// Call before bh_render_frame().
void bh_star_tick(uint32_t now_ms, bh_frame_t *f);

// Draws the star's images into the index buffer.  Call AFTER bh_render_frame()
// -- the star is in front of everything except the hole itself.  gain_q8 is
// the screensaver's own fade, so the star wakes and sleeps with the scene
// instead of appearing at full brightness through a fade.
void bh_star_splat(uint16_t gain_q8);

bh_star_phase_t bh_star_phase(void);

// Place the event at a point on its baked path (0..1), or -1 for none, and set
// the disruption flash directly.  For the host comparison and for demos.
void bh_star_set_phase(float ph, uint8_t flash);

#ifdef __cplusplus
}
#endif
