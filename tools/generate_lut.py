#!/usr/bin/env python3
"""
generate_lut.py -- bake the geodesics into flash-resident lookup tables.

Schwarzschild spacetime is static: the ray that lands on pixel (x, y) hits the
same disk radius and azimuth forever.  So we trace every ray once, here,
offline, and store what it hit.  At runtime the animation is one add and one
multiply per pixel (see src/bh_render.cpp).

Outputs (assets/):
    bh_ray.bin      W*H*6   r0,phi0,gain0, r1,phi1,gain1   (bh_ray_t)
    bh_sky.bin      W*H*2   lensed sky colour, RGB565      (bh_sky_t)
    bh_screen.bin   W*H*2   packed screen (angle, radius) for the entry glow
    bh_turb.bin     256*256 azimuthal turbulence, u8
    bh_ramp.bin     256*3   shading ramp, RGB888
    bh_traj.bin     N*64*3  stream fan stamps (phi, width, amp) per radial row
    src/bh_meta.h           dimensions, constants, omega table, content hash

Usage:
    python3 tools/generate_lut.py                 # full bake
    python3 tools/generate_lut.py --w 160 --h 160 # smaller render grid
    python3 tools/generate_lut.py --ss 1 --quick  # fast, for pipeline testing
"""

import argparse
import hashlib
import os
import struct
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bh_physics as P
import bh_feed as F

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS = os.path.join(ROOT, 'assets')
SRC = os.path.join(ROOT, 'src')

R_MISS = 255            # sentinel in the r field
TURB_N = 256
RAMP_N = 256
N_TRAJ = 24             # stream fan stamps, one per 15 deg of bezel angle
TRAJ_ROWS = F.OVERLAY_NR


# ==========================================================================
# Quantisation helpers
# ==========================================================================

def q_radius(r):
    """Disk radius -> 0..254 over [DISK_R_IN, DISK_R_OUT].  255 means miss."""
    t = (np.asarray(r) - P.DISK_R_IN) / (P.DISK_R_OUT - P.DISK_R_IN)
    return np.clip(np.round(t * 254.0), 0, 254).astype(np.uint8)


def deq_radius(q):
    return P.DISK_R_IN + (P.DISK_R_OUT - P.DISK_R_IN) * (np.asarray(q, np.float64) / 254.0)


def q_azimuth(phi):
    """Azimuth -> 0..255 over 0..2pi, wrapping."""
    return (np.round(np.asarray(phi) / (2.0 * np.pi) * 256.0).astype(np.int64) & 0xFF
            ).astype(np.uint8)


# ==========================================================================
# The shading ramp
# ==========================================================================

def shading_x_max():
    """max over the disk of g*Tn, i.e. the brightest possible pre-turbulence
    shading variable.  Sets the scale of the gain field and the ramp."""
    r = np.linspace(P.DISK_R_IN + 1e-6, P.DISK_R_OUT, 20000)
    beta = P.orbital_beta(r)
    gamma = 1.0 / np.sqrt(1.0 - beta ** 2)
    g_max = np.sqrt(1.0 - 1.0 / r) / (gamma * (1.0 - beta))   # fully approaching
    return float(np.max(g_max * P.temperature_profile(r)))


def build_ramp(ramp_x_max, n=RAMP_N):
    """RGB888 ramp indexed by the shading variable x = g * Tn * turb.

    The index the firmware computes is
        i = (gain * turb) >> 8
          = (255*(g*Tn)/x_max  *  255*(f/f_max)) >> 8
          ~= 254 * (g*Tn*f) / (x_max * f_max)
    so the ramp domain must be x_max * f_max -- the turbulence headroom is part
    of it.  Getting this wrong renders the whole disk a factor f_max too dim.

    This single table carries the whole look: the blackbody colour shift with
    Doppler+gravitational g (sec.12: g^3 B_{nu/g}(T) = B_nu(gT), so the colour
    is just ramp[g*T]), the g^4 beaming intensity, the tone map, the saturation
    boost and the final gamma.  512 bytes* of flash replaces every float in the
    per-pixel path.  (*768 B at RGB888.)
    """
    i = np.arange(n)
    x = ramp_x_max * i / 254.0      # 254 = max value of (255*255)>>8
    lum = P.tone_map(x ** 4)
    chroma = P.saturate(P.blackbody_rgb(np.maximum(x, 1e-6) * P.T_PEAK))
    rgb = np.clip(chroma * lum[:, None], 0.0, 1.0) ** P.GAMMA
    rgb[0] = 0.0
    return np.round(rgb * 255.0).astype(np.uint8)


# ==========================================================================
# Ray bake
# ==========================================================================

def _trace_block(cam, sx, sy, cfg):
    o, d = cam.rays(sx, sy)
    return P.trace(o, d, cfg)


def bake_rays(w, h, ss, ring_ss, x_max, star_seed, hit_slots=1, verbose=True):
    """Trace the render grid and reduce each pixel to a bh_ray_t + sky colour.

    Sub-sampling is *coverage weighted*: a pixel where only part of the area
    lands on the disk keeps a representative (r, phi) but has its gain scaled
    by the covered fraction.  Because gain is a scalar this is exact area
    averaging for brightness, and it is what stops the photon ring rendering
    dotted and the disk's outer edge speckling -- the two aliasing failures
    called out in PLAN_2 sec.5.
    """
    cam = P.Camera()
    # Reuse the very same trace for the acoustic slab: the rays are already
    # being integrated, so the sound field costs no extra geodesics.
    npl = cam.pos / np.linalg.norm(cam.pos)      # view axis
    mic = -cam.up                                # screen-down = the mic side
    cfg = P.TraceConfig(acoustic=dict(npl=npl, down=mic))

    ray = np.zeros((h, w, 3 * hit_slots), dtype=np.uint8)
    for sl in range(hit_slots):
        ray[:, :, sl * 3] = R_MISS
    sky = np.zeros((h, w, 3), dtype=np.float64)
    snd_out = np.zeros(h * w)
    snd_in = np.zeros(h * w)
    snd_rho = np.zeros(h * w)

    # per-pixel sub-sample counts: extra effort in the photon-ring annulus
    px = (np.arange(w) + 0.5) / w * 2.0 - 1.0
    py = 1.0 - (np.arange(h) + 0.5) / h * 2.0
    bx, by = np.meshgrid(px * cam.half_width, py * cam.half_width)
    b = np.hypot(bx, by)
    annulus = (b > 0.80 * P.B_CRIT) & (b < 1.90 * P.B_CRIT)

    # One extra single-sample trace of the whole grid, purely to build the
    # escape map the star bake inverts.  Cheap next to the supersampled pass.
    star_map = None

    groups = [(ss, ~annulus), (ring_ss, annulus)]
    px_ang = 2.0 * np.arcsin(cam.half_width / cam.cam_r) / w
    stars = P.make_stars(seed=star_seed)

    for s, mask in groups:
        idx = np.nonzero(mask.ravel())[0]
        if idx.size == 0:
            continue
        if verbose:
            print(f"  tracing {idx.size} px at {s}x{s} "
                  f"= {idx.size * s * s} rays", flush=True)

        # sub-sample offsets on a regular grid inside the pixel
        off = (np.arange(s) + 0.5) / s - 0.5
        ox, oy = np.meshgrid(off, off)
        dx = ox.ravel() * (2.0 / w) * cam.half_width
        dy = -oy.ravel() * (2.0 / h) * cam.half_width

        n_sub = s * s
        acc_sky = np.zeros((idx.size, 3))
        acc_so = np.zeros(idx.size)
        acc_si = np.zeros(idx.size)
        acc_sr = np.zeros(idx.size)
        sub_r = np.full((idx.size, n_sub, 2), np.nan)
        sub_phi = np.full((idx.size, n_sub, 2), np.nan)
        sub_x = np.full((idx.size, n_sub, 2), np.nan)
        sub_dt = np.zeros((idx.size, n_sub, 2))

        base_x = bx.ravel()[idx]
        base_y = by.ravel()[idx]

        for k in range(n_sub):
            t0 = time.time()
            res = _trace_block(cam, base_x + dx[k], base_y + dy[k], cfg)
            if k == 0:
                if star_map is None:
                    star_map = (np.zeros((h * w, 3)), np.zeros(h * w, dtype=bool))
                sd, ev = star_map
                sd[idx] = res['sky_dir']
                ev[idx] = res['escaped'] & ~np.isfinite(res['hit_r']).any(axis=1)
            for slot in range(2):
                v = np.isfinite(res['hit_r'][:, slot])
                if not v.any():
                    continue
                r = res['hit_r'][v, slot]
                phi = res['hit_phi'][v, slot]
                d = res['hit_dir'][v, slot]
                sub_r[v, k, slot] = r
                sub_phi[v, k, slot] = phi
                sub_x[v, k, slot] = P.g_factor(r, phi, d) * P.temperature_profile(r)
                sub_dt[v, k, slot] = res['hit_t'][v, slot]

            acc_so += res['snd_out']
            acc_si += res['snd_in']
            acc_sr += res['snd_rho'] * (res['snd_out'] + res['snd_in'])

            any_disk = np.isfinite(res['hit_r']).any(axis=1)
            sky_valid = res['escaped'] & ~any_disk
            acc_sky += P.render_starfield(res['sky_dir'], sky_valid,
                                          (idx.size,), px_ang, stars=stars)
            if verbose:
                print(f"    sub {k + 1}/{n_sub}  {time.time() - t0:.1f}s", flush=True)

        acc_sky /= n_sub
        tot = acc_so + acc_si
        snd_out[idx] = acc_so / n_sub
        snd_in[idx] = acc_si / n_sub
        snd_rho[idx] = np.where(tot > 1e-12, acc_sr / np.maximum(tot, 1e-12), 0.0)

        # ---- reduce sub-samples to one record per pixel ------------------
        flat_ray = ray.reshape(-1, 3 * hit_slots)
        for slot in range(hit_slots):
            rr = sub_r[:, :, slot]
            hit = np.isfinite(rr)
            n_hit = hit.sum(axis=1)
            have = n_hit > 0
            if not have.any():
                continue

            # dominant cluster: keep sub-samples within 15% of the median radius,
            # so a pixel straddling the direct image and the over-the-top image
            # is not averaged across the discontinuity
            med = np.nanmedian(np.where(hit, rr, np.nan), axis=1)
            keep = hit & (np.abs(rr - med[:, None]) <= 0.15 * med[:, None])
            n_keep = keep.sum(axis=1)
            have = n_keep > 0

            cov = n_keep / float(n_sub)                      # covered fraction

            with np.errstate(invalid='ignore'):
                r_m = np.nansum(np.where(keep, rr, 0.0), axis=1) / np.maximum(n_keep, 1)
                x_m = np.nansum(np.where(keep, sub_x[:, :, slot], 0.0), axis=1) \
                    / np.maximum(n_keep, 1)
                # circular mean of the azimuth
                z = np.nansum(np.where(keep, np.exp(1j * np.nan_to_num(
                    sub_phi[:, :, slot])), 0.0), axis=1)
                phi_m = np.angle(z)
                dt_m = np.nansum(np.where(keep, sub_dt[:, :, slot], 0.0), axis=1) \
                    / np.maximum(n_keep, 1)

            sel = np.nonzero(have)[0]
            gsel = idx[sel]
            # light-travel delay folded in at bake time: psi = phi + Omega*dt
            # (runtime then only adds -Omega*T).  Free, so do it.
            om = P.kepler_omega(r_m[sel])
            phi_final = phi_m[sel] + om * dt_m[sel]

            gain = np.clip(np.round(255.0 * x_m[sel] * cov[sel] / x_max), 0, 255)

            flat_ray[gsel, slot * 3 + 0] = q_radius(r_m[sel])
            flat_ray[gsel, slot * 3 + 1] = q_azimuth(phi_final)
            flat_ray[gsel, slot * 3 + 2] = gain.astype(np.uint8)

        sky.reshape(-1, 3)[idx] = acc_sky

    return ray, sky, cam, (snd_out.reshape(h, w), snd_in.reshape(h, w),
                           snd_rho.reshape(h, w)), star_map


# ==========================================================================
# Auxiliary tables
# ==========================================================================

def bake_turbulence(seed, phi_scale=1.0):
    """256x256 azimuthal turbulence over (r, psi), u8, scaled so 255 is the
    maximum Tn multiplier (TURB_BIAS + TURB_GAIN)."""
    q = np.arange(TURB_N)
    r = deq_radius(np.minimum(q, 254))
    psi = 2.0 * np.pi * np.arange(TURB_N) / TURB_N
    R, PSI = np.meshgrid(r, psi, indexing='ij')
    # PLAN_2 sec.5 specifies grids coarse in phi ("streaky").  That is a good
    # STATIC look and a bad ANIMATED one: the gas rotates along phi, so an
    # azimuthally coherent pattern slides along itself and the motion becomes
    # nearly invisible -- measured, only 3% of disk pixels change appreciably
    # over a 250 ms window at the plan's settings.  Scaling the phi cell counts
    # up restores visible rotation (acceptance criterion 7) while keeping the
    # radial fineness that makes it read as streaky gas.
    grids = tuple((nr, max(1, int(round(nphi * phi_scale))))
                  for nr, nphi in P.TURB_GRIDS)
    t = P.turbulence_field(R, PSI, seed=seed, grids=grids)
    f = P.TURB_BIAS + P.TURB_GAIN * t
    fmax = P.TURB_BIAS + P.TURB_GAIN
    return np.clip(np.round(255.0 * f / fmax), 0, 255).astype(np.uint8), fmax


def bake_screen(w, h, cam):
    """Packed per-pixel (screen angle, screen radius) for the bezel entry glow.

    angle: u8, 0 = top of the panel, increasing clockwise
    radius: u8, 0..255 over 0..half_width*sqrt(2) (the frame corner)
    """
    px = ((np.arange(w) + 0.5) / w * 2.0 - 1.0) * cam.half_width
    py = (1.0 - (np.arange(h) + 0.5) / h * 2.0) * cam.half_width
    gx, gy = np.meshgrid(px, py)
    ang = np.arctan2(gx, gy) % (2.0 * np.pi)
    rad = np.hypot(gx, gy) / (cam.half_width * np.sqrt(2.0))
    a = np.clip(np.round(ang / (2 * np.pi) * 256.0), 0, 255).astype(np.uint16) & 0xFF
    r = np.clip(np.round(rad * 255.0), 0, 255).astype(np.uint16)
    return ((a << 8) | r).astype(np.uint16)


def bake_trajectories(n_traj=N_TRAJ, verbose=True):
    """Per-bezel-angle stream fan, reduced to one gaussian per radial row.

    A fan of FAN_SUBS sub-trajectories forms a sheet; at each disk radius the
    sheet occupies a narrow band of azimuth, so (centre, width, amplitude) per
    radial row is a faithful and very cheap representation: 3 bytes x 64 rows
    x 24 stamps = 4.6 KB, against ~200 KB for a dense stamp.

    Stored azimuths are ABSOLUTE disk azimuths (the bezel -> disk projection is
    resolved here at bake time); the firmware only adds the differential-rotation
    shift at playback.
    """
    out = np.zeros((n_traj, TRAJ_ROWS, 3), dtype=np.uint8)
    rr = F.OVERLAY_R_IN + (F.OVERLAY_R_OUT - F.OVERLAY_R_IN) * \
        np.arange(TRAJ_ROWS) / (TRAJ_ROWS - 1)

    for ti in range(n_traj):
        theta = 2.0 * np.pi * ti / n_traj
        phi_entry = F.bezel_to_disk_azimuth(theta)
        r_entry = float(P.entry_radius(theta))

        offs = np.linspace(-F.FAN_HALF_DEG, F.FAN_HALF_DEG, F.FAN_SUBS)
        wts = np.exp(-0.5 * (offs / F.FAN_SIGMA_DEG) ** 2)
        wts /= wts.sum()
        shear = np.linspace(-F.FAN_B_SHEAR, F.FAN_B_SHEAR, F.FAN_SUBS)

        # sample every sub-trajectory onto the radial rows
        acc_c = np.zeros(TRAJ_ROWS, dtype=complex)
        acc_w = np.zeros(TRAJ_ROWS)
        acc_w2 = np.zeros(TRAJ_ROWS)
        for off, wt, ds in zip(offs, wts, shear):
            r, phi, _t, bright = P.stream_trajectory(
                phi_entry + np.radians(off), r_entry, n=400, b=P.STREAM_B + ds)
            ok = (r >= F.OVERLAY_R_IN) & (r <= F.OVERLAY_R_OUT)
            if not ok.any():
                continue
            # resample onto the row radii (r decreases along the curve)
            order = np.argsort(r[ok])
            ri, pi, bi = r[ok][order], np.unwrap(phi[ok][order]), bright[ok][order]
            pc = np.interp(rr, ri, pi, left=np.nan, right=np.nan)
            bc = np.interp(rr, ri, bi, left=0.0, right=0.0)
            good = np.isfinite(pc)
            # absolute disk azimuth, not relative to phi_entry: the firmware
            # has no cheap way to recover the bezel->disk projection, so the
            # bake folds it in here
            acc_c[good] += wt * bc[good] * np.exp(1j * pc[good])
            acc_w[good] += wt * bc[good]
            acc_w2[good] += (wt * bc[good]) ** 2

        live = acc_w > 1e-9
        rel = np.zeros(TRAJ_ROWS)
        rel[live] = np.angle(acc_c[live])
        # circular spread -> gaussian sigma in azimuth bins
        conc = np.zeros(TRAJ_ROWS)
        conc[live] = np.abs(acc_c[live]) / acc_w[live]
        sigma = np.zeros(TRAJ_ROWS)
        sigma[live] = np.sqrt(np.maximum(-2.0 * np.log(np.clip(conc[live], 1e-6, 1.0)), 0.0))
        # a single sub-trajectory row has zero spread; give it a floor of one bin
        bins = F.OVERLAY_NPHI / (2.0 * np.pi)
        # floor of 2 bins: the overlay is only 128 bins around, and the
        # strong lensing near the ISCO magnifies it enormously, so a
        # narrower deposit than this aliases into a dotted arc
        sigma_bins = np.clip(sigma * bins, 2.0, 40.0)

        amp = acc_w / max(acc_w.max(), 1e-9)

        out[ti, :, 0] = (np.round(rel / (2 * np.pi) * 256.0).astype(np.int64) & 0xFF)
        out[ti, :, 1] = np.clip(np.round(sigma_bins), 1, 255).astype(np.uint8)
        out[ti, :, 2] = np.clip(np.round(amp * 255.0), 0, 255).astype(np.uint8)

        if verbose and ti % 6 == 0:
            print(f"    stamp {ti}/{n_traj} theta={np.degrees(theta):5.1f}deg "
                  f"phi_entry={np.degrees(phi_entry):7.1f}deg r_entry={r_entry:.2f}",
                  flush=True)
    return out


def bake_acoustic(snd_out, snd_in, snd_rho):
    """Collapse the acoustic slab integral to 2 bytes per pixel.

    byte 0  phase : SND_K*ln(rho-0.95) quantised so one u8 wrap spans
                    SND_WAVES_PER_CYCLE wavelengths.  Adding a per-frame
                    constant to this marches the wavefronts inward -- the same
                    one-add trick the disk's differential rotation uses.
    byte 1  amp   : bit 7 selects the tint (0 = outer teal, 1 = inner plunging
                    orange), bits 0..6 the integrated envelope.

    This works because the slab is perpendicular to the view axis: a ray
    crosses it once, at essentially constant rho, so the oscillating part of
    the integrand can be factored out and evaluated at runtime.
    """
    tot = snd_out + snd_in
    amp_max = float(tot.max()) if tot.size else 1.0
    if amp_max <= 0:
        amp_max = 1.0

    ph = P.snd_phase(np.maximum(snd_rho, 1.0001))
    ph_q = (np.round(ph / P.SND_WAVES_PER_CYCLE * 256.0).astype(np.int64) & 0xFF)
    ph_q = np.where(tot > 0, ph_q, 0).astype(np.uint8)

    amp7 = np.clip(np.round(127.0 * tot / amp_max), 0, 127).astype(np.uint8)
    tint = (snd_in > snd_out).astype(np.uint8) << 7
    amp_q = (amp7 | tint).astype(np.uint8)

    return np.stack([ph_q, amp_q], axis=-1), amp_max


def bake_snd_front(n=256):
    """Runtime wavefront table: gaussian ridge x packet envelope."""
    f = P.snd_front_profile(n)
    return np.clip(np.round(255.0 * f / max(f.max(), 1e-9)), 0, 255).astype(np.uint8)


def bake_snd_ramp(amp_max, n=256):
    """RGB888 additive ramp for the acoustic layer.

    Entries 0..127 are the outer tint, 128..255 the inner (plunging) tint, so
    the byte the render pass produces indexes this table directly -- tint bit
    included -- and the blit needs no branch beyond "is it nonzero".
    """
    out = np.zeros((n, 3), dtype=np.uint8)
    # The knee scale is 1.0, not the reference's 2.2/2.0: those assumed the
    # desktop bloom pass would carry the over-range energy, and there is no
    # bloom here, so anything above 1.0 is just clipped white and wasted index
    # range.
    for half, tint, gain, clip_at in ((0, P.SND_TINT_OUT, P.SND_GAIN_OUT, 1.0),
                                      (128, P.SND_TINT_IN, P.SND_GAIN_IN, 1.0)):
        i = np.arange(128)
        acc = (i / 127.0) * amp_max
        # Soft knee instead of a hard clip.  Strengthening the inner pile-up
        # raised the peak well past clip_at, and a hard clip then spent the top
        # half of the index range on one saturated colour while crushing the
        # outer rings into the bottom few.  This is linear where it used to be
        # and rolls off smoothly where it used to flatten.
        v = clip_at * (1.0 - np.exp(-acc * gain / clip_at))
        rgb = np.clip(v[:, None] * np.array(tint)[None, :], 0.0, 1.0) ** P.GAMMA
        out[half:half + 128] = np.round(rgb * 255.0).astype(np.uint8)
    out[0] = 0
    out[128] = 0
    return out


def _adist(a, b):
    """Shortest angular distance between two angles, radians."""
    d = abs(a - b) % (2.0 * np.pi)
    return min(d, 2.0 * np.pi - d)


def star_population(n, seed):
    """Draw n distinct infalling stars.

    Varying the SIZE is not decoration: a bigger source washes out the caustic,
    so its peak magnification falls (roughly 2/rho) and its Einstein ring comes
    out thicker.  The differences between these thirty are therefore the lens
    responding to the source, not thirty tweaks to a drawing.

    beta_min is the closest projected approach.  Not every encounter is
    perfectly aligned, and the ones that are not never close their arcs into a
    full ring -- which is what most real ones look like.
    """
    rng = np.random.default_rng(seed)
    out = []
    for i in range(n):
        out.append(dict(
            # log-uniform in size: 0.18..0.55 deg is 0.8..2.4 solar radii for a
            # 1e6 Msun hole, viewed from the scene's 60 r_s.
            rho_deg=float(np.exp(rng.uniform(np.log(0.18), np.log(0.55)))),
            beta0_deg=float(rng.uniform(9.0, 14.0)),
            beta_min_deg=float(rng.uniform(0.0, 0.7)),
            psi0=float(rng.uniform(0.0, 2.0 * np.pi)),
            sweep=float(rng.uniform(1.2, 3.2) * rng.choice([-1.0, 1.0])),
        ))
    return out


def bake_star_paths(cam, sky_dir, escaped, w, h, n_stars, seed, verbose=True):
    """Bake n paths, sharing one KD-tree over the escape map."""
    from scipy.spatial import cKDTree

    idx = np.nonzero(escaped)[0]
    pop = star_population(n_stars, seed)
    if idx.size == 0:
        return np.zeros((n_stars, P.STAR_STEPS, 8), dtype=np.uint8), pop
    tree = cKDTree(sky_dir[idx])
    out = np.zeros((n_stars, P.STAR_STEPS, 8), dtype=np.uint8)
    for i, prm in enumerate(pop):
        out[i] = _bake_one_star(tree, idx, cam, w, h, prm)
        if verbose:
            nz = int((out[i, :, 3] > 0).sum())
            ring = int(out[i, :, 2].max())
            print(f"    star {i:2d}/{n_stars}  rho {prm['rho_deg']:.2f} deg  "
                  f"beta {prm['beta0_deg']:5.2f}->{prm['beta_min_deg']:.2f}  "
                  f"sweep {prm['sweep']:+.1f} rad  "
                  f"visible {nz:3d}/{P.STAR_STEPS} steps  "
                  f"widest arc {ring/255.0*180:5.1f} deg", flush=True)
    return out, pop


def _bake_one_star(tree, idx, cam, w, h, prm):
    """Bake where one distant star APPEARS as it falls toward the hole.

    Rather than approximating the lens, this inverts the escape map: the trace
    already knows which sky direction every pixel sees, so a KD-tree over those
    directions answers "which pixels show a source in this direction" exactly.
    The double image, its separation, the magnification and the Einstein ring
    all fall out of the same geodesics that draw the disk.

    Every stage is stored as the SAME primitive -- an arc:

        r     radius from frame centre, pixels
        a     centre angle, 0..255 over a full turn
        span  half-extent, 0..255 over pi.  0 is a point image.
        b     brightness

    Two arcs per step, 8 bytes.  That unification matters: a point image, a
    stretched arc and a full Einstein ring differ only in span, so there is no
    special case and no threshold deciding between "circle" and "dot" -- which
    is what made the ring render as drawn geometry rather than as light.
    """
    bh_dir = -cam.pos / np.linalg.norm(cam.pos)
    reach = np.radians(prm['rho_deg'])
    cx, cy = w * 0.5, h * 0.5
    b0 = np.radians(prm['beta0_deg'])
    bmin = np.radians(prm['beta_min_deg'])
    # Brightness scales with the square root of flux, and flux is area times
    # magnification -- so a source of radius rho is sqrt(area) = rho brighter
    # at the same magnification.  Without this every star peaks identically and
    # the size variation only shows in the geometry.
    amp = prm['rho_deg'] / 0.32

    out = np.zeros((P.STAR_STEPS, 8), dtype=np.uint8)
    ref = None
    prev_ang = [None, None]        # per slot, so a slot keeps its own image
    for k in range(P.STAR_STEPS):
        s = k / float(P.STAR_STEPS - 1)
        beta = bmin + (b0 - bmin) * (1.0 - s) ** 1.4
        psi = prm['psi0'] + prm['sweep'] * s
        d = (bh_dir * np.cos(beta) +
             (np.cos(psi) * cam.up + np.sin(psi) * cam.right) * np.sin(beta))
        d /= np.linalg.norm(d)

        hit = tree.query_ball_point(d, r=reach)
        if not hit:
            continue
        p = idx[np.asarray(hit, dtype=np.int64)]
        px = (p % w).astype(np.float64)
        py = (p // w).astype(np.float64)
        if ref is None:
            ref = max(len(hit), 1)
        rr = np.hypot(px - cx, py - cy)
        ang = np.arctan2(py - cy, px - cx)
        mag = len(hit) / float(ref)

        # Group by azimuth into contiguous runs.  A run IS an image, whatever
        # its extent: two short runs are the classic double image, two long
        # ones are the arcs either side of the Einstein ring, and runs that
        # meet all the way round are the ring itself.
        nb = 72
        which = ((ang + np.pi) / (2 * np.pi) * nb).astype(int) % nb
        occ = np.zeros(nb, dtype=bool)
        occ[which] = True
        if occ.all():
            runs = [list(range(nb))]
        else:
            runs, cur = [], []
            for bn in range(nb):
                if occ[bn]:
                    cur.append(bn)
                elif cur:
                    runs.append(cur); cur = []
            if cur:
                runs.append(cur)
            if len(runs) > 1 and runs[0][0] == 0 and runs[-1][-1] == nb - 1:
                runs[0] = runs[-1] + runs[0]; runs.pop()

        groups = [(r, np.nonzero(np.isin(which, r))[0]) for r in runs]
        groups = [(r, g) for r, g in groups if g.size]
        groups.sort(key=lambda t: -t[1].size)

        # A lensed pair is ALWAYS on opposite sides of the lens -- that is what
        # a lens does, and the bake confirms it: r+ * r- == rE^2 to within 1%.
        # So two runs less than a right angle apart are not two images, they
        # are ONE image that a gap in the azimuth binning cut in half.  Taking
        # the two largest runs as "the pair" put both slots on the same side
        # for eight consecutive steps and dropped the real second image
        # completely -- two blobs at identical radius 13 degrees apart, and
        # nothing opposite them.  Merge by side, then take the two sides.
        if groups:
            seed = np.angle(np.exp(1j * ang[groups[0][1]]).sum())
            sides = [[], []]
            for run, g in groups:
                am = np.angle(np.exp(1j * ang[g]).sum())
                sides[0 if _adist(am, seed) < np.pi / 2 else 1].append((run, g))
            groups = [(sum((r for r, _ in s), []),
                       np.concatenate([g for _, g in s]))
                      for s in sides if s]
            groups.sort(key=lambda t: -t[1].size)

        cand = []
        for run, g in groups[:2]:
            frac = g.size / float(len(hit))
            b = int(np.clip(round(85.0 * amp * np.sqrt(mag * frac)), 0, 255))
            if b == 0:
                continue
            cand.append((rr[g].mean(),
                         np.angle(np.exp(1j * ang[g]).sum()),
                         np.pi * len(run) / float(nb),      # half-extent, rad
                         b))

        # Put each image in the slot that was already following it.  Sorting by
        # size instead lets the two images trade slots the moment their
        # brightness ordering flips -- harmless when the firmware showed one
        # baked step at a time, but it interpolates between steps now, and a
        # swap would fling both images across the frame.
        slot = [None, None]
        if len(cand) == 2:
            if prev_ang[0] is not None and prev_ang[1] is not None:
                keep = _adist(cand[0][1], prev_ang[0]) + _adist(cand[1][1], prev_ang[1])
                swap = _adist(cand[1][1], prev_ang[0]) + _adist(cand[0][1], prev_ang[1])
                slot = [cand[1], cand[0]] if swap < keep else [cand[0], cand[1]]
            else:
                # The second image is appearing: whichever is closer to the one
                # already on screen inherits its slot.
                if (prev_ang[0] is not None and
                        _adist(cand[1][1], prev_ang[0]) < _adist(cand[0][1], prev_ang[0])):
                    slot = [cand[1], cand[0]]
                else:
                    slot = [cand[0], cand[1]]
        elif len(cand) == 1:
            j = 0
            if prev_ang[1] is not None and (prev_ang[0] is None or
                    _adist(cand[0][1], prev_ang[1]) < _adist(cand[0][1], prev_ang[0])):
                j = 1
            slot[j] = cand[0]

        for gi, c in enumerate(slot):
            if c is None:
                continue
            rm, am, half, b = c
            prev_ang[gi] = am
            out[k, gi * 4 + 0] = int(np.clip(round(rm), 0, 255))
            out[k, gi * 4 + 1] = int(round(am / (2 * np.pi) * 256.0)) & 0xFF
            out[k, gi * 4 + 2] = int(np.clip(round(half / np.pi * 255.0), 0, 255))
            out[k, gi * 4 + 3] = b

    return out


def bake_omega(isco_period_ms):
    """Fixed-point Keplerian angular rate per LUT radius index.

    phase_acc[r] += dt_ms * omega_q[r]      (uint32, wraps naturally)
    phase_lut[r]  = -(uint8)(phase_acc[r] >> 16)

    The negation is the light-travel/label convention: a parcel labelled psi
    sits at phi = psi + Omega*t, so the texture must be read at
    psi = phi - Omega*T.  Bits 16..23 of a uint32 accumulator wrap consistently
    because 2^32 is a whole number of 2^24 steps.
    """
    q = np.arange(256)
    r = deq_radius(np.minimum(q, 254))
    omega = P.kepler_omega(r)                            # rad per geometric time
    units_per_ms = (2.0 * np.pi / P.kepler_omega(P.R_ISCO)) / isco_period_ms
    k = omega * units_per_ms * 256.0 / (2.0 * np.pi)     # u8 phase steps per ms
    return np.clip(np.round(k * 65536.0), 0, 0xFFFFFFFF).astype(np.uint32)


# ==========================================================================
# Emit
# ==========================================================================

def write_bin(name, arr):
    os.makedirs(ASSETS, exist_ok=True)
    path = os.path.join(ASSETS, name)
    data = np.ascontiguousarray(arr).tobytes()
    with open(path, 'wb') as f:
        f.write(data)
    print(f"  {name:16s} {len(data):>9,} B")
    return data


def write_meta(cfg, digest, x_max, fmax, omega, sizes):
    ramp_x_max = x_max * fmax
    # The stream deposit is specified in x units (it modulates the gas
    # temperature), so it converts linearly.
    feed_q8 = int(round(256.0 * F.STREAM_GAIN / ramp_x_max))
    # The bezel glow is specified as a *luminance* in the desktop reference, and
    # the ramp is a 4th-power law through a tone map, so it has to be converted
    # by inverting the ramp -- a linear conversion lands at an index that still
    # renders black.
    ramp = build_ramp(ramp_x_max)
    lum = ramp.astype(np.float64).max(axis=1) / 255.0
    glow_idx = int(np.argmin(np.abs(lum - F.GLOW_GAIN)))
    glow_q8 = int(round(256.0 * glow_idx / 253.0))
    os.makedirs(SRC, exist_ok=True)
    path = os.path.join(SRC, 'bh_meta.h')
    om = ',\n    '.join(', '.join(f"{v}u" for v in omega[i:i + 8])
                        for i in range(0, 256, 8))
    with open(path, 'w') as f:
        f.write(f"""// GENERATED by tools/generate_lut.py -- do not edit.
// Regenerate with:  python3 tools/generate_lut.py
#pragma once
#include <stdint.h>

// Content hash of every baked asset; printed at boot so a firmware image and
// its LUTs can never be silently mismatched.
#define BH_LUT_HASH        "{digest}"

#define BH_RENDER_W        {cfg.w}
#define BH_RENDER_H        {cfg.h}
#define BH_PANEL_W         {cfg.w * 2}
#define BH_PANEL_H         {cfg.h * 2}

#define BH_HIT_SLOTS       {cfg.hit_slots}
#define BH_RAY_STRIDE      {3 * cfg.hit_slots}
#define BH_R_MISS          {R_MISS}
#define BH_TURB_N          {TURB_N}
#define BH_RAMP_N          {RAMP_N}
#define BH_OVERLAY_NR      {F.OVERLAY_NR}
#define BH_OVERLAY_NPHI    {F.OVERLAY_NPHI}
#define BH_N_TRAJ          {cfg.n_traj}
#define BH_TRAJ_ROWS       {TRAJ_ROWS}

// Scene constants, for the HUD and for asserts
#define BH_INCLINATION_DEG {P.INCLINATION:.1f}f
#define BH_CAM_R           {P.CAM_R:.1f}f
#define BH_HALF_WIDTH      {P.HALF_WIDTH:.1f}f
#define BH_DISK_R_IN       {P.DISK_R_IN:.1f}f
#define BH_DISK_R_OUT      {P.DISK_R_OUT:.1f}f
#define BH_B_CRIT          {P.B_CRIT:.6f}f
#define BH_T_PEAK          {P.T_PEAK:.0f}f
#define BH_SHADE_X_MAX     {x_max:.6f}f\n#define BH_RAMP_X_MAX      {x_max * fmax:.6f}f
#define BH_TURB_FMAX       {fmax:.6f}f
#define BH_ISCO_PERIOD_MS  {cfg.isco_period}u
#define BH_TURB_PHI_SCALE  {cfg.turb_phi_scale}f

// Acoustic layer.  One u8 phase wrap spans BH_SND_WAVES wavelengths; the
// wavefronts march inward at BH_SND_PERIOD_MS per wrap.
#define BH_SND_WAVES       {P.SND_WAVES_PER_CYCLE}u
#define BH_SND_PERIOD_MS   {cfg.snd_period}u
#define BH_SND_R_SONIC     {P.SND_R_SONIC:.2f}f

// Feed amplitudes, Q8.  The baked stamps and the glow cone are normalised to
// 0..255; these convert that into ramp-index units, so a full-strength stream
// adds ~{feed_q8} to an index that typically sits near 120.  Without this the
// deposit saturates the ramp and every fed pixel renders as the hottest
// blue-white entry.
#define BH_FEED_GAIN_Q8    {feed_q8}u
#define BH_GLOW_GAIN_Q8    {glow_q8}u

// Asset sizes, asserted against the embedded blobs at compile time
#define BH_RAY_BYTES       {sizes['ray']}u
#define BH_SKY_BYTES       {sizes['sky']}u
#define BH_SCREEN_BYTES    {sizes['screen']}u
#define BH_TURB_BYTES      {sizes['turb']}u
#define BH_RAMP_BYTES      {sizes['ramp']}u
#define BH_TRAJ_BYTES      {sizes['traj']}u
#define BH_SND_BYTES       {sizes['snd']}u
#define BH_SND_FRONT_BYTES {sizes['snd_front']}u
#define BH_SND_RAMP_BYTES  {sizes['snd_ramp']}u
#define BH_STAR_BYTES      {sizes['star']}u
#define BH_STAR_STEPS      {P.STAR_STEPS}u
#define BH_STAR_COUNT      {cfg.n_stars}u

// Keplerian rate per LUT radius index, Q16 u8-phase-steps per millisecond.
static const uint32_t bh_omega_q[256] = {{
    {om}
}};
""")
    print(f"  src/bh_meta.h    ({os.path.getsize(path):,} B)")


class Cfg:
    pass


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--w', type=int, default=240)
    ap.add_argument('--h', type=int, default=240)
    ap.add_argument('--ss', type=int, default=3, help='sub-samples per pixel side')
    ap.add_argument('--ring-ss', type=int, default=7,
                    help='sub-samples per side inside the photon-ring annulus')
    ap.add_argument('--seed', type=int, default=1234)
    ap.add_argument('--star-seed', type=int, default=7)
    ap.add_argument('--n-stars', type=int, default=P.STAR_N_PATHS,
                    help='how many distinct infalling stars to bake; the '
                         'firmware picks one at random per event (default %d)'
                         % P.STAR_N_PATHS)
    ap.add_argument('--star-pop-seed', type=int, default=20260824,
                    help='seed for the population of star paths')
    ap.add_argument('--isco-period', type=int, default=3000,
                    help='wall-clock ms for one ISCO orbit (aesthetic).  9000 '
                         'is physically no more correct than 3000 and reads as '
                         'a still image; see the README.')
    ap.add_argument('--turb-phi-scale', type=float, default=3.0,
                    help='multiplier on the turbulence phi cell counts. 1.0 is '
                         'PLAN_2 sec.5 verbatim, which suppresses visible '
                         'rotation; 3.0 restores it.')
    ap.add_argument('--hit-slots', type=int, default=1, choices=[1, 2],
                    help='disk-crossing slots per pixel.  Measured on the '
                         'default scene: slot 1 never renders, because the '
                         'baker puts the crossing nearest the observer in slot '
                         '0 and an opaque disk always occludes the rest.  '
                         'Slot 2 costs 3 B/px (173 KB at 240x240) for nothing; '
                         'keep it at 1 unless you switch to additive '
                         'compositing for a semi-transparent disk.')
    ap.add_argument('--snd-period', type=int, default=2400,
                    help='ms for the acoustic wavefronts to advance one full '
                         'u8 phase wrap (BH_SND_WAVES wavelengths)')
    ap.add_argument('--detail', choices=['normal', 'high', 'max'], default=None,
                    help='preset for everything that costs bake time but NOT '
                         'runtime: sub-sampling, starfield density, stream '
                         'stamp count.  high ~3 min, max ~5 min.')
    ap.add_argument('--stars', type=int, default=None,
                    help='starfield count (default %d)' % P.STAR_COUNT)
    ap.add_argument('--n-traj', type=int, default=None,
                    help='stream fan stamps, one per bezel angle (default %d)'
                         % N_TRAJ)
    ap.add_argument('--quick', action='store_true', help='ss=1, ring-ss=2')
    a = ap.parse_args(argv)
    if a.detail == 'high':
        a.ss, a.ring_ss = 5, 13
        if a.stars is None: a.stars = 9000
        if a.n_traj is None: a.n_traj = 48
    elif a.detail == 'max':
        a.ss, a.ring_ss = 6, 15
        if a.stars is None: a.stars = 12000
        if a.n_traj is None: a.n_traj = 72
    if a.stars is not None:
        P.STAR_COUNT = a.stars
    if a.n_traj is None:
        a.n_traj = N_TRAJ
    if a.quick:
        a.ss, a.ring_ss = 1, 2

    cfg = Cfg()
    cfg.w, cfg.h, cfg.isco_period = a.w, a.h, a.isco_period
    cfg.hit_slots = a.hit_slots
    cfg.turb_phi_scale = a.turb_phi_scale
    cfg.snd_period = a.snd_period
    cfg.n_traj = a.n_traj
    cfg.n_stars = a.n_stars

    t0 = time.time()
    x_max = shading_x_max()
    print(f"bake {a.w}x{a.h}  ss={a.ss} ring_ss={a.ring_ss}  x_max={x_max:.4f}")

    print("[1/8] rays + acoustic slab")
    ray, sky, cam, snd, star_map = bake_rays(a.w, a.h, a.ss, a.ring_ss, x_max,
                                             a.star_seed, hit_slots=a.hit_slots)

    print("[2/8] sky -> RGB565")
    sky565 = P.to_rgb565(np.clip(sky, 0, None) ** P.GAMMA, dither=True)

    print("[3/8] turbulence")
    turb, fmax = bake_turbulence(a.seed, a.turb_phi_scale)
    print(f"      turbulence headroom f_max={fmax:.3f} -> ramp domain "
          f"{x_max * fmax:.4f}  (phi scale {a.turb_phi_scale}x)")

    print("[4/8] ramp")
    ramp = build_ramp(x_max * fmax)

    print("[5/8] screen angle/radius")
    screen = bake_screen(a.w, a.h, cam)

    print("[6/8] stream fan stamps")
    traj = bake_trajectories(a.n_traj)

    print("[7/8] acoustic wavefronts")
    snd_lut, snd_amp_max = bake_acoustic(*snd)
    snd_front = bake_snd_front()
    snd_ramp = bake_snd_ramp(snd_amp_max)
    print(f"      envelope max {snd_amp_max:.3f}, "
          f"{int((snd_lut[:, :, 1] & 0x7F).astype(bool).sum())} lit px, "
          f"{int((snd_lut[:, :, 1] >> 7).sum())} plunging px")

    print(f"[8/8] tidal disruptions -- {a.n_stars} stars")
    star, star_pop = bake_star_paths(cam, star_map[0], star_map[1],
                                     a.w, a.h, a.n_stars, a.star_pop_seed)

    omega = bake_omega(a.isco_period)

    print("writing:")
    blobs = {
        'ray': write_bin('bh_ray.bin', ray),
        'sky': write_bin('bh_sky.bin', sky565),
        'screen': write_bin('bh_screen.bin', screen),
        'turb': write_bin('bh_turb.bin', turb),
        'ramp': write_bin('bh_ramp.bin', ramp),
        'traj': write_bin('bh_traj.bin', traj),
        'snd': write_bin('bh_snd.bin', snd_lut),
        'snd_front': write_bin('bh_snd_front.bin', snd_front),
        'snd_ramp': write_bin('bh_snd_ramp.bin', snd_ramp),
        'star': write_bin('bh_star.bin', star),
    }
    sizes = {k: len(v) for k, v in blobs.items()}

    hsh = hashlib.sha256()
    for k in ('ray', 'sky', 'screen', 'turb', 'ramp', 'traj',
              'snd', 'snd_front', 'snd_ramp', 'star'):
        hsh.update(blobs[k])
    hsh.update(struct.pack('<IIId', a.w, a.h, a.isco_period, x_max))
    digest = hsh.hexdigest()[:16]

    write_meta(cfg, digest, x_max, fmax, omega, sizes)

    total = sum(sizes.values())
    print(f"\ntotal flash: {total:,} B ({total / 1024.0:.1f} KB)   "
          f"hash {digest}   {time.time() - t0:.1f}s")
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
