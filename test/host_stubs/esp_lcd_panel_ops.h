#pragma once
#include <stdint.h>
#define ESP_OK 0
typedef struct esp_lcd_panel_t *esp_lcd_panel_handle_t;
int esp_lcd_panel_reset(esp_lcd_panel_handle_t);
int esp_lcd_panel_init(esp_lcd_panel_handle_t);
int esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t, int, int, int, int, const void *);
