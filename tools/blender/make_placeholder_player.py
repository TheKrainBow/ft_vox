"""Build the placeholder player model in an empty scene and export it.

Headless: blender -b --factory-startup --python make_placeholder_player.py -- models/player
writes models/player.ftm, models/player.png and models/player.blend (the scene, to edit
in Blender). Plain colors on a 4x2 texture: one texel per color, every face of a box
mapped to its texel.
"""

import os
import sys

import bmesh
import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import export_ftvox_model  # found through the path added above

# 4x2 texels, row 0 is the bottom one in Blender.
COLORS = [
    (0.86, 0.67, 0.52, 1),  # 0 skin
    (0.86, 0.67, 0.52, 1),  # 1 face: skin, the eyes and mouth go over it (textures/face/)
    (0.20, 0.55, 0.60, 1),  # 2 shirt
    (0.15, 0.42, 0.47, 1),  # 3 sleeves
    (0.25, 0.25, 0.32, 1),  # 4 trousers
    (0.18, 0.13, 0.10, 1),  # 5 shoes (unused for now)
    (1, 1, 1, 1),
    (1, 1, 1, 1),
]

# name, parent, joint (Blender coords), box min, box max, color, front color
PARTS = [
    ("body", None, (0, 0, 0.75), (-0.25, -0.125, 0.75), (0.25, 0.125, 1.42), 2, 2),
    ("head", "body", (0, 0, 1.42), (-0.2, -0.2, 1.42), (0.2, 0.2, 1.82), 0, 1),
    ("arm_l", "body", (0.34, 0, 1.36), (0.25, -0.09, 0.75), (0.43, 0.09, 1.42), 3, 3),
    ("arm_r", "body", (-0.34, 0, 1.36), (-0.43, -0.09, 0.75), (-0.25, 0.09, 1.42), 3, 3),
    ("leg_l", "body", (0.125, 0, 0.75), (0.005, -0.12, 0), (0.245, 0.12, 0.75), 4, 4),
    ("leg_r", "body", (-0.125, 0, 0.75), (-0.245, -0.12, 0), (-0.005, 0.12, 0.75), 4, 4),
]


def texel_uv(index):
    return ((index % 4 + 0.5) / 4.0, (index // 4 + 0.5) / 2.0)


def make_texture(path):
    img = bpy.data.images.new("player", 4, 2, alpha=True)
    img.pixels = [c for color in COLORS for c in color]
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    return img


def make_box(name, joint, lo, hi, color, front, material):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:  # unit cube around 0 -> box, relative to the joint
        for i in range(3):
            t = v.co[i] + 0.5
            v.co[i] = lo[i] + t * (hi[i] - lo[i]) - joint[i]
    uv = bm.loops.layers.uv.new()
    bm.normal_update()
    for f in bm.faces:
        texel = texel_uv(front if f.normal.y < -0.5 else color)
        for loop in f.loops:
            loop[uv].uv = texel
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    obj.location = joint
    bpy.context.scene.collection.objects.link(obj)
    return obj


def main(base):
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj)
    os.makedirs(os.path.dirname(base) or ".", exist_ok=True)
    img = make_texture(base + ".png")
    mat = bpy.data.materials.new("player")
    mat.use_nodes = True
    tex = mat.node_tree.nodes.new("ShaderNodeTexImage")
    tex.image = img
    tex.interpolation = "Closest"
    mat.node_tree.links.new(tex.outputs["Color"], mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"])

    objs = {}
    for name, parent, joint, lo, hi, color, front in PARTS:
        objs[name] = make_box(name, joint, lo, hi, color, front, mat)
    bpy.context.view_layer.update()
    for name, parent, *_ in PARTS:
        if parent:
            child = objs[name]
            child.parent = objs[parent]
            child.matrix_parent_inverse = objs[parent].matrix_world.inverted()
    bpy.context.view_layer.update()

    export_ftvox_model.export(base + ".ftm")
    bpy.ops.wm.save_as_mainfile(filepath=base + ".blend", compress=True)


if __name__ == "__main__":
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    main(os.path.abspath(args[0] if args else "models/player"))
