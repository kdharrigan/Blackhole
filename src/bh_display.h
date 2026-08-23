#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "board_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// Drive one TCA9554 expander bit.  Exposed because the sensor ring's analog
// mux select lines come off this expander's spare bits -- there are no free
// ESP32 GPIOs on this board (PLAN_2 sec.6).
void bh_tca_set(int bit, bool level);
void bh_tca_input(int bit);

// Reset the GT911 through the expander, holding INT low so it latches 0x5D.
// Called by bh_display_init() before the panel comes up.
void bh_display_reset_touch(void);

// Brings up the ST7701 over its 3-wire command interface, then starts the RGB
// peripheral with two PSRAM framebuffers.
bool bh_display_init(void);

// The framebuffer that is NOT currently being scanned out.  Render into this.
uint16_t *bh_display_back_buffer(void);

// Hand the back buffer to the panel; it becomes visible at the next vsync.
void bh_display_swap(void);

// Resync the RGB peripheral.  If the image ever slides sideways and stays
// shifted, this puts it back without a reboot -- that failure mode comes from
// PSRAM contention during a frame, and the peripheral cannot recover on its own.
void bh_display_restart(void);

// Nominal refresh period in microseconds, from the timing block.  A frame that
// lands just over this alternates between one and two refreshes -- 42 fps and
// 21 fps beating against each other, which is what jitter usually is here.
#define BH_REFRESH_US \
    ((uint32_t)((uint64_t)(LCD_H_RES + LCD_HSYNC_FRONT + LCD_HSYNC_BACK + \
                           LCD_HSYNC_PULSE) * \
                (uint64_t)(LCD_V_RES + LCD_VSYNC_FRONT + LCD_VSYNC_BACK + \
                           LCD_VSYNC_PULSE) * 1000000ULL / LCD_PCLK_HZ))

// Probe every I2C address and print what answered.  The board should show
// 0x20 TCA9554, 0x34 AXP2101, 0x5D or 0x14 GT911, 0x18 ES8311, 0x51 RTC,
// 0x6B IMU -- anything missing points straight at the subsystem that will fail.
void bh_i2c_scan(void);

// vsync counter, for measuring the achieved refresh rate in Phase 0.
uint32_t bh_display_vsync_count(void);

// Backlight, 0..255.  A NO-OP on the 4B by default -- see board_config.h.
// The screensaver fade runs on the software LUT gain instead.
void bh_display_set_backlight(uint8_t level);

// PLAN_2 sec.2 gate: solid R / G / B / white / black.  Run this and confirm the
// panel is clean before enabling any render code.  Red showing as blue means
// the R and B pin groups are swapped in board_config.h.
void bh_display_test_pattern(void);

#ifdef __cplusplus
}
#endif
