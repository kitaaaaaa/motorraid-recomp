"""The DX cabinets' panel art, for the visualizer: one atlas per game (1024 x 2048, RGBA, r g b = 5-bit colour
components 0-31 as the game's palette holds them, a = 0 transparent), drawn by the visualizer's bank-3 polygons with
the game's own flat-colour shading (src/viz patch_video.py).

Made only of the game's own things: colours are the game's polygon palette entries nearest to the colour in the
cabinet photo (the user's: Manx TT DX photo; Motor Raid DX: the KLOV photo), and the logos are the game's own 2D-layer
pictures with their palette colours, taken from captures of the running game (scratch mxtex run dirs).
Panel layouts (where each stripe, band and logo sits, as fractions of the panel) are read off those photos.

usage: art.py <game manxtt|motoraid> <out.raw> <capture runs dir> <visualizer capture dir>
  capture runs dir: the running-game captures (r_tw_attract, r_mr_attract); visualizer capture dir: <game>.cab.video"""
import os
import struct
import sys

import numpy as np

MX = VIZ = None   # set from the command line
AW, AH = 1024, 2048
# atlas regions (x, y, w, h); u, v fractions of the panel map into these
REG = {
    'bb_front': (0, 0, 1024, 326),     # billboard face toward the player (H 223..270 x full width)
    'bb_lip': (0, 330, 1024, 32),      # billboard's sloped underside at the front (the checker strip)
    'ptv_side': (0, 370, 320, 960),    # PTV side panel (u 0 = player end, v 0 = top)
    'fc_side': (330, 370, 320, 576),   # front cabinet side panel (bounding box of its profile)
    'fc_top': (660, 370, 364, 66),     # front cabinet flat top
}


def capture(run, lst):
    for line in open(run + '/cap/index.txt'):
        f = line.split()
        if int(f[0]) == lst:
            return dict(kv.split('=') for kv in f[2:])
    raise KeyError(lst)


def buf(run, h, name):
    return open('%s/cap/%s_%s.bin' % (run, name, h[name]), 'rb').read()


def picture(run, lst, layer, sx, sy, wt, ht, pick=None):
    """A 2D-layer picture: (rgb5 (h, w, 3), alpha (h, w)) from the tile map at tile (sx, sy), wt x ht tiles (wrapping).
    pick: a function scoring (rgb5, alpha); every capture of the run whose tiles there are the same is scored and the
    best is used (e.g. the logo as the title screen shows it, not mid-fade)."""
    lines = [l.split() for l in open(run + '/cap/index.txt')]
    h0 = capture(run, lst)
    def names_of(h):
        t = np.frombuffer(buf(run, h, 'tile'), '<u2')
        m = t[layer * 0x1000:(layer + 1) * 0x1000].reshape(64, 64)
        return m[np.ix_([(sy + i) % 64 for i in range(ht)], [(sx + i) % 64 for i in range(wt)])]
    ref = names_of(h0)
    cands = [h0] if pick is None else [dict(kv.split('=') for kv in f[2:]) for f in lines]
    best = None
    for h in cands:
        nm = names_of(h)
        if not np.array_equal(nm, ref):
            continue
        chw = np.frombuffer(buf(run, h, 'char'), '<u2').reshape(0x4000, 16)
        pal = np.frombuffer(buf(run, h, 'pal'), '<u2')
        sh = np.array([12, 8, 4, 0])
        rgb = np.zeros((ht * 8, wt * 8, 3), np.uint8); a = np.zeros((ht * 8, wt * 8), np.uint8)
        for i in range(ht):
            for j in range(wt):
                n = int(nm[i, j]); w = chw[n & 0x3FFF]
                pens = ((w.reshape(8, 2, 1) >> sh.reshape(1, 1, 4)) & 15).reshape(8, 8)
                col = pal[((n >> 7) & 0xFF) * 16 + pens]
                blk = np.stack([col & 31, (col >> 5) & 31, (col >> 10) & 31], -1)
                rgb[i * 8:(i + 1) * 8, j * 8:(j + 1) * 8] = blk
                a[i * 8:(i + 1) * 8, j * 8:(j + 1) * 8] = (pens != 0) * 255
        s = pick(rgb, a) if pick else 0
        if best is None or s > best[0]:
            best = (s, rgb, a)
    return best[1], best[2]


def crop(rgb, a, bg=None):
    """crop to the pixels that differ from the background (bg: rgb5, or the corner colour), background transparent"""
    if bg is None:
        bg = rgb[0, 0]
    fg = (a > 0) & np.any(np.abs(rgb.astype(int) - np.array(bg, int)) > 2, -1)   # the backdrop's shades too
    ys, xs = np.nonzero(fg)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    return rgb[y0:y1, x0:x1], (fg[y0:y1, x0:x1] * 255).astype(np.uint8)




def viz_xlat(game):
    """the colour translation table the visualizer draws with (its capture's video state)"""
    v = open('%s/%s.cab.video' % (VIZ, game), 'rb').read()
    return np.frombuffer(v[0x404000:0x404000 + 0xc000], '<u2')


def disp(xl, ch, comp, col):
    return np.clip(((xl[(ch * 32 + comp) * 256 + col] & 0xff).astype(int) - 64) * 255 // 191, 0, 255)


def tile_to_poly(rgb, xl, xl_shown):
    """2D-layer colours, as the game showed them (its translation table xl_shown, column 0x40 for the 2D layers), as
    the 5-bit components that show the same colour on a visualizer polygon at full brightness (xl, column 0x3f):
    per channel, the nearest"""
    out = rgb.copy()
    for ch in range(3):
        want = disp(xl_shown, ch, np.arange(32), 0x40)
        have = disp(xl, ch, np.arange(32), 0x3f)
        best = np.array([int(np.argmin(np.abs(have - want[v]))) for v in range(32)])
        out[..., ch] = best[rgb[..., ch]]
    return out


def palette(run, lst, xl=None):
    """(rgb5 of each polygon palette colour, its displayed colour): the palette value goes through the colour
    translation table (row = channel * 32 + component, column = brightness; full brightness 0x3f), MAME gamma"""
    h = capture(run, lst)
    pal = np.frombuffer(buf(run, h, 'pal'), '<u2')[0x1000:0x1400]
    if xl is None:
        xl = np.frombuffer(buf(run, h, 'xlat'), '<u2')
    rgb5 = np.stack([pal & 31, (pal >> 5) & 31, (pal >> 10) & 31], -1).astype(int)
    disp = np.stack([np.clip(((xl[(ch * 32 + rgb5[:, ch]) * 256 + 0x3f] & 0xff).astype(int) - 64) * 255 // 191, 0, 255) for ch in range(3)], -1)
    return rgb5, disp


class Atlas:
    def __init__(self, pal):
        self.rgb = np.zeros((AH, AW, 3), np.uint8); self.a = np.zeros((AH, AW), np.uint8); self.pal = pal

    def col(self, rgb8):
        """the game's polygon palette colour nearest a photo colour (8-bit)"""
        rgb5, disp = self.pal
        return tuple(rgb5[int(np.argmin(((disp - np.array(rgb8)) ** 2).sum(1)))])

    def grid(self, reg):
        x, y, w, h = REG[reg]
        v, u = np.mgrid[0:h, 0:w]
        return x, y, w, h, (u + 0.5) / w, (v + 0.5) / h

    def fill(self, reg, rgb8, poly=None):
        """fill the region, or the polygon [(u, v)] in it, with the palette colour nearest rgb8"""
        x, y, w, h, u, v = self.grid(reg)
        m = np.ones((h, w), bool) if poly is None else inside(poly, u, v)
        c = self.col(rgb8)
        self.rgb[y:y + h, x:x + w][m] = c; self.a[y:y + h, x:x + w][m] = 255

    def checker(self, reg, rgb_a, rgb_b, nu, nv, poly=None, skew=0.0):
        x, y, w, h, u, v = self.grid(reg)
        m = np.ones((h, w), bool) if poly is None else inside(poly, u, v)
        k = ((np.floor((u + skew * v) * nu) + np.floor(v * nv)) % 2).astype(bool)
        ca, cb = self.col(rgb_a), self.col(rgb_b)
        sub = self.rgb[y:y + h, x:x + w]; sa = self.a[y:y + h, x:x + w]
        sub[m & k] = ca; sub[m & ~k] = cb; sa[m] = 255

    def place(self, reg, pic, alpha, cu, cv, width, rot=0.0, aspect=1.0):
        """a picture centred at (cu, cv), width as a fraction of the region's width, turned rot degrees
        (counterclockwise as seen); aspect: region pixel aspect correction is automatic"""
        x, y, w, h, u, v = self.grid(reg)
        ph, pw = alpha.shape
        W = width * w; Hh = W * ph / pw
        px_, py_ = u * w - cu * w, v * h - cv * h
        r = np.radians(rot); c, s = np.cos(r), np.sin(r)
        qx = (c * px_ - s * py_) / W * pw + pw / 2; qy = (s * px_ + c * py_) / Hh * ph + ph / 2
        ok = (qx >= 0) & (qx < pw) & (qy >= 0) & (qy < ph)
        ix, iy = np.clip(qx.astype(int), 0, pw - 1), np.clip(qy.astype(int), 0, ph - 1)
        m = ok & (alpha[iy, ix] > 0)
        sub = self.rgb[y:y + h, x:x + w]; sa = self.a[y:y + h, x:x + w]
        sub[m] = pic[iy, ix][m]; sa[m] = 255

    def save(self, path):
        out = np.concatenate([self.rgb, self.a[..., None]], -1)
        open(path, 'wb').write(out.tobytes())
        # a viewable copy (5-bit components x 8)
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))
        try: import m2export as mx   # the repo's tools/ (src/viz/dx_cabinet/../../../tools)
        except ImportError: return
        view = np.concatenate([np.minimum(self.rgb.astype(int) * 8 + 4, 255).astype(np.uint8), self.a[..., None]], -1)
        open(os.path.splitext(path)[0] + '_view.png', 'wb').write(mx.png(AW, AH, view.tobytes()))


def inside(poly, u, v):
    """even-odd point in polygon, poly [(u, v)] fractions"""
    m = np.zeros(u.shape, bool)
    n = len(poly)
    for i in range(n):
        (x1, y1), (x2, y2) = poly[i], poly[(i + 1) % n]
        if y1 == y2:
            continue
        c = ((v >= min(y1, y2)) & (v < max(y1, y2)))
        xi = x1 + (v - y1) * (x2 - x1) / (y2 - y1)
        m ^= c & (u < xi)
    return m


# photo colours (8-bit, read off the photos)
WHITE, BLACK = (245, 245, 245), (10, 10, 10)
YELLOW, RED, DARKRED, BLUE, PURPLE, SILVER = (250, 225, 20), (225, 25, 30), (170, 20, 20), (25, 45, 170), (110, 30, 110), (190, 190, 195)


def manx(out):
    run = MX + '/r_tw_attract'
    xl = viz_xlat('manxtt')
    A = Atlas(palette(run, 840, xl))
    logo = crop(*picture(run, 840, 0, 0, 0, 62, 48), bg=(31, 31, 31))            # MANX TT SuperBike (title screen)
    sega = crop(*picture(run, 640, 2, 0, 0, 62, 48), bg=(31, 31, 31))            # SEGA
    iom_rgb, iom_a = picture(run, 3140, 0, 10, 2, 42, 27)       # "Thanks to the Co-operation of the Isle of Man ..."
    shown = lambda lst: np.frombuffer(buf(run, capture(run, lst), 'xlat'), '<u2')
    logo, sega, iom_rgb = ((tile_to_poly(logo[0], xl, shown(840)), logo[1]), (tile_to_poly(sega[0], xl, shown(640)), sega[1]),
                           tile_to_poly(iom_rgb, xl, shown(3140)))
    # the crest and "Isle of Man" without the lines of text above it: rows below the first empty band after the text
    rows = np.nonzero(iom_a.any(1))[0]; gaps = [r for r in range(rows[0], rows[-1]) if not iom_a[r].any()]
    top = max(g for g in gaps if g < iom_a.shape[0] * 0.45) + 1
    iom = crop(iom_rgb[top:], iom_a[top:], bg=(255, 255, 255))
    iom = (iom[0], iom[1])
    # --- billboard front: yellow top half, white lower, logo, SEGA top left, Isle of Man top right, flags in the
    # lower corners with red and blue sweeps, RACE LEADER band (its lettering is not in the game: plain band)
    A.fill('bb_front', WHITE)
    A.fill('bb_front', YELLOW, [(0, 0), (1, 0), (1, 0.42), (0, 0.42)])
    A.checker('bb_front', BLACK, WHITE, 30, 8, [(0, 0.40), (0.17, 0.78), (0, 0.78)])
    A.fill('bb_front', RED, [(0, 0.33), (0.04, 0.33), (0.22, 0.78), (0.17, 0.78)])
    A.fill('bb_front', BLUE, [(0.04, 0.33), (0.08, 0.33), (0.26, 0.78), (0.22, 0.78)])
    A.checker('bb_front', BLACK, WHITE, 30, 8, [(1, 0.25), (1, 0.78), (0.80, 0.78)])
    A.fill('bb_front', RED, [(1, 0.18), (1, 0.25), (0.80, 0.78), (0.75, 0.78)])
    A.fill('bb_front', BLUE, [(1, 0.12), (1, 0.18), (0.75, 0.78), (0.70, 0.78)])
    A.place('bb_front', logo[0], logo[1], 0.47, 0.42, 0.50)
    A.place('bb_front', sega[0], sega[1], 0.07, 0.24, 0.09)
    A.place('bb_front', iom[0], iom[1], 0.93, 0.17, 0.05)
    A.fill('bb_front', DARKRED, [(0, 0.78), (1, 0.78), (1, 1), (0, 1)])
    A.checker('bb_lip', BLACK, WHITE, 64, 2)
    # --- PTV side panels (u 0 = the player's end): blue top, red stripe, MANX TT logo turned up, blue then red sweep
    # with the sponsors (separate game-textured decals, cabparts.py) and a yellow and black checker, white, purple foot
    A.fill('ptv_side', WHITE)
    A.fill('ptv_side', BLUE, [(0, 0), (1, 0), (1, 0.06), (0, 0.20)])
    A.fill('ptv_side', RED, [(0, 0.20), (1, 0.06), (1, 0.085), (0, 0.235)])
    A.place('ptv_side', logo[0], logo[1], 0.52, 0.24, 1.05, rot=25)
    A.fill('ptv_side', BLUE, [(0, 0.42), (1, 0.28), (1, 0.32), (0, 0.46)])
    A.fill('ptv_side', RED, [(0, 0.46), (1, 0.32), (1, 0.60), (0, 0.74)])
    A.checker('ptv_side', YELLOW, BLACK, 7, 21, [(0.55, 0.385), (1, 0.33), (1, 0.59), (0.55, 0.665)], skew=-0.3)
    A.fill('ptv_side', BLUE, [(0, 0.74), (1, 0.60), (1, 0.63), (0, 0.77)])
    A.fill('ptv_side', BLACK, [(0.25, 0.80), (0.38, 0.80), (0.38, 0.83), (0.25, 0.83)])
    A.fill('ptv_side', BLACK, [(0.62, 0.80), (0.75, 0.80), (0.75, 0.83), (0.62, 0.83)])
    A.fill('ptv_side', PURPLE, [(0, 0.90), (1, 0.90), (1, 1), (0, 1)])
    # --- front cabinet sides (v over its profile's height): red sweep at the top, blue stripe, white, Isle of Man,
    # purple foot
    A.fill('fc_side', WHITE)
    A.fill('fc_side', RED, [(0, 0), (1, 0), (1, 0.12), (0, 0.40)])
    A.fill('fc_side', BLUE, [(0, 0.40), (1, 0.12), (1, 0.17), (0, 0.45)])
    A.place('fc_side', iom[0], iom[1], 0.5, 0.62, 0.22)
    A.fill('fc_side', PURPLE, [(0, 0.82), (1, 0.82), (1, 1), (0, 1)])
    # --- front cabinet top: black with a red sweep on the right
    A.fill('fc_top', BLACK)
    A.fill('fc_top', RED, [(0.62, 0), (0.80, 0), (1, 1), (0.82, 1)])
    A.fill('fc_top', WHITE, [(0.80, 0), (0.86, 0), (1, 0.7), (1, 1)])
    A.save(out)


def motoraid(out):
    run = MX + '/r_mr_attract'
    xl = viz_xlat('motoraid')
    A = Atlas(palette(run, 4140, xl))
    red = lambda rgb, a: float((rgb[..., 0].astype(int) - rgb[..., 1] - rgb[..., 2])[a > 0].mean()) if a.any() else -1e9
    logo = crop(*picture(run, 4140, 0, 8, 3, 46, 35, pick=red), bg=(0, 0, 0))   # MOTOR RAID, as the title shows it
    sega = crop(*picture(run, 1560, 0, 14, 19, 35, 11))
    shown = lambda lst: np.frombuffer(buf(run, capture(run, lst), 'xlat'), '<u2')
    logo, sega = (tile_to_poly(logo[0], xl, shown(4140)), logo[1]), (tile_to_poly(sega[0], xl, shown(1560)), sega[1])
    # --- billboard: black, the MOTOR RAID logo
    A.fill('bb_front', BLACK)
    A.place('bb_front', logo[0], logo[1], 0.5, 0.5, 0.26)
    A.fill('bb_lip', BLACK)
    # --- PTV sides: black, a red flash across the upper half, blue below
    A.fill('ptv_side', BLACK)
    A.fill('ptv_side', RED, [(0.05, 0.12), (0.95, 0.05), (0.75, 0.30), (0.95, 0.48), (0.15, 0.55), (0.35, 0.33)])
    A.fill('ptv_side', BLUE, [(0, 0.62), (1, 0.52), (1, 1), (0, 1)])
    A.place('ptv_side', sega[0], sega[1], 0.5, 0.03, 0.5)
    # --- front cabinet sides: white with a red stripe; top black
    A.fill('fc_side', WHITE)
    A.fill('fc_side', RED, [(0, 0.05), (1, 0.05), (1, 0.15), (0, 0.15)])
    A.fill('fc_top', BLACK)
    A.save(out)


if __name__ == '__main__':
    MX, VIZ = sys.argv[3], sys.argv[4]
    {'manxtt': manx, 'motoraid': motoraid}[sys.argv[1]](sys.argv[2])
    print('ok')
