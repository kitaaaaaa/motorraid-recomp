"""The rest of the DX cabinet (PTV with billboard and screen, front cabinet, coin chute tower, rear base), measured from
the owner's manuals' drawings (backup.segakore.fr sauservice manuals), in the game cabinet model's own space.

Drawings, measured in their own pixels (side view drawn on its side: height runs along image x, depth along image y):
  Manx TT DX:   MDscan/MD59.gif  (18. PARTS LIST (1) TOP ASSY MANX T.T DX)  -- plan view (right) and side view (left)
  Motor Raid DX: MRXJPG/PL1.JPG  (TOP ASSY MOTOR RAID DLX)                    -- the same layout
  PTV front / side (screen opening, mask, billboard): MRXJPG/assyptvpl.JPG (ASSY PTV); Manx's MD65 is the same drawing
Scale and place (user's choice, 2026-11-30: the handlebars): the drawing's grip ends land on the game model's grip ends;
one scale = the game's grip span / the drawing's grip span (all three axes; the drawings' pixels are square).

Output: one line per quad, game-model (anchor object) space:
  kind a b c d  nx ny nz  x0 y0 z0  x1 y1 z1  x2 y2 z2  x3 y3 z3  u0 v0 u1 v1 u2 v2 u3 v3
kind (low 4 bits; bits 4-8: the polygon's distance coefficient, attr bits 27-31) 0 flat colour: a b c = the photo's colour (8-bit; the visualizer uses the game palette's nearest polygon colour);
kind 1 the game's own texture: a b c d = its texture header, u v = texels / 512; kind 2 panel art (art.py atlas,
u v 0..1 of the atlas); kind 3 the screen (u, v 0..1 from its top left, as the player sees it); kind 4 the screen
surround (the palette's darkest colour). Panel colours and art: read off the cabinet photos (art.py);
normals point INTO the solid (the Model 2 polygon data convention, as the game's own base model stores them)."""
import sys, math
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
import art

GAMES = {
    # drawing px: X right (player's right) from the centre line, D rearward (side-view image y), H up from the floor
    'manxtt': dict(
        k=6.25 / 77.0,                        # game grip span (end caps, +-3.12 at y 8.65 z 1.35) / drawing grip span
        grip=(0.0, 157 - 52, 212), game_grip=(0.0, 8.65, 1.35),
        cx=424.5, floor=52,                   # plan centre line (image x), side-view floor (image x)
        ptv=dict(x=(350.5, 498.5), d=(33, 101.5), h=(64, 269.5)),
        billboard=[(70.8, 270), (98, 322), (117, 322), (117, 275), (104, 270)],   # (D, image x) round the side profile
        front=dict(x=(351, 498), prof=[(101.5, 63), (150, 63), (150, 130), (128, 150), (101.5, 150)]),
        coin=dict(x=(481, 512), d=(169, 205), h=(52, 150)),
        base_front=dict(x=(371, 481), d=(151, 228), h=(52, 84)),
        base_mid=dict(x=(371, 481), d=(228, 291), h=(52, 63)),
        base_rear=dict(outline=[(353, 291), (501, 291), (501, 343), (482, 362), (372, 362), (353, 343)], h=(52, 63)),
    ),
    'motoraid': dict(
        k=21.07 / 78.0,                       # game grip span (outer ends x -11.03 / 10.04 at y 3.9, z ~13.77) / drawing's
        grip=(0.0, 173.5 - 44.1, 210), game_grip=(0.0, 3.9, 13.77),
        cx=463.0, floor=44.1, dplan=20.0,     # plan y + 20 = side-view y (this drawing's two views are offset)
        ptv=dict(x=(385, 541), d=(40.5, 112.5), h=(56, 272)),
        billboard=[(79.5, 272), (107.5, 326), (130, 326), (130, 277), (117, 272)],
        front=dict(x=(386, 540), prof=[(112.5, 56), (165, 56), (165, 127), (136, 146), (112.5, 146)]),
        coin=dict(x=(522, 552), d=(167, 204), h=(44.1, 146), plan_d=True),
        base_front=dict(x=(406.5, 520), d=(150, 290), h=(44.1, 75), plan_d=True),
        base_rear=dict(outline=[(386, 290), (540, 290), (540, 349), (519, 370), (407.5, 370), (386, 352)], h=(44.1, 52), plan_d=True),
    ),
}
# ASSY PTV (assyptvpl.JPG) front view: body x 237..401.5, body bottom y 413.5, top 186.5; mask outer x 244..395,
# y 186.5..316.5; screen x 246.5..392.5, y 196.5..306.5.  Side view: body back x 52, front 132, mask plane 127.5.
MASK_U, MASK_V = ((244 - 237) / 164.5, (395 - 237) / 164.5), ((413.5 - 316.5) / 227, (413.5 - 186.5) / 227)
SCR_U, SCR_V = ((246.5 - 237) / 164.5, (392.5 - 237) / 164.5), ((413.5 - 306.5) / 227, (413.5 - 196.5) / 227)
RECESS = 4.5 / 80                                   # of the body's depth

game = sys.argv[1]; G = GAMES[game]; out = sys.argv[2]
k = G['k']
def P(X, H, D):
    """drawing (X from centre, H above floor, D rearward; px) -> game model space"""
    gx, gh, gd = G['grip']; ox, oy, oz = G['game_grip']
    return (ox + k * (X - gx), oy + k * (H - gh), oz - k * (D - gd))
def px(xi): return xi - G['cx']                   # plan image x -> X
def ph(xi): return xi - G['floor']                # side image x -> H
def pd(yi, plan=False): return yi + (G.get('dplan', 0.0) if plan else 0.0)

quads = []
TILE = 12.0                                         # drawing px: faces cut into tiles about this size (painter's sort)
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def norm(a): l = math.sqrt(dot(a, a)); return (a[0] / l, a[1] / l, a[2] / l)

def clip(poly, axis, val, keep_ge):
    outp = []
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        ia, ib = (a[axis] >= val) == keep_ge, (b[axis] >= val) == keep_ge
        if ia: outp.append(a)
        if ia != ib:
            t = (val - a[axis]) / (b[axis] - a[axis]); outp.append(tuple(a[j] + t * (b[j] - a[j]) for j in range(len(a))))
    return outp

def face(poly3, inside, mat, uvfn=None):
    """a planar convex polygon given in drawing coords (X, H, D); 'inside' a point inside the solid. Tiled, then each
    tile fanned into quads (a triangle as a quad with its last corner repeated)."""
    n = norm(cross(sub(poly3[1], poly3[0]), sub(poly3[2], poly3[0])))
    if dot(n, sub(inside, poly3[0])) < 0: n = (-n[0], -n[1], -n[2])        # into the solid (drawing coords)
    # tile in the two axes the face spans most
    ax = sorted(range(3), key=lambda a: abs(n[a]))[:2]
    lo = [min(p[a] for p in poly3) for a in ax]; hi = [max(p[a] for p in poly3) for a in ax]
    na = [max(1, math.ceil((hi[i] - lo[i]) / TILE)) for i in range(2)]
    for i in range(na[0]):
        for j in range(na[1]):
            c = list(poly3)
            for (a, l, h, cnt, idx) in ((ax[0], lo[0], hi[0], na[0], i), (ax[1], lo[1], hi[1], na[1], j)):
                s0, s1 = l + (h - l) * idx / cnt, l + (h - l) * (idx + 1) / cnt
                if idx > 0: c = clip(c, a, s0, True)
                if c and idx < cnt - 1: c = clip(c, a, s1, False)
            if len(c) < 3: continue
            for t in range(1, len(c) - 1, 2):
                q = [c[0], c[t], c[t + 1], c[t + 2] if t + 2 < len(c) else c[t + 1]]
                quads.append((mat, q, uvfn, n))
    return n

def box(x0, x1, h0, h1, d0, d1, mat=0, skip=(), mats=None):
    inside = ((x0 + x1) / 2, (h0 + h1) / 2, (d0 + d1) / 2)
    F = {'left': [(x0, h0, d0), (x0, h1, d0), (x0, h1, d1), (x0, h0, d1)], 'right': [(x1, h0, d0), (x1, h1, d0), (x1, h1, d1), (x1, h0, d1)],
         'bottom': [(x0, h0, d0), (x1, h0, d0), (x1, h0, d1), (x0, h0, d1)], 'top': [(x0, h1, d0), (x1, h1, d0), (x1, h1, d1), (x0, h1, d1)],
         'front': [(x0, h0, d0), (x1, h0, d0), (x1, h1, d0), (x0, h1, d0)], 'back': [(x0, h0, d1), (x1, h0, d1), (x1, h1, d1), (x0, h1, d1)]}
    # 'front' = smaller D (toward the screen side of the machine), 'back' = larger D (toward the rider)
    for name, f in F.items():
        if name not in skip: face(f, inside, *(mats.get(name, (mat, None)) if mats else (mat, None)))

def prism_x(prof, x0, x1, mat=0, ends=None, edges=None):
    """side profile [(D, H)] (convex) extruded across X x0..x1"""
    cd = sum(p[0] for p in prof) / len(prof); ch = sum(p[1] for p in prof) / len(prof)
    inside = ((x0 + x1) / 2, ch, cd)
    e0, e1 = ends if ends else ((mat, None), (mat, None))
    face([(x0, h, d) for d, h in prof], inside, *e0); face([(x1, h, d) for d, h in prof], inside, *e1)
    for i in range(len(prof)):
        (da, ha), (db, hb) = prof[i], prof[(i + 1) % len(prof)]
        face([(x0, ha, da), (x1, ha, da), (x1, hb, db), (x0, hb, db)], inside, *(edges[i] if edges else (mat, None)))

def prism_h(outline, h0, h1, mat=0):
    """plan outline [(X, D)] (convex) extruded from H h0 to h1"""
    cx = sum(p[0] for p in outline) / len(outline); cd = sum(p[1] for p in outline) / len(outline)
    inside = (cx, (h0 + h1) / 2, cd)
    face([(x, h0, d) for x, d in outline], inside, mat); face([(x, h1, d) for x, d in outline], inside, mat)
    for i in range(len(outline)):
        (xa, da), (xb, db) = outline[i], outline[(i + 1) % len(outline)]
        face([(xa, h0, da), (xb, h0, db), (xb, h1, db), (xa, h1, da)], inside, mat)

# --- materials (art.py: colours and panel art read off the cabinet photos) ---------------------------------------
MANX = game == 'manxtt'
def flat(rgb): return (0,) + tuple(rgb) + (0,)
SCREEN, SURROUND, ART = (3, 0, 0, 0, 0), (4, 0, 0, 0, 0), (2, 0, 0, 0, 0)
BLACK, SILVER = flat(art.BLACK), flat(art.SILVER)
BODY = BLACK                                            # both photos: black PTV, coin tower and (Manx TT) rear base
BASE = (1, 0x00c0, 0, 0, 0x2740) if MANX else flat(art.BLUE)   # Manx TT: the game's own base slab colour (its header,
                                                        # flat colour 0x9d; the user's choice); Motor Raid: blue as in its photo
BB_END = SILVER if MANX else BLACK
def region_uv(reg, u, v):
    x, y, w, h = art.REG[reg]
    return ((x + u * w) / art.AW, (y + v * h) / art.AH)
def panel(reg, ufn, vfn):
    """art region over a face: u, v (0..1 of the panel) from the drawing point"""
    return (ART, lambda p: region_uv(reg, min(max(ufn(p), 0.0), 1.0), min(max(vfn(p), 0.0), 1.0)))
def fixed_uv(uvs):
    """uv per corner in order (a decal quad, not tiled)"""
    it = {'i': 0}
    def f(p):
        r = uvs[it['i'] % 4]; it['i'] += 1; return r
    return f

# --- PTV body, with the screen opening in its front -------------------------------------------------------------
t = G['ptv']; X0, X1 = px(t['x'][0]), px(t['x'][1]); H0, H1 = ph(t['h'][0]), ph(t['h'][1]); Db, Df = t['d']
# side panels: u 0 at the player's end (Df), v 0 at the top; the left side shows the same picture the right way round
# from its own side (its lettering reads), so its u runs the other way
side_r = panel('ptv_side', lambda p: (Df - p[2]) / (Df - Db), lambda p: (H1 - p[1]) / (H1 - H0))
side_l = panel('ptv_side', lambda p: (p[2] - Db) / (Df - Db), lambda p: (H1 - p[1]) / (H1 - H0))
box(X0, X1, H0, H1, Db, Df, mat=None, skip=('back', 'left', 'right'))
# sponsors on the PTV sides (Manx TT photo: a column of sponsor logos in the red sweep): the game's own textures
# (always-loaded texture block 0; headers as the game draws them), set into holes in the side panel (in its plane, no
# overlap: a decal laid over the panel fought it for depth). Rectangles in (D, H).
holes = []
if game == 'manxtt':
    # last number: the distance coefficient (attr bits 27-31, the texture detail) the game draws each with, the most
    # common in a Laxey Coast race capture (Castrol: 3 and 4 equally often)
    SPONSORS = [((0x4002, 0x0000, 0x0b08, 0x4880), 128, 32, 4),   # Castrol
                ((0x4002, 0x0000, 0x0a80, 0x4880), 128, 32, 3),   # HONDA
                ((0x400a, 0x0000, 0x0b50, 0x4840), 128, 64, 4),   # HRC
                ((0x4002, 0x0000, 0x0a2c, 0x4840), 128, 32, 3),   # MICHELIN
                ((0x400a, 0x0000, 0x0b4c, 0x4840), 128, 64, 4)]   # DUKE
    Dd, Hd = Df - Db, H1 - H0
    v = 0.45
    for th, tw, tht, coef in SPONSORS:
        wd = 0.36 * Dd; hd = wd * tht / tw; uc = 0.27
        ht, hb = H1 - v * Hd, H1 - v * Hd - hd
        holes.append((th, tw, tht, coef, uc, wd, ht, hb))
        v += (hd + 1.5) / Hd
def cut(rects, hole):
    """axis-aligned rectangles (d0, d1, h0, h1) minus one hole"""
    out = []
    a0, a1, b0, b1 = hole
    for d0, d1, h0, h1 in rects:
        if a1 <= d0 or a0 >= d1 or b1 <= h0 or b0 >= h1:
            out.append((d0, d1, h0, h1)); continue
        if h1 > b1: out.append((d0, d1, b1, h1))
        if h0 < b0: out.append((d0, d1, h0, b0))
        m0, m1 = max(h0, b0), min(h1, b1)
        if d0 < a0: out.append((d0, a0, m0, m1))
        if d1 > a1: out.append((a1, d1, m0, m1))
    return out
pin = ((X0 + X1) / 2, (H0 + H1) / 2, (Db + Df) / 2)
for side, Xs, mat in (('r', X1, side_r), ('l', X0, side_l)):
    rects = [(Db, Df, H0, H1)]
    for th, tw, tht, coef, uc, wd, ht, hb in holes:
        dc = Df - uc * (Df - Db) if side == 'r' else Db + uc * (Df - Db)
        rects = cut(rects, (dc - wd / 2, dc + wd / 2, hb, ht))
        if side == 'r':   # seen from the right, the player's end (larger D) is the logo's left
            q = [(Xs, ht, dc + wd / 2), (Xs, ht, dc - wd / 2), (Xs, hb, dc - wd / 2), (Xs, hb, dc + wd / 2)]
        else:
            q = [(Xs, ht, dc - wd / 2), (Xs, ht, dc + wd / 2), (Xs, hb, dc + wd / 2), (Xs, hb, dc - wd / 2)]
        uvs = [(0.0, 0.0), (tw / 512.0, 0.0), (tw / 512.0, tht / 512.0), (0.0, tht / 512.0)]
        quads.append(((1 | coef << 4,) + th, q, fixed_uv(uvs), (-1.0 if side == 'r' else 1.0, 0.0, 0.0)))
    for d0, d1, h0, h1 in rects:
        face([(Xs, h0, d0), (Xs, h1, d0), (Xs, h1, d1), (Xs, h0, d1)], pin, *mat)
W, Hh = X1 - X0, H1 - H0
mx0, mx1 = X0 + W * MASK_U[0], X0 + W * MASK_U[1]; mh0, mh1 = H0 + Hh * MASK_V[0], H0 + Hh * MASK_V[1]
sx0, sx1 = X0 + W * SCR_U[0], X0 + W * SCR_U[1]; sh0, sh1 = H0 + Hh * SCR_V[0], H0 + Hh * SCR_V[1]
Dm = Df - (Df - Db) * RECESS                         # the mask and screen plane, set back from the front edge
inside = ((X0 + X1) / 2, (H0 + H1) / 2, (Db + Df) / 2)
# below the front cabinet's top the PTV's front is covered by the front cabinet (full width, against it): left out,
# so the painter's sort can't put hidden panel in front of the front cabinet's top
fc = G['front']; Hc = H0
if px(fc['x'][0]) <= X0 + 1 and px(fc['x'][1]) >= X1 - 1 and abs(min(d for d, h in fc['prof']) - Df) < 1:
    Hc = max(ph(h) for d, h in fc['prof'])
for f in ([(X0, Hc, Df), (mx0, Hc, Df), (mx0, H1, Df), (X0, H1, Df)], [(mx1, Hc, Df), (X1, Hc, Df), (X1, H1, Df), (mx1, H1, Df)],
          [(mx0, Hc, Df), (mx1, Hc, Df), (mx1, mh0, Df), (mx0, mh0, Df)]):
    face(f, inside, BODY)
if mh1 < H1: face([(mx0, mh1, Df), (mx1, mh1, Df), (mx1, H1, Df), (mx0, H1, Df)], inside, BODY)
# the opening's sides, front edge to the mask plane (the material is outside the opening)
mh, mx, md = (mh0 + mh1) / 2, (mx0 + mx1) / 2, (Df + Dm) / 2
face([(mx0, mh0, Df), (mx0, mh1, Df), (mx0, mh1, Dm), (mx0, mh0, Dm)], (mx0 - 1, mh, md), BODY)
face([(mx1, mh0, Df), (mx1, mh1, Df), (mx1, mh1, Dm), (mx1, mh0, Dm)], (mx1 + 1, mh, md), BODY)
face([(mx0, mh0, Df), (mx1, mh0, Df), (mx1, mh0, Dm), (mx0, mh0, Dm)], (mx, mh0 - 1, md), BODY)
face([(mx0, mh1, Df), (mx1, mh1, Df), (mx1, mh1, Dm), (mx0, mh1, Dm)], (mx, mh1 + 1, md), BODY)
# the black surround (mask) and the screen, both on the mask plane, facing the player (+D)
back = ((mx0 + mx1) / 2, (mh0 + mh1) / 2, Dm - 10.0)
for f in ([(mx0, mh0, Dm), (sx0, mh0, Dm), (sx0, mh1, Dm), (mx0, mh1, Dm)], [(sx1, mh0, Dm), (mx1, mh0, Dm), (mx1, mh1, Dm), (sx1, mh1, Dm)],
          [(sx0, mh0, Dm), (sx1, mh0, Dm), (sx1, sh0, Dm), (sx0, sh0, Dm)], [(sx0, sh1, Dm), (sx1, sh1, Dm), (sx1, mh1, Dm), (sx0, mh1, Dm)]):
    face(f, back, SURROUND)
face([(sx0, sh0, Dm), (sx1, sh0, Dm), (sx1, sh1, Dm), (sx0, sh1, Dm)], back, SCREEN,
     uvfn=lambda p: ((p[0] - sx0) / (sx1 - sx0), (sh1 - p[1]) / (sh1 - sh0)))
# --- billboard: side profile across the PTV's width -------------------------------------------------------------
bp = [(d, ph(h)) for d, h in G['billboard']]
bH0, bH1 = bp[3][1], bp[2][1]                       # its player-facing face: from the lip up to the top
bb = panel('bb_front', lambda p: (p[0] - X0) / (X1 - X0), lambda p: (bH1 - p[1]) / (bH1 - bH0))
lip = panel('bb_lip', lambda p: (p[0] - X0) / (X1 - X0), lambda p: (bp[3][0] - p[2]) / (bp[3][0] - bp[4][0]))
prism_x(bp, X0, X1, ends=((BB_END, None), (BB_END, None)), edges=[(BB_END, None), (BB_END, None), bb, lip, (BLACK, None)])
# --- front cabinet -----------------------------------------------------------------------------------------------
f = G['front']; fp = [(d, ph(h)) for d, h in f['prof']]; fx0, fx1 = px(f['x'][0]), px(f['x'][1])
fd0, fd1 = min(d for d, h in fp), max(d for d, h in fp); fh0, fh1 = min(h for d, h in fp), max(h for d, h in fp)
fs_r = panel('fc_side', lambda p: (fd1 - p[2]) / (fd1 - fd0), lambda p: (fh1 - p[1]) / (fh1 - fh0))
fs_l = panel('fc_side', lambda p: (p[2] - fd0) / (fd1 - fd0), lambda p: (fh1 - p[1]) / (fh1 - fh0))
ftop = panel('fc_top', lambda p: (p[0] - fx0) / (fx1 - fx0), lambda p: (fp[3][0] - p[2]) / (fp[3][0] - fp[4][0]))
prism_x(fp, fx0, fx1, ends=(fs_l, fs_r), edges=[(BLACK, None), (BLACK, None), (BLACK, None), ftop, (BLACK, None)])
# --- coin chute tower ----------------------------------------------------------------------------------------------
c = G['coin']; pl = c.get('plan_d', False)
box(px(c['x'][0]), px(c['x'][1]), ph(c['h'][0]), ph(c['h'][1]), pd(c['d'][0], pl), pd(c['d'][1], pl), mat=BODY)
# --- rear base ---------------------------------------------------------------------------------------------------
for key in ('base_front', 'base_mid'):
    if key in G:
        b = G[key]; pl = b.get('plan_d', False)
        box(px(b['x'][0]), px(b['x'][1]), ph(b['h'][0]), ph(b['h'][1]), pd(b['d'][0], pl), pd(b['d'][1], pl), mat=BASE)
b = G['base_rear']; pl = b.get('plan_d', False)
prism_h([(px(x), pd(d, pl)) for x, d in b['outline']], ph(b['h'][0]), ph(b['h'][1]), mat=BASE)

with open(out, 'w') as o:
    o.write('# %s cabinet: %d quads (cabparts.py)\n' % (game, len(quads)))
    for mat, q, uvfn, n in quads:
        mat = mat if mat is not None else BODY
        g = [P(*p) for p in q]
        gn = (n[0], n[1], -n[2])                    # X -> x, H -> y, D -> -z (all scaled by k)
        uv = [uvfn(p) if uvfn else (0.0, 0.0) for p in q]
        o.write('%d %d %d %d %d %s %s %s\n' % (tuple(mat) + (' '.join('%.5f' % v for v in gn), ' '.join('%.5f %.5f %.5f' % p for p in g),
                                                ' '.join('%.6f %.6f' % t for t in uv))))
print(game, len(quads), 'quads')
