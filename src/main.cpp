// ---------------------------------------------------------------------------
// main.cpp -- Black Hole Screensaver, Waveshare ESP32-S3-Touch-LCD-4B
//
// Build order matters here.  PLAN_2 sec.8 Phase 0 is a gate, not a suggestion:
// flash the unmodified vendor LVGL demo first, then hold BH_BRINGUP at 1 until
// solid R/G/B/white/black fill the panel cleanly.  Only then set it to 0.
// ---------------------------------------------------------------------------

#include <Arduino.h>

#include "bh_config.h"
#include "bh_display.h"
#include "bh_hud.h"
#include "bh_audio.h"
#include "bh_sensor_ring.h"
#include "bh_touch.h"
#include "screensaver.h"

// 1 = run the sec.2 colour gate forever and render nothing else.
#ifndef BH_BRINGUP
#define BH_BRINGUP 1
#endif

// With no sensor ring fitted, drive the feed from a synthetic lamp so the whole
// path can be developed and soaked (PLAN_2 sec.8 Phase 6).
#ifndef BH_SYNTHETIC_RING
#define BH_SYNTHETIC_RING 1
#endif

// Strength of the synthetic lamp, in percent.  0 = no lobe.
#ifndef BH_SYNTHETIC_LAMP_AMP
#define BH_SYNTHETIC_LAMP_AMP 0
#endif

// Simulate the panel flat under room lights instead of a single lamp.
#ifndef BH_ROOM_LIGHT
#define BH_ROOM_LIGHT 0
#endif
#ifndef BH_ROOM_LUX
#define BH_ROOM_LUX 150
#endif
// Bezel angle of the bright side. 0 = top, clockwise, so 315 is the TOP LEFT.
#ifndef BH_ROOM_TILT_DEG
#define BH_ROOM_TILT_DEG 315
#endif
// How much brighter that side is, in percent.
#ifndef BH_ROOM_FRAC
#define BH_ROOM_FRAC 85
#endif
// Slow modulation depth, percent.  Without it a steady light feeds once and
// then never again -- see the note in bh_sensor_ring.cpp.
#ifndef BH_ROOM_FLICKER
#define BH_ROOM_FLICKER 30
#endif

// Drive the acoustic layer from a synthetic pulse rather than the microphone,
// to see the wavefronts with no working codec.
#ifndef BH_SYNTHETIC_AUDIO
#define BH_SYNTHETIC_AUDIO 0
#endif
#ifndef BH_AUDIO_FORCE_SYNTH
#define BH_AUDIO_FORCE_SYNTH 0
#endif
#ifndef BH_AUDIO_PROBE
#define BH_AUDIO_PROBE 0
#endif

void setup()
{
    Serial.begin(115200);
    delay(300);
    Serial.println();
    Serial.println("Black Hole Screensaver");
    Serial.printf("  LUT %dx%d  hash %s\n", BH_RENDER_W, BH_RENDER_H, BH_LUT_HASH);
    Serial.printf("  panel %dx%d  ISCO period %u ms\n",
                  BH_PANEL_W, BH_PANEL_H, BH_ISCO_PERIOD_MS);

    // The PlatformIO banner reports the stock esp32-s3-devkitc-1 manifest
    // ("8 MB QD, No PSRAM"), not this board -- the qio_opi override is what
    // actually counts.  Check the real thing: two 450 KB framebuffers live in
    // PSRAM, so without it nothing downstream can work.
    const size_t psram = ESP.getPsramSize();
    Serial.printf("  PSRAM %u B  flash %u B\n",
                  (unsigned)psram, (unsigned)ESP.getFlashChipSize());
    if (psram < 4u * 1024 * 1024) {
        Serial.println("FATAL: no usable PSRAM. Check that platformio.ini still has");
        Serial.println("       board_build.arduino.memory_type = qio_opi");
        Serial.println("       and -DBOARD_HAS_PSRAM in build_flags.");
        for (;;) delay(1000);
    }

    bh_i2c_scan();

    if (!bh_display_init()) {
        Serial.println("display init failed -- check board_config.h");
        for (;;) delay(1000);
    }

#if BH_BRINGUP
    Serial.println("BRINGUP: colour gate. Set BH_BRINGUP 0 once the panel is clean.");
    for (;;) bh_display_test_pattern();
#else
    bh_display_set_backlight(255);
    bh_touch_init();

    bh_ring_init(nullptr);
#if BH_ROOM_LIGHT
    // The panel lying flat under room lighting: near-uniform overhead, a weak
    // tilt toward one fixture, and the real 2:1 cell spread.
    bh_ring_use_room_light((float)BH_ROOM_LUX, (float)BH_ROOM_TILT_DEG,
                           (float)BH_ROOM_FRAC / 100.0f,
                           (float)BH_ROOM_FLICKER / 100.0f);
#elif BH_SYNTHETIC_RING
    // A lamp at the given bezel angle.  Amplitude 0 means no lobe at all --
    // which is why the light feed was never visible before BH_ROOM_LIGHT.
    bh_ring_use_synthetic(300.0f, 22.0f, (float)BH_SYNTHETIC_LAMP_AMP / 100.0f);
#endif

#if BH_ACOUSTIC
#if BH_AUDIO_FORCE_SYNTH
    // Deliberately skip the hardware, so the acoustic layer can be judged while
    // the microphone is broken.  Announced loudly: a synthetic clap on a timer
    // looks exactly like a working mic, and mistaking one for the other costs
    // more time than having no sound at all.
    Serial.println("bh_audio: FORCED synthetic -- the real microphone is NOT read");
    bh_audio_use_synthetic(0.05f, true);
    bh_audio_init();
#else
    // Real microphone FIRST, synthetic only as a fallback.  Forcing synthetic
    // up front produced a clap every six seconds that looks exactly like a
    // working mic on a timer, which is worse than no sound at all -- you cannot
    // tell the simulation from the hardware.
    if (!bh_audio_init()) {
#if BH_SYNTHETIC_AUDIO
        Serial.println("bh_audio: falling back to a synthetic clap every 6 s");
        bh_audio_use_synthetic(0.05f, true);
        bh_audio_init();
#endif
    }
#if BH_AUDIO_PROBE
    bh_audio_probe();
#endif
#endif
#endif

    if (!screensaver_init()) {
        Serial.println("screensaver init failed");
        for (;;) delay(1000);
    }
    // Say it plainly.  This is a screensaver: the panel is black until the
    // idle timer expires, and "black screen, 0 fps" is what a crash looks like
    // too.  The one line that distinguishes them should not be cryptic.
    Serial.printf("ready -- the panel stays BLACK for %u s, then the hole "
                  "fades in.\n", (unsigned)(BH_IDLE_MS / 1000));
    Serial.println("       Touch resets that countdown. Build -e demo to arm "
                   "in 5 s with touch off.");
#endif
}

void loop()
{
    const uint32_t now = millis();

    // Rate-limited: every loop iteration is an I2C transaction, and polling it
    // flat out puts one in the middle of every frame.
    static uint32_t s_last_touch_ms = 0;
    bool touched = false;
    if (now - s_last_touch_ms >= BH_TOUCH_POLL_MS) {
        s_last_touch_ms = now;
        touched = bh_touch_pressed();
    }

    if (touched) {
        // Light is never an activity signal; touch is the only thing that
        // dismisses the screensaver (PLAN_2 sec.6).
#if BH_TOUCH_DISMISS
        screensaver_notify_activity();
#else
        // Dismissal disabled for this build: swallow the touch so it neither
        // interrupts the simulation nor leaks to the UI.
        bh_touch_flush();
#endif
    }

    screensaver_tick(now);

    if (screensaver_consumed_touch()) {
        // Swallow the dismissing touch so it does not leak into the UI.
        bh_touch_flush();
    }

    if (!screensaver_is_active()) {
        // ... the host application's own UI runs here ...
        delay(5);
    }

    bh_hud_report(now);
}
