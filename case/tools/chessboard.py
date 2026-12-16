"""Split a printable body into the two colours of a chessboard folded over the case.

Used by export_stl.py for the parts in print.json that have a "chess" entry. Runs inside
FreeCAD. The pattern's maths is in chess_pattern.py; this file only cuts the solids.

The dark squares are inlays in one continuous light body: FRONT_DEPTH into the front face,
WALL_DEPTH into the side walls, mitred at the folds so that each face shows its own
pattern right up to the edge. They go deeper only where the cut side would show: the
window's bevel and reveal, the USB opening, the side screws' seats, the back rim.
"""
import Part
from FreeCAD import Vector as V

import chess_pattern as cp

FRONT_DEPTH = 1.0     # mm: 5 layers
WALL_DEPTH = 0.84     # mm: 2 lines
RIM = 0.6             # mm at the open back where the colour goes through the wall
WALL = 2.5            # the shell's wall
GAP = 0.02            # squares stop this far from each other's corners, so nothing is non-manifold
KEY_DEPTH = 1.0       # key tops: colour down to this far below the shell's surface

XL, XR, YB, YT, ZF = cp.XL, cp.XR, cp.YB, cp.YT, cp.ZF
WINDOW = (3.0, 89.4, -55.94, -4.1)        # the opening, = the panel's active area
LEDGE_Z = 18.0                            # underside of the window's ledge
USB = (-38.9, -21.0, 7.1, 18.5)           # y, z around the USB opening and its bevel
SCREWS_Y, SCREW_Z, SCREW_R = (-13.0, -26.0), 5.0, 3.3
SEAT_DEPTH = 1.68                         # 4 lines: past the screw seats and the USB bevel


def _hexahedron(a, b):
    faces = [Part.Face(Part.makePolygon(a + a[:1])), Part.Face(Part.makePolygon(b + b[:1]))]
    for i in range(4):
        j = (i + 1) % 4
        faces.append(Part.Face(Part.makePolygon([a[i], a[j], b[j], b[i], a[i]])))
    s = Part.makeSolid(Part.makeShell(faces))
    if s.Volume < 0:
        s.reverse()
    return s


def _box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))


def _to_model(face, p, q, depth):
    """(p, q) on a face and a depth into the material -> model coordinates."""
    if face == "front":
        return V(p, q, ZF - depth)
    if face == "right":
        return V(XR - depth, p, ZF - q)
    if face == "left":
        return V(XL + depth, p, ZF - q)
    if face == "top":
        return V(p, YT - depth, ZF - q)
    return V(p, YB + depth, ZF - q)


def _ranges(face):
    if face == "front":
        return (XL, XR), (YB, YT)
    return ((YB, YT) if face in ("left", "right") else (XL, XR)), (0.0, ZF)


def _squares(face, d0, d1):
    """The face's dark squares as prisms from depth d0 to d1."""
    prisms = []
    for quad in cp.dark_cells(face, *_ranges(face), shrink=GAP):
        f = Part.Face(Part.makePolygon([_to_model(face, p, q, d0) for p, q in quad + quad[:1]]))
        prisms.append(f.extrude(_to_model(face, 0, 0, d1) - _to_model(face, 0, 0, d0)))
    return Part.makeCompound(prisms)


def _wall_skin(face):
    lo, hi = _ranges(face)[0]

    def slab(t, q_outer, q_inner, q_end):
        outer = [(lo, q_outer), (hi, q_outer), (hi, q_end), (lo, q_end)]
        inner = [(lo + t, q_inner), (hi - t, q_inner), (hi - t, q_end), (lo + t, q_end)]
        return _hexahedron([_to_model(face, p, q, 0) for p, q in outer],
                           [_to_model(face, p, q, t) for p, q in inner])

    skin = slab(WALL_DEPTH, 0, FRONT_DEPTH, ZF).fuse(slab(WALL, ZF - RIM, ZF - RIM, ZF))
    if face in ("left", "right"):
        x, inward = (XL, 1) if face == "left" else (XR, -1)
        for y in SCREWS_Y:
            skin = skin.fuse(Part.makeCylinder(SCREW_R, SEAT_DEPTH, V(x, y, SCREW_Z), V(inward, 0, 0)))
    if face == "right":
        skin = skin.fuse(_box(XR - SEAT_DEPTH, XR - WALL_DEPTH / 2, *USB))
    return skin


def _front_skin():
    t = WALL_DEPTH
    skin = _hexahedron([V(XL, YB, ZF), V(XR, YB, ZF), V(XR, YT, ZF), V(XL, YT, ZF)],
                       [V(x, y, ZF - FRONT_DEPTH) for x, y in
                        ((XL + t, YB + t), (XR - t, YB + t), (XR - t, YT - t), (XL + t, YT - t))])
    m = 1.26            # 3 lines around the window
    x0, x1, y0, y1 = WINDOW
    return skin.fuse(_box(x0 - m, x1 + m, y0 - m, y1 + m, LEDGE_Z, ZF - FRONT_DEPTH / 2))


def _split_shell(shape):
    dark, light = [], shape
    for face in ("front", "right", "left", "top", "bottom"):
        skin = _front_skin() if face == "front" else _wall_skin(face)
        tool = skin.common(_squares(face, -0.5, WALL + 0.1))
        dark += shape.common(tool).Solids
        light = light.cut(tool)
    return dark[0].fuse(dark[1:]), light


def _split_keys(shape, face):
    """Key tops carry on the pattern of the face they come through."""
    tool = _squares(face, -2.0, KEY_DEPTH)
    return shape.common(tool), shape.cut(tool)


def split(shape, surface):
    """{"dark": shape, "light": shape}; surface: "shell", or the face that keys come through."""
    dark, light = _split_shell(shape) if surface == "shell" else _split_keys(shape, surface)
    if abs(dark.Volume + light.Volume - shape.Volume) > 1e-3:
        raise RuntimeError("chessboard split lost material on %s" % surface)
    return {"dark": dark, "light": light}
