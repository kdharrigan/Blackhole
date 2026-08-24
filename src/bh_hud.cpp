// ---------------------------------------------------------------------------
// bh_hud.cpp -- the numbers the acceptance criteria are written against.
//
// Acceptance wants sustained FPS >= 25, frame-time p99 within 15% of the
// median, and no heap drift over 30 minutes.  All three come from here, so
// build it before the renderer needs tuning rather than after.
// ---------------------------------------------------------------------------

#include "bh_hud.h"
#include "bh_audio.h"
#include "bh_sensor_ring.h"
#include "screensaver.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>

#define HIST 256

static bh_perf_t s_p;
static uint32_t s_hist[HIST];
static uint32_t s_n = 0;
static uint32_t s_last_report = 0;
static uint32_t s_window_start = 0;
static uint32_t s_window_frames = 0;

void bh_hud_reset(void)
{
    memset(&s_p, 0, sizeof s_p);
    memset(s_hist, 0, sizeof s_hist);
    s_n = 0;
    s_window_start = millis();
    s_window_frames = 0;
}

void bh_hud_frame(uint32_t render_us, uint32_t blit_us, uint32_t frame_us)
{
    s_p.render_us = render_us;
    s_p.blit_us = blit_us;
    s_p.frame_us = frame_us;
    s_p.frames++;
    s_hist[s_n++ & (HIST - 1)] = frame_us;
    s_window_frames++;
}

static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

const bh_perf_t *bh_hud_stats(void)
{
    const uint32_t n = s_n < HIST ? s_n : HIST;
    if (n) {
        static uint32_t tmp[HIST];
        memcpy(tmp, s_hist, n * sizeof(uint32_t));
        qsort(tmp, n, sizeof(uint32_t), cmp_u32);
        s_p.p50_us = tmp[n / 2];
        s_p.p99_us = tmp[(n * 99) / 100 >= n ? n - 1 : (n * 99) / 100];
    }
    s_p.free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_p.free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    return &s_p;
}

void bh_hud_report(uint32_t now_ms)
{
#if BH_HUD
    if (now_ms - s_last_report < BH_HUD_INTERVAL_MS) return;
    s_last_report = now_ms;

    const uint32_t dt = now_ms - s_window_start;
    if (dt) s_p.fps = 1000.0f * (float)s_window_frames / (float)dt;
    s_window_start = now_ms;
    s_window_frames = 0;

    const bh_perf_t *p = bh_hud_stats();
    const uint32_t arm_in = screensaver_arm_in_ms();
    if (arm_in) {
        // Nothing draws before the screensaver arms, so the perf row would be
        // a line of zeros -- indistinguishable from a crash.  Say what is
        // actually happening.  If this number stops counting down, something
        // is reporting activity: the touch panel, most likely.
        Serial.printf("[hud] waiting -- screen stays black for another %5.1f s "
                      "(BH_IDLE_MS=%lu; -e demo arms in 5 s)",
                      arm_in / 1000.0f, (unsigned long)BH_IDLE_MS);
    } else {
        // p99 within 15% of p50 is acceptance criterion 2; print the ratio so a
        // soak log can be checked without post-processing.
        const float jitter = p->p50_us ? (float)p->p99_us / (float)p->p50_us : 0.0f;
        Serial.printf("[hud] %5.1f fps  render %4lu us  blit %5lu us  "
                      "p50 %5lu  p99 %5lu (%.2fx)  heap int %6lu psram %7lu",
                      p->fps, (unsigned long)p->render_us, (unsigned long)p->blit_us,
                      (unsigned long)p->p50_us, (unsigned long)p->p99_us, jitter,
                      (unsigned long)p->free_internal, (unsigned long)p->free_psram);
    }
#if BH_ACOUSTIC
    const bh_audio_state_t *a = bh_audio_state();
    if (a->active)
        Serial.printf("  mic %5.1f dB (floor %5.1f, +%4.1f) gain %3u%s",
                      a->db, a->floor_db, a->excess_db,
                      (unsigned)bh_audio_gain(now_ms), a->onset ? " HIT" : "");
    if (a->active) Serial.printf(" pk%5d%s", (int)a->raw_peak,
                                 bh_audio_is_synthetic() ? " SYNTH" : "");
    else
        Serial.print("  mic INACTIVE (no codec -- see the I2C scan at boot)");
#endif
    {
        const bh_ring_state_t *r = bh_ring_state();
        if (r->valid)
            Serial.printf("  ring amb %5.2f acc %3u lobes %d",
                          r->ambient, (unsigned)bh_ring_accretion_q8(), r->n_lobes);
    }
    Serial.println();
#else
    (void)now_ms;
#endif
}
