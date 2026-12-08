"""Export the mesh objects of a Blender scene to an ft_vox model (.ftm).

Usage, from Blender's Scripting tab: open this file, set OUTPUT below, Run Script.
Headless: blender -b scene.blend --python export_ftvox_model.py -- models/player.ftm

Conventions (the game reads them, see includes/EntityModel.hpp):
- 1 Blender unit = 1 block. The model's origin is between its feet and its front faces -Y.
- Each mesh object is one rigid part. Its origin is its joint (the point it rotates
  around) and its parent object is its parent part.
- One texture per model: the first image texture found in the materials, saved as a
  PNG next to the .ftm (the exporter writes its file name, it does not copy it).

Format (text, one item per line):
    ftm 1
    texture <file name>
    part <name> <parent name or -> <joint x y z> <vertex count>
    <x y z nx ny nz u v>    (vertex count lines, 3 per triangle)
Coordinates are the game's: Y up, front +Z (Blender x, z, -y). Positions are in model
space, in the rest pose. v is flipped (0 = top row of the PNG).
"""

import os
import sys

import bpy

OUTPUT = "//player.ftm"  # used when run from the Scripting tab; // is the .blend folder


def to_game(v):
    return (v[0], v[2], -v[1])


def part_name(obj):
    return obj.name.replace(" ", "_")


def depth(obj):
    d = 0
    while obj.parent is not None:
        obj = obj.parent
        d += 1
    return d


def find_texture(objs):
    for obj in objs:
        for slot in obj.material_slots:
            mat = slot.material
            if mat is None or not mat.use_nodes:
                continue
            for node in mat.node_tree.nodes:
                if node.type == "TEX_IMAGE" and node.image is not None:
                    return os.path.basename(bpy.path.abspath(node.image.filepath) or node.image.name)
    return None


def export(path):
    objs = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    if not objs:
        raise RuntimeError("no mesh object in the scene")
    # Parents before children: the loader resolves a parent by a name it has already read.
    objs.sort(key=lambda o: (depth(o), o.name))
    names = {o.name for o in objs}
    texture = find_texture(objs) or (os.path.splitext(os.path.basename(path))[0] + ".png")

    depsgraph = bpy.context.evaluated_depsgraph_get()
    lines = ["ftm 1", "texture " + texture]
    for obj in objs:
        mesh = obj.evaluated_get(depsgraph).to_mesh()
        mesh.calc_loop_triangles()
        uv = mesh.uv_layers.active
        world = obj.matrix_world
        normal_matrix = world.to_3x3().inverted().transposed()
        verts = []
        for tri in mesh.loop_triangles:
            n = to_game((normal_matrix @ tri.normal).normalized())
            for loop in tri.loops:
                p = to_game(world @ mesh.vertices[mesh.loops[loop].vertex_index].co)
                u, v = uv.data[loop].uv if uv else (0.5, 0.5)
                verts.append("%.5f %.5f %.5f %.4f %.4f %.4f %.5f %.5f" % (*p, *n, u, 1.0 - v))
        obj.evaluated_get(depsgraph).to_mesh_clear()
        parent = part_name(obj.parent) if obj.parent is not None and obj.parent.name in names else "-"
        joint = to_game(world.translation)
        lines.append("part %s %s %.5f %.5f %.5f %d" % (part_name(obj), parent, *joint, len(verts)))
        lines.extend(verts)

    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")
    tex_path = os.path.join(os.path.dirname(path), texture)
    if not os.path.exists(tex_path):
        print("warning: texture %s not found next to %s" % (texture, path))
    print("exported %d parts to %s" % (len(objs), path))


if __name__ == "__main__":
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    export(os.path.abspath(args[0]) if args else bpy.path.abspath(OUTPUT))
