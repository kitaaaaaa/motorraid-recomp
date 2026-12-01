"""Cabinet tilt per recorded frame (signed angle of the bike part about its pivot axis vs the first frame).
usage: tilt.py motoraid
       tilt.py manxtt <Manx TT rom image dir: prog.bin, poly.bin, tex.bin from tools/m2rom.py>
Run in the folder that holds the traces (mr/rng3/t.txt, mx/rng/t.txt) and cap/."""
import os, sys, struct, json, numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)) if '__file__' in globals() else '.'
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools')); sys.path.insert(0, HERE)   # the repo's tools/; rmats.py here
import m2export as mx, rmats as rm
f32 = lambda x: struct.unpack('<f', struct.pack('<I', int(x, 16)))[0]
def frames(trace, lo, hi, callers):
    out, cur, mat = {}, None, None
    for l in open(trace):
        if l.startswith('FRAME'): cur = int(l.split()[1]); continue
        if cur is None or not (lo <= cur <= hi) or not l.startswith('T '): continue
        a, b = l.split(' : '); w = b.split(); by = a.split(' by ')[1].split()[0]
        if ' op 0b ' in a: mat = [f32(x) for x in w]
        if ' op 01 ' in a and by in callers: out.setdefault(cur, []).append((by, int(w[2], 16), int(w[3], 16), mat, int(w[0], 16), int(w[1], 16)))
    return out
def R3(m): return np.array([[m[0], m[3], m[6]], [m[1], m[4], m[7]], [m[2], m[5], m[8]]])
def angle_axis(R):
    ang = np.arccos(np.clip((np.trace(R) - 1) / 2, -1, 1))
    ax = np.array([R[2, 1] - R[1, 2], R[0, 2] - R[2, 0], R[1, 0] - R[0, 1]])
    n = np.linalg.norm(ax); return ang, (ax / n if n > 1e-9 else np.zeros(3))
def signed(rs):
    """rotation per frame -> signed angle about the dominant axis"""
    vecs = [a * x for a, x in (angle_axis(R) for R in rs)]
    V = np.array(vecs); axis = np.linalg.svd(V)[2][0] if np.abs(V).max() > 0 else np.array([0, 0, 1.0])
    off = max(float(np.linalg.norm(v - (v @ axis) * axis)) for v in V)
    return [float(v @ axis) for v in V], axis, off
game = sys.argv[1]
if game == 'motoraid':
    F = frames('mr/rng3/t.txt', 1739, 2160, {'00009560'})
    rel = []
    for n in sorted(F):
        base = next(d for d in F[n] if d[1] == 0xb626ff)[3]; body = next(d for d in F[n] if d[1] == 0xb62be8)[3]
        rel.append(R3(rm.mul(rm.inv(base), body)))
    rs = rel   # the body against the base, both modelled in the cabinet's own space: identity = upright
    cams = [None] * len(rel); rigid = [True] * len(rel)
else:
    F = frames('mx/rng/t.txt', 762, 1495, {'000296fc'})
    rom = mx.Rom(sys.argv[2], 0xBB00, 0x4140)
    cache = {}
    def verts(oba, cnt, tpa, tha):
        if oba not in cache:
            rom.model = lambda i, e=(tpa, tha, oba, cnt): e
            P = mx.parse_model(rom, 0, raw=True)
            cache[oba] = np.array([v for p in P for v in p[0]], float)
        return cache[oba]
    ns = sorted(F); d0 = F[ns[0]][0]; V0 = verts(d0[1], d0[2], d0[4], d0[5])
    rs, rigid, cams = [], [], []
    for n in ns:
        cams.append(F[n][0][3])
        d = F[n][0]; V = verts(d[1], d[2], d[4], d[5])
        mv = np.linalg.norm(V - V0, axis=1) > 1e-3
        if mv.sum() < 3: rs.append(np.eye(3)); rigid.append(True); continue
        # the bike: the largest group of moved vertices that turns as one piece (a second, smaller group under the
        # seat moves differently); sampled fits, then refit on the group
        A, B = V0[mv], V[mv]; rng = np.random.default_rng(1); best = None
        def fit(a, b):
            ac, bc = a - a.mean(0), b - b.mean(0); U, _, Wt = np.linalg.svd(ac.T @ bc)
            D = np.diag([1, 1, np.sign(np.linalg.det(Wt.T @ U.T))]); R = Wt.T @ D @ U.T
            return R, b.mean(0) - R @ a.mean(0)
        for it in range(300):
            ix = rng.choice(len(A), 4, replace=False); R, t = fit(A[ix], B[ix])
            inl = np.linalg.norm((R @ A.T).T + t - B, axis=1) < 0.02
            if best is None or inl.sum() > best.sum(): best = inl
        R, t = fit(A[best], B[best])
        rigid.append(best.sum() >= 1000)
        rs.append(R)
ang, axis, off = signed(rs)
print(game, 'frames', len(ang), 'axis', np.round(axis, 3), 'off-axis %.4f rad' % off, 'tilt range %.2f..%.2f deg' % (np.degrees(min(ang)), np.degrees(max(ang))))
# frames the physics may show: rigid tilt, the rider already on (from the first lean past 1 degree), same camera
first = next(i for i, a in enumerate(ang) if abs(a) > np.radians(1.0))
ref = cams[first]
print("rigid", sum(rigid), "samecam", sum(1 for c in cams if ref is None or max(abs(x - y) for x, y in zip(c, ref)) < 1e-3), "len", len(rigid), len(cams), len(ang))
use = [i >= first and rigid[i] and (ref is None or max(abs(x - y) for x, y in zip(cams[i], ref)) < 1e-3) for i in range(len(ang))]
print('usable frames', sum(use), 'from index', first, 'tilt %.2f..%.2f deg' % (np.degrees(min(a for a, u in zip(ang, use) if u)), np.degrees(max(a for a, u in zip(ang, use) if u))))
open('cap/%s_tilt.txt' % game, 'w').write(''.join('%.6f %d\n' % (a, u) for a, u in zip(ang, use)))
