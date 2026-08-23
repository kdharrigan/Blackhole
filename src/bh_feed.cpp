// ---------------------------------------------------------------------------
// bh_feed.cpp -- room light falling into the hole (PLAN_2 sec.7)
//
// Nothing here is drawn in screen space except the bezel glow.  A feed event
// deposits brightness into a mutable overlay indexed by disk (r, psi) -- the
// same coordinates the LUT already speaks -- so streams are lensed, beamed and
// redshifted by exactly the machinery that draws the disk.
//
// The deposit goes in at the *gas label* psi rather than the physical azimuth,
// which means differential rotation shears it automatically as time advances.
// That shear IS the trailing arc; there is no code for it.
// ---------------------------------------------------------------------------

#include "bh_feed.h"
#include "bh_assets.h"

#include <math.h>
#include <string.h>

#define TWO_PI_F 6.28318530718f

// Gaussian profile of a deposit row, quantised to 33 entries either side.
// exp(-0.5 * (j/sigma)^2) for j/sigma in [0, 4] -- beyond that it is noise.
static uint8_t s_gauss[33];

static void build_gauss(void)
{
    for (int i = 0; i < 33; i++) {
        const float u = (float)i / 8.0f;          // 0 .. 4 sigma
        s_gauss[i] = (uint8_t)lrintf(255.0f * expf(-0.5f * u * u));
    }
}

void bh_feed_init(bh_frame_t *f)
{
    memset(f->overlay, 0, sizeof f->overlay);
    memset(f->glow_ang, 0, sizeof f->glow_ang);
    memset(f->glow_rad, 0, sizeof f->glow_rad);
    f->glow_active = false;
    build_gauss();

    // The radial falloff of the bezel glow never changes, so build it once.
    // radius index 0..255 spans 0 .. half_width*sqrt(2) (the frame corner);
    // the glow only exists in the outer part of the frame.
    for (int i = 0; i < 256; i++) {
        const float rad = (float)i / 255.0f * 1.41421356f;   // in half-widths
        float t = (rad - 0.45f) / 0.55f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        f->glow_rad[i] = (uint8_t)lrintf(255.0f * t * t);
    }
}

void bh_feed_decay(bh_frame_t *f)
{
    uint8_t *p = f->overlay;
    for (size_t i = 0; i < BH_OVERLAY_NR * BH_OVERLAY_NPHI; i++)
        p[i] = (uint8_t)(((uint16_t)p[i] * BH_OVERLAY_DECAY_Q8) >> 8);
}

// ---------------------------------------------------------------------------

void bh_feed_deposit(bh_frame_t *f, const bh_lobe_t *lobes, int n, uint32_t t_ms)
{
    if (n <= 0) return;
    (void)t_ms;   // the rotation already lives in f->phase

    for (int li = 0; li < n; li++) {
        float th = fmodf(lobes[li].theta, TWO_PI_F);
        if (th < 0.0f) th += TWO_PI_F;

        // Nearest baked fan stamp.  The stamps are indexed by bezel angle; the
        // baker resolved the bezel -> disk azimuth projection, so the entry
        // azimuth is already folded into the stamp's relative angles.
        const int ti = ((int)lrintf(th / TWO_PI_F * BH_N_TRAJ)) % BH_N_TRAJ;
        const bh_traj_row_t *stamp = BH_TRAJ_AT(ti);

        const int w = (int)lrintf(lobes[li].weight * 256.0f);
        if (w <= 0) continue;

        for (int row = 0; row < BH_TRAJ_ROWS; row++) {
            const int amp0 = stamp[row].amp;
            if (!amp0) continue;
            int amp = (amp0 * w) >> 8;
            amp = (amp * BH_FEED_GAIN_Q8) >> 8;
            if (amp <= 0) continue;

            // LUT radius index at the centre of this overlay row, so the
            // deposit rotates with the same Omega the renderer will use.
            int r0 = row * 4 + 2;
            if (r0 > 254) r0 = 254;

            // physical azimuth -> gas label.  f->phase is already -Omega*t.
            const uint8_t centre_u8 = (uint8_t)(stamp[row].phi + f->phase[r0]);
            const int centre = (centre_u8 >> 1) % BH_OVERLAY_NPHI;

            const int sigma = stamp[row].sigma ? stamp[row].sigma : 1;
            int span = (sigma * 5) / 2;                    // 2.5 sigma
            if (span > BH_OVERLAY_NPHI / 2) span = BH_OVERLAY_NPHI / 2;

            uint8_t *orow = f->overlay + (size_t)row * BH_OVERLAY_NPHI;
            for (int j = -span; j <= span; j++) {
                const int k = (j < 0 ? -j : j) * 8 / sigma;   // in eighths of sigma
                if (k > 32) continue;
                const int add = (amp * s_gauss[k]) >> 8;
                if (!add) continue;
                int idx = centre + j;
                idx %= BH_OVERLAY_NPHI;
                if (idx < 0) idx += BH_OVERLAY_NPHI;
                int v = orow[idx] + add;
                orow[idx] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }
}

// ---------------------------------------------------------------------------

void bh_feed_glow(bh_frame_t *f, const bh_lobe_t *lobes, int n)
{
#if BH_FEED_GLOW
    memset(f->glow_ang, 0, sizeof f->glow_ang);
    f->glow_active = (n > 0);
    if (n <= 0) return;

    for (int i = 0; i < 256; i++) {
        const float ang = TWO_PI_F * (float)i / 256.0f;
        int acc = 0;
        for (int li = 0; li < n; li++) {
            float c = cosf(ang - lobes[li].theta);
            if (c <= 0.0f) continue;
            // cos^14: tight enough that the glow does not wash the sky
            float c2 = c * c, c4 = c2 * c2, c8 = c4 * c4;
            const float cone = c8 * c4 * c2;
            acc += (int)lrintf(255.0f * cone * lobes[li].weight);
        }
        f->glow_ang[i] = (uint8_t)(acc > 255 ? 255 : acc);
    }
#else
    (void)f; (void)lobes; (void)n;
#endif
}
