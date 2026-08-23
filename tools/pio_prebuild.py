"""
PlatformIO pre-build hook: keep src/bh_assets_data.cpp in step with assets/*.bin.

Without this it is entirely possible to re-bake the LUTs, flash, and spend an
afternoon debugging a renderer that is still running last week's tables.
(bh_render_init() also checks the sizes at boot, but a same-size change would
slip past that -- this closes it properly.)
"""
import os
import subprocess
import sys

Import("env")  # noqa: F821  (injected by PlatformIO)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS = os.path.join(ROOT, 'assets')
GEN = os.path.join(ROOT, 'src', 'bh_assets_data.cpp')
BINS = ['bh_ray.bin', 'bh_sky.bin', 'bh_turb.bin',
        'bh_ramp.bin', 'bh_traj.bin', 'bh_screen.bin']


def newest(paths):
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)),
               default=0.0)


missing = [b for b in BINS if not os.path.exists(os.path.join(ASSETS, b))]
if missing:
    print("ERROR: missing baked assets: %s" % ', '.join(missing))
    print("       run: python3 tools/generate_lut.py")
    env.Exit(1)  # noqa: F821

src_time = newest([os.path.join(ASSETS, b) for b in BINS])
if not os.path.exists(GEN) or os.path.getmtime(GEN) < src_time:
    print("bh: regenerating src/bh_assets_data.cpp from assets/*.bin")
    r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'bin2header.py')])
    if r.returncode != 0:
        env.Exit(1)  # noqa: F821
else:
    print("bh: src/bh_assets_data.cpp is up to date")
