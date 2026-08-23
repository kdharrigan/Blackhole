#pragma once
#include <stddef.h>
class Preferences {
public:
    bool begin(const char *, bool = false);
    void end();
    size_t getBytes(const char *, void *, size_t);
    size_t putBytes(const char *, const void *, size_t);
};
