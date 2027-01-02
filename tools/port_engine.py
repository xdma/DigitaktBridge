#!/usr/bin/env python3
"""Port Overwitch's engine.c/engine.h (MIT) to C++ for the MPC plugin build.

The SDK build compiles only src/*.cpp as C++17, so the C engine needs small changes:
casts from void*, a field named `private`, the hotplug code (unused, needs GPL overwitch.c),
and the MIDI-preserving USB setup (do not detach the kernel MIDI driver or reset the
configuration when configuration 1 is already active). Overbridge 3 (Tonverk) also gets port_v3()'s.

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
    # Overbridge 3: the clock delay line is the engine's own (port_v3()).
    h = sub(h, "  int v3_streaming_started;\n", """  int v3_streaming_started;
  //MPC plugin change: these were static variables, shared by every engine.
  uint16_t v3_clock_fifo[256];
  uint8_t v3_fifo_head;
  uint8_t v3_fifo_tail;
""")
    return h


def port_v3(c):
    """Overbridge 3 in a process that must not crash and may run two engines."""
    # One delay line per engine. Only its USB thread touches it, so it needs no lock.
    c = sub(c, """/* Clock reflection delay line for V3 synchronization. */
static uint16_t v3_clock_fifo[256];
static uint8_t v3_fifo_head = 0;
static uint8_t v3_fifo_tail = 0;
static pthread_mutex_t v3_fifo_lock = PTHREAD_MUTEX_INITIALIZER;
""", "")
    c = re.sub(r"(?m)^\s*pthread_mutex_(?:un)?lock \(&v3_fifo_lock\);\n", "", c)
    c = re.sub(r"\bv3_(clock_fifo|fifo_head|fifo_tail)\b", r"engine->v3_\1", c)

    # Count the transfers in flight, as version 1 does. Upstream waits for one event and then frees them all.
    for d, name in (("in", "IN"), ("out", "OUT")):
        c = sub(c, """      int err = libusb_submit_transfer (engine->usb.xfr_audio_%s_q[i]);
      if (err)
	{
""" % d, """      int err = libusb_submit_transfer (engine->usb.xfr_audio_%s_q[i]);
      if (!err)
	engine->usb.xfrs_in_flight++;	//MPC plugin change
      else
	{
""" % d)
        c = sub(c, """cb_xfr_audio_%s_v3 (struct libusb_transfer *xfr)
{
  struct ow_engine *engine = (struct ow_engine *) xfr->user_data;
""" % d, """cb_xfr_audio_%s_v3 (struct libusb_transfer *xfr)
{
  struct ow_engine *engine = (struct ow_engine *) xfr->user_data;
  engine->usb.xfrs_in_flight--;	//MPC plugin change
""" % d)
    c = sub(c, """      int err = libusb_submit_transfer (xfr);
      if (err)
	{
	  error_print ("o2h (v3)""", """      int err = libusb_submit_transfer (xfr);
      if (!err)
	engine->usb.xfrs_in_flight++;	//MPC plugin change
      else
	{
	  error_print ("o2h (v3)""")
    c = sub(c, """      const int err = libusb_submit_transfer (xfr);

      if (err)
	{
	  error_print ("h2o (v3)""", """      const int err = libusb_submit_transfer (xfr);

      if (!err)
	engine->usb.xfrs_in_flight++;	//MPC plugin change
      else
	{
	  error_print ("h2o (v3)""")
    c = sub(c, """//Overbridge 1 streams start later as""", """//MPC plugin change: cancel what is queued and let every callback run before the transfers are freed.
static void
stop_v3 (struct ow_engine *engine)
{
  struct timeval tv = { 0, 100000 };

  for (int i = 0; i < OB3_TRANSFERS; i++)
    {
      libusb_cancel_transfer (engine->usb.xfr_audio_in_q[i]);
      libusb_cancel_transfer (engine->usb.xfr_audio_out_q[i]);
    }

  for (int i = 0; i < 10 && engine->usb.xfrs_in_flight > 0; i++)
    libusb_handle_events_timeout_completed (engine->usb.context, &tv, NULL);

  if (engine->usb.xfrs_in_flight > 0)
    error_print ("%d USB transfers could not be cancelled", engine->usb.xfrs_in_flight);
}

//Overbridge 1 streams start later as""")
    c = sub(c, """  .prepare = prepare_v3,
  .start = NULL,
  .stop = stop_v2_v3,""", """  .prepare = prepare_v3,
  .start = NULL,
  .stop = stop_v3,""")
    # Transfers still queued after that belong to libusb until the device is closed: free them after it.
    free_loop = """  for (int i = 0; i < OB3_TRANSFERS; i++)
    {
      if (engine->usb.xfr_audio_in_q[i])
	libusb_free_transfer (engine->usb.xfr_audio_in_q[i]);
      if (engine->usb.xfr_audio_out_q[i])
	libusb_free_transfer (engine->usb.xfr_audio_out_q[i]);
      engine->usb.xfr_audio_in_q[i] = NULL;
      engine->usb.xfr_audio_out_q[i] = NULL;
    }

"""
    i = c.index("usb_shutdown_v3 (struct ow_engine *engine)\n{")
    j = c.index("\n}\n", i)
    f = sub(c[i:j], free_loop, "")
    close = "    libusb_close (engine->usb.device_handle);\n"
    f = sub(f, close, close + "  //MPC plugin change: after closing, not before.\n" + free_loop)
    c = c[:i] + f + c[j:]

    # A device that does not answer must not hold up the thread that runs the other devices.
    c = sub(c, "request, 0, 0, dst, len, 0);", "request, 0, 0, dst, len, 1000);")
    return c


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
    c = re.sub(r"(engine->usb\.xfr_audio_(?:in|out)_data_q\[i\] =\s*)malloc", r"\1(uint8_t *) malloc", c)
    c = re.sub(r"(engine->(?:h2o_transfer|o2h_transfer|h2o_resampler)_buf = )malloc", r"\1(float *) malloc", c)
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
    c = port_v3(c)
    c = sub(c, "ret = ow_engine_init_mem_v3 (engine, blocks_per_transfer);",
            "ret = (ow_err_t) ow_engine_init_mem_v3 (engine, blocks_per_transfer);")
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
    guard_on = "#if defined(__linux__) || defined(DTB_ENGINE_TEST)   // (the Mac test: tests/test_engine.cpp)\n"
    guard_off = "\n#endif // __linux__\n"
    open(os.path.join(DST, "ow_engine.h"), "w").write(banner % "engine.h" + port_header(h))
    open(os.path.join(DST, "ow_engine.cpp"), "w").write(
        banner % "engine.c" + guard_on + port_source(c) + guard_off)
    print("wrote ow_engine.h, ow_engine.cpp")


if __name__ == "__main__":
    main()
