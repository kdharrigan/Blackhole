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

// Destination pixels are produced in horizontal pairs, so emit them as one
// 32-bit store instead of two 16-bit ones.  PSRAM writes go over a bus where
// the transaction count matters more than the byte count, and the framebuffer
// row start is 480*2 = 960 bytes, a multiple of 4, so the pair is always
// aligned.
static_assert((BH_PANEL_W & 1) == 0, "panel width must be even for paired stores");

static inline void put_pair(uint16_t *&out, uint16_t a, uint16_t b)
{
    *(uint32_t *)out = ((uint32_t)b << 16) | (uint32_t)a;
    out += 2;
}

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

void bh_blit(uint16_t *dst, uint32_t frame)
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
                    uint16_t px[2];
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
                        px[dx] = (uint16_t)(((rr & 0xF8) << 8) |
                                            ((gg & 0xFC) << 3) | (bb >> 3));
                    }
                    put_pair(out, px[0], px[1]);
                    continue;
                }
#endif
                if (!i) {
                    // Sky: already baked as RGB565, and stars are point
                    // features, so there is nothing to dither.
                    const uint16_t c = sky[sx];
                    put_pair(out, c, c);
                    continue;
                }
                const uint8_t *rgb = bh_ramp_data + (size_t)i * 3;
                const int r = rgb[0], g = rgb[1], b = rgb[2];
#if BH_DITHER
                uint16_t px[2];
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
                    px[dx] = (uint16_t)(((rr & 0xF8) << 8) |
                                        ((gg & 0xFC) << 3) | (bb >> 3));
                }
                put_pair(out, px[0], px[1]);
#else
                const uint16_t c = (uint16_t)(((r & 0xF8) << 8) |
                                              ((g & 0xFC) << 3) | (b >> 3));
                put_pair(out, c, c);
#endif
            }
        }
    }
}
