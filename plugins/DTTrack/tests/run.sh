#!/bin/sh
# Builds and runs DT Track's Mac unit tests (no Digitakt needed).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="$here/../build/tests"
mkdir -p "$out"
for t in test_reader test_sysex test_midi test_notes; do
  extra=""
  [ "$t" = test_midi ] && extra="$here/../src/midi.cpp $here/../src/alsa_dl.cpp"
  c++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
      -I "$here/../src" "$here/$t.cpp" $extra -o "$out/$t"
  echo "== $t"
  "$out/$t"
done
