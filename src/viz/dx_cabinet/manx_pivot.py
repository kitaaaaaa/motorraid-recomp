"""Manx TT DX cabinet, measured: the bike group of the cabinet pose meshes turns about one axis (tilt.py) through a
pivot p; each recorded frame's fit V = R V0 + t gives t = (I - R) p, solved for p by least squares over the frames
... no single pivot fits: the bike also shifts. So: the turn about the measured axis through the model origin, then a
shift measured for every recorded tilt (the bike group's vertices' best fit). Writes cap/manxtt_xform.txt for the
visualizer: axis, the shift table (negative count: x y z per tilt), the objects carried to the exact lean (every pose
mesh, caller 296fc, and the rider's parts, caller 5b70c), each frame's base matrix (kept from the old file). usage: manx_pivot.py <Manx TT rom image dir>"""
import sys, numpy as np
src = open('tilt.py').read(); exec(src.split('game = sys.argv[1]')[0])
F = frames('mx/rng/t.txt', 762, 1495, {'000296fc', '0005b70c'})
rom = mx.Rom(sys.argv[1], 0xBB00, 0x4140)
cache = {}
def verts(oba, cnt, tpa, tha):
    if oba not in cache:
        rom.model = lambda i, e=(tpa, tha, oba, cnt): e
        P = mx.parse_model(rom, 0, raw=True)
        cache[oba] = np.array([v for p in P for v in p[0]], float)
    return cache[oba]
ns = sorted(F)
d0 = next(d for d in F[ns[0]] if d[0] == '000296fc'); V0 = verts(d0[1], d0[2], d0[4], d0[5])
def fit(a, b):
    ac, bc = a - a.mean(0), b - b.mean(0); U, _, Wt = np.linalg.svd(ac.T @ bc)
    D = np.diag([1, 1, np.sign(np.linalg.det(Wt.T @ U.T))]); R = Wt.T @ D @ U.T
    return R, b.mean(0) - R @ a.mean(0)
Rs, cs, obas = [], [], set()
for n in ns:
    for d in F[n]: obas.add(d[1])
for n in ns:
    d = next(d for d in F[n] if d[0] == '000296fc'); V = verts(d[1], d[2], d[4], d[5])
    mv = np.linalg.norm(V - V0, axis=1) > 1e-3
    if mv.sum() < 3: Rs.append(np.eye(3)); cs.append(None); continue
    A, B = V0[mv], V[mv]; rng = np.random.default_rng(1); best = None
    for it in range(300):
        ix = rng.choice(len(A), 4, replace=False); R, t = fit(A[ix], B[ix])
        inl = np.linalg.norm((R @ A.T).T + t - B, axis=1) < 0.02
        if best is None or inl.sum() > best.sum(): best = inl
    R, t = fit(A[best], B[best]); Rs.append(R); cs.append((A[best], B[best]))
ang, axis, off = signed(Rs)
def rot(a):
    x, y, z = axis; c, s_, t_ = np.cos(a), np.sin(a), 1 - np.cos(a)
    return np.array([[t_*x*x+c, t_*x*y-s_*z, t_*x*z+s_*y], [t_*x*y+s_*z, t_*y*y+c, t_*y*z-s_*x], [t_*x*z-s_*y, t_*y*z+s_*x, t_*z*z+c]])
# per frame: the shift that, after the turn about the axis through the origin, best puts the bike group where the game
# drew it (its inlier vertices' mean)
tab = {0.0: np.zeros(3)}
err = []
for a, c in zip(ang, cs):
    if c is None: continue
    A, B = c; sh = B.mean(0) - rot(a) @ A.mean(0)
    err.append(np.sqrt(np.mean(np.sum(((rot(a) @ A.T).T + sh - B) ** 2, 1))))
    tab[round(float(a), 6)] = sh
tab = sorted(tab.items())
print('axis', np.round(axis, 4), 'shift table', len(tab), 'fit rms (bike group) max %.4f mean %.4f' % (max(err), np.mean(err)), 'objects', len(obas))
for a, sh in tab[::40]: print('  %6.2f deg  %s' % (np.degrees(a), np.round(sh, 3)))
NL = chr(10)
old = open('cap/manxtt_xform_old.txt').read().split(NL)
bases = [l for l in old[3:] if l.strip()][:len(ns)]
assert len(bases) == len(ns)
with open('cap/manxtt_xform.txt', 'w') as f:
    f.write('%.6f %.6f %.6f' % tuple(axis) + NL + '%d' % -len(tab) + NL)   # negative count: shifts in x y z
    for a, sh in tab: f.write('%.6f %.6f %.6f %.6f' % (a, sh[0], sh[1], sh[2]) + NL)
    f.write('%d' % len(obas) + NL + ' '.join('%x' % o for o in sorted(obas)) + NL)
    f.write(NL.join(bases) + NL)
