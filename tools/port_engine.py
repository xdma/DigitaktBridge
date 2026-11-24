#!/usr/bin/env python3
"""Port Overwitch's engine.c/engine.h (MIT) to C++ for the MPC plugin build.

The SDK build compiles only src/*.cpp as C++17, so the C engine needs small changes:
casts from void*, a field named `private`, the hotplug code (unused, needs GPL overwitch.c),
and the MIDI-preserving USB setup (do not detach the kernel MIDI driver or reset the
configuration when configuration 1 is already active).

Usage: python3 tools/port_engine.py   (from the repository root)
Reads third_party/overwitch/engine.{c,h}, writes plugins/DTTrack/src/ow_engine.{cpp,h}.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "third_party", "overwitch")
DST = os.path.join(ROOT, "plugins", "DTTrack", "src")


def sub(text, old, new, count=1):
    n = text.count(old)
    if n < count:
        sys.exit("pattern not found %d time(s): %r" % (count, old))
    return text.replace(old, new)


def port_header(h):
    h = sub(h, "uint8_t private[OB2_PRIVATE_LEN];", "uint8_t priv[OB2_PRIVATE_LEN];")
    h = sub(h, '#include "utils.h"', '#include "ow_utils.h"')
    return h


def port_source(c):
    c = sub(c, '#include "engine.h"', '#include "ow_engine.h"')
    # void* -> typed pointer
    c = sub(c, "struct ow_engine *engine = xfr->user_data;",
            "struct ow_engine *engine = (struct ow_engine *) xfr->user_data;")
    c = sub(c, "prepare_cycle_in_v2 (xfr->user_data);",
            "prepare_cycle_in_v2 ((struct ow_engine *) xfr->user_data);")
    c = sub(c, "set_usb_output_data_blks_v2 (xfr->user_data);",
            "set_usb_output_data_blks_v2 ((struct ow_engine *) xfr->user_data);")
    c = sub(c, "prepare_cycle_out_v2 (xfr->user_data);",
            "prepare_cycle_out_v2 ((struct ow_engine *) xfr->user_data);")
    c = sub(c, "struct ow_engine *engine = data;", "struct ow_engine *engine = (struct ow_engine *) data;")
    c = sub(c, "engine = malloc (sizeof (struct ow_engine));",
            "engine = (struct ow_engine *) calloc (1, sizeof (struct ow_engine));")
    c = sub(c, "(void *) engine->o2h_transfer_buf, size);", "(const char *) engine->o2h_transfer_buf, size);")
    c = sub(c, "(void *) engine->h2o_transfer_buf, size);", "(char *) engine->h2o_transfer_buf, size);")
    c = sub(c, "(void *) engine->h2o_resampler_buf, bytes);", "(char *) engine->h2o_resampler_buf, bytes);")
    c = sub(c, "buf = calloc (engine->blocks_per_transfer, blk_len);",
            "buf = (uint8_t *) calloc (engine->blocks_per_transfer, blk_len);")
    for f in ("h2o_transfer_buf", "o2h_transfer_buf"):
        c = sub(c, "engine->%s = calloc (1, " % f, "engine->%s = (float *) calloc (1, " % f)
    c = sub(c, "engine->h2o_resampler_buf = calloc (1, ", "engine->h2o_resampler_buf = (float *) calloc (1, ")
    c = sub(c, "engine->usb.xfr_control_out_data = malloc (", "engine->usb.xfr_control_out_data = (uint8_t *) malloc (")
    c = sub(c, "engine->usb.xfr_control_in_data = malloc (", "engine->usb.xfr_control_in_data = (uint8_t *) malloc (")
    c = re.sub(r"(engine->usb\.xfr_audio_(?:in|out)_data =\s*)calloc", r"\1(uint8_t *) calloc", c)
    c = sub(c, "ret = ow_engine_init_mem_v2 (engine, blocks_per_transfer);",
            "ret = (ow_err_t) ow_engine_init_mem_v2 (engine, blocks_per_transfer);")
    c = sub(c, "ret = ow_engine_init_mem_v1 (engine, blocks_per_transfer);",
            "ret = (ow_err_t) ow_engine_init_mem_v1 (engine, blocks_per_transfer);")
    # C `inline` definitions are external in C99 here; in C++ they would not be emitted.
    c = re.sub(r"(?m)^inline ", "", c)
    # wrong-typed field in struct, renamed in the header
    c = c.replace("->private", "->priv").replace(".private", ".priv")

    # Drop the hotplug code (from its callback to the end of the file).
    i = c.find("static int\now_hotplug_callback")
    if i < 0:
        sys.exit("hotplug callback not found")
    c = c[:i] + "// Hotplug code removed for the MPC plugin (tools/port_engine.py).\n"

    # Keep the kernel MIDI driver: only detach and reset the configuration when needed.
    old = """  libusb_detach_kernel_driver (engine->usb.device_handle,
			       OB2_USB_CONTROL_INTERFACE);
  libusb_detach_kernel_driver (engine->usb.device_handle,
			       OB2_USB_MIDI_INTERFACE);

  err = libusb_set_configuration (engine->usb.device_handle,
				  OBX_USB_CONFIGURATION);
  if (LIBUSB_SUCCESS != err)"""
    new = """  //MPC plugin change: the MPC uses the device's MIDI through the kernel
  //driver, so keep it attached when the configuration is already right.
  int active_config = -1;
  err = libusb_get_configuration (engine->usb.device_handle, &active_config);
  if (err != LIBUSB_SUCCESS || active_config != OBX_USB_CONFIGURATION)
    {
      libusb_detach_kernel_driver (engine->usb.device_handle,
				   OB2_USB_CONTROL_INTERFACE);
      libusb_detach_kernel_driver (engine->usb.device_handle,
				   OB2_USB_MIDI_INTERFACE);
      err = libusb_set_configuration (engine->usb.device_handle,
				      OBX_USB_CONFIGURATION);
    }
  if (LIBUSB_SUCCESS != err)"""
    c = sub(c, old, new)
    return c


def main():
    h = open(os.path.join(SRC, "engine.h")).read()
    c = open(os.path.join(SRC, "engine.c")).read()
    banner = ("// GENERATED by tools/port_engine.py from Overwitch's %s (MIT licence,\n"
              "// header below). Do not edit by hand; change the script instead.\n")
    guard_on = "#if defined(__linux__)\n"
    guard_off = "\n#endif // __linux__\n"
    open(os.path.join(DST, "ow_engine.h"), "w").write(banner % "engine.h" + port_header(h))
    open(os.path.join(DST, "ow_engine.cpp"), "w").write(
        banner % "engine.c" + guard_on + port_source(c) + guard_off)
    print("wrote ow_engine.h, ow_engine.cpp")


if __name__ == "__main__":
    main()
