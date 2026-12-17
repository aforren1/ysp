/* fake_devices_lib.c - the fake libeyelink_core and the fake libdpx of
 * tests/adapt in one shared library, for the player's real-window run
 * (tests/player/real_test.py, case devices): YSP_EYELINK_PATH and
 * YSP_DPX_PATH both name it.
 *
 * The player cannot reach a fake's state, so the library sets it when it
 * loads: the in-process defaults of eye_test.c, and a RESPONSEPixx at rest
 * whose red button (DIN 0, active low) the library presses for 50 ms every
 * 700 ms. The presses go in at DPxUpdateRegCache(), which dpx.h calls with
 * the libdpx lock held, because the fake's DIN log is not thread-safe. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1   /* clock_gettime under -std=c11 */
#endif
#define YDPXFAKE_API __attribute__((visibility("default")))
#define YDPXFAKE_CTL_API YDPXFAKE_API
#define FAKE_EL_EXPORT
#include "eye_fake_eyelink.h"
/* the fake's own update, so this file's can wrap it */
#define DPxUpdateRegCache ydpxfake__update_real
#include "dpx_fake.h"
#undef DPxUpdateRegCache

#define PRESS_EVERY_NS 700000000LL
#define PRESS_FOR_NS    50000000LL

static void fake_devices_defaults(void) {
    fake_el* f = &fake_el_s;
    memset(f, 0, sizeof *f);
    f->rate_hz = 1000;
    f->eyes = 2;
    f->offset_us = 123456789.0;
    f->origin = fake_el__host();
    f->reply_min_us = 150;
    f->reply_jit_us = 300;
    f->events = 1;
    f->edf_bytes = 4096;
    f->edf_check_src = 1;   /* the player must receive the file it opened */
    f->cal_targets = 5;
    f->cmd_delay_ms = 1;
    f->cal_result = 1000;
    f->rng = 0x12345678u;
    ydpxfake_reset();
    ydpxfake_g.din_value = 0x1Fu;
}

/* real_test.py is Linux only, so the CMake target is too */
__attribute__((constructor)) static void fake_devices_init(void) { fake_devices_defaults(); }

/* YSP_FAKE_PRESS_EVERY_MS: another period, the button down half of it
 * (real_test.py's devices_badopen: a reader that pushes while the
 * screen's open fails) */
static int64_t fake_press_every(void) {
    static int64_t every = -1;
    if (every < 0) {
        const char* v = getenv("YSP_FAKE_PRESS_EVERY_MS");
        long ms = v ? strtol(v, NULL, 10) : 0;
        every = ms > 0 ? (int64_t)ms * 1000000 : PRESS_EVERY_NS;
    }
    return every;
}

YDPXFAKE_API void DPxUpdateRegCache(void) {
    int64_t now = ydpxfake__now();
    int64_t every = fake_press_every();
    int64_t phase = (now - ydpxfake_g.boot_host) % every;
    uint32_t want = phase < (every == PRESS_EVERY_NS ? PRESS_FOR_NS : every / 2) ? 0x1Eu : 0x1Fu;
    if (ydpxfake_g.open && (ydpxfake_g.din_value & 0x1Fu) != want) ydpxfake_din_at(now, want);
    ydpxfake__update_real();
}
