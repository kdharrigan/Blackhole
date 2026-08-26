// ---------------------------------------------------------------------------
// bh_config.h -- every tunable in one place (PLAN_2 sec.12)
//
// Values that describe the *baked* data (render size, disk radii, ramp domain,
// Keplerian table) live in the generated src/bh_meta.h and must not be
// duplicated here -- changing those means re-running tools/generate_lut.py.
// ---------------------------------------------------------------------------
#pragma once

#include "bh_meta.h"

// --- render -----------------------------------------------------------------

// Split the per-frame render across both cores.  Each core owns a horizontal
// band of the *internal SRAM* index buffer; PSRAM is never touched from two
// cores inside a frame (Espressif documents that as a cause of permanent
// horizontal image shift on RGB panels).  Drop to 0 if the measured speedup is
// under 1.5x -- the join overhead is not free.
#ifndef BH_DUAL_CORE
#define BH_DUAL_CORE 1
#endif

// Ordered 4x4 Bayer dither on the 888->565 conversion.  Not optional: RGB565
// contours visibly in the dark falloff around the shadow without it.
#ifndef BH_DITHER
#define BH_DITHER 1
#endif

// Animating the dither offset per frame trades a fixed pattern for temporal
// averaging -- which only works if the eye integrates the frames.  At this
// board's ~14 fps it does not: measured on a completely frozen scene, moving
// the offset changes 11.7% of the panel every frame by about 7/255, and that
// reads as crawling grain over the whole image.  It costs nothing to leave
// off, because shifting a tiled mask does not change its spatial statistics --
// the banding figure is identical either way.  Turn it back on if this ever
// runs above ~40 fps, where the averaging would actually be perceived.
#ifndef BH_DITHER_ANIMATE
#define BH_DITHER_ANIMATE 0
#endif

// Interpolate the index across the 2x upscale rather than repeating it.  The
// blit is this board's frame-rate bottleneck, so this is off until measured on
// hardware: -DBH_BLIT_SMOOTH=1.
#ifndef BH_BLIT_SMOOTH
#define BH_BLIT_SMOOTH 0
#endif

// Acoustic layer: microphone-driven wavefronts falling into the hole.
// Costs 2 B/px of flash (115 KB at 240x240) plus 1 B/px of internal SRAM.
#ifndef BH_ACOUSTIC
#define BH_ACOUSTIC 1
#endif

// Bezel entry glow (needs bh_screen.bin, 2 B/px of flash).  Compile out to
// save 115 KB if the sensor ring is not fitted.
#ifndef BH_FEED_GLOW
#define BH_FEED_GLOW 1
#endif

// Below this ramp index the glow is left as sky, so a faint glow does not
// erase the starfield behind it.
#define BH_GLOW_MIN_INDEX 8

// Bounce-buffer lines.  The LCD peripheral normally DMAs the framebuffer
// straight out of PSRAM; when the blit is hammering the same bus, the DMA
// underruns and the image slides sideways AND STAYS THERE -- the permanent
// horizontal shift of PLAN_2 sec.3 rule 3 and sec.10.  In bounce mode the DMA
// instead reads small internal-SRAM buffers that the driver refills from PSRAM
// in efficient bursts, which decouples scan-out from blit contention.
//
// PLAN_2 sec.3 calls this "a Phase-6 experiment only".  The experiment is now
// warranted: the symptom it addresses is on the panel.
//
// Costs 2 x LCD_H_RES x lines x 2 B of internal SRAM (10 lines = 19.2 KB).
// Set to 0 to go back to direct PSRAM scan-out.
#ifndef BH_BOUNCE_LINES
#define BH_BOUNCE_LINES 10
#endif

// Copy the small, randomly-addressed LUTs from flash into internal SRAM at
// boot (~66 KB).  Measured on hardware this is worth several milliseconds a
// frame: see the note in bh_render.cpp.  Set to 0 to keep everything in flash
// and measure the difference for yourself.
#ifndef BH_HOIST_TABLES
#define BH_HOIST_TABLES 1
#endif

// Adaptive frame pacing.  The panel swaps buffers on VSYNC, so a frame whose
// work lands just over one refresh period slips to the next one and the frame
// rate beats between two values -- which looks far worse than simply running
// at the lower one.  With this on, the renderer picks a whole number of
// refreshes per frame and holds it, so the cadence is steady.  Set to 0 to
// free-run (and to see the beating for yourself).
#ifndef BH_FRAME_PACE
#define BH_FRAME_PACE 1
#endif

// How often the touch controller is polled, in ms.  Every loop iteration is an
// I2C transaction in the middle of the frame path; 20 ms is 50 Hz, well inside
// the 100 ms dismissal budget of acceptance criterion 10.
#ifndef BH_TOUCH_POLL_MS
#define BH_TOUCH_POLL_MS 20u
#endif

// --- idle manager (PLAN_2 sec.5 Phase 5) ------------------------------------

// Overridable from build_flags -- a 60 s wait is right in service but tedious
// while bringing the thing up, so e.g. -DBH_IDLE_MS=5000 during testing.
#ifndef BH_IDLE_MS
#define BH_IDLE_MS      60000u    // inactivity before the screensaver arms
#endif
#ifndef BH_FADE_IN_MS
#define BH_FADE_IN_MS    1500u
#endif
#ifndef BH_FADE_OUT_MS
#define BH_FADE_OUT_MS    400u
#endif

// Touch dismisses the screensaver (acceptance criterion 10).  Set to 0 to let
// it run uninterrupted -- useful while watching the simulation, since every
// stray touch otherwise fades it out and restarts the idle countdown.
#ifndef BH_TOUCH_DISMISS
#define BH_TOUCH_DISMISS 1
#endif

// --- tidal disruption event -------------------------------------------------

#ifndef BH_STAR_EVENT
#define BH_STAR_EVENT 1
#endif
#ifndef BH_STAR_FIRST_MS
#define BH_STAR_FIRST_MS     20000u   // first one, after the hole has settled
#endif
// The bake holds BH_STAR_COUNT distinct paths -- different source sizes,
// entry directions and closest approaches -- and one is drawn at random per
// event, avoiding the last four so repeats are not obvious.  The gap between
// them is random too: a fixed interval reads as a machine cycling, which is
// the opposite of what a rare event should feel like.
#ifndef BH_STAR_GAP_MIN_MS
#define BH_STAR_GAP_MIN_MS   45000u
#endif
#ifndef BH_STAR_GAP_MAX_MS
#define BH_STAR_GAP_MAX_MS  240000u
#endif
#ifndef BH_STAR_ONE_SHOT
#define BH_STAR_ONE_SHOT         0    // 1 = a single star, then never again
#endif

// The whole event runs about 100 s.  The approach carries most of it because
// that is where the lensing happens -- the images separating, brightening and
// closing into the ring is the part worth watching, and the bake gives 192
// steps to spend on it.  bh_star.cpp interpolates between them, so stretching
// this out glides rather than stepping.
#ifndef BH_STAR_APPROACH_MS
#define BH_STAR_APPROACH_MS  48000u   // the long fall in, ending at the ring
#endif
#ifndef BH_STAR_DISRUPT_MS
#define BH_STAR_DISRUPT_MS    2400u   // the flash, and the rate climbing
#endif
#ifndef BH_STAR_FEED_MS
#define BH_STAR_FEED_MS      18000u   // debris handed to the stream machinery
#endif
#ifndef BH_STAR_RELAX_MS
#define BH_STAR_RELAX_MS     32000u   // the disk cools back down
#endif

// Peak accretion-rate multiplier once the star is swallowed, Q8.  Real tidal
// disruptions are blue transients: the debris circularises into a hot, briefly
// near-Eddington flow, so the disk both brightens and climbs the shading ramp,
// whose top end is the hot, blueshifted one.  1.9x is where the INNER disk
// goes blue while the outer disk keeps its warm turbulent structure -- which
// is the real radial temperature gradient, T ~ r^-3/4, showing itself.  Push
// it to 2.3x and the whole disk saturates into a flat blue blob instead.
// It decays from here as t^(-5/3).
#ifndef BH_STAR_PEAK_Q8
#define BH_STAR_PEAK_Q8        486u   // 1.9x
#endif

// --- sensor ring (PLAN_2 sec.6) ---------------------------------------------

#define RING_ZONES        20
#define RING_PITCH_DEG    18.0f
#define RING_MAX_LOBES     3

// Trigger on the *derivative* against a slow baseline, never on level -- a lamp
// left on would otherwise mean an infinite stream.
#define RING_BASELINE_TAU_MS  120000.0f
#define RING_TRIGGER_DELTA    0.35f    // log2(R) units above baseline
#define RING_REFRACTORY_MS    1200u    // per lobe; a torch sweep must not fire
                                       // hundreds of events

// Bias resistor and supply, for R_i = R1 * V_i / (VBIAS - V_i)
#define RING_R1_OHMS      10000.0f
#define RING_VBIAS_MV      3300.0f

// Full 20-zone sweep period.  The CdS cells are far slower than this.
#define RING_SWEEP_MS       200u

// Ambient -> accretion rate.  Values are log2(ohms) of the cell resistance:
// a dark room puts a GL5528 near 30 kOhm through the divider (~15), a lit one
// near 500 Ohm (~9).  The floor keeps the disk visible in the dark.
#define BH_AMB_DARK_LOG2    15.0f
#define BH_AMB_BRIGHT_LOG2   9.0f
#define BH_ACCRETION_MIN_Q8 115     /* 0.45 */

// Feed overlay decay per frame, Q8.  248/256 gives a ~1.1 s half-life at 30 FPS.
#define BH_OVERLAY_DECAY_Q8 248

// --- microphone (PLAN_2 has no section for this; same rules as the ring) -----

// Sensitivity, all in dB above the room's own noise floor.
//
//   GATE  nothing below this at all.  This is the knob that matters: without a
//         gate, ordinary room tone sits a few dB over the floor and the display
//         breathes constantly.
//   FULL  excess that drives the acoustic layer to full brightness.
//   ONSET rise, in one tick, that counts as a transient (a clap).
//
// Raise GATE and ONSET to make it deafer, lower them to make it twitchier.
#ifndef BH_MIC_GATE_DB
#define BH_MIC_GATE_DB    6.0f
#endif
#ifndef BH_MIC_FULL_DB
#define BH_MIC_FULL_DB   26.0f
#endif
#ifndef BH_MIC_ONSET_DB
#define BH_MIC_ONSET_DB   9.0f
#endif

// --- panel ------------------------------------------------------------------

// Suspend the radios while the screensaver runs: Wi-Fi/BLE PSRAM traffic shows
// up as visible artifacts on an RGB panel.
#ifndef BH_SUSPEND_RADIO
#define BH_SUSPEND_RADIO 1
#endif

// --- diagnostics ------------------------------------------------------------

#ifndef BH_HUD
#define BH_HUD 1
#endif
#define BH_HUD_INTERVAL_MS 500u

// Frame-time log line to serial, for the 30-minute soak (acceptance sec.9).
#ifndef BH_FRAME_LOG
#define BH_FRAME_LOG 0
#endif
