"""
bh_feed.py -- the sensor-fed stream model (PLAN_2 sec.7).

Shared by the desktop reference renderer, the LUT baker and (as the reference
for the C port) the firmware.  Nothing here is drawn in screen space except
the bezel entry glow: everything else is deposited into a mutable overlay in
disk (r, psi) space and rendered through the same LUT machinery as the disk
itself, so streams are lensed, beamed and redshifted for free.

Coordinate conventions
----------------------
bezel angle theta : screen angle, 0 = top of the panel, increasing clockwise.
                    Zone i of an N-zone ring sits at theta = i * 2pi/N.
disk azimuth phi  : the physical equatorial-plane azimuth used by the LUT.
overlay label psi : the Lagrangian gas label, phi = psi + Omega(r)*t.  Depositing
                    in psi means differential rotation shears the deposit for
                    free -- that shear *is* the trailing arc, there is no extra
                    code for it.
"""

import numpy as np

import bh_physics as P

# Overlay geometry -- chosen so the firmware index maths is two shifts:
#   r_bin = r0 >> 2   (255-step LUT radius -> 64 bins)
#   p_bin = ph >> 1   (256-step azimuth    -> 128 bins)
OVERLAY_NR = 64
OVERLAY_NPHI = 128
OVERLAY_R_IN = P.DISK_R_IN
OVERLAY_R_OUT = P.DISK_R_OUT

# Fan of sub-trajectories per lobe (PLAN_2 sec.7 / sec.12)
FAN_SUBS = 9
FAN_HALF_DEG = 19.0
FAN_SIGMA_DEG = 13.0
FAN_B_SHEAR = 0.012

# Hot spot where a stream lands
HOTSPOT_R = 4.5
HOTSPOT_SR = 0.85
HOTSPOT_SPHI = 0.6
HOTSPOT_SHEAR = -1.35

# Amplitudes, in units of the shading variable x = g * Tn * turb
STREAM_GAIN = 0.55
HOTSPOT_GAIN = 0.45
GLOW_GAIN = 0.30
GLOW_CONE = 14          # cos^14, tight enough not to wash the sky

RING_ZONES = 20


# ==========================================================================
# Bezel angle <-> disk azimuth
# ==========================================================================

def zone_angles(n=RING_ZONES):
    """Bezel angle of each zone: zone 0 at top, clockwise."""
    return np.arange(n) * (2.0 * np.pi / n)


def _disk_edge_screen_angle(phi, inclination_deg=P.INCLINATION):
    """Screen angle (0 = top, clockwise) at which the disk's outer edge at
    azimuth `phi` projects, ignoring lensing.

    With right = +y and up = (-cos i, 0, sin i):
        screen_x =  r sin(phi)
        screen_y = -r cos(phi) cos(i)
    """
    ci = np.cos(np.radians(inclination_deg))
    sx = np.sin(phi)
    sy = -np.cos(phi) * ci
    return np.arctan2(sx, sy)


def bezel_to_disk_azimuth(theta, inclination_deg=P.INCLINATION, samples=2048):
    """Map a bezel angle to the disk azimuth whose outer edge appears closest
    to it on screen.

    PLAN_2 sec.7 writes the entry alignment as if the bezel angle and the disk
    azimuth were the same quantity.  That holds for a face-on disk; at the
    chosen 80 deg inclination the disk projects to a nearly flat ellipse, so
    the identification has to go through the actual projection or streams enter
    at visibly the wrong place.  The lensing then does the rest: azimuths near
    phi = pi land at the top of the frame because the far side arcs over the
    shadow, which is exactly where a lamp at the top bezel should feed.
    """
    grid = np.linspace(-np.pi, np.pi, samples, endpoint=False)
    ang = _disk_edge_screen_angle(grid, inclination_deg)
    d = np.angle(np.exp(1j * (ang[None, :] - np.atleast_1d(theta)[:, None])))
    best = np.argmin(np.abs(d), axis=1)
    out = grid[best]
    return out if np.ndim(theta) else float(out[0])


# ==========================================================================
# Lobes
# ==========================================================================

class Lobe:
    """One resolved light source around the ring."""

    __slots__ = ('theta', 'weight', 'conc')

    def __init__(self, theta, weight=1.0, conc=0.7):
        self.theta = float(theta)      # bezel angle, radians
        self.weight = float(weight)    # 0..1 feed rate
        self.conc = float(conc)        # angular concentration -> stream width

    def __repr__(self):
        return (f"Lobe(theta={np.degrees(self.theta):.1f}deg, "
                f"w={self.weight:.2f}, conc={self.conc:.2f})")


def demo_lobes(lamp_deg=45.0, lamp_width_deg=22.0, zones=RING_ZONES):
    """Synthesise the zone profile a real lamp would produce, then run it back
    through the sec.6 reconstruction.  This is the `--sensors demo` path, and
    it exercises exactly the same centroid maths the firmware uses."""
    th = zone_angles(zones)
    lamp = np.radians(lamp_deg)
    sigma = np.radians(max(lamp_width_deg, 1.0))
    d = np.angle(np.exp(1j * (th - lamp)))
    zone = np.exp(-0.5 * (d / sigma) ** 2)
    return reconstruct_lobes(zone, zones)


def reconstruct_lobes(zone, zones=RING_ZONES, base=0.12, max_lobes=3):
    """Circular-statistics reconstruction of sec.6.

    w_i     = max(zone_i - base, 0)
    Rvec    = sum w_i e^{i theta_i}
    theta_c = arg(Rvec)          -- sub-degree despite the 18 deg pitch
    conc    = |Rvec| / sum(w_i)  -- angular concentration -> stream width

    Multimodal: peak-find the profile and track the strongest few lobes.  Two
    resolved sources give two streams, an unresolved pair gives one wide
    stream.  Both readings are honest.
    """
    zone = np.asarray(zone, dtype=np.float64)
    th = zone_angles(zones)
    w = np.maximum(zone - base, 0.0)
    total = w.sum()
    if total <= 1e-9:
        return []

    # Local maxima.  The asymmetric comparison (> on one side, >= on the other)
    # collapses plateaus to a single peak -- a lamp centred exactly between two
    # zones lights them equally and would otherwise report two sources.
    peaks = [i for i in range(zones)
             if w[i] > 0 and w[i] > w[(i - 1) % zones] and w[i] >= w[(i + 1) % zones]]
    if not peaks:
        peaks = [int(np.argmax(w))]
    peaks.sort(key=lambda i: -w[i])

    # Merge peaks closer than 1.5 ring pitches -- they are one unresolved source.
    pitch = 2.0 * np.pi / zones
    kept = []
    for i in peaks:
        if all(abs(np.angle(np.exp(1j * (th[i] - th[j])))) > 1.5 * pitch for j in kept):
            kept.append(i)
    kept = kept[:max_lobes]

    # Assign every lit zone to its nearest kept peak.
    owner = np.zeros(zones, dtype=int)
    for i in range(zones):
        d = [abs(np.angle(np.exp(1j * (th[i] - th[k])))) for k in kept]
        owner[i] = int(np.argmin(d))

    lobes = []
    for li in range(len(kept)):
        m = np.nonzero((owner == li) & (w > 0))[0]
        if m.size == 0:
            continue
        wm = w[m]
        tot = wm.sum()
        if tot <= 1e-9:
            continue
        rvec = np.sum(wm * np.exp(1j * th[m]))
        lobes.append(Lobe(np.angle(rvec), min(tot / total, 1.0),
                          float(np.abs(rvec) / tot)))
    return lobes


# ==========================================================================
# Overlay
# ==========================================================================

def new_overlay():
    return np.zeros((OVERLAY_NR, OVERLAY_NPHI), dtype=np.float64)


def _deposit(ov, r, phi, amp, phase):
    """Deposit brightness at disk (r, phi) as of `phase`, in psi space."""
    ok = (r >= OVERLAY_R_IN) & (r <= OVERLAY_R_OUT) & (amp > 0)
    if not ok.any():
        return
    r, phi, amp = r[ok], phi[ok], amp[ok]
    psi = phi - P.kepler_omega(r) * phase
    fr = (r - OVERLAY_R_IN) / (OVERLAY_R_OUT - OVERLAY_R_IN) * (OVERLAY_NR - 1)
    fp = (psi / (2 * np.pi) % 1.0) * OVERLAY_NPHI

    i0 = np.clip(fr.astype(int), 0, OVERLAY_NR - 2)
    j0 = fp.astype(int) % OVERLAY_NPHI
    tr, tp = fr - i0, fp - np.floor(fp)
    j1 = (j0 + 1) % OVERLAY_NPHI
    np.add.at(ov, (i0, j0), amp * (1 - tr) * (1 - tp))
    np.add.at(ov, (i0 + 1, j0), amp * tr * (1 - tp))
    np.add.at(ov, (i0, j1), amp * (1 - tr) * tp)
    np.add.at(ov, (i0 + 1, j1), amp * tr * tp)


def build_overlay(lobes, phase=0.0, gain=STREAM_GAIN, n_pts=256,
                  inclination_deg=P.INCLINATION):
    """Build a steady-state overlay for the given lobes (preview path).

    The firmware instead accumulates into a persistent overlay and decays it
    each frame; the deposit maths below is identical.
    """
    ov = new_overlay()
    if not lobes:
        return ov

    for lobe in lobes:
        phi_entry = bezel_to_disk_azimuth(lobe.theta, inclination_deg)
        r_entry = float(P.entry_radius(lobe.theta))

        # a blended lobe is the normal case: play a fan of adjacent
        # trajectories with gaussian weights and a slight winding shear so the
        # sheet flows rather than moving rigidly
        offs = np.linspace(-FAN_HALF_DEG, FAN_HALF_DEG, FAN_SUBS)
        wts = np.exp(-0.5 * (offs / FAN_SIGMA_DEG) ** 2)
        wts /= wts.sum()
        shear = np.linspace(-FAN_B_SHEAR, FAN_B_SHEAR, FAN_SUBS)
        # a tight lobe (high concentration) makes a narrower sheet
        spread = np.clip(1.35 - lobe.conc, 0.25, 1.2)

        for off, w, ds in zip(offs, wts, shear):
            r, phi, _t, bright = P.stream_trajectory(
                phi_entry + np.radians(off) * spread, r_entry,
                n=n_pts, b=P.STREAM_B + ds)
            # Weight each sample by its arc length so the deposited line
            # density -- and therefore the look -- is independent of n_pts.
            dl = np.gradient(r) ** 2 + (r * np.gradient(np.unwrap(phi))) ** 2
            dl = np.sqrt(dl)
            _deposit(ov, r, phi, bright * dl * w * lobe.weight * gain, phase)

        # hot spot where the sheet lands, sheared by differential rotation
        _hotspot(ov, phi_entry, lobe.weight, phase)

    return ov


def _hotspot(ov, phi_entry, weight, phase):
    """Sheared gaussian where the sheet lands, evaluated directly on the
    overlay lattice (no resampling, so the amplitude is exact)."""
    rr = OVERLAY_R_IN + (OVERLAY_R_OUT - OVERLAY_R_IN) * \
        np.arange(OVERLAY_NR) / (OVERLAY_NR - 1)
    ps = 2.0 * np.pi * np.arange(OVERLAY_NPHI) / OVERLAY_NPHI
    R, PSI = np.meshgrid(rr, ps, indexing='ij')
    PHI = PSI + P.kepler_omega(R) * phase          # label -> physical azimuth
    dphi = np.angle(np.exp(1j * (PHI - phi_entry - HOTSPOT_SHEAR * (R - HOTSPOT_R))))
    ov += (HOTSPOT_GAIN * weight
           * np.exp(-0.5 * ((R - HOTSPOT_R) / HOTSPOT_SR) ** 2)
           * np.exp(-0.5 * (dphi / HOTSPOT_SPHI) ** 2))


def sample_overlay(ov, r, psi):
    """Bilinear sample of the overlay at disk radius `r` and gas label `psi`."""
    fr = np.clip((r - OVERLAY_R_IN) / (OVERLAY_R_OUT - OVERLAY_R_IN), 0, 1) * (OVERLAY_NR - 1)
    fp = (psi / (2 * np.pi) % 1.0) * OVERLAY_NPHI
    i0 = np.clip(fr.astype(int), 0, OVERLAY_NR - 2)
    j0 = fp.astype(int) % OVERLAY_NPHI
    j1 = (j0 + 1) % OVERLAY_NPHI
    tr, tp = fr - i0, fp - np.floor(fp)
    return (ov[i0, j0] * (1 - tr) * (1 - tp) + ov[i0 + 1, j0] * tr * (1 - tp)
            + ov[i0, j1] * (1 - tr) * tp + ov[i0 + 1, j1] * tr * tp)


# ==========================================================================
# Screen-space entry glow
# ==========================================================================

def entry_glow(gx, gy, lobes, half_width=P.HALF_WIDTH, gain=GLOW_GAIN):
    """Additive glow at the lit zones' screen positions.

    Amplitude scales with the zone weight; the cos^14 cone keeps it off the
    sky.  This is the one screen-space element in the whole feed model, and it
    is what tells the viewer which way the light came from even when the disk
    geometry cannot put a stream there.
    """
    out = np.zeros(gx.shape + (3,), dtype=np.float64)
    if not lobes:
        return out
    ang = np.arctan2(gx, gy)                  # 0 = top, clockwise
    rad = np.hypot(gx, gy) / half_width
    edge = np.clip((rad - 0.45) / 0.55, 0.0, 1.0) ** 2
    tint = np.array(P.STREAM_TINT)
    for lobe in lobes:
        c = np.cos(ang - lobe.theta)
        cone = np.clip(c, 0.0, 1.0) ** GLOW_CONE
        out += (gain * lobe.weight * cone * edge)[:, :, None] * tint[None, None, :]
    return out
