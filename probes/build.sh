#!/bin/sh
# Builds the on-device test programs (aarch64 Linux) into build/:
#   dtrec  - raw Overbridge capture to a 42-channel WAV
#   dthost - real-time VST2 host that runs DT Track outside the MPC app
#   dtmidi - MIDI and SysEx to the Digitakt II through the plugin's own ALSA code
#
# Usage: probes/build.sh [mpc-ip]   (from the repository root)
# The MPC IP is needed only the first time, to copy its libusb for linking.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/sysroot

ZIG=${ZIG:-$(command -v zig || find deps/mpc-plugin-sdk/.sdk-tools/zigenv -name zig -type f -perm +111 2>/dev/null | head -n 1)}
[ -n "$ZIG" ] || { echo "zig not found: run deps/mpc-plugin-sdk/tools/build.py once, or set ZIG"; exit 1; }

if [ ! -f build/sysroot/libusb-1.0.so ]; then
  [ -n "$1" ] || { echo "first run: pass the MPC IP to fetch its libusb (probes/build.sh 192.168.x.y)"; exit 1; }
  ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o BatchMode=yes \
    "root@$1" 'cat /usr/lib/libusb-1.0.so.0.4.0' > build/sysroot/libusb-1.0.so
fi

"$ZIG" cc -target aarch64-linux-gnu.2.31 -mcpu=cortex_a55 -O2 -std=gnu11 \
  -Ishim -Ithird_party/overwitch -Iprobes/dtrec \
  probes/dtrec/dtrec.c third_party/overwitch/engine.c \
  -Lbuild/sysroot -lusb-1.0 -lpthread -o build/dtrec

"$ZIG" c++ -std=c++17 -O2 -target aarch64-linux-gnu.2.31 -mcpu=cortex_a55 \
  -Ideps/mpc-plugin-sdk/framework probes/dthost/dthost.cpp -ldl -lpthread -o build/dthost

"$ZIG" c++ -std=c++17 -O2 -target aarch64-linux-gnu.2.31 -mcpu=cortex_a55 \
  -Iplugins/DTTrack/src probes/dtmidi/dtmidi.cpp plugins/DTTrack/src/alsa_dl.cpp -ldl -o build/dtmidi

echo "built build/dtrec build/dthost build/dtmidi"
