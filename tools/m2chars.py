"""Export Motor Raid's racers (bike + rider with all motions) and selection-screen scenes to glTF (.glb).

usage: python m2chars.py <rom image dir> <race state dir> <out dir> [--racers] [--tgpcos <tgpcos.bin>]
                         [NAME=<state dir>:<trace>:<character> ...]
(--tgpcos is needed for env-mapped objects: the TGP's cos/sin table, see load_tgp_cs)

Racer n (0..9), from docs/model-format.md section 9/10 (each rule checked against the game's own matrices):
  rider parts: model numbers at prog[0x35460 + 4n] (15); rider root = bike body x scale 0.1;
  motions: prog 0x45250 (199), each 15 per-part blocks of 3x4 matrices in the rider root's space,
  played at 1.2 frames per 57.52 Hz game frame (measured) = 69.02 frames per second;
  bike: row prog[0xCF050 + 4n] (12 model numbers); drawn: slot 0 at the origin, slot 5 at the floats at
  0xE650 + 12n, slot 11 at the floats at 0xE6D0 + 12n (the wheels' spin angles are code, rest = 0).
  Rest pose: motion 2 frame 39 (the pose the game showed in a race).
Selection scene: every object the game drew on the selection screen (a --trace of that frame, M2_GEOTRACE),
at its own camera-space matrix; the rider's root is the sent part matrix x the inverse of its motion matrix
(selection motion 0x8CB10[n], frame 0, the frame the game showed), so the selection motion animates it.
Shading: baked as in m2export (each surface facing the camera, the game's own colour rules).
"""
import json
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m2export as mx

MOTIONS = 0x45250
MOTION_COUNT = 199
PART_LISTS = 0x35460
BIKE_ROWS = 0xCF050
OFFSET_A, OFFSET_B = 0xE650, 0xE6D0   # front wheel (slot 5), swing arm (slot 11): from the bike body
REAR_WHEEL = 0xE750                    # rear wheel (slot 7): from the swing arm (docs/model-format.md section 10)
SELECT_MOTION = 0x8CB10
MOTION_FPS = 57.52 * 1.2
ENV_RECORDS = 0x28B4890   # data: env-map (chrome) records, docs/model-format.md section 10
S = [1, 1, -1]   # Model 2 -> glTF: z flips


def u32(b, a):
    return struct.unpack_from('<I', b, a)[0]


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


TGP_CS = None   # the TGP's own (cos, sin) for each 16-bit angle, from load_tgp_cs


def load_tgp_cs(path):
    """tgpcos.bin from the capture build (M2_TGPCOS=<frame>): TGP function 0x21 run for every 16-bit angle with
    normals (16384, 0, 0), (0, 0, 16384) and one bike normal, 3 x 3 floats (x', y', z') per angle."""
    global TGP_CS
    b = open(path, 'rb').read()
    TGP_CS = [(struct.unpack_from('<f', b, 36 * a)[0] / 16384, -struct.unpack_from('<f', b, 36 * a + 12)[0] / 16384)
              for a in range(65536)]


def env_point(n, ang, w, h):
    """The game's texture point (u, v in 1/8 texels) for env normal n (x 16384, model space) at env angle ang
    (16-bit): the TGP rotates n about y (x' = cos * x - sin * z in float32 with its own cos/sin, y unchanged), the
    i960 adds 16384.0, truncates and scales 0..32768 to 0..8 * texture size (code 0x23D00)."""
    if TGP_CS is None:
        raise ValueError('env-mapped object: pass --tgpcos <tgpcos.bin>')
    c, s = TGP_CS[ang]
    x = f32(f32(c * n[0]) - f32(s * n[2]))
    return (int(f32(x + 16384.0)) * 8 * w) >> 15, (int(f32(n[1] + 16384.0)) * 8 * h) >> 15


class Data:
    def __init__(self, rom):
        self.rom = rom
        self.data = rom.data

    def dw(self, a):
        off = a - 0x2000000 if a < 0x6000000 else a - 0x6000000 + 0x1000000
        return struct.unpack_from('<I', self.data, off)[0]

    def dmat(self, a):
        off = a - 0x2000000 if a < 0x6000000 else a - 0x6000000 + 0x1000000
        return list(struct.unpack_from('<12f', self.data, off))

    def pw(self, a):
        return u32(self.rom.prog, a)

    def pf(self, a):
        return struct.unpack_from('<f', self.rom.prog, a)[0]

    def env_vertices(self, model):
        """(positions, normals x 16384) from the model's env-map record, or None if it has none."""
        i = 0
        while self.dw(ENV_RECORDS + 4 * i):
            r = self.dw(ENV_RECORDS + 4 * i)
            if self.dw(r) == model:
                f = lambda a: struct.unpack('<f', struct.pack('<I', self.dw(a)))[0]
                cnt, pa, na = self.dw(r + 4), self.dw(r + 0x14), self.dw(r + 0x18)
                return ([[f(pa + 12 * k + 4 * j) for j in range(3)] for k in range(cnt)],
                        [[f(na + 12 * k + 4 * j) for j in range(3)] for k in range(cnt)])
            i += 1
        return None

    def part_models(self, n):
        lst = self.pw(PART_LISTS + 4 * n)
        return [self.pw(lst + 4 * k) for k in range(15)]

    def motion(self, i):
        """15 lists of frames (each a geometrizer 12-float matrix), or None for a missing part."""
        lst = self.pw(MOTIONS + 4 * i)
        blocks = [self.dw(lst + 4 * k) for k in range(15)]
        nz = [b for b in blocks if b]
        size = nz[1] - nz[0]
        frames = size // 48
        return [[self.dmat(b + 48 * f) for f in range(frames)] if b else None for b in blocks]


def to_gl(m):
    """Geometrizer matrix -> glTF (translation, rotation quaternion xyzw, uniform scale)."""
    R = [[m[0], m[3], m[6]], [m[1], m[4], m[7]], [m[2], m[5], m[8]]]
    G = [[R[i][j] * S[i] * S[j] for j in range(3)] for i in range(3)]
    sc = math.sqrt(sum(G[i][0] ** 2 for i in range(3)))
    G = [[G[i][j] / sc for j in range(3)] for i in range(3)]
    t = [m[9] * S[0], m[10] * S[1], m[11] * S[2]]
    tr = G[0][0] + G[1][1] + G[2][2]
    if tr > 0:
        s = math.sqrt(tr + 1) * 2
        q = [(G[2][1] - G[1][2]) / s, (G[0][2] - G[2][0]) / s, (G[1][0] - G[0][1]) / s, 0.25 * s]
    elif G[0][0] > G[1][1] and G[0][0] > G[2][2]:
        s = math.sqrt(1 + G[0][0] - G[1][1] - G[2][2]) * 2
        q = [0.25 * s, (G[0][1] + G[1][0]) / s, (G[0][2] + G[2][0]) / s, (G[2][1] - G[1][2]) / s]
    elif G[1][1] > G[2][2]:
        s = math.sqrt(1 + G[1][1] - G[0][0] - G[2][2]) * 2
        q = [(G[0][1] + G[1][0]) / s, 0.25 * s, (G[1][2] + G[2][1]) / s, (G[0][2] - G[2][0]) / s]
    else:
        s = math.sqrt(1 + G[2][2] - G[0][0] - G[1][1]) * 2
        q = [(G[0][2] + G[2][0]) / s, (G[1][2] + G[2][1]) / s, 0.25 * s, (G[1][0] - G[0][1]) / s]
    return t, q, sc


def mat_mul(a, b):
    A = [[a[0], a[3], a[6]], [a[1], a[4], a[7]], [a[2], a[5], a[8]]]
    B = [[b[0], b[3], b[6]], [b[1], b[4], b[7]], [b[2], b[5], b[8]]]
    C = [[sum(A[i][k] * B[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    t = [sum(A[i][k] * b[9 + k] for k in range(3)) + a[9 + i] for i in range(3)]
    return [C[0][0], C[1][0], C[2][0], C[0][1], C[1][1], C[2][1], C[0][2], C[1][2], C[2][2]] + t


def mat_inv(a):   # rotation x uniform scale + translation
    A = [[a[0], a[3], a[6]], [a[1], a[4], a[7]], [a[2], a[5], a[8]]]
    s2 = sum(A[i][0] ** 2 for i in range(3))
    I = [[A[j][i] / s2 for j in range(3)] for i in range(3)]
    t = [-sum(I[i][k] * a[9 + k] for k in range(3)) for i in range(3)]
    return [I[0][0], I[1][0], I[2][0], I[0][1], I[1][1], I[2][1], I[0][2], I[1][2], I[2][2]] + t


class Glb:
    def __init__(self, rom, state):
        self.rom, self.state = rom, state
        self.gl = {'asset': {'version': '2.0', 'generator': 'motoraid m2chars.py'}, 'scene': 0, 'scenes': [{'nodes': []}],
                   'nodes': [], 'meshes': [], 'materials': [], 'textures': [], 'images': [], 'samplers': [],
                   'accessors': [], 'bufferViews': [], 'buffers': [], 'animations': []}
        self.blob = bytearray()
        self.materials, self.samplers, self.meshes, self.finals = {}, {}, {}, {}
        self.tp = [rom.light(i << 18) for i in range(32)]   # (diffuse, ambient) per texture-parameter entry

    def view(self, data, target=None):
        while len(self.blob) % 4:
            self.blob.append(0)
        v = {'buffer': 0, 'byteOffset': len(self.blob), 'byteLength': len(data)}
        if target:
            v['target'] = target
        self.blob.extend(data)
        self.gl['bufferViews'].append(v)
        return len(self.gl['bufferViews']) - 1

    def accessor(self, data, ctype, count, typ, extra=None):
        a = {'bufferView': self.view(data), 'componentType': ctype, 'count': count, 'type': typ}
        if extra:
            a.update(extra)
        self.gl['accessors'].append(a)
        return len(self.gl['accessors']) - 1

    def bright(self, attr, normal, p2, cam):
        """The game's brightness for one polygon (src/video/m2geo.c luminance, mode 0: no specular): with the
        object's camera-space matrix cam, light (0, 0, 1) in camera space; without one, facing the camera."""
        dif, amb = self.tp[(attr >> 18) & 31]
        if cam is None:
            return min(255, dif + amb)
        n = [normal[0] * cam[k] + normal[1] * cam[3 + k] + normal[2] * cam[6 + k] for k in range(3)]
        p = [p2[0] * cam[k] + p2[1] * cam[3 + k] + p2[2] * cam[6 + k] + cam[9 + k] for k in range(3)]
        dotl = n[2]
        dotp = n[0] * p[0] + n[1] * p[1] + n[2] * p[2]
        lum = (0.0 if dotl * dotp < 0 else abs(dotl)) * dif + amb
        return int(max(0.0, min(255.0, lum)))

    def material(self, th, attr, bright, env=False):
        gl, state, rom = self.gl, self.state, self.rom
        th0 = th[0]
        textured = (th0 >> 14) & 1
        env = bool(env and textured)
        key = (th if textured else ('flat', th[3]), bright, (attr >> 17) & 1, (th0 >> 15) & 1, env)
        if key in self.materials:
            return self.materials[key]
        m = {'doubleSided': bool((attr >> 17) & 1), 'pbrMetallicRoughness': {'metallicFactor': 0.0, 'roughnessFactor': 1.0}}
        if env:   # texture points made each frame from the env normals (TEXCOORD_1/2/3), tools/m2selblend.py
            m['name'] = 'env_%d' % len(gl['materials'])
            m['extras'] = {'env_size': [32 << (th0 & 7), 32 << ((th0 >> 3) & 7)]}
        if textured:
            w, h, rgba = state.texture(th, bright)
            gl['images'].append({'bufferView': self.view(mx.png(w, h, rgba)), 'mimeType': 'image/png'})
            wrapc = {'mirror': 33648, 'repeat': 10497, 'clamp': 33071}
            sk = tuple(wrapc[x] for x in mx.wrap_modes(th0))
            if sk not in self.samplers:
                gl['samplers'].append({'magFilter': 9728, 'minFilter': 9728, 'wrapS': sk[0], 'wrapT': sk[1]})   # nearest, as asked
                self.samplers[sk] = len(gl['samplers']) - 1
            gl['textures'].append({'source': len(gl['images']) - 1, 'sampler': self.samplers[sk]})
            m['pbrMetallicRoughness']['baseColorTexture'] = {'index': len(gl['textures']) - 1}
            if (th0 >> 13) & 1:
                m['alphaMode'] = 'MASK'
                m['alphaCutoff'] = 0.25
        else:
            r, g, b = state.colour(th[3], bright >> 2)
            m['pbrMetallicRoughness']['baseColorFactor'] = [r / 255, g / 255, b / 255, 1.0]
        if (th0 >> 15) & 1:
            m['alphaMode'] = 'BLEND'
            m['pbrMetallicRoughness'].setdefault('baseColorFactor', [1, 1, 1, 1])[3] = 0.5
        gl['materials'].append(m)
        self.materials[key] = len(gl['materials']) - 1
        return self.materials[key]

    def final_polys(self, mid, under_ids, addrs=None):
        """Model mid as exported (layered over the models drawn before it with the same matrix).
        under_ids: ((model, addrs), ...); addrs: texture point / header addresses of the draw command."""
        key = (mid, tuple(under_ids), addrs)
        if key not in self.finals:
            self.finals[key] = mx.parse_model(self.rom, mid, under=self.under_planes(under_ids), addrs=addrs)
        return self.finals[key]

    def under_planes(self, under_ids):
        """Final planes of the models drawn earlier with the same matrix, each layered over its own predecessors."""
        out = []
        for k, (u, ua) in enumerate(under_ids):
            out += mx.model_planes(self.final_polys(u, under_ids[:k], ua))
        return out or None

    def env_normals(self, mid, addrs, env):
        """Per raw polygon, the env normal (x 16384) of each corner: the env record vertex at the corner's position."""
        P, N = env
        out = []
        for verts, *_ in mx.parse_model(self.rom, mid, raw=True, addrs=addrs):
            row = []
            for v in verts:
                d = sorted((sum((p[j] - v[j]) ** 2 for j in range(3)), k) for k, p in enumerate(P))
                if d[0][0] > 1e-8 or d[1][0] <= 1e-8:
                    raise ValueError('model %04x: corner %s has no unique env vertex' % (mid, v))
                row.append(N[d[0][1]])
            out.append(row)
        return out

    def env_angle(self, mid, addrs, env):
        """The env angle the game used for this draw (16-bit), from its texture points; every corner checked."""
        raw = mx.parse_model(self.rom, mid, raw=True, addrs=addrs)
        ns = self.env_normals(mid, addrs, env)
        rows = []
        for (verts, uvs, th, attr, normal), nr in zip(raw, ns):
            w, h = 32 << (th[0] & 7), 32 << ((th[0] >> 3) & 7)
            rows += [(n, (round(u * 8), round(v * 8)), w, h) for n, (u, v) in zip(nr, uvs)]
        sxx = sum(r[0][0] ** 2 for r in rows); szz = sum(r[0][2] ** 2 for r in rows); sxz = sum(r[0][0] * r[0][2] for r in rows)
        val = [(t[0] * 32768 / (8 * w) - 16384, n) for n, t, w, h in rows]
        bx = sum(y * n[0] for y, n in val); bz = sum(y * n[2] for y, n in val)
        det = sxx * szz - sxz * sxz
        c, ms = (bx * szz - bz * sxz) / det, (bz * sxx - bx * sxz) / det
        a0 = round(math.atan2(-ms, c) * 65536 / (2 * math.pi))
        for a in sorted(range(a0 - 4, a0 + 5), key=lambda a: abs(a - a0)):
            if all(env_point(n, a & 0xFFFF, w, h) == t for n, t, w, h in rows):
                return a & 0xFFFF
        raise ValueError('model %04x: no env angle reproduces its texture points' % mid)

    def mesh(self, mid, under_ids=(), cam=None, addrs=None, env=None):
        """under_ids: ((model, addrs), ...) drawn earlier with the same matrix (layered over).
        cam: the object's camera-space matrix in the game's frame, to light each polygon as the game did.
        addrs: texture point / header addresses of the game's draw command (else the model table's).
        env: (positions, normals) of the model's env-map record: adds each corner's env normal / 16384 as
        TEXCOORD_1/2/3 = (x, 0), (y, 0), (z, 0) (game model space; u only, which glTF importers keep as is)."""
        ck = (mid, tuple(under_ids), tuple(cam) if cam else None, addrs, env is not None)
        if ck in self.meshes:
            return self.meshes[ck]
        groups = {}
        raw = mx.parse_model(self.rom, mid, raw=True, addrs=addrs)
        ens = self.env_normals(mid, addrs, env) if env else [None] * len(raw)
        for (verts, uvs, th, attr, normal), rv, en in zip(self.final_polys(mid, under_ids, addrs), raw, ens):
            mat = self.material(th, attr, self.bright(attr, normal, rv[0][2], cam), env=en is not None)
            w, h = 32 << (th[0] & 7), 32 << ((th[0] >> 3) & 7)
            g = groups.setdefault(mat, ([], [], [], []))
            base = len(g[0])
            pos, tris = mx.triangles(verts, normal)
            for k, (p, (u, v)) in enumerate(zip(pos, uvs)):
                g[0].append(p)
                g[1].append((u / w, v / h))
                g[3].append([x / 16384 for x in en[k]] if en else None)
            for tri in tris:
                g[2].extend(base + i for i in tri)
        if not groups:
            self.meshes[ck] = None
            return None
        prims = []
        for mat, (pos, uv, idx, envn) in groups.items():
            pa = self.accessor(b''.join(struct.pack('<3f', *p) for p in pos), 5126, len(pos), 'VEC3',
                               {'min': [min(p[i] for p in pos) for i in range(3)], 'max': [max(p[i] for p in pos) for i in range(3)]})
            ta = self.accessor(b''.join(struct.pack('<2f', *t) for t in uv), 5126, len(uv), 'VEC2')
            ia = self.accessor(struct.pack('<%dI' % len(idx), *idx), 5125, len(idx), 'SCALAR')
            at = {'POSITION': pa, 'TEXCOORD_0': ta}
            if envn[0] is not None and 'extras' in self.gl['materials'][mat]:
                for k in range(3):
                    at['TEXCOORD_%d' % (k + 1)] = self.accessor(b''.join(struct.pack('<2f', n[k], 0.0) for n in envn), 5126, len(envn), 'VEC2')
            prims.append({'attributes': at, 'indices': ia, 'material': mat})
        self.gl['meshes'].append({'name': 'model_%04x' % mid, 'primitives': prims})
        self.meshes[ck] = len(self.gl['meshes']) - 1
        return self.meshes[ck]

    def node(self, name, parent=None, matrix=None, mid=None, trs=None, under_ids=(), cam=None, addrs=None, env=None):
        n = {'name': name}
        if env:   # the env angle this draw used (16-bit), for tools/m2selblend.py
            n['extras'] = {'env_angle': self.env_angle(mid, addrs, env)}
        if trs:
            t, q, sc = trs
            n.update(translation=t, rotation=q, scale=[sc] * 3)
        elif matrix:
            t, q, sc = to_gl(matrix)
            n.update(translation=t, rotation=q, scale=[sc] * 3)
        if mid is not None:
            me = self.mesh(mid, under_ids, cam, addrs, env)
            if me is not None:
                n['mesh'] = me
        self.gl['nodes'].append(n)
        idx = len(self.gl['nodes']) - 1
        if parent is None:
            self.gl['scenes'][0]['nodes'].append(idx)
        else:
            self.gl['nodes'][parent].setdefault('children', []).append(idx)
        return idx

    def animation(self, name, nodes, frames_per_node, fps):
        """frames_per_node: list (per node) of lists of geometrizer matrices."""
        anim = {'name': name, 'channels': [], 'samplers': []}
        count = max(len(f) for f in frames_per_node if f)
        times = struct.pack('<%df' % count, *[i / fps for i in range(count)])
        tacc = self.accessor(times, 5126, count, 'SCALAR', {'min': [0.0], 'max': [(count - 1) / fps]})
        for nd, frames in zip(nodes, frames_per_node):
            if not frames:
                continue
            trs = [to_gl(m) for m in frames]
            ta = self.accessor(b''.join(struct.pack('<3f', *t) for t, q, s in trs), 5126, len(trs), 'VEC3')
            ra = self.accessor(b''.join(struct.pack('<4f', *q) for t, q, s in trs), 5126, len(trs), 'VEC4')
            for path, acc in (('translation', ta), ('rotation', ra)):
                anim['samplers'].append({'input': tacc, 'output': acc, 'interpolation': 'LINEAR'})
                anim['channels'].append({'sampler': len(anim['samplers']) - 1, 'target': {'node': nd, 'path': path}})
        self.gl['animations'].append(anim)

    def camera(self, focal):
        self.gl.setdefault('cameras', []).append({'type': 'perspective', 'perspective': {
            'yfov': 2 * math.atan(192 / focal), 'aspectRatio': 496 / 384, 'znear': 0.1, 'zfar': 100000.0}})
        n = {'name': 'game_camera', 'camera': 0}
        self.gl['nodes'].append(n)
        self.gl['scenes'][0]['nodes'].append(len(self.gl['nodes']) - 1)

    def write(self, path):
        gl = self.gl
        while len(self.blob) % 4:
            self.blob.append(0)
        gl['buffers'].append({'byteLength': len(self.blob)})
        for k in ('textures', 'images', 'samplers', 'materials', 'animations'):
            if not gl[k]:
                del gl[k]
        js = json.dumps(gl, separators=(',', ':')).encode()
        js += b' ' * ((4 - len(js) % 4) % 4)
        with open(path, 'wb') as f:
            f.write(struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(self.blob)))
            f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
            f.write(struct.pack('<II', len(self.blob), 0x004E4942) + self.blob)


def racer(rom, state, n, path, motions):
    d = Data(rom)
    g = Glb(rom, state)
    root = g.node('racer_%d' % n)
    row = d.pw(BIKE_ROWS + 4 * n)
    ids = [d.pw(row + 4 * k) for k in range(12)]
    bike = g.node('bike', root)
    g.node('bike_body_%04x' % ids[0], bike, mid=ids[0])
    for slot, table in ((5, OFFSET_A), (11, OFFSET_B)):
        off = [d.pf(table + 12 * n + 4 * i) for i in range(3)]
        g.node('bike_part%d_%04x' % (slot, ids[slot]), bike, matrix=[1, 0, 0, 0, 1, 0, 0, 0, 1] + off, mid=ids[slot])
    rider = g.node('rider', bike, matrix=[0.1, 0, 0, 0, 0.1, 0, 0, 0, 0.1, 0, 0, 0])
    parts = d.part_models(n)
    rest = motions[2]
    nodes = [g.node('part%02d_%04x' % (k, mid), rider, matrix=rest[k][39] if rest[k] else None, mid=mid)
             for k, mid in enumerate(parts)]
    for i, mo in enumerate(motions):
        g.animation('motion_%03d' % i, nodes, mo, MOTION_FPS)
    g.write(path)


# Rider rig (measured over all 199 motions, every 3rd frame, 4,552 frames): for each pair of parts, the point
# fixed in both parts' frames was solved by least squares; these 11 pairs keep one to 0.001 or better (the
# others are off by 3 to 17 units), so they are joints: legs 8-3-0 and 9-4-1, head 2 and arms 5-13-11 and
# 6-14-12 on part 10. Part 7 joins 8, 9 and 10 with play (0.9 to 1.2): the motions move it freely, so it is
# the root. Names follow where each part is in the rest pose (x < 0 is the rider's left).
RIG = [(7, 'pelvis', None), (10, 'chest', 7), (2, 'head', 10),
       (5, 'upper_arm.L', 10), (13, 'forearm.L', 5), (11, 'hand.L', 13),
       (6, 'upper_arm.R', 10), (14, 'forearm.R', 6), (12, 'hand.R', 14),
       (8, 'thigh.L', 7), (3, 'shin.L', 8), (0, 'foot.L', 3),
       (9, 'thigh.R', 7), (4, 'shin.R', 9), (1, 'foot.R', 4)]


def gl4(m):
    """Geometrizer 12-float matrix -> 4x4 in glTF space (z flipped)."""
    import numpy as np
    M = np.eye(4)
    for i in range(3):
        for j in range(3):
            M[i, j] = m[i + 3 * j] * S[i] * S[j]
        M[i, 3] = m[9 + i] * S[i]
    return M


def trs(M):
    """4x4 (rotation, uniform scale, translation) -> glTF translation, rotation xyzw, scale."""
    import numpy as np
    sc = float(np.linalg.norm(M[:3, 0]))
    G = M[:3, :3] / sc
    tr = G[0, 0] + G[1, 1] + G[2, 2]
    if tr > 0:
        s = math.sqrt(tr + 1) * 2
        q = [(G[2, 1] - G[1, 2]) / s, (G[0, 2] - G[2, 0]) / s, (G[1, 0] - G[0, 1]) / s, 0.25 * s]
    elif G[0, 0] > G[1, 1] and G[0, 0] > G[2, 2]:
        s = math.sqrt(1 + G[0, 0] - G[1, 1] - G[2, 2]) * 2
        q = [0.25 * s, (G[0, 1] + G[1, 0]) / s, (G[0, 2] + G[2, 0]) / s, (G[2, 1] - G[1, 2]) / s]
    elif G[1, 1] > G[2, 2]:
        s = math.sqrt(1 + G[1, 1] - G[0, 0] - G[2, 2]) * 2
        q = [(G[0, 1] + G[1, 0]) / s, 0.25 * s, (G[1, 2] + G[2, 1]) / s, (G[0, 2] - G[2, 0]) / s]
    else:
        s = math.sqrt(1 + G[2, 2] - G[0, 0] - G[1, 1]) * 2
        q = [(G[0, 2] + G[2, 0]) / s, (G[1, 2] + G[2, 1]) / s, 0.25 * s, (G[1, 0] - G[0, 1]) / s]
    n = math.sqrt(sum(x * x for x in q))
    return [float(x) for x in M[:3, 3]], [float(x / n) for x in q], sc


def rig_pivots(motions):
    """Each jointed part's pivot in its own frame (glTF space), solved over all motions as above."""
    import numpy as np
    piv = {7: np.zeros(3)}
    for c, name, p in RIG:
        if p is None:
            continue
        A, B = [], []
        for mo in motions:
            for f in range(0, len(mo[c]), 3):
                P, C = gl4(mo[p][f]), gl4(mo[c][f])
                Rp, tp, Rc, tc = P[:3, :3], P[:3, 3], C[:3, :3], C[:3, 3]
                A.append(np.hstack([Rp.T @ Rc, -np.eye(3)]))
                B.append(-(Rp.T @ (tc - tp)))
        piv[c] = np.linalg.lstsq(np.vstack(A), np.concatenate(B), rcond=None)[0][:3]
    return piv


def racer_rigged(rom, state, n, path, motions, piv):
    """The racer as one skinned mesh on an armature: bike root with the front wheel (slot 5), swing arm
    (slot 11) and rear wheel (slot 7, on the arm), and the rider's 15 parts as bones at their pivots; every
    vertex fully on its part's bone, so the game's motions play exactly. All 199 motions are animations of
    the rider's bones (rest pose: motion 2 frame 39)."""
    import numpy as np
    d = Data(rom)
    g = Glb(rom, state)
    row = d.pw(BIKE_ROWS + 4 * n)
    ids = [d.pw(row + 4 * k) for k in range(12)]
    parts = d.part_models(n)
    rest = motions[2]
    T = lambda v: np.array([[1, 0, 0, v[0]], [0, 1, 0, v[1]], [0, 0, 1, v[2]], [0, 0, 0, 1.0]])
    joints = [('bike', None, np.eye(4))]   # (name, parent joint, local 4x4 at rest)
    for slot, table in ((5, OFFSET_A), (11, OFFSET_B)):
        off = [d.pf(table + 12 * n + 4 * i) for i in range(3)]
        joints.append(('bike_part%d' % slot, 0, T([off[0], off[1], -off[2]])))
    joints.append(('rider', 0, np.diag([0.1, 0.1, 0.1, 1.0])))

    def bone(mo, f, c):
        return gl4(mo[c][min(f, len(mo[c]) - 1)]) @ T(piv[c])

    bone_of = {}
    for c, name, p in RIG:
        bone_of[c] = len(joints)
        L = bone(rest, 39, c) if p is None else np.linalg.inv(bone(rest, 39, p)) @ bone(rest, 39, c)
        joints.append((name, 3 if p is None else bone_of[p], L))
    # rear wheel: slot 7, at the swing arm plus prog[0xE750 + 12n], turned about x by the game (spin)
    off = [d.pf(REAR_WHEEL + 12 * n + 4 * i) for i in range(3)]
    rear = len(joints)
    joints.append(('bike_part7', 2, T([off[0], off[1], -off[2]])))
    root = g.node('racer_%d' % n)
    jn, world = [], []
    for name, par, L in joints:
        jn.append(g.node(name, root if par is None else jn[par], trs=trs(L)))
        world.append(L if par is None else world[par] @ L)
    # one mesh: each part's polygons placed in the rest pose, weighted to its joint
    pieces = [(ids[0], 0, np.eye(4)), (ids[5], 1, world[1]), (ids[11], 2, world[2]), (ids[7], rear, world[rear])]
    for c, name, p in RIG:
        pieces.append((parts[c], bone_of[c], world[3] @ gl4(rest[c][39])))
    groups = {}
    for mid, j, M in pieces:
        if not mid:
            continue
        raw = mx.parse_model(rom, mid, raw=True)
        for (verts, uvs, th, attr, normal), rv in zip(g.final_polys(mid, (), None), raw):
            mat = g.material(th, attr, g.bright(attr, normal, rv[0][2], None))
            w, h = 32 << (th[0] & 7), 32 << ((th[0] >> 3) & 7)
            gr = groups.setdefault(mat, ([], [], [], []))
            base = len(gr[0])
            pos, tris = mx.triangles(verts, normal)
            for pt, (u, v) in zip(pos, uvs):
                q = M @ np.array([pt[0], pt[1], pt[2], 1.0])
                gr[0].append((float(q[0]), float(q[1]), float(q[2])))
                gr[1].append((u / w, v / h))
                gr[3].append(j)
            for tri in tris:
                gr[2].extend(base + i for i in tri)
    prims = []
    for mat, (pos, uv, idx, jj) in groups.items():
        pa = g.accessor(b''.join(struct.pack('<3f', *q) for q in pos), 5126, len(pos), 'VEC3',
                        {'min': [min(q[i] for q in pos) for i in range(3)], 'max': [max(q[i] for q in pos) for i in range(3)]})
        ta = g.accessor(b''.join(struct.pack('<2f', *t) for t in uv), 5126, len(uv), 'VEC2')
        ja = g.accessor(b''.join(struct.pack('<4H', j, 0, 0, 0) for j in jj), 5123, len(jj), 'VEC4')
        wa = g.accessor(struct.pack('<4f', 1, 0, 0, 0) * len(jj), 5126, len(jj), 'VEC4')
        ia = g.accessor(struct.pack('<%dI' % len(idx), *idx), 5125, len(idx), 'SCALAR')
        prims.append({'attributes': {'POSITION': pa, 'TEXCOORD_0': ta, 'JOINTS_0': ja, 'WEIGHTS_0': wa},
                      'indices': ia, 'material': mat})
    g.gl['meshes'].append({'name': 'racer_%d' % n, 'primitives': prims})
    ibm = g.accessor(b''.join(struct.pack('<16f', *np.linalg.inv(W).T.flatten()) for W in world), 5126, len(world), 'MAT4')
    g.gl['skins'] = [{'name': 'racer_%d_rig' % n, 'joints': jn, 'skeleton': jn[0], 'inverseBindMatrices': ibm}]
    mesh_node = g.node('racer_%d_mesh' % n, root)
    g.gl['nodes'][mesh_node].update(mesh=len(g.gl['meshes']) - 1, skin=0)
    # motions: each rider bone's local transform per frame
    for i, mo in enumerate(motions):
        count = max(len(p) for p in mo if p)
        times = struct.pack('<%df' % count, *[k / MOTION_FPS for k in range(count)])
        tacc = g.accessor(times, 5126, count, 'SCALAR', {'min': [0.0], 'max': [(count - 1) / MOTION_FPS]})
        anim = {'name': 'motion_%03d' % i, 'channels': [], 'samplers': []}
        for c, name, p in RIG:
            loc = [trs(bone(mo, f, c) if p is None else np.linalg.inv(bone(mo, f, p)) @ bone(mo, f, c)) for f in range(count)]
            ta = g.accessor(b''.join(struct.pack('<3f', *t) for t, q, sc in loc), 5126, count, 'VEC3')
            ra = g.accessor(b''.join(struct.pack('<4f', *q) for t, q, sc in loc), 5126, count, 'VEC4')
            for pth, acc in (('translation', ta), ('rotation', ra)):
                anim['samplers'].append({'input': tacc, 'output': acc, 'interpolation': 'LINEAR'})
                anim['channels'].append({'sampler': len(anim['samplers']) - 1, 'target': {'node': jn[bone_of[c]], 'path': pth}})
        g.gl['animations'].append(anim)
    g.write(path)


def selection_exact(rom, state, trace, window, out_dir):
    """scene.json + PNGs for tools/m2selspin.py: every object of one selection-screen 3D window, placed in the
    game's camera space as drawn (Blender axes: Model 2 x, z, y), with the game's shading data (tools/m2blend.py
    materials: per-polygon ambient/diffuse from the texture-parameter table after the frame's op 0x06 updates,
    normal and third point for the headlight) and, for env-mapped objects, the env normals per corner."""
    os.makedirs(out_dir, exist_ok=True)
    d = Data(rom)
    rom.geotex = state.geotex
    focal, windows, cur, tp_updates = None, [], None, []
    for l in open(trace):
        f = l.split()
        if not l.startswith('T '):
            continue
        words = [int(x, 16) for x in f[f.index(':') + 1:]]
        if f[3] == '0b':
            cur = [struct.unpack('<f', struct.pack('<I', w))[0] for w in words]
        elif f[3] == '09':
            focal = struct.unpack('<f', struct.pack('<I', words[0]))[0]
        elif f[3] == '06':
            tp_updates.append(words)
        elif f[3] == '03':
            windows.append([focal, words, []])
        elif f[3] == '01' and cur is not None and windows:
            windows[-1][2].append((words[2], list(cur), (words[0], words[1])))
    by_oba = {u32(rom.prog, 0x4F500 + 16 * i + 8): i for i in range(mx.MODEL_COUNT)}
    wfocal, wwords, objs = windows[window]
    g = Glb(rom, state)
    for wds in tp_updates:
        idx = wds[0] >> 2
        for k in range(wds[1]):
            prm = wds[2 + 2 * k]
            g.tp[(idx + k) & 31] = (prm & 0xFF, (prm >> 8) & 0xFF)
    B = lambda v: (v[0], v[2], v[1])
    xf = lambda m, v, t=1.0: [v[0] * m[k] + v[1] * m[3 + k] + v[2] * m[6 + k] + t * m[9 + k] for k in range(3)]
    mats, mat_index, models = [], {}, []

    def material(th, attr, env):
        th0 = th[0]
        textured = (th0 >> 14) & 1
        env = bool(env and textured)
        key = (th if textured else ('flat', th[3]), (attr >> 17) & 1, (th0 >> 15) & 1, env)
        if key in mat_index:
            return mat_index[key]
        name = 'm%04d' % len(mats)
        m = {'name': name, 'textured': bool(textured), 'double': bool((attr >> 17) & 1), 'checker': bool((th0 >> 15) & 1),
             'transparent': bool((th0 >> 13) & 1)}
        if textured:
            w, h, rgba = state.value_texture(th)
            open(os.path.join(out_dir, name + '_value.png'), 'wb').write(mx.png(w, h, rgba))
            lw, lh, lut = state.lut(th)
            m.update(value=name + '_value.png', wrap=mx.wrap_modes(th0), size=[w, h])
            if env:
                m['env_size'] = [w, h]
        else:
            lw, lh, lut = state.flat_lut(th[3])
        open(os.path.join(out_dir, name + '_lut.png'), 'wb').write(mx.png(lw, lh, lut))
        m['lut'] = name + '_lut.png'
        mats.append(m)
        mat_index[key] = len(mats) - 1
        return mat_index[key]

    drawn = {}
    for i, (oba, m, ad) in enumerate(objs):
        if oba not in by_oba:
            continue
        mid = by_oba[oba]
        mk = tuple(round(x, 6) for x in m)
        under = drawn.get(mk, ())
        drawn[mk] = under + ((mid, ad),)
        env = d.env_vertices(mid) if ad[0] & 0x800000 else None
        raw = mx.parse_model(rom, mid, raw=True, addrs=ad)
        ens = g.env_normals(mid, ad, env) if env else [None] * len(raw)
        verts, faces, uvs, fmat, famb, fdif, fn, fp, fenv = [], [], [], [], [], [], [], [], []
        for (pv, puv, th, attr, normal), rv, en in zip(g.final_polys(mid, under, ad), raw, ens):
            mi = material(th, attr, en is not None)
            w, h = 32 << (th[0] & 7), 32 << ((th[0] >> 3) & 7)
            _, tris = mx.triangles(pv, normal)
            base = len(verts)
            verts.extend(B(xf(m, v)) for v in pv)
            dif, amb = g.tp[(attr >> 18) & 31]
            for tri in tris:
                faces.append([base + k for k in tri])
                uvs.append([[puv[k][0] / w, 1.0 - puv[k][1] / h] for k in tri])
                fmat.append(mi); famb.append(amb); fdif.append(dif)
                fn.append(B(xf(m, normal, 0.0))); fp.append(B(xf(m, rv[0][2])))   # the geometrizer lights with the third point
                if en:
                    fenv.append([[x / 16384 for x in en[k]] for k in tri])
        model = {'name': 'object_%02d_%04x' % (i, mid), 'verts': verts, 'faces': faces, 'uvs': uvs, 'mat': fmat,
                 'amb': famb, 'dif': fdif, 'n': fn, 'p': fp, 'matrix': m}
        if env:
            model.update(env=fenv, env_angle=g.env_angle(mid, ad, env))
        models.append(model)
    json.dump({'materials': mats, 'models': models, 'focal': wfocal, 'window': wwords},
              open(os.path.join(out_dir, 'scene.json'), 'w'))
    return len(models), len(mats)


def selection(rom, state, trace, n, path_prefix):
    """One .glb per 3D window the game drew (each window has its own projection centre and focal length)."""
    d = Data(rom)
    focal, windows, cur, tp_updates = None, [], None, []   # windows: [focal, [objects]]
    for l in open(trace):
        f = l.split()
        if not l.startswith('T '):
            continue
        words = [int(x, 16) for x in f[f.index(':') + 1:]]
        if f[3] == '0b':
            cur = [struct.unpack('<f', struct.pack('<I', w))[0] for w in words]
        elif f[3] == '09':
            focal = struct.unpack('<f', struct.pack('<I', words[0]))[0]
        elif f[3] == '06':
            tp_updates.append(words)
        elif f[3] == '03':
            windows.append([focal, []])
        elif f[3] == '01' and cur is not None and windows:
            windows[-1][1].append((f[5], words[2], list(cur), (words[0], words[1])))
    by_oba = {u32(rom.prog, 0x4F500 + 16 * i + 8): i for i in range(mx.MODEL_COUNT)}
    parts = d.part_models(n)
    mo = d.motion(d.pw(SELECT_MOTION + 4 * n))
    written = []
    for wi, (wfocal, objs) in enumerate(windows):
        objs = [o for o in objs if o[1] in by_oba]
        rom.geotex = state.geotex
        if not objs:
            continue
        g = Glb(rom, state)
        for wds in tp_updates:   # the texture-parameter entries in effect (op 0x06: index * 4, count, pairs)
            idx = wds[0] >> 2
            for k in range(wds[1]):
                prm = wds[2 + 2 * k]
                g.tp[(idx + k) & 31] = (prm & 0xFF, (prm >> 8) & 0xFF)
        root = g.node('selection_%d_window_%d' % (n, wi))
        rider_root = None
        for w, oba, m, ad in objs:
            if w == '0008dbac' and rider_root is None and by_oba[oba] == parts[0] and mo[0]:
                rider_root = mat_mul(m, mat_inv(mo[0][0]))
        drawn = {}   # matrix -> models already drawn with it (in the game's order)
        for i, (w, oba, m, ad) in enumerate(objs):
            if w == '0008dbac' and rider_root is not None:
                continue
            mk = tuple(round(x, 6) for x in m)
            env = d.env_vertices(by_oba[oba]) if ad[0] & 0x800000 else None   # texture points in texture RAM: env-mapped
            g.node('object_%02d_%04x' % (i, by_oba[oba]), root, matrix=m, mid=by_oba[oba], under_ids=drawn.get(mk, ()), cam=m, addrs=ad, env=env)
            drawn[mk] = drawn.get(mk, ()) + ((by_oba[oba], ad),)
        if rider_root is not None:
            rn = g.node('rider', root, matrix=rider_root)
            sent = [(m, ad) for w, oba, m, ad in objs if w == '0008dbac']   # the parts as the game sent them, in order
            nodes = [g.node('part%02d_%04x' % (k, mid), rn, matrix=mo[k][0] if mo[k] else None, mid=mid,
                            cam=sent[k][0] if k < len(sent) else None, addrs=sent[k][1] if k < len(sent) else None)
                     for k, mid in enumerate(parts)]
            g.animation('selection_motion_%03d' % d.pw(SELECT_MOTION + 4 * n), nodes, mo, MOTION_FPS)
        if wfocal:
            g.camera(wfocal)
        path = '%s_window%d.glb' % (path_prefix, wi)
        g.write(path)
        written.append((os.path.basename(path), len(objs), rider_root is not None))
    return written


def main():
    rom_dir, state_dir, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    rom = mx.Rom(rom_dir)
    d = Data(rom)
    motions = [d.motion(i) for i in range(MOTION_COUNT)]
    if '--tgpcos' in sys.argv:
        load_tgp_cs(sys.argv[sys.argv.index('--tgpcos') + 1])
    if '--racers' in sys.argv:   # rigged: one skinned mesh on an armature (RIG), all motions on the bones
        state = mx.State(state_dir)
        piv = rig_pivots(motions)
        for n in range(10):
            racer_rigged(rom, state, n, os.path.join(out, 'racer_%d.glb' % n), motions, piv)
            print('racer_%d.glb' % n)
    if '--exact' in sys.argv:   # --exact <state dir>:<trace>:<window>: tools/m2selspin.py data in <out dir>
        sdir, trace, wi = sys.argv[sys.argv.index('--exact') + 1].rsplit(':', 2)
        print('%s: %d objects, %d materials' % ((out,) + selection_exact(rom, mx.State(sdir), trace, int(wi), out)))
        return
    for arg in sys.argv[4:]:
        if '=' in arg and ':' in arg:
            name, rest = arg.split('=', 1)
            sdir, trace, n = rest.rsplit(':', 2)
            for fn, cnt, rider in selection(rom, mx.State(sdir), trace, int(n), os.path.join(out, 'select_%s' % name)):
                print('%s: %d objects%s' % (fn, cnt, ', rider animated' if rider else ''))


if __name__ == '__main__':
    main()
