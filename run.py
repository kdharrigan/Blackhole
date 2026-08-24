#!/usr/bin/env python3
"""
run.py -- cross-platform task runner.  Everything here runs on your machine;
the firmware itself is built with `pio run`.

    python3 run.py all-checks        Linux / macOS
    py run.py all-checks             Windows

`py run.py` with no task lists what is available.
"""

import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable          # the interpreter running this, whatever it is called

TASKS = {
    'deps':    ("install the Python packages the tools need",
                [[PY, '-m', 'pip', 'install', '-r', 'tools/requirements.txt']]),
    'bake':    ("re-trace the geodesics and rebuild assets/*.bin (~70 s)",
                [[PY, 'tools/generate_lut.py']]),
    'bake-max': ("same, at maximum detail: 6x6 sub-sampling, 15x15 in the "
                 "photon-ring annulus, 12000 stars, 72 stream stamps (~5 min, "
                 "and costs the firmware nothing)",
                 [[PY, 'tools/generate_lut.py', '--detail', 'max']]),
    'assets':  ("regenerate src/bh_assets_data.cpp from assets/*.bin",
                [[PY, 'tools/bin2header.py']]),
    'test':    ("integrator vs closed-form Schwarzschild",
                [[PY, 'tools/test_physics.py']]),
    'compare': ("firmware C vs preview.py, bit for bit  (needs a C++ compiler)",
                [[PY, 'tools/compare_host.py']]),
    'star':    ("the tidal-disruption timeline: one event, its pacing, and the "
                "t^(-5/3) light curve  (needs a C++ compiler)",
                [[PY, 'tools/check_star.py']]),
    'check':   ("the offline acceptance criteria",
                [[PY, 'tools/check_acceptance.py']]),
    'syntax':  ("type-check the Arduino-dependent sources  (needs a C++ compiler)",
                [[PY, 'test/syntax_check.py']]),
    'prebuild': ("the PlatformIO pre-build hook, in the contexts that have "
                 "broken it",
                 [[PY, 'test/test_prebuild.py']]),
    'ini':     ("platformio.ini hygiene: nothing but flags inside a flags value",
                [[PY, 'test/test_platformio_ini.py']]),
    'preview': ("render a frame from the baked LUTs -> bh_preview_lut.png",
                [[PY, 'tools/preview.py', '--out', 'bh_preview_lut.png']]),
    'doctor':  ("report which interpreter and toolchain this project sees",
                None),        # handled inline
}

GROUPS = {
    'all-checks': ['test', 'compare', 'star', 'check', 'syntax',
                   'prebuild', 'ini'],
}

SKIPPED = 77     # a task that could not run; not a pass and not a failure


def usage():
    print(__doc__.strip())
    print("\nTasks:")
    for name, (desc, _) in TASKS.items():
        print(f"  {name:<12} {desc}")
    for name, members in GROUPS.items():
        print(f"  {name:<12} runs: {', '.join(members)}")
    print("  clean        remove build_host/ and the generated asset source")
    return 0


def doctor():
    """Say exactly which interpreter and tools are in play.

    Windows makes this genuinely confusing: `python3` is not a command, the
    Microsoft Store stub impersonates it, and the `py` launcher always picks the
    NEWEST installed Python -- so installing 3.12 does not make `py` mean 3.12.
    Printing the answer beats guessing at it.
    """
    import platform
    print("=== doctor ===")
    print("  interpreter : %s" % sys.executable)
    print("  version     : %s" % sys.version.split()[0])
    print("  platform    : %s %s" % (platform.system(), platform.machine()))

    ok = True
    for mod, why in (('numpy', 'the whole offline pipeline'),
                     ('PIL', 'PNG output'),
                     ('scipy', 'starfield splat + bloom')):
        try:
            m = __import__(mod)
            print("  %-11s : %s" % (mod, getattr(m, '__version__', 'present')))
        except ImportError:
            print("  %-11s : MISSING  (needed for %s)  -> run.py deps" % (mod, why))
            ok = False

    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    try:
        import hostcc
        cc = hostcc.find()
        print("  C++ compiler: %s" % (cc if cc else
              "none -- `compare` and `syntax` will SKIP (see docs/TOOLCHAIN.md)"))
    except Exception as e:
        print("  C++ compiler: could not check (%s)" % e)

    if sys.version_info[:2] >= (3, 14):
        print()
        print("  NOTE: Python %d.%d is very new. The tools here are fine on it,"
              % sys.version_info[:2])
        print("        but PlatformIO's virtualenv is best built on 3.12 --")
        print("        see docs/TOOLCHAIN.md if the ESP32 build misbehaves.")
    return 0 if ok else 1


def run_task(name):
    if name == 'doctor':
        return doctor()
    desc, cmds = TASKS[name]
    print(f"\n=== {name}: {desc} ===", flush=True)
    for cmd in cmds:
        r = subprocess.run(cmd, cwd=ROOT)
        if r.returncode:
            return r.returncode
    return 0


def main(argv):
    if not argv:
        return usage()

    names = []
    for a in argv:
        if a in GROUPS:
            names.extend(GROUPS[a])
        elif a in TASKS or a == 'clean':
            names.append(a)
        else:
            print(f"unknown task: {a}\n")
            return usage() or 2

    results = {}
    for n in names:
        if n == 'clean':
            shutil.rmtree(os.path.join(ROOT, 'build_host'), ignore_errors=True)
            gen = os.path.join(ROOT, 'src', 'bh_assets_data.cpp')
            if os.path.exists(gen):
                os.remove(gen)
            print("cleaned")
            results[n] = 0
            continue
        results[n] = run_task(n)

    if len(results) > 1:
        print("\n" + "=" * 60)
        for n, rc in results.items():
            state = "PASS" if rc == 0 else ("SKIP" if rc == SKIPPED else "FAIL")
            print(f"  {state}  {n}")
        print("=" * 60)
        skipped = [n for n, rc in results.items() if rc == SKIPPED]
        if skipped:
            print("  Skipped checks did NOT run and are not verified here:",
                  ", ".join(skipped))

    return 0 if all(rc in (0, SKIPPED) for rc in results.values()) else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
