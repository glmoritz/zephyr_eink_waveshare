#!/bin/sh
# Bambu Studio's CLI from the flatpak (com.bambulab.BambuStudio), with access to the
# case directory and the build's temp dir. build.sh uses it when the flatpak is installed.
CASE_DIR=$(cd "$(dirname "$0")/.." && pwd)
exec flatpak run --filesystem="$CASE_DIR" --filesystem="${TMPDIR:-/tmp}" \
  --command=bambu-studio com.bambulab.BambuStudio "$@"
