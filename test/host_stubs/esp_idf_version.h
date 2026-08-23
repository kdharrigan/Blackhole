#pragma once
// Stub: pretend to be IDF 5.4 so test/syntax_check.py type-checks the same
// branch the device actually compiles.
#define ESP_IDF_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5, 4, 0)
