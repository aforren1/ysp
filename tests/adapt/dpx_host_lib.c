/* dpx_host_lib.c - a host library loaded into the global scope before
 * libdpx, as Octave 7.3 has the system libusb-1.0: it defines a symbol the
 * fake libdpx (dpx_fake_lib.c) defines and calls itself. tests/adapt/
 * dpx_test.c checks that the fake's call stays in the fake (dpx.h v0.1.3,
 * RTLD_DEEPBIND). */
__attribute__((visibility("default"))) int ydpxfake_bind_probe(void);
__attribute__((visibility("default"))) int ydpxfake_bind_probe(void) { return 2; }
