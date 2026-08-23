// ---------------------------------------------------------------------------
// screensaver.cpp -- idle manager and the per-frame pipeline
// ---------------------------------------------------------------------------

#include "screensaver.h"
#include "bh_config.h"
#include "bh_render.h"
#include "bh_blit.h"
#include "bh_display.h"
#include "bh_feed.h"
#include "bh_audio.h"
#include "bh_hud.h"
#include "bh_sensor_ring.h"

#include <Arduino.h>
#include <string.h>

#if BH_SUSPEND_RADIO
#include <esp_bt.h>
#include <esp_wifi.h>
#endif

static screensaver_state_t s_state = SS_ACTIVE_UI;
static uint32_t s_last_activity = 0;
static uint32_t s_state_since = 0;
static uint32_t s_anim_ms = 0;       // animation clock, only runs while visible
static uint32_t s_last_frame_ms = 0;
static uint32_t s_frame_no = 0;
static bool s_consumed_touch = false;
static bh_frame_t s_frame;

// Mean ramp index of the last frame, normalised.  Feeds the sensor ring's
// self-glow compensation: how brightly the panel is lighting its own cells.
static float s_mean_lum = 0.0f;

static void set_state(screensaver_state_t st, uint32_t now)
{
    s_state = st;
    s_state_since = now;
}

bool screensaver_init(void)
{
    if (!bh_render_init()) return false;
    memset(&s_frame, 0, sizeof s_frame);
    s_frame.fade_q8 = 0;
    bh_feed_init(&s_frame);
    bh_hud_reset();
    s_last_activity = millis();
    set_state(SS_ACTIVE_UI, s_last_activity);
    return true;
}

void screensaver_notify_activity(void)
{
    s_last_activity = millis();
    if (s_state == SS_RUNNING || s_state == SS_FADING_IN) {
        set_state(SS_FADING_OUT, s_last_activity);
        s_consumed_touch = true;      // this touch must not reach the UI
    }
}

bool screensaver_is_active(void)
{
    return s_state != SS_ACTIVE_UI;
}

screensaver_state_t screensaver_state(void) { return s_state; }

bool screensaver_consumed_touch(void)
{
    const bool c = s_consumed_touch;
    s_consumed_touch = false;
    return c;
}

// ---------------------------------------------------------------------------

static void radios(bool on)
{
#if BH_SUSPEND_RADIO
    // Radio DMA into PSRAM shows up as visible artifacts on an RGB panel, so
    // the screensaver runs with them parked.
    if (on) {
        esp_wifi_start();
    } else {
        esp_wifi_stop();
        esp_bt_controller_disable();
    }
#else
    (void)on;
#endif
}

static uint16_t fade_gain(uint32_t now)
{
    const uint32_t dt = now - s_state_since;
    switch (s_state) {
    case SS_FADING_IN:
        return (uint16_t)(dt >= BH_FADE_IN_MS ? 256u : (256u * dt) / BH_FADE_IN_MS);
    case SS_FADING_OUT:
        return (uint16_t)(dt >= BH_FADE_OUT_MS ? 0u
                          : 256u - (256u * dt) / BH_FADE_OUT_MS);
    case SS_RUNNING:
        return 256;
    default:
        return 0;
    }
}

static void draw(uint32_t now)
{
    const uint32_t t0 = micros();

    // The animation clock only advances while the hole is on screen, so the
    // disk does not silently spin for hours behind the UI and jump on return.
    if (s_last_frame_ms) s_anim_ms += (now - s_last_frame_ms);
    s_last_frame_ms = now;

    s_frame.fade_q8 = fade_gain(now);
    bh_render_phase(&s_frame, s_anim_ms);

    // Sensor ring: one channel per frame, so a full sweep costs ~200 ms and
    // never blocks a frame.
    bh_ring_tick(now, s_mean_lum);
    const bh_ring_state_t *ring = bh_ring_state();

    bh_feed_decay(&s_frame);
    if (ring->valid && ring->n_lobes > 0) {
        bh_feed_deposit(&s_frame, ring->lobe, ring->n_lobes, s_anim_ms);
        bh_feed_glow(&s_frame, ring->lobe, ring->n_lobes);
    } else {
        bh_feed_glow(&s_frame, nullptr, 0);
    }

    // Microphone -> acoustic layer.  Silence costs a memset and nothing else.
#if BH_ACOUSTIC
    bh_audio_tick(now);
    uint16_t snd_gain = bh_audio_gain(now);
    if (s_frame.fade_q8 != 256)
        snd_gain = (uint16_t)((snd_gain * s_frame.fade_q8) >> 8);
    bh_render_acoustic(s_anim_ms, snd_gain);
#endif

    bh_render_frame(&s_frame);
    const uint32_t t1 = micros();

    bh_blit(bh_display_back_buffer(), BH_DITHER_ANIMATE ? s_frame_no : 0);
    bh_display_swap();
    const uint32_t t2 = micros();

    // Cheap mean-luminance estimate for the self-glow term: sample the index
    // buffer sparsely rather than reducing all 57600 bytes every frame.
    {
        uint32_t acc = 0;
        for (int i = 0; i < BH_RENDER_W * BH_RENDER_H; i += 97) acc += bh_index_buf[i];
        const int n = (BH_RENDER_W * BH_RENDER_H + 96) / 97;
        s_mean_lum = (float)acc / (float)(n * 255);
    }

    s_frame_no++;
    bh_hud_frame(t1 - t0, t2 - t1, t2 - t0);
#if BH_FRAME_LOG
    Serial.printf("[frame] %lu %lu %lu\n", (unsigned long)(t1 - t0),
                  (unsigned long)(t2 - t1), (unsigned long)(t2 - t0));
#endif
}

// ---------------------------------------------------------------------------

void screensaver_tick(uint32_t now_ms)
{
    switch (s_state) {
    case SS_ACTIVE_UI:
        if (now_ms - s_last_activity >= BH_IDLE_MS) {
            radios(false);
            s_anim_ms = 0;
            s_last_frame_ms = 0;
            bh_hud_reset();
            set_state(SS_FADING_IN, now_ms);
            // The hole materialises out of black: ramp the backlight rail *and*
            // a software gain on the LUT.  Dimming the panel alone looks like a
            // screen turning off; this looks like something arriving.
            bh_display_set_backlight(0);
        }
        return;

    case SS_FADING_IN:
        draw(now_ms);
        bh_display_set_backlight((uint8_t)((255u * fade_gain(now_ms)) / 256u));
        if (now_ms - s_state_since >= BH_FADE_IN_MS) set_state(SS_RUNNING, now_ms);
        return;

    case SS_RUNNING:
        draw(now_ms);
        return;

    case SS_FADING_OUT:
        draw(now_ms);
        bh_display_set_backlight((uint8_t)((255u * fade_gain(now_ms)) / 256u));
        if (now_ms - s_state_since >= BH_FADE_OUT_MS) {
            set_state(SS_ACTIVE_UI, now_ms);
            bh_display_set_backlight(255);
            radios(true);
        }
        return;
    }
}
