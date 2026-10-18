"""Camera fit test pieces: a piece of front wall with the square guide and the lens hole.

They are printed with the outer face on the bed. Each test piece has as many notches on the edge as its number.
Usage: Blender -b --factory-startup --python case/lens_test.py
"""
import os
import bpy
import bmesh

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'build', 'stl')
WALL, GUIDE_T, GUIDE_H, LEAD = 2.0, 1.2, 5.0, .6
HOLE = 8.0                                  # through-hole: the lens barrel goes into the wall
INNERS = (8.2, 8.6, 9.0)                    # inner side of the guide


def box(c, s):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=s, verts=bm.verts)
    bmesh.ops.translate(bm, vec=c, verts=bm.verts)
    return link(bm)


def cyl(c, r, h, r2=None, seg=48):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=seg, radius1=r, radius2=r if r2 is None else r2, depth=h)
    bmesh.ops.translate(bm, vec=c, verts=bm.verts)
    return link(bm)


def link(bm):
    me = bpy.data.meshes.new('m')
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new('o', me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def boolean(ob, others, op):
    for o in others:
        m = ob.modifiers.new('b', 'BOOLEAN')
        m.operation, m.solver, m.object = op, 'EXACT', o
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.modifier_apply(modifier=m.name)
        bpy.data.objects.remove(o)
    return ob


def test_piece(n, inner):
    side = inner + 2 * GUIDE_T + 4
    top = WALL + GUIDE_H
    p = box((0, 0, WALL / 2), (side, side, WALL))
    boolean(p, [box((0, 0, WALL + GUIDE_H / 2), (inner + 2 * GUIDE_T, inner + 2 * GUIDE_T, GUIDE_H))], 'UNION')
    cuts = [box((0, 0, WALL + GUIDE_H / 2 + .5), (inner, inner, GUIDE_H + 1)),
            cyl((0, 0, WALL / 2), HOLE / 2, WALL + 1),
            # chamfered lead-in so the module doesn't jam on the edge
            cyl((0, 0, top - LEAD / 2 + .01), inner / 2 * 1.414, LEAD + .02, r2=inner / 2 * 1.414 + LEAD, seg=4)]
    cuts[-1].rotation_euler.z = 0.7854
    cuts += [box((-side / 2 + 2 + 2 * i, -side / 2, WALL / 2), (1, 2, WALL + 1)) for i in range(n)]
    boolean(p, cuts, 'DIFFERENCE')
    return p


bpy.ops.wm.read_factory_settings(use_empty=True)
os.makedirs(OUT, exist_ok=True)
for i, inner in enumerate(INNERS, 1):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    ob = test_piece(i, inner)
    ob.select_set(True)
    path = os.path.join(OUT, f'lens-test-{i}.stl')
    bpy.ops.wm.stl_export(filepath=path, export_selected_objects=True)
    print(f'{path}: guide {inner} mm, hole {HOLE} mm')
