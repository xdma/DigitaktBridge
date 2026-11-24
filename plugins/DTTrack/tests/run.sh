#!/bin/sh
# Builds and runs DT Track's Mac unit tests (no Digitakt needed).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="$here/../build/tests"
mkdir -p "$out"
for t in test_reader test_sysex; do
  c++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
      -I "$here/../src" "$here/$t.cpp" -o "$out/$t"
  echo "== $t"
  "$out/$t"
done
