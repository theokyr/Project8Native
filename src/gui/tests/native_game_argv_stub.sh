#!/bin/sh
for a in "$@"; do printf "%s\n" "$a"; done > "$(dirname "$0")/game-argv.out"
