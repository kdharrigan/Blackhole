// ---------------------------------------------------------------------------
// bh_star.cpp -- tidal disruption event
// ---------------------------------------------------------------------------

#include "bh_star.h"
#include "bh_assets.h"
#include "bh_feed.h"

#include <math.h>
#include <string.h>

#ifdef ARDUINO
#include <Arduino.h>
#define BH_SLOG(...) Serial.printf(__VA_ARGS__)
#else
#include <stdio.h>
#define BH_SLOG(...) printf(__VA_ARGS__)
#endif

extern uint8_t *bh_index_buf;

static bh_star_phase_t s_phase = BH_STAR_IDLE;
static uint32_t s_t0 = 0;          // start of the current phase
static uint32_t s_next_ms = 0;     // when the next event fires
static float s_theta = 0.0f;       // bezel angle the debris entered from
static uint8_t s_flash = 0;        // disruption flash, 0..255

// tick() decides WHICH step is current; splat() draws it.  They have to be
// separate calls because the render pass rewrites the whole index buffer, so
// anything drawn before bh_render_frame() is simply erased.
static const bh_star_step_t *s_cur = nullptr;

#define STEPS ((int)BH_STAR_STEPS)

static inline const bh_star_step_t *step_at(int i)
{
    if (i < 0) i = 0;
    if (i >= STEPS) i = STEPS - 1;
    return (const bh_star_step_t *)(bh_star_data + (size_t)i * 8);
}

void bh_star_init(void)
{
    s_phase = BH_STAR_IDLE;
    s_flash = 0;
    s_cur = nullptr;
    s_next_ms = BH_STAR_FIRST_MS;
}

void bh_star_trigger(uint32_t now_ms)
{
    if (s_phase != BH_STAR_IDLE) return;
    s_phase = BH_STAR_APPROACH;
    s_t0 = now_ms;
    BH_SLOG("bh_star: a star is falling in\n");
}

bh_star_phase_t bh_star_phase(void) { return s_phase; }

// ---------------------------------------------------------------------------

// One primitive for everything: an arc of given radius, centre angle, half
// extent and brightness.  A point image is an arc with a tiny span; the
// Einstein ring is an arc with a span of pi.  Drawing them with one routine is
// what stops the ring looking like drawn geometry while the star looks like
// light -- they are the same thing at different magnifications.
//
// The radial cross-section below is not the image: an Einstein ring really is
// thin, because radial magnification stays near unity while the tangential one
// diverges.  The width is the glow around it.  It has to be a wide profile
// because the disk ramp is black below index ~32 and only useful above ~50 --
// a physically-scaled halo lands entirely in the ramp's dead toe and renders
// as nothing, which is what made the first attempt look like drawn wire.
static const uint8_t kProfile[25] = {
    10, 15, 22, 31, 44, 61, 82, 107, 137, 170, 205, 236, 255, 236, 205,
    170, 137, 107, 82, 61, 44, 31, 22, 15, 10
};
#define BH_STAR_PROF_HALF 12

// sin(turn), Q15, 256 cells plus a wrap entry.  Fixed point here is not a
// micro-optimisation: it is what lets tools/compare_host.py hold the star to
// the same bit-for-bit standard as the rest of the renderer, since float trig
// cannot be made to agree between xtensa-gcc and numpy.  Dropping ~2600
// sinf/cosf calls from the widest frames is a side benefit, not the reason.
static const int16_t kSin[257] = {
         0,   804,  1608,  2410,  3212,  4011,  4808,  5602,  6393,  7179,
      7962,  8739,  9512, 10278, 11039, 11793, 12539, 13279, 14010, 14732,
     15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403,
     22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
     27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571,
     30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521,
     32609, 32678, 32728, 32757, 32767, 32757, 32728, 32678, 32609, 32521,
     32412, 32285, 32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
     30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683, 27245, 26790,
     26319, 25832, 25329, 24811, 24279, 23731, 23170, 22594, 22005, 21403,
     20787, 20159, 19519, 18868, 18204, 17530, 16846, 16151, 15446, 14732,
     14010, 13279, 12539, 11793, 11039, 10278,  9512,  8739,  7962,  7179,
      6393,  5602,  4808,  4011,  3212,  2410,  1608,   804,     0,  -804,
     -1608, -2410, -3212, -4011, -4808, -5602, -6393, -7179, -7962, -8739,
     -9512,-10278,-11039,-11793,-12539,-13279,-14010,-14732,-15446,-16151,
    -16846,-17530,-18204,-18868,-19519,-20159,-20787,-21403,-22005,-22594,
    -23170,-23731,-24279,-24811,-25329,-25832,-26319,-26790,-27245,-27683,
    -28105,-28510,-28898,-29268,-29621,-29956,-30273,-30571,-30852,-31113,
    -31356,-31580,-31785,-31971,-32137,-32285,-32412,-32521,-32609,-32678,
    -32728,-32757,-32767,-32757,-32728,-32678,-32609,-32521,-32412,-32285,
    -32137,-31971,-31785,-31580,-31356,-31113,-30852,-30571,-30273,-29956,
    -29621,-29268,-28898,-28510,-28105,-27683,-27245,-26790,-26319,-25832,
    -25329,-24811,-24279,-23731,-23170,-22594,-22005,-21403,-20787,-20159,
    -19519,-18868,-18204,-17530,-16846,-16151,-15446,-14732,-14010,-13279,
    -12539,-11793,-11039,-10278, -9512, -8739, -7962, -7179, -6393, -5602,
     -4808, -4011, -3212, -2410, -1608,  -804,     0
};

static inline int sin_q15(uint16_t a)
{
    const int i = a >> 8, f = a & 0xFF;
    return kSin[i] + (((kSin[i + 1] - kSin[i]) * f) >> 8);
}
static inline int cos_q15(uint16_t a) { return sin_q15((uint16_t)(a + 16384)); }

// Angles are 16-bit turns: 0x10000 is a full circle.  span8 covers 0..pi.
static void splat_arc(int rad, uint8_t a8, uint8_t span8, int amp)
{
    if (amp <= 0 || rad <= 0) return;
    const int cx = BH_RENDER_W / 2, cy = BH_RENDER_H / 2;
    const int centre = (int)a8 << 8;
    const int half   = ((int)span8 * 257) >> 1;      // 255 -> 32767 == half turn

    // Rather more than one sample per pixel of arc length, so an arc is
    // continuous at every radius without a gap-hunting special case.
    int n = (rad * half) >> 11;
    if (n < 3) n = 3;
    if (n > 4096) n = 4096;

    for (int i = 0; i < n; i++) {
        const int ang = centre - half + (2 * half * i) / (n - 1);
        // Taper the ends so an arc fades out rather than stopping dead.
        const int t  = ((2 * 32768 * i) / (n - 1)) - 32768;      // -1..1 in Q15
        const int u2 = (t * t) >> 15;
        const int end = 255 - ((255 * ((u2 * u2) >> 15)) >> 15);
        const int ca = cos_q15((uint16_t)ang), sa = sin_q15((uint16_t)ang);
        for (int k = -BH_STAR_PROF_HALF; k <= BH_STAR_PROF_HALF; k++) {
            const int x = cx + (((rad + k) * ca + 16384) >> 15);
            const int y = cy + (((rad + k) * sa + 16384) >> 15);
            if (x < 0 || x >= BH_RENDER_W || y < 0 || y >= BH_RENDER_H) continue;
            uint8_t *px = bh_index_buf + (size_t)y * BH_RENDER_W + x;
            const int v = *px + ((amp * kProfile[k + BH_STAR_PROF_HALF] * end) >> 16);
            *px = (uint8_t)(v > 255 ? 255 : v);
        }
    }
}

void bh_star_splat(uint16_t gain_q8)
{
    if (!bh_index_buf || gain_q8 == 0) return;
#define BH_STAR_AMP(b) ((int)(b) * (int)gain_q8 >> 8)

    if (s_cur) {
        for (int i = 0; i < 2; i++)
            splat_arc(s_cur->img[i].r, s_cur->img[i].a,
                      s_cur->img[i].span, BH_STAR_AMP(s_cur->img[i].b));
    }
    if (s_flash) {
        // The disruption: the last image, briefly, at full brightness and
        // spreading as it dims.
        const bh_star_step_t *e = step_at(STEPS - 1);
        int span = (int)e->img[0].span + (255 - (int)s_flash) / 4;
        if (span > 255) span = 255;
        splat_arc(e->img[0].r, e->img[0].a, (uint8_t)span,
                  BH_STAR_AMP(s_flash));
    }
#undef BH_STAR_AMP
}

// Test and demo hook: place the event at a point on its path without running
// the clock.  compare_host.py uses it so the star is covered by the same
// bit-for-bit firmware/preview check as everything else.
void bh_star_set_phase(float ph, uint8_t flash)
{
    s_cur = (ph < 0.0f) ? nullptr : step_at((int)(ph * (float)(STEPS - 1)));
    s_flash = flash;
}

// ---------------------------------------------------------------------------

void bh_star_tick(uint32_t now_ms, bh_frame_t *f)
{
    if (s_phase == BH_STAR_IDLE) {
        s_cur = nullptr;
        if (now_ms >= s_next_ms) bh_star_trigger(now_ms);
        return;
    }

    const uint32_t dt = now_ms - s_t0;

    switch (s_phase) {
    case BH_STAR_APPROACH: {
        if (dt >= BH_STAR_APPROACH_MS) {
            const bh_star_step_t *e = step_at(STEPS - 1);
            // Bezel angle the debris arrived from: 0 = top, clockwise.  The
            // baked angle is measured from +x anticlockwise, so convert.
            const float a = 6.2832f * (float)e->img[0].a / 256.0f;
            s_theta = atan2f(cosf(a), -sinf(a));
            s_phase = BH_STAR_DISRUPT;
            s_t0 = now_ms;
            s_flash = 255;
            s_cur = nullptr;
            BH_SLOG("bh_star: tidal disruption\n");
            return;
        }
        s_cur = step_at((int)((uint64_t)dt * STEPS / BH_STAR_APPROACH_MS));
        return;
    }
    case BH_STAR_DISRUPT:
        s_flash = (uint8_t)(dt >= BH_STAR_DISRUPT_MS ? 0
                            : 255 - (255 * dt) / BH_STAR_DISRUPT_MS);
        if (dt >= BH_STAR_DISRUPT_MS) { s_phase = BH_STAR_FEED; s_t0 = now_ms; }
        return;

    case BH_STAR_FEED: {
        if (dt >= BH_STAR_FEED_MS) { s_phase = BH_STAR_RELAX; s_t0 = now_ms; return; }
        // Hand the debris to the ordinary stream machinery: it is lensed,
        // beamed and sheared by differential rotation with no extra code.
        bh_lobe_t l;
        l.theta = s_theta;
        l.weight = 1.0f - (float)dt / (float)BH_STAR_FEED_MS * 0.35f;
        l.conc = 0.95f;
        bh_feed_deposit(f, &l, 1, now_ms);
        bh_feed_glow(f, &l, 1);
        return;
    }
    case BH_STAR_RELAX:
        if (dt >= BH_STAR_RELAX_MS) {
            s_phase = BH_STAR_IDLE;
            s_next_ms = BH_STAR_PERIOD_MS ? now_ms + BH_STAR_PERIOD_MS
                                          : 0xFFFFFFFFu;   // 0 = one-shot
            BH_SLOG("bh_star: settled\n");
        }
        return;

    default:
        return;
    }
}
