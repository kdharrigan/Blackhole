import sys, numpy as np
sys.path.insert(0,'tools')
import bh_physics as P

# ---- Test 1: capture boundary must be b_crit = 3*sqrt(3)/2 ----------------
cfg = P.TraceConfig(r_escape=4000.0, max_steps=40000)
R = 2000.0
bs = np.linspace(P.B_CRIT-0.02, P.B_CRIT+0.02, 41)
pos = np.zeros((bs.size,3)); pos[:,0] = -R
d   = np.zeros((bs.size,3)); d[:,0] = 1.0
pos[:,1] = bs          # offset perpendicular -> impact parameter = b exactly
res = P.trace(pos, d, cfg)
cap = res['captured']
lastcap = bs[cap].max() if cap.any() else float('nan')
firstesc = bs[~cap].min() if (~cap).any() else float('nan')
print(f"T1 capture boundary in ({lastcap:.5f}, {firstesc:.5f})  target {P.B_CRIT:.5f}")
assert lastcap <= P.B_CRIT+1e-9 and firstesc > P.B_CRIT, "capture boundary misplaced"
assert abs(lastcap-P.B_CRIT) < 2e-3 and abs(firstesc-P.B_CRIT) < 2e-3, "boundary not sharp"

# ---- Test 2: weak-field deflection -> 4M/b = 2/b -------------------------
print("T2 weak-field deflection:")
for b in [20.0, 40.0, 80.0, 160.0]:
    p0 = np.array([[-R, b, 0.0]]); d0 = np.array([[1.0,0.0,0.0]])
    r = P.trace(p0, d0, P.TraceConfig(r_escape=4000.0, max_steps=20000))
    v = r['sky_dir'][0]
    defl = np.arctan2(-v[1], v[0])       # bent toward -y (toward the mass)
    m = P.M_BH/b
    exact = 4*m + (15*np.pi/4)*m**2 + (128/3)*m**3      # standard PN series
    print(f"   b={b:6.1f}  measured={defl:.6f}  series={exact:.6f}  err={100*(defl-exact)/exact:+.3f}%")
    assert abs(defl-exact)/exact < 0.004, "deflection off"

# ---- Test 3: g-factor extremes at the ISCO -> ratio 3, g^4 ratio 81 ------
phi = np.array([0.0]); r3 = np.array([3.0])
appro = np.array([[ 0.0,-1.0,0.0]])   # ray_dir = -n_hat, n_hat=+phi_hat=(0,1,0)
reced = np.array([[ 0.0, 1.0,0.0]])
ga = P.g_factor(r3, phi, appro)[0]; gr = P.g_factor(r3, phi, reced)[0]
print(f"T3 g approach={ga:.4f} recede={gr:.4f} ratio={ga/gr:.3f} g^4 ratio={(ga/gr)**4:.1f}")
assert abs(ga-1.41421)<1e-3 and abs(gr-0.47140)<1e-3
assert abs((ga/gr)**4 - 81.0) < 0.5

# ---- Test 4: photon sphere -- a ray at exactly b_crit should wind a lot --
p0 = np.array([[-R, P.B_CRIT*1.0000001, 0.0]]); d0=np.array([[1.0,0,0]])
r = P.trace(p0, d0, P.TraceConfig(r_escape=4000.0, max_steps=80000))
print("T4 near-critical ray captured =", bool(r['captured'][0]), "escaped =", bool(r['escaped'][0]))

print("\nALL GEODESIC TESTS PASSED")
