#!/bin/sh
# Lists undefined symbols in the arm64 build that are not provided by the C library.
# build.py does not catch these; dlopen on the MPC would fail.
# Usage: tools/check_undefined.sh [plugin-project]   (default plugins/DTTrack)
P="${1:-plugins/DTTrack}"
SO=$(ls "$(dirname "$0")/../$P"/build/*" - VST - "*/VST/*-arm64.so 2>/dev/null || ls "$P"/build/*" - VST - "*/VST/*-arm64.so)
NM=$(command -v llvm-nm || echo /Library/Developer/CommandLineTools/usr/bin/nm)
"$NM" -D --undefined-only "$SO" | grep -v -E '@GLIBC|@@GLIBC| w ' && { echo "UNDEFINED SYMBOLS ABOVE"; exit 1; } || echo "no unexpected undefined symbols"
# zig links no crtbeginS.o, so nothing calls __cxa_finalize on dlclose unless the plugin does
# (src/dso_fini.cpp). Without it, static destructors outlive the unloaded plugin and the MPC
# app crashes in exit() (MPC 3.11 ends its process on New Project).
if "$NM" -D --undefined-only "$SO" | grep -q ' __cxa_atexit@'; then
  "$NM" -D --undefined-only "$SO" | grep -q ' __cxa_finalize@' \
    && echo "static destructors are finalized on dlclose" \
    || { echo "__cxa_atexit without __cxa_finalize: static destructors survive dlclose"; exit 1; }
fi
