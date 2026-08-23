#pragma once
#include <stdint.h>
#include <stddef.h>
struct WireT {
    void begin(int, int, uint32_t);
    void beginTransmission(uint8_t);
    size_t write(uint8_t);
    int endTransmission();
    int endTransmission(bool);
    int requestFrom(int, int);
    int read();
};
extern WireT Wire;
