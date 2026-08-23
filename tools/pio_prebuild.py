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
import re
import subprocess
import sys

Import("env")  # noqa: F821  (injected by PlatformIO/SCons)

ROOT = env.subst("$PROJECT_DIR")  # noqa: F821
ASSETS = os.path.join(ROOT, 'assets')
GEN = os.path.join(ROOT, 'src', 'bh_assets_data.cpp')
BIN2HEADER = os.path.join(ROOT, 'tools', 'bin2header.py')


def expected_symbols():
    """Read the authoritative blob list straight out of bin2header.py.

    Deriving it rather than duplicating it means a new asset cannot be added
    there and forgotten here -- which is exactly how you get a link error about
    an undefined symbol whose data is sitting on disk, or worse, a silently
    stale .cpp because a changed .bin was not in the list of sources.
    """
    try:
        src = open(BIN2HEADER).read()
    except OSError:
        return []
    body = src[src.index('BLOBS = ['):src.index(']', src.index('BLOBS = ['))]
    return re.findall(r"'([^']+\.bin)',\s*'([^']+)'", body)


# The fallback only matters if bin2header.py cannot be read at all, in which
# case the build is broken for a different reason anyway.
BINS = [b for b, _ in expected_symbols()] or [
    'bh_ray.bin', 'bh_sky.bin', 'bh_turb.bin',
    'bh_ramp.bin', 'bh_traj.bin', 'bh_screen.bin',
    'bh_snd.bin', 'bh_snd_front.bin', 'bh_snd_ramp.bin', 'bh_star.bin']


def check_click_version():
    """esptool 5.x calls click's ParamType.get_metavar() the pre-8.2 way.

    click 8.2 added a required `ctx` argument, so with click >= 8.2 the build
    compiles absolutely everything and then dies generating bootloader.bin with

        TypeError: ParamType.get_metavar() missing 1 required positional
                   argument: 'ctx'

    -- a traceback deep inside esptool that says nothing about the real cause.
    This runs in the same interpreter that will run esptool, so it catches the
    mismatch here and says what to do about it.
    """
    try:
        import click
    except ImportError:
        return
    ver = getattr(click, '__version__', '0')
    try:
        parts = tuple(int(x) for x in ver.split('.')[:2])
    except ValueError:
        return
    if parts >= (8, 2):
        print("")
        print("=" * 72)
        print("bh: click %s is too new for the bundled esptool." % ver)
        print("    The build will compile everything and then fail at")
        print("    bootloader.bin with a get_metavar() TypeError.")
        print("")
        print("    Fix (8.1.8 still satisfies PlatformIO's click<8.4,>=8.0.4):")
        print("      \"%s\" -m pip install \"click<8.2\"" % sys.executable)
        print("=" * 72)
        print("")


check_click_version()


def newest(paths):
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)),
               default=0.0)


missing = [b for b in BINS if not os.path.exists(os.path.join(ASSETS, b))]
if missing:
    print("ERROR: missing baked assets: %s" % ', '.join(missing))
    print("       run: %s tools/generate_lut.py" % os.path.basename(sys.executable))
    env.Exit(1)  # noqa: F821

# The generator itself counts as a source: when bin2header.py learns about a
# new blob, an "up to date" .cpp is stale even though no .bin changed.
src_time = newest([os.path.join(ASSETS, b) for b in BINS] + [BIN2HEADER])

# And verify by content, not just by timestamp -- mtimes survive git checkouts
# and rebases in ways that do not reflect what is actually in the file.
missing = []
if os.path.exists(GEN):
    gen_src = open(GEN, errors='ignore').read()
    for _binname, sym in expected_symbols():
        if ('bh_%s_data' % sym) not in gen_src:
            missing.append(sym)

if missing:
    print("bh: src/bh_assets_data.cpp is missing %s -- regenerating"
          % ', '.join(missing))
if not os.path.exists(GEN) or os.path.getmtime(GEN) < src_time or missing:
    print("bh: regenerating src/bh_assets_data.cpp from assets/*.bin")
    # sys.executable is PlatformIO's own venv interpreter; bin2header.py is
    # pure stdlib, so it does not matter which Python runs it.
    r = subprocess.run([sys.executable, BIN2HEADER])
    if r.returncode != 0:
        print("ERROR: bin2header.py failed")
        env.Exit(1)  # noqa: F821
else:
    print("bh: src/bh_assets_data.cpp is up to date")
