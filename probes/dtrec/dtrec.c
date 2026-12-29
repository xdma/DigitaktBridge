// dtrec: feasibility probe. Records every Overbridge output channel of a
// Digitakt II (or a first Digitakt or Digitone) for N seconds, using Overwitch's engine, and writes one
// multichannel float WAV at 48 kHz. Also reports the stream rate measured
// against the wall clock, the size of each delivery, the longest wait between two, frames that
// are zero on every channel, and the process CPU use.
//
// Usage: dtrec [seconds] [out.wav] [number]
// "-" as out.wav: measure only, write no file.
// It lists the devices it finds; number picks one of them (default 1). Two
// copies with numbers 1 and 2 measure two streams at once.
//
// Runs as a stand-alone program next to the MPC app; it is not a plugin.
// Licence: GPL-3.0-or-later (links Overwitch code).

#define _GNU_SOURCE
#include <libusb.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "engine.h"
#include "dt2_desc.h"
#include "dt1_desc.h"
#include "dn1_desc.h"

int debug_level = 0;

// The device with this USB product id, or NULL.
static const struct ow_device_desc *
desc_of (int pid)
{
  return pid == DT2_DESC.pid ? &DT2_DESC : pid == DT1_DESC.pid ? &DT1_DESC : pid == DN1_DESC.pid ? &DN1_DESC : NULL;
}

// --- Pieces of Overwitch's overwitch.c / libsamplerate the engine links to ---

void
ow_set_thread_rt_priority (pthread_t thread, int p)
{
  struct sched_param param = {.sched_priority = p };
  pthread_setschedparam (thread, SCHED_FIFO, &param);
}

size_t
ow_get_frame_size_from_desc_tracks (unsigned int tracks,
				    const struct ow_device_track *track)
{
  size_t s = 0;
  for (unsigned int i = 0; i < tracks; i++)
    s += track[i].size;
  return s;
}

// Used only by the engine's hotplug loop, which the probe does not run.
int
ow_get_device_from_device_attrs (int id, uint8_t bus, uint8_t address,
				 struct ow_device **device)
{
  (void) id; (void) bus; (void) address; (void) device;
  return 1;
}

int
src_simple (SRC_DATA *d, int t, int c)
{
  (void) d; (void) t; (void) c;
  return 1;
}

const char *
src_strerror (int e)
{
  (void) e;
  return "libsamplerate not linked";
}

// --- Capture buffer ---

static float *cap;		// interleaved, desc.outputs channels
static size_t cap_frames_max, cap_frames;
static int channels;
static struct ow_engine *engine;
static int seconds = 8;

static double
now_s (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static double t_first = -1, t_last, max_wait;
static size_t calls, min_call = (size_t) - 1, max_call;

static size_t
w_space (void *d)
{
  (void) d;
  return 1 << 30;
}

static size_t
r_space (void *d)
{
  (void) d;
  return 0;
}

static size_t
w_write (void *d, const char *buf, size_t size)
{
  (void) d;
  size_t frames = size / (channels * sizeof (float));
  double t = now_s ();
  if (t_first < 0)
    t_first = t_last = t;
  if (t - t_last > max_wait)
    max_wait = t - t_last;
  t_last = t;
  calls++;
  if (frames < min_call)
    min_call = frames;
  if (frames > max_call)
    max_call = frames;
  size_t n = frames;
  if (cap_frames + n > cap_frames_max)
    n = cap_frames_max - cap_frames;
  memcpy (cap + cap_frames * channels, buf, n * channels * sizeof (float));
  cap_frames += n;
  return size;
}

static void *
stopper (void *d)
{
  (void) d;
  sleep (seconds);
  ow_engine_stop (engine);
  return NULL;
}

// --- WAV writer (IEEE float, WAVE_FORMAT_EXTENSIBLE not needed for readers we use) ---

static void
put32 (FILE *f, uint32_t v)
{
  fwrite (&v, 4, 1, f);
}

static void
put16 (FILE *f, uint16_t v)
{
  fwrite (&v, 2, 1, f);
}

static int
write_wav (const char *path)
{
  FILE *f = fopen (path, "wb");
  if (!f)
    return -1;
  uint32_t data = (uint32_t) (cap_frames * channels * 4);
  fwrite ("RIFF", 1, 4, f);
  put32 (f, 36 + data);
  fwrite ("WAVEfmt ", 1, 8, f);
  put32 (f, 16);
  put16 (f, 3);			// IEEE float
  put16 (f, channels);
  put32 (f, 48000);
  put32 (f, 48000 * channels * 4);
  put16 (f, channels * 4);
  put16 (f, 32);
  fwrite ("data", 1, 4, f);
  put32 (f, data);
  fwrite (cap, 4, cap_frames * channels, f);
  fclose (f);
  return 0;
}

int
main (int argc, char **argv)
{
  setvbuf (stdout, NULL, _IONBF, 0);
  const char *out = "dtrec.wav";
  int want = 1;
  if (argc > 1)
    seconds = atoi (argv[1]);
  if (argc > 2)
    out = argv[2];
  if (argc > 3)
    want = atoi (argv[3]);
  if (getenv ("DTREC_DEBUG"))
    debug_level = atoi (getenv ("DTREC_DEBUG"));

  // Find the wanted one of the known devices by VID/PID.
  struct ow_device dev;
  memset (&dev, 0, sizeof dev);
  dev.desc = DT2_DESC;
  libusb_context *lc;
  if (libusb_init (&lc))
    {
      fprintf (stderr, "libusb_init failed\n");
      return 1;
    }
  libusb_device **list;
  ssize_t n = libusb_get_device_list (lc, &list);
  int found = 0, seen = 0;
  for (ssize_t i = 0; i < n; i++)
    {
      struct libusb_device_descriptor dd;
      libusb_get_device_descriptor (list[i], &dd);
      const struct ow_device_desc *desc = dd.idVendor == 0x1935 ? desc_of (dd.idProduct) : NULL;
      if (desc)
	{
	  int bus = libusb_get_bus_number (list[i]);
	  int address = libusb_get_device_address (list[i]);
	  seen++;
	  printf ("%d: %s at bus %03d address %03d\n", seen, desc->name, bus, address);
	  if (seen != want)
	    continue;
	  dev.desc = *desc;
	  dev.vid = dd.idVendor;
	  dev.pid = dd.idProduct;
	  dev.bus = bus;
	  dev.address = address;
	  found = 1;
	}
    }
  libusb_free_device_list (list, 1);
  libusb_exit (lc);
  if (!found && seen)
    {
      fprintf (stderr, "There is no device number %d\n", want);
      return 1;
    }
  if (!found)
    {
      fprintf (stderr, "No Digitakt II (1935:%04x), Digitakt (1935:%04x) or Digitone (1935:%04x). "
	       "Is USB CONFIG = Overbridge?\n", DT2_DESC.pid, DT1_DESC.pid, DN1_DESC.pid);
      return 1;
    }
  printf ("recording %s at bus %03d address %03d\n", dev.desc.name, dev.bus, dev.address);

  // The engine takes ownership of the device and frees it in ow_engine_destroy.
  struct ow_device *heapdev = malloc (sizeof dev);
  *heapdev = dev;
  ow_err_t err = ow_engine_init_from_device (&engine, heapdev, 0, OW_DEFAULT_XFR_TIMEOUT);
  if (err)
    {
      fprintf (stderr, "engine init: %s\n", ow_get_err_str (err));
      return 1;
    }
  channels = dev.desc.outputs;
  printf ("engine: %u blocks/transfer, %u frames/block, %d channels\n",
	  ow_engine_get_blocks_per_transfer (engine),
	  ow_engine_get_frames_per_block (engine), channels);

  cap_frames_max = (size_t) (seconds + 2) * 48000;
  cap = calloc (cap_frames_max * channels, sizeof (float));

  struct ow_context ctx;
  memset (&ctx, 0, sizeof ctx);
  ctx.write_space = w_space;
  ctx.write = w_write;
  ctx.read_space = r_space;
  ctx.o2h_audio = cap;		// opaque to the engine; must be non-NULL
  ctx.options = OW_ENGINE_OPTION_O2H_AUDIO;

  struct timespec c0, c1;
  clock_gettime (CLOCK_PROCESS_CPUTIME_ID, &c0);
  double w0 = now_s ();

  err = ow_engine_start (engine, &ctx);
  if (err)
    {
      fprintf (stderr, "engine start: %s\n", ow_get_err_str (err));
      ow_engine_destroy (engine);
      return 1;
    }
  pthread_t st;
  pthread_create (&st, NULL, stopper, NULL);
  ow_engine_wait (engine);
  pthread_join (st, NULL);

  clock_gettime (CLOCK_PROCESS_CPUTIME_ID, &c1);
  double w1 = now_s ();
  double cpu = (c1.tv_sec - c0.tv_sec) + (c1.tv_nsec - c0.tv_nsec) * 1e-9;

  double span = t_last - t_first;
  printf ("captured %zu frames in %zu deliveries (%zu..%zu frames each)\n",
	  cap_frames, calls, min_call, max_call);
  if (span > 0)
    printf ("measured rate: %.1f Hz over %.3f s of stream\n",
	    (cap_frames - max_call) / span, span);
  printf ("longest wait between deliveries: %.2f ms\n", max_wait * 1e3);
  size_t zero = 0, run = 0, longest = 0, longest_at = 0;
  for (size_t i = 0; i < cap_frames; i++)
    {
      int c = 0;
      while (c < channels && cap[i * channels + c] == 0.0f)
	c++;
      run = c == channels ? run + 1 : 0;
      zero += c == channels;
      if (run > longest)
	{
	  longest = run;
	  longest_at = i + 1 - run;
	}
    }
  printf ("frames zero on every channel: %zu, longest run %zu at frame %zu\n", zero, longest, longest_at);
  printf ("process CPU: %.3f s over %.3f s wall = %.1f%% of one core\n",
	  cpu, w1 - w0, 100.0 * cpu / (w1 - w0));

  // Peak per channel.
  for (int c = 0; c < channels; c++)
    {
      float pk = 0;
      double sq = 0;
      for (size_t i = 0; i < cap_frames; i++)
	{
	  float x = cap[i * channels + c];
	  if (x < 0)
	    x = -x;
	  if (x > pk)
	    pk = x;
	  sq += (double) x *x;
	}
      printf ("  %2d %-16s peak %.4f rms %.4f\n", c,
	      dev.desc.output_tracks[c].name, pk,
	      cap_frames ? __builtin_sqrt (sq / cap_frames) : 0.0);
    }

  ow_engine_destroy (engine);
  if (!strcmp (out, "-"))
    return 0;
  if (write_wav (out))
    {
      fprintf (stderr, "cannot write %s\n", out);
      return 1;
    }
  printf ("wrote %s\n", out);
  return 0;
}
