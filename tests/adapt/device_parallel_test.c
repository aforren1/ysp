/* device_parallel_test.c - self-checking test for ysp/device.h's parallel
 * transport without a port. It returns 0 when every check passed and 1
 * after printing each failure.
 *
 *     gcc -std=c11 -Wall -Wextra -Werror -Iinclude -o device_parallel_test \
 *         tests/adapt/device_parallel_test.c -lm -pthread            (Linux)
 *
 * The match key (v0.7.0): ppdev opens a device path and ignores a base,
 * and InpOut writes a base and ignores a path, so each platform refuses
 * the other's form at ydev_open(). Before, "parallel:0x<BASE>" on Linux
 * opened /dev/parport0, and a path on Windows wrote to 0x378. A base is
 * 1 to 4 hex digits; a Linux device is an absolute path. On Linux a missing device's open reason reaches
 * ydev_wait_running()'s message. No key here names a port that can exist:
 * on a rig the open would claim it and write 0. The empty key (v0.8.0,
 * ysp/parallel.h v0.6.0) opens the only port listed, so it is opened here
 * only where the system lists none.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_PARALLEL_IMPLEMENTATION
#include "ysp/parallel.h"
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { g_checks++; if (!(cond)) { \
    fprintf(stderr, "device_parallel_test: FAIL at line %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)

/* A virtual clock: no trailing-edge worker, and a wait that cannot move
 * the clock gives up at once. */
static int64_t g_now = 1000000000000LL;
static int64_t now_fn(void* ctx) { (void)ctx; return g_now; }

static ypar_port   g_port;
static ydev_device g_dev;

static ydev_desc desc_for(const char* key) {
    ydev_desc d;
    memset(&d, 0, sizeof d);
    d.role = "trig";
    d.family = YBOX_PARALLEL;
    d.key = key;
    d.device = 1;
    d.transport = ydev_parallel_transport(&g_port);
    d.manual = true;
    d.now = now_fn;
    return d;
}

/* ydev_open() refuses key, and its message has want. */
static bool refused(const char* key, const char* want) {
    ydev_desc d = desc_for(key);
    bool ok = !ydev_open(&g_dev, &d) && strstr(ydev_error(&g_dev), want) != NULL;
    if (!ok) fprintf(stderr, "  %s: \"%s\"\n", key, ydev_error(&g_dev));
    ydev_close(&g_dev);
    return ok;
}

/* ydev_open() takes key. Manual mode: nothing opens until a poll. */
static bool taken(const char* key) {
    ydev_desc d = desc_for(key);
    bool ok = ydev_open(&g_dev, &d);
    if (!ok) fprintf(stderr, "  %s: \"%s\"\n", key, ydev_error(&g_dev));
    ydev_close(&g_dev);
    return ok;
}

/* Each platform's refusal of a bad base: Windows takes bases, so it says
 * what a base is; Linux takes none, so it names the device form. */
#if defined(_WIN32)
#define BAD_BASE "1 to 4 hex digits"
#else
#define BAD_BASE "parallel:/dev/parport<N>"
#endif

static void test_bases(void) {
    static const char* const bad[] = {
        "parallel:0x", "parallel:0x0", "parallel:0x0000", "parallel:0xFFFD", "parallel:0xFFFF",
        "parallel:0x10378", "parallel:0x00378", "parallel:0xZZ", "parallel:0x378 ", "parallel:0x37g",
        "parallel:0x-378"
    };
    size_t i;
    ypar_desc pd;
    char why[128];
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(ydev__par_base(bad[i] + 9) == -1);
        CHECK(refused(bad[i], BAD_BASE));
    }
    /* the parse on every platform, though only Windows opens a base */
    CHECK(ydev__par_base("0x378") == 0x378 && ydev__par_base("0XD010") == 0xD010);
    CHECK(ydev__par_base("0xfffc") == 0xFFFC && ydev__par_base("0x1") == 1 && ydev__par_base("0x03bC") == 0x3BC);
    CHECK(ydev__par_base("378") == -1 && ydev__par_base("") == -1);
    /* a key of another transport cannot open as a parallel port */
    CHECK(refused("port:/dev/ttyACM0", "starts with parallel:"));
    /* no port named: nothing set, so ypar_open() takes the only one listed */
    CHECK(ydev__par_key("parallel:", &pd, why, sizeof why) == 0 && pd.device == NULL && pd.base_addr == 0);
    printf("  a base is 1 to 4 hex digits, 0x1 to 0xFFFC: ok\n");
}

/* stats.found names the port that opened: "parallel (default)" before
 * v0.8.0 said nothing once the empty key took the only port listed. */
static void test_found(void) {
    ypar_port p;
    char f[128];
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "/dev/parport3");
    p.base_addr = 0x3BC;
    ydev__par_found(&p, "parallel:", f, sizeof f);
    CHECK(strcmp(f, "/dev/parport3") == 0);
    p.name[0] = 0;
    ydev__par_found(&p, "parallel:", f, sizeof f);
    CHECK(strcmp(f, "0x3BC") == 0);
    p.base_addr = 0xD010;
    ydev__par_found(&p, "parallel:", f, sizeof f);
    CHECK(strcmp(f, "0xD010") == 0);
    p.base_addr = 0;
    ydev__par_found(&p, "parallel:", f, sizeof f);
    CHECK(strcmp(f, "the only listed port") == 0);
    /* a named key is kept whole: the port's name holds 63 bytes */
    snprintf(p.name, sizeof p.name, "/dev/parport0");
    ydev__par_found(&p, "parallel:/dev/parport1", f, sizeof f);
    CHECK(strcmp(f, "/dev/parport1") == 0);
    ydev__par_found(&p, "parallel:0x378", f, sizeof f);
    CHECK(strcmp(f, "0x378") == 0);
    printf("  stats.found names the port that opened: ok\n");
}

#if !defined(_WIN32)
/* The empty key's refusal reaches the wait: the user learns that the
 * system lists no port, not only that the role did not run. */
static void test_empty_key(void) {
    ypar_port_info info[4];
    ydev_desc d;
    if (ypar_list_ports(info, 4) != 0) {
        printf("  the empty key: skipped, this system lists a parallel port\n");
        return;
    }
    d = desc_for("parallel:");
    CHECK(ydev_open(&g_dev, &d));
    CHECK(ydev_wait_running(&g_dev, YRT_S(1)) == YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "no parallel port listed") != NULL);
    if (!strstr(ydev_error(&g_dev), "no parallel port listed")) fprintf(stderr, "  \"%s\"\n", ydev_error(&g_dev));
    ydev_close(&g_dev);
    printf("  the empty key with no port listed: ysp/parallel.h's reason: ok\n");
}
#endif

#if defined(_WIN32)
static void test_platform(void) {
    ypar_desc pd;
    char why[128];
    CHECK(refused("parallel:/dev/parport0", "parallel:0x<BASE>"));
    CHECK(refused("parallel:LPT1", "parallel:0x<BASE>"));
    CHECK(taken("parallel:0x378") && taken("parallel:0XD010") && taken("parallel:0xfffc") && taken("parallel:0x1"));
    CHECK(ydev__par_key("parallel:0xD010", &pd, why, sizeof why) == 0 && pd.base_addr == 0xD010 && !pd.device);
    CHECK(ydev__par_key("parallel:0x3bc", &pd, why, sizeof why) == 0 && pd.base_addr == 0x3BC);
    printf("  Windows: a base is opened, a path is refused: ok\n");
}
#else
static void test_platform(void) {
    static const char key[] = "parallel:/nonexistent/ysp-device-parallel-test";
    ypar_desc pd;
    char why[128];
    ydev_desc d;
    CHECK(refused("parallel:0x378", "parallel:/dev/parport<N>"));
    CHECK(refused("parallel:0XD010", "parallel:/dev/parport<N>"));
    /* a relative name opened a file in the working folder, and failed only
     * at the wait */
    CHECK(refused("parallel:LPT1", "parallel:/dev/parport<N>"));
    CHECK(refused("parallel:378", "parallel:/dev/parport<N>"));
    CHECK(refused("parallel:parport0", "parallel:/dev/parport<N>"));
    CHECK(refused("parallel:dev/parport0", "parallel:/dev/parport<N>"));
    CHECK(taken("parallel:/dev/parport1"));
    CHECK(ydev__par_key("parallel:/dev/parport1", &pd, why, sizeof why) == 0 && pd.base_addr == 0 &&
          pd.device && strcmp(pd.device, "/dev/parport1") == 0);
    /* a device that is not there: the wait times out, as it must while the
     * instance looks for it, and says why the open failed */
    d = desc_for(key);
    CHECK(ydev_open(&g_dev, &d));
    CHECK(ydev_wait_running(&g_dev, YRT_S(1)) == YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "did not run in time (state opening): open(/nonexistent/ysp-device-parallel"));
    if (!strstr(ydev_error(&g_dev), "open(/nonexistent/")) fprintf(stderr, "  \"%s\"\n", ydev_error(&g_dev));
    ydev_close(&g_dev);
    printf("  Linux: a path is opened, a base is refused, a missing device's reason: ok\n");
}
#endif

int main(void) {
    printf("device_parallel_test: ysp/device.h %s, ysp/parallel.h %s\n", ydev_version(), YPAR_VERSION_STRING);
    test_bases();
    test_found();
    test_platform();
#if !defined(_WIN32)
    test_empty_key();
#endif
    if (g_failures) {
        fprintf(stderr, "device_parallel_test: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("device_parallel_test: all %d checks passed\n", g_checks);
    return 0;
}
