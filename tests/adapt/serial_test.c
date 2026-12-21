/* serial_test.c - ysp/serial.h on a pseudo-terminal, no hardware.
 *
 * A pseudo-terminal's slave is a tty that yser_open() configures as it
 * does a port; this test holds the master. It checks bytes both ways, a
 * read that times out, desc.exclusive (a second exclusive open of the same
 * slave refused, and allowed again after the close) and a hangup (the
 * master closed: YSER_ERR_DISCONNECTED). Modem lines, IOSSIOSPEED and
 * timing need a real port: tests/loopback/serial_loopback.c.
 *
 * Windows has no pseudo-terminal; there the test prints a note and passes.
 * Exit code 0 when every check passed, 1 otherwise.
 */
#if defined(__linux__)
    /* posix_openpt() and ptsname() are XSI; _DEFAULT_SOURCE keeps what
     * ysp/serial.h needs (CRTSCTS). Not on macOS, where a feature macro
     * hides the Darwin calls that ysp/rt.h uses. */
    #define _DEFAULT_SOURCE 1
    #define _XOPEN_SOURCE 700
#endif
/* The header's clock, so test_wait_stall can stall the caller at one read.
 * long long, not int64_t: no header may come before ysp/rt.h, which sets
 * the feature macros. */
static long long stall_now(void);
#define YSER__NOW_NS() ((int64_t)stall_now())
#define YSP_SERIAL_IMPLEMENTATION
#include "ysp/serial.h"

#include <stdio.h>
#include <string.h>

/* test_wait_stall: armed, the first clock read at which g_stall_when()
 * holds runs g_stall_fn once before the read returns, as a caller
 * preempted at that read finds the port after the stall. */
static int (*g_stall_when)(void);
static void (*g_stall_fn)(void);
static int g_stall_hits;
static long long stall_now(void) {
    if (g_stall_fn && g_stall_when()) {
        void (*f)(void) = g_stall_fn;
        g_stall_fn = NULL;
        g_stall_hits++;
        f();
    }
    return (long long)yrt_now_ns();
}

#if defined(_WIN32)
int main(void) {
    printf("serial_test: no pseudo-terminal on Windows; nothing to run\n");
    return 0;
}
#else
static int g_checks, g_failures;
#define CHECK(cond, what) do { g_checks++; if (!(cond)) { g_failures++; \
    printf("serial_test: FAIL line %d: %s\n", __LINE__, (what)); } } while (0)

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* A master and its slave's name; -1 when the OS gives none. */
static int open_pty(char* name, size_t cap) {
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    const char* s;
    if (m < 0) return -1;
    if (grantpt(m) != 0 || unlockpt(m) != 0 || (s = ptsname(m)) == NULL || strlen(s) >= cap) {
        close(m);
        return -1;
    }
    strcpy(name, s);
    return m;
}

static void test_bytes(int m, const char* name) {
    yser_port p;
    yser_desc d;
    char b[16];
    int n, k;
    int64_t t0;
    memset(&p, 0, sizeof p);
    memset(&d, 0, sizeof d);
    d.device = name;
    CHECK(yser_open(&p, &d), yser_error(&p));
    if (!yser_is_open(&p)) return;
    CHECK(yser_write(&p, "abc", 3) == 3, "write 3 bytes");
    for (n = 0, k = 0; n < 3 && k < 100; k++) {
        int r = (int)read(m, b + n, sizeof b - (size_t)n);
        if (r > 0) n += r; else usleep(1000);
    }
    CHECK(n == 3 && memcmp(b, "abc", 3) == 0, "the master reads them");
    CHECK(write(m, "xyz", 3) == 3, "the master writes 3 bytes");
    n = yser_read(&p, b, 3, YRT_MS(1000), YSER_READ_ALL);
    CHECK(n == 3 && memcmp(b, "xyz", 3) == 0, "READ_ALL reads them");
    t0 = yrt_now_ns();
    n = yser_read(&p, b, sizeof b, YRT_MS(50), YSER_READ_ANY);
    CHECK(n == 0 && yrt_now_ns() - t0 >= YRT_MS(45), "an idle read times out with 0");
    yser_close(&p);
}

#if YSER_VERSION_MINOR > 7 || (YSER_VERSION_MINOR == 7 && YSER_VERSION_PATCH >= 2)
/* v0.7.2: the timed loops read the clock before the read or write that
 * decides. The stall comes at the first clock read after a short read or
 * a write the full buffer refused; in it the master writes the rest, or
 * reads what the port sent, and the clock passes the deadline. Before,
 * the loop read and then looked at the clock, so it returned short
 * (ser-04, ser-05). */
static int g_m;
static yser_port g_p;
static int when_taken(void) {   /* the port's input taken */
    int n = -1;
    return ioctl(g_p.fd, FIONREAD, &n) == 0 && n == 0;
}
static void stall_write_rest(void) {
    CHECK(write(g_m, "def", 3) == 3, "the master writes the rest in the stall");
    yrt_sleep_ns(YRT_MS(80));
}
static int when_refused(void) { return errno == EAGAIN; }
static int drain_master(void) {
    char b[4096];
    int n = 0, r, quiet = 0;
    while (quiet < 5) {
        r = (int)read(g_m, b, sizeof b);
        if (r > 0) { n += r; quiet = 0; } else { quiet++; usleep(2000); }
    }
    return n;
}
/* reads all through the stall: the pseudo-terminal moves the port's bytes
 * to the master a few kB at a time. g_drained counts them: all the bytes
 * the write took before the stall. */
static long g_drained;
static void stall_read_all(void) {
    int64_t end = (int64_t)yrt_now_ns() + YRT_MS(80);
    while ((int64_t)yrt_now_ns() < end) g_drained += drain_master();
}

static void test_wait_stall(int m, const char* name) {
    yser_desc d;
    char b[8];
    int n, k, hit, fl;
    char* big;
    g_m = m;
    memset(&g_p, 0, sizeof g_p);
    memset(&d, 0, sizeof d);
    d.device = name;
    d.write_timeout_ns = YRT_MS(50);
    CHECK(yser_open(&g_p, &d), yser_error(&g_p));
    if (!yser_is_open(&g_p)) return;
    fl = fcntl(m, F_GETFL);
    CHECK(fcntl(m, F_SETFL, fl | O_NONBLOCK) == 0, "the master non-blocking");

    /* READ_ALL: the bytes that came in the stall are read (ser-04) */
    CHECK(write(m, "abc", 3) == 3, "the master writes 3 bytes");
    for (k = 0, n = 0; k < 200 && n != 3; k++) {   /* they reach the port */
        if (ioctl(g_p.fd, FIONREAD, &n) != 0) break;
        if (n != 3) usleep(1000);
    }
    CHECK(n == 3, "3 bytes at the port");
    g_stall_hits = 0;
    g_stall_when = when_taken;
    g_stall_fn = stall_write_rest;
    n = yser_read(&g_p, b, 6, YRT_MS(50), YSER_READ_ALL);
    g_stall_fn = NULL;
    hit = g_stall_hits;
    CHECK(hit == 1, "the stall hit inside the read");
    CHECK(n == 6 && memcmp(b, "abcdef", 6) == 0, "READ_ALL reads the bytes that came in the stall");

    /* a write: the room the stall made is used (ser-05). 1 MB is more
     * than any pseudo-terminal's buffer (Linux took 13824 to 15872 bytes
     * here; macOS clamps its buffer to 2048), so the buffer refuses a
     * write in the call on any system and at any load. The stall reads
     * the bytes the write took before it, usually all: on Linux a kernel
     * work item moves them to the master, and under extreme load some
     * can still be on the way. A write that stops there returns that
     * count (usually), and a write that uses the room returns more; the
     * bytes on the way can only let the old order pass, not fail the new. */
    big = (char*)calloc(1u << 20, 1);
    CHECK(big != NULL, "1 MB");
    if (big) {
        g_drained = 0;
        g_stall_hits = 0;
        g_stall_when = when_refused;
        g_stall_fn = stall_read_all;
        errno = 0;
        n = yser_write(&g_p, big, 1 << 20);
        g_stall_fn = NULL;
        hit = g_stall_hits;
        if (getenv("SER_DEBUG") || n <= g_drained || hit != 1)
            printf("serial_test: the write: %d bytes, %ld read in the stall, stall %d\n", n, g_drained, hit);
        CHECK(hit == 1, "the stall hit inside the write");
        CHECK(n > 0 && n < (1 << 20), "the write is short");
        CHECK(n > g_drained, "the write takes the room the stall made");
        (void)drain_master();
        free(big);
    }
    CHECK(fcntl(m, F_SETFL, fl) == 0, "the master blocking again");
    yser_close(&g_p);
}
#endif

/* v0.6.3: on macOS TIOCEXCL let a second open of a pseudo-terminal
 * through; the flock() refuses it. Linux refuses it by TIOCEXCL, except
 * for root (CAP_SYS_ADMIN), which may open anything. */
static void test_exclusive(const char* name) {
    yser_port p, q;
    yser_desc d;
    bool second;
    memset(&p, 0, sizeof p);
    memset(&q, 0, sizeof q);
    memset(&d, 0, sizeof d);
    d.device = name;
    d.exclusive = true;
    CHECK(yser_open(&p, &d), yser_error(&p));
    second = yser_open(&q, &d);
#if defined(__APPLE__)
    CHECK(!second, "a second exclusive open is refused");
    CHECK(strstr(yser_error(&q), "exclusive") != NULL, "the message says why");
#else
    if (geteuid() != 0) CHECK(!second, "a second exclusive open is refused");
#endif
    if (second) yser_close(&q);
    yser_close(&p);
    memset(&q, 0, sizeof q);
    CHECK(yser_open(&q, &d), "an exclusive open after the close");
    yser_close(&q);
}

static void test_hangup(int m, const char* name) {
    yser_port p;
    yser_desc d;
    char b[4];
    int r;
    memset(&p, 0, sizeof p);
    memset(&d, 0, sizeof d);
    d.device = name;
    CHECK(yser_open(&p, &d), yser_error(&p));
    if (!yser_is_open(&p)) { close(m); return; }
    close(m);
    r = yser_read(&p, b, sizeof b, YRT_MS(1000), YSER_READ_ANY);
    CHECK(r == YSER_ERR_DISCONNECTED, "a read after the master closed: disconnected");
    yser_close(&p);
}

int main(void) {
    char name[256];
    int m = open_pty(name, sizeof name);
    if (m < 0) {
        printf("serial_test: no pseudo-terminal here; nothing to run\n");
        return 0;
    }
    test_bytes(m, name);
#if YSER_VERSION_MINOR > 7 || (YSER_VERSION_MINOR == 7 && YSER_VERSION_PATCH >= 2)
    test_wait_stall(m, name);
#endif
    test_exclusive(name);
    test_hangup(m, name);
    printf("serial_test: %d checks, %d failed (%s)\n", g_checks, g_failures, name);
    return g_failures ? 1 : 0;
}
#endif
