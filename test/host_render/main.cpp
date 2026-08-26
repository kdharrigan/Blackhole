// ---------------------------------------------------------------------------
// test/host_render -- run the real firmware inner loop on a workstation.
//
// This links src/bh_render.cpp and src/bh_blit.cpp *unmodified* against the
// same assets/*.bin the device gets, and writes the resulting RGB565
// framebuffer out.  tools/compare_host.py then diffs it against tools/preview.py.
//
// The point is that "the preview matches the panel" stops being an article of
// faith: preview.py is a model of this code, and this code is what runs on the
// board, so a divergence shows up here instead of on a photograph.
//
//   g++ -O2 -I src -o host_render test/host_render/main.cpp
//              src/bh_render.cpp src/bh_blit.cpp src/bh_feed.cpp src/bh_star.cpp
//   ./host_render <t_ms> <out.raw>
// ---------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bh_render.h"
#include "bh_blit.h"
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
    if (fread(p, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read %s\n", path); exit(2); }
    fclose(f);
    *size = (uint32_t)n;
    return p;
}

int main(int argc, char **argv)
{
    const uint32_t t_ms = (argc > 1) ? (uint32_t)strtoul(argv[1], nullptr, 10) : 0u;
    const char *out = (argc > 2) ? argv[2] : "host_frame.raw";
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

    // argv[9] is the screensaver fade, Q8 -- it scales the disk and the star
    // by the same factor, which is the thing worth checking.
    const uint16_t fade = (uint16_t)((argc > 9) ? atoi(argv[9]) : 256);

    static bh_frame_t f;
    memset(&f, 0, sizeof f);
    f.fade_q8 = fade;
    bh_feed_init(&f);
    bh_render_phase(&f, t_ms);

    // Optional demo lamp, so the feed path is compared too rather than only the
    // static disk.  argv[4] is the bezel angle in degrees, argv[5] the weight.
    if (argc > 5 && atof(argv[5]) > 0.0) {
        bh_lobe_t lobe;
        lobe.theta = (float)atof(argv[4]) * 3.14159265358979f / 180.0f;
        lobe.weight = (argc > 5) ? (float)atof(argv[5]) : 1.0f;
        lobe.conc = 0.95f;
        bh_feed_deposit(&f, &lobe, 1, t_ms);
        bh_feed_glow(&f, &lobe, 1);
    }

    bh_render_rows(&f, 0, BH_RENDER_H);

    // argv[6] is the acoustic level 0..256 (what the microphone drives)
    const uint16_t snd_gain = (argc > 6) ? (uint16_t)atoi(argv[6]) : 0;
    bh_render_acoustic(t_ms, snd_gain);

    // argv[7] is the position along the tidal-disruption path in 1/256ths of
    // a baked step (negative for none) and argv[8] the disruption flash.
    if (argc > 7) {
        // argv[10] picks which of the baked paths, so the comparison covers
        // more than path 0.
        bh_star_seed(1);
        bh_star_select((uint8_t)((argc > 10) ? atoi(argv[10]) : 0));
        bh_star_set_step_q8((int32_t)atol(argv[7]),
                            (uint8_t)((argc > 8) ? atoi(argv[8]) : 0));
        bh_star_splat(fade);
    }

    // argv[11] selects the smoothed upscale.
    bh_blit_set_smooth(argc > 11 && atoi(argv[11]) != 0);

    uint16_t *fb = (uint16_t *)malloc((size_t)BH_PANEL_W * BH_PANEL_H * 2);
    bh_blit(fb, 0);

    FILE *o = fopen(out, "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", out); return 2; }
    fwrite(fb, 2, (size_t)BH_PANEL_W * BH_PANEL_H, o);
    fclose(o);
    printf("host_render: wrote %s  %dx%d RGB565  t=%u ms\n",
           out, BH_PANEL_W, BH_PANEL_H, (unsigned)t_ms);
    return 0;
}
