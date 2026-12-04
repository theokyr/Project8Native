#!/bin/sh
# Test stand-in for thps_p8_translate: speaks the same argv and stdout protocol
# (phase / progress N M / result ...) and writes real files plus a real manifest,
# so the launcher's own checks (counts, manifest hash, receipt) run for real.
# Behaviour comes from stub.conf beside it (sourced): MODE and SLEEP (seconds).
#   ok        runs to completion          hold   stops after 5 pairs and waits (SIGTERM cleans up, exit 5)
#   exit2/3/4 fail like the real tool     sigkill  dies mid-run with its files left behind
D=$(dirname "$0")
MODE=ok; SLEEP=0
[ -f "$D/stub.conf" ] && . "$D/stub.conf"
touch "$D/ran"
while [ $# -gt 0 ]; do
  case "$1" in
    --game-data) GD=$2; shift 2;;
    --recipe) R=$2; shift 2;;
    --output) OUT=$2; shift 2;;
    --manifest) M=$2; shift 2;;
    --nice) shift 2;;
    --workers) shift 2;;
    *) echo "result error 1"; exit 1;;
  esac
done
SP=""
trap '[ -n "$SP" ] && kill "$SP" 2>/dev/null; rm -rf "$OUT"; echo "result cancelled"; exit 5' TERM
[ "$MODE" = exit2 ] && { echo "result error 2"; exit 2; }
[ -f "$GD/FXFILES/MaterialLibrary.bin.xen" ] || { echo "result error 2"; exit 2; }
echo "phase read"; echo "phase generate"; echo "phase translate"
mkdir "$OUT" || { echo "result error 2"; exit 2; }
N=$(( $(wc -l < "$R") - 1 ))
echo "progress 0 $N"
i=0
while [ $i -lt $N ]; do
  for ext in vert.spv frag.spv json abi; do
    printf 'x%s%s' "$i" "$ext" > "$OUT/translated_$(printf %016x $i)_0000000000000000.$ext"
  done
  i=$((i+1))
  echo "progress $i $N"
  [ "$SLEEP" != 0 ] && sleep "$SLEEP"
  if [ $i -eq 3 ]; then
    [ "$MODE" = exit3 ] && { rm -rf "$OUT"; echo "result error 3"; exit 3; }
    [ "$MODE" = exit4 ] && { rm -rf "$OUT"; echo "result error 4"; exit 4; }
    [ "$MODE" = sigkill ] && kill -9 $$
  fi
  if [ $i -eq 5 ] && [ "$MODE" = hold ]; then
    # sleep in the background (off our stdout pipe) so the TERM trap runs at once
    sleep 60 >/dev/null 2>&1 &
    SP=$!
    wait $SP
  fi
done
(cd "$OUT" && sha256sum translated_* | awk '{print $2"\t"$1}' | LC_ALL=C sort) > "$M"
SHA=$(sha256sum "$M" | cut -d' ' -f1)
echo "result ok pairs=$N files=$((N*4)) bytes=$((N*4*8)) unavailable=0 manifest_sha256=$SHA"
exit 0
