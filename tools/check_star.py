#!/usr/bin/env python3
"""
check_star.py -- assert the tidal-disruption event's *timeline*.

Nothing here is visible in a still frame: how long the star takes to fall in,
whether it happens once or repeats, how smoothly the lensed images move between
baked steps, and whether the accretion rate follows a t^(-5/3) fallback back to
baseline.  test/host_star runs src/bh_star.cpp unmodified to produce it.

    python3 tools/check_star.py
"""
import csv
import io
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hostcc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = hostcc.exe(os.path.join(ROOT, 'build_host', 'host_star'))

STEP_MS = 70          # about one frame at the measured 14 fps
TOTAL_MS = 260000


def cfg(name):
    """Read a tunable out of bh_config.h so the test cannot drift from it."""
    src = open(os.path.join(ROOT, 'src', 'bh_config.h')).read()
    m = re.search(r'^#define\s+%s\s+(\d+)' % name, src, re.M)
    if not m:
        raise SystemExit('%s not found in bh_config.h' % name)
    return int(m.group(1))


def build(cc):
    os.makedirs(os.path.join(ROOT, 'build_host'), exist_ok=True)
    subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-I', os.path.join(ROOT, 'src'),
                    '-o', BIN,
                    os.path.join(ROOT, 'test', 'host_star', 'main.cpp'),
                    os.path.join(ROOT, 'src', 'bh_render.cpp'),
                    os.path.join(ROOT, 'src', 'bh_feed.cpp'),
                    os.path.join(ROOT, 'src', 'bh_star.cpp')], check=True)


def run():
    out = subprocess.run([BIN, str(STEP_MS), str(TOTAL_MS),
                          os.path.join(ROOT, 'assets')],
                         check=True, capture_output=True, text=True).stdout
    # the firmware's own log lines are interleaved on stdout; keep the CSV
    rows = [l for l in out.splitlines()
            if l.startswith('t_ms,') or (l and l[0].isdigit())]
    return list(csv.DictReader(io.StringIO('\n'.join(rows))))


def main():
    cc = hostcc.find()
    if cc is None:
        print("SKIP -- " + hostcc.help_text().splitlines()[0])
        return 77
    build(cc)
    rows = run()
    if not rows:
        print("FAIL -- host_star produced nothing")
        return 1

    IDLE, APPROACH = 0, 1
    ph = [int(r['phase']) for r in rows]
    t = [int(r['t_ms']) for r in rows]
    acc = [int(r['acc_q8']) for r in rows]

    fails = []

    def check(ok, label, detail):
        print(f"  [{'PASS' if ok else 'FAIL'}] {label:<34} {detail}")
        if not ok:
            fails.append(label)

    # 1. one star, once
    starts = [i for i in range(1, len(ph))
              if ph[i] == APPROACH and ph[i - 1] == IDLE]
    period = cfg('BH_STAR_PERIOD_MS')
    want = 1 if period == 0 else None
    check(len(starts) == 1 if want else len(starts) >= 1,
          "one event, once", f"{len(starts)} in {TOTAL_MS//1000}s "
          f"(BH_STAR_PERIOD_MS={period})")

    # 2. the acts last as long as the config says
    span = {}
    for i in range(1, len(ph)):
        if ph[i] != ph[i - 1]:
            span.setdefault(ph[i], []).append(t[i])
    ends = [i for i in range(1, len(ph)) if ph[i] == IDLE and ph[i - 1] != IDLE]
    total = (t[ends[0]] - t[starts[0]]) / 1000.0 if ends and starts else 0
    want_total = sum(cfg(k) for k in ('BH_STAR_APPROACH_MS', 'BH_STAR_DISRUPT_MS',
                                      'BH_STAR_FEED_MS', 'BH_STAR_RELAX_MS')) / 1000.0
    check(abs(total - want_total) < 1.0, "event duration",
          f"{total:.1f}s (config says {want_total:.1f}s)")

    # 3. the images glide between baked steps rather than hopping
    jump = 0
    for i in range(1, len(rows)):
        if ph[i] != APPROACH or ph[i - 1] != APPROACH:
            continue
        for s in ('0', '1'):
            if int(rows[i]['b' + s]) and int(rows[i - 1]['b' + s]):
                jump = max(jump, abs(int(rows[i]['r' + s]) -
                                     int(rows[i - 1]['r' + s])))
    # A slot swap sends an image clear across the frame in a frame or two.
    # A slot swap moved an image ~19 px in a single frame; real motion near
    # maximum magnification peaks around 6.  The limit sits between them.
    check(jump <= 10, "images move continuously",
          f"largest radius change between frames: {jump} px (limit 10)")

    # 4. the accretion surge: peak, monotone decay, exact return to baseline
    peak = max(acc)
    want_peak = cfg('BH_STAR_PEAK_Q8')
    check(peak == want_peak, "accretion peak",
          f"{peak/256.0:.2f}x (config says {want_peak/256.0:.2f}x)")

    i_pk = acc.index(peak)
    tail = acc[i_pk:]
    rises = [j for j in range(1, len(tail)) if tail[j] > tail[j - 1]]
    check(not rises, "fallback decays monotonically",
          f"{len(rises)} increases after the peak")

    # the LAST value above baseline is the size of the step down when the
    # event ends; a t^(-5/3) tail left raw is still ~10% high there
    hot = [a for a in tail if a > 256]
    drop = (hot[-1] - 256) if hot else 0
    check(drop <= 8, "returns to baseline smoothly",
          f"final step {drop/256.0*100:.1f}% (limit 3.1%)")

    print()
    if fails:
        print("FAIL -- " + ", ".join(fails))
        return 1
    print("PASS -- the event runs once, glides, and its light curve lands clean")
    return 0


if __name__ == '__main__':
    sys.exit(main())
