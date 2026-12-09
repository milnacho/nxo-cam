"""GIF of the camera spinning, for the README. Starts from the .blend that enclosure.py leaves.

    Blender -b --factory-startup --python case/spin.py [-- --test]

Writes build/render/spin.gif (needs ffmpeg). With --test it only renders four separate angles to build/render/spin-*.png.
"""
import bpy, math, os, shutil, subprocess, sys, tempfile
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'build', 'render')
TEST = '--test' in sys.argv
FRAMES, FPS, SIZE = 72, 24, 600
CENTER = Vector((0, 8, 0))         # center of the body (Y0 in enclosure.py); the model has +y up
VISIBLE = ('Screen glass', 'OV5640 lens', 'OV5640 module', 'Shutter head')
BACKGROUND = (0.12, 0.16, 0.28)    # navy
ACTIVE_C, ACTIVE, SCREEN_Z = Vector((0.5, 21.3)), (40.8, 30.6), -11.95   # active area over the screen glass


def linear(c):
    """The palette colors are sRGB; shaders expect them linear."""
    return tuple(v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4 for v in c[:3]) + tuple(c[3:])


def material(name, color, rough=.5, metal=0.0):
    m = bpy.data.materials.new(name)
    p = m.node_tree.nodes['Principled BSDF']
    p.inputs['Base Color'].default_value = linear(color)
    p.inputs['Roughness'].default_value = rough
    p.inputs['Metallic'].default_value = metal
    return m


def screen():
    """Plane with the UI boot screen, facing the screen side (-z)."""
    bpy.ops.mesh.primitive_plane_add()
    ob = bpy.context.object
    ob.data.transform(Matrix.Translation((ACTIVE_C.x, ACTIVE_C.y, SCREEN_Z)) @ Matrix.Diagonal((ACTIVE[0] / 2, ACTIVE[1] / 2, 1, 1))
                      @ Matrix.Rotation(math.pi, 4, 'Y'))
    m = bpy.data.materials.new('UI')
    nt = m.node_tree
    nt.nodes.remove(nt.nodes['Principled BSDF'])
    tex = nt.nodes.new('ShaderNodeTexImage')
    tex.image, tex.interpolation = bpy.data.images.load(os.path.join(HERE, 'boot-screen.png')), 'Closest'
    em = nt.nodes.new('ShaderNodeEmission')
    em.inputs['Strength'].default_value = 1.6
    nt.links.new(tex.outputs['Color'], em.inputs['Color'])
    nt.links.new(em.outputs['Emission'], nt.nodes['Material Output'].inputs['Surface'])
    ob.data.materials.append(m)
    return ob


def area(name, loc, size, energy, color=(1, 1, 1)):
    l = bpy.data.lights.new(name, 'AREA')
    l.size, l.energy, l.color = size, energy, color
    ob = bpy.data.objects.new(name, l)
    bpy.context.scene.collection.objects.link(ob)
    ob.matrix_world = look_at(CENTER + Vector(loc), CENTER)
    return ob


def look_at(loc, target, up=Vector((0, 1, 0))):
    f = (target - loc).normalized()
    r = f.cross(up).normalized()
    u = r.cross(f)
    m = Matrix((r, u, -f)).transposed().to_4x4()
    m.translation = loc
    return m


bpy.ops.wm.open_mainfile(filepath=os.path.join(HERE, 'build', 'enclosure.blend'))
sc = bpy.context.scene
pivot = bpy.data.objects.new('spin', None)
sc.collection.objects.link(pivot)
pivot.location = CENTER

for ob in list(sc.objects):
    if ob.type != 'MESH':
        if ob.type in ('CAMERA', 'LIGHT') and ob is not sc.camera:
            bpy.data.objects.remove(ob)
        continue
    ob.location = (0, 0, 0)
    ob.hide_render = ob.get('role') == 'comp' and ob.name not in VISIBLE
    ob.data.materials.clear()
    if ob.name == 'Shutter head':
        ob.data.materials.append(material(ob.name, (.8, .8, .82, 1), rough=.25, metal=1))
    elif ob.name in VISIBLE:
        ob.data.materials.append(material(ob.name, (.01, .01, .012, 1), rough=.08))
    else:
        ob.data.materials.append(material(ob.name, ob.color, rough=.55))
ui = screen()
for ob in sc.objects:
    if ob.type == 'MESH':
        ob.parent = pivot
        ob.matrix_parent_inverse = pivot.matrix_world.inverted()

cam = sc.camera
cam.data.lens = 100
cam.matrix_world = look_at(CENTER + Vector((0, 70, -380)), CENTER + Vector((0, -2, 0)))
area('key', (-160, 180, -160), 160, 9e5)
area('fill', (220, 40, -120), 220, 3e5, (.9, .95, 1))
area('rim', (60, 120, 260), 120, 6e5, (1, .85, .7))

sc.render.engine = 'BLENDER_EEVEE'
sc.eevee.taa_render_samples = 64
sc.render.resolution_x = sc.render.resolution_y = SIZE
sc.render.film_transparent = False
sc.world = bpy.data.worlds.new('background')
sc.world.color = linear(BACKGROUND)
sc.world.use_nodes = True
sc.world.node_tree.nodes['Background'].inputs['Color'].default_value = (*linear(BACKGROUND), 1)
sc.world.node_tree.nodes['Background'].inputs['Strength'].default_value = 1
sc.view_settings.view_transform = 'Standard'

angles = (0, 60, 150, 220) if TEST else [i / FRAMES * 360 for i in range(FRAMES)]
tmp = tempfile.mkdtemp()
for i, a in enumerate(angles):
    pivot.rotation_euler = (0, math.radians(a), 0)
    sc.render.filepath = os.path.join(OUT, f'spin-{int(a)}.png') if TEST else os.path.join(tmp, f'{i:03d}.png')
    bpy.ops.render.render(write_still=True)

if not TEST:
    gif = os.path.join(OUT, 'spin.gif')
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-framerate', str(FPS), '-i', os.path.join(tmp, '%03d.png'),
                    '-vf', 'split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a',
                    '-loop', '0', gif], check=True)
    print(f'{gif}: {os.path.getsize(gif) / 1e6:.1f} MB')
shutil.rmtree(tmp)
