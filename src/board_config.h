// ---------------------------------------------------------------------------
// board_config.h -- Waveshare ESP32-S3-Touch-LCD-4B hardware description
//
// The pin map, timings and expander bit assignments below are transcribed from
// a build that is KNOWN WORKING on this exact board (kdharrigan/CMS-LCD,
// firmware-esp32-lcd/), cross-checked against Arduino_GFX's own ST7701 tables.
// See docs/WAVESHARE_ESP32S3_TOUCH_LCD_4B.md for the source and the reasoning.
//
// Treat these as authoritative over anything found online: most Waveshare demo
// code targets the 4.3B, the ESP32_Display_Panel presets, or ESP-IDF, and none
// of those drop in cleanly here.
//
// STILL VERIFY ON YOUR HARDWARE.  BOARD_CONFIG_VERIFIED is 1 because these
// values came off working hardware, but the sec.2 colour gate exists for a
// reason -- run it (BH_BRINGUP=1, the default) before enabling the renderer.
// ---------------------------------------------------------------------------

#pragma once
#include <stdint.h>

// Set to 0 to re-arm the "transcribe the pin map" guard, e.g. if you are
// porting this to a different board.
#ifndef BOARD_CONFIG_VERIFIED
#define BOARD_CONFIG_VERIFIED 1
#endif

#if !BOARD_CONFIG_VERIFIED
#error "board_config.h has been marked unverified. Transcribe the pin map and \
timings for your board, then set BOARD_CONFIG_VERIFIED 1."
#endif

// ---------------------------------------------------------------------------
// Panel geometry
// ---------------------------------------------------------------------------
#define LCD_H_RES 480
#define LCD_V_RES 480

// ---------------------------------------------------------------------------
// RGB565 parallel bus, 16-bit.
//
// The board's silk labels the nets R1-R5 / G0-G5 / B1-B5 because the panel's
// colour LSBs are not wired, so the R1..R5 nets land in the driver's R0..R4
// slots (likewise blue).
//
// NOTE G0 = IO21, THEN IO8, IO18.  Any list that reads "G0-5 = 8,18,21,45,38,39"
// is sorted by pin number, not by bit position, and will scramble green.
// ---------------------------------------------------------------------------
#define LCD_PIN_R0 10
#define LCD_PIN_R1 11
#define LCD_PIN_R2 12
#define LCD_PIN_R3 13
#define LCD_PIN_R4 14

#define LCD_PIN_G0 21
#define LCD_PIN_G1  8
#define LCD_PIN_G2 18
#define LCD_PIN_G3 45
#define LCD_PIN_G4 38
#define LCD_PIN_G5 39

#define LCD_PIN_B0 40
#define LCD_PIN_B1 41
#define LCD_PIN_B2 42
#define LCD_PIN_B3  2
#define LCD_PIN_B4  1

// ---------------------------------------------------------------------------
// RGB sync / clock
// ---------------------------------------------------------------------------
#define LCD_PIN_DE    17
#define LCD_PIN_VSYNC  3
#define LCD_PIN_HSYNC 46
#define LCD_PIN_PCLK   9
#define LCD_PIN_DISP  -1   // this panel has no DISP/EN line

// ---------------------------------------------------------------------------
// RGB timing.
//
//   refresh = pclk / ((480+hfp+hbp+hsw) * (480+vfp+vbp+vsw))
//           = 12 MHz / (548 * 518) = 42.3 Hz
//
// 12 MHz is Arduino_GFX's default for a 16-bit bus, and is what the working
// build ran at.  A LOWER pclk is actively good for us: scan-out is a constant
// drain on the PSRAM bandwidth the renderer needs (PLAN_2 sec.3), and 42 Hz is
// comfortably above the 25 FPS target.  Raise it only if you have a reason, and
// re-run the Phase 0 bench if you do.
//
// If the image tears or sits shifted, the official BSP alternative is
//   hfp=20 hpw=10 hbp=10 / vfp=10 vpw=10 vbp=10, pclk 16 MHz.
// ---------------------------------------------------------------------------
// Overridable from build_flags: dropping the pixel clock hands PSRAM
// bandwidth back to the renderer, at the cost of refresh rate.  9 MHz gives
// 31.7 Hz and frees ~6 MB/s.
#ifndef LCD_PCLK_HZ
#define LCD_PCLK_HZ        (12 * 1000 * 1000)
#endif
#define LCD_HSYNC_FRONT     10
#define LCD_HSYNC_BACK      50
#define LCD_HSYNC_PULSE      8
#define LCD_VSYNC_FRONT     10
#define LCD_VSYNC_BACK      20
#define LCD_VSYNC_PULSE      8

// Arduino_GFX passes hsync_polarity/vsync_polarity = 1 for this panel, and maps
// them as  idle_low = (polarity == 0) ? 1 : 0  -- so both idle_low flags are 0.
#define LCD_HSYNC_IDLE_LOW   0
#define LCD_VSYNC_IDLE_LOW   0
#define LCD_DE_IDLE_HIGH     0
#define LCD_PCLK_ACTIVE_NEG  0
#define LCD_PCLK_IDLE_HIGH   0

// Two framebuffers, 450 KB each in PSRAM, swapped on vsync.
#define LCD_NUM_FB           2

// ---------------------------------------------------------------------------
// I2C -- one shared bus; everything on this board hangs off it.
// Scan should show: 0x20 TCA9554, 0x34 AXP2101, 0x5D (or 0x14) GT911,
//                   0x18 ES8311, 0x51 PCF85063, 0x6B QMI8658
// ---------------------------------------------------------------------------
#define I2C_PIN_SDA  47
#define I2C_PIN_SCL  48
#define I2C_FREQ_HZ  400000

#define GT911_ADDR_PRIMARY   0x5D
#define GT911_ADDR_SECONDARY 0x14
#define GT911_PIN_INT        -1     // on the expander, not a GPIO -- see below
#define GT911_PIN_RST        -1

#define TCA9554_ADDR   0x20
#define AXP2101_ADDR   0x34

// ---------------------------------------------------------------------------
// TCA9554 expander bit map -- the part people miss.  The panel cannot be
// initialised without it, and the GT911 cannot be reset or have its address
// latched without it either.
//
//   EXIO0  LCD CS        EXIO4  (free -- the ONLY spare bit)
//   EXIO1  LCD SDA       EXIO5  GT911 RST
//   EXIO2  LCD SCL       EXIO6  GT911 INT
//   EXIO3  speaker amp   EXIO7  LCD RST
// ---------------------------------------------------------------------------
#define TCA_BIT_LCD_CS      0
#define TCA_BIT_LCD_SDA     1
#define TCA_BIT_LCD_SCL     2
#define TCA_BIT_SPK_EN      3
#define TCA_BIT_SPARE       4
#define TCA_BIT_TP_RST      5
#define TCA_BIT_TP_INT      6
#define TCA_BIT_LCD_RST     7

// ---------------------------------------------------------------------------
// Backlight -- GPIO4, and DO NOT DRIVE IT.
//
// The AP3032 driver is enabled by its own pull and the panel lights on power-up.
// Driving GPIO4 at all -- even digitalWrite(4, HIGH) -- has been observed to
// leave the screen DARK on this board, and Waveshare's own working Hello-World
// never touches it.  A black screen after a successful panel init is almost
// always this.
//
// The 4B also needs no AXP2101 rail sequencing: panel, touch and backlight all
// come up on PMU defaults and the working firmware never writes to 0x34.
// (Guides for other Waveshare boards insist otherwise; on this one it is wasted
// effort at best.)
//
// Consequence for the screensaver: the fade is done ENTIRELY with the software
// gain on the LUT (PLAN_2 sec.5 Phase 5 wanted both).  That is no loss -- the
// plan itself notes the hole materialising out of black looks better than
// dimming the panel.  Set BL_ALLOW_DRIVE to 1 only after you have confirmed the
// polarity on your own hardware.
// ---------------------------------------------------------------------------
#define BL_PIN            4
#define BL_ALLOW_DRIVE    0
#define BL_USE_AXP2101    0

// ---------------------------------------------------------------------------
// ST7701 command interface: 3-wire 9-bit SPI, all three lines on the expander.
// ---------------------------------------------------------------------------
#define ST7701_PIN_CS   -1
#define ST7701_PIN_SCK  -1
#define ST7701_PIN_SDA  -1
#define ST7701_TCA_CS   TCA_BIT_LCD_CS
#define ST7701_TCA_SCK  TCA_BIT_LCD_SCL
#define ST7701_TCA_SDA  TCA_BIT_LCD_SDA

// ---------------------------------------------------------------------------
// Sensor ring wiring (PLAN_2 sec.6).
//
// The plan assumed spare TCA9554 bits would drive a 16-channel mux's four
// select lines plus two enables.  They do not exist: exactly ONE expander bit
// (EXIO4) is free, and the only free GPIOs on the whole board are IO19 and IO20
// (the native-USB pins, free because flashing goes through the CH343P port) and
// IO0 (BOOT, with an external pull-up).
//
// So three digital lines, total.  Two wirings fit:
//
//  RING_ADC_MUX4051 (default) -- three CD74HC4051 8:1 muxes sharing S0..S2,
//      each feeding its own ADS1115 single-ended input:
//          mux A -> AIN0, zones 0..7
//          mux B -> AIN1, zones 8..15
//          mux C -> AIN2, zones 16..19  (4 of 8 used)
//      24 channels from 3 select lines and one ADC.  Uses the parts the plan
//      already specified.
//
//  RING_ADC_ADS7128 -- two ADS7128 12-channel I2C ADCs, no select lines at all.
//      Cleanest if you would rather not spend IO19/IO20.  Not implemented here;
//      swap the reader in bh_sensor_ring.cpp.
// ---------------------------------------------------------------------------
#define RING_ADC_MUX4051   0
#define RING_ADC_ADS7128   1
#ifndef RING_ADC_MODE
#define RING_ADC_MODE      RING_ADC_MUX4051
#endif

// Shared 4051 select lines.  Negative means "expander bit"; encode as
// -(bit + 1) so that bit 4 is -5.  Positive values are plain GPIOs.
#define RING_SEL0_GPIO     19
#define RING_SEL1_GPIO     20
#define RING_SEL2_TCA      TCA_BIT_SPARE

#define ADS1115_ADDR       0x48

// ---------------------------------------------------------------------------
// I2S audio.  Mic -> ES8311 ADC -> I2S DIN.
//
// The ES8311 register sequence below is the standard ADC-path init for the
// part, NOT transcribed from the Waveshare demo -- treat it the way you treated
// the ST7701 table before it was verified.  If the mic reads silence or noise,
// check this against the vendor demo first.  bh_audio falls back to reporting
// silence (rather than garbage) if the codec does not ACK at 0x18.
// ---------------------------------------------------------------------------
#define I2S_PIN_MCLK   5
#define I2S_PIN_BCLK  16
#define I2S_PIN_LRCK   7
#define I2S_PIN_DOUT   6    // ESP32 -> codec (playback; unused here)
#define I2S_PIN_DIN   15    // codec -> ESP32 (the microphone)

#define ES8311_ADDR   0x18
#define ES7210_ADDR   0x40   // some 4B units route mics through an ES7210

#define AUDIO_SAMPLE_RATE 16000

typedef struct { uint8_t reg, val; } codec_reg_t;

static const codec_reg_t ES8311_ADC_INIT[] = {
    { 0x00, 0x1F }, { 0x01, 0x30 }, { 0x02, 0x00 }, { 0x03, 0x10 },
    { 0x04, 0x10 }, { 0x05, 0x00 }, { 0x0B, 0x00 }, { 0x0C, 0x00 },
    { 0x10, 0x1F }, { 0x11, 0x7F }, { 0x00, 0x80 },   // power up, slave mode
    { 0x0D, 0x01 }, { 0x01, 0x3F }, { 0x14, 0x1A },   // mic single-ended, PGA
    { 0x12, 0x00 }, { 0x13, 0x10 }, { 0x0E, 0x02 },
    { 0x0F, 0x44 }, { 0x15, 0x00 }, { 0x1B, 0x0A },
    { 0x1C, 0x6A }, { 0x17, 0xC0 },                   // ADC volume
};
#define ES8311_ADC_INIT_LEN (sizeof(ES8311_ADC_INIT) / sizeof(ES8311_ADC_INIT[0]))

// ES7210 4-channel microphone ADC.  The boot I2C scan on this board answers at
// 0x40, and the board guide lists the ES7210 as the mic path (the ES8311 is the
// speaker codec), so this is tried FIRST and the ES8311 is the fallback.
//
// Same caveat as the ST7701 table before it was verified: this is the standard
// init for the part, not transcribed from the Waveshare demo.  If the mic reads
// silence, check it against the demo before anything else.
static const codec_reg_t ES7210_MIC_INIT[] = {
    { 0x00, 0xFF }, { 0x00, 0x41 },                 // reset, then out of reset
    { 0x01, 0x1F },                                 // clock on
    { 0x06, 0x00 }, { 0x07, 0x20 }, { 0x08, 0x10 },
    { 0x09, 0x30 }, { 0x0A, 0x30 }, { 0x0B, 0x00 },
    { 0x02, 0xC1 }, { 0x04, 0x01 }, { 0x05, 0x00 },
    { 0x11, 0x60 },                                 // I2S, 16-bit
    { 0x20, 0x0A }, { 0x21, 0x0A },                 // mic 1/2 digital gain
    { 0x22, 0x0A }, { 0x23, 0x0A },                 // mic 3/4
    { 0x40, 0x42 }, { 0x41, 0x70 }, { 0x42, 0x70 }, // analog power
    { 0x43, 0x1E }, { 0x44, 0x1E },                 // mic bias + PGA
    { 0x45, 0x1E }, { 0x46, 0x1E },
    { 0x47, 0x08 }, { 0x48, 0x08 }, { 0x49, 0x08 }, { 0x4A, 0x08 },
    { 0x00, 0x71 }, { 0x00, 0x41 },                 // start
};
#define ES7210_MIC_INIT_LEN (sizeof(ES7210_MIC_INIT) / sizeof(ES7210_MIC_INIT[0]))

// ---------------------------------------------------------------------------
// ST7701 initialisation sequence
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t cmd;
    uint8_t delay_ms;
    uint8_t n_args;
    uint8_t args[16];
} st7701_cmd_t;

// Generated by tools/st7701_convert.py from
//   /tmp/agfx/src/display/Arduino_RGB_Display.h
// (Arduino_GFX st7701_type1_init_operations -- the table the vendor BSP and
//  the known-working CMS-LCD build both use for this panel.)
// 36 commands, widest argument list 16 bytes.  Do not reorder or 'tidy':
// 0xFF selects the ST7701's command bank, so the ordering is load-bearing.
static const st7701_cmd_t ST7701_INIT_SEQ[] = {
    { 0xFF,   0,  5, { 0x77, 0x01, 0x00, 0x00, 0x10 } },
    { 0xC0,   0,  2, { 0x3B, 0x00 } },
    { 0xC1,   0,  2, { 0x0D, 0x02 } },
    { 0xC2,   0,  2, { 0x31, 0x05 } },
    { 0xCD,   0,  1, { 0x08 } },
    { 0xB0,   0, 16, { 0x00, 0x11, 0x18, 0x0E, 0x11, 0x06, 0x07, 0x08, 0x07, 0x22, 0x04, 0x12, 0x0F, 0xAA, 0x31, 0x18 } },
    { 0xB1,   0, 16, { 0x00, 0x11, 0x19, 0x0E, 0x12, 0x07, 0x08, 0x08, 0x08, 0x22, 0x04, 0x11, 0x11, 0xA9, 0x32, 0x18 } },
    { 0xFF,   0,  5, { 0x77, 0x01, 0x00, 0x00, 0x11 } },
    { 0xB0,   0,  1, { 0x60 } },
    { 0xB1,   0,  1, { 0x32 } },
    { 0xB2,   0,  1, { 0x07 } },
    { 0xB3,   0,  1, { 0x80 } },
    { 0xB5,   0,  1, { 0x49 } },
    { 0xB7,   0,  1, { 0x85 } },
    { 0xB8,   0,  1, { 0x21 } },
    { 0xC1,   0,  1, { 0x78 } },
    { 0xC2,   0,  1, { 0x78 } },
    { 0xE0,   0,  3, { 0x00, 0x1B, 0x02 } },
    { 0xE1,   0, 11, { 0x08, 0xA0, 0x00, 0x00, 0x07, 0xA0, 0x00, 0x00, 0x00, 0x44, 0x44 } },
    { 0xE2,   0, 12, { 0x11, 0x11, 0x44, 0x44, 0xED, 0xA0, 0x00, 0x00, 0xEC, 0xA0, 0x00, 0x00 } },
    { 0xE3,   0,  4, { 0x00, 0x00, 0x11, 0x11 } },
    { 0xE4,   0,  2, { 0x44, 0x44 } },
    { 0xE5,   0, 16, { 0x0A, 0xE9, 0xD8, 0xA0, 0x0C, 0xEB, 0xD8, 0xA0, 0x0E, 0xED, 0xD8, 0xA0, 0x10, 0xEF, 0xD8, 0xA0 } },
    { 0xE6,   0,  4, { 0x00, 0x00, 0x11, 0x11 } },
    { 0xE7,   0,  2, { 0x44, 0x44 } },
    { 0xE8,   0, 16, { 0x09, 0xE8, 0xD8, 0xA0, 0x0B, 0xEA, 0xD8, 0xA0, 0x0D, 0xEC, 0xD8, 0xA0, 0x0F, 0xEE, 0xD8, 0xA0 } },
    { 0xEB,   0,  7, { 0x02, 0x00, 0xE4, 0xE4, 0x88, 0x00, 0x40 } },
    { 0xEC,   0,  2, { 0x3C, 0x00 } },
    { 0xED,   0, 16, { 0xAB, 0x89, 0x76, 0x54, 0x02, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x20, 0x45, 0x67, 0x98, 0xBA } },
    { 0xFF,   0,  5, { 0x77, 0x01, 0x00, 0x00, 0x13 } },
    { 0xE5,   0,  1, { 0xE4 } },
    { 0xFF,   0,  5, { 0x77, 0x01, 0x00, 0x00, 0x00 } },
    { 0x21,   0,  0, { 0 } },
    { 0x3A,   0,  1, { 0x60 } },
    { 0x11, 120,  0, { 0 } },
    { 0x29,   0,  0, { 0 } },
};
#define ST7701_INIT_SEQ_LEN (sizeof(ST7701_INIT_SEQ) / sizeof(ST7701_INIT_SEQ[0]))
