/* eye_fuzz.c - fuzz target for ysp/eye.h's Pupil Labs wire-protocol
 * decoders (the PUPIL_NEON and PUPIL_CORE backends): every parser of bytes
 * from the network. The first input byte picks the target (its low 4 bits;
 * 10 to 15 mean their low 3 bits), the rest is its input:
 *   0  msgpack: skip the whole input value by value; yeye__pl_core_decode()
 *      under each Core topic (gaze, pupil, fixations, blinks, annotation,
 *      a notification);
 *      fixation updates through yeye__pl_fixtrack
 *   1  ZMTP 3.x: the receive state machine, fed once whole and once in
 *      chunks sized by the input; both feeds must give the same events and
 *      the same messages (a difference aborts)
 *   2  HTTP/1.1 and RTSP: yeye__pl_http_head(), the chunked decoder (whose
 *      E_SHORT must leave the bytes alone), the RTSP unit framer over the
 *      whole input, Session and Transport fields
 *   3  SDP and the SETUP URL
 *   4  RTP and compound RTCP; the RTP-to-Unix map
 *   5  Neon gaze and eye-event payloads, Time Echo replies
 *   6  Neon status JSON, the JSON helpers, the event body writer
 *   7  Pupil Remote's 't' reply (yeye__pl_parse_seconds)
 *   8  a REP peer's bytes through the ZMTP receiver, each reply as
 *      yeye__pl_core_request and yeye__pl_core_time take it (64-byte buffer)
 *   9  decoded data into backend items (yeye__plb_take, yeye__plb_items):
 *      Core messages, Neon gaze at an input-chosen time, Neon eye events
 * Every input must return without a sanitizer report. A refusal is a
 * correct answer to a bad input.
 *
 * libFuzzer, clang:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/eye_fuzz.c -o eye_fuzz
 * Self-driven (no libFuzzer: gcc; random inputs and mutations of built-in
 * seeds, N iterations per target; N = 0 runs each seed once, as ctest's
 * eye_fuzz_seeds does; on this kernel ASan needs setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/eye_fuzz.c -o eye_self -lm -ldl -lpthread && setarch -R ./eye_self 1000000
 * Replay of files: -DYSP_FUZZ_REPLAY in place of -DYSP_FUZZ_SELF, the files
 * as arguments. Seeds to a folder: -DYSP_FUZZ_SEEDS, the folder as argument.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NT 10   /* targets */

static volatile unsigned g_sink;
static unsigned long long g_ok[NT], g_runs[NT];

static void sink_sample(const yeye__pl_sample* s) {
    g_sink += (unsigned)s->kind + (unsigned)s->t_ns + (unsigned)(s->x * 3.0f) + s->text_len;
}

static void t_msgpack(const uint8_t* p, size_t n) {
    static const char* const topics[] = { "gaze.3d.01.", "gaze.2d.0.", "pupil.1.3d", "pupil.0.2d", "fixations",
                                          "blinks", "annotation", "gaze", "notify.calibration.failed" };
    yeye__pl_mp r;
    yeye__pl_sample s, out[2];
    yeye__pl_fixtrack ft;
    size_t k;
    int any = 0;
    yeye__pl_mp_init(&r, p, n);
    while (r.i < r.n) {
        size_t at = r.i;
        if (yeye__pl_mp_skip(&r) < 0) break;
        if (r.i <= at || r.i > r.n) abort();
        any = 1;
    }
    memset(&ft, 0, sizeof ft);
    for (k = 0; k < sizeof topics / sizeof topics[0]; k++) {
        int rc = yeye__pl_core_decode(topics[k], strlen(topics[k]), p, n, &s);
        if (rc == 1) {
            any = 1;
            /* a notification's subject is the topic's tail, its reason in the payload */
            if (s.kind == YEYE__PL_K_NOTE) {
                if (s.text != topics[k] + 7 || s.text_len != strlen(topics[k]) - 7) abort();
                if (s.text2 && (s.text2 < (const char*)p || s.text2 + s.text2_len > (const char*)p + n)) abort();
            } else if (s.text && (s.text < (const char*)p || s.text + s.text_len > (const char*)p + n)) {
                abort();
            }
            sink_sample(&s);
            if (s.kind == YEYE__PL_K_FIX_UPDATE) {
                int m = yeye__pl_fixtrack_feed(&ft, &s, out), j;
                for (j = 0; j < m; j++) sink_sample(&out[j]);
                if (yeye__pl_fixtrack_tick(&ft, s.end_ns + 1000, 0, out)) sink_sample(&out[0]);
            }
        }
    }
    g_ok[0] += (unsigned long long)any;
}

/* The events and messages of a ZMTP feed, as a digest, so a whole feed and
 * a chunked feed can be compared. */
typedef struct zrec { unsigned long long h; int events, msgs, cmds, err; } zrec;

static void zmix(zrec* z, const void* d, size_t n) {
    const uint8_t* b = (const uint8_t*)d;
    size_t i;
    for (i = 0; i < n; i++) z->h = (z->h ^ b[i]) * 1099511628211ull;
}

static void zrun(const uint8_t* p, size_t n, const uint8_t* chunks, size_t nchunks, zrec* out) {
    static uint8_t buf[4096];
    yeye__pl_zmtp_rx z;
    size_t i = 0, c = 0;
    memset(out, 0, sizeof *out);
    out->h = 1469598103934665603ull;
    /* the buffer size varies with the input, so overflow and drop happen */
    yeye__pl_zmtp_rx_init(&z, buf, n ? 64u + (size_t)(p[0] % 4) * 1000u : 64u);
    while (i < n) {
        size_t len = n - i, used = 0;
        int ev;
        if (nchunks) {
            len = 1u + chunks[c % nchunks] % 37u;
            c++;
            if (len > n - i) len = n - i;
        }
        while (len) {
            ev = yeye__pl_zmtp_rx_feed(&z, p + i, len, &used);
            if (used > len) abort();
            i += used;
            len -= used;
            if (ev < 0) { out->err = ev; zmix(out, &ev, sizeof ev); return; }
            if (ev == YEYE__PL_Z_NEED) { if (len) abort(); break; }
            out->events++;
            zmix(out, &ev, sizeof ev);
            if (ev == YEYE__PL_Z_COMMAND) {
                const char* name = NULL;
                const uint8_t* body = NULL;
                const uint8_t* v = NULL;
                size_t bn = 0;
                int nl;
                out->cmds++;
                zmix(out, z.cmd, z.cmd_n);
                nl = yeye__pl_zmtp_cmd_name(z.cmd, z.cmd_n, &name, &body, &bn);
                if (nl > 0) {
                    int vl = yeye__pl_zmtp_prop(body, bn, "Socket-Type", &v);
                    if (vl >= 0 && (v < z.cmd || v + vl > z.cmd + z.cmd_n)) abort();
                }
            }
            if (ev == YEYE__PL_Z_MESSAGE) {
                uint32_t k;
                out->msgs++;
                zmix(out, &z.truncated, sizeof z.truncated);
                zmix(out, &z.nparts, sizeof z.nparts);
                for (k = 0; k < z.nparts; k++) {
                    if ((size_t)z.off[k] + z.len[k] > z.cap) abort();
                    zmix(out, z.buf + z.off[k], z.len[k]);
                }
            }
        }
    }
}

static void t_zmtp(const uint8_t* p, size_t n) {
    zrec a, b;
    /* a valid greeting first most of the time, so the frame parser is
     * reached: byte 0 even means "prepend one" */
    static uint8_t g[1 << 16];
    size_t gn = 0;
    if (n && !(p[0] & 1) && n + 64 <= sizeof g) {
        yeye__pl_zmtp_greeting(g);
        memcpy(g + 64, p + 1, n - 1);
        gn = 64 + n - 1;
        p = g;
        n = gn;
    } else if (n) {
        p++;
        n--;
    }
    zrun(p, n, NULL, 0, &a);
    zrun(p, n, p, n > 16 ? 16 : n, &b);
    if (a.h != b.h || a.events != b.events || a.msgs != b.msgs || a.err != b.err) {
        fprintf(stderr, "zmtp: whole and chunked feeds differ (events %d/%d, msgs %d/%d, err %d/%d)\n", a.events,
                b.events, a.msgs, b.msgs, a.err, b.err);
        abort();
    }
    g_ok[1] += (unsigned long long)(a.msgs > 0);
}

static void t_http(const uint8_t* p, size_t n) {
    static char b[1 << 16], c[1 << 16];
    yeye__pl_http h;
    int hl, ok = 0;
    size_t off = 0;
    if (n > sizeof b) n = sizeof b;
    memcpy(b, p, n);
    hl = yeye__pl_http_head(b, n, &h);
    if (hl > 0) {
        size_t on = 0;
        int rc;
        char id[64];
        int to = 0, x = 0, y = 0;
        ok = 1;
        if ((size_t)hl > n) abort();
        memcpy(c, b, n);
        rc = yeye__pl_http_dechunk(c + hl, n - (size_t)hl, &on);
        if (rc == YEYE__PL_E_SHORT && memcmp(c, b, n) != 0) abort();  /* must not touch */
        if (rc >= 0 && (on > n - (size_t)hl || (size_t)rc > n - (size_t)hl)) abort();
        if (h.session.n) (void)yeye__pl_rtsp_session(h.session, id, sizeof id, &to);
        if (h.transport.n) {
            (void)yeye__pl_rtsp_pair(h.transport, "interleaved", &x, &y);
            (void)yeye__pl_rtsp_pair(h.transport, "server_port", &x, &y);
        }
        g_sink += (unsigned)h.status + (unsigned)to;
    }
    /* the framer over the whole input */
    while (off < n) {
        int kind = 0, chan = 0;
        int u = yeye__pl_rtsp_unit(b + off, n - off, &kind, &chan, &h);
        if (u <= 0) break;
        if ((size_t)u > n - off) abort();
        off += (size_t)u;
        ok = 1;
    }
    g_ok[2] += (unsigned long long)ok;
}

static void t_sdp(const uint8_t* p, size_t n) {
    yeye__pl_sdp s;
    char url[400];
    char base[200];
    if (yeye__pl_sdp_parse((const char*)p, n, &s) == 0) {
        g_ok[3]++;
        if (strlen(s.control) >= sizeof s.control) abort();
        (void)yeye__pl_rtsp_mix_url("rtsp://10.0.0.2:8086/?camera=gaze", s.control, url, sizeof url);
        yeye__pl_copy(base, sizeof base, (const char*)p, n);
        (void)yeye__pl_rtsp_mix_url(base, s.control, url, sizeof url);
        g_sink += s.clock_rate;
    }
}

static void t_rtp(const uint8_t* p, size_t n) {
    yeye__pl_rtp r;
    yeye__pl_sr sr;
    int ok = 0;
    if (yeye__pl_rtp_parse(p, n, &r) == 0) {
        if (r.payload < p || r.payload + r.payload_n > p + n) abort();
        ok = 1;
        g_sink += r.seq;
    }
    if (yeye__pl_rtcp_sr(p, n, &sr) == 1) {
        uint32_t rate = n ? (uint32_t)p[n - 1] * 1000u : 0u;
        ok = 1;
        g_sink += (unsigned)yeye__pl_rtp_unix_ns(&sr, rate, sr.rtp_ts + 12345u);
        g_sink += (unsigned)yeye__pl_rtp_unix_ns(&sr, 90000, r.ts);
    }
    g_ok[4] += (unsigned long long)ok;
}

static void t_neon(const uint8_t* p, size_t n) {
    yeye__pl_sample s;
    uint64_t ms = 0;
    int ok = 0;
    if (yeye__pl_neon_gaze(p, n, 1, &s) == 1) { sink_sample(&s); ok = 1; }
    if (yeye__pl_neon_eye_event(p, n, &s) == 1) { sink_sample(&s); ok = 1; }
    if (n >= 8 && yeye__pl_te_reply(p, n, yeye__pl_be64(p), &ms) == 0) { g_sink += (unsigned)ms; ok = 1; }
    g_ok[5] += (unsigned long long)ok;
}

static void t_json(const uint8_t* p, size_t n) {
    static char ev[600];
    yeye__pl_neon_status st;
    size_t vs, ve, at = 0, es, ee;
    int ok = 0;
    if (yeye__pl_neon_status_parse((const char*)p, n, &st) == 0) {
        ok = 1;
        if (strlen(st.device_id) >= sizeof st.device_id || strlen(st.gaze.params) >= sizeof st.gaze.params) abort();
        g_sink += (unsigned)st.gaze.port + (unsigned)st.time_echo_port;
        if (yeye__pl_neon_event_json(ev, sizeof ev, st.device_name, 1700000000000000000LL) < 0 && strlen(st.device_name) < 60)
            abort();
    }
    if (yeye__pl_js_get((const char*)p, n, 0, "result", &vs, &ve) == 0) {
        if (vs > ve || ve > n) abort();
        while (yeye__pl_js_next((const char*)p, n, vs, &at, &es, &ee) == 0) {
            int64_t v;
            char s[32];
            if (es > ee || ee > n) abort();
            (void)yeye__pl_js_int((const char*)p, es, ee, &v);
            (void)yeye__pl_js_string((const char*)p, es, ee, s, sizeof s);
        }
        ok = 1;
    }
    g_ok[6] += (unsigned long long)ok;
}

static void t_seconds(const uint8_t* p, size_t n) {
    double d = 0;
    int64_t ns = 0;
    if (yeye__pl_parse_seconds((const char*)p, n, &d, &ns) == 0) {
        g_ok[7]++;
        g_sink += (unsigned)ns + (unsigned)(d > 0);
    }
}

static void t_reply(const uint8_t* p, size_t n) {
    static uint8_t g[1 << 15], buf[4096];
    yeye__pl_zmtp_rx z;
    size_t i = 0;
    int ok = 0;
    if (n + 64 > sizeof g) n = sizeof g - 64;
    yeye__pl_zmtp_greeting(g);
    memcpy(g + 64, p, n);
    n += 64;
    yeye__pl_zmtp_rx_init(&z, buf, sizeof buf);   /* c->req_buf's size */
    while (i < n) {
        size_t used = 0;
        int ev = yeye__pl_zmtp_rx_feed(&z, g + i, n - i, &used);
        i += used;
        if (ev < 0 || ev == YEYE__PL_Z_NEED) break;
        if (ev == YEYE__PL_Z_MESSAGE) {
            char r[64];
            double d = 0.0;
            int64_t ns = 0;
            int k;
            r[0] = 1;   /* E_BIG must clear it */
            k = yeye__pl_core_reply(&z, r, sizeof r);
            if (k >= 0) {
                if ((size_t)k >= sizeof r || r[k] != 0) abort();
                if (yeye__pl_parse_seconds(r, (size_t)k, &d, &ns) == 0) {
                    if (!yeye__pl_t_ok(ns)) abort();
                    g_sink += (unsigned)ns;
                }
                ok = 1;
            } else if (k == YEYE__PL_E_BIG && r[0] != 0) {
                abort();
            }
        }
        if (!used) break;
    }
    g_ok[8] += (unsigned long long)ok;
}

static void sink_items(const yeye__item* it, int m) {
    int j;
    if (m < 0 || m > 2) abort();
    for (j = 0; j < m; j++) {
        if (!yeye__pl_t_ok(it[j].dev_ns)) abort();
        g_sink += (unsigned)it[j].dev_ns + (unsigned)it[j].kind;
    }
}

static void t_items(const uint8_t* p, size_t n) {
    static yeye_tracker e;
    static const char* const topics[] = { "gaze.3d.01.", "gaze.2d.0.", "pupil.1.3d", "pupil.0.3d", "fixations",
                                          "blinks", "notify.recording.started", "notify.calibration.failed" };
    yeye__pl_sample s, out[2];
    yeye__item it[2];
    size_t k;
    int ok = 0;
    yeye__plb* b;
    memset(&e, 0, sizeof e);
    b = yeye__plb_of(&e);
    b->pmm[0] = b->pmm[1] = NAN;
    /* Core: every topic, then fixation updates through the tracker */
    e.d.backend = YEYE_BACKEND_PUPIL_CORE;
    b->cal_phase = n ? (p[0] & 1) : 0;
    for (k = 0; k < sizeof topics / sizeof topics[0]; k++) {
        if (yeye__pl_core_decode(topics[k], strlen(topics[k]), p, n, &s) != 1) continue;
        ok = 1;
        if (s.kind == YEYE__PL_K_FIX_UPDATE) {
            static yeye__pl_fixtrack ft;
            int m = yeye__pl_fixtrack_feed(&ft, &s, out), j;
            for (j = 0; j < m; j++) sink_items(it, yeye__plb_take(&e, &out[j], it));
            if (yeye__pl_fixtrack_tick(&ft, s.t_ns, YRT_MS(250), out)) sink_items(it, yeye__plb_take(&e, &out[0], it));
            memset(&ft, 0, sizeof ft);
        } else {
            sink_items(it, yeye__plb_take(&e, &s, it));
        }
    }
    /* Neon: the first 8 bytes are an RTP time (any int64), the rest a payload */
    e.d.backend = YEYE_BACKEND_PUPIL_NEON;
    if (n >= 8) {
        int64_t t = (int64_t)yeye__pl_be64(p);
        if (yeye__pl_neon_gaze(p + 8, n - 8, t, &s) == 1) { ok = 1; sink_items(it, yeye__plb_take(&e, &s, it)); }
        if (yeye__pl_neon_eye_event(p + 8, n - 8, &s) == 1) { ok = 1; sink_items(it, yeye__plb_take(&e, &s, it)); }
    }
    g_ok[9] += (unsigned long long)ok;
}

static void run_one(const uint8_t* data, size_t size) {
    int t;
    if (!size) return;
    t = data[0] & 15;
    if (t >= NT) t &= 7;
    g_runs[t]++;
    data++;
    size--;
    switch (t) {
    case 0: t_msgpack(data, size); break;
    case 1: t_zmtp(data, size); break;
    case 2: t_http(data, size); break;
    case 3: t_sdp(data, size); break;
    case 4: t_rtp(data, size); break;
    case 5: t_neon(data, size); break;
    case 6: t_json(data, size); break;
    case 7: t_seconds(data, size); break;
    case 8: t_reply(data, size); break;
    default: t_items(data, size); break;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    run_one(data, size);
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS)
/* Seeds: one or more valid inputs per target, with the selector byte. */
static size_t seed_core(int which, uint8_t* o, size_t cap);

/* which: the target in which % NT, a variant in which / NT. Variants pass
 * to the older targets' seeds as which >> 3 used to. */
static size_t seed(int which, uint8_t* o, size_t cap) {
    int t = which % NT, v = which / NT;
    size_t n = 1;
    if (t < 8) {
        n = seed_core(t | (v << 3), o, cap);
        o[0] = (uint8_t)t;
        return n;
    }
    o[0] = (uint8_t)t;
    if (t == 8) {
        /* REP replies: a time, one too long for 64 bytes, one exactly 64,
         * a past-2^62 time, a reply without its delimiter */
        static char ones[200];
        int k;
        memset(ones, '1', sizeof ones);
        k = yeye__pl_zmtp_ready(o + n, cap - n, "REP");
        n += (size_t)k;
        n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x01, "", 0);
        switch (v % 5) {
        case 0: n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, "2819474.1063184", 15); break;
        case 1: n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, ones, sizeof ones); break;
        case 2: n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, ones, 64); break;
        case 3: n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, "4611686018.427387904", 20); break;
        default: n = 1 + (size_t)k; n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, "123.5", 5); break;
        }
        return n;
    }
    /* t == 9: a Core fixation near the int64 edge (the review's overflow),
     * a gaze datum, or an RTP time and a Neon payload */
    if (v % 3 == 2) {
        static const size_t lens[] = { 9, 65, 105, 60, 12, 20 };
        size_t k = lens[(unsigned)(v / 3) % 6u];
        yeye__pl_put64(o + n, v & 8 ? 0x3fffffffffff0000ULL : 1797168725000000000ULL);
        n += 8;
        memset(o + n, 0x42, k);
        if (k == 60) yeye__pl_put32(o + n, 1);
        if (k == 12) yeye__pl_put32(o + n, 3);
        if (k == 20) { yeye__pl_put32(o + n, 4); yeye__pl_put64(o + n + 4, 1000); yeye__pl_put64(o + n + 12, 2000); }
        if (k == 9) o[n + 8] = 255;
        n += k;
    } else {
        yeye__pl_mpw w;
        uint8_t a;
        w.p = o + n; w.cap = cap - n; w.n = 0; w.err = 0;
        yeye__pl_mpw_map(&w, 7);
        yeye__pl_mpw_cstr(&w, "norm_pos"); a = 0x92; yeye__pl_mpw_raw(&w, &a, 1);
        yeye__pl_mpw_f64(&w, 0.25); yeye__pl_mpw_f64(&w, 0.75);
        yeye__pl_mpw_cstr(&w, "confidence"); yeye__pl_mpw_f64(&w, 0.9);
        yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, v % 3 == 0 ? 4.5e9 : 12345.678);
        yeye__pl_mpw_cstr(&w, "id"); yeye__pl_mpw_f64(&w, 1.0);
        yeye__pl_mpw_cstr(&w, "duration"); yeye__pl_mpw_f64(&w, v % 3 == 0 ? 1e12 : 300.5);
        yeye__pl_mpw_cstr(&w, "diameter_3d"); yeye__pl_mpw_f64(&w, 3.5);
        yeye__pl_mpw_cstr(&w, "subject"); yeye__pl_mpw_cstr(&w, "calibration.failed");
        n += w.n;
    }
    return n;
}

static size_t seed_core(int which, uint8_t* o, size_t cap) {
    size_t n = 1;
    o[0] = (uint8_t)(which & 7);
    switch (which & 7) {
    case 0: {
        yeye__pl_mpw w;
        uint8_t a;
        w.p = o + 1; w.cap = cap - 1; w.n = 0; w.err = 0;
        yeye__pl_mpw_map(&w, 7);
        yeye__pl_mpw_cstr(&w, "topic"); yeye__pl_mpw_cstr(&w, which & 8 ? "fixations" : "gaze.3d.01.");
        yeye__pl_mpw_cstr(&w, "norm_pos"); a = 0x92; yeye__pl_mpw_raw(&w, &a, 1);
        yeye__pl_mpw_f64(&w, 0.25); yeye__pl_mpw_f64(&w, 0.75);
        yeye__pl_mpw_cstr(&w, "confidence"); yeye__pl_mpw_f64(&w, 0.9);
        yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 12345.678);
        yeye__pl_mpw_cstr(&w, "id"); yeye__pl_mpw_i64(&w, 3);
        yeye__pl_mpw_cstr(&w, "duration"); yeye__pl_mpw_f64(&w, 300.5);
        yeye__pl_mpw_cstr(&w, "base_data");
        { uint8_t b[] = { 0x91, 0x82, 0xa1, 'a', 0x93, 0x01, 0xcb, 0x40, 0, 0, 0, 0, 0, 0, 0, 0xc0, 0xa4, 't', 'y', 'p', 'e', 0xa5, 'o', 'n', 's', 'e', 't' };
          yeye__pl_mpw_raw(&w, b, sizeof b); }
        n += w.n;
        break;
    }
    case 1: {
        int k;
        o[n++] = 1;  /* odd: no greeting prepended, so give one */
        yeye__pl_zmtp_greeting(o + n); n += 64;
        k = yeye__pl_zmtp_ready(o + n, cap - n, "XPUB"); n += (size_t)k;
        n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x01, "gaze.3d.01.", 11);
        n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x01, "\x81\xa1t\xcb\x40\0\0\0\0\0\0\0", 12);
        {
            static uint8_t big[400];
            n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x00, big, sizeof big);
        }
        n += (size_t)yeye__pl_zmtp_frame(o + n, cap - n, 0x04, "\x04PING\x00\x10" "ab", 9);
        break;
    }
    case 2: {
        const char* s = which & 8 ?
            "RTSP/1.0 200 OK\r\nCSeq: 4\r\nSession: 12AB;timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n\r\n"
            "$\x00\x00\x05" "abcde$\x01\x00\x01" "zRTSP/1.0 200 OK\r\nCSeq: 5\r\nContent-Length: 3\r\n\r\nv=0" :
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n4\r\n{\"a\"\r\n2;x\r\n:1\r\n1\r\n}\r\n0\r\n\r\n";
        size_t k = strlen(s) + (which & 8 ? 10 : 0);  /* the RTSP seed has NULs */
        memcpy(o + n, s, k);
        n += k;
        break;
    }
    case 3: {
        const char* s = "v=0\r\no=- 0 0 IN IP4 1.2.3.4\r\ns=x\r\na=control:rtsp://1.2.3.4/s\r\nt=0 0\r\n"
                        "m=application 0 RTP/AVP 96\r\na=rtpmap:96 com.pupillabs.gaze1/90000\r\na=control:track1\r\n";
        memcpy(o + n, s, strlen(s));
        n += strlen(s);
        break;
    }
    case 4: {
        uint8_t* q = o + n;
        if (which & 8) {   /* RR + SR + SDES */
            memset(q, 0, 56);
            q[0] = 0x80; q[1] = 201; yeye__pl_put16(q + 2, 1);
            q[8] = 0x80; q[9] = 200; yeye__pl_put16(q + 10, 6); yeye__pl_put32(q + 16, 3974157525u);
            q[36] = 0x81; q[37] = 202; yeye__pl_put16(q + 38, 4); q[44] = 1; q[45] = 4; memcpy(q + 46, "mock", 4);
            n += 56;
        } else {
            q[0] = 0x80 | 0x10 | 0x01; q[1] = 96; yeye__pl_put16(q + 2, 7); yeye__pl_put32(q + 4, 1000);
            yeye__pl_put32(q + 8, 42); yeye__pl_put32(q + 12, 9); yeye__pl_put16(q + 16, 0xbede); yeye__pl_put16(q + 18, 1);
            yeye__pl_put32(q + 20, 0); memset(q + 24, 0x41, 9);
            n += 33;
        }
        break;
    }
    case 5: {
        static const size_t lens[] = { 9, 17, 25, 65, 89, 105, 60, 12, 20, 16 };
        size_t k = lens[(unsigned)(which >> 3) % 10u];
        memset(o + n, 0x42, k);
        if (k == 60) yeye__pl_put32(o + n, 1);
        if (k == 12) yeye__pl_put32(o + n, 3);
        if (k == 20) yeye__pl_put32(o + n, 4);
        n += k;
        break;
    }
    case 6: {
        const char* s =
            "{\"message\": \"Success\", \"result\": [{\"model\": \"Phone\", \"data\": {\"device_id\": \"a\\u0041\", "
            "\"time_echo_port\": 12321, \"ip\": \"10.0.0.2\"}}, {\"model\": \"Sensor\", \"data\": {\"sensor\": \"gaze\", "
            "\"conn_type\": \"DIRECT\", \"connected\": true, \"port\": 8086, \"params\": \"camera=gaze\", \"x\": [1, [2, {}]]}}, "
            "{\"model\": \"Recording\", \"data\": {\"id\": \"r\", \"action\": \"START\"}}]}";
        memcpy(o + n, s, strlen(s));
        n += strlen(s);
        break;
    }
    default: {
        static const char* const v[] = { "2819474.1063184", "-1.5e-05", "1797168725.4704127", "0.0000000005" };
        const char* s = v[(unsigned)(which >> 3) % 4u];
        memcpy(o + n, s, strlen(s));
        n += strlen(s);
        break;
    }
    }
    return n;
}
#endif

#if defined(YSP_FUZZ_REPLAY)
int main(int argc, char** argv) {
    static uint8_t b[1 << 20];
    int i;
    for (i = 1; i < argc; i++) {
        FILE* fh = fopen(argv[i], "rb");
        size_t n;
        if (!fh) continue;
        n = fread(b, 1, sizeof b, fh);
        fclose(fh);
        run_one(b, n);
    }
    printf("eye_fuzz replay: %d files\n", argc - 1);
    return 0;
}
#elif defined(YSP_FUZZ_SELF)
static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint64_t mix(void) {
    uint64_t z = (g_rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
int main(int argc, char** argv) {
    static uint8_t buf[1 << 14];
    static const char* const name[NT] = { "msgpack", "zmtp", "http/rtsp", "sdp", "rtp/rtcp", "neon payloads", "json",
                                          "seconds", "rep reply", "items" };
    long long per = argc > 1 ? atoll(argv[1]) : 100000, it;
    int t;
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    if (per == 0) {
        int i;
        for (i = 0; i < NT * 16; i++) run_one(buf, seed(i, buf, sizeof buf));
        printf("eye_fuzz: %d seeds\n", NT * 16);
        return 0;
    }
    for (t = 0; t < NT; t++) {
        for (it = 0; it < per; it++) {
            size_t n, k;
            uint64_t m = mix();
            if (m % 8 == 0) {
                n = 1 + (size_t)(mix() % 1024);
                for (k = 0; k < n; k++) buf[k] = (uint8_t)mix();
                buf[0] = (uint8_t)((buf[0] & ~15u) | (unsigned)t);
            } else {
                int edits = 1 + (int)(mix() % 8), e;
                n = seed(t + NT * (int)((m >> 8) % 16u), buf, sizeof buf);
                for (e = 0; e < edits; e++) {
                    size_t at = 1 + (size_t)(mix() % (n > 1 ? n - 1 : 1));
                    switch (mix() % 6) {
                    case 0: case 1: if (at < n) buf[at] = (uint8_t)mix(); break;
                    case 2: if (at < n) buf[at] ^= (uint8_t)(1u << (mix() % 8)); break;
                    case 3: if (n + 1 < sizeof buf) { memmove(buf + at + 1, buf + at, n - at); buf[at] = (uint8_t)mix(); n++; } break;
                    case 4: if (n > 2 && at < n) { memmove(buf + at, buf + at + 1, n - at - 1); n--; } break;
                    default: if (at < n) n = at; break;  /* truncate */
                    }
                }
            }
            run_one(buf, n);
        }
        printf("eye_fuzz %-13s %lld inputs, %llu accepted by the parser\n", name[t], per, g_ok[t]);
    }
    return 0;
}
#elif defined(YSP_FUZZ_SEEDS)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 14];
    int i;
    if (argc < 2) { fprintf(stderr, "usage: seeds DIR\n"); return 1; }
    for (i = 0; i < NT * 16; i++) {
        char path[1024];
        FILE* f;
        size_t n = seed(i, buf, sizeof buf);
        snprintf(path, sizeof path, "%s/seed_%d_%03d", argv[1], i % NT, i);
        f = fopen(path, "wb");
        if (!f) return 1;
        fwrite(buf, 1, n, f);
        fclose(f);
    }
    return 0;
}
#endif
