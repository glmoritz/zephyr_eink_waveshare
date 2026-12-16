# Printing the case

Printer: Bambu Lab X1 Carbon, 0.4 mm nozzle, Textured PEI plate. History and
reasons: [JOURNAL.md](JOURNAL.md). Pipeline details: [README.md](README.md).

## Workflow

1. Change the model or the script parameters (README, "Rebuilding the model").
2. Build: `tools/build.sh <plate>`. The sliced plate is `out/<plate>.3mf`.
3. Check the G-code (below) after any profile change.
4. Copy to Nextcloud: `tools/build.sh --sync-nextcloud <plate>`.
5. Print, then add the result to JOURNAL.md, good or bad.

## Plates in use

| Plate | Parts | Filament |
|---|---|---|
| `shell-elegoo-plaplus` | Shell | Elegoo PLA+ white |
| `rest-elegoo-plaplus` | Everything else, with key plates for a fit test | Elegoo PLA+ white |
| `keyplates-petg` | Final key plates | Dynalabs PETG |
| `shell-chess` | Shell as a folded chessboard | PLA, 1 light + 2 dark (AMS) |
| `keyplates-chess-petg` | Key plates with the board on the key tops | PETG, 1 light + 2 dark (AMS) |

`shell-chess` takes about 5 h and 83 g: the shell is 30 g, the rest is purge and tower from
100 filament changes. Not printed yet. Print a short piece first: stop after about 10
layers and check that the light squares are clean. If dark bleeds into them, raise the
dark-to-light flush volume (600 mm³).

The sliced `rest` plate is saved as `print/plates/rest_ElegooPLAplus_white.3mf`,
with the same profile as the good test cube (model as of 989f73a).

## Settings that worked

Test cube, 2026-12-15, `X1C_0.4_ElegooPLAplus_white`:

| Setting | Value |
|---|---|
| Nozzle | 225 °C, first layer 230 °C |
| Bed | 55 °C, first layer 60 °C |
| Retraction | 0.8 mm |
| Maximum flow | 12 mm³/s |
| Outer walls | 120 mm/s |
| Brim | outer only, 5 mm |

## Before each print

- Plate washed with dish soap, dry, not touched afterwards.
- Nozzle tip, wiper and purge chute free of old plastic. **Check the nozzle again
  right before calibration starts:** a blob on it spoils the bed leveling, and the
  print turns into spaghetti. If you see one, stop, clean it and start over.
- PLA: door open or lid off. A closed, warm chamber softens PLA in the hotend.
- Bed leveling on. Flow dynamics calibration on after a filament or hotend change.
- Stay for the purge and the first layer, and look again after 10-15 minutes.

After any hotend work, first print `print/test/cube20_ElegooPLAplus_white.3mf`
(23 min, 4 g).

## G-code check

```sh
unzip -p out/<plate>.3mf Metadata/plate_1.gcode | grep -E '^ *(G29\.1|M109)|^; brim_(type|width)'
```

- `G29.1 Z-0.04` must be there: the textured plate offset.
- The last `M109` must be the filament's first-layer temperature, not 205.
- The brim must match the profile.

## Traps

- **GUI re-slicing drops settings.** Bambu Studio keeps only the keys listed in
  `different_settings_to_system` in the profile. Add every deliberate change there.
- **Back lid overhang warning:** the four screw counterbores need
  `counterbore_hole_bridging = partiallybridge`, not supports.
- **Don't fight warping with a hotter bed.** It made things worse on 12-09.

## Not extruding?

Mark the filament above the toolhead, heat the nozzle and extrude.

| You see | Look at |
|---|---|
| Motor silent | Extruder cable |
| Gear turns, filament still, end chewed | Clog, or dirty gears. Cut the chewed end, heat to 250 °C, push by hand while extruding |
| Gear turns, no tooth marks | Broken piece in the path, cutter, gear tension |
| Flows, then fades after minutes | Hotend fan, or the hotend is not seated |

Spaghetti is usually not a clog: check adhesion, blobs on the nozzle and dragged
purge first.
