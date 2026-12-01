"""Which way a positive measured tilt leans the bike: toward the rider's right or left (cabinet model space).
forward = hips -> hands of the rider as drawn; right = up x forward (x right, y up, z forward); the bike's
up axis after the tilt's rotation, along right: > 0 = leans right."""
import sys, numpy as np
src = open('tilt.py').read(); exec(src.split('game = sys.argv[1]')[0])
import rmats as rm
def pos(m): return np.array(m[9:12])
for game, trace, lo, hi, cab_by, cab_id, rider_by, hips, hands in (
        ('motoraid', 'mr/rng3/t.txt', 1739, 2160, '00009560', 0xb626ff, '000095e8', 7, (11, 12)),
        ('manxtt', 'mx/rng/t.txt', 762, 1495, '000296fc', None, '0005b70c', 3, (11, 12))):
    F = frames(trace, lo, hi, {cab_by, rider_by})
    tilt = [float(l.split()[0]) for l in open('cap/%s_tilt.txt' % game)]
    ns = sorted(F); i = int(np.argmax(tilt)); n = ns[i]
    cab = next(d for d in F[n] if d[0] == cab_by and (cab_id is None or d[1] == cab_id))[3]
    ic = rm.inv(cab)
    rider = [d[3] for d in F[n] if d[0] == rider_by]
    P = lambda k: pos(rm.mul(ic, rider[k]))
    f = (P(hands[0]) + P(hands[1])) / 2 - P(hips); f[1] = 0; f /= np.linalg.norm(f)
    up = np.array([0, 1.0, 0]); right = np.cross(up, f)
    # the bike's rotation at that frame, as tilt.py measured it (signed angle about its axis): rebuild from the angle
    print(game, 'frame', n, 'tilt %+.1f deg' % np.degrees(tilt[i]), 'forward', np.round(f, 2), 'right', np.round(right, 2))
