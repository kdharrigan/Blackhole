// ---------------------------------------------------------------------------
// bh_audio.cpp -- microphone -> acoustic layer
// ---------------------------------------------------------------------------

#include "bh_audio.h"
#include "bh_config.h"
#include "board_config.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <string.h>

#include <driver/i2s_std.h>

#define BLOCK_SAMPLES 256

static bh_audio_state_t s_st;
static i2s_chan_handle_t s_rx = nullptr;
static int16_t s_buf[BLOCK_SAMPLES];

static bool  s_synthetic = false;
static float s_syn_level = 0.0f;
static bool  s_syn_pulse = false;

static float s_prev_excess = 0.0f;
static uint32_t s_last_onset_ms = 0;
static uint32_t s_last_tick_ms = 0;

// Noise floor tracks slowly, and asymmetrically: it rises lazily and falls
// quickly, so a room that goes quiet re-arms in a couple of seconds while a
// sustained noise still decays into the floor and stops driving the display.
#define FLOOR_TAU_UP_MS    8000.0f
#define FLOOR_TAU_DOWN_MS  1500.0f
#define ONSET_REFRACTORY   250u
#define ONSET_DECAY_MS     900.0f
#define DB_FLOOR         -70.0f

// Sensitivity lives in bh_config.h so it can be tuned from build_flags.
#define ONSET_DB           BH_MIC_ONSET_DB
#define GATE_DB            BH_MIC_GATE_DB
#define EXCESS_FULL_DB     BH_MIC_FULL_DB

// ---------------------------------------------------------------------------

static bool codec_ack(uint8_t addr)
{
    Wire.beginTransmission(addr);
    return Wire.endTransmission() == 0;
}

static bool write_regs(uint8_t addr, const codec_reg_t *regs, size_t n)
{
    if (!codec_ack(addr)) return false;
    for (size_t i = 0; i < n; i++) {
        Wire.beginTransmission(addr);
        Wire.write(regs[i].reg);
        Wire.write(regs[i].val);
        if (Wire.endTransmission() != 0) return false;
        delayMicroseconds(200);
    }
    return true;
}

// Try the dedicated mic ADC first.  On this board the I2C scan answers at both
// 0x40 (ES7210, four microphone channels) and 0x18 (ES8311, the speaker codec),
// and it is the ES7210 the microphones are wired to -- talking only to the
// ES8311 gets a working I2C transaction and silence on I2S, which is the most
// misleading possible failure.
static const char *codec_init(void)
{
    if (write_regs(ES7210_ADDR, ES7210_MIC_INIT, ES7210_MIC_INIT_LEN))
        return "ES7210";
    if (write_regs(ES8311_ADDR, ES8311_ADC_INIT, ES8311_ADC_INIT_LEN))
        return "ES8311";
    return nullptr;
}

static bool i2s_start(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = BLOCK_SAMPLES;
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, nullptr, &s_rx) != ESP_OK) return false;

    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                      I2S_SLOT_MODE_MONO);
    sc.gpio_cfg.mclk = (gpio_num_t)I2S_PIN_MCLK;
    sc.gpio_cfg.bclk = (gpio_num_t)I2S_PIN_BCLK;
    sc.gpio_cfg.ws   = (gpio_num_t)I2S_PIN_LRCK;
    sc.gpio_cfg.dout = I2S_GPIO_UNUSED;
    sc.gpio_cfg.din  = (gpio_num_t)I2S_PIN_DIN;

    if (i2s_channel_init_std_mode(s_rx, &sc) != ESP_OK) return false;
    return i2s_channel_enable(s_rx) == ESP_OK;
}

bool bh_audio_init(void)
{
    memset(&s_st, 0, sizeof s_st);
    s_st.floor_db = DB_FLOOR;
    s_st.db = DB_FLOOR;

    if (s_synthetic) {
        s_st.active = true;
        Serial.println("bh_audio: synthetic source");
        return true;
    }

    const char *codec = codec_init();
    if (!codec) {
        // Not fatal: the black hole simply gets no sound.  Better than
        // rendering wavefronts driven by an uninitialised ADC.
        Serial.printf("bh_audio: no mic codec at 0x%02X or 0x%02X -- acoustic "
                      "layer will stay dark\n", ES7210_ADDR, ES8311_ADDR);
        return false;
    }
    if (!i2s_start()) {
        Serial.println("bh_audio: I2S init failed");
        return false;
    }
    s_st.active = true;
    Serial.printf("bh_audio: %s, I2S %d Hz mono on DIN=%d\n",
                  codec, AUDIO_SAMPLE_RATE, I2S_PIN_DIN);
    return true;
}

void bh_audio_use_synthetic(float level, bool pulse)
{
    s_synthetic = true;
    s_syn_level = level;
    s_syn_pulse = pulse;
}

// ---------------------------------------------------------------------------

void bh_audio_tick(uint32_t now_ms)
{
    if (!s_st.active) return;

    const uint32_t dt = s_last_tick_ms ? (now_ms - s_last_tick_ms) : 16u;
    s_last_tick_ms = now_ms;

    float rms;
    if (s_synthetic) {
        rms = s_syn_level;
        if (s_syn_pulse && ((now_ms / 3000u) & 1u) == 0u &&
            (now_ms % 3000u) < 120u) {
            rms = fminf(1.0f, s_syn_level + 0.7f);
        }
    } else {
        size_t got = 0;
        // Non-blocking drain: whatever DMA has ready, no more.
        if (i2s_channel_read(s_rx, s_buf, sizeof s_buf, &got, 0) != ESP_OK || got < 2)
            return;
        const size_t n = got / sizeof(int16_t);
        double acc = 0.0;
        for (size_t i = 0; i < n; i++) {
            const float v = (float)s_buf[i] / 32768.0f;
            acc += (double)v * v;
        }
        rms = (float)sqrt(acc / (double)n);
        int16_t pk = 0;
        for (size_t i = 0; i < n; i++) {
            const int16_t v = s_buf[i] < 0 ? (int16_t)-s_buf[i] : s_buf[i];
            if (v > pk) pk = v;
        }
        s_st.raw_peak = pk;
    }

    s_st.rms = rms;
    s_st.db = (rms > 1e-6f) ? 20.0f * log10f(rms) : DB_FLOOR;
    if (s_st.db < DB_FLOOR) s_st.db = DB_FLOOR;

    // Asymmetric noise-floor tracker.
    const float tau = (s_st.db > s_st.floor_db) ? FLOOR_TAU_UP_MS : FLOOR_TAU_DOWN_MS;
    const float alpha = (float)dt / (tau + (float)dt);
    s_st.floor_db += alpha * (s_st.db - s_st.floor_db);

    float excess = s_st.db - s_st.floor_db;
    if (excess < 0.0f) excess = 0.0f;
    s_st.excess_db = excess;

    // Onset on the RISE, never on the level: a fan or a conversation settles
    // into the floor and stops driving the display, but a clap still lands.
    s_st.onset = false;
    if (excess - s_prev_excess > ONSET_DB &&
        (now_ms - s_last_onset_ms) > ONSET_REFRACTORY) {
        s_st.onset = true;
        s_last_onset_ms = now_ms;
        s_st.onset_level = fminf(1.0f, (excess - GATE_DB) /
                                       (EXCESS_FULL_DB - GATE_DB));
        if (s_st.onset_level < 0.0f) s_st.onset_level = 0.0f;
    }
    s_prev_excess = excess;
}

const bh_audio_state_t *bh_audio_state(void) { return &s_st; }

bool bh_audio_is_synthetic(void) { return s_synthetic; }

// ---------------------------------------------------------------------------

static uint8_t read_reg(uint8_t addr, uint8_t reg, bool *ok)
{
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) { *ok = false; return 0; }
    if (Wire.requestFrom((int)addr, 1) != 1) { *ok = false; return 0; }
    *ok = true;
    return (uint8_t)Wire.read();
}

void bh_audio_probe(void)
{
    Serial.println("bh_audio probe ------------------------------------------");

    // 1. Did the register writes actually take?  write_regs() only checks that
    //    every byte was ACKed, and a part sitting in reset will ACK all day --
    //    which is why "ES7210 initialised" and "pk 0" can both be true.
    int differ = 0, unread = 0, checked = 0;
    for (size_t i = 0; i < ES7210_MIC_INIT_LEN; i++) {
        const uint8_t r = ES7210_MIC_INIT[i].reg;
        const uint8_t w = ES7210_MIC_INIT[i].val;
        if (r == 0x00) continue;          // reset/start strobe, not held state
        bool ok = false;
        const uint8_t got = read_reg(ES7210_ADDR, r, &ok);
        checked++;
        if (!ok) { unread++; continue; }
        if (got != w) {
            Serial.printf("  reg 0x%02X: wrote 0x%02X, reads back 0x%02X\n", r, w, got);
            differ++;
        }
    }
    Serial.printf("  ES7210 registers: %d of %d differ, %d unreadable\n",
                  differ, checked, unread);

    // 2. What is actually arriving on the I2S bus?
    long peak = 0, nonzero = 0, total = 0;
    if (s_st.active && !s_synthetic && s_rx) {
        for (int t = 0; t < 16; t++) {
            static int16_t buf[128];
            size_t got = 0;
            if (i2s_channel_read(s_rx, buf, sizeof buf, &got, 100) != ESP_OK) continue;
            const size_t n = got / sizeof(int16_t);
            total += (long)n;
            for (size_t i = 0; i < n; i++) {
                const long v = buf[i] < 0 ? -(long)buf[i] : (long)buf[i];
                if (v) nonzero++;
                if (v > peak) peak = v;
            }
        }
    }
    Serial.printf("  I2S: %ld samples, %ld non-zero, peak %ld\n",
                  total, nonzero, peak);
    Serial.printf("  pins: MCLK=%d BCLK=%d LRCK=%d DIN=%d at %d Hz\n",
                  I2S_PIN_MCLK, I2S_PIN_BCLK, I2S_PIN_LRCK, I2S_PIN_DIN,
                  AUDIO_SAMPLE_RATE);

    // 3. Say what the two outcomes mean, so the log is the diagnosis.
    if (differ > 0)
        Serial.println("  -> the init table is not taking. Wrong register map for "
                       "this part,\n     or it is being held in reset.");
    else if (total == 0)
        Serial.println("  -> no I2S data at all. The channel is not running.");
    else if (nonzero == 0)
        Serial.println("  -> registers hold, I2S clocks, every sample is zero. The "
                       "codec is\n     configured but not converting: suspect MCLK "
                       "(pin or absent), the\n     slot format (an ES7210 is a "
                       "4-channel part and may need TDM rather\n     than 2-slot "
                       "Philips), or the analog front end still powered down.");
    else
        Serial.println("  -> the microphone is delivering samples.");
    Serial.println("---------------------------------------------------------");
}

uint16_t bh_audio_gain(uint32_t now_ms)
{
    if (!s_st.active) return 0;

    // Sustained component, gated: room tone sits a few dB over the floor and
    // would otherwise keep the display permanently breathing.  Below the gate
    // the answer is exactly zero, not "a bit".
    float g = (s_st.excess_db - GATE_DB) / (EXCESS_FULL_DB - GATE_DB);
    if (g < 0.0f) g = 0.0f;
    if (g > 1.0f) g = 1.0f;

    // Transient component: a clap sends a bright packet inward that fades.
    if (s_last_onset_ms) {
        const float age = (float)(now_ms - s_last_onset_ms);
        const float imp = s_st.onset_level * expf(-age / ONSET_DECAY_MS);
        if (imp > g) g = imp;
    }

    int v = (int)lrintf(g * 256.0f);
    if (v < 0) v = 0;
    if (v > 256) v = 256;
    return (uint16_t)v;
}
