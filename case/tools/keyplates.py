# Case-v2 key plates: rebuilds the button system in Case-v2.FCStd.
#
# Run headless with FreeCAD 1.1:
#   SRC=Case-v2.before-keyplates.FCStd DST=Case-v2.FCStd freecadcmd scripts/keyplates.py
# It always starts from SRC (the file before key plates), so it can be re-run after tweaks.
# Full chain (wiring.py adds the battery tray, expander pocket and lid posts on top):
#   SRC=Case-v2.before-keyplates.FCStd DST=Case-v2.before-wiring.FCStd freecadcmd scripts/keyplates.py
#   SRC=Case-v2.before-wiring.FCStd DST=Case-v2.FCStd freecadcmd scripts/wiring.py
#   DOC=Case-v2.FCStd REF=Case-v2.before-keyplates.FCStd freecad scripts/restore_gui.py
#     (GUI, not freecadcmd: headless saves drop the camera, colours and visibility)
#
# Case coordinates: face (screen side) at z=20, lid at z=0, y=0 is the board top edge,
# top wall inner face y=1.4, front wall inner face y=-68.44.
#
# Parts made here:
#   TopKeyPlate     PETG, 7 keys, pinwheel flexure arms, clamped between wall and bar
#   TopSwitchBar    PLA, holds the 7 top switches, replaces TopButtonBar; GND bus groove
#                   under the lower legs
#   FrontKeyPlateA  PETG, front keys 1-2 (arms run -x, clear of the knob)
#   FrontKeyPlateB  PETG, front keys 3-8 (arms run +x)
# Support changes: bosses down to the real standoff height, front switch pockets 1.0 mm
# toward the wall, rails under the front plate frames.
import os, FreeCAD as App, Part

V = App.Vector
SRC = os.environ.get('SRC', 'Case-v2.before-keyplates.FCStd')
DST = os.environ.get('DST', 'Case-v2.before-wiring.FCStd')

def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))

def fuse(shapes):
    s = shapes[0]
    for o in shapes[1:]:
        s = s.fuse(o)
    return s.removeSplitter()

def edges_at(shape, axis, value, tol=1e-6):
    out = []
    for e in shape.Edges:
        b = e.BoundBox
        lo, hi = [(b.XMin, b.XMax), (b.YMin, b.YMax), (b.ZMin, b.ZMax)][axis]
        if abs(lo - value) < tol and abs(hi - value) < tol:
            out.append(e)
    return out

# ---------------------------------------------------------------- top key plate
TOP_X = [19.2 + 10.8 * i for i in range(7)]
TP = dict(x0=13.7, x1=89.5, y0=0.2, y1=1.4, ya=0.92, z0=2.85, z1=12.3,
          win_top=10.95, cell=4.35, pad=2.35, slit=0.5, arm=1.0,
          stem_x=2.3, stem_z0=4.4, stem_z1=8.9, stem_tip=4.5, chamfer=0.4)

def top_key_plate():
    p = TP
    plate = box(p['x0'], p['x1'], p['y0'], p['y1'], p['z0'], p['z1'])
    for x in TOP_X:   # one window per key, open at the bottom edge
        plate = plate.cut(box(x - p['cell'], x + p['cell'], -1, 3, p['z0'] - 1, p['win_top']))
    y0, ya = p['y0'], p['ya']
    zc = (p['stem_z0'] + p['stem_z1']) / 2          # 6.65, key centre
    pz0, pz1 = zc - 2.3, zc + 2.3                   # paddle 4.35..8.95
    s_in, s_out = p['pad'] + p['slit'], p['pad'] + p['slit'] + p['arm']   # strips 2.85..3.85
    top_b = (pz1 + p['slit'], pz1 + p['slit'] + p['arm'])                 # 9.45..10.45
    bot_b = (pz0 - p['slit'] - p['arm'], pz0 - p['slit'])                 # 2.85..3.85
    con = (zc - 0.5, zc + 0.5)                                            # connectors 6.15..7.15
    parts = [plate]
    for x in TOP_X:
        parts += [
            box(x - p['pad'], x + p['pad'], y0, ya, pz0, pz1),                       # paddle
            # arm 1: root on the right post, along the top band, down the left strip
            box(x - s_out, x + p['cell'] + 0.2, y0, ya, *top_b),
            box(x - s_out, x - s_in, y0, ya, con[0], top_b[1]),
            box(x - s_in - 0.01, x - p['pad'] + 0.01, y0, ya, *con),
            # arm 2: root on the left post, along the bottom band, up the right strip
            box(x - p['cell'] - 0.2, x + s_out, y0, ya, *bot_b),
            box(x + s_in, x + s_out, y0, ya, bot_b[0], con[1]),
            box(x + p['pad'] - 0.01, x + s_in + 0.01, y0, ya, *con),
        ]
        stem = box(x - p['stem_x'], x + p['stem_x'], ya - 0.01, p['stem_tip'], p['stem_z0'], p['stem_z1'])
        stem = stem.makeChamfer(p['chamfer'], edges_at(stem, 1, p['stem_tip']))
        parts.append(stem)
    # crush ribs on the posts, toward the wall
    posts = [p['x0'] + (TOP_X[0] - p['cell'] - p['x0']) / 2] + \
            [x + 5.4 for x in TOP_X[:-1]] + [p['x1'] - (p['x1'] - TOP_X[-1] - p['cell']) / 2]
    for xp in posts:
        parts.append(box(xp - 0.3, xp + 0.3, p['y1'] - 0.01, p['y1'] + 0.12, 4.0, 10.0))
    return fuse(parts)

# ---------------------------------------------------------------- top switch bar
SW_SHIFT_TOP = 2.4      # top switches move toward the wall: actuator tip y -2.0 -> 0.4
# Lead channels, as |x - key centre| (inner, outer). Legs sit at 3.05..3.95. Widened 2026-12-13
# from (2.4, 4.15) because the legs with soldered wires are fatter than the bare legs.
TOP_LEAD = (2.2, 4.5)
TOP_LEAD_Z = 9.9        # channel roof; upper legs top out at z 9.27 (was 9.6)

def top_switch_bar():
    parts = [box(13.6, 89.6, -9.85, 0.2, 2.65, 11.0),          # main block
             box(8.3, 13.6, -9.8, 1.25, 2.65, 5.47),            # wings under the support
             box(89.6, 92.3, -9.8, 1.25, 2.65, 5.47),
             box(13.6, 89.6, -1.5, 0.2, 10.99, 12.3)]           # lip behind the plate top strip
    bar = fuse(parts)
    cuts = []
    for x in TOP_X:
        cuts += [box(x - 4.35, x + 4.35, -0.6, 0.5, 2.0, 10.95),       # recess behind the moving cell
                 box(x - 3.25, x + 3.25, -3.9, -0.5, 2.0, 9.92),        # switch pocket, open at the bottom
                 box(x - TOP_LEAD[1], x - TOP_LEAD[0], -10.5, -2.3, 2.0, TOP_LEAD_Z),  # lead and wire channels
                 box(x + TOP_LEAD[0], x + TOP_LEAD[1], -10.5, -2.3, 2.0, TOP_LEAD_Z)]
    for c in cuts:
        bar = bar.cut(c)
    adds = [bar]
    for x in TOP_X:
        for ry in (-1.0, -1.8):                                          # crush ribs on the pocket walls
            adds.append(box(x - 3.26, x - 2.95, ry - 0.2, ry + 0.2, 2.65, 9.92))
            adds.append(box(x + 2.95, x + 3.26, ry - 0.2, ry + 0.2, 2.65, 9.92))
        adds.append(box(x - 0.3, x + 0.3, -10.0, -9.84, 3.0, 7.8))      # crush rib against the lid rib
    # GND bus groove, open at the bottom: a bare 0.5-0.6 mm tinned wire runs through every
    # lead channel just under the lower legs (z 4.07) and is soldered to them from below
    groove = box(TOP_X[0] - TOP_LEAD[1], TOP_X[-1] + TOP_LEAD[1], -6.6, -5.6, 2.0, 4.1)
    return fuse(adds).cut(groove).removeSplitter()

# ---------------------------------------------------------------- front key plates
FRONT_X = [8.4 + 10.8 * i for i in range(8)]
# Front lead slots in the support, as |x - key centre| (inner, outer). Legs sit at 3.05..3.95;
# switch body is +-3.0. Widened 2026-12-13 from (2.9, 4.4) for the soldered wire joints.
FRONT_LEAD = (2.6, 4.7)
FP = dict(zb=11.62, zp=12.58, za=12.10, za_short=11.98, zf=12.82, rib=0.24, stem_top=20.6,
          px=3.5, py0=-68.2, py1=-63.2, sy0=-68.4, sy1=-63.9, fillet=0.6,
          band=(-62.6, -61.6), root_y=(-62.6, -61.0), neck=0.9)

def front_key(x, direction, root_x0, za):
    p = FP
    parts = [box(x - p['px'], x + p['px'], p['py0'], p['py1'], p['zb'], p['zp'])]   # paddle
    stem = box(x - p['px'], x + p['px'], p['sy0'], p['sy1'], p['zp'] - 0.01, p['stem_top'])
    stem = stem.makeFillet(p['fillet'], edges_at(stem, 2, p['stem_top']))
    parts.append(stem)
    if direction > 0:
        nx0, nx1 = x + p['px'] - p['neck'], x + p['px']
        ax0, ax1 = nx0, root_x0 + 0.01
    else:
        nx0, nx1 = x - p['px'], x - p['px'] + p['neck']
        ax0, ax1 = root_x0 + 1.0 - 0.01, nx1
    parts.append(box(nx0, nx1, p['py1'] - 0.01, p['band'][0] + 0.01, p['zb'], p['zp']))   # neck
    parts.append(box(ax0, ax1, p['band'][0], p['band'][1], p['zb'], za))               # arm
    parts.append(box(root_x0, root_x0 + 1.0, p['root_y'][0], p['root_y'][1], p['zb'], p['zf']))  # root
    parts.append(box(root_x0 + 0.275, root_x0 + 0.725, -62.5, -61.5, p['zf'] - 0.01, p['zf'] + p['rib']))
    return parts

def front_plate_a():
    p = FP
    parts = front_key(FRONT_X[0], -1, -2.3, p['za_short'])     # key 1: short arm, made thinner
    parts += front_key(FRONT_X[1], -1, FRONT_X[1] - 10.8 - 1.0 - 1.0, p['za'])
    parts.append(box(-2.3, FRONT_X[1] - 11.8, p['root_y'][1] - 0.01, -60.0, p['zb'], p['zf']))
    return fuse(parts)

def front_plate_b():
    p = FP
    parts = []
    for x in FRONT_X[2:]:
        parts += front_key(x, +1, x + 10.8 + 1.0, p['za'])
    parts.append(box(FRONT_X[3] + 1.0, FRONT_X[-1] + 12.8, p['root_y'][1] - 0.01, -59.8, p['zb'], p['zf']))
    return fuse(parts)

# ---------------------------------------------------------------- support edits
def rect_sketch(body, name, z_local, rects):
    sk = body.newObject('Sketcher::SketchObject', name)
    xy = [f for f in body.Origin.OriginFeatures if f.Role == 'XY_Plane'][0]
    sk.AttachmentSupport = [(xy, '')]
    sk.MapMode = 'FlatFace'
    sk.AttachmentOffset = App.Placement(V(0, 0, z_local), App.Rotation())
    for (x0, x1, y0, y1) in rects:
        pts = [V(x0, y0, 0), V(x1, y0, 0), V(x1, y1, 0), V(x0, y1, 0)]
        for i in range(4):
            sk.addGeometry(Part.LineSegment(pts[i], pts[(i + 1) % 4]), False)
    return sk

def edit_support(doc):
    sup = doc.getObject('Body003')
    doc.getObject('ScrewBoss').Length = 10.57 - 8.524          # real standoff bottom at z 10.57
    fill = sup.newObject('PartDesign::Pad', 'FrontPocketFill')
    fill.Profile = rect_sketch(sup, 'FrontPocketFillSketch', 0.0,
                               [(x - 4.4, x + 4.4, -62.02, -61.02) for x in FRONT_X])
    fill.Length = 3.0
    pk = sup.newObject('PartDesign::Pocket', 'FrontSwitchPocketShift')
    pk.Profile = rect_sketch(sup, 'FrontSwitchPocketShiftSketch', 3.0,
                             [(x - 3.2, x + 3.2, -68.9, -62.02) for x in FRONT_X])
    pk.Length = 1.0
    sl = sup.newObject('PartDesign::Pocket', 'FrontLeadSlotShift')
    rects = []
    for x in FRONT_X:
        rects += [(x - FRONT_LEAD[1], x - FRONT_LEAD[0], -68.9, -62.02),
                  (x + FRONT_LEAD[0], x + FRONT_LEAD[1], -68.9, -62.02)]
    sl.Profile = rect_sketch(sup, 'FrontLeadSlotShiftSketch', 3.0, rects)
    sl.Type = 'ThroughAll'
    rail = sup.newObject('PartDesign::Pad', 'FrontPlateRails')
    rail.Profile = rect_sketch(sup, 'FrontPlateRailsSketch', 3.0,
                               [(-2.3, FRONT_X[1] - 11.8, -61.98, -59.95),
                                (FRONT_X[3] + 1.0, FRONT_X[-1] + 12.8, -61.98, -59.85)])
    rail.Length = FP['zb'] - 8.524                              # rail top = plate bottom
    return sup

# ---------------------------------------------------------------- main
def add_body(doc, asm, name, shape):
    obj = doc.addObject('Part::Feature', name)
    obj.Shape = shape
    asm.addObject(obj)
    return obj

def main():
    doc = App.openDocument(SRC)
    asm = doc.getObject('Assembly')
    for n in ('TopButtonCaps', 'FrontButtonCaps', 'TopButtonBar'):
        b = doc.getObject(n)
        if b:
            b.removeObjectsFromDocument()
            doc.removeObject(n)
    for name, dy in (('Part__Feature', SW_SHIFT_TOP), ('Part__Feature001', -1.0)):
        o = doc.getObject(name)                        # top / front switch models
        pl = o.Placement
        pl.Base = pl.Base + V(0, dy, 0)
        o.Placement = pl
    edit_support(doc)
    add_body(doc, asm, 'TopKeyPlate', top_key_plate())
    add_body(doc, asm, 'TopSwitchBar', top_switch_bar())
    add_body(doc, asm, 'FrontKeyPlateA', front_plate_a())
    add_body(doc, asm, 'FrontKeyPlateB', front_plate_b())
    doc.recompute()
    bad = [o.Name for o in doc.Objects if 'Invalid' in o.State or 'Error' in o.State]
    print('invalid objects:', bad)
    for n in ('Body003', 'TopKeyPlate', 'TopSwitchBar', 'FrontKeyPlateA', 'FrontKeyPlateB'):
        s = doc.getObject(n).Shape
        print(n, 'valid', s.isValid(), 'solids', len(s.Solids), 'vol %.1f' % s.Volume, s.BoundBox)
    doc.saveAs(DST)
    print('saved', DST)

main()
