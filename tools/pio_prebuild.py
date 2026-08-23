"""
PlatformIO pre-build hook: keep src/bh_assets_data.cpp in step with assets/*.bin.

Without this it is entirely possible to re-bake the LUTs, flash, and spend an
afternoon debugging a renderer that is still running last week's tables.
(bh_render_init() also checks the sizes at boot, but a same-size change would
slip past that -- this closes it properly.)

NOTE: PlatformIO runs extra_scripts through SCons' exec(), so `__file__` is NOT
defined in this file's namespace.  Paths must come from the injected `env`.
"""
import os
import subprocess
import sys

Import("env")  # noqa: F821  (injected by PlatformIO/SCons)

ROOT = env.subst("$PROJECT_DIR")  # noqa: F821
ASSETS = os.path.join(ROOT, 'assets')
GEN = os.path.join(ROOT, 'src', 'bh_assets_data.cpp')
BIN2HEADER = os.path.join(ROOT, 'tools', 'bin2header.py')
BINS = ['bh_ray.bin', 'bh_sky.bin', 'bh_turb.bin',
        'bh_ramp.bin', 'bh_traj.bin', 'bh_screen.bin']


def newest(paths):
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)),
               default=0.0)


missing = [b for b in BINS if not os.path.exists(os.path.join(ASSETS, b))]
if missing:
    print("ERROR: missing baked assets: %s" % ', '.join(missing))
    print("       run: %s tools/generate_lut.py" % os.path.basename(sys.executable))
    env.Exit(1)  # noqa: F821

src_time = newest([os.path.join(ASSETS, b) for b in BINS])
if not os.path.exists(GEN) or os.path.getmtime(GEN) < src_time:
    print("bh: regenerating src/bh_assets_data.cpp from assets/*.bin")
    # sys.executable is PlatformIO's own venv interpreter; bin2header.py is
    # pure stdlib, so it does not matter which Python runs it.
    r = subprocess.run([sys.executable, BIN2HEADER])
    if r.returncode != 0:
        print("ERROR: bin2header.py failed")
        env.Exit(1)  # noqa: F821
else:
    print("bh: src/bh_assets_data.cpp is up to date")
