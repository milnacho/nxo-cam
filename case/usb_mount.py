"""Mount under the ESP32 USB-Cs: it is glued to the inner face of the front shell, between the two stops
on the USB side, and braces the board so the pressure from the cables doesn't tilt it (and the lens with it).

With the WROOM shield against its stops, the top face of the USB-Cs sits 7.0 mm from the wall
(7.1 + shield height - USB-C height, above the PCB). Three heights are printed with the gluing face
on the bed; each one has as many notches on the back face as its number.
Usage: Blender -b --factory-startup --python case/usb_mount.py
"""
import os
import bpy
import bmesh

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'build', 'stl')
WIDTH = 26.4 - 2 * .15     # between the inner faces of the stops on the USB side
DEPTH = 7.0                # from the PCB edge inward: covers both USB-Cs
CHAMFER = 1.2              # on the edge corner: clears the plug shell when plugging in with the enclosure open
HEIGHTS = (6.6, 7.0, 7.4)


def box(c, s):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=s, verts=bm.verts)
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


def mount(n, h):
    """z = 0 is the face that gets glued; -y is the PCB edge side."""
    s = box((0, 0, h / 2), (WIDTH, DEPTH, h))
    bevel = box((0, -DEPTH / 2, h), (WIDTH + 1, CHAMFER * 1.414, CHAMFER * 1.414))
    bevel.rotation_euler.x = 0.7854
    cuts = [bevel] + [box((-WIDTH / 2 + 3 + 2 * i, DEPTH / 2, h / 2), (1, 1.2, h + 1)) for i in range(n)]
    return boolean(s, cuts, 'DIFFERENCE')


bpy.ops.wm.read_factory_settings(use_empty=True)
os.makedirs(OUT, exist_ok=True)
for i, h in enumerate(HEIGHTS, 1):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    ob = mount(i, h)
    ob.select_set(True)
    path = os.path.join(OUT, f'usb-mount-{i}.stl')
    bpy.ops.wm.stl_export(filepath=path, export_selected_objects=True)
    print(f'{path}: height {h} mm')
