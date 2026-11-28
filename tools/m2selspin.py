"""Blender: a selection-screen 3D window turning as the game turns it, with the game's shading and chrome.

usage: blender -b --python m2selspin.py -- <exact dir> <out.blend> <tgpcos.bin> [<render dir>]

<exact dir>: python m2chars.py <rom dir> <state dir> <exact dir> --tgpcos <tgpcos.bin> --exact <state>:<trace>:<window>
Every object is placed in the game's camera space as the game drew it in the captured frame and parented to a pivot
at the env-mapped object (the bike). On the selection screen the bike, its floor and the rider turn rigidly about
the bike's y axis and the bike's env angle advances 64 per frame (frames 785..870): 1,024 frames per turn, at the
57.52 Hz frame rate. Frame k of the animation (1..1024) is the captured frame + (k - 1).
Shading: tools/m2blend.py materials (light (0, 0, 1) in camera space, per polygon, the game's colour tables),
given in object space so they follow the turn. Chrome: tools/m2selblend.py geometry nodes (env angle from the turn).
Camera: the game camera (origin, focal from the window's op 0x09); the window's projection centre is the screen
centre after the CRTC offset (256 - 8, 384 - 282 + 90), so no lens shift.
"""
import json
import math
import os
import sys

import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m2blend   # noqa: E402
import m2selblend   # noqa: E402

STEPS_PER_FRAME = 64
FRAMES = 65536 // STEPS_PER_FRAME
FPS = 57.52


def B(v):
    return Vector((v[0], v[2], v[1]))   # Model 2 -> Blender


def main():
    argv = sys.argv[sys.argv.index('--') + 1:]
    d, out_blend, tgpcos = argv[0], argv[1], argv[2]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.view_settings.view_transform = 'Standard'
    sc.render.resolution_x, sc.render.resolution_y = 992, 768
    scene = json.load(open(os.path.join(d, 'scene.json')))
    mats = [m2blend.make_material(m, d, space='OBJECT') for m in scene['materials']]
    for m, mat in zip(scene['materials'], mats):   # env materials sample the per-frame texture points
        if 'env_size' in m:
            nt = mat.node_tree
            an = nt.nodes.new('ShaderNodeAttribute'); an.attribute_name = 'env_uv_%dx%d' % tuple(m['env_size'])
            for n in list(nt.nodes):
                if n.type == 'UVMAP':
                    for l in list(n.outputs[0].links):
                        nt.links.new(an.outputs['Vector'], l.to_socket)
                    nt.nodes.remove(n)
    body = [md for md in scene['models'] if 'env_angle' in md][0]
    m = body['matrix']
    ax, ay, az = (B([m[3 * k], m[3 * k + 1], m[3 * k + 2]]).normalized() for k in range(3))   # model x, y, z axes
    pivot = bpy.data.objects.new('turntable', None)
    sc.collection.objects.link(pivot)
    pivot.matrix_world = Matrix.Translation(B(m[9:12])) @ Matrix((ax, az, ay)).transposed().to_4x4()
    bpy.context.view_layer.update()
    table = m2selblend.table_object(tgpcos)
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
        sc.collection.objects.link(ob)
        ob.parent = pivot
        ob.matrix_parent_inverse = pivot.matrix_world.inverted()
        if 'env' in md:
            for k in range(3):   # env normals / 16384 (game model space), x of UVMap.001/2/3 as m2selblend reads them
                a = me.attributes.new('UVMap.%03d' % (k + 1), 'FLOAT_VECTOR', 'CORNER')
                for poly, fe in zip(me.polygons, md['env']):
                    for li, n in zip(poly.loop_indices, fe):
                        a.data[li].vector = (n[k], 0.0, 0.0)
            sizes = sorted({tuple(scene['materials'][mi]['env_size']) for mi in used if 'env_size' in scene['materials'][mi]})
            mod = ob.modifiers.new('game env map', 'NODES')
            mod.node_group = m2selblend.gn_tree('env_map_' + ob.name, table, md['env_angle'], ax, az, sizes, local_x=ax)
    # the turn: +64 steps a frame about the bike's y axis (Blender local z of the pivot) raises the env angle by 64
    base = pivot.matrix_world.copy()
    pivot.rotation_mode = 'QUATERNION'
    for k in range(FRAMES + 1):
        pivot.matrix_world = base @ Matrix.Rotation(k * STEPS_PER_FRAME * 2 * math.pi / 65536, 4, 'Z')
        pivot.keyframe_insert('rotation_quaternion', frame=k + 1)
        pivot.keyframe_insert('location', frame=k + 1)
    for fc in pivot.animation_data.action.fcurves:
        for kp in fc.keyframe_points:
            kp.interpolation = 'LINEAR'
    sc.frame_start, sc.frame_end = 1, FRAMES
    sc.render.fps, sc.render.fps_base = 5752, 100
    cam = bpy.data.objects.new('game_camera', bpy.data.cameras.new('game_camera'))
    sc.collection.objects.link(cam)
    right, up, fwd = B((1, 0, 0)), B((0, 1, 0)), B((0, 0, 1))
    cam.matrix_world = Matrix((right, up, -fwd)).transposed().to_4x4()
    cam.data.sensor_fit = 'HORIZONTAL'
    cam.data.angle = 2 * math.atan(248 / scene['focal'])
    cam.data.clip_start, cam.data.clip_end = 0.05, 100.0
    sc.camera = cam
    sc.world = bpy.data.worlds.new('black')
    sc.world.color = (0, 0, 0)
    sc.frame_set(1)
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=out_blend)
    print('built %d objects, %d materials, %d frames' % (len(scene['models']), len(mats), FRAMES))
    if len(argv) > 3:
        sc.render.filepath = os.path.join(argv[3], 'f')
        sc.render.image_settings.file_format = 'PNG'
        bpy.ops.render.render(animation=True)


if __name__ == '__main__':
    main()
