#!/bin/sh
# t2k_native_compare.sh <routine> [frames] - native T2K study: run each test case plain and with --native=<routine>
# (the port replacing the emulated routine) and compare one main-RAM hash per frame (t2k.exe --ramhash).
# Plain runs are deterministic, so any difference is the port's. Cases: the attract demo and four save states
# (logs\*.state, made by the owner's play; never in git). Output in logs/nat/.
cd "$(dirname "$0")/.." || exit 1
R=${1:-collie}; N=${2:-3000}
J="Tempest 2000 (1994).jag"
mkdir -p logs/nat
for c in attract play cheatplay prebonus duelplay; do
  st=""; press="--press=0:b:$N"
  [ $c = attract ] && press="" || st="--state=logs/$c.state"
  frames=$N; [ $c = attract ] && frames=$((N * 4))
  build/t2k.exe "$J" --headless --frames=$frames $st $press --userdata=logs/nat/ud --ramhash=logs/nat/$c.plain.txt \
    2>/dev/null
  build/t2k.exe "$J" --headless --frames=$frames $st $press --userdata=logs/nat/ud --native=$R \
    --ramhash=logs/nat/$c.native.txt 2>logs/nat/$c.native.err
  calls=$(grep -o "[0-9]* calls run by the port" logs/nat/$c.native.err)
  if cmp -s logs/nat/$c.plain.txt logs/nat/$c.native.txt; then
    echo "SAME  $c ($frames frames, $calls)"
  else
    first=$(diff logs/nat/$c.plain.txt logs/nat/$c.native.txt | grep -m1 '^<' | cut -d' ' -f2)
    echo "DIFF  $c (first different frame $first of $frames, $calls)"
  fi
done
