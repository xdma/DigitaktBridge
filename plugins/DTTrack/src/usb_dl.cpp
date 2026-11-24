// usb_dl.cpp - loads the MPC's own libusb-1.0 at run time with dlopen.
//
// The SDK build links nothing but the C library, so the libusb functions the
// Overwitch engine calls are defined here as thin forwarders to the real ones.
// They are hidden symbols inside this plugin (-fvisibility=hidden plus the
// export map), so they never clash with a libusb the MPC itself has loaded.
//
// usb_dl_load() must succeed before any engine call; it resolves every symbol
// up front so a missing one is reported once instead of crashing later.

#if defined(__linux__)

#include <dlfcn.h>
#include <stdio.h>
#include <sys/time.h>
#include "libusb.h"
#include "usb_dl.h"

namespace {

void* g_lib = nullptr;

#define DTB_USB_FUNCS(X) \
    X(struct libusb_transfer*, libusb_alloc_transfer, (int a), (a)) \
    X(int, libusb_attach_kernel_driver, (libusb_device_handle* h, int i), (h, i)) \
    X(int, libusb_cancel_transfer, (struct libusb_transfer* t), (t)) \
    X(int, libusb_claim_interface, (libusb_device_handle* h, int i), (h, i)) \
    X(int, libusb_clear_halt, (libusb_device_handle* h, unsigned char e), (h, e)) \
    X(void, libusb_close, (libusb_device_handle* h), (h)) \
    X(int, libusb_control_transfer, (libusb_device_handle* h, uint8_t rt, uint8_t r, uint16_t v, uint16_t i, unsigned char* d, uint16_t l, unsigned int to), (h, rt, r, v, i, d, l, to)) \
    X(int, libusb_detach_kernel_driver, (libusb_device_handle* h, int i), (h, i)) \
    X(const char*, libusb_error_name, (int e), (e)) \
    X(void, libusb_exit, (libusb_context* c), (c)) \
    X(void, libusb_free_config_descriptor, (struct libusb_config_descriptor* c), (c)) \
    X(void, libusb_free_device_list, (libusb_device** l, int u), (l, u)) \
    X(void, libusb_free_transfer, (struct libusb_transfer* t), (t)) \
    X(int, libusb_get_active_config_descriptor, (libusb_device* d, struct libusb_config_descriptor** c), (d, c)) \
    X(uint8_t, libusb_get_bus_number, (libusb_device* d), (d)) \
    X(uint8_t, libusb_get_device_address, (libusb_device* d), (d)) \
    X(int, libusb_get_device_descriptor, (libusb_device* d, struct libusb_device_descriptor* s), (d, s)) \
    X(ssize_t, libusb_get_device_list, (libusb_context* c, libusb_device*** l), (c, l)) \
    X(int, libusb_get_max_alt_packet_size, (libusb_device* d, int i, int a, unsigned char e), (d, i, a, e)) \
    X(int, libusb_handle_events_completed, (libusb_context* c, int* done), (c, done)) \
    X(int, libusb_handle_events_timeout_completed, (libusb_context* c, struct timeval* tv, int* done), (c, tv, done)) \
    X(int, libusb_init, (libusb_context** c), (c)) \
    X(int, libusb_kernel_driver_active, (libusb_device_handle* h, int i), (h, i)) \
    X(int, libusb_open, (libusb_device* d, libusb_device_handle** h), (d, h)) \
    X(libusb_device*, libusb_ref_device, (libusb_device* d), (d)) \
    X(int, libusb_release_interface, (libusb_device_handle* h, int i), (h, i)) \
    X(int, libusb_set_configuration, (libusb_device_handle* h, int c), (h, c)) \
    X(int, libusb_set_interface_alt_setting, (libusb_device_handle* h, int i, int a), (h, i, a)) \
    X(const char*, libusb_strerror, (int e), (e)) \
    X(int, libusb_submit_transfer, (struct libusb_transfer* t), (t)) \
    X(void, libusb_unref_device, (libusb_device* d), (d)) \
    X(int, libusb_get_configuration, (libusb_device_handle* h, int* c), (h, c))

#define DTB_PTR(ret, name, params, args) ret (*p_##name) params = nullptr;
DTB_USB_FUNCS(DTB_PTR)

} // namespace

#define DTB_FWD(ret, name, params, args) \
    extern "C" ret name params { return p_##name args; }
DTB_USB_FUNCS(DTB_FWD)

bool usb_dl_load(char* err, size_t errLen)
{
    if (g_lib) return true;
    void* lib = dlopen("libusb-1.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
    {
        snprintf(err, errLen, "dlopen libusb-1.0.so.0: %s", dlerror());
        return false;
    }
#define DTB_SYM(ret, name, params, args) \
    p_##name = (ret (*) params) dlsym(lib, #name); \
    if (!p_##name) { snprintf(err, errLen, "libusb has no %s", #name); dlclose(lib); return false; }
    DTB_USB_FUNCS(DTB_SYM)
    g_lib = lib;   // kept loaded for the life of the process
    return true;
}

#endif // __linux__
