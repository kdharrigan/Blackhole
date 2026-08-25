// ---------------------------------------------------------------------------
// bh_star.cpp -- tidal disruption event
// ---------------------------------------------------------------------------

#include "bh_star.h"
#include "bh_assets.h"
#include "bh_feed.h"

#ifdef ARDUINO
#include <esp_random.h>
#endif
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
static uint32_t s_peak_ms = 0;     // when the flash ended -- t0 of the fallback
static uint16_t s_acc_q8 = 256;    // accretion-rate multiplier, Q8
static uint8_t s_star = 0;         // which of the baked paths is falling in
static uint32_t s_rng = 0x2F6E2B1u;
static uint8_t s_recent[4];        // so the same star does not come round twice
static uint8_t s_recent_n = 0;

// xorshift32.  A real PRNG is overkill for choosing between thirty paths, but
// rand() on this core is not seeded per boot and every unit would then show
// the same stars in the same order.
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static uint32_t rnd_range(uint32_t lo, uint32_t hi)
{
    return (hi <= lo) ? lo : lo + rnd() % (hi - lo + 1u);
}

// Draw a star, avoiding the last few.  Pure uniform choice repeats often enough
// to look broken: with thirty paths there is a 1-in-30 chance each time, so a
// back-to-back repeat shows up about every half hour of running.
static uint8_t pick_star(void)
{
    for (int tries = 0; tries < 8; tries++) {
        const uint8_t s = (uint8_t)(rnd() % BH_STAR_COUNT);
        bool seen = false;
        for (uint8_t i = 0; i < s_recent_n; i++)
            if (s_recent[i] == s) { seen = true; break; }
        if (seen) continue;
        if (s_recent_n < (uint8_t)(sizeof s_recent))
            s_recent[s_recent_n++] = s;
        else {
            for (uint8_t i = 1; i < s_recent_n; i++) s_recent[i - 1] = s_recent[i];
            s_recent[s_recent_n - 1] = s;
        }
        return s;
    }
    return (uint8_t)(rnd() % BH_STAR_COUNT);
}

static uint32_t next_gap_ms(void)
{
    if (BH_STAR_ONE_SHOT) return 0xFFFFFFFFu;
    return rnd_range(BH_STAR_GAP_MIN_MS, BH_STAR_GAP_MAX_MS);
}

// tick() decides WHICH step is current; splat() draws it.  They have to be
// separate calls because the render pass rewrites the whole index buffer, so
// anything drawn before bh_render_frame() is simply erased.
static const bh_star_step_t *s_cur = nullptr;

#define STEPS ((int)BH_STAR_STEPS)

static inline const bh_star_step_t *step_at(int i)
{
    if (i < 0) i = 0;
    if (i >= STEPS) i = STEPS - 1;
    const size_t base = (size_t)s_star * (size_t)STEPS * 8u;
    return (const bh_star_step_t *)(bh_star_data + base + (size_t)i * 8);
}

// The baked path is BH_STAR_STEPS discrete steps.  At the old 14 s approach
// that was about one step per rendered frame; stretched out for drama it is
// several, and the images visibly hop from one position to the next.
// Interpolating costs four lerps and makes the fall continuous.  It is only
// safe because the bake keeps each image in the same slot from step to step --
// sorting them by brightness, as the first version did, lets the pair trade
// slots and the interpolation would then fling both across the frame.
static bh_star_step_t s_lerp;

static inline uint8_t lerp8(int a, int b, int f)
{
    return (uint8_t)(a + (((b - a) * f) >> 8));
}

// Angles wrap, so take the short way round.  Without this an image crossing
// zero travels the long way, right across the frame.
static inline uint8_t lerp_ang(int a, int b, int f)
{
    const int d = (int)(int8_t)(uint8_t)(b - a);
    return (uint8_t)(a + ((d * f) >> 8));
}

// q is the position along the path in 1/256ths of a baked step.
static void set_step_q8(uint32_t q)
{
    const uint32_t last = (uint32_t)(STEPS - 1) * 256u;
    if (q > last) q = last;
    const int i = (int)(q >> 8), f = (int)(q & 0xFF);
    const bh_star_step_t *a = step_at(i), *b = step_at(i + 1);

    for (int j = 0; j < 2; j++) {
        const bh_star_img_t *p = &a->img[j];
        const bh_star_img_t *n = &b->img[j];
        bh_star_img_t *o = &s_lerp.img[j];
        if (!p->b) {            // appearing: fade it up where it will be
            o->r = n->r; o->a = n->a; o->span = n->span;
        } else if (!n->b) {     // leaving: hold position and fade it out
            o->r = p->r; o->a = p->a; o->span = p->span;
        } else {
            o->r    = lerp8(p->r,    n->r,    f);
            o->a    = lerp_ang(p->a, n->a,    f);
            o->span = lerp8(p->span, n->span, f);
        }
        o->b = lerp8(p->b, n->b, f);
    }
    s_cur = &s_lerp;
}

// Fallback rate after a tidal disruption goes as t^(-5/3) -- the return rate
// of the most bound debris, and the reason TDE light curves have the shape
// they do.  33 samples of (1 + 3x)^(-5/3) across the feed and relax, Q8.
static const uint16_t kFallback[33] = {
     256, 220, 192, 169, 151, 135, 122, 110, 101,  92,  85,  79,  73,  68,
      63,  59,  56,  52,  49,  47,  44,  42,  40,  38,  36,  34,  33,  31,
      30,  29,  28,  26,  25
};

static uint16_t fallback_q8(uint32_t dt, uint32_t span)
{
    if (!span || dt >= span) return kFallback[32];
    const uint32_t q = (dt * 32u * 256u) / span;      // Q8 index into the table
    const int i = (int)(q >> 8), f = (int)(q & 0xFF);
    return (uint16_t)(kFallback[i] +
                      (((int)kFallback[i + 1] - (int)kFallback[i]) * f >> 8));
}

uint16_t bh_star_accretion_q8(void) { return s_acc_q8; }

void bh_star_init(void)
{
#ifdef ARDUINO
    // Seed per boot, or every unit runs the same thirty stars in the same
    // order.  bh_star_seed() overrides it, which is how the host test gets a
    // repeatable sequence out of the same code.
    const uint32_t e = esp_random();
    if (e) s_rng = e;
#endif
    s_phase = BH_STAR_IDLE;
    s_flash = 0;
    s_cur = nullptr;
    s_acc_q8 = 256;
    s_recent_n = 0;
    s_star = pick_star();
    s_next_ms = BH_STAR_FIRST_MS;
}

void bh_star_seed(uint32_t seed)
{
    s_rng = seed ? seed : 1u;
    s_recent_n = 0;
    s_star = pick_star();
}

uint8_t bh_star_index(void) { return s_star; }

void bh_star_select(uint8_t i) { s_star = (uint8_t)(i % BH_STAR_COUNT); }

void bh_star_trigger(uint32_t now_ms)
{
    if (s_phase != BH_STAR_IDLE) return;
    s_phase = BH_STAR_APPROACH;
    s_t0 = now_ms;
    BH_SLOG("bh_star: star %u of %u is falling in\n",
            (unsigned)s_star, (unsigned)BH_STAR_COUNT);
}

bh_star_phase_t bh_star_phase(void) { return s_phase; }
const bh_star_step_t *bh_star_current(void) { return s_cur; }
uint8_t bh_star_flash(void) { return s_flash; }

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
static const uint8_t kProfile[11] = {
    13, 30, 63, 119, 195, 255, 195, 119, 63, 30, 13
};
#define BH_STAR_PROF_HALF 5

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

// The shading ramp belongs to the DISK: its index is g*T, so the top end is
// the disk's extreme-blueshift colour -- and index 255 is not even the
// brightest entry, it is 36% darker than the white point at 153.  The arc is
// oversampled about 2.5x and the splat accumulates, so the core ran to ~644
// and clipped into that blue no matter what the profile peaked at.
//
// Gravitational lensing is achromatic: it bends every wavelength the same way
// and preserves surface brightness, and the blueshift going in cancels the
// redshift climbing out.  A lensed image therefore has the SOURCE's colour.
// Saturating at the ramp's brightest entry gives a white-hot star; running to
// 255 painted it with the disk's Doppler shift.
static uint8_t ramp_white(void)
{
    static uint8_t cached = 0;
    if (cached) return cached;
    int best = -1, bi = 0;
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = bh_ramp_data + i * 3;
        const int l = 54 * c[0] + 183 * c[1] + 19 * c[2];   // Q8 luminance
        if (l > best) { best = l; bi = i; }
    }
    cached = (uint8_t)bi;
    return cached;
}

// Angles are 16-bit turns: 0x10000 is a full circle.  span8 covers 0..pi.
static void splat_arc(int rad, uint8_t a8, uint8_t span8, int amp, int white)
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
            const int base = *px;
            int v = base + ((amp * kProfile[k + BH_STAR_PROF_HALF] * end) >> 16);
            // Never past the white point, and never darker than what is
            // already there -- so the star cannot dim the disk it crosses.
            const int cap = base > white ? base : white;
            if (v > cap) v = cap;
            *px = (uint8_t)v;
        }
    }
}

void bh_star_splat(uint16_t gain_q8)
{
    if (!bh_index_buf || gain_q8 == 0) return;
#define BH_STAR_AMP(b) ((int)(b) * (int)gain_q8 >> 8)

    const int white = ramp_white();
    if (s_cur) {
        for (int i = 0; i < 2; i++)
            splat_arc(s_cur->img[i].r, s_cur->img[i].a,
                      s_cur->img[i].span, BH_STAR_AMP(s_cur->img[i].b), white);
    }
    if (s_flash) {
        // The disruption: the last image, briefly, at full brightness and
        // spreading as it dims.
        const bh_star_step_t *e = step_at(STEPS - 1);
        int span = (int)e->img[0].span + (255 - (int)s_flash) / 4;
        if (span > 255) span = 255;
        splat_arc(e->img[0].r, e->img[0].a, (uint8_t)span,
                  BH_STAR_AMP(s_flash), white);
    }
#undef BH_STAR_AMP
}

// Test and demo hook: place the event at a point on its path without running
// the clock.  It goes through the same interpolation the live path does, so
// compare_host.py covers that too rather than only the baked steps.
void bh_star_set_step_q8(int32_t q, uint8_t flash)
{
    if (q < 0) s_cur = nullptr;
    else       set_step_q8((uint32_t)q);
    s_flash = flash;
}

// ---------------------------------------------------------------------------

// Feed and relax share one decay so the light curve does not restart halfway.
static uint16_t fall_now(uint32_t now_ms)
{
    const uint32_t span = BH_STAR_FEED_MS + BH_STAR_RELAX_MS;
    const uint32_t f = fallback_q8(now_ms - s_peak_ms, span);
    // Rescale so the curve lands exactly back at 1.0x when relax ends.  A
    // t^(-5/3) tail is still 10% above baseline when the window closes, and
    // dropping that in one frame reads as a flicker.
    const uint32_t tail = kFallback[32];
    const uint32_t n = (f > tail) ? ((f - tail) * 256u) / (256u - tail) : 0u;
    return (uint16_t)(256 + ((uint32_t)(BH_STAR_PEAK_Q8 - 256) * n >> 8));
}

void bh_star_tick(uint32_t now_ms, bh_frame_t *f)
{
    if (s_phase == BH_STAR_IDLE) {
        s_cur = nullptr;
        s_acc_q8 = 256;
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
            s_peak_ms = now_ms + BH_STAR_DISRUPT_MS;
            BH_SLOG("bh_star: tidal disruption\n");
            return;
        }
        // Sub-step position, so a long approach glides instead of stepping.
        set_step_q8((uint32_t)((uint64_t)dt * (uint64_t)((STEPS - 1) * 256)
                               / BH_STAR_APPROACH_MS));
        return;
    }
    case BH_STAR_DISRUPT:
        s_flash = (uint8_t)(dt >= BH_STAR_DISRUPT_MS ? 0
                            : 255 - (255 * dt) / BH_STAR_DISRUPT_MS);
        // The accretion rate climbs to its peak as the star comes apart.
        s_acc_q8 = (uint16_t)(256 + (uint32_t)(BH_STAR_PEAK_Q8 - 256) *
                              (dt >= BH_STAR_DISRUPT_MS ? BH_STAR_DISRUPT_MS : dt)
                              / BH_STAR_DISRUPT_MS);
        if (dt >= BH_STAR_DISRUPT_MS) { s_phase = BH_STAR_FEED; s_t0 = now_ms; }
        return;

    case BH_STAR_FEED: {
        s_acc_q8 = fall_now(now_ms);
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
        s_acc_q8 = fall_now(now_ms);
        if (dt >= BH_STAR_RELAX_MS) {
            s_phase = BH_STAR_IDLE;
            s_acc_q8 = 256;
            const uint32_t gap = next_gap_ms();
            s_next_ms = (gap == 0xFFFFFFFFu) ? gap : now_ms + gap;
            if (gap != 0xFFFFFFFFu) {
                s_star = pick_star();      // a different one next time
                BH_SLOG("bh_star: settled -- next (star %u) in %u s\n",
                        (unsigned)s_star, (unsigned)(gap / 1000u));
            } else {
                BH_SLOG("bh_star: settled -- one-shot, no more\n");
            }
        }
        return;

    default:
        return;
    }
}
