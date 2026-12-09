#!/bin/bash
# Host check of the refresh reading -> vblanks per game frame (refresh_vblanks_test.cpp): refresh_known and
# game_vblanks are taken out of loop_label_inline.inc as they are, so the test runs the shipped code.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/../loop_label_inline.inc"
awk '/^static double refresh_known\(/,/^}/; /^static uint64_t game_vblanks\(/,/^}/' "$SRC" > /tmp/refresh_vblanks_fns.inc
grep -q "refresh_known" /tmp/refresh_vblanks_fns.inc && grep -q "game_vblanks" /tmp/refresh_vblanks_fns.inc ||
  { echo "refresh_known / game_vblanks not found in $SRC"; exit 1; }
${CXX:-g++} -std=c++17 -O1 -Wall -o /tmp/refresh_vblanks_test "$HERE/refresh_vblanks_test.cpp"
/tmp/refresh_vblanks_test
