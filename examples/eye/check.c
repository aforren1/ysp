/* check.c - an EyeLink or a Pupil Core on ysp/eye.h: who it is, its rate,
 * its clock, its variables and its connect commands.
 *
 *   eye_check [--backend eyelink|core] [--address IP] [--port N] [--dummy]
 *             [--lib PATH] [--seconds S] [--clock bracket|sdk]
 *             [--edf NAME --out PATH] [--screen W H] [--restore NAME]...
 *             [--command TEXT]... [--read NAME]... [--notify SUBJECT]...
 *             [--notify-end SUBJECT]... [--no-record]
 *
 *   Opens the tracker (EyeLink by default: --address, 100.1.1.1 by
 *   default, --dummy for the library's simulation; --backend core: Pupil
 *   Capture's Pupil Remote at --address, 127.0.0.1, and --port, 50020),
 *   waits up to 10 s for the link, prints the model, the library and its
 *   path, starts a recording (Core: Capture's recording), and then each
 *   second for S seconds (10): the measured rate, the newest gaze, the
 *   latency (the newest sample's arrival minus its t), the BRACKET map
 *   minus the SDK map, both maps' evidence, the probes that got no reply
 *   and, on EyeLink, its mode bits (YEYE_EL_MODE_*). It sends
 *   "eye_check <n>" as a mark each second. With --edf (EyeLink) it opens
 *   NAME on the Host PC before the recording and copies it to PATH after.
 *
 *   The tracker's settings (SAVE AND RESTORE, CONNECT COMMANDS in
 *   ysp/eye.h):
 *     --screen W H     EyeLink's screen_pixel_coords from these display
 *                      pixels (desc.screen_w, screen_h)
 *     --restore NAME   an EyeLink variable read at the first connect and
 *                      written back at the close (desc.eyelink_restore);
 *                      the values read are printed after the connect
 *     --command TEXT   a command sent at each connect (desc.commands;
 *                      EyeLink and Core); commands_failed is printed
 *     --read NAME      an EyeLink variable read after the connect
 *                      (yeye_eyelink_read()); "no_such_variable" shows
 *                      the tracker's refusal
 *     --notify SUBJECT a Pupil Core notification after the connect
 *                      (yeye_pupil_core_notify()), --notify-end one before
 *                      the close: --notify recording.should_start
 *                      --notify-end recording.should_stop --no-record
 *     --no-record      no yeye_record_start() (Core: Capture starts no
 *                      recording of its own; EyeLink then sends no samples)
 *   Each option but --screen can be given up to 16 times. At the end the
 *   program prints the COMMAND records of the log (desc.ring): each read,
 *   save, connect command, notification and restore with its result and
 *   the tracker's reply, so the restore at the close shows too.
 *
 * --notify-end is sent on every path after the connect, also when the
 * recording did not start.
 *
 * Exit code 0 when the tracker ran and recorded and every --read and
 * --notify was answered (the refusal of no_such_variable counts as an
 * answer); 1 when it did not connect or a step failed; 2 for a usage error
 * or no libeyelink_core.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LIST 16

static yeye_tracker g_e;
/* the fits' CLOCK and FIT records come at the probe rate: drained each
 * second, so the close's RESTORE records find room */
static unsigned char g_ring_mem[YRT_RING_BYTES(16384)];
static yrt_event g_recs[1024];
static char g_text_what[16], g_text[1024];
static unsigned g_text_no;

static const char* cmd_name(uint32_t k) {
    static const char* const n[] = { "command", "read", "save", "restore", "notify", "connect" };
    return k < sizeof n / sizeof n[0] ? n[k] : "?";
}

static void text_flush(void) {
    if (g_text_what[0]) printf("    %s %s\n", g_text_what, g_text);
    g_text_what[0] = '\0';
    g_text[0] = '\0';
}

/* COMMAND records and the TEXT records that name them; a long text spans
 * several TEXT records of one number (ysp/eye.h v0.11.0), joined here.
 * Only adjacent records are joined: the records of two texts can
 * interleave (docs/eye.md, "Text numbers"), which a reader for a data
 * file must handle; a command's texts here come from one thread. */
static void print_records(yrt_ring* ring) {
    int n, k;
    while ((n = yrt_ring_drain(ring, g_recs, 1024)) > 0)
        for (k = 0; k < n; k++) {
            const yrt_event* r = &g_recs[k];
            if (r->source != YRT_SRC_EYE) continue;
            if (r->kind == YEYE_REC_COMMAND) {
                text_flush();
                printf("  log: %s, %s\n", cmd_name(r->u.u32[1]), yeye_strerror(r->u.i32[0]));
            } else if (r->kind == YEYE_REC_TEXT) {
                char what[16];
                const char* sp;
                size_t w;
                char body[48];
                memcpy(body, r->u.text, sizeof r->u.text);
                body[sizeof r->u.text] = '\0';
                sp = strchr(body, ' ');
                if (!sp) continue;
                w = (size_t)(sp - body);
                if (w >= sizeof what) continue;
                memcpy(what, body, w);
                what[w] = '\0';
                if (strcmp(what, "cmd") && strcmp(what, "read") && strcmp(what, "reply") && strcmp(what, "notify") &&
                    strcmp(what, "restore"))
                    continue;
                if (strcmp(what, g_text_what) != 0 || r->u.bytes[YEYE_TEXT_NO] != g_text_no) {
                    text_flush();
                    memcpy(g_text_what, what, w + 1);
                    g_text_no = r->u.bytes[YEYE_TEXT_NO];
                }
                if (strlen(g_text) + strlen(sp + 1) < sizeof g_text) strcat(g_text, sp + 1);
            }
        }
}

/* "a" then "b" as desc's "a\nb" */
static int join(char* out, size_t cap, const char* const* v, int n) {
    size_t used = 0;
    int k;
    out[0] = '\0';
    for (k = 0; k < n; k++) {
        size_t l = strlen(v[k]);
        if (used + l + 2 > cap) return -1;
        memcpy(out + used, v[k], l);
        used += l;
        out[used++] = '\n';
        out[used] = '\0';
    }
    return 0;
}

int main(int argc, char** argv) {
    static char restore_buf[YEYE_EYELINK_RESTORE_MAX * 66], commands_buf[YEYE_COMMANDS_MAX * 242];
    yeye_tracker* e = &g_e;
    yeye_desc d;
    yeye_info info;
    yeye_stats st;
    yrt_ring ring;
    yrt_ring_desc rd;
    const char* edf = NULL;
    const char* out = NULL;
    const char* restore[MAX_LIST];
    const char* commands[MAX_LIST];
    const char* reads[MAX_LIST];
    const char* notify[MAX_LIST];
    const char* notify_end[MAX_LIST];
    int n_restore = 0, n_commands = 0, n_reads = 0, n_notify = 0, n_notify_end = 0;
    int seconds = 10, i, rc, failed = 0, record = 1, bad = 0, rec_failed = 0;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.role = "eye";
#define TAKE(list, n) do { if ((n) < MAX_LIST) (list)[(n)++] = argv[++i]; else { bad = 1; i++; } } while (0)
    for (i = 1; i < argc; i++) {
        const char* a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--backend") && more) {
            const char* b = argv[++i];
            if (!strcmp(b, "core")) d.backend = YEYE_BACKEND_PUPIL_CORE;
            else if (strcmp(b, "eyelink") != 0) bad = 1;
        } else if (!strcmp(a, "--address") && more) d.address = argv[++i];
        else if (!strcmp(a, "--port") && more) d.port = atoi(argv[++i]);
        else if (!strcmp(a, "--dummy")) d.dummy = true;
        else if (!strcmp(a, "--lib") && more) d.lib_path = argv[++i];
        else if (!strcmp(a, "--seconds") && more) seconds = atoi(argv[++i]);
        else if (!strcmp(a, "--clock") && more) {
            const char* c = argv[++i];
            if (!strcmp(c, "sdk")) d.clock = YEYE_CLOCK_SDK;
            else if (strcmp(c, "bracket") != 0) bad = 1;
        } else if (!strcmp(a, "--edf") && more) edf = argv[++i];
        else if (!strcmp(a, "--out") && more) out = argv[++i];
        else if (!strcmp(a, "--screen") && i + 2 < argc) {
            d.screen_w = atoi(argv[++i]);
            d.screen_h = atoi(argv[++i]);
            if (d.screen_w < 1 || d.screen_h < 1) bad = 1;
        } else if (!strcmp(a, "--restore") && more) TAKE(restore, n_restore);
        else if (!strcmp(a, "--command") && more) TAKE(commands, n_commands);
        else if (!strcmp(a, "--read") && more) TAKE(reads, n_reads);
        else if (!strcmp(a, "--notify") && more) TAKE(notify, n_notify);
        else if (!strcmp(a, "--notify-end") && more) TAKE(notify_end, n_notify_end);
        else if (!strcmp(a, "--no-record")) record = 0;
        else bad = 1;
    }
#undef TAKE
    if (d.backend == YEYE_BACKEND_PUPIL_CORE && (d.dummy || edf || n_reads || n_restore || d.screen_w)) bad = 1;
    if (d.backend == YEYE_BACKEND_EYELINK && (n_notify || n_notify_end || d.port)) bad = 1;
    if (!record && edf) bad = 1;
    if (join(restore_buf, sizeof restore_buf, restore, n_restore) < 0 ||
        join(commands_buf, sizeof commands_buf, commands, n_commands) < 0)
        bad = 1;
    if (bad || seconds < 1 || (edf && !out) || (out && !edf)) {
        fprintf(stderr, "usage: eye_check [--backend eyelink|core] [--address IP] [--port N] [--dummy] [--lib PATH]\n"
                        "                 [--seconds S] [--clock bracket|sdk] [--edf NAME --out PATH] [--screen W H]\n"
                        "                 [--restore NAME]... [--command TEXT]... [--read NAME]...\n"
                        "                 [--notify SUBJECT]... [--notify-end SUBJECT]... [--no-record]\n"
                        "  EyeLink only: --dummy, --edf, --screen, --restore, --read; Core only: --port, --notify, --notify-end;\n"
                        "  each list option at most %d times\n", MAX_LIST);
        return 2;
    }
    if (n_restore) d.eyelink_restore = restore_buf;
    if (n_commands) d.commands = commands_buf;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    if (!yrt_ring_open(&ring, &rd)) return 2;
    d.ring = &ring;

    if (!yeye_open(e, &d)) {
        fprintf(stderr, "eye_check: %s\n", yeye_error(e));
        return strstr(yeye_error(e), "not found") || strstr(yeye_error(e), "has no") ? 2 : 1;
    }
    rc = yeye_wait_running(e, YRT_S(10));
    if (rc != YEYE_RUNNING) {
        fprintf(stderr, "eye_check: %s\n", yeye_error(e));
        yeye_close(e);
        print_records(&ring);
        text_flush();
        return 1;
    }
    yeye_info_get(e, &info);
    printf("tracker: %s %s (version %d); library %s at %s\n", yeye_backend_name(info.backend), info.model, info.kind,
           info.lib, info.lib_path);
    yeye_stats_get(e, &st);
    if (n_commands) printf("commands: %d sent at the connect, commands_failed %d\n", n_commands, st.commands_failed);
    for (i = 0; i < n_restore; i++) {
        char v[YEYE_EYELINK_VALUE_MAX + 1];
        int r;
        v[0] = '\0';
        r = yeye_eyelink_saved(e, i, v, sizeof v);
        if (r == YEYE_OK) printf("saved %s = \"%s\"\n", restore[i], v);
        else printf("saved %s: %s%s%s\n", restore[i], yeye_strerror(r), v[0] ? ": " : "", v);
    }
    for (i = 0; i < n_reads; i++) {
        char v[256];
        int r;
        v[0] = '\0';
        r = yeye_eyelink_read(e, reads[i], v, sizeof v, YRT_S(1));
        if (r == YEYE_OK) printf("read %s = \"%s\"\n", reads[i], v);
        else printf("read %s: %s%s%s\n", reads[i], yeye_strerror(r), v[0] ? ": " : "", v);
        /* the tracker's refusal is an answer; no answer is a failure */
        if (r != YEYE_OK && r != YEYE_ERR_TRACKER) failed = 1;
    }
    for (i = 0; i < n_notify; i++) {
        int r = yeye_pupil_core_notify(e, notify[i], NULL, 0, YRT_S(3));
        printf("notify %s: %s\n", notify[i], yeye_strerror(r));
        if (r != YEYE_OK) failed = 1;
    }
    if (edf && yeye_file_open(e, edf, YRT_S(2)) != YEYE_OK) {
        fprintf(stderr, "eye_check: open %s: %s\n", edf, yeye_error(e));
        failed = 1;
    }
    if (record && yeye_record_start(e, YRT_S(2)) != YEYE_OK) {
        /* on to --notify-end and the close: a recording that --notify
         * started in Capture must not outlive the program */
        fprintf(stderr, "eye_check: record: %s\n", yeye_error(e));
        failed = 1;
        rec_failed = 1;
        record = 0;
        seconds = 0;
    }
    for (i = 1; i <= seconds; i++) {
        yeye_sample s;
        char mark[32];
        memset(&s, 0, sizeof s);
        (void)yrt_sleep_ns(YRT_S(1));
        snprintf(mark, sizeof mark, "eye_check %d", i);
        if (yeye_mark(e, mark, 0) < 0) failed = 1;
        yeye_stats_get(e, &st);
        printf("%3d s  %s  %7.1f Hz  latency %6.0f us (max %6.0f)  BRACKET-SDK %+7.0f us  "
               "bracket width %4.0f spread %4.0f us  sdk spread %4.0f us  no reply %llu",
               i, yeye_state_name(st.state), st.measured_hz, (double)st.latency_ns / 1000.0,
               (double)st.latency_max_ns / 1000.0, (double)st.bracket_minus_sdk_ns / 1000.0,
               (double)st.bracket.width_ns / 1000.0, (double)st.bracket.spread_ns / 1000.0,
               (double)st.sdk.spread_ns / 1000.0, (unsigned long long)st.probe_timeouts);
        if (d.backend == YEYE_BACKEND_EYELINK) printf("  mode 0x%x", (unsigned)st.eyelink_mode);
        if (yeye_newest(e, &s))
            printf("  gaze L %.1f,%.1f R %.1f,%.1f", s.x[0], s.y[0], s.x[1], s.y[1]);
        printf("\n");
        print_records(&ring);
        text_flush();
    }
    if (record && yeye_record_stop(e, YRT_S(2)) != YEYE_OK) failed = 1;
    for (i = 0; i < n_notify_end; i++) {
        int r = yeye_pupil_core_notify(e, notify_end[i], NULL, 0, YRT_S(3));
        printf("notify %s: %s\n", notify_end[i], yeye_strerror(r));
        if (r != YEYE_OK) failed = 1;
    }
    if (edf) {
        int64_t got;
        if (yeye_file_close(e, YRT_S(5)) != YEYE_OK) failed = 1;
        got = rec_failed ? 0 : yeye_file_receive(e, "", out, YRT_S(120));
        if (rec_failed) {
            printf("not received: the recording did not start\n");
        } else if (got < 0) {
            fprintf(stderr, "eye_check: receive: %s\n", yeye_error(e));
            failed = 1;
        } else {
            printf("received %lld bytes into %s\n", (long long)got, out);
        }
    }
    yeye_stats_get(e, &st);
    if (n_commands) printf("commands_failed %d (the last connect's)\n", st.commands_failed);
    yeye_close(e);
    print_records(&ring);
    text_flush();
    return failed;
}
