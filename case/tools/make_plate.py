#!/usr/bin/env python3
"""Build an unsliced Bambu Studio project (.3mf) for one plate of print/print.json.

    make_plate.py <case dir> <plate name> <out.3mf>

The project holds the plate's STLs from <case dir>/stl, laid out on the bed,
the printer/process/filament profile from print/bambu/, and each part's
per-object settings (supports, ironing). build.sh then has Bambu Studio's
CLI slice it.

Same inputs give the same bytes: fixed zip dates, UUIDs derived from the
part names, and a deterministic layout.
"""

import json
import os
import struct
import sys
import uuid
import zipfile

GAP = 8.0         # mm between parts
EDGE = 10.0       # mm kept free along the bed edges
NS = uuid.UUID("6d1b3f0e-1c55-4c1e-9a52-6865656c6c6f")  # namespace for stable UUIDs


def read_stl(path):
    data = open(path, "rb").read()
    n = struct.unpack_from("<I", data, 80)[0]
    index, verts, tris = {}, [], []
    for i in range(n):
        f = struct.unpack_from("<12f", data, 84 + 50 * i)
        tri = []
        for k in (3, 6, 9):
            v = f[k:k + 3]
            if v not in index:
                index[v] = len(verts)
                verts.append(v)
            tri.append(index[v])
        tris.append(tri)
    lo = [min(v[k] for v in verts) for k in range(3)]
    hi = [max(v[k] for v in verts) for k in range(3)]
    return verts, tris, lo, hi


def layout(parts, bed_w, bed_d, exclude):
    """Shelf packing: tallest footprint first, rows along X, centred on the bed."""
    order = sorted(parts, key=lambda p: (-p["size"][1], -p["size"][0], p["name"]))
    rows = []
    usable = bed_w - 2 * EDGE
    for p in order:
        for row in rows:
            if row["w"] + GAP + p["size"][0] <= usable:
                row["items"].append(p)
                row["w"] += GAP + p["size"][0]
                row["d"] = max(row["d"], p["size"][1])
                break
        else:
            rows.append({"items": [p], "w": p["size"][0], "d": p["size"][1]})
    total_d = sum(r["d"] for r in rows) + GAP * (len(rows) - 1)
    if total_d > bed_d - 2 * EDGE or any(r["w"] > usable for r in rows):
        sys.exit("plate does not fit on the bed: split it in print.json")
    # Back row first (largest Y), so the biggest parts sit at the back.
    y = (bed_d + total_d) / 2
    for row in rows:
        x = (bed_w - row["w"]) / 2
        for p in row["items"]:
            p["pos"] = (x + p["size"][0] / 2, y - row["d"] / 2)
            x += p["size"][0] + GAP
        y -= row["d"] + GAP
    ex_x = max(float(e.split("x")[0]) for e in exclude) if exclude else 0
    ex_y = max(float(e.split("x")[1]) for e in exclude) if exclude else 0
    for p in parts:
        x0 = p["pos"][0] - p["size"][0] / 2
        y0 = p["pos"][1] - p["size"][1] / 2
        if x0 < ex_x and y0 < ex_y:
            sys.exit("%s overlaps the bed's excluded corner" % p["name"])


def fmt(x):
    s = "%.6f" % x
    s = s.rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def object_model(meshes, centre):
    """One model file; meshes: [(object id, uuid, vertices, triangles)], one per colour."""
    cx, cy, cz = centre
    out = ['<?xml version="1.0" encoding="UTF-8"?>',
           '<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"'
           ' xmlns:BambuStudio="http://schemas.bambulab.com/package/2021"'
           ' xmlns:p="http://schemas.microsoft.com/3dmanufacturing/production/2015/06" requiredextensions="p">',
           ' <metadata name="BambuStudio:3mfVersion">1</metadata>',
           ' <resources>']
    for obj_id, uid, verts, tris in meshes:
        out += ['  <object id="%d" p:UUID="%s" type="model">' % (obj_id, uid),
                '   <mesh>', '    <vertices>']
        out += ['     <vertex x="%s" y="%s" z="%s"/>' % (fmt(v[0] - cx), fmt(v[1] - cy), fmt(v[2] - cz)) for v in verts]
        out += ['    </vertices>', '    <triangles>']
        out += ['     <triangle v1="%d" v2="%d" v3="%d"/>' % tuple(t) for t in tris]
        out += ['    </triangles>', '   </mesh>', '  </object>']
    out += [' </resources>', ' <build/>', '</model>']
    return "\n".join(out) + "\n"


def main():
    case_dir, plate_name, out_path = sys.argv[1:4]
    cfg = json.load(open(os.path.join(case_dir, "print", "print.json")))
    plate = cfg["plates"][plate_name]
    profile_raw = open(os.path.join(case_dir, "print", plate.get("profile", cfg["profile"])), "rb").read()
    profile = json.loads(profile_raw)
    xs = [float(p.split("x")[0]) for p in profile["printable_area"]]
    ys = [float(p.split("x")[1]) for p in profile["printable_area"]]
    bed_w, bed_d = max(xs) - min(xs), max(ys) - min(ys)

    parts = []
    for entry in plate["parts"]:
        # "name", or one object of several colours: {"name": ..., "volumes": [["part", filament], ...]}
        if isinstance(entry, str):
            entry = {"name": entry, "volumes": [[entry, 1]]}
        volumes, lo, hi, own = [], [1e9] * 3, [-1e9] * 3, {}
        for name, filament in entry["volumes"]:
            verts, tris, vlo, vhi = read_stl(os.path.join(case_dir, "stl", name + ".stl"))
            volumes.append({"name": name, "filament": filament, "verts": verts, "tris": tris})
            lo, hi = [min(a, b) for a, b in zip(lo, vlo)], [max(a, b) for a, b in zip(hi, vhi)]
            own.update(cfg["parts"][name].get("bambu", {}))
        parts.append({"name": entry["name"], "volumes": volumes,
                      "size": (hi[0] - lo[0], hi[1] - lo[1]), "height": hi[2] - lo[2],
                      "centre": tuple((lo[k] + hi[k]) / 2 for k in range(3)),
                      "settings": own})
    layout(parts, bed_w, bed_d, profile.get("bed_exclude_area", []))

    files = {}
    resources, build, rels, settings, instances, cuts = [], [], [], [], [], []
    next_id = 1
    for i, p in enumerate(parts, 1):
        u = lambda tag: str(uuid.uuid5(NS, "%s/%s/%s" % (plate_name, p["name"], tag)))
        path = "3D/Objects/object_%d.model" % i
        many = len(p["volumes"]) > 1
        for v in p["volumes"]:
            v["id"] = next_id
            v["tag"] = "/" + v["name"] if many else ""
            next_id += 1
        obj_id = next_id
        next_id += 1
        files[path] = object_model([(v["id"], u("mesh" + v["tag"]), v["verts"], v["tris"]) for v in p["volumes"]],
                                   p["centre"])
        rels.append(' <Relationship Target="/%s" Id="rel-%d" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>' % (path, i))
        resources += ['  <object id="%d" p:UUID="%s" type="model">' % (obj_id, u("object")),
                      '   <components>']
        resources += ['    <component p:path="/%s" objectid="%d" p:UUID="%s" transform="1 0 0 0 1 0 0 0 1 0 0 0"/>'
                      % (path, v["id"], u("component" + v["tag"])) for v in p["volumes"]]
        resources += ['   </components>', '  </object>']
        build.append('  <item objectid="%d" p:UUID="%s" transform="1 0 0 0 1 0 0 0 1 %s %s %s" printable="1"/>'
                     % (obj_id, u("item"), fmt(p["pos"][0]), fmt(p["pos"][1]), fmt(p["height"] / 2)))
        settings += ['  <object id="%d">' % obj_id,
                     '    <metadata key="name" value="%s"/>' % (p["name"] if many else p["name"] + ".stl"),
                     '    <metadata key="extruder" value="%d"/>' % p["volumes"][0]["filament"]]
        settings += ['    <metadata key="%s" value="%s"/>' % kv for kv in sorted(p["settings"].items())]
        settings += ['    <metadata face_count="%d"/>' % sum(len(v["tris"]) for v in p["volumes"])]
        for v in p["volumes"]:
            stl_name = v["name"] + ".stl"
            settings += ['    <part id="%d" subtype="normal_part" uuid="%s">' % (v["id"], u("part" + v["tag"])),
                         '      <metadata key="name" value="%s"/>' % stl_name,
                         '      <metadata key="matrix" value="1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1"/>',
                         '      <metadata key="source_file" value="%s"/>' % stl_name]
            if many:
                settings += ['      <metadata key="extruder" value="%d"/>' % v["filament"]]
            settings += ['      <mesh_stat face_count="%d" edges_fixed="0" degenerate_facets="0" facets_removed="0" facets_reversed="0" backwards_edges="0"/>' % len(v["tris"]),
                         '    </part>']
        settings += ['  </object>']
        instances += ['    <model_instance>',
                      '      <metadata key="object_id" value="%d"/>' % obj_id,
                      '      <metadata key="instance_id" value="0"/>',
                      '      <metadata key="identify_id" value="%d"/>' % (100 + i),
                      '    </model_instance>']
        cuts += [' <object id="%d">' % i, '  <cut_id id="0" check_sum="1" connectors_cnt="0"/>', ' </object>']

    title = "hello_eink case - %s" % plate_name
    files["3D/3dmodel.model"] = "\n".join(
        ['<?xml version="1.0" encoding="UTF-8"?>',
         '<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"'
         ' xmlns:BambuStudio="http://schemas.bambulab.com/package/2021"'
         ' xmlns:p="http://schemas.microsoft.com/3dmanufacturing/production/2015/06" requiredextensions="p">',
         ' <metadata name="Application">%s</metadata>' % ("BambuStudio-" + profile.get("version", "02.09.01.70")),
         ' <metadata name="BambuStudio:3mfVersion">1</metadata>',
         ' <metadata name="Title">%s</metadata>' % title,
         ' <metadata name="Description">%s</metadata>' % plate.get("note", ""),
         ' <resources>'] + resources +
        [' </resources>',
         ' <build p:UUID="%s">' % uuid.uuid5(NS, plate_name + "/build")] + build +
        [' </build>', '</model>']) + "\n"
    files["3D/_rels/3dmodel.model.rels"] = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">\n'
        + "\n".join(rels) + "\n</Relationships>\n")
    files["Metadata/model_settings.config"] = "\n".join(
        ['<?xml version="1.0" encoding="UTF-8"?>', '<config>'] + settings +
        ['  <plate>',
         '    <metadata key="plater_id" value="1"/>',
         '    <metadata key="plater_name" value="%s"/>' % plate_name,
         '    <metadata key="locked" value="false"/>',
         '    <metadata key="filament_map_mode" value="Auto For Flush"/>',
         '    <metadata key="filament_maps" value="%s"/>' % " ".join("1" for _ in profile["filament_colour"])] + instances +
        ['  </plate>', '  <assemble>', '  </assemble>', '</config>']) + "\n"
    files["Metadata/cut_information.xml"] = (
        '<?xml version="1.0" encoding="utf-8"?>\n<objects>\n' + "\n".join(cuts) + "\n</objects>\n")
    files["Metadata/project_settings.config"] = profile_raw
    files["[Content_Types].xml"] = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">\n'
        ' <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>\n'
        ' <Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>\n'
        ' <Default Extension="png" ContentType="image/png"/>\n'
        ' <Default Extension="gcode" ContentType="text/x.gcode"/>\n'
        '</Types>\n')
    files["_rels/.rels"] = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">\n'
        ' <Relationship Target="/3D/3dmodel.model" Id="rel-1" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>\n'
        '</Relationships>\n')

    tmp = out_path + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
        for name in ["[Content_Types].xml", "_rels/.rels", "3D/3dmodel.model", "3D/_rels/3dmodel.model.rels"] + \
                sorted(k for k in files if k.startswith("3D/Objects/")) + \
                sorted(k for k in files if k.startswith("Metadata/")):
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            data = files[name]
            z.writestr(info, data if isinstance(data, bytes) else data.encode())
    os.replace(tmp, out_path)
    for p in parts:
        print("  %-15s at (%6.1f, %6.1f)  %5.1f x %5.1f x %4.1f mm%s" % (
            p["name"], p["pos"][0], p["pos"][1], p["size"][0], p["size"][1], p["height"],
            ("  " + ", ".join("%s=%s" % kv for kv in sorted(p["settings"].items()))) if p["settings"] else ""))


if __name__ == "__main__":
    main()
