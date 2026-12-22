/* info.c - what libdpx finds and how fast it answers: the hand test of
 * ysp/dpx.h.
 *
 *   dpx_info [--seconds S] [--key dpx:<serial>] [--lib PATH] [--pulse]
 *
 *   Opens libdpx and lists the VPixx devices it finds. Opens the I/O device
 *   (or the one with that serial) and prints its model, firmware, RAM and
 *   serial, the video as the device measures it (frame period, size, video
 *   mode, PROPixx sequencer and orientation) and the sub-frame layout of
 *   that program. Then it polls for S seconds (5) and prints each DIN event
 *   as it comes (a RESPONSEPixx's buttons are BOX events 1 to 5) and, at
 *   the end, the round trips of each kind (count, mean, longest), the clock
 *   fit (drift, widest bracket, spread) and the reader thread's CPU time.
 *   --pulse sends a 1 ms pulse of code 1 on DOUT 15:0 each second and
 *   prints its MARK record (RECORDS in ysp/dpx.h) as the reader takes it:
 *   the write's start, the device time the marker latched, that time on
 *   the ysp_rt clock (absolute, as photodiode_check --monitor gives its
 *   start), and the mapped time minus the write's start. The map needs
 *   the clock fit, so the first markers can have none. The first pulse
 *   is 1 s in, so --pulse needs --seconds 2 or more.
 *
 *   Exit 0; 1 when no device answers (no device server, no device, another
 *   serial) or --pulse got no marker; 2 when libdpx is not found or the
 *   arguments are wrong.
 *
 *   The numbers are what docs/dpx.md, "How-to: measure a device", asks a
 *   first run on a rig to record. None has run against a VPixx device: none was on
 *   the development machine.
 */
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t g_t0;
static unsigned char g_ring_mem[YRT_RING_BYTES(16384)];
static yrt_event g_recs[1024];

/* The MARK records since the last call; the CLOCK and FIT records beside
 * them are the fit's, read through ydpx_stats_get() at the end. */
static int print_marks(yrt_ring* ring) {
    int n, k, marks = 0;
    while ((n = yrt_ring_drain(ring, g_recs, 1024)) > 0)
        for (k = 0; k < n; k++) {
            const yrt_event* r = &g_recs[k];
            if (r->source != YRT_SRC_DEVICE || r->kind != YDPX_REC_MARK) continue;
            marks++;
            printf("  marker: code %u, write at %+.6f s, device %.6f s", (unsigned)r->u.u32[6],
                   (double)(r->u.i64[2] - g_t0) / 1e9, (double)r->u.i64[0] / 1e9);
            if (r->u.i64[1])
                printf(", ysp_rt %.6f s, mapped minus write %+.1f us\n", (double)r->u.i64[1] / 1e9,
                       (double)(r->u.i64[1] - r->u.i64[2]) / 1e3);
            else
                printf(", no map yet\n");
        }
    return marks;
}

static void on_event(void* ctx, const yin_event* e) {
    (void)ctx;
    printf("  %9.3f ms  %s %u %s  (unc %u us, device ticks %u)\n", (double)(e->t - g_t0) / 1e6,
           e->kind == YIN_KIND_BOX ? "button" : "input", e->control, e->type == YIN_PRESS ? "press" : "release",
           e->unc_us, e->ticks);
}

static void usage(void) {
    fprintf(stderr, "usage: dpx_info [--seconds S] [--key dpx:<serial>] [--lib PATH] [--pulse]\n"
                    "  --pulse needs --seconds 2 or more: the first pulse is 1 s in\n");
}

/* The bin that holds quantile q of the UPDATE round trips. */
static int hist_q(const ydpx_stats* st, double q) {
    uint64_t n = 0, acc = 0;
    int k;
    for (k = 0; k < YDPX_HIST_BINS; k++) n += st->update_hist[k];
    for (k = 0; k < YDPX_HIST_BINS; k++) {
        acc += st->update_hist[k];
        if ((double)acc >= q * (double)n) return k;
    }
    return YDPX_HIST_BINS - 1;
}

int main(int argc, char** argv) {
    static ydpx_lib lib;
    static ydpx_dev dev;
    static const char* const kinds[YDPX_RT_KINDS] = { "update", "write", "vsync write", "RAM read", "RAM write",
                                                      "other" };
    ydpx_ident ids[8];
    ydpx_ident id;
    ydpx_video_info vi;
    ydpx_stats st;
    ydpx_desc d;
    yrt_ring ring;
    yrt_ring_desc rd;
    char err[160];
    const char* path = NULL;
    const char* key = "dpx:";
    double seconds = 5.0;
    int pulse = 0, i, n, marks = 0;
    int64_t end, next_pulse;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) key = argv[++i];
        else if (!strcmp(argv[i], "--lib") && i + 1 < argc) path = argv[++i];
        else if (!strcmp(argv[i], "--pulse")) pulse = 1;
        else { usage(); return 2; }
    }
    /* the first pulse is 1 s in, and its marker needs the next poll */
    if (!(seconds > 0.0 && seconds < 86400.0) || (pulse && seconds < 2.0)) { usage(); return 2; }

    if (!ydpx_lib_open(&lib, path)) {
        fprintf(stderr, "dpx_info: %s\n", ydpx_lib_error(&lib));
        return 2;
    }
    printf("libdpx: %s\n", lib.path);
    n = ydpx_list(&lib, ids, 8, err);
    if (n <= 0) {
        fprintf(stderr, "dpx_info: %s\n", n < 0 ? ydpx_strerror(n) : err);
        ydpx_lib_close(&lib);
        return 1;
    }
    for (i = 0; i < n; i++)
        printf("found: %-18s rev %3u  part %d  serial %s\n", ydpx_model_name(ids[i].model), ids[i].firmware,
               ids[i].part, ids[i].serial[0] ? ids[i].serial : "?");

    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    if (!yrt_ring_open(&ring, &rd)) {
        ydpx_lib_close(&lib);
        return 2;
    }
    memset(&d, 0, sizeof d);
    d.lib = &lib;
    d.ring = &ring;
    d.role = "vpixx";
    d.key = key;
    d.device = 1;
    d.sink = on_event;
    g_t0 = yrt_now_ns();
    printf("t 0 is %.6f s on the ysp_rt clock\n", (double)g_t0 / 1e9);
    if (!ydpx_open(&dev, &d)) {
        fprintf(stderr, "dpx_info: %s\n", ydpx_error(&dev));
        ydpx_lib_close(&lib);
        return 1;
    }
    ydpx_identity(&dev, &id);
    printf("open: %s rev %u, RAM %u bytes, serial %s%s%s\n", ydpx_model_name(id.model), id.firmware, id.ram_bytes,
           id.serial[0] ? id.serial : "?", id.has & YDPX_HAS_PROPIXX ? ", a PROPixx" : "",
           id.has & YDPX_HAS_TRACKPIXX ? ", a TRACKPixx" : "");
    if (ydpx_video(&dev, &vi) == YDPX_OK) {
        ydpx_subframes sf;
        printf("video: %lld ns a frame (%.3f Hz), %dx%d of %d lines, mode %s", (long long)vi.period_ns,
               vi.period_ns > 0 ? 1e9 / (double)vi.period_ns : 0.0, vi.w, vi.h, vi.vtotal,
               ydpx_vid_mode_name(vi.mode));
        if (vi.seq >= 0) printf(", sequencer %s, orientation 0x%x", ydpx_seq_name(vi.seq), vi.orient);
        printf("\n");
        if (vi.seq >= 0 && ydpx_subframes_get(vi.seq, vi.w, vi.h, vi.period_ns, vi.orient, &sf) == YDPX_OK)
            for (i = 0; i < sf.n; i++)
                printf("  sub-frame %2d: x %4d y %4d %dx%d, channel %d, onset %lld ns, %lld ns\n", i, sf.s[i].x,
                       sf.s[i].y, sf.s[i].w, sf.s[i].h, sf.s[i].channel, (long long)sf.s[i].onset_ns,
                       (long long)sf.s[i].dur_ns);
    } else {
        printf("video: %s\n", ydpx_error(&dev));
    }

    printf("polling for %.1f s; press the buttons\n", seconds);
    end = yrt_now_ns() + (int64_t)(seconds * 1e9);
    next_pulse = yrt_now_ns() + 1000000000;
    while (yrt_now_ns() < end) {
        if (pulse && yrt_now_ns() >= next_pulse) {
            int rc = ydpx_out_pulse(&dev, 1, YRT_MS(1));
            if (rc < 0) printf("pulse: %s\n", ydpx_strerror(rc));
            next_pulse += 1000000000;
        }
        (void)yrt_sleep_ns(10000000);
        marks += print_marks(&ring);
    }
    ydpx_stats_get(&dev, &st);
    printf("state %s after %u open(s); %llu polls, %llu DIN records, %llu events, %llu outputs (%llu failed), "
           "%llu markers (%llu taken over)\n",
           ydpx_state_name(st.state), st.opens, (unsigned long long)st.polls, (unsigned long long)st.din_records,
           (unsigned long long)st.events, (unsigned long long)st.outs, (unsigned long long)st.outs_failed,
           (unsigned long long)st.marks, (unsigned long long)st.marks_lost);
    for (i = 0; i < YDPX_RT_KINDS; i++)
        if (st.rt[i])
            printf("round trips, %-11s %8llu, mean %8.1f us, longest %8.1f us\n", kinds[i],
                   (unsigned long long)st.rt[i], (double)st.rt_ns[i] / 1e3 / (double)st.rt[i],
                   (double)st.rt_max_ns[i] / 1e3);
    if (st.rt[YDPX_RT_UPDATE])
        printf("round trips, update        p50 %.0f to %.0f us, p99 %.0f to %.0f us (10 us bins)\n",
               10.0 * hist_q(&st, 0.50), 10.0 * hist_q(&st, 0.50) + 10.0, 10.0 * hist_q(&st, 0.99),
               10.0 * hist_q(&st, 0.99) + 10.0);
    if (st.din_torn) printf("DIN write address inside a record at %llu polls\n", (unsigned long long)st.din_torn);
    printf("clock fit: %s, %+.3f ppm, widest bracket %lld ns, spread %lld ns, %u points over %.1f s\n",
           st.fit.ready ? "ready" : "not ready", st.fit.ppm, (long long)st.fit.width_ns, (long long)st.fit.spread_ns,
           st.fit.points, (double)st.fit.span_ns / 1e9);
    printf("reader: %.1f ms of CPU, longest poll %.1f us\n", (double)st.reader_cpu_ns / 1e6,
           (double)st.poll_max_ns / 1e3);
    ydpx_close(&dev);
    marks += print_marks(&ring);
    if (pulse) printf("markers printed: %d\n", marks);
    ydpx_lib_close(&lib);
    return pulse && marks == 0 ? 1 : 0;
}
