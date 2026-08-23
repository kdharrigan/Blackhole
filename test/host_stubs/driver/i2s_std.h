#pragma once
// Minimal stub for test/syntax_check.py only.
#include <stdint.h>
#include <stddef.h>
#define ESP_OK 0
#define I2S_NUM_0 0
#define I2S_ROLE_MASTER 0
#define I2S_GPIO_UNUSED ((gpio_num_t)-1)
#define I2S_DATA_BIT_WIDTH_16BIT 16
#define I2S_SLOT_MODE_MONO 1
typedef int gpio_num_t;
typedef void *i2s_chan_handle_t;
typedef struct { int id, role; int dma_desc_num, dma_frame_num; bool auto_clear; } i2s_chan_config_t;
typedef struct {
    struct { int sample_rate_hz; } clk_cfg;
    struct { int data_bit_width, slot_mode; } slot_cfg;
    struct { gpio_num_t mclk, bclk, ws, dout, din; } gpio_cfg;
} i2s_std_config_t;
#define I2S_CHANNEL_DEFAULT_CONFIG(n, r) (i2s_chan_config_t{ (n), (r), 0, 0, false })
#define I2S_STD_CLK_DEFAULT_CONFIG(rate) { (rate) }
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits, mode) { (bits), (mode) }
int i2s_new_channel(const i2s_chan_config_t *, void *, i2s_chan_handle_t *);
int i2s_channel_init_std_mode(i2s_chan_handle_t, const i2s_std_config_t *);
int i2s_channel_enable(i2s_chan_handle_t);
int i2s_channel_read(i2s_chan_handle_t, void *, size_t, size_t *, uint32_t);
