"""Blender: import a selection-screen .glb from m2chars.py and drive its env-mapped (chrome) materials the way the
game does, so the chrome follows the object when it is turned (docs/model-format.md section 10).

usage: blender -b --python m2selblend.py -- <scene.glb> <out.blend> <tgpcos.bin>

Each frame the game sends every env normal n (model space, x 16384) through the TGP (function 0x21), which turns it
about the model's y axis by the object's 16-bit env angle a: x' = cos a * x - sin a * z in float32 with the TGP's
own cos/sin (tgpcos.bin, dumped from the TGP for every angle), y' = y. The i960 adds 16384.0, truncates and scales
to 0..8 * texture size: each corner's texture point (u from x', v from y'), which the geometrizer interpolates
across the polygon. The camera does not enter it. On the selection screen a = 0x7C30 (174.6387 deg) minus the
bike's turntable yaw (measured at frames 785/800/830/870).
Here a Geometry Nodes modifier does the same per corner: the object's yaw about its model y axis relative to the
pose it was exported with gives a = exported angle (node extras env_angle) - that yaw, rounded to 16 bits; cos/sin
come from the TGP table; then the game's float32 steps. The texture point is stored as corner attribute
env_uv_<w>x<h>, which the env materials sample. The env normals / 16384 are TEXCOORD_1/2/3 (u = x, y, z).
"""
import math
import struct
import sys

import bpy
from mathutils import Vector


def out_of(node, typ):
    return [s for s in node.outputs if s.enabled and s.type == typ][0]


def table_object(path):
    """A point cloud of 65536 points with attributes cos, sin: the TGP's values for each 16-bit angle."""
    b = open(path, 'rb').read()
    me = bpy.data.meshes.new('tgp_env_cos_sin')
    me.vertices.add(65536)
    for nm, off, sg in (('cos', 0, 1.0), ('sin', 12, -1.0)):
        a = me.attributes.new(nm, 'FLOAT', 'POINT')
        a.data.foreach_set('value', [sg * struct.unpack_from('<f', b, 36 * k + off)[0] / 16384 for k in range(65536)])
    ob = bpy.data.objects.new('tgp_env_cos_sin', me)
    bpy.context.scene.collection.objects.link(ob)
    ob.hide_render = ob.hide_viewport = True
    return ob


def gn_tree(name, table, angle, axis_x, axis_z, sizes, local_x=(1.0, 0.0, 0.0)):
    """Corner attributes env_uv_<w>x<h>. axis_x / axis_z: the model's x and z axes in world space as exported;
    local_x: the model's x axis in the object's own space."""
    g = bpy.data.node_groups.new(name, 'GeometryNodeTree')
    g.inputs.new('NodeSocketGeometry', 'Geometry')
    g.outputs.new('NodeSocketGeometry', 'Geometry')
    N = g.nodes.new
    L = g.links.new
    gi, go = N('NodeGroupInput'), N('NodeGroupOutput')

    def op(o, a, b=None):
        n = N('ShaderNodeMath'); n.operation = o
        for i, v in enumerate((a, b)):
            if v is None:
                continue
            if isinstance(v, (int, float)):
                n.inputs[i].default_value = v
            else:
                L(v, n.inputs[i])
        return n.outputs[0]

    def named(nm, typ):
        n = N('GeometryNodeInputNamedAttribute'); n.data_type = typ; n.inputs['Name'].default_value = nm
        return out_of(n, 'VECTOR' if typ == 'FLOAT_VECTOR' else 'VALUE')

    def comp_x(sock):
        s = N('ShaderNodeSeparateXYZ'); L(sock, s.inputs[0])
        return s.outputs[0]

    nx, ny, nz = (comp_x(named(m, 'FLOAT_VECTOR')) for m in ('UVMap.001', 'UVMap.002', 'UVMap.003'))
    # the model's x axis now (game x = Blender object x), measured in the exported model frame: (cos d, -sin d)
    so = N('GeometryNodeSelfObject')
    oi = N('GeometryNodeObjectInfo'); oi.transform_space = 'ORIGINAL'; L(so.outputs[0], oi.inputs['Object'])
    rot = N('ShaderNodeVectorRotate'); rot.rotation_type = 'EULER_XYZ'
    rot.inputs['Vector'].default_value = local_x; L(oi.outputs['Rotation'], rot.inputs['Rotation'])
    dots = []
    for ax in (axis_x, axis_z):
        d = N('ShaderNodeVectorMath'); d.operation = 'DOT_PRODUCT'
        L(rot.outputs[0], d.inputs[0]); d.inputs[1].default_value = ax
        dots.append(out_of(d, 'VALUE'))
    yaw = op('ARCTAN2', op('MULTIPLY', dots[1], -1.0), dots[0])
    a = op('ROUND', op('SUBTRACT', float(angle), op('MULTIPLY', yaw, 65536 / (2 * math.pi))))
    wrap = N('ShaderNodeMath'); wrap.operation = 'WRAP'
    L(a, wrap.inputs[0]); wrap.inputs[1].default_value = 65536.0; wrap.inputs[2].default_value = 0.0
    ti = N('GeometryNodeObjectInfo'); ti.inputs['Object'].default_value = table
    cs = []
    for nm in ('cos', 'sin'):
        si = N('GeometryNodeSampleIndex'); si.data_type = 'FLOAT'; si.domain = 'POINT'
        L(ti.outputs['Geometry'], si.inputs['Geometry'])
        L(named(nm, 'FLOAT'), [s for s in si.inputs if s.name == 'Value' and s.enabled][0])
        L(wrap.outputs[0], si.inputs['Index'])
        cs.append(out_of(si, 'VALUE'))
    x = op('SUBTRACT', op('MULTIPLY', cs[0], nx), op('MULTIPLY', cs[1], nz))   # float32, as the TGP
    geo = gi.outputs[0]
    for w, h in sizes:
        # int(x' + 16384.0) * 8 * size >> 15 with x' = 16384 * x: floor(f32(x + 1) * 4 * size) (powers of two: exact)
        uv = [op('DIVIDE', op('FLOOR', op('MULTIPLY', op('ADD', v, 1.0), 4.0 * size)), 8.0 * size)
              for v, size in ((x, w), (ny, h))]
        c = N('ShaderNodeCombineXYZ'); L(uv[0], c.inputs[0]); L(op('SUBTRACT', 1.0, uv[1]), c.inputs[1])
        st = N('GeometryNodeStoreNamedAttribute'); st.data_type = 'FLOAT2'; st.domain = 'CORNER'
        st.inputs['Name'].default_value = 'env_uv_%dx%d' % (w, h)
        L(geo, st.inputs['Geometry'])
        L(c.outputs[0], [s for s in st.inputs if s.name == 'Value' and s.enabled][0])
        geo = st.outputs[0]
    L(geo, go.inputs[0])
    return g


def setup(ob, table):
    rot = ob.matrix_world.to_3x3().normalized()
    axis_x = rot @ Vector((1.0, 0.0, 0.0))   # game model x = Blender object x
    axis_z = rot @ Vector((0.0, 1.0, 0.0))   # game model z = Blender object y (glTF z flip, then glTF -> Blender)
    mats = [s for s in ob.material_slots if s.material is not None and 'env_size' in s.material]
    sizes = sorted({tuple(s.material['env_size']) for s in mats})
    mod = ob.modifiers.new('game env map', 'NODES')
    mod.node_group = gn_tree('env_map_' + ob.name, table, ob['env_angle'], axis_x, axis_z, sizes)
    for slot in mats:
        mat = slot.material
        if mat.users > 1:
            mat = slot.material = mat.copy()
        nt = mat.node_tree
        an = nt.nodes.new('ShaderNodeAttribute')
        an.attribute_type = 'GEOMETRY'
        an.attribute_name = 'env_uv_%dx%d' % tuple(mat['env_size'])
        for n in nt.nodes:
            if n.type == 'TEX_IMAGE':
                for l in list(n.inputs['Vector'].links):
                    nt.links.remove(l)
                nt.links.new(an.outputs['Vector'], n.inputs['Vector'])


def main():
    argv = sys.argv[sys.argv.index('--') + 1:]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=argv[0])
    sc = bpy.context.scene
    bpy.context.view_layer.update()
    envs = [ob for ob in sc.objects if 'env_angle' in ob and ob.type == 'MESH']
    if envs:
        table = table_object(argv[2])
        for ob in envs:
            setup(ob, table)
    for mat in bpy.data.materials:   # nearest texel (no filtering), as asked
        if mat.use_nodes:
            for n in mat.node_tree.nodes:
                if n.type == 'TEX_IMAGE':
                    n.interpolation = 'Closest'
    cams = [o for o in sc.objects if o.type == 'CAMERA']
    if cams:
        sc.camera = cams[0]
        cams[0].data.sensor_fit = 'VERTICAL'
    sc.view_settings.view_transform = 'Standard'
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=argv[1])
    print('env-mapped objects: %d' % len(envs))


if __name__ == '__main__':
    main()
