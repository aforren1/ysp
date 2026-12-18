/* dpx_fake_lib.c - tests/adapt/dpx_fake.h as a shared library with
 * libdpx's names, for the loader part of tests/adapt/dpx_test.c (ctest
 * builds dpx_fake and dpx_fake_missing, the latter without
 * DPxGetNanoTime). ydpxfake_ctl() and ydpxfake_setup() reach the state.
 *
 * A program that cannot reach the state (examples/dpx/info.c in CI, by
 * YSP_DPX_PATH or --lib) gets a working system at load: the reset's
 * DATAPixx3 (serial DP3-123456) with PROPixx, its controller and a
 * TRACKPixx, and a device clock 50 ppm fast, so the clock fit has a drift
 * to find. dpx_test.c calls ydpxfake_setup() before it uses the state, so
 * it sees the reset alone, as before. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1   /* clock_gettime under -std=c11 */
#endif
#if defined(_WIN32)
#define YDPXFAKE_API __declspec(dllexport)
#else
#define YDPXFAKE_API __attribute__((visibility("default")))
#endif
#define YDPXFAKE_CTL_API YDPXFAKE_API
#include "dpx_fake.h"

YDPXFAKE_API void ydpxfake_setup(void);
YDPXFAKE_API void ydpxfake_setup(void) { ydpxfake_reset(); }

static void ydpxfake__load_defaults(void) {
    ydpxfake_reset();
    ydpxfake_g.ppm = 50.0;
    ydpxfake_g.boot_host = ydpxfake__mono();   /* the device powers up at the load */
}

#if defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved);
BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved) {
    (void)inst;
    (void)reserved;
    if (why == DLL_PROCESS_ATTACH) ydpxfake__load_defaults();
    return TRUE;
}
#else
__attribute__((constructor)) static void ydpxfake__load(void) { ydpxfake__load_defaults(); }
#endif

#if !defined(_WIN32)
/* The binding check (dpx.h v0.1.3): libdpx calls its own copies of libusb
 * functions. ydpxfake_bind_probe() stands for one; tests/adapt/
 * dpx_host_lib.c defines it too, as a host's libusb-1.0 does. Called
 * through the PLT (default visibility, semantic interposition), so the
 * loader's flags decide whose copy runs: 1 this one, 2 the host's. */
YDPXFAKE_API int ydpxfake_bind_probe(void);
YDPXFAKE_API int ydpxfake_bind(void);
__attribute__((noinline)) YDPXFAKE_API int ydpxfake_bind_probe(void) { return 1; }
YDPXFAKE_API int ydpxfake_bind(void) { return ydpxfake_bind_probe(); }
#endif
