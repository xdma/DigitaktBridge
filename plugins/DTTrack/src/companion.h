// companion.h - installs DT Track's companion files on the MPC: the Lua script that mpc_link.h talks to
// (MPC Documents/Devices/DT Track/) and the diagnostics launcher (MPC Documents/Launchers/). They are
// embedded in the library (companion_files.h, made by tools/embed_companion.py) and written to the
// internal drive when missing or different. The MPC reads scripts when it starts and when the
// Unverified Controller Scripts enhancement is switched on; launchers each time the mode menu opens.
//
// Link thread only (reads /proc/mounts, writes files).
#pragma once

#include <string>

namespace dtb::companion {

// <internal drive>/MPC Documents, or "" if there is none (the Mac, a model whose internal drive
// drives.h does not know).
std::string documentsDir();
// Where BUILD's script saves the template track.
std::string templatePath();
// Writes the files that are missing or differ. Returns how many it wrote (-1: no internal drive).
int install();

} // namespace dtb::companion
