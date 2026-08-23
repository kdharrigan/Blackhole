// Minimal Arduino/ESP-IDF stubs -- ONLY for `make syntax` (see test/syntax_check.sh).
// They exist so the Arduino-dependent sources can be type-checked on a
// workstation; they are never compiled into firmware.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define DEG_TO_RAD 0.017453292519943295
#define OUTPUT 1
#define INPUT 0
#define LOW 0
#define HIGH 1
#define IRAM_ATTR
typedef uint8_t byte;
struct SerialT {
    void begin(unsigned long);
    void println();
    void println(const char *);
    void print(const char *);
    int printf(const char *, ...);
};
extern SerialT Serial;
unsigned long millis();
unsigned long micros();
void delay(unsigned long);
void delayMicroseconds(unsigned long);
void pinMode(int, int);
void digitalWrite(int, int);
int digitalRead(int);
unsigned long getCpuFrequencyMhz();
struct EspClass { size_t getPsramSize(); size_t getFlashChipSize(); };
extern EspClass ESP;
