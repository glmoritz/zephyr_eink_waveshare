#!/usr/bin/env bash
# Regenerate the case's STLs and sliced Bambu plates from the FreeCAD model.
#
#   tools/build.sh [--sync-nextcloud] [plate ...]
#
# 1. FreeCAD exports stl/*.stl (committed). A part is re-exported only when its
#    geometry changed (stl/manifest.json), so `git status stl/` shows exactly
#    the parts that need a reprint.
# 2. For each plate in print/print.json (or the ones named), make_plate.py
#    builds out/<plate>.unsliced.3mf and Bambu Studio's CLI slices it into
#    out/<plate>.3mf. A plate whose input did not change is not sliced again.
# 3. --sync-nextcloud copies the model, assembly guide, STLs and sliced plates
#    to $NEXTCLOUD_DIR (default ~/tutu-nextcloud/eink_display).
#
# Running it twice in a row changes nothing.
#
# Env overrides: FREECAD, BAMBU (AppImage paths), NEXTCLOUD_DIR. Without BAMBU, the
# Bambu Studio flatpak is used if installed (tools/bambu-flatpak.sh), else ~/bin/Bambu*Studio*.AppImage.
set -euo pipefail

CASE_DIR=$(cd "$(dirname "$0")/.." && pwd)
FREECAD=${FREECAD:-$HOME/bin/FreeCAD_1.1.1-Linux-x86_64-py311.AppImage}
if [ -z "${BAMBU:-}" ] && flatpak info com.bambulab.BambuStudio >/dev/null 2>&1; then
  BAMBU=$CASE_DIR/tools/bambu-flatpak.sh
  export TMPDIR=$CASE_DIR/out/tmp     # the flatpak sees the case dir, so keep temp files there
  mkdir -p "$TMPDIR"
fi
BAMBU=${BAMBU:-$(ls "$HOME"/bin/Bambu*Studio*.AppImage 2>/dev/null | sort | tail -n1)}
NEXTCLOUD_DIR=${NEXTCLOUD_DIR:-$HOME/tutu-nextcloud/eink_display}

sync=0
plates=()
for a in "$@"; do
  case "$a" in
    --sync-nextcloud) sync=1 ;;
    -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
    *) plates+=("$a") ;;
  esac
done

cfg() { python3 -I -c "import json,sys; c=json.load(open('$CASE_DIR/print/print.json')); $1"; }
model=$(cfg "print(c['model'])")
[ ${#plates[@]} -gt 0 ] || mapfile -t plates < <(cfg "print('\n'.join(c['plates']))")

[ -x "$FREECAD" ] || { echo "FreeCAD not found: $FREECAD (set FREECAD=)"; exit 1; }
[ -x "$BAMBU" ] || { echo "Bambu Studio not found (set BAMBU=)"; exit 1; }

echo "== STL export from $model"
log=$(mktemp)
trap 'rm -f "$log"' EXIT
# freecadcmd prints progress with carriage returns; keep only the part lines.
CASE_DIR="$CASE_DIR" "$FREECAD" freecadcmd "$CASE_DIR/tools/export_stl.py" >"$log" 2>&1 || true
tr '\r' '\n' <"$log" | grep -E 'unchanged|CHANGED|removed|ERROR|Exception' | sed -E 's/^.*\([0-9]+ ?(%\))?[[:space:]]*//' || true
if tr '\r' '\n' <"$log" | grep -qE 'ERROR|Exception|MESH CHECK FAILED' \
   || [ "$(tr '\r' '\n' <"$log" | grep -cE ' (unchanged|CHANGED)( |$)')" -ne "$(cfg "print(len(c['parts']))")" ]; then
  echo "STL export failed; full log:"; tr '\r' '\n' <"$log" | tail -n 40; exit 1
fi

mkdir -p "$CASE_DIR/out"
for plate in "${plates[@]}"; do
  echo "== plate $plate"
  unsliced="$CASE_DIR/out/$plate.unsliced.3mf"
  sliced="$CASE_DIR/out/$plate.3mf"
  candidate="$CASE_DIR/out/$plate.unsliced.next.3mf"   # the CLI wants a .3mf name
  python3 -I "$CASE_DIR/tools/make_plate.py" "$CASE_DIR" "$plate" "$candidate"
  if [ -f "$sliced" ] && cmp -s "$candidate" "$unsliced"; then
    rm "$candidate"
    echo "  unchanged, not sliced again: $sliced"
    continue
  fi
  work=$(mktemp -d)
  # The CLI writes result.json to the working directory, so run it in $work.
  if ! (cd "$work" && "$BAMBU" --slice 0 --arrange 0 --orient 0 --outputdir "$work" \
          --export-3mf "$plate.3mf" "$candidate" >"$work/cli.log" 2>&1) \
     || ! python3 -I - "$work/result.json" <<'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
if r.get("return_code") != 0:
    sys.exit("  slicing failed: %s" % r.get("error_string"))
p = r["sliced_plates"][0]
g = sum(f["total_used_g"] for f in p["filaments"])
t = int(p["total_predication"])
print("  sliced: %dh%02dm, %.1f g%s" % (t // 3600, t % 3600 // 60, g,
      ("  WARNING: " + p["warning_message"]) if p.get("warning_message") else ""))
EOF
  then
    echo "  Bambu CLI log:"; tail -n 20 "$work/cli.log"; rm -rf "$work"; rm -f "$candidate"; exit 1
  fi
  mv "$work/$plate.3mf" "$sliced"
  mv "$candidate" "$unsliced"
  rm -rf "$work"
  echo "  -> $sliced"
done

if [ "$sync" = 1 ]; then
  echo "== sync to $NEXTCLOUD_DIR"
  nc_model="$NEXTCLOUD_DIR/$model"
  # One-way copy. Refuse to overwrite a Nextcloud model that was edited there.
  if [ -f "$nc_model" ] && ! cmp -s "$nc_model" "$CASE_DIR/$model" \
     && [ "$nc_model" -nt "$CASE_DIR/$model" ]; then
    echo "  $nc_model is newer than the repo copy and differs."
    echo "  Copy it into the repo (and commit) first, or delete it there."
    exit 1
  fi
  mkdir -p "$NEXTCLOUD_DIR/print/stl" "$NEXTCLOUD_DIR/assembly"
  cp -p "$CASE_DIR/$model" "$nc_model"
  cp -pr "$CASE_DIR/assembly/." "$NEXTCLOUD_DIR/assembly/"
  cp -p "$CASE_DIR"/stl/*.stl "$NEXTCLOUD_DIR/print/stl/"
  for plate in "${plates[@]}"; do
    profile=$(cfg "import os; print(os.path.splitext(os.path.basename(c['plates']['$plate'].get('profile', c['profile'])))[0])")
    cp -p "$CASE_DIR/out/$plate.3mf" "$NEXTCLOUD_DIR/print/case_${plate}_$profile.3mf"
  done
  echo "  done"
fi
