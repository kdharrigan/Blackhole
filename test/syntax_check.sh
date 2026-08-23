#!/bin/sh
# Type-check the Arduino-dependent firmware sources on a workstation.
#
# Not a substitute for building with the real toolchain -- the stubs in
# test/host_stubs are only shaped enough to catch typos, wrong signatures and
# missing declarations -- but it catches those without a board attached.
set -e
cd "$(dirname "$0")/.."
for f in src/bh_display.cpp src/bh_touch.cpp src/bh_sensor_ring.cpp \
         src/bh_hud.cpp src/screensaver.cpp src/main.cpp \
         test/bench/bench_main.cpp; do
    printf '  %-34s' "$f"
    g++ -fsyntax-only -std=gnu++17 -Wall -Wextra -DARDUINO=200 \
        -DBOARD_CONFIG_VERIFIED=1 -DBH_BRINGUP=0 \
        -Isrc -Itest/host_stubs "$f" && echo OK
done
echo "syntax check passed"
