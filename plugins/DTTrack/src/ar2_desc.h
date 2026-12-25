// From Overwitch res/devices.json (Analog Rytm MKII entry, pid 2888 = 0x0B48).
#pragma once
#include "overwitch.h"
static const struct ow_device_desc AR2_DESC = {
  .pid = 2888,
  .name = "Analog Rytm MKII",
  .version = OW_DEVICE_VERSION_2,
  .inputs = 12,
  .outputs = 12,
  .input_tracks = {
    {"Main L Input", 4, OW_TRACK_CODE_NONE},
    {"Main R Input", 4, OW_TRACK_CODE_NONE},
    {"Main FX L Input", 4, OW_TRACK_CODE_NONE},
    {"Main FX R Input", 4, OW_TRACK_CODE_NONE},
    {"BD Input", 4, OW_TRACK_CODE_NONE},
    {"SD Input", 4, OW_TRACK_CODE_NONE},
    {"RS/CP Input", 4, OW_TRACK_CODE_NONE},
    {"BT Input", 4, OW_TRACK_CODE_NONE},
    {"LT Input", 4, OW_TRACK_CODE_NONE},
    {"MT/HT Input", 4, OW_TRACK_CODE_NONE},
    {"CH/OH Input", 4, OW_TRACK_CODE_NONE},
    {"CY/CB Input", 4, OW_TRACK_CODE_NONE}
  },
  .output_tracks = {
    {"Main L", 4, OW_TRACK_CODE_NONE},
    {"Main R", 4, OW_TRACK_CODE_NONE},
    {"BD", 4, OW_TRACK_CODE_NONE},
    {"SD", 4, OW_TRACK_CODE_NONE},
    {"RS/CP", 4, OW_TRACK_CODE_NONE},
    {"BT", 4, OW_TRACK_CODE_NONE},
    {"LT", 4, OW_TRACK_CODE_NONE},
    {"MT/HT", 4, OW_TRACK_CODE_NONE},
    {"CH/OH", 4, OW_TRACK_CODE_NONE},
    {"CY/CB", 4, OW_TRACK_CODE_NONE},
    {"Input L", 4, OW_TRACK_CODE_NONE},
    {"Input R", 4, OW_TRACK_CODE_NONE}
  },
};
