// Replacement for Overwitch's src/utils.h: same logging macros, no json-glib.
#pragma once
#include <stdio.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>  // upstream gets it through glib

#define USEC_PER_SEC 1.0e6
#define SEC_PER_USEC 1.0e-6

#define debug_print(level, format, ...) { \
  if (level <= debug_level) \
    { \
      fprintf(stderr, "DEBUG:" __FILE__ ":%d:%s: " format "\n", __LINE__, __FUNCTION__, ## __VA_ARGS__); \
    } \
}

#define error_print(format, ...) { \
  fprintf(stderr, "ERROR:" __FILE__ ":%d:%s: " format "\n", __LINE__, __FUNCTION__, ## __VA_ARGS__); \
}

extern int debug_level;
