/* dpx_fake_lib.c - tests/adapt/dpx_fake.h as a shared library with
 * libdpx's names, for the loader part of tests/adapt/dpx_test.c (ctest
 * builds dpx_fake and dpx_fake_missing, the latter without
 * DPxGetNanoTime). ydpxfake_ctl() and ydpxfake_setup() reach the state. */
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
