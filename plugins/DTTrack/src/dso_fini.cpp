// Runs DT Track's static destructors when the MPC unloads the plugin.
//
// The SDK links the MPC binary with `zig c++ -shared`, which does not bring gcc's crtbeginS.o. That
// file is what normally calls __cxa_finalize(&__dso_handle) on dlclose. Without it, every static
// destructor the plugin registers with __cxa_atexit (ours and libc++'s) stays in glibc's exit list
// after the plugin is unloaded, and exit() later jumps into unmapped code. MPC 3.11 ends its process
// on New Project, so that crashed the MPC app (docs/feasibility.md step 16).
//
// Safe to run at dlclose: every thread that a static owns (bridge manager, MPC link, recorder, MIDI
// worker) is joined when the last DT Track instance closes, before the MPC unloads the plugin.
// With a toolchain that does link crtbeginS.o, the second __cxa_finalize finds nothing to do.

#if defined(__linux__)

extern "C" {
extern void* __dso_handle __attribute__((visibility("hidden")));
void __cxa_finalize(void* dso);
}

__attribute__((destructor)) static void dtFinalizeStatics()
{
    __cxa_finalize(&__dso_handle);
}

#endif
