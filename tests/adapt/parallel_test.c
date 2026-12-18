/* parallel_test.c - self-checking test for ysp/parallel.h without a port.
 * It returns 0 when every check passed and 1 after printing each failure.
 *
 *     gcc -std=c11 -Wall -Wextra -Werror -Iinclude -o parallel_test \
 *         tests/adapt/parallel_test.c -lm -lpthread              (Linux)
 *
 * The desc fields each backend reads (v0.5.0): the rule on every platform,
 * and ypar_open()'s refusals, which come before any device is touched. No
 * check opens a real port, even with the rule broken: ppdev descs name a
 * missing device (the default one only where /dev/parport0 is absent),
 * Windows descs a DLL that cannot load, and DIRECT runs only for a user who
 * is not root. The trailing-edge deadline (v0.4.1) on every platform. On Windows a
 * handle opened by hand, with Out32 and Inp32 replaced by functions that
 * keep each write, runs ypar_pulse() and ypar_pulse_async() with no driver:
 * the test includes the implementation and fills the handle as
 * ypar_open() would. Elsewhere a write goes to ppdev or to an I/O port,
 * which a test cannot fake.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_PARALLEL_IMPLEMENTATION
#include "ysp/parallel.h"

#include <stdio.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { g_checks++; if (!(cond)) { \
    fprintf(stderr, "parallel_test: FAIL at line %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)
#define CHECK_I(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); g_checks++; \
    if (g_ != w_) { fprintf(stderr, "parallel_test: FAIL at line %d: %s (got %lld, want %lld)\n", \
                            __LINE__, #got, g_, w_); g_failures++; } } while (0)

/* "Forever": INT64_MAX, and a width whose sum with any clock reading
 * still passes INT64_MAX. */
static const int64_t g_forever[2] = { INT64_MAX, INT64_MAX - YRT_MS(1) };

/* v0.4.1: the deadline is t + width, saturated. The plain sum of a width
 * near INT64_MAX overflowed into the past, and the 0 came at once. */
static void test_off_at(void) {
    int i;
    CHECK_I(ypar__off_at(YRT_S(1000), YRT_MS(2)), YRT_S(1000) + YRT_MS(2));
    CHECK_I(ypar__off_at(YRT_S(1000), 0), YRT_S(1000));
    for (i = 0; i < 2; i++) CHECK(ypar__off_at(YRT_S(1000), g_forever[i]) == INT64_MAX);
    CHECK(ypar__off_at(INT64_MAX - 10, 10) == INT64_MAX);
    CHECK(ypar__off_at(INT64_MAX - 10, 9) == INT64_MAX - 1);
    CHECK(ypar__off_at(0, INT64_MAX) == INT64_MAX);
    printf("  the trailing edge's deadline saturates: ok\n");
}

/* 83 characters; the message quotes the first 64: "/dev/" and the tail */
#define LONG64_TAIL "0123456789abcdef0123456789abcdef0123456789abcdef0123456789a"
static const char g_long_device[] = "/dev/" LONG64_TAIL "9ABCDEFGHIJKLMNOPQR";

static int starts(const char* s, const char* prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}
static int has(const char* s, const char* part) { return strstr(s, part) != NULL; }

/* v0.5.0: a set field the backend does not read fails; zero fields take
 * the defaults. The inpout rows run the Windows rule on every platform. */
static void test_check_desc(void) {
    ypar_port p;
    ypar_desc d;
    const ypar_backend base_backends[2] = { YPAR_BACKEND_DIRECT, YPAR_BACKEND_INPOUT };
    int i;

    /* ppdev: a base is refused, named, and the message says what to give */
    memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
    d.base_addr = 0x378;
    CHECK(!ypar__check_desc(&p, YPAR_BACKEND_PPDEV, &d));
    CHECK(starts(p.error, "desc.base_addr 0x378: the ppdev backend"));
    CHECK(has(p.error, "desc.device (/dev/parport<N>)"));
    CHECK(has(p.error, "YPAR_BACKEND_DIRECT"));
    /* ppdev: device and exclusive are its own; the base is unknown, 0 */
    memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
    p.base_addr = 0xBEEF;
    d.device = "/dev/parport3";
    d.exclusive = true;
    CHECK(ypar__check_desc(&p, YPAR_BACKEND_PPDEV, &d));
    CHECK_I(p.base_addr, 0);
    CHECK_I(p.error[0], 0);

    for (i = 0; i < 2; i++) {
        ypar_backend b = base_backends[i];
        const char* name = b == YPAR_BACKEND_DIRECT ? "direct" : "inpout";
        char want[64];
        /* a device is refused: "LPT2" on Windows used to write to 0x378 */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        d.device = "LPT2";
        d.base_addr = 0x278;
        CHECK(!ypar__check_desc(&p, b, &d));
        snprintf(want, sizeof want, "desc.device \"LPT2\": the %s backend", name);
        CHECK(starts(p.error, want));
        CHECK(has(p.error, "desc.base_addr (0x<BASE>, from "));
        CHECK(has(p.error, b == YPAR_BACKEND_DIRECT ? "/proc/ioports" : "Device Manager"));
        CHECK(has(p.error, "and device NULL"));
        /* a device past 64 characters shows its first 64, and the longest
         * message (inpout's) still fits the buffer whole */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        d.device = g_long_device;
        CHECK(!ypar__check_desc(&p, b, &d));
        CHECK(starts(p.error, "desc.device \"/dev/" LONG64_TAIL "\": the "));
        CHECK(has(p.error, "and device NULL"));
        /* exclusive is refused: only ppdev can keep another process off */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        d.exclusive = true;
        CHECK(!ypar__check_desc(&p, b, &d));
        snprintf(want, sizeof want, "desc.exclusive: the %s backend", name);
        CHECK(starts(p.error, want));
        /* zero: the base defaults to LPT1 */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        d.dll_path = "C:\\rig\\inpoutx64.dll";   /* read by inpout, ignored by direct */
        CHECK(ypar__check_desc(&p, b, &d));
        CHECK_I(p.base_addr, YPAR_LPT1);
        CHECK_I(p.error[0], 0);
        /* a base is taken as given */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        d.base_addr = 0xD010;
        CHECK(ypar__check_desc(&p, b, &d));
        CHECK_I(p.base_addr, 0xD010);
    }
    /* an unknown backend passes the rule; ypar_open() names it */
    memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
    d.device = "x";
    d.base_addr = 1;
    CHECK(ypar__check_desc(&p, (ypar_backend)9, &d));
    printf("  each backend refuses the fields it does not read: ok\n");
}

/* ypar_open() itself: each refusal comes before the device. No desc here
 * can reach a real port (see test_open_fields), so an open that succeeds
 * is a failure; it is closed again at once. */
static void open_fails(const ypar_desc* d, const char* prefix, int line) {
    ypar_port p;
    bool ok;
    memset(&p, 0, sizeof p);
    ok = ypar_open(&p, d);
    g_checks++;
    if (ok || !starts(p.error, prefix)) {
        fprintf(stderr, "parallel_test: FAIL at line %d: open %s, \"%s\", want \"%s...\"\n", line,
                ok ? "succeeded" : "failed", p.error, prefix);
        g_failures++;
    }
    if (ok) ypar_close(&p);
}
#define OPEN_FAILS(d, prefix) open_fails((d), (prefix), __LINE__)

/* An open that passes the rule and fails at the device with `prefix`. */
static void open_reaches(const ypar_desc* d, const char* prefix, int line) {
    ypar_port p;
    bool ok;
    memset(&p, 0, sizeof p);
    g_checks++;
    ok = ypar_open(&p, d);
    if (ok) ypar_close(&p);
    if (ok || !starts(p.error, prefix)) {
        fprintf(stderr, "parallel_test: FAIL at line %d: \"%s\", want \"%s...\"\n", line, p.error, prefix);
        g_failures++;
    }
}
#define OPEN_REACHES(d, prefix) open_reaches((d), (prefix), __LINE__)

static void test_open_fields(void) {
    ypar_desc d;
#if defined(_WIN32)
    /* The refusals come before LoadLibrary. Each desc names a DLL that
     * cannot load, so a broken check fails there instead of loading an
     * installed InpOut and writing to 0x37A. A name from ypar_list_ports()
     * is not a port. */
    static const char* const no_dll = "C:\\ysp-test-no-such-dir\\inpoutx64.dll";
    memset(&d, 0, sizeof d);
    d.dll_path = no_dll;
    d.device = "LPT2";
    OPEN_FAILS(&d, "desc.device \"LPT2\": the inpout backend");
    d.backend = YPAR_BACKEND_INPOUT;
    OPEN_FAILS(&d, "desc.device \"LPT2\": the inpout backend");
    memset(&d, 0, sizeof d);
    d.dll_path = no_dll;
    d.exclusive = true;
    OPEN_FAILS(&d, "desc.exclusive: the inpout backend");
    /* a base passes the rule and reaches the DLL */
    memset(&d, 0, sizeof d);
    d.base_addr = 0x278;
    d.dll_path = no_dll;
    OPEN_REACHES(&d, "LoadLibrary C:\\ysp-test-no-such-dir\\inpoutx64.dll failed");
#else
    /* A unit test must not open a real port: PPCLAIM blocks while another
     * process (the player) holds it, and an open port gets driven. Where
     * /dev/parport0 exists, the checks that reach it, or would if the rule
     * broke, are skipped. The others name a device that does not exist. */
    const int real_port = access("/dev/parport0", F_OK) == 0;
    /* the default backend is ppdev: a base used to open /dev/parport0 */
    memset(&d, 0, sizeof d);
    d.base_addr = 0x378;
    d.device = "/dev/ysp-test-no-such-parport";
    OPEN_FAILS(&d, "desc.base_addr 0x378: the ppdev backend");
    d.backend = YPAR_BACKEND_PPDEV;
    OPEN_FAILS(&d, "desc.base_addr 0x378: the ppdev backend");
    if (!real_port) {
        memset(&d, 0, sizeof d);
        d.base_addr = 0x378;
        OPEN_FAILS(&d, "desc.base_addr 0x378: the ppdev backend");
        /* zero fields: the default device */
        OPEN_REACHES(NULL, "open(/dev/parport0): ");
        memset(&d, 0, sizeof d);
        OPEN_REACHES(&d, "open(/dev/parport0): ");
    } else {
        printf("  SKIP 3 checks: /dev/parport0 exists, and a unit test does not open a real port\n");
    }
    /* zero fields but the device: the one named */
    memset(&d, 0, sizeof d);
    d.device = "/dev/ysp-test-no-such-parport";
    d.exclusive = true;
    OPEN_REACHES(&d, "open(/dev/ysp-test-no-such-parport): ");
    /* inpout is not on Linux, whatever the fields say */
    memset(&d, 0, sizeof d);
    d.backend = YPAR_BACKEND_INPOUT;
    d.device = "LPT1";
    OPEN_FAILS(&d, "inpout backend is Windows-only");
#if defined(YPAR__HAVE_IOPORT)
    if (geteuid() != 0) {
        memset(&d, 0, sizeof d);
        d.backend = YPAR_BACKEND_DIRECT;
        d.device = "/dev/parport0";
        OPEN_FAILS(&d, "desc.device \"/dev/parport0\": the direct backend");
        memset(&d, 0, sizeof d);
        d.backend = YPAR_BACKEND_DIRECT;
        d.exclusive = true;
        OPEN_FAILS(&d, "desc.exclusive: the direct backend");
        /* zero fields: LPT1, which this user may not touch */
        memset(&d, 0, sizeof d);
        d.backend = YPAR_BACKEND_DIRECT;
        OPEN_FAILS(&d, "I/O permission for base 0x378: ");
        d.base_addr = 0x278;
        OPEN_FAILS(&d, "I/O permission for base 0x278: ");
    } else {
        printf("  direct opens: skipped as root (a broken check would reach a port)\n");
    }
#endif
#endif
    printf("  ypar_open() refuses them before the device: ok\n");
}

#if defined(_WIN32)

/* The port: each data write, in order. The async worker writes too. */
static volatile LONG g_nw;
static uint8_t g_w[4096];

static void __stdcall fake_out(short addr, short val) {
    LONG k;
    if ((uint16_t)addr != 0x378) return;   /* data register only */
    k = InterlockedIncrement(&g_nw) - 1;
    if (k < 4096) g_w[k] = (uint8_t)val;
}
static short __stdcall fake_inp(short addr) { (void)addr; return 0; }

static int nw(void) { return (int)InterlockedCompareExchange(&g_nw, 0, 0); }
static int last(void) { int n = nw(); return n > 0 && n <= 4096 ? g_w[n - 1] : -1; }

/* What ypar_open() leaves on a port: open, the DLL's entry points. */
static void fake_open(ypar_port* p) {
    memset(p, 0, sizeof *p);
    p->backend = YPAR_BACKEND_INPOUT;
    p->base_addr = 0x378;
    p->out_fn = (void (*)(void))fake_out;
    p->inp_fn = (void (*)(void))fake_inp;
    CHECK(ypar__open_done(p));   /* open, and the async worker started */
    CHECK(p->async != NULL);
}

static void test_pulses(void) {
    ypar_port p;
    int i, n;
    int64_t t0;
    fake_open(&p);
    /* the stand-in works: a 2 ms pulse on the worker ends with its 0 */
    g_nw = 0;
    CHECK_I(ypar_pulse_async(&p, 0x0F, YRT_MS(2)), 0);
    t0 = yrt_now_ns();
    while (nw() < 2 && yrt_now_ns() - t0 < YRT_S(5)) (void)yrt_sleep_ns(YRT_MS(1));
    CHECK_I(nw(), 2);
    CHECK(g_w[0] == 0x0F && g_w[1] == 0);
    /* async, forever: the value holds until the next write */
    for (i = 0; i < 2; i++) {
        g_nw = 0;
        CHECK_I(ypar_pulse_async(&p, 0x55, g_forever[i]), 0);
        (void)yrt_sleep_ns(YRT_MS(50));
        CHECK_I(nw(), 1);
        CHECK_I(last(), 0x55);
        CHECK_I(ypar_write_data(&p, 0), 0);
        CHECK_I(last(), 0);
    }
    /* blocking, forever, on the virtual clock: the wait runs to the
     * clock's end instead of returning at once */
    for (i = 0; i < 2; i++) {
        g_nw = 0;
        CHECK_I(yrt_virtual_begin(YRT_S(1000)), 0);
        CHECK_I(ypar_pulse(&p, 0x33, g_forever[i]), 0);
        CHECK(yrt_now_ns() == INT64_MAX);
        yrt_virtual_end();
        n = nw();
        CHECK(n == 2 && g_w[0] == 0x33 && g_w[1] == 0);
    }
    ypar_close(&p);
    CHECK(!ypar_is_open(&p));
    printf("  pulses on a stand-in port: a width near INT64_MAX holds the value: ok\n");
}
#endif

int main(void) {
    printf("ysp_parallel %s\n", YPAR_VERSION_STRING);
    test_off_at();
    test_check_desc();
    test_open_fields();
#if defined(_WIN32)
    test_pulses();
#else
    printf("  pulses: Windows only (a ppdev or I/O port write cannot be faked)\n");
#endif
    if (g_failures) {
        fprintf(stderr, "parallel_test: %d of %d checks FAILED\n", g_failures, g_checks);
        return 1;
    }
    printf("parallel_test: all %d checks passed\n", g_checks);
    return 0;
}
