// ---------------------------------------------------------------------------
// bh_audio.h -- the microphone, as a driver for the acoustic layer.
//
// Same philosophy as the sensor ring (PLAN_2 sec.6), for the same reasons:
//
//   * work in the LOG domain -- loudness is multiplicative, so a dB excess over
//     a slow noise floor is meaningful where a raw amplitude is not;
//   * drive events from the DERIVATIVE, not the level, or a fan or a
//     conversation left running pins the display at full brightness forever;
//   * keep a refractory period so one clap is one event.
// ---------------------------------------------------------------------------
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float rms;            // block RMS, normalised 0..1
    float db;             // 20*log10(rms), floored
    float floor_db;       // slow noise-floor estimate
    float excess_db;      // db - floor_db, clamped at 0
    bool  onset;          // true on the frame a transient was detected
    float onset_level;    // 0..1 strength of the most recent transient
    bool  active;         // false when no codec answered: reports silence
    int16_t raw_peak;     // largest |sample| in the last block.  0 with an
                          // active codec means I2S is delivering nothing --
                          // a wiring or clock problem, not a gate problem.
} bh_audio_state_t;

// Returns false if no codec ACKed; the module then reports silence rather than
// garbage, and the acoustic layer simply stays dark.
bool bh_audio_init(void);

// Non-blocking. Drains whatever I2S has ready and updates the state.
void bh_audio_tick(uint32_t now_ms);

const bh_audio_state_t *bh_audio_state(void);

// The value the renderer wants: 0..256, combining the sustained level with a
// decaying impulse from the most recent transient.
uint16_t bh_audio_gain(uint32_t now_ms);

// Feed a synthetic level (0..1) instead of the microphone, for bench work and
// for exercising the visual with no codec fitted.
void bh_audio_use_synthetic(float level, bool pulse);

// Read the codec's registers back and report what is actually on the I2S bus.
// Build with -DBH_AUDIO_PROBE=1.  Exists because "the codec ACKed every write"
// and "every sample is zero" are both true at once on this board, and only a
// readback separates a bad register table from a clocking problem.
void bh_audio_probe(void);

// True when the level is coming from the synthetic generator rather than the
// microphone.  The HUD prints it, because a synthetic clap on a fixed cycle is
// otherwise indistinguishable from a working mic.
bool bh_audio_is_synthetic(void);

#ifdef __cplusplus
}
#endif
