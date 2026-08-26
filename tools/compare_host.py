#!/usr/bin/env python3
"""
compare_host.py -- prove the firmware renderer and the preview agree.

test/host_render runs src/bh_render.cpp + src/bh_blit.cpp (the actual firmware
code) on the workstation; tools/preview.py models the same pipeline in numpy.
If they disagree, one of them is wrong -- and finding that out here costs
seconds instead of a photograph and a bisect.

    python3 tools/compare_host.py [t_ms ...]
"""
import os, subprocess, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import preview as V
import bh_physics as P
import bh_feed as F
import hostcc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = hostcc.exe(os.path.join(ROOT, 'build_host', 'host_render'))


def build(cc):
    os.makedirs(os.path.join(ROOT, 'build_host'), exist_ok=True)
    cmd = [cc, '-O2', '-Wall', '-Wextra', '-I', os.path.join(ROOT, 'src'),
           '-o', BIN,
           os.path.join(ROOT, 'test', 'host_render', 'main.cpp'),
           os.path.join(ROOT, 'src', 'bh_render.cpp'),
           os.path.join(ROOT, 'src', 'bh_blit.cpp'),
           os.path.join(ROOT, 'src', 'bh_feed.cpp'),
           os.path.join(ROOT, 'src', 'bh_star.cpp')]
    subprocess.run(cmd, check=True)


def main(argv):
    del argv
    # (t_ms, lamp bezel angle or None, acoustic gain 0..256,
    #  star path phase or None, disruption flash 0..255, fade Q8,
    #  which baked star path)
    cases = [(0.0, None, 0, None, 0), (1500.0, None, 0, None, 0),
             (4321.0, None, 0, None, 0),
             (0.0, 45.0, 0, None, 0), (2000.0, 300.0, 0, None, 0),
             (7777.0, 137.0, 0, None, 0),
             (600.0, None, 256, None, 0), (2100.0, None, 140, None, 0),
             (5000.0, 45.0, 256, None, 0),
             # Acoustic phase marches as (t*256)/BH_SND_PERIOD_MS.  The three
             # cases above all land where truncation and rounding agree, which
             # hid a real off-by-one for a long time -- these do not.
             (4321.0, None, 140, None, 0), (777.0, None, 200, None, 0),
             (1234.0, 45.0, 96, None, 0), (9999.0, None, 256, None, 0),
             # The tidal disruption: one image, two images, the ring, and the
             # flash -- over sky and over the disk.  Positions are in 1/256ths
             # of a baked step, and the odd ones land BETWEEN steps, which is
             # what puts the interpolation under the same check.
             (900.0, None, 0, 0, 0), (900.0, None, 0, 19_600, 0),
             (900.0, None, 0, 24_000, 0), (900.0, None, 0, 35_129, 0),
             (3000.0, None, 0, 48_896, 0), (3000.0, 45.0, 128, 41_500, 0),
             (3000.0, None, 0, 48_896, 200),
             # mid-fade: the star has to dim with the scene, not through it
             (3000.0, None, 0, 48_896, 0, 96), (900.0, None, 0, 19_600, 0, 160),
             (3000.0, None, 96, None, 0, 64),
             # the post-disruption accretion surge drives the gain over 1.0
             (3000.0, None, 0, 48_896, 0, 538), (5000.0, 45.0, 0, None, 0, 420),
             # other paths from the population: different source sizes, entry
             # directions and closest approaches, so the comparison is not
             # standing entirely on path 0.
             # The disruption itself: no current step, flash only.  This is
             # what the panel shows for the 2.4 s the star is coming apart,
             # and until now the preview drew a full ring through all of it.
             (3000.0, None, 0, None, 255), (3000.0, None, 0, None, 128),
             (3000.0, None, 0, None, 40, 256, 11),
             (900.0, None, 0, 48_896, 0, 256, 7),
             (900.0, None, 0, 31_000, 0, 256, 13),
             (3000.0, None, 0, 48_896, 0, 256, 21),
             (3000.0, 45.0, 0, 40_000, 0, 256, 29),
             # the smoothed 2x upscale, over sky, disk, sound and a star
             (0.0, None, 0, None, 0, 256, 0, 1),
             (4321.0, 45.0, 140, None, 0, 256, 0, 1),
             (3000.0, None, 0, 48_896, 0, 256, 18, 1)]

    cc = hostcc.find()
    if cc is None:
        print("SKIP -- " + hostcc.help_text().splitlines()[0])
        print()
        print(hostcc.help_text())
        return 77          # distinct from pass(0) and fail(1): could not run
    build(cc)
    meta = V.load_meta()
    assets = V.Assets(meta)
    W, H = int(meta['BH_PANEL_W']), int(meta['BH_PANEL_H'])

    worst = 0
    for case in cases:
        t, lamp, sg, star, flash = case[:5]
        fade = case[5] if len(case) > 5 else 256
        star_i = case[6] if len(case) > 6 else 0
        smooth = case[7] if len(case) > 7 else 0
        tag = (f"{int(t)}_{'none' if lamp is None else int(lamp)}_{sg}"
               f"_{'n' if star is None else star}_{flash}_{fade}_{star_i}_{smooth}")
        raw = os.path.join(ROOT, 'build_host', f'frame_{tag}.raw')
        cmd = [BIN, str(int(t)), raw, os.path.join(ROOT, 'assets')]
        lobes = []
        cmd += [str(lamp) if lamp is not None else '0',
                '1.0' if lamp is not None else '0.0', str(sg),
                str(star if star is not None else -1), str(flash),
                str(fade), str(star_i), str(smooth)]
        if lamp is not None:
            lobes = [F.Lobe(np.radians(lamp), 1.0, 0.95)]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        got = np.fromfile(raw, np.uint16).reshape(H, W)
        want = V.render_frame(assets, meta, t_ms=t, lobes=lobes, upscale=2,
                              frame=0, snd_gain=sg, star=star,
                              star_flash=flash, gain_num=fade, star_i=star_i,
                              smooth=bool(smooth))

        same = int((got == want).sum())
        pct = 100.0 * same / got.size
        # compare in 8-bit RGB too, so a 1-LSB dither difference is visible as
        # the small thing it is rather than a bare "not equal"
        d = np.abs(P.rgb565_to_rgb8(got).astype(int) -
                   P.rgb565_to_rgb8(want).astype(int))
        print(f"  t={t:7.0f} lamp={str(lamp):>5} snd={sg:3d} "
              f"star={'    -' if star is None else f'{star:5d}'} fl={flash:3d} "
              f"fade={fade:3d} p{star_i:2d}{' sm' if smooth else '   '} : "
              f"exact {pct:6.2f}%   "
              f"max channel delta {d.max():3d}   mean {d.mean():.4f}")
        worst = max(worst, d.max())

    print()
    if worst == 0:
        print("PASS -- firmware renderer and preview are bit-identical")
        return 0
    print(f"FAIL -- they differ by up to {worst}/255 per channel")
    return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
