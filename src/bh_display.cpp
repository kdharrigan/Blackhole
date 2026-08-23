// ---------------------------------------------------------------------------
// bh_display.cpp -- ST7701 bring-up and the RGB parallel framebuffer
//
// Driven through esp_lcd directly rather than through Arduino_GFX.  PLAN_2
// sec.10 lists "GFX 1.6.0 hides the framebuffer pointer" as a real risk, and
// per-pixel drawPixel() will never reach frame rate on a 480x480 RGB panel.
// esp_lcd_rgb_panel_get_frame_buffer() is a documented API that hands over the
// raw pointer, so the blit can stream straight into PSRAM.
// ---------------------------------------------------------------------------

#include "bh_display.h"
#include "board_config.h"
#include "bh_config.h"
#include "bh_render.h"

#include <Arduino.h>
#include <string.h>

// One clear error instead of a dozen confusing ones.  Arduino-ESP32 2.x sits on
// ESP-IDF 4.4, whose esp_lcd has no num_fbs, no vsync callback registration and
// -- fatally for this design -- no esp_lcd_rgb_panel_get_frame_buffer().  Without
// a framebuffer pointer the renderer cannot blit at all.
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR < 3
#error "Arduino-ESP32 3.x is required (this is 2.x). PlatformIO's official \
espressif32 platform is frozen on 2.0.x -- use the pioarduino platform URL in \
platformio.ini, which this project already sets. If you overrode `platform`, \
put it back."
#endif

#include <Wire.h>
#include <esp_idf_version.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

static esp_lcd_panel_handle_t s_panel = nullptr;
static uint16_t *s_fb[LCD_NUM_FB] = { nullptr };
static volatile uint32_t s_vsync = 0;
static uint8_t s_back = 1;   // index of the buffer we render into

// ---------------------------------------------------------------------------
// TCA9554 helpers -- several ST7701 and touch control lines hang off the
// expander on this board, and the sensor-ring mux select lines use its spare
// bits (there are no free ESP32 GPIOs).
// ---------------------------------------------------------------------------

static uint8_t s_tca_out = 0xFF;
static uint8_t s_tca_dir = 0xFF;

static void tca_write_reg(uint8_t reg, uint8_t val)
{
    Wire.beginTransmission(TCA9554_ADDR);
    Wire.write(reg);
    Wire.write(val);
    Wire.endTransmission();
}

void bh_tca_input(int bit)
{
    if (bit < 0) return;
    s_tca_dir |= (uint8_t)(1u << bit);
    tca_write_reg(0x03, s_tca_dir);
}

void bh_tca_set(int bit, bool level)
{
    if (bit < 0) return;
    if (level) s_tca_out |= (1u << bit); else s_tca_out &= ~(1u << bit);
    s_tca_dir &= ~(1u << bit);            // configure as output
    tca_write_reg(0x03, s_tca_dir);       // configuration register
    tca_write_reg(0x01, s_tca_out);       // output port register
}

// ---------------------------------------------------------------------------
// ST7701 3-wire 9-bit SPI.  Bit-banged, because the clock and data lines may be
// expander bits rather than real GPIOs.  It runs once at boot, so speed is
// irrelevant; correctness and being able to drive either kind of pin is not.
// ---------------------------------------------------------------------------

static inline void st_pin(int gpio, int tca_bit, bool level)
{
    if (gpio >= 0) digitalWrite(gpio, level);
    else bh_tca_set(tca_bit, level);
}

static void st7701_send9(bool is_data, uint8_t value)
{
    st_pin(ST7701_PIN_CS, ST7701_TCA_CS, false);
    // The 9th (leading) bit is the data/command flag.
    const uint16_t word = (uint16_t)((is_data ? 0x100 : 0x000) | value);
    for (int i = 8; i >= 0; i--) {
        st_pin(ST7701_PIN_SCK, ST7701_TCA_SCK, false);
        st_pin(ST7701_PIN_SDA, ST7701_TCA_SDA, (word >> i) & 1);
        delayMicroseconds(1);
        st_pin(ST7701_PIN_SCK, ST7701_TCA_SCK, true);
        delayMicroseconds(1);
    }
    st_pin(ST7701_PIN_CS, ST7701_TCA_CS, true);
}

// Hold the GT911's INT low across its RST pulse so it latches address 0x5D.
// Both lines are expander bits, so this cannot be done from bh_touch.cpp with
// plain GPIO calls -- and if it is skipped the controller answers at neither
// 0x5D nor 0x14 and touch looks like a dead part.
void bh_display_reset_touch(void)
{
    bh_tca_set(TCA_BIT_TP_INT, false);
    bh_tca_set(TCA_BIT_TP_RST, false);
    delay(20);
    bh_tca_set(TCA_BIT_TP_RST, true);
    delay(100);
    bh_tca_input(TCA_BIT_TP_INT);      // release INT back to the controller
    delay(50);
}

static void st7701_init_sequence(void)
{
    if (ST7701_PIN_CS >= 0) pinMode(ST7701_PIN_CS, OUTPUT);
    if (ST7701_PIN_SCK >= 0) pinMode(ST7701_PIN_SCK, OUTPUT);
    if (ST7701_PIN_SDA >= 0) pinMode(ST7701_PIN_SDA, OUTPUT);

    if (TCA_BIT_LCD_RST >= 0) {
        bh_tca_set(TCA_BIT_LCD_RST, false);
        delay(20);
        bh_tca_set(TCA_BIT_LCD_RST, true);
        delay(120);
    }

    for (size_t i = 0; i < ST7701_INIT_SEQ_LEN; i++) {
        const st7701_cmd_t &c = ST7701_INIT_SEQ[i];
        st7701_send9(false, c.cmd);
        for (uint8_t a = 0; a < c.n_args; a++) st7701_send9(true, c.args[a]);
        if (c.delay_ms) delay(c.delay_ms);
    }
}

// ---------------------------------------------------------------------------

static bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *)
{
    // Not s_vsync++ : compound ops on a volatile are deprecated in C++20.
    s_vsync = s_vsync + 1;
    return false;
}

bool bh_display_init(void)
{
    Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_FREQ_HZ);
    bh_display_reset_touch();          // must happen before anything probes 0x5D
    st7701_init_sequence();

    esp_lcd_rgb_panel_config_t cfg = {};
    cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    cfg.timings.pclk_hz = LCD_PCLK_HZ;
    cfg.timings.h_res = LCD_H_RES;
    cfg.timings.v_res = LCD_V_RES;
    cfg.timings.hsync_pulse_width = LCD_HSYNC_PULSE;
    cfg.timings.hsync_back_porch  = LCD_HSYNC_BACK;
    cfg.timings.hsync_front_porch = LCD_HSYNC_FRONT;
    cfg.timings.vsync_pulse_width = LCD_VSYNC_PULSE;
    cfg.timings.vsync_back_porch  = LCD_VSYNC_BACK;
    cfg.timings.vsync_front_porch = LCD_VSYNC_FRONT;
    cfg.timings.flags.hsync_idle_low = LCD_HSYNC_IDLE_LOW;
    cfg.timings.flags.vsync_idle_low = LCD_VSYNC_IDLE_LOW;
    cfg.timings.flags.de_idle_high   = LCD_DE_IDLE_HIGH;
    cfg.timings.flags.pclk_active_neg = LCD_PCLK_ACTIVE_NEG;
    cfg.timings.flags.pclk_idle_high  = LCD_PCLK_IDLE_HIGH;

    cfg.data_width = 16;
    cfg.bits_per_pixel = 16;
    cfg.num_fbs = LCD_NUM_FB;
    cfg.bounce_buffer_size_px = (size_t)BH_BOUNCE_LINES * LCD_H_RES;
    // psram_trans_align / sram_trans_align were folded into dma_burst_size
    // (same union slot) and deprecated in IDF 5.3.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
    cfg.dma_burst_size = 64;
#else
    cfg.psram_trans_align = 64;
    cfg.sram_trans_align = 4;
#endif
    cfg.hsync_gpio_num = LCD_PIN_HSYNC;
    cfg.vsync_gpio_num = LCD_PIN_VSYNC;
    cfg.de_gpio_num    = LCD_PIN_DE;
    cfg.pclk_gpio_num  = LCD_PIN_PCLK;
    cfg.disp_gpio_num  = LCD_PIN_DISP;

    // esp_lcd wants data_gpio_nums[i] = the GPIO carrying data bit i, and for
    // RGB565 bit 0 is B0 -- so BLUE first, then green, then red.  That matches
    // the framebuffer words bh_blit.cpp writes: (R<<11)|(G<<5)|B.
    //
    // Arduino_GFX uses a different, byte-swapped order here (g3,g4,g5,r0..r4,
    // b0..b4,g0,g1,g2) because its framebuffer holds byte-swapped RGB565.  If
    // the colour gate shows a byte-swap pattern rather than a clean R/B swap,
    // that ordering is the thing to try.
    const int pins[16] = {
        LCD_PIN_B0, LCD_PIN_B1, LCD_PIN_B2, LCD_PIN_B3, LCD_PIN_B4,
        LCD_PIN_G0, LCD_PIN_G1, LCD_PIN_G2, LCD_PIN_G3, LCD_PIN_G4, LCD_PIN_G5,
        LCD_PIN_R0, LCD_PIN_R1, LCD_PIN_R2, LCD_PIN_R3, LCD_PIN_R4,
    };
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = pins[i];

    cfg.flags.fb_in_psram = 1;

    bool bounced = cfg.bounce_buffer_size_px != 0;
    if (esp_lcd_new_rgb_panel(&cfg, &s_panel) != ESP_OK) {
        if (bounced) {
            // Bounce mode needs contiguous internal SRAM and is not supported
            // in every configuration; falling back is better than not booting.
            Serial.println("bh_display: bounce buffers unavailable, "
                           "falling back to direct PSRAM scan-out");
            cfg.bounce_buffer_size_px = 0;
            bounced = false;
            s_panel = nullptr;
        }
        if (!bounced && esp_lcd_new_rgb_panel(&cfg, &s_panel) != ESP_OK) {
            Serial.println("bh_display: esp_lcd_new_rgb_panel failed");
            return false;
        }
    }

    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    cbs.on_vsync = on_vsync;
    esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, nullptr);

    if (esp_lcd_panel_reset(s_panel) != ESP_OK) return false;
    if (esp_lcd_panel_init(s_panel) != ESP_OK) return false;

#if LCD_NUM_FB >= 2
    if (esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, (void **)&s_fb[0],
                                           (void **)&s_fb[1]) != ESP_OK)
        return false;
#else
    if (esp_lcd_rgb_panel_get_frame_buffer(s_panel, 1, (void **)&s_fb[0]) != ESP_OK)
        return false;
#endif

    // PSRAM comes up holding whatever was in it, and the panel scans it out
    // immediately and forever -- so without this the screen shows noise from
    // the moment it lights until something draws, which reads exactly like a
    // broken bring-up.
    for (int i = 0; i < LCD_NUM_FB; i++) {
        if (s_fb[i]) memset(s_fb[i], 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    }

    Serial.printf("bh_display: %dx%d @ %d Hz pclk (%.1f Hz refresh), "
                  "%d fb in PSRAM, bounce %d lines\n",
                  LCD_H_RES, LCD_V_RES, LCD_PCLK_HZ, 1e6f / BH_REFRESH_US,
                  LCD_NUM_FB, bounced ? BH_BOUNCE_LINES : 0);
    return true;
}

uint16_t *bh_display_back_buffer(void)
{
#if LCD_NUM_FB >= 2
    return s_fb[s_back];
#else
    return s_fb[0];
#endif
}

void bh_display_swap(void)
{
#if LCD_NUM_FB >= 2
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, s_fb[s_back]);
    s_back ^= 1;
#else
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, s_fb[0]);
#endif
}

uint32_t bh_display_vsync_count(void) { return s_vsync; }

void bh_i2c_scan(void)
{
    // Begin the bus here rather than assuming the caller did: the scan is most
    // useful BEFORE the display comes up (it diagnoses a dead expander, which
    // is why the display would fail), and Wire.begin() is idempotent.
    Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_FREQ_HZ);
    Serial.print("bh_i2c: ");
    int found = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) {
            const char *who = "";
            switch (a) {
            case 0x20: who = "TCA9554";  break;
            case 0x34: who = "AXP2101";  break;
            case 0x5D: case 0x14: who = "GT911"; break;
            case 0x18: who = "ES8311";   break;
            case 0x40: case 0x41: who = "ES7210"; break;
            case 0x48: case 0x49: who = "ADS1115"; break;
            case 0x51: who = "PCF85063"; break;
            case 0x6B: who = "QMI8658";  break;
            default: break;
            }
            Serial.printf("0x%02X%s%s  ", a, *who ? ":" : "", who);
            found++;
        }
    }
    if (!found) Serial.print("(nothing answered!)");
    Serial.println();
}

void bh_display_restart(void)
{
    if (s_panel) esp_lcd_rgb_panel_restart(s_panel);
}

void bh_display_set_backlight(uint8_t level)
{
    // Deliberately a no-op on the 4B.  GPIO4's AP3032 driver is enabled by its
    // own pull and the panel lights on power-up; driving the pin at all has
    // been observed to leave the screen dark, and the vendor's own working
    // example never touches it.  The AXP2101 needs no rail sequencing here
    // either.  See the note in board_config.h.
    //
    // The screensaver fade therefore runs entirely on the software gain over
    // the LUT, which is the better-looking half of the plan's two mechanisms
    // anyway: the hole materialises out of black rather than the panel dimming.
#if BL_ALLOW_DRIVE
    static bool inited = false;
    if (!inited) { pinMode(BL_PIN, OUTPUT); inited = true; }
    digitalWrite(BL_PIN, level ? HIGH : LOW);
#else
    (void)level;
#endif
}

void bh_display_test_pattern(void)
{
    const uint16_t colours[] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000 };
    const char *names[] = { "RED", "GREEN", "BLUE", "WHITE", "BLACK" };
    for (unsigned c = 0; c < sizeof(colours) / sizeof(colours[0]); c++) {
        uint16_t *fb = bh_display_back_buffer();
        for (size_t i = 0; i < (size_t)LCD_H_RES * LCD_V_RES; i++) fb[i] = colours[c];
        bh_display_swap();
        Serial.printf("bh_display: %s -- look for roll, shimmer, horizontal "
                      "offset, or a wrong colour\n", names[c]);
        delay(2000);
    }
}
