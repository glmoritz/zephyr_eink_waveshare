# Case-v2 battery tray, MCP23017 module pocket and harness paths.
#
# Run headless with FreeCAD 1.1, after keyplates.py:
#   SRC=Case-v2.before-keyplates.FCStd DST=Case-v2.before-wiring.FCStd freecadcmd scripts/keyplates.py
#   SRC=Case-v2.before-wiring.FCStd DST=Case-v2.FCStd freecadcmd scripts/wiring.py
#   DOC=Case-v2.FCStd REF=Case-v2.before-keyplates.FCStd freecad scripts/restore_gui.py
#     (GUI, not freecadcmd: headless saves drop the camera, colours and visibility)
#
# Case coordinates: face at z=20, lid at z=0 (lid plate top z 2.5), support z 5.524..8.524,
# board PCB z 14.6..16.2, y=0 board top edge. Seen from the face side: USB-C on the right.
#
# Idea: every wire lives in the 3 mm gap between the support underside and the lid, and the
# lid is the cover. Nothing is printed around a wire. The module is case-side, so opening
# the lid never pulls a key wire. Only the battery rides on the lid.
#
# Support changes
#   - old 29x24 I2C pocket and the right 3.5 mm of the battery opening filled
#   - module pocket for the 27x21 CJMCU-2317, chip toward the lid, PCB face flush with the
#     support underside, back face against the band between the pin rows; crush ribs on all
#     four walls
#   - through slots over both pin rows (7.5 / 4.6 mm wide) for the solder joints and wire
#     stubs on the back face, which is not flat once wired; open to the air under the board
# Lid changes
#   - lock rib split into 3 mm posts (one per top key): wires drop between them as the lid closes
#   - battery tray walls 2.7 mm tall with crush ribs, open at both top corners for the lead
# Placeholders: battery 43 x 24.6 x 8.9 on 0.5 mm tape, module PCB + chip, 3.5 mm total.
import os, FreeCAD as App, Part

V = App.Vector
SRC = os.environ.get('SRC', 'Case-v2.before-wiring.FCStd')
DST = os.environ.get('DST', 'Case-v2.FCStd')

TOP_X = [19.2 + 10.8 * i for i in range(7)]
SUP_Z0 = 5.524                      # support underside
BAT = dict(x0=26.25, y1=-18.0, L=43.0, W=24.6, T=8.9, tape=0.5,
           clr=0.5, wall=1.2, wall_top=5.2, notch_x=5.0, notch_y=4.5, rib_w=0.8, rib_in=0.65)
# total = measured height over the chip, back face to chip top (user, 2026-12-12). The back
# face carries the solder joints and wire stubs, so it only rests on the band between the
# pin rows; the slots leave >= 3.3 mm inboard of the assumed rows for fillets and row error.
MOD = dict(x0=71.85, y0=-52.5, L=27.0, W=21.0, pcb=1.6, clr=0.4, rib_w=0.8, rib_in=0.55,
           slot_2x10=7.5, slot_1x10=4.6, chip=(18.0, 10.3), total=3.5)
BAT_OPEN_X1 = BAT['x0'] + BAT['L'] + BAT['clr'] + 0.5          # 70.25, was 73.75
POST_HALF = 1.5                                                 # lid posts TX +- 1.5

def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))

def fuse(shapes):
    s = shapes[0]
    for o in shapes[1:]:
        s = s.fuse(o)
    return s.removeSplitter()

def rect2d(x0, x1, y0, y1):
    return Part.Face(Part.makePolygon([V(x0, y0, 0), V(x1, y0, 0), V(x1, y1, 0), V(x0, y1, 0), V(x0, y0, 0)]))

def region(rects):
    return fuse([rect2d(*r) for r in rects])

def outline_sketch(body, name, z_local, faces):
    """Sketch on the body's XY plane at z_local holding the outline of the 2D faces."""
    sk = body.newObject('Sketcher::SketchObject', name)
    xy = [f for f in body.Origin.OriginFeatures if f.Role == 'XY_Plane'][0]
    sk.AttachmentSupport = [(xy, '')]
    sk.MapMode = 'FlatFace'
    sk.AttachmentOffset = App.Placement(V(0, 0, z_local), App.Rotation())
    off = body.Placement.Base
    for f in faces.Faces:
        for w in f.Wires:
            for e in w.Edges:
                a, b = e.Vertexes[0].Point, e.Vertexes[-1].Point
                sk.addGeometry(Part.LineSegment(V(a.x - off.x, a.y - off.y, 0),
                                                V(b.x - off.x, b.y - off.y, 0)), False)
    return sk

def mod_box():
    m = MOD
    return m['x0'], m['x0'] + m['L'], m['y0'], m['y0'] + m['W']

# ---------------------------------------------------------------- support
def edit_support(doc):
    sup = doc.getObject('Body003')
    mx0, mx1, my0, my1 = mod_box()
    c = MOD['clr']
    px0, px1, py0, py1 = mx0 - c, mx1 + c, my0 - c, my1 + c            # 71.45..99.25, -52.9..-31.1
    # 1. fill the old I2C pocket (local z 0..1.8), keeping the side notch at y >= -30
    fill = sup.newObject('PartDesign::Pad', 'OldI2CPocketFill')
    fill.Profile = outline_sketch(sup, 'OldI2CPocketFillSketch', 0.0,
                                  region([(BAT_OPEN_X1, 93.35, -53.5, -29.5), (93.35, 98.5, -53.5, -30.0),
                                          (69.5, BAT_OPEN_X1, -53.5, -44.5)]))
    fill.Length = 1.8
    # 2. shrink the battery opening to 1 mm past the tray clearance
    bf = sup.newObject('PartDesign::Pad', 'BatteryOpeningFill')
    bf.Profile = outline_sketch(sup, 'BatteryOpeningFillSketch', 0.0,
                                region([(BAT_OPEN_X1, 73.75, -44.5, -15.5)]))
    bf.Length = 3.0
    # 3. module pocket, PCB thickness deep, from the underside
    pk = sup.newObject('PartDesign::Pocket', 'ExpanderPocket')
    pk.Profile = outline_sketch(sup, 'ExpanderPocketSketch', MOD['pcb'], region([(px0, px1, py0, py1)]))
    pk.Length = MOD['pcb']
    # 4. slots over the pin rows for the back-face solder joints (2x10 on -y, 1x10 on +y)
    sl = sup.newObject('PartDesign::Pocket', 'ExpanderPinSlots')
    sl.Profile = outline_sketch(sup, 'ExpanderPinSlotsSketch', 3.0,
                                region([(px0, px1, py0, my0 + MOD['slot_2x10']),
                                        (px0, px1, my1 - MOD['slot_1x10'], py1)]))
    sl.Type = 'ThroughAll'
    # 5. crush ribs, 0.15 mm into the PCB edge (after the slots, which would cut them)
    w, r = MOD['rib_w'] / 2, MOD['rib_in']
    ribs = []
    for x in (mx0 + 6.0, mx1 - 6.0):
        ribs += [(x - w, x + w, py0, py0 + r), (x - w, x + w, py1 - r, py1)]
    yc = (my0 + my1) / 2
    ribs += [(px0, px0 + r, yc - w, yc + w), (px1 - r, px1, yc - w, yc + w)]
    rb = sup.newObject('PartDesign::Pad', 'ExpanderCrushRibs')
    rb.Profile = outline_sketch(sup, 'ExpanderCrushRibsSketch', 0.0, region(ribs))
    rb.Length = MOD['pcb']
    return sup

# ---------------------------------------------------------------- lid
def tray_region():
    b = BAT
    ix0, ix1 = b['x0'] - b['clr'], b['x0'] + b['L'] + b['clr']           # 25.75..69.75
    iy0, iy1 = b['y1'] - b['W'] - b['clr'], b['y1'] + b['clr']           # -43.1..-17.5
    t = b['wall']
    walls = region([(ix0 - t, ix1 + t, iy0 - t, iy1 + t)]).cut(rect2d(ix0, ix1, iy0, iy1))
    # lead notches at both top corners (flip the battery so its lead corner lands in one)
    walls = walls.cut(rect2d(ix0 - t - 1, ix0 + b['notch_x'], iy1 - b['notch_y'], iy1 + t + 1))
    walls = walls.cut(rect2d(ix1 - b['notch_x'], ix1 + t + 1, iy1 - b['notch_y'], iy1 + t + 1))
    w, r = b['rib_w'] / 2, b['rib_in']
    ys = (iy0 + iy1 - b['notch_y']) / 2
    ribs = [rect2d(ix0, ix0 + r, ys - w, ys + w), rect2d(ix1 - r, ix1, ys - w, ys + w)]
    for x in (ix0 + 11.0, ix1 - 11.0):
        ribs.append(rect2d(x - w, x + w, iy0, iy0 + r))
    xm = (ix0 + ix1) / 2
    ribs.append(rect2d(xm - w, xm + w, iy1 - r, iy1))
    return fuse([walls] + ribs)

def edit_lid(doc):
    lid = doc.getObject('Body006')
    trims = [(13.4, TOP_X[0] - POST_HALF, -13.5, -9.8)]
    for a, b in zip(TOP_X[:-1], TOP_X[1:]):
        trims.append((a + POST_HALF, b - POST_HALF, -13.5, -9.8))
    trims.append((TOP_X[-1] + POST_HALF, 89.8, -13.5, -9.8))
    pk = lid.newObject('PartDesign::Pocket', 'RibToPosts')
    pk.Profile = outline_sketch(lid, 'RibToPostsSketch', 8.0, region(trims))
    pk.Length = 5.5                                                    # z 2.5..8.0, rib only
    tr = lid.newObject('PartDesign::Pad', 'BatteryTray')
    tr.Profile = outline_sketch(lid, 'BatteryTraySketch', 2.5, tray_region())
    tr.Length = BAT['wall_top'] - 2.5
    return lid

# ---------------------------------------------------------------- placeholders
def update_placeholders(doc, asm):
    vs = doc.getObject('VarSet')
    vs.BatteryWidth = BAT['W']
    vs.BatteryTickness = BAT['T']
    bat = doc.getObject('Body004')
    for f in bat.Group:
        if f.TypeId == 'Sketcher::SketchObject':
            for i, cst in enumerate(f.Constraints):
                if cst.Type == 'DistanceY' and abs(cst.Value - 24.0) < 1e-6:
                    f.setExpression('Constraints[%d]' % i, None)
                    f.setDatum(i, App.Units.Quantity('%g mm' % BAT['W']))
        if f.TypeId == 'PartDesign::Pad':
            f.setExpression('Length', None)
            f.Length = BAT['T']
    bat.Placement = App.Placement(V(BAT['x0'], BAT['y1'], 2.5 + BAT['tape']), App.Rotation())
    old = doc.getObject('Body005')
    if old:
        old.removeObjectsFromDocument()
        doc.removeObject('Body005')
    mx0, mx1, my0, my1 = mod_box()
    cl, cw = MOD['chip']
    ch = MOD['total'] - MOD['pcb']
    xc, yc = (mx0 + mx1) / 2, (my0 + my1) / 2
    pcb = box(mx0, mx1, my0, my1, SUP_Z0, SUP_Z0 + MOD['pcb'])
    chip = box(xc - cl / 2, xc + cl / 2, yc - cw / 2, yc + cw / 2, SUP_Z0 - ch, SUP_Z0)
    obj = doc.addObject('Part::Feature', 'I2CExpanderModule')
    obj.Label = 'I2CExpander'
    obj.Shape = fuse([pcb, chip])
    asm.addObject(obj)

# ---------------------------------------------------------------- main
def main():
    doc = App.openDocument(SRC)
    asm = doc.getObject('Assembly')
    edit_support(doc)
    edit_lid(doc)
    update_placeholders(doc, asm)
    doc.recompute()
    bad = [o.Name for o in doc.Objects if 'Invalid' in o.State or 'Error' in o.State]
    print('invalid objects:', bad)
    for n in ('Body003', 'Body006', 'Body004', 'I2CExpanderModule', 'TopSwitchBar'):
        s = doc.getObject(n).Shape
        print(n, 'valid', s.isValid(), 'solids', len(s.Solids), 'vol %.1f' % s.Volume, s.BoundBox)
    doc.saveAs(DST)
    print('saved', DST)

main()
