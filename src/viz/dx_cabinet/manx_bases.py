"""Manx TT DX: each frame's cabinet matrix (camera space) -> cap/manxtt_xform.txt (no body turn: the poses are baked)."""
import sys
src = open('tilt.py').read(); exec(src.split('game = sys.argv[1]')[0])
F = frames('mx/rng/t.txt', 762, 1495, {'000296fc'})
with open('cap/manxtt_xform.txt', 'w') as f:
    f.write('0 0 0\n0\n0\n')
    for n in sorted(F): f.write(' '.join('%.7g' % x for x in F[n][0][3]) + '\n')
print(len(F), 'frames')
