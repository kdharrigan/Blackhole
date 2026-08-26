// ---------------------------------------------------------------------------
// bh_blit.cpp -- 2x upscale, ramp lookup, Bayer dither, one sequential pass
//
// This is the only code that writes PSRAM, and it is where the frame's memory
// bandwidth goes: 480*480*2 B = 450 KB per frame, about 11 ms of pure traffic
// at the ~40 MB/s of CPU-side PSRAM the LCD scan-out leaves us (PLAN_2 sec.3).
// So the loop is written to stream: strictly increasing destination addresses,
// two destination rows produced per source row, no read-modify-write.
//
// The dither is evaluated per *destination* pixel rather than per source pixel.
// That is the reason the render pass hands over ramp indices instead of
// finished RGB565: dithering at 240x240 and then doubling would put a 2x2 block
// of identical error at every panel pixel, which is visibly coarser.
// ---------------------------------------------------------------------------

#include "bh_blit.h"
#include "bh_assets.h"

#include <stddef.h>

// Ordered 4x4 Bayer matrix, same values as tools/bh_physics.py BAYER4 so the
// preview and the panel quantise identically.
static const uint8_t kBayer[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5,
};

extern uint8_t *bh_index_buf;
extern uint8_t *bh_snd_buf;

#if BH_ACOUSTIC
// Shift-replicate expansion of the baked RGB565 sky.  The sound field is mostly
// OUTSIDE the disk, so it has to composite over the sky as well -- which means
// unpacking rather than blitting the sky word straight through.
static inline void sky565_to_888(uint16_t c, int *r, int *g, int *b)
{
    const int r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}
#endif

static void blit_plain(uint16_t *dst, uint32_t frame)
{
#if BH_DITHER && BH_DITHER_ANIMATE
    const uint32_t ox = frame & 3u;
    const uint32_t oy = (frame * 3u) & 3u;
#else
    const uint32_t ox = 0, oy = 0;
#endif

    for (int sy = 0; sy < BH_RENDER_H; sy++) {
        const uint8_t  *idx = bh_index_buf + (size_t)sy * BH_RENDER_W;
        const uint16_t *sky = bh_sky_data  + (size_t)sy * BH_RENDER_W;
#if BH_ACOUSTIC
        const uint8_t  *snd = bh_snd_buf ? bh_snd_buf + (size_t)sy * BH_RENDER_W
                                         : nullptr;
#endif

        for (int dy = 0; dy < 2; dy++) {
            uint16_t *out = dst + (size_t)(sy * 2 + dy) * BH_PANEL_W;
#if BH_DITHER
            const uint8_t *brow = kBayer + (((sy * 2 + dy) + oy) & 3) * 4;
#endif
            for (int sx = 0; sx < BH_RENDER_W; sx++) {
                const uint8_t i = idx[sx];
#if BH_ACOUSTIC
                const uint8_t sv = snd ? snd[sx] : 0;
                if (sv) {
                    int r, g, b;
                    if (i) {
                        const uint8_t *p = bh_ramp_data + (size_t)i * 3;
                        r = p[0]; g = p[1]; b = p[2];
                    } else {
                        sky565_to_888(sky[sx], &r, &g, &b);
                    }
                    const uint8_t *sp = bh_snd_ramp_data + (size_t)sv * 3;
                    r += sp[0]; g += sp[1]; b += sp[2];
                    for (int dx = 0; dx < 2; dx++) {
#if BH_DITHER
                        const int t = (int)brow[((sx * 2 + dx) + ox) & 3];
                        int rr = r + (t >> 1), gg = g + (t >> 2), bb = b + (t >> 1);
#else
                        int rr = r, gg = g, bb = b;
#endif
                        if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
                        if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
                        if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
                        *out++ = (uint16_t)(((rr & 0xF8) << 8) |
                                            ((gg & 0xFC) << 3) | (bb >> 3));
                    }
                    continue;
                }
#endif
                if (!i) {
                    // Sky: already baked as RGB565, and stars are point
                    // features, so there is nothing to dither.
                    const uint16_t c = sky[sx];
                    *out++ = c;
                    *out++ = c;
                    continue;
                }
                const uint8_t *rgb = bh_ramp_data + (size_t)i * 3;
                const int r = rgb[0], g = rgb[1], b = rgb[2];
#if BH_DITHER
                for (int dx = 0; dx < 2; dx++) {
                    const int t = (int)brow[((sx * 2 + dx) + ox) & 3];   // 0..15
                    // The pack below TRUNCATES (& 0xF8), so the dither offset
                    // must be positive and span one LSB of the destination
                    // format -- 8 levels for the 5-bit channels, 4 for the
                    // 6-bit green.  A centred offset with truncation biases
                    // every channel down by half an LSB, which is a visible
                    // darkening of the whole dark falloff.
                    int rr = r + (t >> 1);
                    int gg = g + (t >> 2);
                    int bb = b + (t >> 1);
                    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
                    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
                    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
                    *out++ = (uint16_t)(((rr & 0xF8) << 8) |
                                        ((gg & 0xFC) << 3) |
                                        (bb >> 3));
                }
#else
                const uint16_t c = (uint16_t)(((r & 0xF8) << 8) |
                                              ((g & 0xFC) << 3) | (b >> 3));
                *out++ = c;
                *out++ = c;
#endif
            }
        }
    }
}


// ---------------------------------------------------------------------------
// Smoothed upscale.
//
// The render buffer is 240x240 and the panel is 480x480, so every pixel is a
// 2x2 block and the disk's filaments stair-step.  Interpolating the INDEX at
// the four half-pixel offsets -- weights 9:3:3:1 over the source pixel, its
// horizontal and vertical neighbour and the diagonal -- costs no extra LUT and
// no extra flash, and turns the blocks into a continuous surface.
//
// Interpolating the index rather than the colour is deliberate: the index is
// monotone in brightness, so blending two of them is always a plausible
// intermediate, and it keeps the ramp lookup where it is.
//
// A pixel with any SKY neighbour (index 0) is left alone.  Blending toward
// zero at the disk's edge would drag those pixels into the ramp's dead toe and
// eat the starfield showing through there.
//
// This is a separate function rather than a flag inside the loop above because
// the plain path is the frame-rate bottleneck on this board and must not pay
// for a feature it is not using.
// ---------------------------------------------------------------------------
static void blit_smooth(uint16_t *dst, uint32_t frame)
{
#if BH_DITHER && BH_DITHER_ANIMATE
    const uint32_t ox = frame & 3u;
    const uint32_t oy = (frame * 3u) & 3u;
#else
    (void)frame;
    const uint32_t ox = 0, oy = 0;
#endif
    const int W = BH_RENDER_W;

    for (int sy = 0; sy < BH_RENDER_H; sy++) {
        const uint8_t  *idx = bh_index_buf + (size_t)sy * W;
        const uint16_t *sky = bh_sky_data  + (size_t)sy * W;
#if BH_ACOUSTIC
        const uint8_t  *snd = bh_snd_buf ? bh_snd_buf + (size_t)sy * W : nullptr;
#endif
        for (int dy = 0; dy < 2; dy++) {
            uint16_t *out = dst + (size_t)(sy * 2 + dy) * BH_PANEL_W;
#if BH_DITHER
            const uint8_t *brow = kBayer + (((sy * 2 + dy) + oy) & 3) * 4;
#endif
            // The row this half-pixel leans toward, clamped at the frame edge.
            const uint8_t *vrow = dy ? ((sy < BH_RENDER_H - 1) ? idx + W : idx)
                                     : ((sy > 0) ? idx - W : idx);

            for (int sx = 0; sx < W; sx++) {
                const int c  = idx[sx];
                const int vc = vrow[sx];
                const int l  = (sx > 0)     ? idx[sx - 1]  : c;
                const int r  = (sx < W - 1) ? idx[sx + 1]  : c;
                const int vl = (sx > 0)     ? vrow[sx - 1] : vc;
                const int vr = (sx < W - 1) ? vrow[sx + 1] : vc;
                // 9c + 3vc is common to both half-pixels of this source pixel.
                const int base = (c << 3) + c + (vc << 1) + vc;
#if BH_ACOUSTIC
                const uint8_t sv = snd ? snd[sx] : 0;
#endif
                for (int dx = 0; dx < 2; dx++) {
                    const int nx = dx ? r : l;
                    const int nd = dx ? vr : vl;
                    int i;
                    if (!c) i = 0;
                    else if (!nx || !vc || !nd) i = c;
                    else i = (base + (nx << 1) + nx + nd) >> 4;

                    int rr, gg, bb;
#if BH_ACOUSTIC
                    if (sv) {
                        if (i) {
                            const uint8_t *p = bh_ramp_data + (size_t)i * 3;
                            rr = p[0]; gg = p[1]; bb = p[2];
                        } else {
                            sky565_to_888(sky[sx], &rr, &gg, &bb);
                        }
                        const uint8_t *sp = bh_snd_ramp_data + (size_t)sv * 3;
                        rr += sp[0]; gg += sp[1]; bb += sp[2];
                    } else
#endif
                    if (!i) {
                        *out++ = sky[sx];
                        continue;
                    } else {
                        const uint8_t *p = bh_ramp_data + (size_t)i * 3;
                        rr = p[0]; gg = p[1]; bb = p[2];
                    }
#if BH_DITHER
                    const int t = (int)brow[((sx * 2 + dx) + ox) & 3];
                    rr += t >> 1; gg += t >> 2; bb += t >> 1;
#endif
                    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
                    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
                    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
                    *out++ = (uint16_t)(((rr & 0xF8) << 8) |
                                        ((gg & 0xFC) << 3) | (bb >> 3));
                }
            }
        }
    }
}

// Runtime-switchable so one build can be measured both ways; the branch is
// once per frame.
static bool s_smooth = (BH_BLIT_SMOOTH != 0);

void bh_blit_set_smooth(bool on) { s_smooth = on; }
bool bh_blit_smooth(void) { return s_smooth; }

void bh_blit(uint16_t *dst, uint32_t frame)
{
    if (s_smooth) blit_smooth(dst, frame);
    else          blit_plain(dst, frame);
}
