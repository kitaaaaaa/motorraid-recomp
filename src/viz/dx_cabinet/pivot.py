"""Motor Raid DX cabinet, measured: the bike body (vs the base) turns about `axis` through the base's origin and slides
sideways by x(tilt) (only x; mirrored: x(-a) = -x(a)). Writes cap/motoraid_xform.txt for the visualizer:
  axis; slide table (tilt rad, x) from every frame, both sides mirrored in; objects carried by the body (body, steps,
  rider parts); each frame's base matrix (camera space)."""
import sys, numpy as np
src = open('tilt.py').read(); exec(src.split('game = sys.argv[1]')[0])
import rmats as rm
F = frames('mr/rng3/t.txt', 1739, 2160, {'00009560', '000095e8'})
ns = sorted(F); rs, bases, slide, obas = [], [], {}, set()
ang = [float(l.split()[0]) for l in open('cap/motoraid_tilt.txt')]
for i, n in enumerate(ns):
    base = next(d for d in F[n] if d[1] == 0xb626ff)[3]; body = next(d for d in F[n] if d[1] == 0xb62be8)[3]
    rel = rm.mul(rm.inv(base), body); rs.append(R3(rel)); bases.append(base)
    assert abs(rel[10]) < 1e-3 and abs(rel[11]) < 1e-3, 'slide not along x'
    a = round(ang[i], 6); slide[a] = rel[9]; slide[-a] = -rel[9]
    for d in F[n]:
        if d[1] not in (0xb626ff, 0x8e2bc3): obas.add(d[1])   # the base and the 0x823 squares (shadow, backdrop) stay
_, axis, _ = signed(rs)
tab = sorted(slide.items())
print('axis', np.round(axis, 4), 'slide samples', len(tab), 'range %.2f..%.2f deg' % (np.degrees(tab[0][0]), np.degrees(tab[-1][0])))
print('carried', sorted(hex(o) for o in obas))
with open('cap/motoraid_xform.txt', 'w') as f:
    f.write('%f %f %f\n%d\n' % (*axis, len(tab)))
    for a, x in tab: f.write('%.7f %.6f\n' % (a, x))
    f.write('%d %s\n' % (len(obas), ' '.join('%x' % o for o in sorted(obas))))
    for b in bases: f.write(' '.join('%.7g' % x for x in b) + '\n')
