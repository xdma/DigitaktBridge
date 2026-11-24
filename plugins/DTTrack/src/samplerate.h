// Minimal stand-in for libsamplerate. engine.c uses src_simple only on the
// host-to-device path, which the probes never enable.
#pragma once
typedef struct {
  const float *data_in;
  float *data_out;
  long input_frames, output_frames;
  long input_frames_used, output_frames_gen;
  int end_of_input;
  double src_ratio;
} SRC_DATA;
enum { SRC_SINC_FASTEST = 2 };
int src_simple (SRC_DATA *data, int converter_type, int channels);
const char *src_strerror (int error);
