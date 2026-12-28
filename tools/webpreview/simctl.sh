#!/bin/bash
# tools/simctl/simctl.sh, on the web build: same script, same shots.
#
#   simctl.sh script.txt [outdir]
#
# RBSIM_DIR is where build.sh built. The goldens run on it the same way:
#
#   SIMCTL=tools/webpreview/simctl.sh RBSIM_DIR=build-web tools/simctl/golden.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SCRIPT=${1:?usage: simctl.sh script.txt [outdir]}
OUT=${2:-/tmp/shots}
SIM=${RBSIM_DIR:-$HERE/../../build-web}
CONVERT=$(command -v convert-im6.q16 || command -v convert)

if [ -f "${SCRIPT%.txt}.sh" ]; then
  DISK=$SIM/simdisk sh "${SCRIPT%.txt}.sh"
fi
mkdir -p "$OUT"
rm -f "$OUT"/*.png
LD_PRELOAD= node "$HERE/run.cjs" "$SIM" "$SCRIPT" "$OUT" > /tmp/sim.log 2>&1 ||
  { tail -20 /tmp/sim.log >&2; exit 1; }
for f in "$OUT"/*.bmp; do
  $CONVERT "$f" "${f%.bmp}.png"
  rm "$f"
done
echo "simctl: $(ls "$OUT"/*.png | wc -l) screenshot(s) in $OUT"
