"""Build a Blender scene with Motor Raid's own shading from tools/m2export.py --exact data.

usage: blender -b --python m2blend.py -- <exact dir> <out.blend> [<render.png> <12 camera matrix words>] [--sky <stage>_sky.json]

--sky sets the world background to the stage's sky panorama, placed as tools/m2sky.py measured it.
Images are packed into the .blend.

Each material computes the game's polygon brightness from the active camera (light (0, 0, 1) in camera
space, src/video/m2geo.c luminance without specular):
  dotl = normal.z, dotp = normal . point (camera space, point = the polygon's third vertex)
  brightness = floor(clamp(ambient + diffuse * (|dotl| if dotl * dotp >= 0 else 0), 0, 255))
then looks up its colour table: x = blended texel value >> 1, y = brightness (src/video/m2video.c).
Blender's shader camera space (Vector Transform 'CAMERA') looks along +z like Model 2's (measured: with z negated
the lit test failed and only the ambient remained), so dotl = n.z and dotp = n . p there.
The optional camera is a geometrizer matrix (12 hex words: rotation m0..m8, translation m9..m11),
focal length 280 over a 496 x 384 screen.
"""
import json
import math
import os
import struct
import sys

import bpy
from mathutils import Matrix, Vector


def node_math(nt, op, a, b=None, clamp=False):
    n = nt.nodes.new('ShaderNodeMath')
    n.operation = op
    n.use_clamp = clamp
    for i, v in enumerate((a, b)):
        if v is None:
            continue
        if isinstance(v, (int, float)):
            n.inputs[i].default_value = v
        else:
            nt.links.new(v, n.inputs[i])
    return n.outputs[0]


def attr(nt, name, out='Vector'):
    n = nt.nodes.new('ShaderNodeAttribute')
    n.attribute_name = name
    return n.outputs[out]


def image(nt, path, closest, extension='EXTEND', colour=False):
    n = nt.nodes.new('ShaderNodeTexImage')
    n.image = bpy.data.images.load(path, check_existing=True)
    n.image.colorspace_settings.name = 'sRGB' if colour else 'Non-Color'
    n.interpolation = 'Closest' if closest else 'Linear'
    n.extension = extension
    return n


def make_material(m, d, space='WORLD'):
    """space: where the m2_n / m2_p attributes are given (OBJECT when the objects move, e.g. tools/m2selspin.py)."""
    mat = bpy.data.materials.new(m['name'])
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    # brightness from the camera
    tn = nt.nodes.new('ShaderNodeVectorTransform'); tn.vector_type = 'VECTOR'
    tn.convert_from, tn.convert_to = space, 'CAMERA'
    nt.links.new(attr(nt, 'm2_n'), tn.inputs[0])
    tp = nt.nodes.new('ShaderNodeVectorTransform'); tp.vector_type = 'POINT'
    tp.convert_from, tp.convert_to = space, 'CAMERA'
    nt.links.new(attr(nt, 'm2_p'), tp.inputs[0])
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(tn.outputs[0], sep.inputs[0])
    dot = nt.nodes.new('ShaderNodeVectorMath'); dot.operation = 'DOT_PRODUCT'
    nt.links.new(tn.outputs[0], dot.inputs[0]); nt.links.new(tp.outputs[0], dot.inputs[1])
    dotl = sep.outputs['Z']
    prod = node_math(nt, 'MULTIPLY', dotl, dot.outputs['Value'])
    lit = node_math(nt, 'GREATER_THAN', prod, -1e-30)                  # dotl * dotp >= 0
    diff = node_math(nt, 'MULTIPLY', node_math(nt, 'ABSOLUTE', dotl), lit)
    lum = node_math(nt, 'MULTIPLY_ADD', diff, attr(nt, 'm2_dif', 'Fac'))
    nt.links.new(attr(nt, 'm2_amb', 'Fac'), lum.node.inputs[2])
    bright = node_math(nt, 'FLOOR', node_math(nt, 'MINIMUM', node_math(nt, 'MAXIMUM', lum, 0.0), 255.0))
    # the table's row y = brightness, stored top-down; Blender image v runs bottom-up
    y = node_math(nt, 'SUBTRACT', 1.0, node_math(nt, 'DIVIDE', node_math(nt, 'ADD', bright, 0.5), 256.0))
    comb = nt.nodes.new('ShaderNodeCombineXYZ')
    nt.links.new(y, comb.inputs['Y'])
    alpha = None
    if m['textured']:
        ws, wt = m['wrap']
        ext = 'MIRROR' if 'mirror' in (ws, wt) else ('REPEAT' if 'repeat' in (ws, wt) else 'EXTEND')
        val = image(nt, os.path.join(d, m['value']), True, ext)   # nearest texel (no filtering), as asked
        uv = nt.nodes.new('ShaderNodeUVMap'); nt.links.new(uv.outputs[0], val.inputs[0])
        step = node_math(nt, 'FLOOR', node_math(nt, 'DIVIDE', node_math(nt, 'MULTIPLY', val.outputs['Color'], 255.0), 2.0))
        x = node_math(nt, 'DIVIDE', node_math(nt, 'ADD', step, 0.5), 128.0)
        nt.links.new(x, comb.inputs['X'])
        if m['transparent']:
            alpha = val.outputs['Alpha']
    else:
        comb.inputs['X'].default_value = 0.5
    lut = image(nt, os.path.join(d, m['lut']), True, 'EXTEND', colour=True)
    nt.links.new(comb.outputs[0], lut.inputs[0])
    emit = nt.nodes.new('ShaderNodeEmission'); nt.links.new(lut.outputs['Color'], emit.inputs['Color'])
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    if alpha is not None or m['checker']:
        mix = nt.nodes.new('ShaderNodeMixShader')
        trans = nt.nodes.new('ShaderNodeBsdfTransparent')
        if alpha is not None and m['checker']:
            nt.links.new(node_math(nt, 'MULTIPLY', alpha, 0.5), mix.inputs[0])
        elif alpha is not None:
            nt.links.new(alpha, mix.inputs[0])
        else:
            mix.inputs[0].default_value = 0.5
        nt.links.new(trans.outputs[0], mix.inputs[1]); nt.links.new(emit.outputs[0], mix.inputs[2])
        nt.links.new(mix.outputs[0], out.inputs[0])
        mat.blend_method = 'BLEND' if m['checker'] else 'CLIP'
        mat.alpha_threshold = 0.25   # the renderer keeps a blended texel when its opaque weight >= 1/4
    else:
        nt.links.new(emit.outputs[0], out.inputs[0])
    mat.use_backface_culling = not m['double']
    return mat


def build(d):
    scene = json.load(open(os.path.join(d, 'scene.json')))
    mats = [make_material(m, d) for m in scene['materials']]
    for md in scene['models']:
        me = bpy.data.meshes.new(md['name'])
        me.from_pydata(md['verts'], [], md['faces'])
        used = sorted(set(md['mat']))
        slot = {mi: i for i, mi in enumerate(used)}
        for mi in used:
            me.materials.append(mats[mi])
        for poly, mi in zip(me.polygons, md['mat']):
            poly.material_index = slot[mi]
        uvl = me.uv_layers.new(name='UVMap')
        for poly, fuv in zip(me.polygons, md['uvs']):
            for li, uv in zip(poly.loop_indices, fuv):
                uvl.data[li].uv = uv
        for name, key, kind in (('m2_amb', 'amb', 'FLOAT'), ('m2_dif', 'dif', 'FLOAT'), ('m2_n', 'n', 'FLOAT_VECTOR'), ('m2_p', 'p', 'FLOAT_VECTOR')):
            a = me.attributes.new(name, kind, 'CORNER')
            for poly, v in zip(me.polygons, md[key]):
                for li in poly.loop_indices:
                    if kind == 'FLOAT':
                        a.data[li].value = v
                    else:
                        a.data[li].vector = v
        ob = bpy.data.objects.new(md['name'], me)
        bpy.context.scene.collection.objects.link(ob)
    return len(scene['models']), len(mats)


def sky_world(sky_json):
    """World background = the stage's sky panorama placed as tools/m2sky.py measured it."""
    p = json.load(open(sky_json))
    world = bpy.data.worlds.new('sky')
    bpy.context.scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    tc = nt.nodes.new('ShaderNodeTexCoord')
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(tc.outputs['Generated'], sep.inputs[0])
    # Blender (x, y, z) = Model 2 (x, z, y): heading = atan2(x, y), elevation = atan2(z, |xy|)
    hd = node_math(nt, 'ARCTAN2', sep.outputs['X'], sep.outputs['Y'])
    wrap = nt.nodes.new('ShaderNodeMath'); wrap.operation = 'WRAP'   # inputs: value, max, min
    nt.links.new(node_math(nt, 'SUBTRACT', hd, p['start_heading']), wrap.inputs[0])
    wrap.inputs[1].default_value, wrap.inputs[2].default_value = math.pi, -math.pi
    hd = node_math(nt, 'ADD', wrap.outputs[0], p['start_heading'])   # heading in the race-start turn
    xy = node_math(nt, 'SQRT', node_math(nt, 'ADD', node_math(nt, 'MULTIPLY', sep.outputs['X'], sep.outputs['X']),
                                         node_math(nt, 'MULTIPLY', sep.outputs['Y'], sep.outputs['Y'])))
    el = node_math(nt, 'ARCTAN2', sep.outputs['Z'], xy)
    P = node_math(nt, 'SUBTRACT', 248.0 - p['ch'], node_math(nt, 'MULTIPLY', hd, p['kh']))
    R = node_math(nt, 'ADD', 192.0 + p['cv'], node_math(nt, 'MULTIPLY', el, p['kv']))
    comb = nt.nodes.new('ShaderNodeCombineXYZ')
    nt.links.new(node_math(nt, 'DIVIDE', P, 1024.0), comb.inputs['X'])
    v = node_math(nt, 'SUBTRACT', 1.0, node_math(nt, 'DIVIDE', R, 512.0))
    nt.links.new(node_math(nt, 'MINIMUM', node_math(nt, 'MAXIMUM', v, 0.5 / 512), 1 - 0.5 / 512), comb.inputs['Y'])
    img = image(nt, os.path.join(os.path.dirname(sky_json), p['panorama']), True, 'REPEAT', colour=True)
    nt.links.new(comb.outputs[0], img.inputs[0])
    bg = nt.nodes.new('ShaderNodeBackground'); nt.links.new(img.outputs['Color'], bg.inputs['Color'])
    out = nt.nodes.new('ShaderNodeOutputWorld'); nt.links.new(bg.outputs[0], out.inputs[0])


def camera(words):
    m = [struct.unpack('<f', struct.pack('<I', int(h, 16)))[0] for h in words]
    R = Matrix(((m[0], m[3], m[6]), (m[1], m[4], m[7]), (m[2], m[5], m[8])))
    Rt = R.transposed()
    pos = -(Rt @ Vector((m[9], m[10], m[11])))
    B = lambda v: Vector((v.x, v.z, v.y))   # Model 2 -> Blender, as m2export.export_exact
    right, up, fwd = B(Rt @ Vector((1, 0, 0))), B(Rt @ Vector((0, 1, 0))), B(Rt @ Vector((0, 0, 1)))
    cam = bpy.data.objects.new('game_camera', bpy.data.cameras.new('game_camera'))
    bpy.context.scene.collection.objects.link(cam)
    cam.matrix_world = Matrix.Translation(B(pos)) @ Matrix((right, up, -fwd)).transposed().to_4x4()
    cam.data.sensor_fit = 'HORIZONTAL'
    cam.data.angle = 2 * math.atan(248 / 280)
    cam.data.clip_start, cam.data.clip_end = 1.0, 5000.0
    bpy.context.scene.camera = cam


def main():
    argv = sys.argv[sys.argv.index('--') + 1:]
    d, out_blend = argv[0], argv[1]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.view_settings.view_transform = 'Standard'
    sc.render.resolution_x, sc.render.resolution_y = 992, 768
    n, m = build(d)
    print('built %d models, %d materials' % (n, m))
    if '--sky' in argv:
        sky_world(argv[argv.index('--sky') + 1])
        argv = argv[:argv.index('--sky')]
    if len(argv) >= 4:
        camera(argv[3].split(','))
    bpy.ops.file.pack_all()   # images inside the .blend, so it stands alone
    bpy.ops.wm.save_as_mainfile(filepath=out_blend)
    if len(argv) >= 4:
        sc.render.filepath = argv[2]
        bpy.ops.render.render(write_still=True)


if __name__ == '__main__':
    main()
