#!/usr/bin/env python3
"""
check_star.py -- assert the tidal disruption is real lensing, and paced.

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
TOTAL_MS = 900000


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


def check_pair_geometry(check):
    """The two images have to be a real lensed pair, not two blobs.

    A point-mass lens puts its two images on exactly opposite sides, with
    theta+ * theta- == theta_E^2.  Neither relation is anywhere in the baker --
    it inverts the escape map and reports what it finds -- so they are a
    genuine check that the geodesics are doing the lensing, and they catch the
    failure where one image gets split in half by a gap in the azimuth binning
    and both slots land on the same side.
    """
    import numpy as np
    n = int(re.search(r'BH_STAR_COUNT\s+(\d+)',
                      open(os.path.join(ROOT, 'src', 'bh_meta.h')).read()).group(1))
    raw = np.fromfile(os.path.join(ROOT, 'assets', 'bh_star.bin'), dtype=np.uint8)
    paths = raw.reshape(n, -1, 8).astype(float)

    # EVERY path has to be a real lensed pair, not just the first one.
    worst_sep, worst_inv, thin = 0.0, 0.0, []
    for p in range(n):
        d = paths[p]
        both = (d[:, 3] > 0) & (d[:, 7] > 0)
        if both.sum() < 8:
            thin.append(p)
            continue
        r0, r1 = d[both, 0], d[both, 4]
        sep = np.abs(d[both, 1] - d[both, 5]) / 256.0 * 360.0
        sep = np.minimum(sep, 360.0 - sep)
        worst_sep = max(worst_sep, np.abs(sep - 180.0).max())
        rE2 = (r0 * r1).mean()
        worst_inv = max(worst_inv, np.abs(r0 * r1 / rE2 - 1.0).max())

    check(not thin, "every path shows a pair",
          (f"paths {thin} never show two images" if thin
           else f"all {n} paths, for 8+ steps each"))
    check(worst_sep < 30.0, "images are opposite each other",
          f"worst departure from 180 deg across {n} paths: {worst_sep:.1f}")
    check(worst_inv < 0.12, "r+ * r- == rE^2",
          f"holds to {worst_inv*100:.1f}% across {n} paths")

    # The population has to actually vary, or "30 stars" is one star 30 times.
    widest = paths[:, :, 2].max(axis=1)
    peak_r = np.array([p[p[:, 3] > 0, 0].max() if (p[:, 3] > 0).any() else 0
                       for p in paths])
    check(widest.std() > 5.0 and len(np.unique(widest)) > 4,
          "the paths differ from each other",
          f"widest arc spans {widest.min()/255*180:.0f}..{widest.max()/255*180:.0f} "
          f"deg, sigma {widest.std()/255*180:.0f}")


def main():
    fails = []

    def check(ok, label, detail):
        print(f"  [{'PASS' if ok else 'FAIL'}] {label:<38} {detail}")
        if not ok:
            fails.append(label)

    # These read the baked table, so they run with or without a compiler.
    check_pair_geometry(check)

    cc = hostcc.find()
    if cc is None:
        print("SKIP -- " + hostcc.help_text().splitlines()[0])
        return 1 if fails else 77
    build(cc)
    rows = run()
    if not rows:
        print("FAIL -- host_star produced nothing")
        return 1

    IDLE, APPROACH = 0, 1
    ph = [int(r['phase']) for r in rows]
    t = [int(r['t_ms']) for r in rows]
    acc = [int(r['acc_q8']) for r in rows]

    # 1. events recur, and each draws a star
    starts = [i for i in range(1, len(ph))
              if ph[i] == APPROACH and ph[i - 1] == IDLE]
    check(len(starts) >= 3, "events recur",
          f"{len(starts)} in {TOTAL_MS//1000}s")

    used = [int(rows[i]['star']) for i in starts]
    check(len(set(used)) == len(used), "no star repeats back to back",
          f"drew {used}")

    # 2. the gaps between them are random, inside the configured range
    lo, hi = cfg('BH_STAR_GAP_MIN_MS'), cfg('BH_STAR_GAP_MAX_MS')
    ends = [i for i in range(1, len(ph)) if ph[i] == IDLE and ph[i - 1] != IDLE]
    gaps = []
    for e in ends:
        nxt = [i for i in starts if i > e]
        if nxt:
            gaps.append(t[nxt[0]] - t[e])
    if gaps:
        ok = all(lo - 500 <= g <= hi + 500 for g in gaps)
        check(ok, "gaps inside the configured range",
              f"{[g//1000 for g in gaps]} s, range {lo//1000}..{hi//1000}")
        check(len(set(g // 1000 for g in gaps)) > 1 or len(gaps) < 2,
              "gaps are not a fixed cycle",
              f"{len(set(g // 1000 for g in gaps))} distinct values in {len(gaps)}")

    # 2. the acts last as long as the config says
    span = {}
    for i in range(1, len(ph)):
        if ph[i] != ph[i - 1]:
            span.setdefault(ph[i], []).append(t[i])
    ends2 = [i for i in range(1, len(ph)) if ph[i] == IDLE and ph[i - 1] != IDLE]
    total = (t[ends2[0]] - t[starts[0]]) / 1000.0 if ends2 and starts else 0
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

    # 4. the accretion surge, PER EVENT.  With events recurring, the curve
    #    legitimately climbs again each time, so "one peak then monotone" is
    #    the wrong shape to assert -- it has to hold inside each event.
    want_peak = cfg('BH_STAR_PEAK_Q8')
    # Only COMPLETED events: the run window usually cuts the last one off
    # mid-decay, and judging its "final" value would fail on the truncation
    # rather than on anything the firmware did.
    spans = []
    for a0 in starts:
        after = [e for e in ends2 if e > a0]
        if after:
            spans.append((a0, after[0]))

    peaks, rises, drops = [], 0, []
    for a0, a1 in spans:
        seg = acc[a0:a1 + 1]
        if not seg:
            continue
        pk = max(seg)
        peaks.append(pk)
        tail = seg[seg.index(pk):]
        rises += sum(1 for j in range(1, len(tail)) if tail[j] > tail[j - 1])
        hot = [v for v in tail if v > 256]
        drops.append((hot[-1] - 256) if hot else 0)

    check(peaks and all(p == want_peak for p in peaks), "accretion peak",
          f"{len(peaks)} events, all {want_peak/256.0:.2f}x"
          if peaks and all(p == want_peak for p in peaks)
          else f"peaks {[round(p/256.0, 2) for p in peaks]}, "
               f"want {want_peak/256.0:.2f}x")

    check(rises == 0, "fallback decays monotonically",
          f"{rises} increases after the peak, across {len(spans)} events")

    # the LAST value above baseline is the size of the step down when an event
    # ends; a t^(-5/3) tail left raw is still ~10% high there
    worst_drop = max(drops) if drops else 0
    check(worst_drop <= 8, "returns to baseline smoothly",
          f"worst final step {worst_drop/256.0*100:.1f}% (limit 3.1%)")

    print()
    if fails:
        print("FAIL -- " + ", ".join(fails))
        return 1
    print("PASS -- a population of lensed pairs, drawn at random, gliding, "
          "landing clean")
    return 0


if __name__ == '__main__':
    sys.exit(main())
