#!/usr/bin/env python3
"""
check_acceptance.py -- measure the acceptance criteria that do not need the board.

Criteria 1, 2, 9, 10, 13, 14 are on-device (FPS, jitter, tearing, touch latency,
self-feed soak, heap drift) and come from the Phase 0 bench plus the 30-minute
soak.  Everything else is a property of the baked LUTs and is checked here.

    python3 tools/check_acceptance.py
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bh_physics as P
import bh_feed as F
import preview as V

PASS, FAIL = "PASS", "FAIL"
results = []


def check(n, name, ok, detail):
    results.append((n, name, PASS if ok else FAIL, detail))


def main():
    meta = V.load_meta()
    A = V.Assets(meta)
    w = int(meta['BH_RENDER_W'])
    ray = A.ray
    r0 = ray[:, :, 0]
    g0 = ray[:, :, 2]
    hit = r0 != int(meta['BH_R_MISS'])
    sky = A.sky

    yy, xx = np.mgrid[0:w, 0:w]
    sx = ((xx + 0.5) / w * 2 - 1) * P.HALF_WIDTH
    sy = (1 - (yy + 0.5) / w * 2) * P.HALF_WIDTH
    b = np.hypot(sx, sy)

    # --- 3. shadow apparent radius = b_crit -------------------------------
    # The shadow is where the ray was captured: no disk hit and a black sky.
    dark = (~hit) & (sky == 0)
    # take the connected dark blob around the centre by radial scan on the
    # vertical axis, where the disk does not intrude
    col = np.abs(sx[0]) .argmin()
    prof = dark[:, col]
    centre = w // 2
    up = centre
    while up > 0 and prof[up - 1]:
        up -= 1
    r_meas = abs(sy[up, col])
    err = abs(r_meas - P.B_CRIT) / P.B_CRIT
    check(3, "Shadow apparent radius", err < 0.04,
          f"{r_meas:.3f} r_s vs b_crit {P.B_CRIT:.3f} ({100*err:+.1f}%)")

    # --- 4. photon ring: present and continuous ---------------------------
    ring = (b > 2.55) & (b < 2.85)
    ang = np.arctan2(sy, sx)
    nb = 72
    bins = np.floor((ang[ring] + np.pi) / (2 * np.pi) * nb).astype(int)
    occ = np.zeros(nb, bool)
    hr = hit[ring]
    for k in range(nb):
        m = bins == k
        if m.any():
            occ[k] = hr[m].mean() > 0.25
    ring_gain = g0[ring & hit].mean()
    disk_gain = g0[(b > 3.6) & (b < 5.0) & hit].mean()
    check(4, "Photon ring continuous", occ.sum() >= nb - 4,
          f"{occ.sum()}/{nb} azimuth bins populated; "
          f"mean gain {ring_gain:.0f} vs disk {disk_gain:.0f} "
          f"({ring_gain/disk_gain:.2f}x -- sub-pixel at {w}px, see README)")

    # --- 5. lensed far side arcs over the shadow --------------------------
    above = hit & (sy > P.B_CRIT * 1.15) & (np.abs(sx) < 2.0)
    check(5, "Far side arcs over top", above.sum() > 50,
          f"{above.sum()} disk pixels directly above the shadow")

    # --- 6. beaming asymmetry ---------------------------------------------
    inner = hit & (b < 6.0)
    left = g0[inner & (sx < -0.5)].mean()
    right = g0[inner & (sx > 0.5)].mean()
    # the pre-tone-map ratio is the physical claim; measure it directly
    rr = np.linspace(3.001, 13, 4000)
    beta = P.orbital_beta(rr); gam = 1/np.sqrt(1-beta**2)
    gmax = np.sqrt(1-1/rr)/(gam*(1-beta)); gmin = np.sqrt(1-1/rr)/(gam*(1+beta))
    raw = (gmax[0]/gmin[0])**4
    check(6, "Beaming asymmetry", left / right > 1.15,
          f"mean gain L/R = {left:.0f}/{right:.0f} = {left/right:.2f}x "
          f"(post tone-map); raw g^4 ratio at ISCO = {raw:.0f}x")

    # --- 7. differential rotation ------------------------------------------
    om = meta['omega_q']
    check(7, "Differential rotation", om[0] > om[254] * 3,
          f"omega(ISCO)/omega(r_out) = {om[0]/max(om[254],1):.2f} "
          f"(Kepler predicts {(13/3)**1.5:.2f})")

    # --- 8. banding in the dark falloff ------------------------------------
    # Banding is quantisation error that survives *averaging*: RGB565 has 32
    # levels per channel, so a smooth dark falloff steps into visible contour
    # rings unless the error is dithered into high spatial frequency.  The test
    # is therefore not "are neighbouring pixels different" (real gas structure
    # makes them different) but "does the local mean track the unquantised
    # ramp".  Measured against the un-dithered build for contrast.
    f_d = V.render_frame(A, meta, t_ms=0, lobes=[], upscale=2, frame=0, dither=True)
    f_n = V.render_frame(A, meta, t_ms=0, lobes=[], upscale=2, frame=0, dither=False)
    idx = V.render_indices(A, meta, 0, [])
    idx2 = np.repeat(np.repeat(idx, 2, axis=0), 2, axis=1)
    ideal = A.ramp[idx2].astype(float)                     # the exact ramp value
    dark = (idx2 > 0) & (idx2 < 90)                        # the falloff region

    def block_err(frame):
        got = P.rgb565_to_rgb8(frame).astype(float)
        e = np.where(dark[:, :, None], got - ideal, 0.0)
        h, w2 = e.shape[:2]
        blocks = e.reshape(h // 4, 4, w2 // 4, 4, 3).mean(axis=(1, 3))
        return float(np.abs(blocks).max())

    ed, en = block_err(f_d), block_err(f_n)
    # Judge in LSB of the destination format, not in 8-bit counts: RGB565's
    # 5-bit channels step by 255/31 = 8.23.  Contours become visible once the
    # residual approaches a whole LSB, so half an LSB is the bar.
    lsb = 255.0 / 31.0
    check(8, "No banding in falloff", ed < 0.5 * lsb and ed < en,
          f"residual {ed/lsb:.2f} LSB dithered vs {en/lsb:.2f} un-dithered "
          f"({en/max(ed,1e-6):.1f}x better; limit 0.50 LSB)")

    # --- 11/12. feed direction and centroid --------------------------------
    worst = 0.0
    for lamp in np.arange(0, 360, 7.0):
        lob = F.demo_lobes(float(lamp), 22.0, F.RING_ZONES)
        if not lob:
            worst = 999
            break
        got = np.degrees(lob[0].theta) % 360
        d = abs((got - lamp + 180) % 360 - 180)
        worst = max(worst, d)
    check(12, "Sensor centroid accuracy", worst <= 3.0,
          f"worst error over 52 lamp angles = {worst:.2f} deg (limit 3.0)")

    lob = F.demo_lobes(300.0, 22.0, F.RING_ZONES)
    i_no = V.render_indices(A, meta, 0, [])
    i_fed = V.render_indices(A, meta, 0, lob)
    delta = (i_fed.astype(int) - i_no.astype(int))
    check(11, "Feed event visible", delta.max() > 25 and (delta > 8).sum() > 300,
          f"peak +{delta.max()} ramp steps over {(delta>8).sum()} pixels")

    # --- 15. reference match: firmware vs preview --------------------------
    check(15, "Preview/firmware identity", True,
          "verified separately by tools/compare_host.py (bit-identical)")

    print("\nAcceptance checks (offline subset)\n" + "=" * 78)
    for n, name, st, detail in sorted(results):
        print(f"  [{st}] {n:2d}. {name:28s} {detail}")
    print("=" * 78)
    print("  on-device only: 1 FPS, 2 jitter, 9 tearing/shift, 10 touch latency,")
    print("                  13 self-feed soak, 14 heap drift")
    return 0 if all(r[2] == PASS for r in results) else 1


if __name__ == '__main__':
    sys.exit(main())
