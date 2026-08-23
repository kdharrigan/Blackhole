// ---------------------------------------------------------------------------
// bh_touch.cpp -- GT911 presence detection.
//
// Only "is a finger down" is needed: the screensaver consumes the dismissing
// touch and the application owns everything after that.
// ---------------------------------------------------------------------------

#include "bh_touch.h"
#include "board_config.h"

#include <Arduino.h>
#include <Wire.h>

static uint8_t s_addr = 0;

#define GT911_REG_STATUS 0x814E

static bool read_reg(uint16_t reg, uint8_t *buf, size_t n)
{
    Wire.beginTransmission(s_addr);
    Wire.write((uint8_t)(reg >> 8));
    Wire.write((uint8_t)(reg & 0xFF));
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)s_addr, (int)n) != (int)n) return false;
    for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}

static bool write_reg8(uint16_t reg, uint8_t v)
{
    Wire.beginTransmission(s_addr);
    Wire.write((uint8_t)(reg >> 8));
    Wire.write((uint8_t)(reg & 0xFF));
    Wire.write(v);
    return Wire.endTransmission() == 0;
}

bool bh_touch_init(void)
{
    if (GT911_PIN_RST >= 0) {
        pinMode(GT911_PIN_RST, OUTPUT);
        digitalWrite(GT911_PIN_RST, LOW);
        delay(10);
        digitalWrite(GT911_PIN_RST, HIGH);
        delay(60);
    }
    if (GT911_PIN_INT >= 0) pinMode(GT911_PIN_INT, INPUT);

    const uint8_t candidates[2] = { GT911_ADDR_PRIMARY, GT911_ADDR_SECONDARY };
    for (int i = 0; i < 2; i++) {
        Wire.beginTransmission(candidates[i]);
        if (Wire.endTransmission() == 0) {
            s_addr = candidates[i];
            Serial.printf("bh_touch: GT911 at 0x%02X\n", s_addr);
            return true;
        }
    }
    Serial.println("bh_touch: no GT911 found at 0x5D or 0x14");
    return false;
}

uint8_t bh_touch_address(void) { return s_addr; }

bool bh_touch_pressed(void)
{
    if (!s_addr) return false;
    uint8_t st = 0;
    if (!read_reg(GT911_REG_STATUS, &st, 1)) return false;
    if (!(st & 0x80)) return false;           // no new data
    const bool down = (st & 0x0F) != 0;
    write_reg8(GT911_REG_STATUS, 0);          // clear the ready flag
    return down;
}

void bh_touch_flush(void)
{
    if (!s_addr) return;
    write_reg8(GT911_REG_STATUS, 0);
}
