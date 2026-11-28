"""Motor Raid sky: the stage's 1024 x 512 tile panorama and a sky dome that places it like the game.

usage: python m2sky.py <state dir> <out prefix>
<state dir>: tile.bin, char.bin, pal.bin, xlat.bin (state dump) and skylog.txt (M2_SKYLOG run with the course
camera per frame). Writes <out>_sky.png, <out>_sky.json and <out>_sky.glb.

The sky is tile layers 2 and 3 in split mode (src/video/m2video.c layerPixel): screen pixel (x, y) shows
panorama column P = (x - h) & 1023 (P < 512: layer 2, else layer 3; tile column P & 511) and row
R = (y + v) & 511, with h = layer 2 horizontal scroll & 0x3FF and v = its vertical scroll & 0x1FF.
Measured against the course camera (one frame earlier, as the game computes it): h = kh * heading + ch, exact to
integer rounding; v = kv * elevation + cv, a best fit (the game drives v from its own pitch value, which is not
exactly the camera's elevation; the fit's largest error is reported). heading = atan2(forward.x, forward.z) and
elevation = asin-like atan2(forward.y, |forward.xz|) in course (Model 2) coordinates.
So a world direction (heading, elevation) shows P = 248 - kh * heading - ch and R = 192 + kv * elevation + cv
(the screen centre is x 248, y 192).
"""
import json
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m2export


def u16(b, i):
    return struct.unpack_from('<H', b, i * 2)[0]


def panorama(d):
    tile = open(os.path.join(d, 'tile.bin'), 'rb').read()
    char = open(os.path.join(d, 'char.bin'), 'rb').read()
    pal = open(os.path.join(d, 'pal.bin'), 'rb').read()
    xlat = open(os.path.join(d, 'xlat.bin'), 'rb').read()

    def xl(ch, c):
        row = ch * 32 + ((c >> (ch * 5)) & 31)
        v = struct.unpack_from('<H', xlat, (row * 256 + 0x40) * 2)[0] & 0xFF
        return max(0, min(255, int((v - 64) * 255 / 191)))   # floor((c - 64) * 255 / 191) as the tile shader
    cache = {}
    out = bytearray(1024 * 512 * 4)
    for r in range(512):
        for p in range(1024):
            layer = 2 if p < 512 else 3
            sx = p & 511
            name = u16(tile, layer * 0x1000 + (r >> 3) * 64 + (sx >> 3))
            c = name & 0x3FFF
            w = u16(char, c * 16 + (r & 7) * 2 + ((sx & 7) >> 2))
            pen = (w >> (12 - 4 * (sx & 3))) & 15
            idx = ((name >> 7) & 0xFF) * 16 + pen
            if idx not in cache:
                col = u16(pal, idx)
                cache[idx] = bytes((xl(0, col), xl(1, col), xl(2, col), 255))
            o = (r * 1024 + p) * 4
            out[o:o + 4] = cache[idx]
    return bytes(out)


def fit(d):
    sky, cam = {}, {}
    for l in open(os.path.join(d, 'skylog.txt')):
        f = l.split()
        if l.startswith('sky '):
            sky[int(f[1])] = (int(f[15], 16) & 0x3FF, int(f[20], 16) & 0x1FF, f[9] != '00000000')
        elif l.startswith('cam '):
            m = [struct.unpack('<f', struct.pack('<I', int(x, 16)))[0] for x in f[2:14]]
            fwd = (m[2], m[5], m[8])
            cam[int(f[1])] = (math.atan2(fwd[0], fwd[2]), math.atan2(fwd[1], math.hypot(fwd[0], fwd[2])))
    frames = [k for k in sorted(sky) if sky[k][2] and k - 1 in cam and k > 1700]
    # the game scrolls by its own accumulated (unwrapped) yaw; 2*pi * kh is not a multiple of 1024, so the sky
    # shifts by (2*pi*kh mod 1024) per full turn: fit against the heading unwrapped from the race start
    unw, prev, acc = {}, None, 0.0
    for k in frames:
        hd = cam[k - 1][0]
        if prev is not None:
            acc += (hd - prev + math.pi) % (2 * math.pi) - math.pi
        else:
            acc = hd
        unw[k] = acc; prev = hd
    dy, dh = [], []
    for a, b in zip(frames, frames[1:]):
        if b != a + 1:
            continue
        dy.append(unw[b] - unw[a])
        dh.append(((sky[b][0] - sky[a][0] + 512) & 0x3FF) - 512)
    kh = sum(x * y for x, y in zip(dy, dh)) / sum(x * x for x in dy)
    s = c = 0.0
    for k in frames:
        ang = (sky[k][0] - kh * unw[k]) * 2 * math.pi / 1024
        s += math.sin(ang); c += math.cos(ang)
    ch = (math.atan2(s, c) * 1024 / (2 * math.pi)) % 1024
    herr = max(abs(((sky[k][0] - (kh * unw[k] + ch) + 512) % 1024) - 512) for k in frames)
    # the dome uses headings in the race-start turn: start heading +- pi
    start = unw[frames[0]]
    pts = [(cam[k - 1][1], sky[k][1]) for k in frames if 0 < sky[k][1] < 0xBF]
    n = len(pts); sx = sum(p for p, _ in pts); sy = sum(v for _, v in pts)
    sxx = sum(p * p for p, _ in pts); sxy = sum(p * v for p, v in pts)
    kv = (n * sxy - sx * sy) / (n * sxx - sx * sx); cv = (sy - kv * sx) / n
    verr = max(abs(v - (kv * p + cv)) for p, v in pts)
    return {'kh': kh, 'ch': ch, 'kv': kv, 'cv': cv, 'start_heading': start, 'frames': len(frames), 'h_max_error_px': herr,
            'v_frames': n, 'v_max_error_px': verr}


def dome(prefix, params, png_name, radius=50000.0, rings=24, segs=96):
    """Unlit inward sphere (glTF): direction (heading, elevation) -> panorama (P, R)."""
    kh, ch, kv, cv = params['kh'], params['ch'], params['kv'], params['cv']
    pos, uv, idx = [], [], []
    for i in range(rings + 1):
        e = -math.pi / 2 + math.pi * i / rings
        for j in range(segs + 1):
            hd = params['start_heading'] - math.pi + 2 * math.pi * j / segs   # seam behind the start direction
            x, y, z = math.sin(hd) * math.cos(e), math.sin(e), math.cos(hd) * math.cos(e)
            pos.append((x * radius, y * radius, -z * radius))            # Model 2 -> glTF
            P = 248 - kh * hd - ch
            R = 192 + kv * e + cv
            uv.append((P / 1024.0, R / 512.0))
    for i in range(rings):
        for j in range(segs):
            a, b = i * (segs + 1) + j, (i + 1) * (segs + 1) + j
            idx += [a, a + 1, b, a + 1, b + 1, b]
    blob = bytearray()

    def add(data):
        while len(blob) % 4:
            blob.append(0)
        off = len(blob); blob.extend(data); return off, len(data)
    img = open(png_name, 'rb').read()
    views = [add(img), add(b''.join(struct.pack('<3f', *p) for p in pos)), add(b''.join(struct.pack('<2f', *t) for t in uv)),
             add(struct.pack('<%dI' % len(idx), *idx))]
    while len(blob) % 4:
        blob.append(0)
    gl = {'asset': {'version': '2.0', 'generator': 'motoraid m2sky.py'}, 'extensionsUsed': ['KHR_materials_unlit'],
          'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'name': 'sky', 'mesh': 0}],
          'meshes': [{'name': 'sky', 'primitives': [{'attributes': {'POSITION': 0, 'TEXCOORD_0': 1}, 'indices': 2, 'material': 0}]}],
          'materials': [{'name': 'sky', 'doubleSided': True, 'extensions': {'KHR_materials_unlit': {}},
                         'pbrMetallicRoughness': {'baseColorTexture': {'index': 0}, 'metallicFactor': 0, 'roughnessFactor': 1}}],
          'textures': [{'source': 0, 'sampler': 0}], 'images': [{'bufferView': 0, 'mimeType': 'image/png'}],
          'samplers': [{'magFilter': 9728, 'minFilter': 9728, 'wrapS': 10497, 'wrapT': 33071}],
          'bufferViews': [{'buffer': 0, 'byteOffset': o, 'byteLength': n} for o, n in views],
          'accessors': [{'bufferView': 1, 'componentType': 5126, 'count': len(pos), 'type': 'VEC3',
                         'min': [-radius] * 3, 'max': [radius] * 3},
                        {'bufferView': 2, 'componentType': 5126, 'count': len(uv), 'type': 'VEC2'},
                        {'bufferView': 3, 'componentType': 5125, 'count': len(idx), 'type': 'SCALAR'}],
          'buffers': [{'byteLength': len(blob)}]}
    js = json.dumps(gl, separators=(',', ':')).encode()
    js += b' ' * ((4 - len(js) % 4) % 4)
    with open(prefix + '_sky.glb', 'wb') as f:
        f.write(struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob)))
        f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
        f.write(struct.pack('<II', len(blob), 0x004E4942) + blob)


def main():
    d, prefix = sys.argv[1], sys.argv[2]
    png_name = prefix + '_sky.png'
    open(png_name, 'wb').write(m2export.png(1024, 512, panorama(d)))
    params = fit(d)
    params['panorama'] = os.path.basename(png_name)
    json.dump(params, open(prefix + '_sky.json', 'w'), indent=1)
    dome(prefix, params, png_name)
    print('%s: h = %.3f * heading + %.1f (max error %.2f px over %d frames), v = %.3f * elevation + %.2f (max error %.2f px over %d frames)' % (
        prefix, params['kh'], params['ch'], params['h_max_error_px'], params['frames'], params['kv'], params['cv'],
        params['v_max_error_px'], params['v_frames']))


if __name__ == '__main__':
    main()
