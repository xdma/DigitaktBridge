#!/bin/sh
# Lists undefined symbols in the arm64 build that are not provided by the C library.
# build.py does not catch these; dlopen on the MPC would fail.
SO="$(dirname "$0")/../plugins/DTTrack/build/Shostak - VST - DT Track/VST/dt-track-arm64.so"
NM=$(command -v llvm-nm || echo /Library/Developer/CommandLineTools/usr/bin/nm)
"$NM" -D --undefined-only "$SO" | grep -v -E '@GLIBC|@@GLIBC| w ' && { echo "UNDEFINED SYMBOLS ABOVE"; exit 1; } || echo "no unexpected undefined symbols"
