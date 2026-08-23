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
           os.path.join(ROOT, 'src', 'bh_feed.cpp')]
    subprocess.run(cmd, check=True)


def main(argv):
    del argv
    # (t_ms, lamp bezel angle or None)
    # (t_ms, lamp bezel angle or None, acoustic gain 0..256)
    cases = [(0.0, None, 0), (1500.0, None, 0), (4321.0, None, 0),
             (0.0, 45.0, 0), (2000.0, 300.0, 0), (7777.0, 137.0, 0),
             (600.0, None, 256), (2100.0, None, 140), (5000.0, 45.0, 256)]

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
    for t, lamp, sg in cases:
        tag = f"{int(t)}_{'none' if lamp is None else int(lamp)}_{sg}"
        raw = os.path.join(ROOT, 'build_host', f'frame_{tag}.raw')
        cmd = [BIN, str(int(t)), raw, os.path.join(ROOT, 'assets')]
        lobes = []
        cmd += [str(lamp) if lamp is not None else '0',
                '1.0' if lamp is not None else '0.0', str(sg)]
        if lamp is not None:
            lobes = [F.Lobe(np.radians(lamp), 1.0, 0.95)]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        got = np.fromfile(raw, np.uint16).reshape(H, W)
        want = V.render_frame(assets, meta, t_ms=t, lobes=lobes, upscale=2,
                              frame=0, snd_gain=sg)

        same = int((got == want).sum())
        pct = 100.0 * same / got.size
        # compare in 8-bit RGB too, so a 1-LSB dither difference is visible as
        # the small thing it is rather than a bare "not equal"
        d = np.abs(P.rgb565_to_rgb8(got).astype(int) -
                   P.rgb565_to_rgb8(want).astype(int))
        print(f"  t={t:7.0f} lamp={str(lamp):>5} snd={sg:3d} : exact {pct:6.2f}%   "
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
