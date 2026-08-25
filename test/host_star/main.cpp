// ---------------------------------------------------------------------------
// test/host_star -- run the tidal-disruption state machine on a workstation.
//
// The event's shape is a timeline: how long the star takes to fall in, whether
// it happens once or repeats, how far the accretion rate climbs and how it
// decays.  None of that is visible in a still frame, so it is checked here --
// src/bh_star.cpp unmodified, stepped at a fixed frame interval.
//
//   ./host_star <ms_per_step> <total_ms> [assets_dir]
// prints:  t_ms,phase,accretion_q8,img0_r,img0_b,img1_r,img1_b,flash
// ---------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bh_render.h"
#include "bh_assets.h"
#include "bh_feed.h"
#include "bh_star.h"

const uint8_t  *bh_ray_data    = nullptr;
const uint16_t *bh_sky_data    = nullptr;
const uint8_t  *bh_turb_data   = nullptr;
const uint8_t  *bh_ramp_data   = nullptr;
const uint8_t  *bh_traj_data   = nullptr;
const uint8_t  *bh_snd_data       = nullptr;
const uint8_t  *bh_snd_front_data = nullptr;
const uint8_t  *bh_snd_ramp_data  = nullptr;
const uint8_t  *bh_star_data      = nullptr;
uint32_t bh_star_size = 0;
uint32_t bh_ray_size = 0, bh_sky_size = 0, bh_turb_size = 0;
uint32_t bh_ramp_size = 0, bh_traj_size = 0;
uint32_t bh_snd_size = 0, bh_snd_front_size = 0, bh_snd_ramp_size = 0;
#if BH_FEED_GLOW
const uint16_t *bh_screen_data = nullptr;
uint32_t bh_screen_size = 0;
#endif

static void *slurp(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc((size_t)n);
    if (fread(p, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); exit(2); }
    fclose(f);
    *size = (uint32_t)n;
    return p;
}

// bh_star_splat() reads the index buffer the renderer owns; the state machine
// under test never touches it, so a scratch buffer is enough.
extern uint8_t *bh_index_buf;

int main(int argc, char **argv)
{
    const uint32_t step = (argc > 1) ? (uint32_t)strtoul(argv[1], nullptr, 10) : 70u;
    const uint32_t total = (argc > 2) ? (uint32_t)strtoul(argv[2], nullptr, 10) : 300000u;
    const char *dir = (argc > 3) ? argv[3] : "assets";

    char p[512];
#define LOAD(sym, file, type) \
    snprintf(p, sizeof p, "%s/%s", dir, file); \
    bh_##sym##_data = (const type *)slurp(p, &bh_##sym##_size)
    LOAD(ray, "bh_ray.bin", uint8_t);
    LOAD(sky, "bh_sky.bin", uint16_t);
    LOAD(turb, "bh_turb.bin", uint8_t);
    LOAD(ramp, "bh_ramp.bin", uint8_t);
    LOAD(traj, "bh_traj.bin", uint8_t);
    LOAD(snd, "bh_snd.bin", uint8_t);
    LOAD(snd_front, "bh_snd_front.bin", uint8_t);
    LOAD(snd_ramp, "bh_snd_ramp.bin", uint8_t);
    LOAD(star, "bh_star.bin", uint8_t);
#if BH_FEED_GLOW
    LOAD(screen, "bh_screen.bin", uint16_t);
#endif
#undef LOAD

    if (!bh_render_init()) return 1;

    static bh_frame_t f;
    memset(&f, 0, sizeof f);
    f.fade_q8 = 256;
    bh_feed_init(&f);
    bh_star_init();
    bh_star_seed(0xC0FFEEu);      // pinned, so the sequence is repeatable

    printf("t_ms,phase,acc_q8,r0,b0,r1,b1,flash,star\n");
    for (uint32_t t = 0; t <= total; t += step) {
        bh_feed_decay(&f);
        bh_star_tick(t, &f);
        // Draw into the real index buffer so the splat path runs too.
        memset(bh_index_buf, 0, (size_t)BH_RENDER_W * BH_RENDER_H);
        bh_star_splat(256);

        // Read back what the splat actually drew, rather than trusting state.
        int r0 = 0, b0 = 0, r1 = 0, b1 = 0;
        const bh_star_step_t *s = bh_star_current();
        if (s) { r0 = s->img[0].r; b0 = s->img[0].b;
                 r1 = s->img[1].r; b1 = s->img[1].b; }
        printf("%u,%d,%u,%d,%d,%d,%d,%d,%u\n", (unsigned)t, (int)bh_star_phase(),
               (unsigned)bh_star_accretion_q8(), r0, b0, r1, b1,
               (int)bh_star_flash(), (unsigned)bh_star_index());
    }
    return 0;
}
