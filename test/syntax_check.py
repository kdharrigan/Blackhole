#!/usr/bin/env python3
"""
syntax_check.py -- type-check the Arduino-dependent firmware sources.

Not a substitute for building with the real toolchain: the stubs in
test/host_stubs are only shaped enough to catch typos, wrong signatures and
missing declarations.  But it catches those with no board attached, and it runs
anywhere a host C++ compiler does.

    python3 test/syntax_check.py       (or: py test\\syntax_check.py)
"""

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import hostcc  # noqa: E402

SOURCES = [
    'src/bh_display.cpp',
    'src/bh_touch.cpp',
    'src/bh_sensor_ring.cpp',
    'src/bh_audio.cpp',
    'src/bh_star.cpp',
    'src/bh_hud.cpp',
    'src/screensaver.cpp',
    'src/main.cpp',
    'test/bench/bench_main.cpp',
]


def main():
    cc = hostcc.find()
    if cc is None:
        print("SKIP -- no host C++ compiler")
        print()
        print(hostcc.help_text())
        return 77

    failed = 0
    for rel in SOURCES:
        sys.stdout.write("  %-34s" % rel)
        sys.stdout.flush()
        r = subprocess.run([
            cc, '-fsyntax-only', '-std=gnu++17', '-Wall', '-Wextra',
            '-DARDUINO=200', '-DBOARD_CONFIG_VERIFIED=1', '-DBH_BRINGUP=0',
            '-I', os.path.join(ROOT, 'src'),
            '-I', os.path.join(ROOT, 'test', 'host_stubs'),
            os.path.join(ROOT, rel),
        ])
        if r.returncode:
            print("FAIL")
            failed += 1
        else:
            print("OK")

    print("syntax check passed" if not failed else f"{failed} file(s) failed")
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
