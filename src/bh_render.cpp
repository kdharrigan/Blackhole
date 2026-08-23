// ---------------------------------------------------------------------------
// bh_render.cpp -- the per-pixel inner loop
//
// The physics is already solved: tools/generate_lut.py traced every ray once,
// offline, and stored what it hit.  What is left at runtime is
//
//     ph = phi0 + phase[r0]          differential rotation, one u8 add
//     t  = turb[r0][ph]              gas structure, one flash read
//     x  = (gain0 * t) >> 8          beaming + turbulence, one 8x8 multiply
//     x  = (x * fade) >> 8           screensaver fade
//     x += overlay[r0>>2][ph>>1]     sensor feed, two shifts and an add
//     x += glow                      bezel entry glow
//
// -- around 20 integer ops per pixel and no divide, no sqrt, no float.  The
// budget at 480x480/30 FPS is ~35 cycles/px (PLAN_2 sec.3), and we render at
// 240x240 and upscale, so there is real headroom.
//
// Everything read here is either internal SRAM (the index buffer) or flash
// .rodata (the LUTs).  PSRAM is untouched until the blit.
// ---------------------------------------------------------------------------

#include "bh_render.h"
#include "bh_assets.h"

#include <string.h>

#ifdef ARDUINO
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#define BH_LOG(...) Serial.printf(__VA_ARGS__)
#else
#include <stdio.h>
#include <stdlib.h>
#define BH_LOG(...) printf(__VA_ARGS__)
#endif

uint8_t *bh_index_buf = nullptr;
uint8_t *bh_snd_buf = nullptr;

// ---------------------------------------------------------------------------
// Hot tables into internal SRAM
//
// PLAN_2 sec.3 rule 2 puts the LUTs in flash .rodata on the grounds that flash
// is a different SPI bus from the octal PSRAM, and adds: "Verify empirically in
// Phase 0 -- both share the cache."  Measured on hardware, they do, and it
// costs dearly: the render pass ran at 96 cycles/px against a ~20-op design,
// because bh_turb is 64 KB read RANDOMLY once per pixel while the LCD
// peripheral streams the framebuffer through the same cache.
//
// So the rule needs a carve-out.  It is right for the big sequential tables --
// the ray records and the sky stream cleanly and would not fit anyway -- but
// the small randomly-addressed ones belong in SRAM, where a read is a load
// instead of a cache miss.  There is ~190 KB free; this takes ~66 KB.
// ---------------------------------------------------------------------------

static const uint8_t *hoist(const uint8_t *src, size_t n, const char *name)
{
#ifdef ARDUINO
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!p) {
        BH_LOG("bh_render: %s stays in flash (no internal SRAM for %u B)\n",
               name, (unsigned)n);
        return src;                     // correct, just slower
    }
    memcpy(p, src, n);
    return p;
#else
    (void)n; (void)name;
    return src;
#endif
}

#define BH_NPIX ((size_t)BH_RENDER_W * BH_RENDER_H)

// ---------------------------------------------------------------------------

bool bh_render_init(void)
{
    // Prove the embedded blobs are the ones bh_meta.h describes.  A firmware
    // image silently paired with a stale LUT renders garbage that looks like a
    // physics bug and costs a day; this check makes it a boot-time error.
    struct { const char *name; uint32_t got, want; } chk[] = {
        { "ray",  bh_ray_size,  BH_RAY_BYTES  },
        { "sky",  bh_sky_size,  BH_SKY_BYTES  },
        { "turb", bh_turb_size, BH_TURB_BYTES },
        { "ramp", bh_ramp_size, BH_RAMP_BYTES },
        { "traj", bh_traj_size, BH_TRAJ_BYTES },
#if BH_ACOUSTIC
        { "snd", bh_snd_size, BH_SND_BYTES },
        { "snd_front", bh_snd_front_size, BH_SND_FRONT_BYTES },
        { "snd_ramp", bh_snd_ramp_size, BH_SND_RAMP_BYTES },
#endif
#if BH_FEED_GLOW
        { "screen", bh_screen_size, BH_SCREEN_BYTES },
#endif
    };
    bool ok = true;
    for (unsigned i = 0; i < sizeof(chk) / sizeof(chk[0]); i++) {
        if (chk[i].got != chk[i].want) {
            BH_LOG("bh_render: asset '%s' is %u B, bh_meta.h says %u B -- "
                   "re-run tools/generate_lut.py and tools/bin2header.py\n",
                   chk[i].name, (unsigned)chk[i].got, (unsigned)chk[i].want);
            ok = false;
        }
    }
    if (!ok) return false;

    if (!bh_index_buf) {
#ifdef ARDUINO
        // MALLOC_CAP_INTERNAL is the entire point: this buffer is written once
        // per pixel per frame and must not add to the PSRAM traffic the LCD
        // peripheral is already saturating with scan-out.
        bh_index_buf = (uint8_t *)heap_caps_malloc(BH_NPIX, MALLOC_CAP_INTERNAL |
                                                            MALLOC_CAP_8BIT);
#else
        bh_index_buf = (uint8_t *)malloc(BH_NPIX);
#endif
        if (!bh_index_buf) {
            BH_LOG("bh_render: no internal SRAM for the %u B index buffer\n",
                   (unsigned)BH_NPIX);
            return false;
        }
    }
    memset(bh_index_buf, 0, BH_NPIX);

#if BH_HOIST_TABLES
    // Order matters: turbulence first, it is the one read randomly per pixel.
    bh_turb_data = hoist(bh_turb_data, BH_TURB_BYTES, "turb");
    bh_ramp_data = hoist(bh_ramp_data, BH_RAMP_BYTES, "ramp");
#if BH_ACOUSTIC
    bh_snd_front_data = hoist(bh_snd_front_data, BH_SND_FRONT_BYTES, "snd_front");
    bh_snd_ramp_data = hoist(bh_snd_ramp_data, BH_SND_RAMP_BYTES, "snd_ramp");
#endif
#endif

#if BH_ACOUSTIC
    if (!bh_snd_buf) {
#ifdef ARDUINO
        bh_snd_buf = (uint8_t *)heap_caps_malloc(BH_NPIX, MALLOC_CAP_INTERNAL |
                                                          MALLOC_CAP_8BIT);
#else
        bh_snd_buf = (uint8_t *)malloc(BH_NPIX);
#endif
        if (!bh_snd_buf) {
            BH_LOG("bh_render: no internal SRAM for the acoustic buffer\n");
            return false;
        }
    }
    memset(bh_snd_buf, 0, BH_NPIX);
#endif

    BH_LOG("bh_render: %dx%d, LUT hash %s, index buffer %u B internal\n",
           BH_RENDER_W, BH_RENDER_H, BH_LUT_HASH, (unsigned)BH_NPIX);
    return true;
}

void bh_render_deinit(void)
{
    if (bh_snd_buf) {
#ifdef ARDUINO
        heap_caps_free(bh_snd_buf);
#else
        free(bh_snd_buf);
#endif
        bh_snd_buf = nullptr;
    }
    if (bh_index_buf) {
#ifdef ARDUINO
        heap_caps_free(bh_index_buf);
#else
        free(bh_index_buf);
#endif
        bh_index_buf = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Differential rotation
//
// A gas parcel labelled psi sits at azimuth phi = psi + Omega(r)*t, so the
// texture has to be read at psi = phi - Omega(r)*t.  The bake already folded
// the light-travel delay into phi0 (psi = phi + Omega*dt), so all that is left
// here is the -Omega*t term -- hence the negation.
//
// The accumulator is uint32 and bits 16..23 become the u8 phase.  2^32 is a
// whole number of 2^24 steps, so natural wraparound is exact and t_ms can run
// for 49 days without a discontinuity.
// ---------------------------------------------------------------------------
void bh_render_phase(bh_frame_t *f, uint32_t t_ms)
{
    for (int r = 0; r < 256; r++) {
        uint32_t acc = (uint32_t)(t_ms * bh_omega_q[r]);
        f->phase[r] = (uint8_t)(0u - (uint8_t)(acc >> 16));
    }
}

// ---------------------------------------------------------------------------
// Acoustic wavefronts
//
// Sound is a pressure wave riding the infalling gas.  The bake already did the
// hard part: because the wave slab sits perpendicular to the view axis, each
// ray crosses it once at essentially fixed radius, so the whole line-of-sight
// integral collapsed to a phase byte and an amplitude byte.  Marching the
// fronts inward is then the same one-add trick the disk's rotation uses.
// ---------------------------------------------------------------------------

void bh_render_acoustic(uint32_t t_ms, uint16_t gain)
{
#if BH_ACOUSTIC
    if (!bh_snd_buf) return;
    if (!gain) {
        memset(bh_snd_buf, 0, BH_NPIX);
        return;
    }
    // One full u8 wrap spans BH_SND_WAVES wavelengths in BH_SND_PERIOD_MS.
    const uint8_t tph = (uint8_t)(((uint64_t)t_ms * 256u) / BH_SND_PERIOD_MS);
    const uint8_t *src = bh_snd_data;
    uint8_t *dst = bh_snd_buf;

    for (size_t i = 0; i < BH_NPIX; i++, src += 2) {
        const uint8_t a = src[1];
        const uint8_t amp = (uint8_t)(a & 0x7F);
        if (!amp) { dst[i] = 0; continue; }
        const uint8_t ph = (uint8_t)(src[0] + tph);
        int v = (amp * bh_snd_front_data[ph]) >> 8;
        v = (v * gain) >> 8;
        if (v > 127) v = 127;
        dst[i] = v ? (uint8_t)(v | (a & 0x80)) : 0;
    }
#else
    (void)t_ms; (void)gain;
#endif
}

// ---------------------------------------------------------------------------

void bh_render_rows(const bh_frame_t *f, int y0, int y1)
{
    const uint8_t *ramp_unused = bh_ramp_data;   // ramp is applied in the blit
    (void)ramp_unused;

    const uint8_t *phase = f->phase;
    const uint8_t *overlay = f->overlay;
    const uint16_t fade = f->fade_q8;

#if BH_FEED_GLOW
    const bool glow_on = f->glow_active;
    const uint8_t *ga = f->glow_ang;
    const uint8_t *gr = f->glow_rad;
#endif

    for (int y = y0; y < y1; y++) {
        const size_t row = (size_t)y * BH_RENDER_W;
        const uint8_t *ray = bh_ray_data + row * BH_RAY_STRIDE;
        uint8_t *dst = bh_index_buf + row;
#if BH_FEED_GLOW
        const uint16_t *scr = bh_screen_data + row;
#endif

        for (int x = 0; x < BH_RENDER_W; x++, ray += BH_RAY_STRIDE) {
            int v = 0;

#if BH_HIT_SLOTS > 1
            // Far slots first, the near slot last: the disk is optically thick
            // so the nearest crossing wins.  (Measured on the default scene the
            // far slots never survive this, which is why the baker defaults to
            // one slot -- see tools/generate_lut.py --hit-slots.)
            for (int slot = BH_HIT_SLOTS - 1; slot >= 0; slot--) {
                const uint8_t r0 = ray[slot * 3 + 0];
                if (r0 == BH_R_MISS) continue;
                const uint8_t ph = (uint8_t)(ray[slot * 3 + 1] + phase[r0]);
                const uint8_t tb = bh_turb_data[((uint32_t)r0 << 8) | ph];
                int t = ((int)ray[slot * 3 + 2] * (int)tb) >> 8;
                if (fade != 256) t = (t * fade) >> 8;
                t += overlay[((r0 >> 2) << 7) | (ph >> 1)];
                // The disk is opaque: a hit that dims to zero is black, not a
                // hole through to the starfield.  Only reachable at low fade,
                // which is exactly when stars twinkling through the disk shows.
                v = t ? t : 1;
            }
#else
            const uint8_t r0 = ray[0];
            if (r0 != BH_R_MISS) {
                const uint8_t ph = (uint8_t)(ray[1] + phase[r0]);
                const uint8_t tb = bh_turb_data[((uint32_t)r0 << 8) | ph];
                v = ((int)ray[2] * (int)tb) >> 8;
                if (fade != 256) v = (v * fade) >> 8;
                v += overlay[((r0 >> 2) << 7) | (ph >> 1)];
                if (!v) v = 1;          // opaque: see the two-slot note above
            }
#endif

#if BH_FEED_GLOW
            if (glow_on) {
                const uint16_t s = scr[x];
                int g = (ga[s >> 8] * gr[s & 0xFF]) >> 8;
                g = (g * BH_GLOW_GAIN_Q8) >> 8;
                if (fade != 256) g = (g * fade) >> 8;
                if (v) {
                    v += g;
                } else if (g >= BH_GLOW_MIN_INDEX) {
                    // Sky pixel lit by the bezel glow.  The threshold keeps a
                    // barely-there glow from replacing the starfield.
                    v = g;
                }
            }
#endif

            if (v) {
                if (v > 255) v = 255;
                dst[x] = (uint8_t)v;     // >=1, so it is never mistaken for sky
            } else {
                dst[x] = 0;              // sky: the blit reads bh_sky_data
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Dual-core split
// ---------------------------------------------------------------------------

#if defined(ARDUINO) && BH_DUAL_CORE

namespace {

struct Job {
    const bh_frame_t *f;
    int y0, y1;
    SemaphoreHandle_t done;
};

Job s_job;
TaskHandle_t s_worker = nullptr;
SemaphoreHandle_t s_start = nullptr;
SemaphoreHandle_t s_done = nullptr;

void worker_task(void *)
{
    for (;;) {
        xSemaphoreTake(s_start, portMAX_DELAY);
        bh_render_rows(s_job.f, s_job.y0, s_job.y1);
        xSemaphoreGive(s_done);
    }
}

bool ensure_worker()
{
    if (s_worker) return true;
    s_start = xSemaphoreCreateBinary();
    s_done = xSemaphoreCreateBinary();
    if (!s_start || !s_done) return false;
    // Pin to core 0; loop() runs on core 1 under the Arduino core.
    if (xTaskCreatePinnedToCore(worker_task, "bh_render", 4096, nullptr,
                                configMAX_PRIORITIES - 3, &s_worker, 0) != pdPASS) {
        Serial.println("bh_render: worker task failed -- rendering single-core");
        s_worker = nullptr;
        return false;
    }
    Serial.println("bh_render: dual-core split active (core 0 + core 1)");
    return true;
}

}  // namespace

void bh_render_frame(const bh_frame_t *f)
{
    if (ensure_worker()) {
        s_job.f = f;
        s_job.y0 = 0;
        s_job.y1 = BH_RENDER_H / 2;
        xSemaphoreGive(s_start);
        bh_render_rows(f, BH_RENDER_H / 2, BH_RENDER_H);
        xSemaphoreTake(s_done, portMAX_DELAY);
    } else {
        bh_render_rows(f, 0, BH_RENDER_H);
    }
}

#else

void bh_render_frame(const bh_frame_t *f)
{
    bh_render_rows(f, 0, BH_RENDER_H);
}

#endif
