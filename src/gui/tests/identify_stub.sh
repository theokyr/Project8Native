#!/bin/sh
# Test stand-in for thps_p8_identify: speaks the real tool's argv and stdout
# contract (`--identify_disc=PATH [--extract_to=DIR] --json`, one JSON object,
# `PROGRESS <fraction> <done> <total>` lines while extracting) without ever reading
# a disc. The verdict comes from the image's FILE NAME, so one fixture directory
# can hold one of each:
#   *exact*      EXACT                       *wrong*    SAME_TITLE_WRONG_BUILD
#   *notgame*    NOT_THIS_GAME               *ioerr*    IO_ERROR (exit 1)
#   anything else NOT_A_DISC (exit 1)
# `slow` in the name makes the check take SLEEP seconds (default 2). Behaviour
# also comes from identify.conf beside it (sourced):
#   BYTES        the disc size it reports (default 100000000)
#   COPY_SLEEP   seconds between the 20 progress lines (default 0.05)
#   COPY_MODE    ok | hold (stop after 8 lines and wait) | fail (exit 2 after 5)
#   NATIVE_DATA  1: also write DATA/FXFILES/MaterialLibrary.bin.xen
D=$(dirname "$0")
BYTES=100000000; COPY_SLEEP=0.05; COPY_MODE=ok; SLEEP=2; NATIVE_DATA=0
[ -f "$D/identify.conf" ] && . "$D/identify.conf"
touch "$D/identify.ran"
IMG=""; OUT=""
for a in "$@"; do
  case "$a" in
    --identify_disc=*) IMG=${a#--identify_disc=};;
    --extract_to=*) OUT=${a#--extract_to=};;
  esac
done
NAME=$(basename "$IMG")
SP=""
trap '[ -n "$SP" ] && kill "$SP" 2>/dev/null; exit 5' TERM
verdict() { printf '{\n  "verdict": "%s",\n  "bytes": %s\n}\n' "$1" "$BYTES"; }
case "$NAME" in
  *exact*) V=EXACT; RC=0;;
  *wrong*) V=SAME_TITLE_WRONG_BUILD; RC=1;;
  *notgame*) V=NOT_THIS_GAME; RC=1;;
  *ioerr*) V=IO_ERROR; RC=1;;
  *) V=NOT_A_DISC; RC=1;;
esac
if [ -z "$OUT" ]; then
  case "$NAME" in *slow*) sleep "$SLEEP" & SP=$!; wait $SP; SP="";; esac
  verdict "$V"
  exit $RC
fi
[ "$V" = EXACT ] || { verdict "$V"; exit $RC; }
mkdir -p "$OUT" || exit 2
printf 'synthetic xex\n' > "$OUT/default.xex"
[ "$NATIVE_DATA" = 1 ] && { mkdir -p "$OUT/DATA/FXFILES"; printf 'synthetic material library\n' > "$OUT/DATA/FXFILES/MaterialLibrary.bin.xen"; }
i=0
while [ $i -le 20 ]; do
  DONE=$(( BYTES / 20 * i ))
  FRAC=$(awk "BEGIN { printf \"%.4f\", $i / 20 }")
  echo "PROGRESS $FRAC $DONE $BYTES"
  [ "$COPY_MODE" = fail ] && [ $i -eq 5 ] && exit 2
  if [ "$COPY_MODE" = hold ] && [ $i -eq 8 ]; then
    sleep 60 >/dev/null 2>&1 &
    SP=$!
    wait $SP
  fi
  i=$((i+1))
  sleep "$COPY_SLEEP"
done
verdict EXACT
exit 0
