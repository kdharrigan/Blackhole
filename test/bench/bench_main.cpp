// ---------------------------------------------------------------------------
// bench_main.cpp -- Phase 0 measurement harness (PLAN_2 sec.8)
//
// This is the gate for every later decision.  The whole architecture is a bet
// that PSRAM bandwidth, not compute, is the binding constraint; these numbers
// either confirm that or send you back to the drawing board before you have
// written a renderer around a wrong assumption.
//
// Commit the output to the README.
//
//   pio run -t upload -e bench && pio device monitor
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "bh_blit.h"
#include "bh_config.h"
#include "bh_display.h"
#include "bh_render.h"

#define MB (1024.0 * 1024.0)

static uint32_t lcg = 12345;
static inline uint32_t rnd(void) { lcg = lcg * 1664525u + 1013904223u; return lcg; }

static void bench_psram_seq_write(void)
{
    const size_t n = 1 << 20;                       // 1 MiB
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!p) { Serial.println("  psram seq write   : ALLOC FAILED"); return; }
    const uint32_t t0 = micros();
    for (int rep = 0; rep < 8; rep++) memset(p, rep, n);
    const uint32_t dt = micros() - t0;
    Serial.printf("  psram seq write   : %6.1f MB/s\n", (8.0 * n / MB) / (dt / 1e6));
    heap_caps_free(p);
}

static void bench_psram_rand_read(void)
{
    const size_t n = 1 << 20;
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!p) { Serial.println("  psram rand read   : ALLOC FAILED"); return; }
    memset(p, 1, n);
    volatile uint32_t acc = 0;
    const int iters = 1 << 20;
    const uint32_t t0 = micros();
    for (int i = 0; i < iters; i++) acc += p[rnd() & (n - 1)];
    const uint32_t dt = micros() - t0;
    Serial.printf("  psram rand read   : %6.1f M reads/s (acc=%lu)\n",
                  iters / (double)dt, (unsigned long)acc);
    heap_caps_free(p);
}

static void bench_flash_rand_read(void)
{
    // The whole LUT strategy rests on this: flash .rodata is on a different SPI
    // bus from the octal PSRAM, so these reads should NOT slow down while the
    // panel is scanning out.  If this number collapses under scan-out, the
    // plan's rule 2 is wrong for this board and the LUTs need rethinking.
    extern const uint8_t *bh_turb_data;
    volatile uint32_t acc = 0;
    const int iters = 1 << 20;
    const uint32_t mask = BH_TURB_N * BH_TURB_N - 1;
    const uint32_t t0 = micros();
    for (int i = 0; i < iters; i++) acc += bh_turb_data[rnd() & mask];
    const uint32_t dt = micros() - t0;
    Serial.printf("  flash rand read   : %6.1f M reads/s (acc=%lu)\n",
                  iters / (double)dt, (unsigned long)acc);
}

static void bench_sram_rand_read(void)
{
    const size_t n = 1 << 15;
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_INTERNAL);
    if (!p) { Serial.println("  sram rand read    : ALLOC FAILED"); return; }
    memset(p, 1, n);
    volatile uint32_t acc = 0;
    const int iters = 1 << 20;
    const uint32_t t0 = micros();
    for (int i = 0; i < iters; i++) acc += p[rnd() & (n - 1)];
    const uint32_t dt = micros() - t0;
    Serial.printf("  sram rand read    : %6.1f M reads/s (acc=%lu)\n",
                  iters / (double)dt, (unsigned long)acc);
    heap_caps_free(p);
}

static void bench_render_and_blit(void)
{
    static bh_frame_t f;
    memset(&f, 0, sizeof f);
    f.fade_q8 = 256;

    uint32_t best_r = 0xFFFFFFFF, best_b = 0xFFFFFFFF;
    for (int i = 0; i < 30; i++) {
        bh_render_phase(&f, i * 33u);
        uint32_t t0 = micros();
        bh_render_frame(&f);
        uint32_t t1 = micros();
        bh_blit(bh_display_back_buffer(), i);
        uint32_t t2 = micros();
        bh_display_swap();
        if (t1 - t0 < best_r) best_r = t1 - t0;
        if (t2 - t1 < best_b) best_b = t2 - t1;
    }
    const double fb_mb = (double)BH_PANEL_W * BH_PANEL_H * 2 / MB;
    Serial.printf("  render %dx%d     : %6lu us (best of 30)\n",
                  BH_RENDER_W, BH_RENDER_H, (unsigned long)best_r);
    Serial.printf("  blit %d->%d       : %6lu us  = %.1f MB/s to PSRAM\n",
                  BH_RENDER_W, BH_PANEL_W, (unsigned long)best_b,
                  fb_mb / (best_b / 1e6));
    Serial.printf("  implied ceiling   : %6.1f fps\n",
                  1e6 / (double)(best_r + best_b));
}

static void bench_refresh(void)
{
    const uint32_t v0 = bh_display_vsync_count();
    const uint32_t t0 = millis();
    delay(2000);
    const uint32_t dv = bh_display_vsync_count() - v0;
    const uint32_t dt = millis() - t0;
    Serial.printf("  panel refresh     : %6.2f Hz (%lu vsyncs in %lu ms)\n",
                  1000.0 * dv / (double)dt, (unsigned long)dv, (unsigned long)dt);
}

void setup()
{
    Serial.begin(115200);
    delay(500);
    Serial.println("\n=== Phase 0 measurement harness ===");
    Serial.printf("CPU %lu MHz   LUT hash %s\n",
                  (unsigned long)getCpuFrequencyMhz(), BH_LUT_HASH);

    if (!bh_display_init()) { Serial.println("display init failed"); return; }
    if (!bh_render_init()) { Serial.println("render init failed"); return; }

    Serial.printf("  free internal     : %7lu B\n",
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    Serial.printf("  free psram        : %7lu B\n",
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    Serial.printf("  flash .rodata LUT : %7u B\n",
                  (unsigned)(BH_RAY_BYTES + BH_SKY_BYTES + BH_TURB_BYTES +
                             BH_RAMP_BYTES + BH_TRAJ_BYTES + BH_SCREEN_BYTES));

    bench_psram_seq_write();
    bench_psram_rand_read();
    bench_flash_rand_read();
    bench_sram_rand_read();
    bench_refresh();
    bench_render_and_blit();

    Serial.println("=== copy the block above into the README ===");
}

void loop() { delay(1000); }
