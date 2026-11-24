#!/bin/sh
# Builds and runs DT Track's Mac unit tests (no Digitakt needed).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="$here/../build/tests"
mkdir -p "$out"
c++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I "$here/../src" "$here/test_reader.cpp" -o "$out/test_reader"
"$out/test_reader"
