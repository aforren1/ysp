/* device_bench.c - what a step of ysp/device.h's reader costs on this
 * machine, and the part of it that copies ydev_stats for ydev_stats_get().
 *
 * Each step ends in a copy of the whole ydev_stats under the instance's
 * lock (ydev__publish()). v0.8.0 grew the struct from 352 to 1120 bytes,
 * almost all of it strings that change only at an open. This program
 * times, per call, over a run of calls:
 *   clock     two clock reads with nothing between them (subtract it)
 *   publish   the copy as the header does it, the whole struct
 *   fixed     the alternative: the bytes before the strings only
 *             (offsetof(ydev_stats, found))
 *   step 0    ydev_poll(dev, 0) with no byte waiting
 *   step 1    ydev_poll(dev, 0) with one byte waiting, of a stream of
 *             photodiode sync frames (a pair every sixth byte)
 * and prints p50, p99 and the mean in ns. The instance is a photodiode
 * role in manual mode on an in-memory transport: no port, no thread, so
 * the step has no system call in it. A real port adds its read's cost to
 * "step 1". The table runs twice, round A then round B, so a slow spell
 * of the machine shows as a difference between the rounds.
 *
 * Run it on a quiet machine, one core held (taskset -c N on Linux): the
 * copy is tens of ns, so load and a move to another core show.
 *
 * Build (from the repository root):
 *     cc -O2 -Iinclude -o device_bench examples/device/bench.c -lm -pthread
 *     cl /O2 /Iinclude examples\device\bench.c
 *
 * Usage: device_bench [--quick] [--n N]   (N calls per row, default 200000)
 * Exit code: 0, 1 if the instance did not run, 2 for a bad argument.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXN 1000000

static int64_t g_t[MAXN];
static ydev_device g_dev;   /* about 64 KB: not on the stack */

/* The transport: a sync frame (0x5A, 0, us LE) a byte at a time when
 * g_feed is set, else no byte. */
static int g_feed;
static uint8_t g_frame[6];
static int g_at = 6;
static uint32_t g_us;

static void* mem_open(void* user, const char* key, char* found, size_t cap) {
    (void)key;
    snprintf(found, cap, "memory");
    return user;
}
static int mem_read(void* conn, uint8_t* buf, int cap, int64_t timeout_ns) {
    (void)conn; (void)timeout_ns;
    if (!g_feed || cap < 1) return 0;
    if (g_at == 6) {
        g_us += 100000;
        g_frame[0] = 0x5A; g_frame[1] = 0;
        g_frame[2] = (uint8_t)g_us; g_frame[3] = (uint8_t)(g_us >> 8);
        g_frame[4] = (uint8_t)(g_us >> 16); g_frame[5] = (uint8_t)(g_us >> 24);
        g_at = 0;
    }
    buf[0] = g_frame[g_at++];
    return 1;
}
static int mem_write(void* conn, const uint8_t* buf, int n) { (void)conn; (void)buf; return n; }
static void mem_close(void* conn) { (void)conn; }

/* The alternative copy: the same fit read and lock, the fixed part only. */
static void publish_fixed(ydev_device* dev) {
    yrt_fit_get(&dev->fit, &dev->st.fit);
    ydev__lock(ydev__mx(dev));
    memcpy(&dev->snap, &dev->st, offsetof(ydev_stats, found));
    ydev__unlock(ydev__mx(dev));
}

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return (x > y) - (x < y);
}

static void row(const char* name, int n) {
    double sum = 0;
    int i;
    for (i = 0; i < n; i++) sum += (double)g_t[i];
    qsort(g_t, (size_t)n, sizeof g_t[0], cmp_i64);
    printf("  %-8s p50 %7lld  p99 %7lld  mean %9.1f\n", name, (long long)g_t[n / 2],
           (long long)g_t[(int)((double)n * 0.99)], sum / n);
}

/* which: 0 clock, 1 publish, 2 fixed, 3 step 0, 4 step 1 */
static void run(int which, int n) {
    int i;
    g_feed = which == 4;
    for (i = 0; i < n; i++) {
        int64_t t0 = yrt_now_ns(), t1;
        switch (which) {
        case 1: ydev__publish(&g_dev); break;
        case 2: publish_fixed(&g_dev); break;
        case 3: case 4: (void)ydev_poll(&g_dev, 0); break;
        default: break;
        }
        t1 = yrt_now_ns();
        g_t[i] = t1 - t0;
    }
}

int main(int argc, char** argv) {
    static const char* const names[] = { "clock", "publish", "fixed", "step 0", "step 1" };
    int n = 200000, i, r, w;
    ydev_desc d;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quick") == 0) n = 2000;
        else if (strcmp(argv[i], "--n") == 0 && i + 1 < argc) {
            n = atoi(argv[++i]);
            if (n < 100 || n > MAXN) { fprintf(stderr, "--n is 100 to %d\n", MAXN); return 2; }
        } else {
            fprintf(stderr, "usage: device_bench [--quick] [--n N]\n");
            return 2;
        }
    }
    memset(&d, 0, sizeof d);
    d.role = "photo";
    d.family = YBOX_PHOTO;
    d.key = "port:memory";
    d.device = 1;
    d.manual = true;
    d.silent_ns = -1;
    d.transport.open = mem_open;
    d.transport.read = mem_read;
    d.transport.write = mem_write;
    d.transport.close = mem_close;
    d.transport.user = &g_dev;
    if (!ydev_open(&g_dev, &d)) { fprintf(stderr, "open: %s\n", ydev_error(&g_dev)); return 1; }
    for (i = 0; i < 100 && ydev_poll(&g_dev, 0) != YDEV_RUNNING; i++) {}
    if (ydev_state(&g_dev) != YDEV_RUNNING) {
        fprintf(stderr, "the instance did not run: %s\n", ydev_error(&g_dev));
        ydev_close(&g_dev);
        return 1;
    }
    printf("device_bench: ysp/device.h %s, sizeof(ydev_stats) %u, fixed part %u bytes, %d calls a row, ns\n",
           ydev_version(), (unsigned)sizeof(ydev_stats), (unsigned)offsetof(ydev_stats, found), n);
    for (r = 0; r < 2; r++) {
        printf("round %c\n", 'A' + r);
        for (w = 0; w < 5; w++) {
            run(w, n);
            row(names[w], n);
        }
    }
    ydev_close(&g_dev);
    return 0;
}
