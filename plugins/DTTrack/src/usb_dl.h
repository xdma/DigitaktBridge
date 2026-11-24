#pragma once
#include <stddef.h>

// Loads libusb-1.0.so.0 and resolves every function the engine uses.
// Linux only. Returns false and fills err when the library or a symbol is missing.
bool usb_dl_load(char* err, size_t errLen);
