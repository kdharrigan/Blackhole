#!/usr/bin/env python3
"""
preview.py -- render PNGs from the exact binary LUTs the firmware runs on.

This is a bit-faithful software model of src/bh_render.cpp + src/bh_blit.cpp:
same uint8 arithmetic, same wraparound, same ramp, same Bayer dither.  If a
frame looks wrong here it will look wrong on the panel, and vice versa -- which
is the whole point.  Never debug the physics on-device.

Usage:
    python3 tools/preview.py                          # one frame, 480x480
    python3 tools/preview.py --t 3000 --lamp 45       # animated + fed
    python3 tools/preview.py --frames 8 --out anim     # anim_000.png ...
    python3 tools/preview.py --native                 # 240x240, no upscale
"""

import argparse
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bh_physics as P
import bh_feed as F

# Below this the bezel glow is left as sky, so faint glow does not erase stars.
GLOW_MIN_INDEX = 8

# Same quantised gaussian bh_feed.cpp builds: exp(-x^2/2) sampled in
# eighths of a sigma out to 4 sigma.
GAUSS = np.rint(255.0 * np.exp(-0.5 * (np.arange(33) / 8.0) ** 2)).astype(np.int32)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS = os.path.join(ROOT, 'assets')
META = os.path.join(ROOT, 'src', 'bh_meta.h')


# ==========================================================================
# Asset loading
# ==========================================================================

def load_meta(path=META):
    txt = open(path).read()
    meta = {}
    for m in re.finditer(r'^#define\s+(BH_\w+)\s+(.+?)\s*$', txt, re.M):
        k, v = m.group(1), m.group(2).strip()
        if v.startswith('"'):
            meta[k] = v.strip('"')
        else:
            meta[k] = float(v.rstrip('uf')) if ('.' in v or 'f' in v) else int(v.rstrip('u'))
    om = re.search(r'bh_omega_q\[256\]\s*=\s*\{(.*?)\};', txt, re.S)
    meta['omega_q'] = np.array([int(x.strip().rstrip('u'))
                                for x in om.group(1).replace('\n', '').split(',')
                                if x.strip()], dtype=np.uint64)
    assert meta['omega_q'].size == 256, meta['omega_q'].size
    return meta


class Assets:
    def __init__(self, meta):
        w, h = int(meta['BH_RENDER_W']), int(meta['BH_RENDER_H'])
        self.meta = meta
        self.w, self.h = w, h
        self.ray = np.fromfile(os.path.join(ASSETS, 'bh_ray.bin'),
                               np.uint8).reshape(h, w, int(meta['BH_RAY_STRIDE']))
        self.sky = np.fromfile(os.path.join(ASSETS, 'bh_sky.bin'), np.uint16).reshape(h, w)
        self.screen = np.fromfile(os.path.join(ASSETS, 'bh_screen.bin'), np.uint16).reshape(h, w)
        n = int(meta['BH_TURB_N'])
        self.turb = np.fromfile(os.path.join(ASSETS, 'bh_turb.bin'), np.uint8).reshape(n, n)
        self.ramp = np.fromfile(os.path.join(ASSETS, 'bh_ramp.bin'), np.uint8).reshape(-1, 3)
        self.traj = np.fromfile(os.path.join(ASSETS, 'bh_traj.bin'), np.uint8).reshape(
            int(meta['BH_N_TRAJ']), int(meta['BH_TRAJ_ROWS']), 3)
        self.snd = np.fromfile(os.path.join(ASSETS, 'bh_snd.bin'),
                               np.uint8).reshape(h, w, 2)
        self.snd_front = np.fromfile(os.path.join(ASSETS, 'bh_snd_front.bin'), np.uint8)
        self.snd_ramp = np.fromfile(os.path.join(ASSETS, 'bh_snd_ramp.bin'),
                                    np.uint8).reshape(-1, 3)
        # (n_stars, steps, 8) -- the bake holds a population of paths and the
        # firmware draws one per event.
        self.star = np.fromfile(os.path.join(ASSETS, 'bh_star.bin'),
                                np.uint8).reshape(int(meta['BH_STAR_COUNT']),
                                                  int(meta['BH_STAR_STEPS']), 8)


# ==========================================================================
# Firmware model
# ==========================================================================

def phase_table(meta, t_ms):
    """Exactly what bh_render_phase() computes: a uint32 accumulator per LUT
    radius, of which bits 16..23 become the u8 phase, negated."""
    acc = (np.uint64(int(t_ms)) * meta['omega_q']) & np.uint64(0xFFFFFFFF)
    return ((-((acc >> np.uint64(16)) & np.uint64(0xFF))) & np.uint64(0xFF)).astype(np.uint8)


def build_overlay_u8(assets, lobes, t_ms, meta):
    """Play the baked fan stamps into the u8 overlay, exactly as the firmware
    does (see bh_feed_deposit)."""
    nr, npz = int(meta['BH_OVERLAY_NR']), int(meta['BH_OVERLAY_NPHI'])
    ov = np.zeros((nr, npz), dtype=np.int32)
    if not lobes:
        return ov.astype(np.uint8)

    n_traj = int(meta['BH_N_TRAJ'])
    ph = phase_table(meta, t_ms)
    # LUT radius index at the centre of each overlay row (row = r0 >> 2)
    r0_of_row = np.minimum(np.arange(nr) * 4 + 2, 254)

    for lobe in lobes:
        ti = int(round(lobe.theta % (2 * np.pi) / (2 * np.pi) * n_traj)) % n_traj
        stamp = assets.traj[ti]
        for row in range(nr):
            rel, sig, amp = int(stamp[row, 0]), int(stamp[row, 1]), int(stamp[row, 2])
            if amp == 0:
                continue
            a = (int(round(amp * lobe.weight)) * int(meta['BH_FEED_GAIN_Q8'])) >> 8
            if a <= 0:
                continue
            # physical azimuth -> gas label: subtract Omega*t (the phase table
            # is already negated, so this is an add in u8 space)
            centre_u8 = (rel + int(ph[r0_of_row[row]])) & 0xFF
            centre = (centre_u8 >> 1) % npz          # u8 azimuth -> overlay bin
            # mirror bh_feed.cpp exactly: 33-entry gaussian in eighths of
            # sigma, integer span, saturating adds
            span = min((sig * 5) // 2, npz // 2)
            for j in range(-span, span + 1):
                k = (abs(j) * 8) // sig
                if k > 32:
                    continue
                add = (a * GAUSS[k]) >> 8
                if not add:
                    continue
                idx_b = (centre + j) % npz
                ov[row, idx_b] = min(255, ov[row, idx_b] + add)

    return np.clip(ov, 0, 255).astype(np.uint8)


def glow_tables(lobes, meta):
    """Per-frame 256-entry angle and radius tables for the bezel entry glow."""
    ga = np.zeros(256, dtype=np.int32)
    gr = np.zeros(256, dtype=np.int32)
    if not lobes:
        return ga.astype(np.uint8), gr.astype(np.uint8)
    ang = 2 * np.pi * np.arange(256) / 256.0
    for lobe in lobes:
        c = np.clip(np.cos(ang - lobe.theta), 0.0, None)
        c2 = c * c; c4 = c2 * c2; c8 = c4 * c4
        cone = c8 * c4 * c2                       # cos^14, as bh_feed.cpp does it
        ga += np.rint(255.0 * cone * lobe.weight).astype(np.int32)
    rad = np.arange(256) / 255.0 * np.sqrt(2.0)      # in half-width units
    gr = np.rint(255.0 * np.clip((rad - 0.45) / 0.55, 0, 1) ** 2).astype(np.int32)
    return np.clip(ga, 0, 255).astype(np.uint8), np.clip(gr, 0, 255).astype(np.uint8)


def render_acoustic(assets, meta, t_ms=0, snd_gain=256):
    """The acoustic layer, arithmetically identical to bh_render_acoustic().

    One u8 add marches the wavefronts inward, exactly as the disk's phase table
    turns the gas.  Returns a (h, w) uint8 where bit 7 is the tint and bits 0..6
    the intensity, so the byte indexes bh_snd_ramp directly.
    """
    if snd_gain <= 0:
        return np.zeros(assets.snd.shape[:2], dtype=np.uint8)
    period = int(meta['BH_SND_PERIOD_MS'])
    # Integer division, TRUNCATING, because that is what the C does:
    #     tph = (uint8_t)(((uint64_t)t_ms * 256u) / BH_SND_PERIOD_MS)
    # Rounding here instead put the whole wavefront pattern one phase step
    # ahead of the panel for about three timestamps in four.  Every acoustic
    # case in compare_host.py happened to sit on a time where truncation and
    # rounding agree, which is why it went unnoticed.
    tphase = ((int(t_ms) * 256) // period) & 0xFF
    ph = (assets.snd[:, :, 0].astype(np.int32) + tphase) & 0xFF
    f = assets.snd_front[ph].astype(np.int32)
    a = assets.snd[:, :, 1].astype(np.int32)
    v = ((a & 0x7F) * f) >> 8
    v = (v * int(snd_gain)) >> 8
    v = np.clip(v, 0, 127)
    return np.where(v > 0, v | (a & 0x80), 0).astype(np.uint8)


def render_indices(assets, meta, t_ms=0, lobes=None, gain_num=256):
    """The per-pixel inner loop, vectorised but arithmetically identical to the
    C version: u8 adds that wrap, one 8x8->8 multiply, two shifts, one clamp.

    Returns a (h, w) uint8 index buffer; 0 means "no disk, show the sky".
    """
    ray = assets.ray
    ph = phase_table(meta, t_ms)
    turb_n = int(meta['BH_TURB_N'])
    npz = int(meta['BH_OVERLAY_NPHI'])

    overlay = build_overlay_u8(assets, lobes or [], t_ms, meta)
    ga, gr = glow_tables(lobes or [], meta)
    have_glow = bool(lobes)
    sa = (assets.screen >> 8).astype(np.uint8)
    sr = (assets.screen & 0xFF).astype(np.uint8)

    # Bezel entry glow, evaluated for every pixel.  It has to reach the sky
    # pixels at the frame edge -- that is the whole point of it -- so it cannot
    # live inside the disk-hit branch.
    if have_glow:
        glow = ((ga[sa].astype(np.int32) * gr[sr].astype(np.int32)) >> 8)
        glow = (glow * int(meta['BH_GLOW_GAIN_Q8'])) >> 8
        # The glow follows the software gain like everything else -- it dims
        # with the screensaver fade and brightens with the accretion rate.
        if gain_num != 256:
            glow = (glow * gain_num) >> 8
    else:
        glow = None

    idx = np.zeros(ray.shape[:2], dtype=np.uint8)
    for slot in range(int(meta['BH_HIT_SLOTS']) - 1, -1, -1):  # near slot last
        r0 = ray[:, :, slot * 3 + 0]
        phi0 = ray[:, :, slot * 3 + 1]
        g0 = ray[:, :, slot * 3 + 2]
        hit = r0 != int(meta['BH_R_MISS'])
        if not hit.any():
            continue

        rq = r0[hit].astype(np.int32)
        p = ((phi0[hit].astype(np.int32) + ph[rq].astype(np.int32)) & 0xFF)
        t = assets.turb[np.minimum(rq, turb_n - 1), p].astype(np.int32)
        x = (g0[hit].astype(np.int32) * t) >> 8
        # global software gain, used for the fade-in/out (Phase 5)
        if gain_num != 256:
            x = (x * gain_num) >> 8
        x = x + overlay[rq >> 2, (p >> 1) % npz].astype(np.int32)
        if glow is not None:
            x = x + glow[hit]
        x = np.clip(x, 1, 255)               # >=1: a disk pixel is never "sky"
        idx[hit] = x.astype(np.uint8)

    if glow is not None:
        # On sky pixels the glow becomes the index itself.  The threshold keeps
        # a barely-there glow from blanking the starfield: below it the pixel
        # stays sky and the stars survive.
        bare = (idx == 0) & (glow >= GLOW_MIN_INDEX)
        idx[bare] = np.clip(glow[bare], 1, 255).astype(np.uint8)
    return idx


def _rgb565_to_888(packed):
    """Shift-replicate expansion, the same one bh_blit.cpp uses."""
    r = (packed >> 11) & 0x1F
    g = (packed >> 5) & 0x3F
    b = packed & 0x1F
    return np.stack([(r << 3) | (r >> 2),
                     (g << 2) | (g >> 4),
                     (b << 3) | (b >> 2)], axis=-1).astype(np.int32)


_C_SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                      'src', 'bh_star.cpp')
_c_cache = {}


def _c_table(name):
    """Pull a constant table straight out of src/bh_star.cpp.

    Copying the numbers here instead would be one more thing that can silently
    drift; reading them means the preview cannot disagree with the firmware
    about what a star looks like even in principle."""
    if name not in _c_cache:
        src = open(_C_SRC).read()
        i = src.index(name + '[')
        body = src[src.index('{', i) + 1:src.index('}', i)]
        _c_cache[name] = np.array([int(v) for v in body.replace('\n', ' ').split(',')
                                   if v.strip()], dtype=np.int32)
    return _c_cache[name]


def _lerp_step(star, q):
    """Model set_step_q8(): the interpolated position along the baked path.

    q is in 1/256ths of a step.  The firmware interpolates because the path is
    192 discrete steps and the approach is long enough that showing them raw
    makes the images hop."""
    n = star.shape[0]
    q = min(max(int(q), 0), (n - 1) * 256)
    i, f = q >> 8, q & 0xFF
    a, b = star[i].astype(np.int32), star[min(i + 1, n - 1)].astype(np.int32)
    o = np.zeros(8, dtype=np.int32)
    for j in range(2):
        pb, nb_ = a[j * 4 + 3], b[j * 4 + 3]
        src = b if not pb else (a if not nb_ else None)
        for c in range(3):
            if src is not None:
                o[j * 4 + c] = src[j * 4 + c]
            elif c == 1:                      # the angle wraps
                d = int(np.int8(np.uint8(b[j * 4 + 1] - a[j * 4 + 1])))
                o[j * 4 + 1] = np.uint8(a[j * 4 + 1] + ((d * f) >> 8))
            else:
                o[j * 4 + c] = np.uint8(a[j * 4 + c] +
                                        (((b[j * 4 + c] - a[j * 4 + c]) * f) >> 8))
        o[j * 4 + 3] = np.uint8(pb + (((nb_ - pb) * f) >> 8))
    return o


def splat_star(assets, idx, star_q, flash=0, gain_num=256, star_i=0):
    """Model bh_star_splat(): the tidal-disruption images drawn into the index
    buffer, additively and saturating, exactly as the firmware does.

    Every operation below is integer, in the same order and the same widths as
    src/bh_star.cpp, which is what makes the comparison bit-for-bit."""
    h, w = idx.shape
    path = assets.star[star_i % assets.star.shape[0]]
    # star_q None models s_cur == nullptr: during the disruption the firmware
    # stops drawing the lensed images entirely and shows only the expanding
    # flash.  Substituting the last step here instead -- which this did -- put a
    # ring on screen through the whole disruption that the device never draws.
    step = None if star_q is None else _lerp_step(path, star_q)
    out = idx.astype(np.int32)

    prof = _c_table('kProfile')
    ksin = _c_table('kSin')
    PHALF = (prof.size - 1) // 2
    # ramp_white(): the ramp's brightest entry, by the same Q8 luminance the
    # firmware uses.  The star saturates there rather than at index 255, which
    # is the disk's blueshift colour and darker besides.
    r8 = assets.ramp.astype(np.int32)
    white = int(np.argmax(54 * r8[:, 0] + 183 * r8[:, 1] + 19 * r8[:, 2]))

    def sin_q15(ang):
        a = ang.astype(np.int64) & 0xFFFF
        i, f = (a >> 8).astype(np.int32), (a & 0xFF).astype(np.int32)
        return ksin[i] + (((ksin[i + 1] - ksin[i]) * f) >> 8)

    def arc(rad, a8, span8, amp):
        if amp <= 0 or rad <= 0:
            return
        centre = a8 << 8
        half = (span8 * 257) >> 1
        n = int(np.clip((rad * half) >> 11, 3, 4096))
        i = np.arange(n, dtype=np.int64)
        ang = centre - half + (2 * half * i) // (n - 1)
        t = ((2 * 32768 * i) // (n - 1)) - 32768
        u2 = (t * t) >> 15
        end = 255 - ((255 * ((u2 * u2) >> 15)) >> 15)
        ca, sa = sin_q15(ang + 16384), sin_q15(ang)
        for k in range(-PHALF, PHALF + 1):
            xs = (w // 2 + (((rad + k) * ca + 16384) >> 15)).astype(int)
            ys = (h // 2 + (((rad + k) * sa + 16384) >> 15)).astype(int)
            ok = (ys >= 0) & (ys < h) & (xs >= 0) & (xs < w)
            # np.add.at accumulates in place like the C loop does, so the cap
            # has to be applied per write, not once at the end.
            for y_, x_, e_ in zip(ys[ok], xs[ok], end[ok]):
                base = out[y_, x_]
                v = base + ((amp * prof[k + PHALF] * e_) >> 16)
                cap = base if base > white else white
                out[y_, x_] = cap if v > cap else v

    def amp(b):
        return (b * gain_num) >> 8

    if gain_num == 0:
        return idx
    if step is not None:
        for i in range(2):
            arc(int(step[i * 4]), int(step[i * 4 + 1]),
                int(step[i * 4 + 2]), amp(int(step[i * 4 + 3])))
    if flash:
        e = path[-1]
        arc(int(e[0]), int(e[1]), min(255, int(e[2]) + (255 - flash) // 4),
            amp(flash))
    return np.clip(out, 0, 255).astype(np.uint8)



def _smooth_upscale(idx):
    """Model blit_smooth(): the index interpolated at the 2x half-pixel offsets.

    Weights 9:3:3:1, integer, same order as the C.  A pixel with any sky
    neighbour keeps its own value -- blending toward zero at the disk's edge
    would drag it into the ramp's dead toe and eat the starfield there."""
    h, w = idx.shape
    c = idx.astype(np.int32)
    up = np.vstack([c[:1], c[:-1]])
    dn = np.vstack([c[1:], c[-1:]])
    lt = np.hstack([c[:, :1], c[:, :-1]])
    rt = np.hstack([c[:, 1:], c[:, -1:]])
    out = np.zeros((h * 2, w * 2), np.int32)
    for dy in (0, 1):
        v = dn if dy else up
        vl = np.hstack([v[:, :1], v[:, :-1]])
        vr = np.hstack([v[:, 1:], v[:, -1:]])
        base = (c << 3) + c + (v << 1) + v
        for dx in (0, 1):
            nx, nd = (rt, vr) if dx else (lt, vl)
            blend = (base + (nx << 1) + nx + nd) >> 4
            keep = (nx == 0) | (v == 0) | (nd == 0)
            out[dy::2, dx::2] = np.where(c == 0, 0, np.where(keep, c, blend))
    return out.astype(np.uint8)


def blit(assets, idx, snd=None, upscale=2, dither=True, dither_offset=(0, 0),
         smooth=False):
    """2x upscale + ordered Bayer dither into RGB565, mirroring bh_blit.cpp.

    The dither is evaluated at *destination* resolution, which is why the
    internal buffer holds ramp indices rather than pre-quantised RGB565.
    """
    h, w = idx.shape
    H, W = h * upscale, w * upscale
    if smooth and upscale == 2:
        src = _smooth_upscale(idx)
    else:
        src = np.repeat(np.repeat(idx, upscale, axis=0), upscale, axis=1)
    sky = np.repeat(np.repeat(assets.sky, upscale, axis=0), upscale, axis=1)
    snd_up = (np.repeat(np.repeat(snd, upscale, axis=0), upscale, axis=1)
              if snd is not None else None)

    rgb = assets.ramp[src].astype(np.int32)                 # RGB888 from the ramp
    if snd_up is not None:
        # The sound field is mostly OUTSIDE the disk, so it has to composite
        # over the sky too -- which means unpacking the baked RGB565 sky rather
        # than blitting it straight through.
        lit = snd_up != 0
        if lit.any():
            base = np.where((src == 0)[:, :, None], _rgb565_to_888(sky), rgb)
            rgb = np.where(lit[:, :, None],
                           base + assets.snd_ramp[snd_up].astype(np.int32), rgb)
    yy, xx = np.mgrid[0:H, 0:W]
    if dither:
        b = P.BAYER4[(yy + dither_offset[1]) & 3,
                     (xx + dither_offset[0]) & 3].astype(np.int32)
        # positive offset before truncation -- see the note in bh_blit.cpp
        rgb = rgb + np.stack([b >> 1, b >> 2, b >> 1], axis=-1)
    rgb = np.clip(rgb, 0, 255).astype(np.int32)
    out = ((rgb[:, :, 0] >> 3) << 11) | ((rgb[:, :, 1] >> 2) << 5) | (rgb[:, :, 2] >> 3)

    is_sky = src == 0
    if snd_up is not None:
        is_sky = is_sky & (snd_up == 0)
    out = np.where(is_sky, sky, out).astype(np.uint16)
    return out


def render_frame(assets, meta, t_ms=0, lobes=None, upscale=2, gain_num=256,
                 dither=True, frame=0, snd_gain=0, star=None, star_flash=0,
                 star_i=0, smooth=False):
    """star is the position along the tidal-disruption path in 1/256ths of a
    baked step -- the same units the firmware's set_step_q8() takes."""
    idx = render_indices(assets, meta, t_ms, lobes, gain_num)
    if star is not None or star_flash:
        idx = splat_star(assets, idx, star, star_flash, gain_num, star_i)
    snd = render_acoustic(assets, meta, t_ms, snd_gain) if snd_gain else None
    off = (frame & 3, (frame * 3) & 3)      # animate the dither matrix offset
    return blit(assets, idx, snd, upscale, dither, off, smooth)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--t', type=float, default=0.0, help='animation time in ms')
    ap.add_argument('--frames', type=int, default=1)
    ap.add_argument('--dt', type=float, default=200.0, help='ms between frames')
    ap.add_argument('--lamp', type=float, default=None,
                    help='bezel angle of a demo lamp, degrees (0 = top, clockwise)')
    ap.add_argument('--lamp-width', type=float, default=22.0)
    ap.add_argument('--zones', type=int, default=F.RING_ZONES)
    ap.add_argument('--gain', type=float, default=1.0, help='global fade gain 0..1')
    ap.add_argument('--star', type=float, default=None,
                    help='tidal disruption path position, 0..1')
    ap.add_argument('--star-i', type=int, default=0,
                    help='which of the baked star paths')
    ap.add_argument('--sound', type=float, default=0.0,
                    help='acoustic layer level 0..1 (what the mic drives)')
    ap.add_argument('--native', action='store_true', help='240x240, no upscale')
    ap.add_argument('--no-dither', dest='dither', action='store_false', default=True)
    ap.add_argument('--gif', default=None,
                    help='write an animated GIF instead of stills; implies '
                         '--frames if not given')
    ap.add_argument('--fps', type=float, default=12.5,
                    help='playback rate of the GIF (the --dt spacing is what '
                         'sets how fast the disk appears to turn)')
    ap.add_argument('--out', default='bh_preview_lut.png')
    a = ap.parse_args(argv)

    meta = load_meta()
    assets = Assets(meta)
    print(f"LUT {meta['BH_RENDER_W']}x{meta['BH_RENDER_H']} hash {meta['BH_LUT_HASH']}")

    lobes = F.demo_lobes(a.lamp, a.lamp_width, a.zones) if a.lamp is not None else []
    if lobes:
        print("  lobes:", lobes)

    from PIL import Image

    if a.gif:
        if a.frames <= 1:
            a.frames = 48
        imgs = []
        for i in range(a.frames):
            t = a.t + i * a.dt
            packed = render_frame(assets, meta, t, lobes,
                                  upscale=1 if a.native else 2,
                                  gain_num=int(round(np.clip(a.gain, 0, 1) * 256)),
                                  dither=a.dither, frame=i,
                                  snd_gain=int(round(np.clip(a.sound, 0, 1) * 256)))
            imgs.append(Image.fromarray(P.rgb565_to_rgb8(packed)))
        imgs[0].save(a.gif, save_all=True, append_images=imgs[1:],
                     duration=int(1000.0 / a.fps), loop=0, optimize=True)
        span = a.frames * a.dt
        print(f"  wrote {a.gif}  {a.frames} frames, {a.dt:.0f} ms apart "
              f"({span/1000.0:.1f} s of disk time)")
        return 0

    for i in range(a.frames):
        t = a.t + i * a.dt
        packed = render_frame(assets, meta, t, lobes,
                              upscale=1 if a.native else 2,
                              gain_num=int(round(np.clip(a.gain, 0, 1) * 256)),
                              dither=a.dither, frame=i,
                              snd_gain=int(round(np.clip(a.sound, 0, 1) * 256)),
                              star_i=a.star_i,
                              star=(None if a.star is None else
                                    int(a.star * (assets.star.shape[1] - 1) * 256)))
        img = P.rgb565_to_rgb8(packed)
        name = a.out if a.frames == 1 else f"{os.path.splitext(a.out)[0]}_{i:03d}.png"
        Image.fromarray(img).save(name)
        print(f"  wrote {name}  t={t:.0f}ms")
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
