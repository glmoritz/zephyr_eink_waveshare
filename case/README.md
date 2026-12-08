# Case

The 3D-printed case for the e-ink display. `Case-v2.FCStd` (FreeCAD 1.1) is
the source; everything under `stl/` and `out/` is generated from it.

| Path | What |
|---|---|
| `Case-v2.FCStd` | The model. Edit it here, not in Nextcloud. |
| `print/print.json` | Parts (FreeCAD body, print orientation, per-part Bambu settings) and plates. |
| `print/bambu/*.config` | Bambu Studio project profile: X1C 0.4, 0.20 mm Standard, PLA white. |
| `stl/` | One STL per part, oriented for printing. Generated, committed. |
| `out/` | Bambu plates, `<plate>.3mf` sliced and ready to print. Generated, ignored. |
| `assembly/` | Assembly guide. |
| `tools/` | `build.sh` runs `export_stl.py` (FreeCAD) and `make_plate.py`, then slices. |

## Regenerate

```sh
case/tools/build.sh                      # all plates
case/tools/build.sh reprint-1            # one plate
case/tools/build.sh --sync-nextcloud     # and copy to ~/tutu-nextcloud/eink_display
```

It needs `~/bin/FreeCAD_1.1.1-Linux-x86_64-py311.AppImage` and a
`~/bin/BambuStudio*.AppImage` (override with `FREECAD=` / `BAMBU=`).

The build is idempotent. `stl/manifest.json` keeps a geometry fingerprint
of each part: volume, area, centre of mass, bounding box and per-solid sizes.
An STL is rewritten only when its part's geometry, orientation or
tessellation changed. Re-meshing alone isn't reproducible: OCC may split a
curved face differently after an unrelated edit. A plate whose STLs and
profile did not change is not sliced again. Run it twice and nothing
changes.

Open `out/<plate>.3mf` in Bambu Studio, or send it to the printer as is: it
is already sliced. The tree supports on the top caps and the ironing on the
front caps are per-object settings in `print.json`, not in the profile.

## What needs a reprint?

Each print test is tagged `case-print-N` on the commit that was printed. The
STLs that changed since then are the parts to print again:

```sh
git diff --stat case-print-1 -- case/stl
```

Add a plate for them to `print.json` and run `build.sh`.

## Nextcloud

`--sync-nextcloud` copies one way, repo to Nextcloud: the model, `assembly/`,
`stl/` to `print/stl/`, and each plate to `print/case_<plate>_<profile>.3mf`.
If the Nextcloud model is newer than the repo's and differs, it stops: copy
that model into the repo first.

## Changing the profile

Export a project from Bambu Studio with the settings you want. Then copy its
`Metadata/project_settings.config` over `print/bambu/X1C_0.4_PLA_white.config`,
or add a new file and point `profile` in `print.json` at it.
