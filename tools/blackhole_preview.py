#!/usr/bin/env python3
"""
blackhole_preview.py -- desktop reference renderer.

A direct numpy geodesic raytracer: it backward-integrates real Schwarzschild
null geodesics per pixel, shades the disk with the exact g-factor (beaming +
gravitational redshift), renders the lensed starfield, and optionally the
sensor-feed effect.

This is the *reference implementation*.  tools/generate_lut.py bakes the same
integrator and shading into the firmware LUTs; tools/preview.py then renders
from those binaries so that look development never has to happen on-device.

Examples
--------
    python3 tools/blackhole_preview.py --size 960 --out bh_reference_960.png
    python3 tools/blackhole_preview.py --sensors demo --lamp 45 --out feed.png
    python3 tools/blackhole_preview.py --fast --rgb565 --out quick.png
"""

import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bh_physics as P
import bh_feed as F


def render(size=480, supersample=2, phase=0.0, seed=1234, star_seed=7,
           bloom=True, sensors='off', lamp_deg=45.0, lamp_width=22.0,
           zones=20, inclination=P.INCLINATION, verbose=True):
    """Render one frame.  Returns a float RGB image in [0,1], shape (size,size,3)."""
    cam = P.Camera(inclination_deg=inclination)
    n = supersample
    gx, gy = cam.screen_coords(size, size, supersample=n)
    shape_ss = gx.shape

    if verbose:
        print(f"  tracing {gx.size} rays ({size}x{size} x{n}^2)...", flush=True)
    origins, dirs = cam.rays(gx, gy)
    res = P.trace(origins, dirs, P.TraceConfig())

    # ---- disk ------------------------------------------------------------
    hit_r = res['hit_r']
    hit_phi = res['hit_phi']
    hit_dir = res['hit_dir']
    hit_t = res['hit_t']

    # Light-travel delay: a parcel seen now emitted dt earlier, so the texture
    # label is psi = phi - Omega*(T - dt) = phi - Omega*T + Omega*dt.
    t_ref = np.nanmin(hit_t) if np.isfinite(hit_t).any() else 0.0
    dt = np.where(np.isfinite(hit_t), hit_t - t_ref, 0.0)

    rgb_ss = np.zeros(shape_ss + (3,), dtype=np.float64)

    # feed overlay in disk (r, psi) space, shared with the firmware model
    overlay = None
    lobes = []
    if sensors != 'off':
        lobes = F.demo_lobes(lamp_deg, lamp_width, zones)
        overlay = F.build_overlay(lobes, phase=phase)

    for k in range(hit_r.shape[1] - 1, -1, -1):     # far slot first, near last
        valid = np.isfinite(hit_r[:, k])
        if not valid.any():
            continue
        r = hit_r[valid, k]
        phi = hit_phi[valid, k]
        d = hit_dir[valid, k]
        om = P.kepler_omega(r)
        psi = phi - om * phase + om * dt[valid, k]

        g = P.g_factor(r, phi, d)
        tn = P.temperature_profile(r)
        turb = P.turbulence_field(r, psi, seed=seed)
        x = g * tn * (P.TURB_BIAS + P.TURB_GAIN * turb)

        if overlay is not None:
            x = x + F.sample_overlay(overlay, r, psi)

        lum = P.tone_map(x ** 4)
        chroma = P.saturate(P.blackbody_rgb(x * P.T_PEAK))
        col = chroma * lum[:, None]

        # the disk is optically thick: the nearer slot overwrites the farther
        flat = rgb_ss.reshape(-1, 3)
        flat[np.nonzero(valid)[0]] = col

    # ---- starfield -------------------------------------------------------
    any_disk = np.isfinite(hit_r).any(axis=1)
    sky_valid = res['escaped'] & ~any_disk
    # angular pitch of an *output* pixel: the star splat width is specified in
    # output pixels, and a splat narrower than one would be averaged away by
    # the supersample downsample
    px_ang = 2.0 * np.arcsin(cam.half_width / cam.cam_r) / size
    if verbose:
        print("  splatting stars...", flush=True)
    stars = P.render_starfield(res['sky_dir'], sky_valid, shape_ss, px_ang,
                               seed=star_seed)
    rgb_ss += stars

    # ---- screen-space entry glow ----------------------------------------
    if lobes:
        rgb_ss += F.entry_glow(gx, gy, lobes, cam.half_width)

    # ---- downsample ------------------------------------------------------
    if n > 1:
        rgb = rgb_ss.reshape(size, n, size, n, 3).mean(axis=(1, 3))
    else:
        rgb = rgb_ss

    if bloom:
        rgb = P.apply_bloom(rgb)

    return np.clip(rgb, 0.0, None) ** P.GAMMA


def save_png(path, rgb01):
    from PIL import Image
    img = (np.clip(rgb01, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    Image.fromarray(img).save(path)
    print(f"  wrote {path}  ({img.shape[1]}x{img.shape[0]})")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--size', type=int, default=480)
    ap.add_argument('--supersample', type=int, default=2)
    ap.add_argument('--phase', type=float, default=0.0,
                    help='disk rotation phase in geometric time units')
    ap.add_argument('--seed', type=int, default=1234, help='turbulence seed')
    ap.add_argument('--star-seed', type=int, default=7)
    ap.add_argument('--inclination', type=float, default=P.INCLINATION)
    ap.add_argument('--sensors', choices=['off', 'demo'], default='off')
    ap.add_argument('--lamp', type=float, default=45.0,
                    help='demo lamp bezel angle in degrees, 0 = top, clockwise')
    ap.add_argument('--lamp-width', type=float, default=22.0)
    ap.add_argument('--zones', type=int, default=20)
    ap.add_argument('--fast', action='store_true',
                    help='240px, no supersampling, no bloom')
    ap.add_argument('--no-bloom', dest='bloom', action='store_false', default=True)
    ap.add_argument('--rgb565', action='store_true',
                    help='quantise through RGB565 + Bayer dither, as the panel does')
    ap.add_argument('--out', default='bh_preview.png')
    a = ap.parse_args(argv)

    if a.fast:
        a.size, a.supersample, a.bloom = 240, 1, False

    print(f"rendering {a.size}x{a.size} inclination={a.inclination} "
          f"sensors={a.sensors}")
    rgb = render(size=a.size, supersample=a.supersample, phase=a.phase,
                 seed=a.seed, star_seed=a.star_seed, bloom=a.bloom,
                 sensors=a.sensors, lamp_deg=a.lamp, lamp_width=a.lamp_width,
                 zones=a.zones, inclination=a.inclination)

    if a.rgb565:
        rgb = P.rgb565_to_rgb8(P.to_rgb565(rgb)).astype(np.float64) / 255.0

    save_png(a.out, rgb)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
