/* parallel_test.c - self-checking test for ysp/parallel.h without a port.
 * It returns 0 when every check passed and 1 after printing each failure.
 *
 *     gcc -std=c11 -Wall -Wextra -Werror -Iinclude -o parallel_test \
 *         tests/adapt/parallel_test.c -lm -lpthread              (Linux)
 *
 * The desc fields each backend reads (v0.5.0): the rule on every platform,
 * and ypar_open()'s refusals, which come before any device is touched. An
 * empty desc's port (v0.6.0): the rule (a list in, a choice or a refusal
 * out) on every platform; on Linux the list and the open through the
 * header's seams, a folder of files standing in for /dev/parport<N> and
 * /proc/sys/dev/parport. No check opens a real port, even with a rule
 * broken: ppdev descs name a missing device or a stand-in file, an empty
 * desc runs on the real system only where it has no port, Windows descs
 * name a DLL that cannot load, and DIRECT runs only for a user who is not
 * root. The trailing-edge deadline (v0.4.1) on every platform. On Windows a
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
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#include <sys/stat.h>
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
        /* zero: 0, for the open to take the only port listed (v0.6.0);
         * it was LPT1 */
        memset(&p, 0, sizeof p); memset(&d, 0, sizeof d);
        p.base_addr = 0xBEEF;
        d.dll_path = "C:\\rig\\inpoutx64.dll";   /* read by inpout, ignored by direct */
        CHECK(ypar__check_desc(&p, b, &d));
        CHECK_I(p.base_addr, 0);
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

static ypar_port_info info(const char* name, uint16_t base) {
    ypar_port_info e;
    memset(&e, 0, sizeof e);
    snprintf(e.name, sizeof e.name, "%s", name);
    e.base_addr = base;
    return e;
}

/* v0.6.0: an empty desc's port is the only one listed. ppdev counts every
 * entry, direct and inpout only those with a base. A list in, a choice or a
 * refusal out, the same code on every platform. */
static void test_pick(void) {
    ypar_port p;
    ypar_port_info v[YPAR__LIST_MAX];
    int i;
    memset(v, 0, sizeof v);
    /* none */
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_PPDEV, v, 0, "/dev/parport", false), -1);
    CHECK(starts(p.error, "no parallel port listed: no /dev/parport<N> that this user can read and write"));
    CHECK(has(p.error, "modprobe ppdev") && has(p.error, "group lp") && has(p.error, "give desc.device"));
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_DIRECT, v, 0, "/dev/parport", false), -1);
    CHECK(starts(p.error, "no parallel port listed: /proc/sys/dev/parport gives no I/O base"));
    CHECK(has(p.error, "parport_pc") && has(p.error, "desc.base_addr (0x<BASE>, from /proc/ioports)"));
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 0, NULL, false), -1);
    CHECK(starts(p.error, "no parallel port listed: Windows lists no LPT port with an I/O base. Give desc.base_addr"));
    CHECK(has(p.error, "Device Manager"));
    /* one: taken, base or not on ppdev */
    v[0] = info("/dev/parport1", 0);
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_PPDEV, v, 1, "/dev/parport", false), 0);
    CHECK_I(p.error[0], 0);
    v[0] = info("parport0", 0xD010);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_DIRECT, v, 1, NULL, false), 0);
    v[0] = info("LPT1", 0x378);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 1, NULL, false), 0);
    /* inpout: an LPT with no I/O base (a redirected printer) is listed and
     * does not count, either side of the one with a base */
    v[0] = info("LPT1", 0);
    v[1] = info("LPT2", 0xD010);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 2, NULL, false), 1);
    v[2] = info("LPT3", 0);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 3, NULL, false), 1);
    memset(&p, 0, sizeof p);
    v[1] = info("LPT2", 0);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 2, NULL, false), -1);
    CHECK(starts(p.error, "no parallel port listed: Windows lists no LPT port with an I/O base; "
                          "found LPT1 (no I/O base), LPT2 (no I/O base). Give desc.base_addr"));
    /* a 32-bit process on 64-bit Windows: no base can be read, so the
     * message says that, not that the ports have none */
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 2, NULL, true), -1);
    CHECK(starts(p.error, "no parallel port listed: Windows lists no LPT port with an I/O base, and a "
                          "32-bit process on 64-bit Windows cannot read one (WOW64). Give desc.base_addr"));
    CHECK(has(p.error, "Resources). Found LPT1 (no I/O base), LPT2 (no I/O base)"));
    /* a full list cuts the names, not the field to give */
    for (i = 0; i < YPAR__LIST_MAX; i++) v[i] = info("LPT9 (a long name to fill the list)", 0);
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, YPAR__LIST_MAX, NULL, true), -1);
    CHECK(has(p.error, "Device Manager, the port's Resources). Found LPT9"));
    /* several: each named with its base, and the field to give */
    v[0] = info("/dev/parport0", 0x378);
    v[1] = info("/dev/parport1", 0);
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_PPDEV, v, 2, "/dev/parport", false), -1);
    CHECK(starts(p.error, "2 parallel ports listed: /dev/parport0 (0x378), /dev/parport1 (base not known). "));
    CHECK(has(p.error, "give desc.device"));
    v[0] = info("LPT1", 0x378);
    v[1] = info("LPT2", 0xD010);
    v[2] = info("LPT3", 0);
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, 3, NULL, false), -1);
    CHECK(starts(p.error, "2 parallel ports listed: LPT1 (0x378), LPT2 (0xD010), LPT3 (no I/O base). "));
    CHECK(has(p.error, "give desc.base_addr"));
    /* a list longer than the open keeps is several, even with one kept */
    v[0] = info("LPT1", 0x378);
    for (i = 1; i < YPAR__LIST_MAX; i++) v[i] = info("LPT9", 0);
    memset(&p, 0, sizeof p);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, YPAR__LIST_MAX, NULL, false), 0);
    CHECK_I(ypar__pick(&p, YPAR_BACKEND_INPOUT, v, YPAR__LIST_MAX + 1, NULL, false), -1);
    CHECK(starts(p.error, "2 parallel ports listed: LPT1 (0x378), LPT9"));
    printf("  an empty desc takes the only port listed: ok\n");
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

#if !defined(_WIN32)
/* A real port, or a record of one, on this system. */
static int system_has_port(void) {
    char path[48];
    int i;
    if (access("/proc/sys/dev/parport", F_OK) == 0) {
        for (i = 0; i < 16; i++) {
            snprintf(path, sizeof path, "/proc/sys/dev/parport/parport%d", i);
            if (access(path, F_OK) == 0) return 1;
        }
    }
    for (i = 0; i < 16; i++) {
        snprintf(path, sizeof path, "/dev/parport%d", i);
        if (access(path, F_OK) == 0) return 1;
    }
    return 0;
}
#endif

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
    /* v0.6.0: no base, so the only LPT port Windows lists with one. A CI
     * runner has none; a machine with one port reaches the DLL, which does
     * not load, so nothing is written either way. */
    {
        ypar_port_info v[YPAR__LIST_MAX];
        int n = ypar_list_ports(v, YPAR__LIST_MAX), i, k = 0;
        for (i = 0; i < n && i < YPAR__LIST_MAX; i++) k += v[i].base_addr != 0;
        if (n > YPAR__LIST_MAX) k = 2;
        printf("  Windows lists %d LPT port(s), %d with an I/O base\n", n, k);
        memset(&d, 0, sizeof d);
        d.dll_path = no_dll;
        if (k == 1) OPEN_REACHES(&d, "LoadLibrary C:\\ysp-test-no-such-dir\\inpoutx64.dll failed");
        else if (k == 0) OPEN_FAILS(&d, "no parallel port listed: Windows lists no LPT port with an I/O base");
        else OPEN_FAILS(&d, "parallel ports listed: ");
    }
#else
    /* A unit test must not open a real port: PPCLAIM blocks while another
     * process (the player) holds it, and an open port gets driven. Where
     * this system has a port, the checks that would reach it, if a rule
     * broke, are skipped. The others name a device that does not exist. */
    const int real_port = system_has_port();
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
        /* zero fields: the only port listed, and this system has none
         * (v0.6.0; it was /dev/parport0) */
        OPEN_FAILS(NULL, "no parallel port listed: no /dev/parport<N> that this user can ");
        memset(&d, 0, sizeof d);
        OPEN_FAILS(&d, "no parallel port listed: no /dev/parport<N> that this user can ");
    } else {
        printf("  SKIP 3 checks: this system has a parallel port, and a unit test does not open a real port\n");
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
        /* zero fields: the only base /proc lists (v0.6.0; it was 0x378) */
        memset(&d, 0, sizeof d);
        d.backend = YPAR_BACKEND_DIRECT;
        if (!real_port) OPEN_FAILS(&d, "no parallel port listed: /proc/sys/dev/parport gives no I/O base");
        d.base_addr = 0x278;
        OPEN_FAILS(&d, "I/O permission for base 0x278: ");
    } else {
        printf("  direct opens: skipped as root (a broken check would reach a port)\n");
    }
#endif
#endif
    printf("  ypar_open() refuses them before the device: ok\n");
}

#if !defined(_WIN32)

static char g_dir[64];

/* A stand-in file at g_dir/rel with text, or removed when text is NULL. */
static void put(const char* rel, const char* text) {
    char path[160];
    FILE* f;
    snprintf(path, sizeof path, "%s/%s", g_dir, rel);
    if (!text) { remove(path); return; }
    f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}
static void mk(const char* rel) {
    char path[160];
    snprintf(path, sizeof path, "%s/%s", g_dir, rel);
    (void)mkdir(path, 0700);
}
static void rm(const char* rel) {
    char path[160];
    snprintf(path, sizeof path, "%s/%s", g_dir, rel);
    (void)rmdir(path);
}

/* The list and an empty desc on Linux (v0.6.0), through the header's seams:
 * <dir>/dev/parport<N> stand in for the ppdev nodes (regular files, so an
 * open reaches PPCLAIM and fails there with ENOTTY), and
 * <dir>/proc/parport<N>/base-addr for parport_pc's records. An empty desc
 * opens only where the system has no port: with the seams ignored (a
 * broken header) it would reach a real one. */
static void test_seams(void) {
    const int may_open = !system_has_port();
    static char dev[80], proc[80], p2[96], p5[96];
    const char* tmp = getenv("TMPDIR");
    const char* const dev0 = ypar__dev_prefix;
    const char* const proc0 = ypar__proc_prefix;
    ypar_port_info v[4];
    ypar_port p;
    ypar_desc d;
    char want[256];
    if (!tmp || !tmp[0] || strlen(tmp) > 36) tmp = "/tmp";
    snprintf(g_dir, sizeof g_dir, "%s/ypar-test-XXXXXX", tmp);
    if (!mkdtemp(g_dir)) {
        printf("  SKIP the list's checks: no folder in %s\n", tmp);
        return;
    }
    mk("dev");
    mk("proc");
    snprintf(dev, sizeof dev, "%s/dev/parport", g_dir);
    snprintf(proc, sizeof proc, "%s/proc/parport", g_dir);
    snprintf(p2, sizeof p2, "%s2", dev);
    snprintf(p5, sizeof p5, "%s5", dev);
    ypar__dev_prefix = dev;
    ypar__proc_prefix = proc;

    /* none: the message names the nodes and what to check */
    CHECK_I(ypar_list_ports(v, 4), 0);
    if (may_open) {
        memset(&p, 0, sizeof p);
        CHECK(!ypar_open(&p, NULL));
        snprintf(want, sizeof want, "no parallel port listed: no %.40s<N> that this user can read and write", dev);
        CHECK(starts(p.error, want) && has(p.error, "group lp"));
    }

    /* one, with parport_pc's base (decimal, then the ECP base) */
    put("dev/parport2", "");
    mk("proc/parport2");
    put("proc/parport2/base-addr", "888\t1912\n");
    CHECK_I(ypar_list_ports(NULL, 0), 1);
    memset(v, 0, sizeof v);
    CHECK_I(ypar_list_ports(v, 4), 1);
    CHECK(strcmp(v[0].name, p2) == 0 && v[0].backend == YPAR_BACKEND_PPDEV);
    CHECK_I(v[0].base_addr, 0x378);
    /* an empty desc opens it: the stand-in fails at PPCLAIM, and the
     * handle names what it opened */
    if (may_open) {
        memset(&p, 0, sizeof p);
        CHECK(!ypar_open(&p, NULL));
        snprintf(want, sizeof want, "PPCLAIM(%s): ", p2);
        CHECK(starts(p.error, want));
        CHECK(strcmp(p.name, p2) == 0);
        CHECK_I(p.base_addr, 0x378);
    }
    /* records that give no base */
    put("proc/parport2/base-addr", "x");
    CHECK(ypar_list_ports(v, 4) == 1 && v[0].base_addr == 0);
    put("proc/parport2/base-addr", "0\t0\n");
    CHECK(ypar_list_ports(v, 4) == 1 && v[0].base_addr == 0);
    put("proc/parport2/base-addr", "65533\n");
    CHECK(ypar_list_ports(v, 4) == 1 && v[0].base_addr == 0);
    put("proc/parport2/base-addr", "888\t1912\n");

    /* two: refused, each named with its base */
    put("dev/parport5", "");
    mk("proc/parport5");
    put("proc/parport5/base-addr", "53264\t53248\n");
    CHECK_I(ypar_list_ports(v, 4), 2);
    CHECK(strcmp(v[1].name, p5) == 0 && v[1].base_addr == 0xD010);
    CHECK_I(ypar_list_ports(v, 1), 2);   /* counted past max */
    if (may_open) {
        memset(&p, 0, sizeof p);
        CHECK(!ypar_open(&p, NULL));
        snprintf(want, sizeof want, "2 parallel ports listed: %s (0x378), %s (0xD010). ", p2, p5);
        CHECK(starts(p.error, want) && has(p.error, "give desc.device"));
        CHECK_I(p.name[0], 0);
    }
    /* a device named opens as in v0.5.0, with no list; /proc gives its base */
    memset(&p, 0, sizeof p);
    memset(&d, 0, sizeof d);
    d.device = p5;
    CHECK(!ypar_open(&p, &d));
    snprintf(want, sizeof want, "PPCLAIM(%s): ", p5);
    CHECK(starts(p.error, want));
    CHECK(strcmp(p.name, p5) == 0);
    CHECK_I(p.base_addr, 0xD010);
    if (geteuid() != 0) {
        char path[160];
        /* a node this user cannot write is not listed, so the other one is
         * the only one */
        snprintf(path, sizeof path, "%s", p5);
        CHECK(chmod(path, 0400) == 0);
        CHECK_I(ypar_list_ports(v, 4), 1);
        if (may_open) {
            memset(&p, 0, sizeof p);
            CHECK(!ypar_open(&p, NULL));
            snprintf(want, sizeof want, "PPCLAIM(%s): ", p2);
            CHECK(starts(p.error, want));
        }
        (void)chmod(path, 0600);
#if defined(YPAR__HAVE_IOPORT)
        /* direct: the bases parport_pc found, whatever the nodes */
        memset(&d, 0, sizeof d);
        d.backend = YPAR_BACKEND_DIRECT;
        memset(&p, 0, sizeof p);
        CHECK(!ypar_open(&p, &d));
        CHECK(starts(p.error, "2 parallel ports listed: parport2 (0x378), parport5 (0xD010). "));
        CHECK(has(p.error, "give desc.base_addr"));
        /* a base named: no list, as in v0.5.0 */
        d.base_addr = 0x278;
        OPEN_FAILS(&d, "I/O permission for base 0x278: ");
        d.base_addr = 0;
        put("dev/parport2", NULL);
        put("dev/parport5", NULL);
        put("proc/parport2/base-addr", NULL);
        CHECK_I(ypar__proc_list(v, 4), 1);
        OPEN_FAILS(&d, "I/O permission for base 0xD010: ");   /* this user may not */
        put("proc/parport5/base-addr", NULL);
        OPEN_FAILS(&d, "no parallel port listed: /proc/sys/dev/parport gives no I/O base");
#endif
    } else {
        printf("  SKIP the unwritable node and direct: root may write anything\n");
    }
    if (!may_open) printf("  SKIP 5 empty-desc opens: this system has a parallel port, and a unit test does not open a real port\n");
    put("dev/parport2", NULL);
    put("dev/parport5", NULL);
    put("proc/parport2/base-addr", NULL);
    put("proc/parport5/base-addr", NULL);
    rm("proc/parport2");
    rm("proc/parport5");
    rm("proc");
    rm("dev");
    (void)rmdir(g_dir);
    ypar__dev_prefix = dev0;
    ypar__proc_prefix = proc0;
    printf("  Linux: the list's bases, and an empty desc on stand-in ports: ok\n");
}

#endif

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
    test_pick();
    test_open_fields();
#if !defined(_WIN32)
    test_seams();
#endif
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
