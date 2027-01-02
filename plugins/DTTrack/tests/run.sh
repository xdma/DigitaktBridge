#!/bin/sh
# Builds and runs DT Track's Mac unit tests (no Digitakt needed): all of them, or those named (run.sh test_cc test_midi).
set -e
python3 "$(cd "$(dirname "$0")" && pwd)/../../../tools/embed_companion.py" --check
here="$(cd "$(dirname "$0")" && pwd)"
out="$here/../build/tests"
mkdir -p "$out"
[ $# -gt 0 ] || set -- test_wav test_drives test_take_mix test_shared_switch test_recorder test_engine test_device test_units test_sources test_volume_link test_status test_reader test_sysex test_midi test_notes test_cc test_mpc_link test_plugin
for t in "$@"; do
  extra=""
  [ "$t" = test_midi ] && extra="$here/../src/midi.cpp $here/../src/alsa_dl.cpp"
  [ "$t" = test_recorder ] && extra="$here/../src/recorder.cpp"
  [ "$t" = test_mpc_link ] && extra="$here/../src/mpc_link.cpp $here/../src/companion.cpp $here/../src/bridge.cpp $here/../src/alsa_dl.cpp"
  # The generated engine, with Overwitch's own warnings off.
  [ "$t" = test_engine ] && extra="$here/../src/ow_engine.cpp -w -DDTB_ENGINE_TEST -I $here/fake_usb -include $here/fake_usb/mac.h"
  [ "$t" = test_plugin ] && extra="$here/../src/DTTrack.cpp $here/../src/bridge.cpp $here/../src/recorder.cpp $here/../src/mpc_link.cpp $here/../src/companion.cpp $here/../src/alsa_dl.cpp -I $here/../../../deps/mpc-plugin-sdk/framework"
  c++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
      -I "$here/../src" "$here/$t.cpp" $extra -o "$out/$t"
  echo "== $t"
  "$out/$t"
done
