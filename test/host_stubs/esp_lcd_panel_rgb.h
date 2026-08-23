#pragma once
#include <stdint.h>
#include "esp_lcd_panel_ops.h"
#define LCD_CLK_SRC_DEFAULT 0
typedef struct { int dummy; } esp_lcd_rgb_panel_event_data_t;
typedef bool (*rgb_cb_t)(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *);
typedef struct { rgb_cb_t on_vsync; } esp_lcd_rgb_panel_event_callbacks_t;
typedef struct {
    int clk_src;
    struct {
        uint32_t pclk_hz; uint32_t h_res, v_res;
        uint32_t hsync_pulse_width, hsync_back_porch, hsync_front_porch;
        uint32_t vsync_pulse_width, vsync_back_porch, vsync_front_porch;
        struct { uint32_t hsync_idle_low:1, vsync_idle_low:1, de_idle_high:1,
                 pclk_active_neg:1, pclk_idle_high:1; } flags;
    } timings;
    size_t data_width, bits_per_pixel, num_fbs, bounce_buffer_size_px;
    union { size_t dma_burst_size; size_t psram_trans_align; };
    size_t sram_trans_align;
    int hsync_gpio_num, vsync_gpio_num, de_gpio_num, pclk_gpio_num, disp_gpio_num;
    int data_gpio_nums[16];
    struct { uint32_t fb_in_psram:1; } flags;
} esp_lcd_rgb_panel_config_t;
int esp_lcd_new_rgb_panel(const esp_lcd_rgb_panel_config_t *, esp_lcd_panel_handle_t *);
int esp_lcd_rgb_panel_register_event_callbacks(esp_lcd_panel_handle_t,
        const esp_lcd_rgb_panel_event_callbacks_t *, void *);
int esp_lcd_rgb_panel_get_frame_buffer(esp_lcd_panel_handle_t, uint32_t, void **, ...);
int esp_lcd_rgb_panel_restart(esp_lcd_panel_handle_t);
