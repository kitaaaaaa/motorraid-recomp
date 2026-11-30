"""Stage 7 collision: Manx TT course 2's ground and walls, rebuilt in Motor Raid's collision format.

usage: python tools/manxcourse.py <manx rom dir> <out.bin>
Reads Manx TT's copro ROM (mpr-18761.28 / mpr-18762.29) and writes the blob src/board/manx.c loads.

Manx TT (verified from its ROMs and a traced demo frame): course 2's section table is at copro word 0x20ED0
(prog 0x3ABFC points to it): 180 entries {quad count, quads (byte address), attributes (byte address), 0}.
A quad is 16 words: 4 corners (x, y, z), then a plane (a, b, c, d). Attributes: 0x800000 set = wall (vertical);
bits 16-17 set = the strips between road and wall; otherwise road. Every section shares corners with the next.

Motor Raid (verified on its stages): the TGP's collision commands take six per-stage tables from the copro
directory (word table * 16 + stage): 0x00 lists {count, quad numbers}, 0x10 quads (4 corners, unit normal,
attribute: 2 road, 6 the strips beside it, 1 walls; corners wound clockwise seen from above), 0x20 / 0x30 the
segment test of command 0x3B (empty here: cells 0 = no hit), 0x40 {section count, 0..n-1}, 0x50 per section
{end right, end left, start left, start right (x, 0, z), normal (0, 1, 0), 0}. The i960 finds a ground list
through grid A (16-unit cells, header {w, h, x cell, z cell, cells}, origin -0x800 + cell * 16) and the
segment lists through grid B (32-unit cells, origin (v - 0x80) * 32).
Cell lists: every quad whose x/z box reaches within 1 unit of the cell (on Motor Raid's stages this never
leaves out a quad the game lists; it adds some that the game's tighter test leaves out).
"""
import math
import os
import struct
import sys

COPRO_BASE = 0x100000          # copro words: free in the port (Motor Raid's copro ROM is 0x80000 words)
GRID_BASE = 0x7000000          # i960 address of the grids (unused by the board; mapped by src/board/manx.c)
SECTIONS_AT, SECTIONS = 0x20ED0, 180
PATH_NODES = 400               # the most nodes a Motor Raid stage's racing line has (stages 0 and 3: 399)
# Manx TT is larger than Motor Raid: its road measures 138.9 units wall to wall (median over course 2), Motor
# Raid's 36.8 (median of stages 0-4 and 6: 45.4 54.7 36.0 31.9 32.4 37.6). The course is scaled to Motor
# Raid's road width, then halved (the user's choice: a lap is still about twice Motor Raid's longest);
# src/board/manx.c scales the course models by the same factor (from the header).
SCALE = 36.8 / 138.9 / 2
LINE_TABLE = 0x2C470           # Manx TT prog: course 2's rider lines, 12 bytes each
GRID_BACK, GRID_AHEAD, GRID_BLEND = 10, 2, 4   # path nodes moved to the road's middle for the grid (see below)


def load32_word(d, even, odd):
    e = open(os.path.join(d, even), 'rb').read()
    o = open(os.path.join(d, odd), 'rb').read()
    out = bytearray(len(e) * 2)
    for i in range(0, len(e), 2):
        out[i * 2:i * 2 + 2] = e[i:i + 2]
        out[i * 2 + 2:i * 2 + 4] = o[i:i + 2]
    return out


def main():
    src, out = sys.argv[1], sys.argv[2]
    c = load32_word(src, 'mpr-18761.28', 'mpr-18762.29')
    prog = load32_word(src, 'epr-18822d.12', 'epr-18823d.13') + load32_word(src, 'epr-18824d.14', 'epr-18825d.15')
    data = load32_word(src, 'mpr-18751.10', 'mpr-18752.11')       # data ROM 0x2000000-0x23FFFFF
    W = lambda a: struct.unpack_from('<I', c, 4 * a)[0]
    F = lambda a: struct.unpack_from('<f', c, 4 * a)[0]

    # Manx TT's walls are flat 32-unit strips outside the verge whose plane holds a horizontal push direction
    # (toward the road); Motor Raid's are vertical, with a segment record each. So a Manx wall strip becomes
    # ground (attribute 6, like the strips beside the road) and a wall record on its inner edge.
    quads = []          # (corners[4] of (x, y, z), normal, attribute, section)
    pushes = []         # (corners, push direction x/z) of the Manx wall strips
    wall_push = {}      # quad index -> (push direction, triangle)
    for s in range(SECTIONS):
        n, qp, ap = W(SECTIONS_AT + 4 * s), W(SECTIONS_AT + 4 * s + 1) // 4, W(SECTIONS_AT + 4 * s + 2) // 4
        for k in range(n):
            q = qp + 16 * k
            cs = [(F(q + 3 * j) * SCALE, F(q + 3 * j + 1) * SCALE, F(q + 3 * j + 2) * SCALE) for j in range(4)]
            # triangles: Manx TT leaves corner 3 at (0, 0, 0) (75 of course 2's quads); Motor Raid repeats corner 0
            # there (every stage). Taken as written, the zero corner made slivers out to the world origin.
            tri = (F(q + 9), F(q + 10), F(q + 11)) == (0.0, 0.0, 0.0)
            if tri: cs[3] = cs[0]
            at = W(ap + k)
            if at & 0x800000:
                a, cc = F(q + 12), F(q + 14)
                l = math.hypot(a, cc)
                pushes.append((cs, (a / l, cc / l)))
            mr = 1 if at & 0x800000 else (6 if at & 0x30000 else 2)
            if sum(cs[j][0] * cs[(j + 1) % 4][2] - cs[(j + 1) % 4][0] * cs[j][2] for j in range(4)) > 0:
                # Motor Raid's winding (a triangle keeps corner 3 = corner 0)
                cs = [cs[0], cs[2], cs[1], cs[0]] if tri else [cs[0], cs[3], cs[2], cs[1]]
            # normal from the corners (diagonals' cross product), facing up
            d1 = [cs[2][i] - cs[0][i] for i in range(3)]; d2 = [cs[3][i] - cs[1][i] for i in range(3)]
            nv = (d1[1] * d2[2] - d1[2] * d2[1], d1[2] * d2[0] - d1[0] * d2[2], d1[0] * d2[1] - d1[1] * d2[0])
            l = math.sqrt(sum(v * v for v in nv))
            nv = tuple(v / l for v in nv)
            if nv[1] < 0: nv = tuple(-v for v in nv)
            quads.append((cs, nv, mr, s))
            if mr == 1: wall_push[len(quads) - 1] = (pushes[-1][1], tri)

    # Walls: detected the Manx TT way, answered the Motor Raid way. Manx TT's wall strips stay as they are
    # (flat ground, attribute 1); src/board/manx.c finds a bike's next-frame wheel point inside one and turns the
    # bike's velocity so the point stays on the strip's inner edge, the line Manx TT measures its wall distance
    # from (a wall between two roads, like the pit-lane wall, is two strips back to back, one facing each road).
    # The bike keeps its speed along the wall: Motor Raid's grind.

    # section boundaries: the corners section s shares with section s - 1, its two farthest points
    pts = [set() for _ in range(SECTIONS)]
    for cs, _, _, s in quads:
        for p in cs: pts[s].add((round(p[0], 3), round(p[2], 3)))
    edges = []
    for s in range(SECTIONS):
        sh = list(pts[s] & pts[s - 1])
        best = max(((p, q) for p in sh for q in sh), key=lambda pq: math.dist(pq[0], pq[1]))
        edges.append(best)
    mid = lambda e: ((e[0][0] + e[1][0]) / 2, (e[0][1] + e[1][1]) / 2)
    sect = []
    for s in range(SECTIONS):
        st, en = edges[s], edges[(s + 1) % SECTIONS]
        (sx, sz), (ex, ez) = mid(st), mid(en)
        rx, rz = -(ez - sz), ex - sx                     # right = direction x up
        side = lambda e: (e[0], e[1]) if (e[0][0] - mid(e)[0]) * rx + (e[0][1] - mid(e)[1]) * rz > 0 else (e[1], e[0])
        sr, sl = side(st)
        er, el = side(en)
        rec = [er, el, sl, sr]
        wind = sum(rec[j][0] * rec[(j + 1) % 4][1] - rec[(j + 1) % 4][0] * rec[j][1] for j in range(4))
        assert wind < 0, ('section winding', s)
        sect.append(rec)

    # copro tables
    cw = []
    def at(): return COPRO_BASE + len(cw)
    t10 = at()
    for cs, nrm, mr, _ in quads:
        for p in cs: cw += [struct.unpack('<I', struct.pack('<f', v))[0] for v in p]
        cw += [struct.unpack('<I', struct.pack('<f', v))[0] for v in nrm]
        cw.append(mr)
    # segment walls for command 0x3B (records {x0, z0, x1, z1, height, angle, normal}, tables 0x20/0x30, grid B):
    # none. Manx TT has no such walls, and records built from its strips trapped a bike that got behind one.
    walls = []
    t20 = at(); cw.append(0)          # list offset 0 = no walls (grid B cell 0)
    t30 = at()
    for x0, z0, x1, z1, y, ang, nx, nz in walls:
        cw += [struct.unpack('<I', struct.pack('<f', v))[0] for v in (x0, z0, x1, z1, y)]
        cw.append(ang & 0xffffffff)
        cw += [struct.unpack('<I', struct.pack('<f', v))[0] for v in (nx, nz)]
    t40 = at(); cw += [SECTIONS] + list(range(SECTIONS))
    t50 = at()
    one = struct.unpack('<I', struct.pack('<f', 1.0))[0]
    for rec in sect:
        for x, z in rec: cw += [struct.unpack('<I', struct.pack('<f', v))[0] for v in (x, 0.0, z)]
        cw += [0, one, 0, 0]
    t00 = at(); cw.append(0)          # list offset 0 = no ground (grid cell 0)

    # grid A
    xs = [p[0] for cs, _, _, _ in quads for p in cs]; zs = [p[2] for cs, _, _, _ in quads for p in cs]
    ox = math.floor((min(xs) + 0x800) / 16) - 1
    oz = math.floor((min(zs) + 0x800) / 16) - 1
    X0, Z0 = -0x800 + ox * 16, -0x800 + oz * 16
    w = int((max(xs) - X0) // 16) + 2
    h = int((max(zs) - Z0) // 16) + 2
    cells = [[] for _ in range(w * h)]
    for i, (cs, _, _, _) in enumerate(quads):
        x0, x1 = min(p[0] for p in cs) - 1, max(p[0] for p in cs) + 1
        z0, z1 = min(p[2] for p in cs) - 1, max(p[2] for p in cs) + 1
        for r in range(max(0, int((z0 - Z0) // 16)), min(h, int((z1 - Z0) // 16) + 1)):
            for col in range(max(0, int((x0 - X0) // 16)), min(w, int((x1 - X0) // 16) + 1)):
                cells[r * w + col].append(i)
    offs = {}
    cellv = []
    for L in cells:
        if not L: cellv.append(0); continue
        key = tuple(L)
        if key not in offs:
            offs[key] = at() - t00
            cw += [len(L)] + list(L)
        cellv.append(offs[key])
    # grid B: 32-unit cells, origin (v - 0x80) * 32, lists into table 0x20 of the walls (table 0x30 records)
    bx = math.floor(min(xs) / 32) - 1 + 0x80
    bz = math.floor(min(zs) / 32) - 1 + 0x80
    BX0, BZ0 = (bx - 0x80) * 32, (bz - 0x80) * 32
    bw = int((max(xs) - BX0) // 32) + 2
    bh = int((max(zs) - BZ0) // 32) + 2
    bcells = [[] for _ in range(bw * bh)]
    for i, (x0, z0, x1, z1, _, _, _, _) in enumerate(walls):
        for r in range(max(0, int((min(z0, z1) - 1 - BZ0) // 32)), min(bh, int((max(z0, z1) + 1 - BZ0) // 32) + 1)):
            for col in range(max(0, int((min(x0, x1) - 1 - BX0) // 32)), min(bw, int((max(x0, x1) + 1 - BX0) // 32) + 1)):
                bcells[r * bw + col].append(i)
    boffs = {}
    bcellv = []
    for L in bcells:
        if not L: bcellv.append(0); continue
        key = tuple(L)
        if key not in boffs:
            boffs[key] = at() - t20
            cw += [len(L)] + list(L)
        bcellv.append(boffs[key])

    ga = GRID_BASE
    gb = ga + 0x20 + 4 * w * h
    grid = struct.pack('<5I3I', w, h, ox & 0xffffffff, oz & 0xffffffff, ga + 0x20, 0, 0, 0)
    grid += struct.pack('<%dI' % len(cellv), *cellv)
    grid += struct.pack('<5I3I', bw, bh, bx & 0xffffffff, bz & 0xffffffff, gb + 0x20, 0, 0, 0) + struct.pack('<%dI' % len(bcellv), *bcellv)

    # racing line (Motor Raid: prog 0x21F440[stage] -> a ring of 20-byte nodes {x, z, heading, previous, next},
    # 200-400 per stage, heading = 16-bit angle of atan2(-dx, dz)): Manx TT's own line, the first of course 2's
    # rider lines (prog LINE_TABLE: {data ROM address, points, start point}; points 10 units apart, a closed
    # loop, starting at the start line on the track, not the pit lane), resampled to PATH_NODES nodes
    lp, ln = struct.unpack_from('<2I', prog, LINE_TABLE)
    ctr = [(struct.unpack_from('<f', data, lp - 0x2000000 + 12 * i)[0] * SCALE,
            struct.unpack_from('<f', data, lp - 0x2000000 + 12 * i + 8)[0] * SCALE) for i in range(ln)]
    seg = [math.dist(ctr[i], ctr[(i + 1) % ln]) for i in range(ln)]
    total = sum(seg)
    nodes = []
    s, acc = 0, 0.0
    for k in range(PATH_NODES):
        d = total * k / PATH_NODES
        while acc + seg[s] < d: acc += seg[s]; s += 1
        t = (d - acc) / seg[s]
        a, b = ctr[s], ctr[(s + 1) % ln]
        nodes.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
    # the starting grid: Motor Raid lines its 10 racers up (rows of 4, 4, 2, about 4.5 apart across) on the
    # racing line a few nodes before node 0 (measured: 4-6 nodes back). Manx TT's line runs near one side of the
    # start straight, so there the nodes move to the middle of the road (measured from the ground: the extent of
    # road and verge either side before a wall strip or no ground), blending back to Manx TT's line around it.
    ground = [(cs, mr) for cs, _, mr, _ in quads]
    def surface(x, z):
        for cs, mr in ground:
            v = [(cs[(j + 1) % 4][0] - cs[j][0]) * (z - cs[j][2]) - (cs[(j + 1) % 4][2] - cs[j][2]) * (x - cs[j][0]) for j in range(4)]
            if all(t <= 0 for t in v) or all(t >= 0 for t in v): return mr
        return None
    def road_middle(k):
        (x, z), (ax, az), (bx_, bz_) = nodes[k], nodes[k - 1], nodes[(k + 1) % PATH_NODES]
        lx, lz = -(bz_ - az), bx_ - ax
        l = math.hypot(lx, lz); lx /= l; lz /= l
        ext = []
        for sgn in (1, -1):
            t = 0.0
            while t < 60 and surface(x + lx * sgn * (t + 0.25), z + lz * sgn * (t + 0.25)) in (2, 6): t += 0.25
            ext.append(t * sgn)
        m = (ext[0] + ext[1]) / 2
        return x + lx * m, z + lz * m, ext[0] - ext[1]
    for k in range(-GRID_BACK - GRID_BLEND, GRID_AHEAD + GRID_BLEND + 1):
        blend = 1.0 if -GRID_BACK <= k <= GRID_AHEAD else 1 - (min(abs(k + GRID_BACK), abs(k - GRID_AHEAD)) / (GRID_BLEND + 1))
        mx, mz, width = road_middle(k % PATH_NODES)
        x, z = nodes[k % PATH_NODES]
        nodes[k % PATH_NODES] = (x + (mx - x) * blend, z + (mz - z) * blend)
    path = gb + 0x20 + 4 * bw * bh
    pw = b''
    for k, (x, z) in enumerate(nodes):
        (px, pz), (nx, nz) = nodes[k - 1], nodes[(k + 1) % PATH_NODES]
        ang = round(math.degrees(math.atan2(-(nx - px), nz - pz)) % 360 / 360 * 65536) & 0xffff
        pw += struct.pack('<2f3I', x, z, ang, path + 20 * ((k - 1) % PATH_NODES), path + 20 * ((k + 1) % PATH_NODES))
    grid += pw

    hdr = struct.pack('<4s11I', b'MXC1', COPRO_BASE, len(cw), GRID_BASE, len(grid), ga, gb, t00, t10, t20, t30, t40)
    # per quad, for src/board/manx.c's wall test: {push x, push z, inner, outer} for a Manx wall strip (inner /
    # outer = the push coordinate of its inner edge, the line Manx TT measures a point's distance from, and of its
    # back edge), zeros for other quads
    wt = b''
    for i, (cs, _, mr, _) in enumerate(quads):
        if i in wall_push:
            (px, pz), _ = wall_push[i]
            dots = [p[0] * px + p[2] * pz for p in cs]
            wt += struct.pack('<4f', px, pz, max(dots), min(dots))
        else:
            wt += struct.pack('<4f', 0.0, 0.0, 0.0, 0.0)
    hdr += struct.pack('<3If2I', t50, SECTIONS, path, SCALE, len(quads), 0)
    open(out, 'wb').write(hdr + struct.pack('<%dI' % len(cw), *cw) + grid + wt)
    print('%d quads, %d sections, %d lists, grid A %dx%d (origin %d, %d), copro words %d, grid bytes %d, '
          'path %d nodes %.1f apart, start (%.1f, %.1f)' % (len(quads), SECTIONS, len(offs), w, h, X0, Z0, len(cw),
                                                            len(grid), PATH_NODES, total / PATH_NODES, *nodes[0]))


if __name__ == '__main__':
    main()
