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
    'bake':    ("re-trace the geodesics and rebuild assets/*.bin (~65 s)",
                [[PY, 'tools/generate_lut.py']]),
    'assets':  ("regenerate src/bh_assets_data.cpp from assets/*.bin",
                [[PY, 'tools/bin2header.py']]),
    'test':    ("integrator vs closed-form Schwarzschild",
                [[PY, 'tools/test_physics.py']]),
    'compare': ("firmware C vs preview.py, bit for bit  (needs a C++ compiler)",
                [[PY, 'tools/compare_host.py']]),
    'check':   ("the offline acceptance criteria",
                [[PY, 'tools/check_acceptance.py']]),
    'syntax':  ("type-check the Arduino-dependent sources  (needs a C++ compiler)",
                [[PY, 'test/syntax_check.py']]),
    'preview': ("render a frame from the baked LUTs -> bh_preview_lut.png",
                [[PY, 'tools/preview.py', '--out', 'bh_preview_lut.png']]),
}

GROUPS = {
    'all-checks': ['test', 'compare', 'check', 'syntax'],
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


def run_task(name):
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
