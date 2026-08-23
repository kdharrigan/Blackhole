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

#include <Arduino.h>
#include <Wire.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

#if __has_include(<XPowersLib.h>)
#include <XPowersLib.h>
#define BH_HAVE_XPOWERS 1
static XPowersAXP2101 s_pmic;
#endif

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
    s_vsync++;
    return false;
}

bool bh_display_init(void)
{
    Wire.begin(I2C_PIN_SDA, I2C_PIN_SCL, I2C_FREQ_HZ);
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
    // Bounce-buffer mode is a Phase-6 experiment (PLAN_2 sec.3); start without.
    cfg.bounce_buffer_size_px = 0;
    cfg.psram_trans_align = 64;
    cfg.sram_trans_align = 4;
    cfg.hsync_gpio_num = LCD_PIN_HSYNC;
    cfg.vsync_gpio_num = LCD_PIN_VSYNC;
    cfg.de_gpio_num    = LCD_PIN_DE;
    cfg.pclk_gpio_num  = LCD_PIN_PCLK;
    cfg.disp_gpio_num  = LCD_PIN_DISP;

    // NOTE the order: esp_lcd wants BLUE first for a 16-bit RGB565 bus.
    // Getting this backwards is exactly the "red shows as blue" failure the
    // sec.2 gate is there to catch.
    const int pins[16] = {
        LCD_PIN_B0, LCD_PIN_B1, LCD_PIN_B2, LCD_PIN_B3, LCD_PIN_B4,
        LCD_PIN_G0, LCD_PIN_G1, LCD_PIN_G2, LCD_PIN_G3, LCD_PIN_G4, LCD_PIN_G5,
        LCD_PIN_R0, LCD_PIN_R1, LCD_PIN_R2, LCD_PIN_R3, LCD_PIN_R4,
    };
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = pins[i];

    cfg.flags.fb_in_psram = 1;

    if (esp_lcd_new_rgb_panel(&cfg, &s_panel) != ESP_OK) {
        Serial.println("bh_display: esp_lcd_new_rgb_panel failed");
        return false;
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

    Serial.printf("bh_display: %dx%d @ %d Hz pclk, %d framebuffer(s) in PSRAM\n",
                  LCD_H_RES, LCD_V_RES, LCD_PCLK_HZ, LCD_NUM_FB);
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

void bh_display_restart(void)
{
    if (s_panel) esp_lcd_rgb_panel_restart(s_panel);
}

void bh_display_set_backlight(uint8_t level)
{
#if BL_USE_AXP2101 && defined(BH_HAVE_XPOWERS)
    static bool inited = false;
    if (!inited) {
        s_pmic.begin(Wire, AXP2101_ADDR, I2C_PIN_SDA, I2C_PIN_SCL);
        inited = true;
    }
    if (level == 0) {
        s_pmic.disableDLDO1();
        return;
    }
    const int mv = BL_AXP_RAIL_MV_MIN +
                   ((BL_AXP_RAIL_MV_MAX - BL_AXP_RAIL_MV_MIN) * level) / 255;
    s_pmic.setDLDO1Voltage(mv);
    s_pmic.enableDLDO1();
#else
    (void)level;   // no PMIC library present; backlight stays at its default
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
