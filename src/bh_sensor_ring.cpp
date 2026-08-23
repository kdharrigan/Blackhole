// ---------------------------------------------------------------------------
// bh_sensor_ring.cpp -- 20-zone photoresistor ring (PLAN_2 sec.6)
//
// 20 CdS cells at 18 deg pitch, zone 0 at the top, clockwise.  The overlap
// between neighbours is the mechanism, not a defect: a lamp lights 3-5 adjacent
// cells with graded intensity and the circular-statistics centroid recovers the
// direction to well under a degree despite the coarse pitch.
//
// Three things here are load-bearing and must not be simplified away:
//
//  1. The processing is in the LOG domain.  Illumination is multiplicative, so
//     subtracting the common mode is exact in log space and degrades with
//     brightness in linear space.
//  2. Events trigger on the DERIVATIVE against a slow baseline, never on level.
//     Trigger on level and a lamp left on means an infinite stream.
//  3. Per-lobe refractory.  Without it a torch swept across the bezel fires
//     hundreds of events.
//
// Points 2 and 3, plus the k_i self-glow subtraction, are also the three
// independent defences against the self-feed loop: the panel lighting its own
// sensors is positive feedback with real gain.
// ---------------------------------------------------------------------------

#include "bh_sensor_ring.h"
#include "board_config.h"
#include "bh_display.h"

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <math.h>
#include <string.h>

#define TWO_PI_F 6.28318530718f

static bh_ring_state_t s_st;
static bh_zone_reader_t s_reader = nullptr;

static float s_offset[RING_ZONES];   // uniform-illumination calibration
static float s_kself[RING_ZONES];    // panel self-glow coupling, per zone
static float s_baseline[RING_ZONES]; // slow baseline for the derivative trigger
static bool  s_baseline_primed = false;
static uint32_t s_last_event_ms[RING_ZONES];

static float s_mv[RING_ZONES];
static int   s_channel = 0;
static uint32_t s_last_sweep_ms = 0;

// Synthetic source state
static bool  s_synthetic = false;
static float s_syn_deg = 0.0f, s_syn_width = 22.0f, s_syn_amp = 0.0f;

// Room-light model
static bool  s_room = false;
static float s_room_lux = 0.0f, s_room_tilt = 0.0f, s_room_frac = 0.0f;
static float s_room_flicker = 0.0f;
static uint32_t s_now_ms = 0;

// Deterministic per-cell sensitivity spread.  A bag of GL5528s runs about 2:1
// unit to unit, which is exactly why the uniform-illumination calibration of
// sec.6 is mandatory: without it this spread IS a phantom light source.
static float cell_gain(int i)
{
    const uint32_t h = (uint32_t)(i * 2654435761u) ^ 0x9E3779B9u;
    return 0.70f + 1.30f * (float)((h >> 8) & 0xFFFF) / 65535.0f;
}

static inline float zone_angle(int i) { return TWO_PI_F * (float)i / RING_ZONES; }

// ---------------------------------------------------------------------------
// Hardware reader: CD74HC4067 mux -> ADS1115
// ---------------------------------------------------------------------------

// Three CD74HC4051 8:1 muxes share S0..S2 and each feed one ADS1115
// single-ended input.  This is not the 16:1 mux the plan assumed: that needed
// six spare TCA9554 bits and only ONE is free (EXIO4).  Three shared select
// lines -- IO19, IO20 and EXIO4 -- are all this board has, so the fan-out moves
// from the select lines to the ADC inputs.  See board_config.h.

static void mux_select(int sel)
{
    digitalWrite(RING_SEL0_GPIO, (sel >> 0) & 1);
    digitalWrite(RING_SEL1_GPIO, (sel >> 1) & 1);
    bh_tca_set(RING_SEL2_TCA, ((sel >> 2) & 1) != 0);
}

static bool ads_read_mv(uint8_t chan, float *mv)
{
    // Single-shot, single-ended AINchan, +-4.096 V PGA, 128 SPS.
    // The +-4.096 range matters: a dark cell pulls the divider node to ~3.1 V
    // and +-2.048 would clip it flat.
    const uint16_t mux = (uint16_t)(0x4000 + ((chan & 3) << 12));   // 100..111
    const uint16_t cfg = (uint16_t)(0x8000 | mux | 0x0200 | 0x0100 | 0x0080 | 0x0003);
    Wire.beginTransmission(ADS1115_ADDR);
    Wire.write(0x01);
    Wire.write((uint8_t)(cfg >> 8));
    Wire.write((uint8_t)(cfg & 0xFF));
    if (Wire.endTransmission() != 0) return false;

    delay(9);   // 128 SPS -> 7.8 ms conversion

    Wire.beginTransmission(ADS1115_ADDR);
    Wire.write(0x00);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom((int)ADS1115_ADDR, 2) != 2) return false;
    const int16_t raw = (int16_t)((Wire.read() << 8) | Wire.read());
    *mv = (float)raw * 4096.0f / 32768.0f;
    return true;
}

static bool hw_read_zone(float *mv_out, int zone)
{
    mux_select(zone & 7);            // which of the eight mux inputs
    delayMicroseconds(200);          // settle into the 100 nF reservoir
    return ads_read_mv((uint8_t)(zone >> 3), mv_out);   // which mux / ADC input
}

// ---------------------------------------------------------------------------

static inline float lux_to_mv(float lux)
{
    // GL5528: roughly 1 MOhm dark, ~0.91 V/decade over the 1-300 lx range that
    // matters.  R1 on top bounds the source impedance; bright means LOW volts.
    const float r_ldr = 30000.0f / powf(fmaxf(lux, 0.02f), 0.7f);
    return RING_VBIAS_MV * r_ldr / (RING_R1_OHMS + r_ldr);
}

static bool room_read(float *mv_out, int ch)
{
    const float th = zone_angle(ch);
    // Uniform overhead plus a weak directional tilt.  A panel lying flat under
    // a ceiling light sees nearly the same illuminance in every zone -- so this
    // produces a large AMBIENT signal and almost no direction, which is the
    // honest answer and is what the display should show.
    // Directional term.  cos^2 rather than cos gives a source that is clearly
    // FROM one side rather than a gentle gradient across the whole ring.
    float c = cosf(th - s_room_tilt);
    if (c < 0.0f) c = 0.0f;
    float lux = s_room_lux * (1.0f + s_room_frac * c * c);

    // Slow modulation.  A steady light stops feeding by design -- the trigger
    // is on the derivative against a ~2 min baseline -- so a genuinely constant
    // source would throw one stream and then nothing forever.  Real rooms are
    // not constant: people move, fixtures flicker, daylight shifts.  This makes
    // the simulation behave like one, and keeps streams recurring.
    if (s_room_flicker > 0.0f) {
        const float t = (float)s_now_ms * 0.001f;
        const float m = sinf(t * 0.75f) * 0.6f + sinf(t * 0.23f) * 0.4f;
        lux *= (1.0f + s_room_flicker * m);
    }
    lux *= cell_gain(ch);
    *mv_out = lux_to_mv(lux);
    return true;
}

static bool synthetic_read(float *mv_out, int ch)
{
    // Model the divider directly so the whole processing chain -- including the
    // log conversion and the offsets -- runs exactly as it will with hardware.
    const float d = atan2f(sinf(zone_angle(ch) - s_syn_deg * (float)DEG_TO_RAD),
                           cosf(zone_angle(ch) - s_syn_deg * (float)DEG_TO_RAD));
    const float sig = s_syn_width * (float)DEG_TO_RAD;
    const float lux = 1.0f + s_syn_amp * 300.0f * expf(-0.5f * (d / sig) * (d / sig));
    // GL5528: roughly 1 MOhm dark, ~0.91 V/decade over the 1-300 lx range
    *mv_out = lux_to_mv(lux);
    return true;
}

// ---------------------------------------------------------------------------

void bh_ring_init(bh_zone_reader_t reader)
{
    memset(&s_st, 0, sizeof s_st);
    for (int i = 0; i < RING_ZONES; i++) {
        s_offset[i] = 0.0f;
        s_kself[i] = 0.0f;
        s_baseline[i] = 0.0f;
        s_last_event_ms[i] = 0;
        s_mv[i] = RING_VBIAS_MV * 0.5f;
    }
    s_reader = reader;
    s_baseline_primed = false;

    pinMode(RING_SEL0_GPIO, OUTPUT);
    pinMode(RING_SEL1_GPIO, OUTPUT);
    bh_ring_load_calibration();
}

void bh_ring_use_room_light(float lux, float tilt_deg, float tilt_frac,
                            float flicker)
{
    s_room = true;
    s_synthetic = true;
    s_room_lux = lux;
    s_room_tilt = tilt_deg * (float)DEG_TO_RAD;
    s_room_frac = tilt_frac;
    s_room_flicker = flicker;
}

void bh_ring_use_synthetic(float lamp_deg, float width_deg, float amplitude)
{
    s_room = false;
    s_synthetic = true;
    s_syn_deg = lamp_deg;
    s_syn_width = width_deg;
    s_syn_amp = amplitude;
}

// ---------------------------------------------------------------------------
// Reconstruction
// ---------------------------------------------------------------------------

static void reconstruct(uint32_t now_ms, float frame_mean_luminance)
{
    float x[RING_ZONES];
    float mean = 0.0f;

    for (int i = 0; i < RING_ZONES; i++) {
        // R_i = R1 * V_i / (VBIAS - V_i)
        float v = s_mv[i];
        if (v < 1.0f) v = 1.0f;
        if (v > RING_VBIAS_MV - 1.0f) v = RING_VBIAS_MV - 1.0f;
        const float r = RING_R1_OHMS * v / (RING_VBIAS_MV - v);
        // log domain, minus the uniform-illumination offset (GL5528 unit spread
        // is 2:1 -- without this calibration zone detection is meaningless) and
        // minus the modelled panel self-glow.
        x[i] = log2f(r) - s_offset[i] - s_kself[i] * frame_mean_luminance;
        mean += x[i];
    }
    mean /= RING_ZONES;
    s_st.ambient = mean;

    // The ambient channel drives the accretion rate (PLAN_2 sec.6).  Brighter
    // room = lower cell resistance = lower log2(R), so the mapping is inverted.
    // Floored well above zero: a dark room should bank the fire, not put it out.
    float a = (BH_AMB_DARK_LOG2 - mean) / (BH_AMB_DARK_LOG2 - BH_AMB_BRIGHT_LOG2);
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    s_st.accretion = a;

    // Bright means LOW resistance, so a lit zone is a NEGATIVE deviation; flip
    // the sign so "more light" is a larger weight.
    for (int i = 0; i < RING_ZONES; i++) s_st.zone[i] = mean - x[i];

    // Slow baseline for the derivative trigger.
    const float dt = (float)RING_SWEEP_MS;
    const float alpha = dt / (RING_BASELINE_TAU_MS + dt);
    if (!s_baseline_primed) {
        for (int i = 0; i < RING_ZONES; i++) s_baseline[i] = s_st.zone[i];
        s_baseline_primed = true;
    } else {
        for (int i = 0; i < RING_ZONES; i++)
            s_baseline[i] += alpha * (s_st.zone[i] - s_baseline[i]);
    }

    // Excess above the baseline is what feeds the hole.  A lamp left on decays
    // into the baseline within a couple of minutes and stops feeding.
    float w[RING_ZONES];
    float total = 0.0f;
    for (int i = 0; i < RING_ZONES; i++) {
        w[i] = s_st.zone[i] - s_baseline[i] - RING_TRIGGER_DELTA;
        if (w[i] < 0.0f) w[i] = 0.0f;
        total += w[i];
    }
    s_st.flux = total;
    s_st.n_lobes = 0;
    if (total <= 1e-6f) {
        s_st.valid = true;
        return;
    }

    // Peak-find with the asymmetric comparison that collapses plateaus, so a
    // lamp centred exactly between two zones is one source and not two.
    int peaks[RING_ZONES];
    int n_peaks = 0;
    for (int i = 0; i < RING_ZONES; i++) {
        const int prev = (i + RING_ZONES - 1) % RING_ZONES;
        const int next = (i + 1) % RING_ZONES;
        if (w[i] > 0.0f && w[i] > w[prev] && w[i] >= w[next]) peaks[n_peaks++] = i;
    }
    if (!n_peaks) { peaks[0] = 0; n_peaks = 1;
        for (int i = 1; i < RING_ZONES; i++) if (w[i] > w[peaks[0]]) peaks[0] = i; }

    // Strongest first, then merge anything closer than 1.5 pitches -- those are
    // one unresolved source, and reporting them as one wide stream is honest.
    for (int a = 0; a < n_peaks; a++)
        for (int b = a + 1; b < n_peaks; b++)
            if (w[peaks[b]] > w[peaks[a]]) { int t = peaks[a]; peaks[a] = peaks[b]; peaks[b] = t; }

    int kept[RING_MAX_LOBES];
    int n_kept = 0;
    for (int a = 0; a < n_peaks && n_kept < RING_MAX_LOBES; a++) {
        bool ok = true;
        for (int b = 0; b < n_kept; b++) {
            int d = peaks[a] - kept[b];
            while (d > RING_ZONES / 2) d -= RING_ZONES;
            while (d < -RING_ZONES / 2) d += RING_ZONES;
            if (abs(d) <= 1) { ok = false; break; }
        }
        if (ok) kept[n_kept++] = peaks[a];
    }

    for (int k = 0; k < n_kept; k++) {
        float sx = 0.0f, sy = 0.0f, sw = 0.0f;
        for (int i = 0; i < RING_ZONES; i++) {
            if (w[i] <= 0.0f) continue;
            // assign this zone to its nearest kept peak
            int best = 0, bestd = RING_ZONES;
            for (int b = 0; b < n_kept; b++) {
                int d = i - kept[b];
                while (d > RING_ZONES / 2) d -= RING_ZONES;
                while (d < -RING_ZONES / 2) d += RING_ZONES;
                if (abs(d) < bestd) { bestd = abs(d); best = b; }
            }
            if (best != k) continue;
            const float a = zone_angle(i);
            sx += w[i] * cosf(a);
            sy += w[i] * sinf(a);
            sw += w[i];
        }
        if (sw <= 1e-6f) continue;

        const uint32_t last = s_last_event_ms[kept[k]];
        if (last && (now_ms - last) < RING_REFRACTORY_MS) continue;
        s_last_event_ms[kept[k]] = now_ms;

        bh_lobe_t *l = &s_st.lobe[s_st.n_lobes++];
        l->theta = atan2f(sy, sx);
        l->weight = fminf(sw / total, 1.0f);
        l->conc = sqrtf(sx * sx + sy * sy) / sw;
    }

    if (s_st.n_lobes) {
        s_st.centroid_deg = s_st.lobe[0].theta * 57.2957795f;
        s_st.conc = s_st.lobe[0].conc;
    }
    s_st.valid = true;
}

// ---------------------------------------------------------------------------

bool bh_ring_tick(uint32_t now_ms, float frame_mean_luminance)
{
    s_now_ms = now_ms;
    float mv;
    bool ok;
    if (s_room)           ok = room_read(&mv, s_channel);
    else if (s_synthetic) ok = synthetic_read(&mv, s_channel);
    else if (s_reader)    ok = s_reader(&mv, s_channel);
    else                  ok = hw_read_zone(&mv, s_channel);

    if (ok) s_mv[s_channel] = mv;
    s_channel++;
    if (s_channel < RING_ZONES) return false;

    s_channel = 0;
    s_last_sweep_ms = now_ms;
    reconstruct(now_ms, frame_mean_luminance);
    return true;
}

const bh_ring_state_t *bh_ring_state(void) { return &s_st; }

uint16_t bh_ring_accretion_q8(void)
{
    if (!s_st.valid) return 256;
    const int lo = BH_ACCRETION_MIN_Q8;
    return (uint16_t)(lo + (int)((256 - lo) * s_st.accretion));
}

// ---------------------------------------------------------------------------
// Calibration, persisted in NVS
// ---------------------------------------------------------------------------

static const char *NVS_NS = "bhring";

bool bh_ring_load_calibration(void)
{
    Preferences p;
    // Read-only open fails loudly on a namespace that has never been written.
    // That is the normal first-boot state, so create it once and move on.
    if (!p.begin(NVS_NS, true)) {
        if (p.begin(NVS_NS, false)) p.end();
        Serial.println("bh_ring: no stored calibration yet (expected on first boot)");
        memset(s_offset, 0, sizeof s_offset);
        memset(s_kself, 0, sizeof s_kself);
        return false;
    }
    const size_t n = RING_ZONES * sizeof(float);
    const bool a = p.getBytes("offset", s_offset, n) == n;
    const bool b = p.getBytes("kself", s_kself, n) == n;
    p.end();
    if (!a) memset(s_offset, 0, n);
    if (!b) memset(s_kself, 0, n);
    Serial.printf("bh_ring: calibration offset=%s kself=%s\n",
                  a ? "loaded" : "MISSING", b ? "loaded" : "MISSING");
    return a && b;
}

static bool save_calibration(void)
{
    Preferences p;
    if (!p.begin(NVS_NS, false)) return false;
    const size_t n = RING_ZONES * sizeof(float);
    p.putBytes("offset", s_offset, n);
    p.putBytes("kself", s_kself, n);
    p.end();
    return true;
}

bool bh_ring_calibrate_uniform(void)
{
    // Must be run with the assembled ring under a genuinely uniform source --
    // a white box or a diffuser, not a desk lamp.  A gradient during this step
    // bakes a phantom directional bias in for good.
    Serial.println("bh_ring: uniform calibration -- averaging 32 sweeps");
    float acc[RING_ZONES] = { 0 };
    for (int s = 0; s < 32; s++) {
        for (int i = 0; i < RING_ZONES; i++) {
            float mv;
            if (s_room) room_read(&mv, i);
            else if (s_synthetic) synthetic_read(&mv, i);
            else if (s_reader) s_reader(&mv, i);
            else if (!hw_read_zone(&mv, i)) return false;
            if (mv < 1.0f) mv = 1.0f;
            if (mv > RING_VBIAS_MV - 1.0f) mv = RING_VBIAS_MV - 1.0f;
            acc[i] += log2f(RING_R1_OHMS * mv / (RING_VBIAS_MV - mv));
        }
    }
    float mean = 0.0f;
    for (int i = 0; i < RING_ZONES; i++) { acc[i] /= 32.0f; mean += acc[i]; }
    mean /= RING_ZONES;
    for (int i = 0; i < RING_ZONES; i++) s_offset[i] = acc[i] - mean;

    Serial.print("bh_ring: offsets (log2 ohm)");
    for (int i = 0; i < RING_ZONES; i++) Serial.printf(" %.3f", s_offset[i]);
    Serial.println();
    s_baseline_primed = false;
    return save_calibration();
}

bool bh_ring_calibrate_selffeed(void)
{
    // Dark room.  Ramp the backlight rail and record dx/dL per channel; that
    // slope is the gain of the panel-lights-its-own-sensors feedback loop.
    Serial.println("bh_ring: self-feed calibration -- dark room required");
    float lo[RING_ZONES] = { 0 }, hi[RING_ZONES] = { 0 };

    for (int pass = 0; pass < 2; pass++) {
        const uint8_t level = pass ? 255 : 0;
        bh_display_set_backlight(level);
        delay(1500);                     // CdS cells are slow; let them settle
        for (int s = 0; s < 8; s++) {
            for (int i = 0; i < RING_ZONES; i++) {
                float mv;
                if (s_room) room_read(&mv, i);
            else if (s_synthetic) synthetic_read(&mv, i);
                else if (s_reader) s_reader(&mv, i);
                else if (!hw_read_zone(&mv, i)) return false;
                if (mv < 1.0f) mv = 1.0f;
                if (mv > RING_VBIAS_MV - 1.0f) mv = RING_VBIAS_MV - 1.0f;
                const float v = log2f(RING_R1_OHMS * mv / (RING_VBIAS_MV - mv));
                (pass ? hi : lo)[i] += v / 8.0f;
            }
        }
    }
    for (int i = 0; i < RING_ZONES; i++) s_kself[i] = hi[i] - lo[i];

    Serial.print("bh_ring: k_self");
    for (int i = 0; i < RING_ZONES; i++) Serial.printf(" %.3f", s_kself[i]);
    Serial.println();
    s_baseline_primed = false;
    return save_calibration();
}
