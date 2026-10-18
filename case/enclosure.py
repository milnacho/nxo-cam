"""NXO cam ENCLOSURE, parametric, for Blender (headless).

    Blender -b --factory-startup --python case/enclosure.py -- [--render]

Generates build/enclosure.blend, one STL per part (already oriented for printing on the A1)
and a checks report (closed meshes, clashes between parts and components).

Axes in mm: +z = camera side (lens), -z = screen side, +y = up. Seen by the
user from the screen, their right is -x and their left is +x.
"""
import bpy, bmesh, json, math, os, sys
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'build')
RENDER = '--render' in sys.argv
MODEL_NAME, NAME_SIZE = 'NGC-02', 5.5
NAME_AT = tuple(float(v) for v in next((a.split('=', 1)[1] for a in sys.argv if a.startswith('--name=')), '0,-35,0').split(','))  # x, y, rotation of the model code on the back
ACCENT = next((a.split('=', 1)[1] for a in sys.argv if a.startswith('--accent=')), 'tape')  # tape | deck | band | diagonal

# ---------- parameters ----------

OW, OH, OD = 68.0, 98.0, 28.0     # outside
Y0 = (114.0 - OH) / 2              # the body shrinks from the bottom; the top edge stays at y = 57
OC = 18.5                          # cut corners (top-right and bottom-left as seen by the user)
EDGE = 1.0                         # edge chamfer
WALL = 2.0
SPLIT = -3.0                       # plane between the front and back shells
BAND = 3.0 if ACCENT == 'band' else 0.0   # color stripe between the two halves
FRONT_Z, BACK_Z = SPLIT + BAND / 2, SPLIT - BAND / 2
FIT = 0.15                         # clearance per side between printed parts
TOL = 0.4                          # clearance per side against hand-measured components
Z_OUT, Z_IN = OD / 2, OD / 2 - WALL

BOSSES = [(28, 51), (-8, 50), (20, -28), (-27, -34)]   # M2×16 screws from the screen side

# ESP32-S3 WROOM CAM: 45×28 PCB with the antenna (7 mm) at the top and the USB-Cs at the bottom.
ESP = Vector((6, 20.25))           # PCB center: top corner clear of the boss (-8, 50)
ESP_Z = -0.3                       # bottom face of the PCB
ESP_L, ESP_ANT = 51.5, 6.5             # PCB length and how far the WROOM antenna sticks out
ESP_TIP = ESP.y + ESP_L / 2 + ESP_ANT
ESP_USB_DX = (-5.5, 6.0)           # USB-C centers relative to the PCB center
LENS = Vector((ESP.x, ESP_TIP - 18))
CAM_SIDE, CAM_FIT = 8.5, .25    # square camera module and clearance per side in its guide (printed test piece)
CAM_HOLE = 8.0                     # through-hole: the lens barrel goes into the wall
LENS_TIP, LENS_HALF_FOV = ESP_Z + 1.6 + 3.1 + 6, math.radians(38)
# Screen 020-06IPS: 58×37 PCB, 48×35 glass, 6 mm from the back of the PCB to the glass.
SCREEN = Vector((-1.1, 21))
SCREEN_GLASS_Z = -Z_IN + .1
ACTIVE = (40.8, 30.6)
SCREEN_PINS = 1                    # 1: pins on the shutter side (-x); -1: rotated 180°
ACTIVE_C = SCREEN + SCREEN_PINS * Vector((1.6, 0.3))  # with SCREEN_PINS = 1, measured from a photo on the printed back shell
FRAME, FRAME_C = (52, 42), 6       # orange window bezel: outer size and cut corners like the body
SCREEN_HOLES = [(SCREEN.x + x, SCREEN.y + y) for x in (-26.5, 26.5) for y in (-15.6, 15.6)]  # lengthwise, adjusted in the test print
DOWEL = 1.75 / 2 + .1              # 1.75 mm filament dowels to locate the lens ring
RING_DOWELS = [LENS + Vector((s * 10.5, s * 10.5)) for s in (-1, 1)]
ENC = Vector((28.5, 27, 1))        # EC11 body center, shaft toward +x
SW_BODY, SW_LEVER, SW_THROW = Vector((4, 9, 4)), Vector((5, 1, 1)), 1.5  # SS12D00: body, lever and travel
SWITCH_SLOT = SW_LEVER.z + 2 * TOL + .4   # height of the lever slot
SW_PINS = 5                        # pins behind the body, toward -x
SWITCH = Vector((30, 7, FRONT_Z + SWITCH_SLOT / 2))  # SS12D00, 5 mm lever toward +x; the slot starts at the seam
USB = Vector((28.3, -8, -4.6))    # TP4056 USB-C receptacle
TP_X0, TP_BOT = USB.x - 10.3 - 14, USB.z - 2.4 - .8   # inner edge and bottom face of the TP4056 PCB
TP_PEG = Vector((TP_X0 - TOL - 1.5, USB.y))  # 3×3 block that locks the TP4056 from behind
BATTERY = Vector((-20.5, 1, 7))   # 902030 plus the protection board
SHUTTER_HOLE = 5.2                 # M10 vandal-resistant button
SHUTTER_NUT = 14, 3, 9.4           # printed nut: across flats, thickness and hole that the button thread cuts when screwed in

PALETTE = {  # JADE · CHARCOAL · TANGERINE
    'body': (0.93, 0.94, 0.92), 'back': (0.93, 0.94, 0.92), 'dark': (0.17, 0.17, 0.18),
    'accent': (0.95, 0.55, 0.16), 'btn': (0.95, 0.55, 0.16), 'knob': (0.17, 0.17, 0.18),
    'navy': (0.12, 0.16, 0.28), 'lime': (0.95, 0.87, 0.21),
    'comp': (0.45, 0.62, 0.48),
}

VISIBLE = ('Screen glass', 'OV5640 lens', 'OV5640 module', 'Shutter head')  # visible through the windows

# ---------- base geometry ----------

def body_poly(w, h, c):
    x, y = w / 2, h / 2
    return [(-x, y - c), (-x, -y), (x - c, -y), (x, -y + c), (x, y), (-x + c, y)]

def offset_poly(poly, d):
    """Offsets a convex counter-clockwise polygon inward."""
    lines = []
    for (x0, y0), (x1, y1) in zip(poly, poly[1:] + poly[:1]):
        dx, dy = x1 - x0, y1 - y0
        n = math.hypot(dx, dy)
        nx, ny = -dy / n, dx / n
        lines.append(((x0 + nx * d, y0 + ny * d), (dx, dy)))
    out = []
    for (p, u), (q, v) in zip(lines[-1:] + lines[:-1], lines):
        t = ((q[0] - p[0]) * v[1] - (q[1] - p[1]) * v[0]) / (u[0] * v[1] - u[1] * v[0])
        out.append((p[0] + u[0] * t, p[1] + u[1] * t))
    return out

def translate_poly(poly, d):
    return [(x + d[0], y + d[1]) for x, y in poly]

OUTER = translate_poly(body_poly(OW, OH, OC), (0, Y0))
CAVITY = offset_poly(OUTER, WALL)

# Cut corner at the top right (as seen by the user): midpoint and outward normal.
CH_MID = Vector(((OUTER[0][0] + OUTER[5][0]) / 2, (OUTER[0][1] + OUTER[5][1]) / 2, 2))  # z: clears the back of the screen
CH_N = Vector((-1, 1, 0)).normalized()
CH_T = Vector((1, 1, 0)).normalized()

COLL = None

def link(name, bm, role=None):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    COLL.objects.link(ob)
    if role:
        ob['role'] = role
        ob.color = (*PALETTE[role], 1)
    return ob

def prism(name, poly, z0, z1, bevel=0.0, role=None):
    bm = bmesh.new()
    bot = [bm.verts.new((x, y, z0)) for x, y in poly]
    top = [bm.verts.new((x, y, z1)) for x, y in poly]
    bm.faces.new(list(reversed(bot)))
    bm.faces.new(top)
    for i in range(len(poly)):
        j = (i + 1) % len(poly)
        bm.faces.new((bot[i], bot[j], top[j], top[i]))
    if bevel:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, segments=1, affect='EDGES', profile=0.5)
    return link(name, bm, role)

def side_prism(name, poly, y0, y1):
    """Profile in the xz plane extruded along y."""
    bm = bmesh.new()
    a = [bm.verts.new((x, y0, z)) for x, z in poly]
    b = [bm.verts.new((x, y1, z)) for x, z in poly]
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(len(poly)):
        j = (i + 1) % len(poly)
        bm.faces.new((a[i], b[i], b[j], a[j]))
    return link(name, bm)

def box(name, center, size, rot=Matrix(), role=None):
    bm = bmesh.new()
    m = Matrix.Translation(center) @ rot.to_4x4() @ Matrix.Diagonal((*size, 1))
    bmesh.ops.create_cube(bm, size=1, matrix=m)
    return link(name, bm, role)

def axis_rot(axis):
    return Vector((0, 0, 1)).rotation_difference(Vector(axis).normalized()).to_matrix()

def cyl(name, center, r, h, axis=(0, 0, 1), r2=None, seg=48, role=None):
    bm = bmesh.new()
    m = Matrix.Translation(center) @ axis_rot(axis).to_4x4()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=seg, radius1=r, radius2=r if r2 is None else r2, depth=h, matrix=m)
    return link(name, bm, role)

def chamfer_rect(w, h, c):
    """Rectangle with the same two cut corners as the body."""
    return body_poly(w, h, c)

def evaluated(ob):
    dg = bpy.context.evaluated_depsgraph_get()
    return bpy.data.meshes.new_from_object(ob.evaluated_get(dg))

def apply_bool(ob, operands, op='DIFFERENCE'):
    """Applies an EXACT boolean against one or more objects and deletes the operands."""
    operands = operands if isinstance(operands, list) else [operands]
    tmp = bpy.data.collections.new('ops')
    bpy.context.scene.collection.children.link(tmp)
    for o in operands:
        for c in list(o.users_collection):
            c.objects.unlink(o)
        tmp.objects.link(o)
    mod = ob.modifiers.new('bool', 'BOOLEAN')
    mod.operation, mod.solver = op, 'EXACT'
    if len(operands) == 1:
        mod.object = operands[0]
    else:
        mod.operand_type, mod.collection = 'COLLECTION', tmp
    me = evaluated(ob)
    ob.modifiers.remove(mod)
    old, ob.data = ob.data, me
    bpy.data.meshes.remove(old)
    for o in operands:
        bpy.data.objects.remove(o)
    bpy.data.collections.remove(tmp)
    return ob

def union(ob, operands):
    return apply_bool(ob, operands, 'UNION')

def bbox(ob):
    vs = [ob.matrix_world @ v.co for v in ob.data.vertices]
    return Vector([min(v[i] for v in vs) for i in range(3)]), Vector([max(v[i] for v in vs) for i in range(3)])

def volume(me):
    bm = bmesh.new()
    bm.from_mesh(me)
    v = bm.calc_volume(signed=False)
    bad = sum(1 for e in bm.edges if not e.is_manifold)
    bm.free()
    return v, bad

# ---------- components (blocks with datasheet dimensions, to be confirmed with calipers) ----------

def components():
    top = ESP_Z + 1.6
    glass_back = SCREEN_GLASS_Z + 4.4
    c = [
        box('ESP32-S3 board', (ESP.x, ESP.y, ESP_Z + .8), (28, ESP_L, 1.6)),
        box('ESP32-S3 solder and wires', (ESP.x, ESP.y, ESP_Z - 1.4), (26, ESP_L, 2.8)),
        box('WROOM with antenna', (ESP.x, ESP_TIP - 12.75, top + 1.55), (18, 25.5, 3.1)),
        box('OV5640 module', (LENS.x, LENS.y, top + 3.1 + 2), (CAM_SIDE, CAM_SIDE, 4)),
        cyl('OV5640 lens', (LENS.x, LENS.y, LENS_TIP - 1), 3, 2, seg=16),
        box('FPC connector', (ESP.x, ESP_TIP - 34, top + 1), (20, 5, 2)),
        *[box(f'ESP32 USB-C {i + 1}', (ESP.x + dx, ESP.y - ESP_L / 2 + 3.7, top + 1.6), (9, 7.4, 3.2)) for i, dx in enumerate(ESP_USB_DX)],
        # USB-C cable plugged in with the enclosure open: 13×7 plug shell and 20 mm straight before bending
        *[box(f'USB-C plug {i + 1}', (ESP.x + dx, ESP.y - ESP_L / 2 - 10, top + 1.6), (13, 20, 7)) for i, dx in enumerate(ESP_USB_DX)],
        box('Screen glass', (SCREEN.x, SCREEN.y, SCREEN_GLASS_Z + 2.2), (48, 35, 4.4)),
        apply_bool(box('Screen PCB', (SCREEN.x, SCREEN.y, glass_back + .8), (58, 37, 1.6)),
                   [cyl(f'hole {i}', (x, y, glass_back + .8), 1.5, 3) for i, (x, y) in enumerate(SCREEN_HOLES)]),
        box('Screen back', (SCREEN.x + SCREEN_PINS * 2, SCREEN.y, glass_back + 1.6 + 1.25), (44, 33, 2.5)),
        box('Screen wires', (SCREEN.x - SCREEN_PINS * 26.5, SCREEN.y, glass_back + 1.6 + 2), (4, 22, 4)),
        box('LiPo 902030', BATTERY, (20, 36, 9)),
        box('TP4056 board', (USB.x - 10.3, USB.y, USB.z - 2.4), (28, 17.5, 1.6)),
        box('TP4056 USB-C', USB, (7.4, 9, 3.3)),
        box('EC11 body', ENC, (7, 12, 12)),
        cyl('EC11 bushing M7', (ENC.x + 3.5 + 2.5, ENC.y, ENC.z), 3.5, 5, axis=(1, 0, 0)),
        d_shaft(),
        cyl('EC11 nut', (OW / 2 + 1, ENC.y, ENC.z), 5.8, 2, axis=(1, 0, 0), seg=6),
        cyl('Shutter head', CH_MID + CH_N * (1.2 + 1), 6.25, 2, axis=CH_N),
        cyl('Shutter body', CH_MID - CH_N * 9, 5, 18, axis=CH_N),
        cyl('Shutter hex nut', CH_MID - CH_N * 3.5, 8.1, 3, axis=CH_N, seg=6),
        box('Shutter terminals', CH_MID - CH_N * 20, (7, 7, 4), axis_rot(CH_N)),
        box('Switch body', SWITCH, SW_BODY),
        box('Switch pins', SWITCH - Vector((SW_BODY.x / 2 + SW_PINS / 2, 0, 0)), (SW_PINS, 5, 2)),
        box('Switch lever', SWITCH + Vector((SW_BODY.x / 2 + SW_LEVER.x / 2, SW_THROW, 0)), SW_LEVER),
    ]
    for o in c:
        o['role'] = 'comp'
        o.color = (*PALETTE['comp'], 1) if o.name not in VISIBLE else (0.05, 0.06, 0.08, 1)
    return c

def d_shaft():
    """6 mm shaft with a flat at 4.5 mm, trimmed to 5.5 mm outside the bushing."""
    s = cyl('EC11 shaft', (39.75, ENC.y, ENC.z), 3, 5.5, axis=(1, 0, 0), seg=32)
    return apply_bool(s, box('shaft flat', (39.75, ENC.y, ENC.z - 3 + 4.5 + 1.5), (8, 8, 3)))

# ---------- printable parts ----------

def shell():
    outer = prism('Shell', OUTER, -Z_OUT, Z_OUT, bevel=EDGE)
    apply_bool(outer, prism('cavity', CAVITY, -Z_IN, Z_IN))

    lens_r = lambda z: 1.5 + math.tan(LENS_HALF_FOV) * (z - LENS_TIP)
    cuts = [
        # lens: clear cone for the field of view and pocket for the ring
        cyl('lens opening', (LENS.x, LENS.y, 13), lens_r(11) + TOL, 4, r2=lens_r(15) + TOL),  # snug cone: covers the square camera guide
        cyl('lens through-hole', (LENS.x, LENS.y, Z_IN + WALL / 2), CAM_HOLE / 2, WALL + 2, seg=40),
        # accent line and logo
        # screen: window for the active area and pocket for the bezel
        box('window', (ACTIVE_C.x, ACTIVE_C.y, -Z_IN - 1), (ACTIVE[0] + 1, ACTIVE[1] + 1, 4)),  # no bezel: 0.5 mm border per side
        # left side: encoder bushing, charging USB-C, switch
        cyl('bushing', (OW / 2 - 1, ENC.y, ENC.z), 3.5 + TOL, 5, axis=(1, 0, 0)),
        box('usb', (OW / 2 - 1, USB.y, USB.z), (5, 9 + 2 * TOL + .8, 3.3 + 2 * TOL + .8)),
        box('usb recess', (OW / 2, USB.y, USB.z), (1.6, 12.5, 7)),
        # cut corner: metal shutter button
        cyl('shutter hole', CH_MID - CH_N * 1, SHUTTER_HOLE, 8, axis=CH_N),
    ] + ([nxo_text()] if ACCENT not in ('deck', 'tape') else []) + ([diagonal_strip('diagonal pocket', FIT, Z_OUT - .8, Z_OUT + 1)] if ACCENT == 'diagonal' else []) + [cyl(f'dowel {i}', (p.x, p.y, Z_OUT - .6), DOWEL, 1.2 + .01, seg=16) for i, p in enumerate(RING_DOWELS)]
    apply_bool(outer, cuts)
    for c in DECOR_CUTS:  # one at a time: together with the rest, the EXACT boolean sometimes drops cuts
        apply_bool(outer, c)

    front = outer.copy()
    front.data = outer.data.copy()
    COLL.objects.link(front)
    front.name, outer.name = 'Front shell', 'Back shell'
    band = None
    if BAND:
        band = outer.copy()
        band.data = outer.data.copy()
        COLL.objects.link(band)
        band.name = 'Band'
        apply_bool(band, box('stripe', (0, 0, SPLIT), (200, 200, BAND)), 'INTERSECT')
        band['role'] = 'accent'
        band.color = (*PALETTE['accent'], 1)
    apply_bool(front, box('half', (0, 0, 50 + FRONT_Z), (200, 200, 100)), 'INTERSECT')
    apply_bool(outer, box('half', (0, 0, -50 + BACK_Z), (200, 200, 100)), 'INTERSECT')
    back = outer

    # Screw bosses: self-tapping thread in the front shell, through-hole and countersink in the back.
    union(front, [cyl(f'boss f{i}', (x, y, (FRONT_Z + Z_IN + .5) / 2), 3.2, Z_IN + .5 - FRONT_Z) for i, (x, y) in enumerate(BOSSES)])
    union(back, [cyl(f'boss b{i}', (x, y, (BACK_Z - Z_IN - .5) / 2), 3.2, Z_IN + .5 + BACK_Z) for i, (x, y) in enumerate(BOSSES)])
    apply_bool(front, [cyl(f'pilot {i}', (x, y, FRONT_Z + 4.9), 0.85, 10) for i, (x, y) in enumerate(BOSSES)])
    apply_bool(back, [cyl(f'through {i}', (x, y, -8), 1.15, 14) for i, (x, y) in enumerate(BOSSES)]
               + [cyl(f'head {i}', (x, y, -Z_OUT), 2.2, 4.4) for i, (x, y) in enumerate(BOSSES)])

    # Lip of the front shell that goes into the back shell, cut away where there are components or bosses.
    lip = prism('lip', offset_poly(OUTER, WALL + FIT), BACK_Z - 2, FRONT_Z + .5)
    apply_bool(lip, prism('lip inner', offset_poly(OUTER, WALL + FIT + 1.2), BACK_Z - 3, FRONT_Z + 1))
    # The lip sits FIT inside the wall: a ledge in 0.4 mm steps joins it, and printed upside down it needs no supports.
    for i, inset in enumerate((WALL + FIT + 1.2, WALL + FIT + .8, WALL + FIT + .4, WALL + FIT)):
        step = prism(f'ledge {i}', offset_poly(OUTER, WALL - .3), FRONT_Z + .5 * i, FRONT_Z + .5 * (i + 1))
        apply_bool(step, prism(f'ledge inner {i}', offset_poly(OUTER, inset), FRONT_Z - 1, FRONT_Z + 3))
        union(lip, step)
    clear =[cyl(f'boss clearance {i}', (x, y, (BACK_Z - 2.5 + FRONT_Z) / 2), 3.2 + .3, FRONT_Z - BACK_Z + 2.5) for i, (x, y) in enumerate(BOSSES)]
    for o in COMPONENTS:
        lo, hi = bbox(o)
        clear.append(box(f'clearance {o.name}', (lo + hi) / 2, hi - lo + Vector((1.2, 1.2, 1.2))))
    # passage for the ESP32 when inserting it straight in from the screen side: the antenna can't cross the lip
    y_lo, y_hi = ESP.y - ESP_L / 2 - TOL, ESP_TIP + 1.2  # on the antenna side, up to the wall
    # the switch goes straight in from the seam: the lip can't cross under it
    clear.append(box('switch passage', (SWITCH.x + .5, SWITCH.y, (BACK_Z - 3 + SWITCH.z) / 2),
                     (SW_BODY.x + 2 * TOL + 1, SW_BODY.y + 2 * TOL, SWITCH.z - BACK_Z + 3)))
    clear.append(box('ESP32 passage', (ESP.x, (y_lo + y_hi) / 2, (BACK_Z - 3 + ESP_Z) / 2), (28 + 2 * TOL, y_hi - y_lo, ESP_Z - BACK_Z + 3)))
    apply_bool(lip, clear)
    union(front, lip)
    # Encoder bushing and switch lever in a U open toward the seam: they go straight in from the screen side.
    apply_bool(front, [box('U bushing', (OW / 2 - 1, ENC.y, (ENC.z + FRONT_Z - 1) / 2), (5, 2 * (3.5 + TOL), ENC.z - FRONT_Z + 1)),
                       box('switch slot', (OW / 2 - 1, SWITCH.y, (FRONT_Z - 1 + SWITCH.z + SWITCH_SLOT / 2) / 2), (5, SW_LEVER.y + 2 * SW_THROW + .6 + 2 * TOL, SWITCH_SLOT + 1)),
                       box('usb ledge', (OW / 2 - 1, USB.y, USB.z), (5, 9 + 2 * TOL + .8, 3.3 + 2 * TOL + .8))])

    # Screen: standoffs up to the PCB and pins that go into its 3 mm holes.
    pcb = SCREEN_GLASS_Z + 4.4
    union(back, [cyl(f'standoff {i}', (x, y, (-Z_IN - .5 + pcb) / 2), 2.0, pcb + Z_IN + .5) for i, (x, y) in enumerate(SCREEN_HOLES)]
                + [cyl(f'pin {i}', (x, y, pcb + 1.5), 1.0, 3) for i, (x, y) in enumerate(SCREEN_HOLES)])

    supports(front, back)

    for o, r in ((front, 'body'), (back, 'back')):
        o['role'] = r
        o.color = (*PALETTE[r], 1)
    return front, back, band

def walls(name, specs, rot=Matrix()):
    """Blocks (center, size) to union in one go."""
    return [box(f'{name} {i}', c, sz, rot) for i, (c, sz) in enumerate(specs)]

def span(a, b):
    """Center and length between two coordinates."""
    return (a + b) / 2, abs(b - a)

def supports(front, back):
    """Internal supports. Everything leaves TOL clearance against the hand-measured components."""
    top_in = Z_IN + .5
    x0, x1 = ESP.x - 14, ESP.x + 14
    y0, y1 = ESP.y - ESP_L / 2, ESP.y + ESP_L / 2
    pcb_bot = ESP_Z
    shield = ESP_Z + 1.6 + 3.1

    # ESP32: cantilever clips with a 0.5 mm catch under the PCB edge. The board goes in from the
    # screen side: the ramp opens the clip and the flat top face holds it. Gussets at the root.
    hook_top, ramp, reach = pcb_bot - TOL, 1.2, TOL + .5
    zc, zl = span(hook_top - ramp - .3, top_in)
    f = []
    for side, x in ((-1, x0), (1, x1)):
        face = x + side * TOL
        for yc in ((12, 44) if side < 0 else (0, 40)):  # on the +x side, clear of the encoder and the switch wires
            f.append(box(f'clip {side} {yc}', (face + side * .6, yc, zc), (1.2, 8, zl)))
            f.append(side_prism(f'catch {side} {yc}', [(face + side * .1, hook_top), (face - side * reach, hook_top),
                                                    (face + side * .1, hook_top - ramp)], yc - 4, yc + 4))
            for root, s in ((face, -side), (face + side * 1.2, side)):
                f.append(side_prism(f'gusset {side} {yc} {s}', [(root - s * .1, Z_IN + .1), (root + s * .8, Z_IN + .1),
                                                                  (root - s * .1, Z_IN - .8)], yc - 4, yc + 4))
    # stops against the WROOM shield, on the sides of the camera
    zc, zl = span(shield + .2, top_in)
    f += walls('shield stop', [((ESP.x + dx, ESP_TIP - 16.5, zc), (1.2, 16, zl)) for dx in (-7.4, 7.4)])
    # Stops at the four corners: plugging and unplugging the USB-Cs pushes against these, not against the clips.
    # On the USB side they only cover 0.8 mm of the edge so the plug shell can pass.
    zc, zl = span(pcb_bot - .5, top_in)
    f += walls('usb stop', [((x + s * .1, y0 - TOL - .6, zc), (1.4, 1.2, zl)) for x, s in ((x0, 1), (x1, -1))])
    f += walls('antenna stop', [((x, y1 + TOL + .6, zc), (2.5, 1.2, zl)) for x in (x0 + 1.25, x1 - 1.25)])

    # Camera: tube that centers it in the window (the flex gives it play to settle).
    cam_base = shield + .6
    zc, zl = span(cam_base, top_in)
    inner = CAM_SIDE / 2 + CAM_FIT
    f += walls('camera guide', [((LENS.x + s * (inner + .6), LENS.y, zc), (1.2, 2 * inner + 2.4, zl)) for s in (-1, 1)]
               + [((LENS.x, LENS.y + s * (inner + .6), zc), (2 * inner, 1.2, zl)) for s in (-1, 1)])

    # Battery: four L-shaped corners with 0.75 mm clearance; double-sided foam tape recommended.
    bx0, bx1, by0, by1 = BATTERY.x - 10 - .75, BATTERY.x + 10 + .75, BATTERY.y - 18 - .75, BATTERY.y + 18 + .75
    zc, zl = span(Z_IN - 6, top_in)
    for i, (cx, cy, sx, sy) in enumerate(((bx0, by0, -1, -1), (bx1, by0, 1, -1), (bx0, by1, -1, 1), (bx1, by1, 1, 1))):
        f.append(box(f'battery corner {i}a', (cx + sx * .6, cy - sy * 2.4, zc), (1.2, 6, zl)))
        f.append(box(f'battery corner {i}b', (cx - sx * 2.4, cy + sy * .6, zc), (6, 1.2, zl)))

    # Switch: stops at the ends and behind the body, clear of the pins.
    sw_y0, sw_y1, sw_x = SWITCH.y - SW_BODY.y / 2 - TOL, SWITCH.y + SW_BODY.y / 2 + TOL, SWITCH.x - SW_BODY.x / 2 - TOL
    zc, zl = span(max(SWITCH.z - SW_BODY.z / 2 - .5, FRONT_Z), top_in)
    f += walls('switch', [((sw_x + 2.4, sw_y0 - .6, zc), (6, 1.2, zl)), ((sw_x + 2.4, sw_y1 + .6, zc), (6, 1.2, zl)),
                               ((sw_x - .6, sw_y0 + 1, zc), (1.2, 2, zl)), ((sw_x - .6, sw_y1 - 1, zc), (1.2, 2, zl))])
    union(front, f)
    # chamfered lead-in on the guide so the module doesn't jam on the edge
    lead, d = .6, inner * math.sqrt(2)
    chamfer = cyl('guide lead-in', (LENS.x, LENS.y, cam_base + lead / 2 - .01), d + lead * math.sqrt(2), lead + .02, r2=d, seg=4)
    chamfer.data.transform(Matrix.Translation((LENS.x, LENS.y, 0)) @ Matrix.Rotation(math.pi / 4, 4, 'Z') @ Matrix.Translation((-LENS.x, -LENS.y, 0)))
    apply_bool(front, chamfer)

    # TP4056 (in the back shell): ledges under the long edges, walls with a catch and the block's socket at the bottom.
    tp_x0, tp_x1 = TP_X0, OW / 2 - WALL
    tp_y0, tp_y1 = USB.y - 8.75 - TOL, USB.y + 8.75 + TOL
    tp_bot = TP_BOT
    tp_top = tp_bot + 1.6
    xc, xl = span(tp_x0 + 2, tp_x1 - 9)
    b = []
    zc, zl = span(-top_in, tp_bot - .1)
    b += walls('tp ledge', [((xc, y + s * .9, zc), (xl, 1.8, zl)) for s, y in ((1, tp_y0), (-1, tp_y1))])
    zc, zl = span(-top_in, tp_top + .7)
    b += walls('tp wall', [((xc, y - s * .6, zc), (xl, 1.2, zl)) for s, y in ((1, tp_y0), (-1, tp_y1))])
    b += walls('tp catch', [((xc, y + s * (TOL / 2 + .25 - TOL), tp_top + .2 + .25), (xl, TOL + .5, .5)) for s, y in ((1, tp_y0 + TOL), (-1, tp_y1 - TOL))])
    # the socket doesn't go past the bottom face of the PCB so the board can slide in over it; the block goes in afterwards
    zc, zl = span(-top_in, tp_bot - .1)
    b.append(box('block socket', (TP_PEG.x, TP_PEG.y, zc), (3 + 2 * FIT + 2.4, 3 + 2 * FIT + 2.4, zl)))
    union(back, b)
    zc, zl = span(-Z_IN + .2, tp_bot + 1)
    apply_bool(back, box('block pocket', (TP_PEG.x, TP_PEG.y, zc), (3 + 2 * FIT, 3 + 2 * FIT, zl)))

def text_mesh(body, size, loc, depth=0.6, face=1):
    """Text to engrave; face=-1 mirrors it so it reads from the screen side."""
    cu = bpy.data.curves.new(body, 'FONT')
    cu.body, cu.size, cu.extrude, cu.align_x, cu.align_y = body, size, depth, 'CENTER', 'CENTER'
    ob = bpy.data.objects.new(body, cu)
    COLL.objects.link(ob)
    me = evaluated(ob)
    bpy.data.objects.remove(ob)
    bpy.data.curves.remove(cu)
    me.transform(Matrix.Translation(loc) @ Matrix.Diagonal((face, 1, 1, 1)))
    if face < 0:  # the mirror flips the faces; recalculating normals breaks letters with holes
        bm = bmesh.new()
        bm.from_mesh(me)
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
        bm.to_mesh(me)
        bm.free()
    ob = bpy.data.objects.new(body, me)
    COLL.objects.link(ob)
    return ob

def model_name():
    """Model code to engrave on the back. The font's hyphen is thinner than the nozzle: it goes as a separate bar."""
    left, right = MODEL_NAME.split('-')
    k = NAME_SIZE / 5
    dash, gap = Vector((1.6, .8)), .43 * k
    l, r = text_mesh(left, NAME_SIZE, (0, 0, 0), face=-1), text_mesh(right, NAME_SIZE, (0, 0, 0), face=-1)
    width = lambda o: max(v.co.x for v in o.data.vertices) - min(v.co.x for v in o.data.vertices)
    wl, wr = width(l), width(r)
    x0 = (wl + gap + dash.x + gap + wr) / 2  # seen from the screen side, +x ends up on the left
    l.data.transform(Matrix.Translation((x0 - wl / 2, 0, 0)))
    r.data.transform(Matrix.Translation((-x0 + wr / 2, 0, 0)))
    mid = min(v.co.y for v in l.data.vertices) + 1.15 * k  # height of the original hyphen
    d = box('dash', (x0 - wl - gap - dash.x / 2, mid, 0), (dash.x, dash.y, 1.2))
    return [l, d, r]

def nxo_text():
    return text_mesh('NXO', 8, (8, -33, Z_OUT))

# ---------- cassette-futurist decoration ----------
# Each color is a separate part. The stripes go in 0.8 mm slots; the plates sit
# flat on the face and are located with filament dowels.

def face_z(face, t):
    """z of a face (+1 camera, -1 screen) offset t outward."""
    return face * (Z_OUT + t)

def clip(ob, inset, face, z0, z1):
    return apply_bool(ob, prism('face', offset_poly(OUTER, inset), min(z0, z1) - 1, max(z0, z1) + 1), 'INTERSECT')

def stripe(name, face, at, angle, w, grow, z0, z1, inset=4, role=None, region=None):
    ob = box(name, (at.x, at.y, (z0 + z1) / 2), (200, w + 2 * grow, abs(z1 - z0)), Matrix.Rotation(angle, 3, 'Z'), role=role)
    if region:
        apply_bool(ob, region(), 'INTERSECT')
    return clip(ob, inset - grow, face, z0, z1)

def stripe_set(prefix, face, at, angle, roles, w=4.0, gap=1.5, region=None):
    """Parallel colored stripes: parts and slots."""
    pieces, cuts = [], []
    n = Vector((-math.sin(angle), math.cos(angle)))
    for i, role in enumerate(roles):
        c = at + n * ((i - (len(roles) - 1) / 2) * (w + gap))
        pieces.append(stripe(f'{prefix} {i + 1}', face, c, angle, w, 0, face_z(face, -.8), face_z(face, .8), role=role, region=region))
        cuts.append(stripe(f'slot {prefix} {i}', face, c, angle, w, FIT, face_z(face, -.8), face_z(face, 1.2), region=region))
    return pieces, cuts

def plate(name, face, poly, role, thick=1.6, dowels=()):
    """Plate that sits flat on the face; returns the part and the dowel holes in the shell."""
    ob = prism(name, poly, face_z(face, 0), face_z(face, thick), role=role)
    holes = [cyl(f'dowel {name} {i}', (x, y, face_z(face, -.6)), DOWEL, 1.2 + .01, seg=16) for i, (x, y) in enumerate(dowels)]
    apply_bool(ob, [cyl(f'dowel p {name} {i}', (x, y, face_z(face, .6)), DOWEL, 1.2 + .01, seg=16) for i, (x, y) in enumerate(dowels)])
    return ob, holes

def rect(cx, cy, w, h, c=3):
    return translate_poly(chamfer_rect(w, h, c), (cx, cy))

def grooves(ob, face, thick, cutters):
    """Engraves (0.6 mm) the visible face of a plate."""
    z = face_z(face, thick)
    for c in cutters:
        c.data.transform(Matrix.Translation((0, 0, z - face_z(face, 0))))
    return apply_bool(ob, cutters)

def decor():
    """Colored parts and cuts in the shell according to ACCENT."""
    pieces, cuts = [], []
    if ACCENT == 'tape':
        # Camera: three stripes parallel to the cut corners, below the ring.
        p, c = stripe_set('Stripe', 1, Vector((2, -18)), math.pi / 4, ('navy', 'accent', 'lime'))
        pieces += p
        cuts += c
        # Screen: orange bezel resting on the face (like the lens ring), located with dowels at the square corners.
        hole = (ACTIVE[0] + 1 + 2 * FIT, ACTIVE[1] + 1 + 2 * FIT)
        frame = prism('Screen bezel', rect(ACTIVE_C.x, ACTIVE_C.y, *FRAME, FRAME_C), face_z(-1, 1.6), face_z(-1, 0), role='accent')
        dowels = [ACTIVE_C + Vector((s * (FRAME[0] / 2 - 2.5), s * (FRAME[1] / 2 - 2.5))) for s in (-1, 1)]
        apply_bool(frame, [box('bezel hole', (ACTIVE_C.x, ACTIVE_C.y, -Z_OUT), (*hole, 4))]
                   + [cyl(f'dowel p bezel {i}', (p.x, p.y, face_z(-1, .6)), DOWEL, 1.2 + .01, seg=16) for i, p in enumerate(dowels)])
        pieces.append(frame)
        cuts += [cyl(f'dowel bezel {i}', (p.x, p.y, face_z(-1, -.6)), DOWEL, 1.2 + .01, seg=16) for i, p in enumerate(dowels)]
        for t in model_name():
            t.data.transform(Matrix.Translation((NAME_AT[0], NAME_AT[1], -Z_OUT)) @ Matrix.Rotation(math.radians(NAME_AT[2]), 4, 'Z'))
            cuts.append(t)
    elif ACCENT == 'deck':
        # Camera: charcoal ribbed panel below the ring, with an orange tab.
        region = lambda: box('zone', (0, -12, 0), (80, 52, 80))
        poly = [(x, y) for x, y in offset_poly(OUTER, 4)]
        pan = prism('Ribbed panel', poly, face_z(1, 0), face_z(1, 1.6), role='dark')
        apply_bool(pan, region(), 'INTERSECT')
        lo, hi = bbox(pan)
        ribs = [box(f'rib p {i}', (0, y, face_z(1, 0)), (80, 1.0, 1.2)) for i, y in enumerate(range(int(lo.y) + 3, int(hi.y) - 2, 3))]
        grooves(pan, 1, 1.6, ribs)
        apply_bool(pan, prism('tab pocket', rect(-16, hi.y - 7, 18 + 2 * FIT, 8 + 2 * FIT, 2), face_z(1, -.1), face_z(1, 2)))
        tab = prism('NXO tab', rect(-16, hi.y - 7, 18, 8, 2), face_z(1, 0), face_z(1, 2.2), role='accent')
        grooves(tab, 1, 2.2, [text_mesh('NXO', 5.5, (-16, hi.y - 7, face_z(1, 0)))])
        dw = ((lo.x + 6, lo.y + 4), (hi.x - 6, lo.y + 4))
        cuts += [cyl(f'dowel panel {i}', (x, y, face_z(1, -.6)), DOWEL, 1.2 + .01, seg=16) for i, (x, y) in enumerate(dw)]
        apply_bool(pan, [cyl(f'dowel pp {i}', (x, y, face_z(1, .6)), DOWEL, 1.2 + .01, seg=16) for i, (x, y) in enumerate(dw)])
        pieces += [pan, tab]
        # Screen: cassette plate with two reels and the tape window.
        lab, holes = plate('Cassette plate', -1, rect(0, -14, 56, 20), 'dark', dowels=((-24, -20), (24, -8)))
        reel = lambda x: apply_bool(cyl(f'reel {x}', (x, -14, face_z(-1, 0)), 6.5, 1.2), cyl(f'axle {x}', (x, -14, face_z(-1, 0)), 4.5, 2))
        grooves(lab, -1, 1.6, [reel(-13), reel(13), box('tape window', (0, -14, face_z(-1, 0)), (12, 6, 1.2))])
        cuts += holes
        win = prism('Cassette window', rect(0, -14, 11, 5, 1), face_z(-1, 1.05), face_z(-1, 1.6 + .4), role='lime')
        pieces += [lab, win]
    return pieces, cuts

def lens_ring():
    """Sits flat on the face (no pocket, which would overhang when printing) and is located with two dowels."""
    z0 = Z_OUT
    ring = prism('Lens ring', translate_poly(chamfer_rect(28, 28, 7), LENS), z0, z0 + 2.0, role='accent')
    r_at = lambda z: 1.5 + math.tan(LENS_HALF_FOV) * (z - LENS_TIP) + .4
    top = z0 + 2.0 + 3
    barrel = cyl('barrel', (LENS.x, LENS.y, z0 + 2.0 + 1.5 - .1), r_at(top) + 2.2, 3.2, seg=8)
    barrel.data.transform(Matrix.Translation((LENS.x, LENS.y, 0)) @ Matrix.Rotation(math.pi / 8, 4, 'Z') @ Matrix.Translation((-LENS.x, -LENS.y, 0)))
    union(ring, barrel)
    apply_bool(ring, [cyl('aperture', (LENS.x, LENS.y, (z0 - .5 + top + .5) / 2), r_at(z0 - .5), top - z0 + 1, r2=r_at(top + .5))]
               + [cyl(f'dowel {i}', (p.x, p.y, z0 + .6), DOWEL, 1.2 + .01, seg=16) for i, p in enumerate(RING_DOWELS)])
    return ring

def shutter_ring():
    """Colored washer between the head of the metal button and the shell."""
    ring = cyl('Shutter ring', CH_MID + CH_N * .6, 8, 1.2, axis=CH_N, seg=8, role='btn')
    ring.data.transform(Matrix.Translation(CH_MID) @ axis_rot(CH_N).to_4x4() @ Matrix.Rotation(math.pi / 8, 4, 'Z')
                        @ axis_rot(CH_N).transposed().to_4x4() @ Matrix.Translation(-CH_MID))
    return apply_bool(ring, cyl('hole', CH_MID + CH_N * .6, SHUTTER_HOLE, 3, axis=CH_N))

def shutter_nut():
    """Hex nut without a thread: the metal button cuts one into it as it is screwed in from the inside."""
    af, t, hole = SHUTTER_NUT
    nut = cyl('Shutter nut', CH_MID - CH_N * 3.5, af / math.sqrt(3), t, axis=CH_N, seg=6, role='btn')
    apply_bool(nut, cyl('thread', CH_MID - CH_N * 3.5, hole / 2, t + 1, axis=CH_N))
    nut['replaces'] = ['Shutter hex nut', 'Shutter body']
    return nut

def knob():
    x0, x1 = OW / 2 + .8, OW / 2 + .8 + 9
    k = cyl('Click knob', ((x0 + x1) / 2, ENC.y, ENC.z), 8.5, 9, axis=(1, 0, 0), seg=64, role='knob')
    grooves = []
    for i in range(24):
        a = i / 24 * math.tau
        c = Vector(((x0 + x1) / 2 + .8, ENC.y + math.cos(a) * 8.5, ENC.z + math.sin(a) * 8.5))
        grooves.append(box(f'groove {i}', c, (9, 1.0, 1.0), Matrix.Rotation(a, 3, 'X')))
    grooves += [
        cyl('nut recess', (x0 + 1.5, ENC.y, ENC.z), 6.6, 3 + .01, axis=(1, 0, 0)),
        d_hole(x0 + 2.9, x1 - .8),
        box('mark', (x1, ENC.y + 4.5, ENC.z), (1.2, 6, 1.0)),
    ]
    apply_bool(k, grooves)
    return k

def d_hole(xa, xb):
    h = cyl('D shaft', ((xa + xb) / 2, ENC.y, ENC.z), 3.1, xb - xa, axis=(1, 0, 0), seg=32)
    apply_bool(h, box('flat', ((xa + xb) / 2, ENC.y, ENC.z - 3.1 + 4.7 + 1.5), (xb - xa + 2, 8, 3)))  # leaves the flat 4.7 mm from the opposite side
    return h

def screen_caps():
    """Snap-on caps over the screen pins: the side cut lets them open without cracking."""
    pcb_top = SCREEN_GLASS_Z + 4.4 + 1.6
    caps = []
    for i, (x, y) in enumerate(SCREEN_HOLES):
        c = cyl(f'cap {i}', (x, y, pcb_top + 1.2), 2.5, 2.4, seg=32)
        apply_bool(c, [cyl(f'cap hole {i}', (x, y, pcb_top + .8 - .01), 1.0, 1.6),
                       box(f'cap cut {i}', (x + 1.5, y, pcb_top + .8 - .01), (3, .5, 1.6))])
        caps.append(c)
    union(caps[0], caps[1:])
    caps[0].name = 'Screen caps'
    caps[0]['role'] = 'back'
    caps[0].color = (*PALETTE['back'], 1)
    return caps[0]

def tp_peg():
    """Block that goes into its socket after placing the TP4056: sticks out 1 mm above the PCB."""
    zc, zl = span(-Z_IN + .4, TP_BOT + 1.6 + 1)
    return box('TP4056 block', (TP_PEG.x, TP_PEG.y, zc), (3, 3, zl), role='back')

def power_slider():
    s = box('Power button', (OW / 2 + .3 + 1.75, SWITCH.y + SW_THROW, SWITCH.z), (3.5, 9, 4), role='btn')
    apply_bool(s, box('socket', (OW / 2 + .3 + 1.5, SWITCH.y + SW_THROW, SWITCH.z), (3 + .01, SW_LEVER.y + 2 * FIT, SW_LEVER.z + 2 * FIT)))
    return s

DIAG_AT, DIAG_W = Vector((0, -8)), 7.0

def diagonal_strip(name, grow, z0, z1, role=None):
    """Stripe parallel to the cut corners, trimmed 4 mm from the face edge."""
    strip = box(name, (DIAG_AT.x, DIAG_AT.y, (z0 + z1) / 2), (200, DIAG_W + 2 * grow, z1 - z0), Matrix.Rotation(math.pi / 4, 3, 'Z'), role=role)
    return apply_bool(strip, prism('face', offset_poly(OUTER, 4 - grow), z0 - 1, z1 + 1), 'INTERSECT')

def accent_pieces(band):
    if ACCENT == 'diagonal':
        return [diagonal_strip('Diagonal stripe', 0, Z_OUT - .8, Z_OUT + .8, role='accent')]
    return [band] if band else DECOR_PIECES

# ---------- checks ----------

def report(pieces, comps):
    rep = {'parts': {}, 'clashes': []}
    for p in pieces:
        v, bad = volume(p.data)
        lo, hi = bbox(p)
        rep['parts'][p.name] = {'volume_cm3': round(v / 1000, 2), 'open_edges': bad,
                                 'size_mm': [round(hi[i] - lo[i], 1) for i in range(3)]}
    lo = Vector([min(bbox(p)[0][i] for p in pieces) for i in range(3)])
    hi = Vector([max(bbox(p)[1][i] for p in pieces) for i in range(3)])
    rep['outer_mm'] = [round(hi[i] - lo[i], 1) for i in range(3)]
    others = pieces + comps
    for i, a in enumerate(others):
        for b in others[i + 1:]:
            if a in comps and b in comps and a.name.split()[0] == b.name.split()[0]:
                continue  # parts of the same component
            if b.name in a.get('replaces', ()) or a.name in b.get('replaces', ()):
                continue  # printed part that takes the place of a component (or is screwed onto it)
            (alo, ahi), (blo, bhi) = bbox(a), bbox(b)
            if any(ahi[k] <= blo[k] or bhi[k] <= alo[k] for k in range(3)):
                continue
            t = a.copy()
            t.data = a.data.copy()
            COLL.objects.link(t)
            b2 = b.copy()
            COLL.objects.link(b2)
            apply_bool(t, b2, 'INTERSECT')
            v, _ = volume(t.data)
            bpy.data.objects.remove(t)
            if v > 0.05:
                rep['clashes'].append(f'{a.name} ↔ {b.name}: {v:.2f} mm³')
    return rep

# ---------- export and render ----------

PRINT_POSE = {  # rotation to rest the visible face on the bed
    'Front shell': Matrix.Rotation(math.pi, 4, 'X'),
    'Click knob': Matrix.Rotation(math.pi / 2, 4, 'Y'),
    'Power button': Matrix.Rotation(math.pi / 2, 4, 'Y'),
    'Shutter ring': axis_rot(CH_N).transposed().to_4x4(),
    'Shutter nut': axis_rot(CH_N).transposed().to_4x4(),
}

EXPLODE = {
    'Front shell': (0, 0, 30), 'Back shell': (0, 0, -30), 'Lens ring': (0, 0, 55),
    'Diagonal stripe': (0, 0, 45), 'Band': (0, 0, 0), 'Click knob': (20, 0, 0),
    'Power button': (16, 0, 0), 'Shutter ring': tuple(CH_N * 20), 'Shutter nut': tuple(-CH_N * 20),
}

def export(pieces):
    os.makedirs(os.path.join(OUT, 'stl'), exist_ok=True)
    for f in os.listdir(os.path.join(OUT, 'stl')):  # so no parts from another variant are left
        if f.endswith('.stl'):
            os.remove(os.path.join(OUT, 'stl', f))
    for p in pieces:
        me = p.data.copy()
        me.transform(PRINT_POSE.get(p.name, Matrix()))
        vs = [v.co for v in me.vertices]
        lo = Vector([min(v[i] for v in vs) for i in range(3)])
        hi = Vector([max(v[i] for v in vs) for i in range(3)])
        me.transform(Matrix.Translation((-(lo.x + hi.x) / 2, -(lo.y + hi.y) / 2, -lo.z)))
        t = bpy.data.objects.new('stl', me)
        COLL.objects.link(t)
        for o in bpy.context.view_layer.objects:
            o.select_set(o is t)
        name = p.name.lower().replace(' ', '-').replace('(', '').replace(')', '')
        bpy.ops.wm.stl_export(filepath=os.path.join(OUT, 'stl', f'{name}.stl'), export_selected_objects=True)
        bpy.data.objects.remove(t)
        bpy.data.meshes.remove(me)

def look_at(loc, target, up=Vector((0, 1, 0))):
    f = (target - loc).normalized()
    r = f.cross(up).normalized()
    u = r.cross(f)
    m = Matrix((r, u, -f)).transposed().to_4x4()
    m.translation = loc
    return m

def render(pieces, comps):
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.render.resolution_x = sc.render.resolution_y = 900
    sh = sc.display.shading
    sh.light, sh.color_type, sh.show_cavity, sh.show_shadows = 'STUDIO', 'OBJECT', True, False
    sh.cavity_type, sh.curvature_ridge_factor, sh.curvature_valley_factor = 'BOTH', 1.0, 1.0
    sc.world = bpy.data.worlds.new('w')
    sc.world.color = (0.86, 0.86, 0.84)
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
    COLL.objects.link(cam)
    sc.camera = cam
    cam.data.lens = 85

    def shot(name, loc, target=(0, Y0, 0), explode=False, hide=(), empty=False):
        for p in pieces:
            side = 1 if (bbox(p)[0].z + bbox(p)[1].z) > 0 else -1
            p.location = EXPLODE.get(p.name, (0, 0, 45 * side)) if explode else (0, 0, 0)
            p.hide_render = p.name in hide
        for c in comps:
            c.hide_render = empty or not (explode or hide or c.name in VISIBLE)
        cam.matrix_world = look_at(Vector(loc) + Vector(target), Vector(target))
        sc.render.filepath = os.path.join(OUT, 'render', f'{name}.png')
        bpy.ops.render.render(write_still=True)

    d = 420
    shot('1-screen', (-0.35 * d, 0.25 * d, -0.9 * d))
    shot('2-camera', (0.4 * d, 0.25 * d, 0.88 * d))
    shot('3-left', (0.9 * d, 0.15 * d, -0.4 * d))
    shot('4-exploded', (0.75 * d, 0.45 * d, 0.95 * d), explode=True)
    shot('5-inside', (0.3 * d, 0.2 * d, -0.95 * d), hide=('Back shell',))
    shot('6-front-empty', (0.2 * d, 0.15 * d, -0.95 * d), hide=('Back shell',), empty=True)
    shot('7-back-empty', (0.2 * d, 0.15 * d, 0.95 * d), hide=('Front shell', 'Lens ring', 'Diagonal stripe', 'Band', 'Click knob', 'Power button', 'Shutter ring'), empty=True)
    for p in pieces:
        p.location, p.hide_render = (0, 0, 0), False

# ---------- main ----------

bpy.ops.wm.read_factory_settings(use_empty=True)
COLL = bpy.data.collections.new('NXO')
bpy.context.scene.collection.children.link(COLL)

COMPONENTS = components()
DECOR_PIECES, DECOR_CUTS = decor()
front, back, band = shell()
PIECES = [front, back, lens_ring(), shutter_ring(), knob(), power_slider(), tp_peg(), shutter_nut(), screen_caps()] + accent_pieces(band)

rep = report(PIECES, COMPONENTS)
os.makedirs(OUT, exist_ok=True)
with open(os.path.join(OUT, 'report.json'), 'w') as f:
    json.dump(rep, f, ensure_ascii=False, indent=2)
print('REPORT ' + json.dumps(rep, ensure_ascii=False))

export(PIECES)
if RENDER:
    render(PIECES, COMPONENTS)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'enclosure.blend'))
