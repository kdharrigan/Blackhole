// ---------------------------------------------------------------------------
// board_config.h -- Waveshare ESP32-S3-Touch-LCD-4B hardware description
// ---------------------------------------------------------------------------
//
//  !!  READ THIS BEFORE YOU BUILD  !!
//
// Every value in this file must be transcribed from the vendor demo archive
// `ESP32-S3-Touch-LCD-4B-Demo` (Waveshare wiki -> Resources).  The wiki page
// itself does NOT publish the GPIO map or the RGB timings, and the 4.3"/7"
// boards use a DIFFERENT map -- copying from them produces a rolling or
// colour-swapped panel that costs a day to diagnose.
//
// The values below are PLACEHOLDERS.  They are here so the project compiles
// and so you can see the shape of what is needed; they are not claimed to be
// correct for your board.  Replace each group, then set BOARD_CONFIG_VERIFIED
// to 1.  Fill in the `cite:` comment for each group with the demo file and
// line you took it from -- future you will want to know.
//
// Extraction checklist (PLAN_2 sec.2):
//   [ ] 16 RGB data GPIOs: R0-R4, G0-G5, B0-B4
//   [ ] DE, VSYNC, HSYNC, PCLK
//   [ ] ST7701 command interface pins (direct GPIO or TCA9554 bits)
//   [ ] ST7701 init sequence, byte for byte
//   [ ] RGB timing: pclk Hz, h/v front porch, back porch, pulse width, polarity
//   [ ] GT911 SDA/SCL/INT/RST and the address that actually ACKs (0x5D or 0x14)
//   [ ] TCA9554 address and bit map
//
// GATE: do not write or enable render code until solid R / G / B / white /
// black full screens display with no roll, shimmer or horizontal offset.
// Red showing as blue means the R and B pin groups are swapped.
// `bh_display_test_pattern()` in bh_display.cpp drives exactly that test.
// ---------------------------------------------------------------------------

#pragma once
#include <stdint.h>

// Flip to 1 once every group below has been transcribed and cited.
// (Can also be set from build_flags, e.g. -DBOARD_CONFIG_VERIFIED=1.)
#ifndef BOARD_CONFIG_VERIFIED
#define BOARD_CONFIG_VERIFIED 0
#endif

#if !BOARD_CONFIG_VERIFIED
#error "board_config.h still holds placeholder pins/timings. Transcribe them \
from the ESP32-S3-Touch-LCD-4B-Demo archive, then set BOARD_CONFIG_VERIFIED 1. \
See the checklist at the top of this file."
#endif

// ---------------------------------------------------------------------------
// Panel geometry -- these are board facts, not placeholders.
// ---------------------------------------------------------------------------
#define LCD_H_RES 480
#define LCD_V_RES 480

// ---------------------------------------------------------------------------
// RGB parallel data bus.                          cite: ____________________
// Order matters: index 0 is the least significant bit of each colour group.
// ---------------------------------------------------------------------------
#define LCD_PIN_R0 -1
#define LCD_PIN_R1 -1
#define LCD_PIN_R2 -1
#define LCD_PIN_R3 -1
#define LCD_PIN_R4 -1

#define LCD_PIN_G0 -1
#define LCD_PIN_G1 -1
#define LCD_PIN_G2 -1
#define LCD_PIN_G3 -1
#define LCD_PIN_G4 -1
#define LCD_PIN_G5 -1

#define LCD_PIN_B0 -1
#define LCD_PIN_B1 -1
#define LCD_PIN_B2 -1
#define LCD_PIN_B3 -1
#define LCD_PIN_B4 -1

// ---------------------------------------------------------------------------
// RGB sync / clock.                               cite: ____________________
// ---------------------------------------------------------------------------
#define LCD_PIN_DE    -1
#define LCD_PIN_VSYNC -1
#define LCD_PIN_HSYNC -1
#define LCD_PIN_PCLK  -1
#define LCD_PIN_DISP  -1   // -1 if the panel has no DISP/EN line

// ---------------------------------------------------------------------------
// RGB timing block.                               cite: ____________________
//
// refresh = pclk / ((H_RES+hfp+hbp+hsw) * (V_RES+vfp+vbp+vsw))
//
// Start at the vendor's pclk.  Phase 0 of the build plan asks you to find the
// maximum stable pclk and then back off 20%; every extra MHz here is PSRAM
// bandwidth taken away from the renderer (PLAN_2 sec.3).
// ---------------------------------------------------------------------------
#define LCD_PCLK_HZ        (16 * 1000 * 1000)
#define LCD_HSYNC_FRONT     10
#define LCD_HSYNC_BACK      10
#define LCD_HSYNC_PULSE      8
#define LCD_VSYNC_FRONT     10
#define LCD_VSYNC_BACK      10
#define LCD_VSYNC_PULSE      8

#define LCD_PCLK_ACTIVE_NEG  1   // 1 = data latched on the falling edge
#define LCD_DE_IDLE_HIGH     0
#define LCD_PCLK_IDLE_HIGH   0
#define LCD_HSYNC_IDLE_LOW   0
#define LCD_VSYNC_IDLE_LOW   0

// Double buffering.  Two framebuffers let us swap on the vsync callback
// instead of tearing; each costs 450 KB of PSRAM.
#define LCD_NUM_FB           2

// ---------------------------------------------------------------------------
// I2C bus (GT911 touch, TCA9554 expander, AXP2101 PMIC, ADS1115 sensor ADCs)
//                                                 cite: ____________________
// ---------------------------------------------------------------------------
#define I2C_PIN_SDA  -1
#define I2C_PIN_SCL  -1
#define I2C_FREQ_HZ  400000

#define GT911_ADDR_PRIMARY   0x5D   // probe this first, then 0x14
#define GT911_ADDR_SECONDARY 0x14
#define GT911_PIN_INT        -1
#define GT911_PIN_RST        -1     // may be a TCA9554 bit; see below

#define TCA9554_ADDR   0x20
#define AXP2101_ADDR   0x34

// TCA9554 bit assignments.                        cite: ____________________
// Set to -1 for any line that is a direct GPIO instead of an expander bit.
#define TCA_BIT_LCD_RST     -1
#define TCA_BIT_TP_RST      -1
// Spare expander bits drive the analog mux select lines for the sensor ring
// (PLAN_2 sec.6) -- there are no free ESP32 GPIOs on this board.
#define TCA_BIT_MUX_S0      -1
#define TCA_BIT_MUX_S1      -1
#define TCA_BIT_MUX_S2      -1
#define TCA_BIT_MUX_S3      -1
#define TCA_BIT_MUX_EN_A    -1   // enable for mux A (zones 0..15)
#define TCA_BIT_MUX_EN_B    -1   // enable for mux B (zones 16..19)

// ---------------------------------------------------------------------------
// Backlight.  On this board the backlight is a PMIC rail (AXP2101 DLDO1), not
// a GPIO PWM channel -- so brightness control goes through XPowersLib, and the
// screensaver fade ramps this rail *and* a software gain (PLAN_2 sec.5 Phase 5).
//                                                 cite: ____________________
// ---------------------------------------------------------------------------
#define BL_USE_AXP2101      1
#define BL_AXP_RAIL_MV_MIN  2600
#define BL_AXP_RAIL_MV_MAX  3300

// ---------------------------------------------------------------------------
// ST7701 command interface.                       cite: ____________________
//
// The ST7701 takes its init over a 3-wire 9-bit SPI (SCL/SDA/CS), which on
// this board may hang off the TCA9554 rather than real GPIOs.  Set the pins
// that exist and leave the others -1; bh_display.cpp bit-bangs either way.
// ---------------------------------------------------------------------------
#define ST7701_PIN_CS   -1
#define ST7701_PIN_SCK  -1
#define ST7701_PIN_SDA  -1
#define ST7701_TCA_CS   -1   // or a TCA9554 bit index
#define ST7701_TCA_SCK  -1
#define ST7701_TCA_SDA  -1

// ---------------------------------------------------------------------------
// ST7701 initialisation sequence.                 cite: ____________________
//
// Transcribe byte for byte from the demo.  Format, one command per row:
//     { cmd, delay_ms, arg_count, { args... } }
// A delay_ms of 0 means no wait.  Do not "clean up" or reorder the vendor
// sequence: the ST7701 bank-switches (0xFF selects the command bank) and the
// magic values are panel-module specific.
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t cmd;
    uint8_t delay_ms;
    uint8_t n_args;
    uint8_t args[16];
} st7701_cmd_t;

static const st7701_cmd_t ST7701_INIT_SEQ[] = {
    // ---- PLACEHOLDER: replace wholesale with the vendor sequence ----------
    { 0xFF, 0,   5, { 0x77, 0x01, 0x00, 0x00, 0x10 } },  // command bank select
    { 0x11, 120, 0, { 0 } },                             // sleep out
    { 0x29, 20,  0, { 0 } },                             // display on
};
#define ST7701_INIT_SEQ_LEN (sizeof(ST7701_INIT_SEQ) / sizeof(ST7701_INIT_SEQ[0]))
