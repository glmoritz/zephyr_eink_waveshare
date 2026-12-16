#!/usr/bin/env python3
"""Make a two-filament Bambu profile from a one-filament one (same material, two colours).

    two_colour_profile.py <in.config> <out.config> <name 1> <#colour 1> <name 2> <#colour 2>
                          [process_key=value ...]

Filament 1 is the light body, 2 the dark inlay. Every per-filament setting is doubled; which
settings those are is read from Bambu Studio's own filament presets.
"""
import glob
import json
import os
import sys

PRESETS = os.path.expanduser("~/.config/BambuStudio/system/BBL/filament")
LIGHT_TO_DARK, DARK_TO_LIGHT = 180, 600      # flush volumes, mm3
# One entry per filament, but not in the presets
PROJECT_KEYS = {"filament_colour", "filament_colour_type", "filament_multi_colour", "filament_ids",
                "filament_settings_id", "filament_map", "filament_map_2", "filament_nozzle_map",
                "filament_volume_map", "filament_self_index", "default_filament_colour",
                "filament_is_mixed", "filament_idle_travel_cooling_enabled", "enable_pressure_advance",
                "pressure_advance", "enable_overhang_bridge_fan", "first_x_layer_part_fan_speed",
                "overhang_threshold_participating_cooling", "ironing_fan_speed"}
TOWER = {"wipe_tower_x": ["110"], "wipe_tower_y": ["180"]}   # beside the case, not in the far corner

src, dst, name1, colour1, name2, colour2 = sys.argv[1:7]
cfg = json.load(open(src))
keys = set(PROJECT_KEYS)
for path in glob.glob(PRESETS + "/**/*.json", recursive=True):
    preset = json.load(open(path))
    if preset.get("type") == "filament":
        keys.update(k for k, v in preset.items() if isinstance(v, list))
keys -= {"compatible_printers", "compatible_prints", "upward_compatible_machine"}

for k in sorted(keys & cfg.keys()):
    if k == "filament_self_index":
        cfg[k] = ["1", "2"]
    elif isinstance(cfg[k], list):
        cfg[k] = cfg[k] * 2
cfg["filament_settings_id"] = [name1, name2]
cfg["filament_colour"] = [colour1, colour2]
if "filament_multi_colour" in cfg:
    cfg["filament_multi_colour"] = [colour1, colour2]
cfg["flush_volumes_matrix"] = ["0", str(LIGHT_TO_DARK), str(DARK_TO_LIGHT), "0"]
cfg["flush_volumes_vector"] = ["140"] * 4
cfg.update(TOWER)
extra = dict(a.split("=", 1) for a in sys.argv[7:])
for k in extra:
    if k not in cfg or isinstance(cfg[k], list):
        sys.exit("not a single-value process setting: %s" % k)
cfg.update(extra)
process, filament, printer = cfg["different_settings_to_system"]
process = ";".join(sorted(set(process.split(";")) | set(extra)))
cfg["different_settings_to_system"] = [process, filament, filament, printer]
process, filament, printer = cfg["inherits_group"]
cfg["inherits_group"] = [process, filament, filament, printer]
with open(dst, "w") as f:
    json.dump(cfg, f, indent=4, ensure_ascii=False)
    f.write("\n")
