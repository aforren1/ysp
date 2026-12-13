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
