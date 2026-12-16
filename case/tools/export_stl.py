# Export each printable body of the case model to a binary STL, oriented for printing.
#
# Run with FreeCAD's console (build.sh does this):
#   CASE_DIR=<case dir> <FreeCAD.AppImage> freecadcmd export_stl.py
#
# Optional env: CASE_MODEL (default: "model" from print/print.json),
#               CASE_STL_DIR (default: <case dir>/stl).
#
# An STL is rewritten only when its part's geometry changed. stl/manifest.json
# keeps a fingerprint of each part (volume, area, centre of mass, bounding box,
# and the size of each solid), together with the orientation and tessellation
# used. A part whose fingerprint matches within float noise keeps its STL and
# manifest entry byte for byte. Re-meshing the same geometry isn't
# reproducible: OCC may split a curved face along the other diagonal after an
# unrelated edit. So `git diff case-print-N -- case/stl` lists exactly the
# parts to reprint.
#
# A part with "chess": [surface, "dark" | "light"] is one colour of its body, cut
# by chessboard.py. Both colours are placed by the whole body, so they line up.
#
# rotate_xyz_deg [x, y, z] is FreeCAD's Rotation(yaw=z, pitch=y, roll=x).
# After the rotation, the part is centred on X/Y and its lowest point is
# moved to Z=0.

import json
import math
import os
import struct
import sys

import FreeCAD as App
import MeshPart

sys.path.insert(0, os.path.join(os.environ["CASE_DIR"], "tools"))
import chessboard  # noqa: E402

ABS_TOL = 1e-4  # mm, for positions
REL_TOL = 1e-6  # for volumes and areas

case_dir = os.environ["CASE_DIR"]
cfg = json.load(open(os.path.join(case_dir, "print", "print.json")))
model = os.environ.get("CASE_MODEL") or os.path.join(case_dir, cfg["model"])
out_dir = os.environ.get("CASE_STL_DIR") or os.path.join(case_dir, "stl")
manifest_path = os.path.join(out_dir, "manifest.json")
tess = cfg["tessellation"]

os.makedirs(out_dir, exist_ok=True)
old_manifest = json.load(open(manifest_path)) if os.path.exists(manifest_path) else {}
manifest = {}

doc = App.openDocument(model)
doc.recompute()
# PartDesign bodies, plus the plain solids that tools/keyplates.py and wiring.py add
bodies = {o.Label: o for o in doc.Objects if o.TypeId in ("PartDesign::Body", "Part::Feature")}
failed = False
chess_cache = {}  # (body, surface) -> {"dark": shape, "light": shape}


def r(x):
    return round(x, 6) + 0.0  # + 0.0 turns -0.0 into 0.0


def fingerprint(shape):
    solids = shape.Solids
    vol = sum(s.Volume for s in solids)
    com = App.Vector()
    for s in solids:
        com = com + s.CenterOfMass * (s.Volume / vol)
    bb = shape.BoundBox
    return {
        "volume_mm3": r(shape.Volume),
        "area_mm2": r(shape.Area),
        "centre_of_mass": [r(com.x), r(com.y), r(com.z)],
        "bbox_mm": [r(bb.XMin), r(bb.YMin), r(bb.ZMin), r(bb.XMax), r(bb.YMax), r(bb.ZMax)],
        "solids": sorted([r(s.Volume), r(s.Area)] for s in solids),
    }


def same(a, b, key=""):
    if isinstance(a, dict):
        return isinstance(b, dict) and a.keys() == b.keys() and all(same(a[k], b[k], k) for k in a)
    if isinstance(a, list):
        return isinstance(b, list) and len(a) == len(b) and all(same(x, y, key) for x, y in zip(a, b))
    if isinstance(a, float) or isinstance(b, float):
        tol = max(ABS_TOL, REL_TOL * abs(a)) if key in ("volume_mm3", "area_mm2", "solids") else ABS_TOL
        return abs(a - b) <= tol
    return a == b


def write_stl(path, name, points, facets):
    header = ("hello_eink case: %s" % name).encode()[:80].ljust(80, b" ")
    out = [header, struct.pack("<I", len(facets))]
    for a, b, c in facets:
        p1, p2, p3 = points[a], points[b], points[c]
        ux, uy, uz = p2.x - p1.x, p2.y - p1.y, p2.z - p1.z
        vx, vy, vz = p3.x - p1.x, p3.y - p1.y, p3.z - p1.z
        nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
        ln = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
        out.append(struct.pack("<12fH", nx / ln, ny / ln, nz / ln,
                               p1.x, p1.y, p1.z, p2.x, p2.y, p2.z, p3.x, p3.y, p3.z, 0))
    with open(path, "wb") as f:
        f.write(b"".join(out))


for name, part in cfg["parts"].items():
    body = bodies.get(part["body"])
    if body is None:
        print("ERROR %s: no body labelled %s" % (name, part["body"]))
        failed = True
        continue
    rx, ry, rz = part["rotate_xyz_deg"]
    turn = App.Placement(App.Vector(), App.Rotation(rz, ry, rx))
    whole = body.Shape.copy()
    whole.Placement = turn.multiply(whole.Placement)
    bb = whole.BoundBox
    if "chess" in part:
        surface, colour = part["chess"]
        key = (part["body"], surface)
        if key not in chess_cache:
            chess_cache[key] = chessboard.split(body.Shape, surface)
        shape = chess_cache[key][colour].copy()
        shape.Placement = turn.multiply(shape.Placement)
    else:
        shape = whole
    shape.translate(App.Vector(-(bb.XMin + bb.XMax) / 2, -(bb.YMin + bb.YMax) / 2, -bb.ZMin))

    entry = {"body": part["body"], "rotate_xyz_deg": part["rotate_xyz_deg"],
             "tessellation": tess, **fingerprint(shape)}
    if "chess" in part:
        entry["chess"] = part["chess"]
    stl_path = os.path.join(out_dir, name + ".stl")
    old = old_manifest.get(name)
    if old is not None and os.path.exists(stl_path) and \
            same(entry, {k: v for k, v in old.items() if k != "facets"}):
        manifest[name] = old
        print("%-23s %-20s unchanged" % (name, part["body"]))
        continue

    mesh = MeshPart.meshFromShape(
        Shape=shape,
        LinearDeflection=tess["linear_deflection_mm"],
        AngularDeflection=math.radians(tess["angular_deflection_deg"]),
        Relative=False,
    )
    points, facets = mesh.Topology
    vol_err = (mesh.Volume - shape.Volume) / shape.Volume
    ok = mesh.isSolid() and not mesh.hasNonManifolds() and abs(vol_err) < 0.005
    if ok:
        write_stl(stl_path, name, points, facets)
        entry["facets"] = len(facets)
        manifest[name] = entry
    elif old is not None:
        manifest[name] = old
    print("%-23s %-20s CHANGED  %6d facets  vol %9.2f mm3 (mesh %+.3f%%)%s" % (
        name, part["body"], len(facets), shape.Volume, 100 * vol_err,
        "" if ok else "  <-- MESH CHECK FAILED, not written"))
    failed |= not ok

App.closeDocument(doc.Name)

for gone in sorted(set(old_manifest) - set(cfg["parts"])):
    if os.path.exists(os.path.join(out_dir, gone + ".stl")):
        os.remove(os.path.join(out_dir, gone + ".stl"))
    print("%-15s removed (no longer in print.json)" % gone)

text = json.dumps(manifest, indent=2, sort_keys=True) + "\n"
if not os.path.exists(manifest_path) or open(manifest_path).read() != text:
    with open(manifest_path, "w") as f:
        f.write(text)

if failed:
    sys.exit(1)
