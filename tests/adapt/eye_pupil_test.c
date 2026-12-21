/* eye_pupil_test.c - ysp/eye.h's Pupil Labs backends (Neon, Core).
 *
 *   eye_pupil_test unit
 *       the wire formats on fixed vectors (no network)
 *   eye_pupil_test core PORT OUT.tsv normal|die|freeze|big|negative|hostile|slowclose
 *   eye_pupil_test neon PORT OUT.tsv tcp|udp normal|die|freeze|unplugged|noevents|slowclose|swap|wrongunit|longserial
 *       the backend through the public API (yeye_open ... yeye_close)
 *       against tests/eye/mock_pupil_core.py or mock_neon.py;
 *       tests/eye/run_pupil_tests.py starts the mocks and compares OUT.tsv
 *       with what the mock sent
 *   eye_pupil_test live
 *       runs run_pupil_tests.py --quick on this binary (uv, pyzmq and
 *       msgpack); exits 77 when uv is not there, and on Windows, where
 *       the mocks have not run
 *   eye_pupil_test
 *       unit, then live when YEYE_PUPIL_LIVE=1 (the mutants set it)
 *
 * Build (repository root; Windows: add -lws2_32):
 *     gcc -std=c99 -O2 -Iinclude tests/adapt/eye_pupil_test.c -o eye_pupil_test -lm -ldl -lpthread
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* The network code's clocks through the header's test seams (v0.12.1):
 * the real clocks until a test arms a stall (pl_tick). long long, as
 * <stdint.h> before the header would come before its feature macros. */
static long long pl_real(void);
static long long pl_now(void);
#define YEYE__PL_REAL() ((int64_t)pl_real())
#define YEYE__PL_NOW() ((int64_t)pl_now())
/* macOS's poll() on every platform, through the header's seam (v0.12.2):
 * XNU's poll_nocancel() registers each entry as a kevent, and a second
 * entry for one socket and filter updates the first one's index, so only
 * the last entry of a socket gets revents. */
static int pl_poll(void* pf, int n, int ms);
#define YEYE__PL_POLL(pf, n, ms) pl_poll((pf), (int)(n), (ms))
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int g_fail = 0, g_checks = 0;

/* Entries the poll emulation found named twice. Written only then, so a
 * correct header leaves it unshared between threads. */
static int g_poll_dups = 0;
static int pl_poll(void* v, int n, int ms) {
    yeye__pl_pollfd* pf = (yeye__pl_pollfd*)v;
    int i, j, dup = 0, rc = YEYE__PL_POLL_OS(pf, n, ms);
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
            if (pf[j].fd == pf[i].fd && (pf[j].events & pf[i].events)) {
                dup++;
                if (rc > 0) pf[i].revents = 0;
                break;
            }
    if (dup) g_poll_dups += dup;
    if (rc <= 0) return rc;
    for (rc = 0, i = 0; i < n; i++) rc += pf[i].revents != 0;
    return rc;
}

#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* ------------------------------------------------------------------ unit */

static size_t put_f32(uint8_t* p, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    yeye__pl_put32(p, u);
    return 4;
}

static void unit_msgpack(void) {
    /* {"topic": "gaze.3d.01.", "norm_pos": [0.25, 0.75], "confidence": 0.5,
     *  "timestamp": 1234.5, "base_data": [{"a": [1, 2, {"b": nil}]}],
     *  "gaze_point_3d": [1, -2, 300.5]} as msgpack */
    uint8_t b[256];
    size_t n = 0;
    yeye__pl_mpw w;
    yeye__pl_sample s;
    int rc;
    w.p = b; w.cap = sizeof b; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 6);
    yeye__pl_mpw_cstr(&w, "topic"); yeye__pl_mpw_cstr(&w, "gaze.3d.01.");
    yeye__pl_mpw_cstr(&w, "norm_pos");
    { uint8_t a = 0x92; yeye__pl_mpw_raw(&w, &a, 1); }
    yeye__pl_mpw_f64(&w, 0.25); yeye__pl_mpw_f64(&w, 0.75);
    yeye__pl_mpw_cstr(&w, "confidence");
    { uint8_t f[5] = { 0xca, 0x3f, 0x00, 0x00, 0x00 }; yeye__pl_mpw_raw(&w, f, 5); }  /* float32 0.5 */
    yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 1234.5);
    yeye__pl_mpw_cstr(&w, "base_data");
    { uint8_t a[] = { 0x91, 0x81, 0xa1, 'a', 0x93, 0x01, 0xd1, 0xff, 0xfe, 0x81, 0xa1, 'b', 0xc0 }; yeye__pl_mpw_raw(&w, a, sizeof a); }
    yeye__pl_mpw_cstr(&w, "gaze_point_3d");
    { uint8_t a[] = { 0x93, 0x01, 0xfe }; yeye__pl_mpw_raw(&w, a, sizeof a); }
    yeye__pl_mpw_f64(&w, 300.5);
    CHECK(!w.err);
    n = w.n;
    rc = yeye__pl_core_decode("gaze.3d.01.", 11, b, n, &s);
    CHECK(rc == 1);
    CHECK(s.kind == YEYE__PL_K_GAZE && s.eye == YEYE__PL_EYE_BOTH);
    CHECK(s.t_s == 1234.5 && s.t_ns == 1234500000000LL);
    CHECK(s.x == 0.25f && s.y == 0.75f && s.conf == 0.5f);
    CHECK((s.flags & YEYE__PL_F_GAZE3D) && s.gaze3d[0] == 1.0f && s.gaze3d[1] == -2.0f && s.gaze3d[2] == 300.5f);
    /* every truncation is refused, never read past */
    {
        size_t k;
        int bad = 0;
        for (k = 0; k < n; k++) {
            uint8_t* c = (uint8_t*)malloc(k ? k : 1);
            if (k) memcpy(c, b, k);
            if (yeye__pl_core_decode("gaze.3d.01.", 11, c, k, &s) >= 0) bad++;
            free(c);
        }
        CHECK(bad == 0);
    }
    /* topics: eye0 is the right eye */
    CHECK(yeye__pl_core_decode("gaze.2d.0.", 10, b, n, &s) == 1 && s.eye == YEYE__PL_EYE_RIGHT);
    CHECK(yeye__pl_core_decode("gaze.2d.1.", 10, b, n, &s) == 1 && s.eye == YEYE__PL_EYE_LEFT);
    CHECK(yeye__pl_core_decode("notify.x", 8, b, n, &s) == 1 && s.kind == YEYE__PL_K_NOTE && s.text_len == 1);
    CHECK(yeye__pl_core_decode("frame.world", 11, b, n, &s) == 0);
    /* skip of a hostile count: array32 of 2^32-1 items in 6 bytes */
    {
        uint8_t h[] = { 0xdd, 0xff, 0xff, 0xff, 0xff, 0x00 };
        yeye__pl_mp r;
        yeye__pl_mp_init(&r, h, sizeof h);
        CHECK(yeye__pl_mp_skip(&r) == YEYE__PL_E_SHORT);
    }
    /* ints: negative fixint, int8, uint64 max, int64 min */
    {
        uint8_t h[] = { 0xe0, 0xd0, 0x80, 0xcf, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                        0xd3, 0x80, 0, 0, 0, 0, 0, 0, 0 };
        yeye__pl_mp r;
        yeye__pl_mpv v;
        yeye__pl_mp_init(&r, h, sizeof h);
        CHECK(yeye__pl_mp_read(&r, &v) == 0 && v.i == -32);
        CHECK(yeye__pl_mp_read(&r, &v) == 0 && v.i == -128);
        CHECK(yeye__pl_mp_read(&r, &v) == 0 && v.i == INT64_MAX && v.d > 1.8e19);
        CHECK(yeye__pl_mp_read(&r, &v) == 0 && v.i == INT64_MIN);
        CHECK(r.i == sizeof h);
    }
    /* the annotation round trip */
    {
        uint8_t m[256];
        int k = yeye__pl_core_annotation(m, sizeof m, "target_on", 98765.4321, 0.0, 12);
        CHECK(k > 0);
        CHECK(yeye__pl_core_decode("annotation", 10, m, (size_t)k, &s) == 1);
        CHECK(s.kind == YEYE__PL_K_ANNOTATION && s.t_s == 98765.4321 && s.text_len == 9 &&
              memcmp(s.text, "target_on", 9) == 0);
        CHECK(yeye__pl_core_annotation(m, 20, "target_on", 1.0, 0.0, -1) == YEYE__PL_E_BIG);
    }
}

static void unit_fixtrack(void) {
    yeye__pl_fixtrack f;
    yeye__pl_sample in, out[2];
    memset(&f, 0, sizeof f);
    memset(&in, 0, sizeof in);
    in.kind = YEYE__PL_K_FIX_UPDATE;
    in.seq = 7; in.t_ns = 1000; in.end_ns = 3000; in.t_s = 1e-6;
    CHECK(yeye__pl_fixtrack_feed(&f, &in, out) == 1 && out[0].kind == YEYE__PL_K_FIX_ONSET && out[0].t_ns == 1000);
    in.t_ns = 1500; in.end_ns = 3500;
    CHECK(yeye__pl_fixtrack_feed(&f, &in, out) == 0);
    in.t_ns = 1600; in.end_ns = 3200;   /* an update that ends earlier: the end stays */
    CHECK(yeye__pl_fixtrack_feed(&f, &in, out) == 0);
    in.seq = 8; in.t_ns = 5000; in.end_ns = 7000;
    CHECK(yeye__pl_fixtrack_feed(&f, &in, out) == 2);
    CHECK(out[0].kind == YEYE__PL_K_FIXATION && out[0].t_ns == 1000 && out[0].end_ns == 3500 && out[0].seq == 7);
    CHECK(out[1].kind == YEYE__PL_K_FIX_ONSET && out[1].seq == 8);
    CHECK(yeye__pl_fixtrack_tick(&f, 7100, 200, out) == 0);
    CHECK(yeye__pl_fixtrack_tick(&f, 7300, 200, out) == 1 && out[0].end_ns == 7000);
}

static void unit_seconds(void) {
    static const struct { const char* s; int64_t ns; double d; } v[] = {
        { "1234.5678", 1234567800000LL, 1234.5678 },
        { "2819474.1063184", 2819474106318400LL, 2819474.1063184 },
        { "-0.25", -250000000LL, -0.25 },
        { "1e-05", 10000LL, 1e-05 },
        { "1.5e+3", 1500000000000LL, 1500.0 },
        { "0.0", 0, 0.0 },
        { "0.0000000004", 0, 4e-10 },
        { "0.0000000005", 1, 5e-10 },
        { "1797168725.4704127", 1797168725470412700LL, 1797168725.4704127 },
        { "12.3456789012345678", 12345678901LL, 12.345678901234568 },
    };
    size_t i;
    for (i = 0; i < sizeof v / sizeof v[0]; i++) {
        double d = 0;
        int64_t ns = 0;
        int rc = yeye__pl_parse_seconds(v[i].s, strlen(v[i].s), &d, &ns);
        CHECK(rc == 0);
        if (ns != v[i].ns || d != v[i].d) {
            fprintf(stderr, "  seconds '%s': ns %lld (want %lld), d %.17g (want %.17g)\n", v[i].s, (long long)ns,
                    (long long)v[i].ns, d, v[i].d);
            g_fail++;
        }
    }
    {
        double d;
        int64_t ns;
        CHECK(yeye__pl_parse_seconds("inf", 3, &d, &ns) < 0);
        CHECK(yeye__pl_parse_seconds("1.2.3", 5, &d, &ns) < 0);
        CHECK(yeye__pl_parse_seconds("1e99", 4, &d, &ns) < 0);
        CHECK(yeye__pl_parse_seconds("", 0, &d, &ns) < 0);
    }
    {
        /* a message's float timestamp: rounded half away from zero, as
         * run_pupil_tests.py's s_to_ns, so a gaze time matches the mock's */
        int64_t ns = 0;
        CHECK(yeye__pl_s_to_ns(1.0000000007, &ns) && ns == 1000000001LL);
        CHECK(yeye__pl_s_to_ns(-1.0000000007, &ns) && ns == -1000000001LL);
        CHECK(yeye__pl_s_to_ns(2.5e-9, &ns) && ns == 3);
        CHECK(!yeye__pl_s_to_ns(1e300, &ns) && ns == 0);
    }
}

static void unit_zmtp(void) {
    /* a peer's greeting, READY (REP), then [empty][reply "4242"] fed one
     * byte at a time, then a message too big for the buffer, then one more */
    uint8_t s[2048], buf[64];
    size_t n = 0, i;
    int k, ev_greet = 0, ev_cmd = 0, ev_msg = 0;
    yeye__pl_zmtp_rx z;
    yeye__pl_zmtp_greeting(s);
    s[11] = 1;  /* a 3.1 peer */
    n = 64;
    k = yeye__pl_zmtp_ready(s + n, sizeof s - n, "REP");
    CHECK(k > 0);
    n += (size_t)k;
    n += (size_t)yeye__pl_zmtp_frame(s + n, sizeof s - n, 0x01, "", 0);
    n += (size_t)yeye__pl_zmtp_frame(s + n, sizeof s - n, 0x00, "4242", 4);
    {   /* 300 bytes: a long frame, too big for 64 */
        static uint8_t big[300];
        n += (size_t)yeye__pl_zmtp_frame(s + n, sizeof s - n, 0x00, big, sizeof big);
    }
    n += (size_t)yeye__pl_zmtp_frame(s + n, sizeof s - n, 0x01, "t", 1);
    n += (size_t)yeye__pl_zmtp_frame(s + n, sizeof s - n, 0x00, "pl", 2);
    yeye__pl_zmtp_rx_init(&z, buf, sizeof buf);
    for (i = 0; i < n;) {
        size_t used = 0;
        int ev = yeye__pl_zmtp_rx_feed(&z, s + i, 1, &used);
        CHECK(ev >= 0);
        if (ev < 0) break;
        i += used ? used : 1;
        if (ev == YEYE__PL_Z_GREETING) ev_greet++;
        if (ev == YEYE__PL_Z_COMMAND) {
            const char* name = NULL;
            const uint8_t* body = NULL;
            const uint8_t* v = NULL;
            size_t bn = 0;
            int nl = yeye__pl_zmtp_cmd_name(z.cmd, z.cmd_n, &name, &body, &bn);
            CHECK(nl == 5 && memcmp(name, "READY", 5) == 0);
            CHECK(yeye__pl_zmtp_prop(body, bn, "socket-type", &v) == 3 && memcmp(v, "REP", 3) == 0);
            ev_cmd++;
        }
        if (ev == YEYE__PL_Z_MESSAGE) {
            ev_msg++;
            if (ev_msg == 1) CHECK(z.nparts == 2 && z.len[0] == 0 && z.len[1] == 4 && memcmp(buf + z.off[1], "4242", 4) == 0);
            if (ev_msg == 2) CHECK(z.truncated && z.dropped == 1);
            if (ev_msg == 3) CHECK(!z.truncated && z.nparts == 2 && memcmp(buf + z.off[1], "pl", 2) == 0);
        }
    }
    CHECK(ev_greet == 1 && ev_cmd == 1 && ev_msg == 3);
    CHECK(z.peer_major == 3 && z.peer_minor == 1);
    /* a non-ZMTP peer is refused at its first byte */
    {
        size_t used;
        yeye__pl_zmtp_rx_init(&z, buf, sizeof buf);
        CHECK(yeye__pl_zmtp_rx_feed(&z, (const uint8_t*)"HTTP/1.1", 8, &used) == YEYE__PL_E_BAD);
    }
}

static void unit_http(void) {
    char r[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n"
               "5\r\n{\"a\":\r\n3;ext=1\r\n 1}\r\n0\r\n\r\n";
    yeye__pl_http h;
    int hl = yeye__pl_http_head(r, strlen(r), &h);
    size_t on = 0;
    CHECK(hl > 0 && h.status == 200 && h.chunked && h.content_length == -1);
    /* incomplete: left alone */
    CHECK(yeye__pl_http_dechunk(r + hl, strlen(r) - (size_t)hl - 3, &on) == YEYE__PL_E_SHORT);
    CHECK(memcmp(r + hl, "5\r\n", 3) == 0);
    CHECK(yeye__pl_http_dechunk(r + hl, strlen(r) - (size_t)hl, &on) > 0 && on == 8 && memcmp(r + hl, "{\"a\": 1}", 8) == 0);
    {
        const char* t = "RTSP/1.0 200 OK\r\nCSeq: 3\r\nSession: 1A2B3C4D;timeout=30\r\n"
                        "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\nContent-Length: 4\r\n\r\nv=0\n$";
        int kind, chan, u;
        char id[32];
        int to = 0, a = 0, b = 0;
        u = yeye__pl_rtsp_unit(t, strlen(t), &kind, &chan, &h);
        CHECK(u == (int)strlen(t) - 1 && kind == 2 && h.rtsp && h.cseq == 3);
        CHECK(yeye__pl_rtsp_session(h.session, id, sizeof id, &to) == 8 && strcmp(id, "1A2B3C4D") == 0 && to == 30);
        CHECK(yeye__pl_rtsp_pair(h.transport, "interleaved", &a, &b) == 1 && a == 0 && b == 1);
        CHECK(yeye__pl_rtsp_unit(t + u, 1, &kind, &chan, &h) == YEYE__PL_E_SHORT);
        CHECK(yeye__pl_rtsp_unit("$\x01\x00\x02xy", 6, &kind, &chan, &h) == 6 && kind == 1 && chan == 1);
    }
    CHECK(yeye__pl_http_head("HTTP/1.1 20 OK\r\n\r\n", 18, &h) == YEYE__PL_E_BAD);
    {
        const char* dup = "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n";
        CHECK(yeye__pl_http_head(dup, strlen(dup), &h) == YEYE__PL_E_BAD);
    }
}

static void unit_sdp_url(void) {
    const char* sdp = "v=0\r\no=- 0 0 IN IP4 1.2.3.4\r\ns=x\r\na=control:*\r\nt=0 0\r\n"
                      "m=application 0 RTP/AVP 96\r\na=rtpmap:96 com.pupillabs.gaze1/90000\r\na=control:trackID=0\r\n";
    yeye__pl_sdp s;
    char u[128];
    CHECK(yeye__pl_sdp_parse(sdp, strlen(sdp), &s) == 0 && s.pt == 96 && s.clock_rate == 90000 &&
          strcmp(s.control, "*") == 0 && strcmp(s.encoding, "com.pupillabs.gaze1") == 0);
    CHECK(yeye__pl_rtsp_mix_url("rtsp://h:1/?camera=gaze", "*", u, sizeof u) > 0 && strcmp(u, "rtsp://h:1/?camera=gaze") == 0);
    CHECK(yeye__pl_rtsp_mix_url("rtsp://h:1/x", "trackID=0", u, sizeof u) > 0 && strcmp(u, "rtsp://h:1/x/trackID=0") == 0);
    CHECK(yeye__pl_rtsp_mix_url("rtsp://h:1/x/", "/t", u, sizeof u) > 0 && strcmp(u, "rtsp://h:1/x//t") == 0);
}

static void unit_rtp(void) {
    uint8_t p[64], c[64];
    yeye__pl_rtp r;
    yeye__pl_sr sr;
    size_t n;
    /* V=2, P=1, X=1, CC=1, M=1, PT=96 */
    p[0] = 0x80 | 0x20 | 0x10 | 0x01; p[1] = 0x80 | 96;
    yeye__pl_put16(p + 2, 65535); yeye__pl_put32(p + 4, 0xfffffff0u); yeye__pl_put32(p + 8, 0x11223344u);
    yeye__pl_put32(p + 12, 0xdeadbeefu);                     /* CSRC */
    yeye__pl_put16(p + 16, 0xbede); yeye__pl_put16(p + 18, 1); /* extension, 1 word */
    yeye__pl_put32(p + 20, 0);
    memcpy(p + 24, "abc", 3);
    p[27] = 0; p[28] = 0; p[29] = 3;                          /* 3 bytes of padding */
    n = 30;
    CHECK(yeye__pl_rtp_parse(p, n, &r) == 0 && r.payload_n == 3 && memcmp(r.payload, "abc", 3) == 0 &&
          r.seq == 65535 && r.pt == 96 && r.marker == 1 && r.ssrc == 0x11223344u);
    p[29] = 200;
    CHECK(yeye__pl_rtp_parse(p, n, &r) == YEYE__PL_E_BAD);
    p[29] = 0;   /* the padding count counts itself: 0 is malformed */
    CHECK(yeye__pl_rtp_parse(p, n, &r) == YEYE__PL_E_BAD);
    /* RR then SR in one compound packet */
    c[0] = 0x80; c[1] = 201; yeye__pl_put16(c + 2, 1); yeye__pl_put32(c + 4, 1);
    c[8] = 0x80; c[9] = 200; yeye__pl_put16(c + 10, 6);
    yeye__pl_put32(c + 12, 0x11223344u);
    yeye__pl_put32(c + 16, 3974157525u); yeye__pl_put32(c + 20, 0x80000000u);  /* 2025-12-07T...: x.5 s */
    yeye__pl_put32(c + 24, 0xfffffff0u);
    yeye__pl_put32(c + 28, 0); yeye__pl_put32(c + 32, 0);
    CHECK(yeye__pl_rtcp_sr(c, 36, &sr) == 1 && sr.rtp_ts == 0xfffffff0u);
    CHECK(sr.unix_ns == (3974157525LL - 2208988800LL) * 1000000000LL + 500000000LL);
    /* 90 kHz: 32 ticks past the report across the wrap is 355555 ns */
    CHECK(yeye__pl_rtp_unix_ns(&sr, 90000, 0x10u) - sr.unix_ns == (32LL * 1000000000LL) / 90000);
    CHECK(yeye__pl_rtp_unix_ns(&sr, 90000, 0xffffffe0u) - sr.unix_ns == -(16LL * 1000000000LL) / 90000);
    /* era 1: 2036-02-08 */
    CHECK(yeye__pl_ntp_unix_ns(100u, 0) == (100LL + 4294967296LL - 2208988800LL) * 1000000000LL);
    CHECK(yeye__pl_rtcp_sr(c, 35, &sr) == YEYE__PL_E_SHORT);
}

/* desc.serial (v0.2.0): refused at open where the backend reports no
 * serial; a module serial that does not fit 63 characters is dropped. */
static void unit_serial(void) {
    static yeye_tracker e;
    static const char* const fmt = "{\"message\": \"Success\", \"result\": [{\"model\": \"Phone\", \"data\": "
        "{\"device_id\": \"x\"}}, {\"model\": \"Hardware\", \"data\": {\"module_serial\": \"%s\"}}]}";
    char body[512], ser[80];
    yeye__pl_neon_status st;
    yeye_desc d;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_PUPIL_CORE;
    d.device = 1;
    d.manual = true;
    d.serial = "ABC";
    CHECK(!yeye_open(&e, &d));
    CHECK(strstr(yeye_error(&e), "desc.serial: pupil_core reports no serial") != NULL);
    d.serial = "";   /* empty: any unit */
    CHECK(yeye_open(&e, &d));
    yeye_close(&e);
    d.backend = YEYE_BACKEND_PUPIL_NEON;
    d.address = "127.0.0.1";
    memset(ser, 'A', 64);
    ser[64] = '\0';
    d.serial = ser;
    CHECK(!yeye_open(&e, &d));
    CHECK(strstr(yeye_error(&e), "desc.serial: at most 63 characters") != NULL);
    ser[63] = '\0';
    CHECK(yeye_open(&e, &d));
    yeye_close(&e);
    /* the status: 63 characters kept, 64 and 70 dropped, not cut */
    ser[63] = '\0';
    snprintf(body, sizeof body, fmt, ser);
    CHECK(yeye__pl_neon_status_parse(body, strlen(body), &st) == 0 && strcmp(st.module_serial, ser) == 0 && !st.serial_long);
    memset(ser, 'B', 70);
    ser[70] = '\0';
    snprintf(body, sizeof body, fmt, ser);
    CHECK(yeye__pl_neon_status_parse(body, strlen(body), &st) == 0 && st.module_serial[0] == 0 && st.serial_long);
    ser[64] = '\0';
    snprintf(body, sizeof body, fmt, ser);
    CHECK(yeye__pl_neon_status_parse(body, strlen(body), &st) == 0 && st.module_serial[0] == 0 && st.serial_long);
}

static void unit_neon(void) {
    static const size_t lens[6] = { 9, 17, 25, 65, 89, 105 };
    uint8_t p[128];
    yeye__pl_sample s;
    size_t i, k;
    for (i = 0; i < 6; i++) {
        size_t n = lens[i], o = 0;
        memset(p, 0, sizeof p);
        if (n == 17) {
            o += put_f32(p + o, 10.f); o += put_f32(p + o, 20.f); p[o++] = 255;
            o += put_f32(p + o, 30.f); o += put_f32(p + o, 40.f);
        } else {
            o += put_f32(p + o, 100.5f); o += put_f32(p + o, 200.25f); p[o++] = 255;
            for (k = 0; o < n; k++) o += put_f32(p + o, (float)k);
        }
        CHECK(o == n);
        CHECK(yeye__pl_neon_gaze(p, n, 77, &s) == 1 && s.t_ns == 77 && (s.flags & YEYE__PL_F_WORN));
        if (n == 17) CHECK(s.mono[0] == 10.f && s.mono[3] == 40.f && s.x == 20.f && s.y == 30.f);
        else CHECK(s.x == 100.5f && s.y == 200.25f);
        if (n == 25) CHECK(s.mono[0] == 0.f && s.mono[3] == 3.f);
        if (n >= 65) CHECK(s.pupil_mm[0] == 0.f && s.eyeball[0] == 1.f && s.optical[2] == 6.f && s.pupil_mm[1] == 7.f &&
                          s.eyeball[3] == 8.f && s.optical[5] == 13.f);
        if (n >= 89) CHECK(s.eyelid[0] == 14.f && s.eyelid[5] == 19.f);
        if (n == 105) CHECK(s.mono[0] == 20.f && s.mono[3] == 23.f);
        CHECK(yeye__pl_neon_gaze(p, n - 1, 0, &s) == YEYE__PL_E_BAD);
    }
    /* eye events */
    memset(p, 0, sizeof p);
    yeye__pl_put32(p, 1); yeye__pl_put64(p + 4, 1744625967695094306ULL); yeye__pl_put64(p + 12, 1744625968135465306ULL);
    for (k = 0; k < 10; k++) put_f32(p + 20 + 4 * k, (float)(k + 1));
    CHECK(yeye__pl_neon_eye_event(p, 60, &s) == 1 && s.kind == YEYE__PL_K_FIXATION && s.t_ns == 1744625967695094306LL &&
          s.end_ns == 1744625968135465306LL && s.ev[0] == 1.f && s.ev[9] == 10.f && s.x == 5.f && s.y == 6.f);
    CHECK(yeye__pl_neon_eye_event(p, 59, &s) == YEYE__PL_E_BAD);
    yeye__pl_put32(p, 2);
    CHECK(yeye__pl_neon_eye_event(p, 12, &s) == 1 && s.kind == YEYE__PL_K_SAC_ONSET);
    yeye__pl_put32(p, 4);
    CHECK(yeye__pl_neon_eye_event(p, 20, &s) == 1 && s.kind == YEYE__PL_K_BLINK && s.end_ns == 1744625968135465306LL);
    yeye__pl_put32(p, 5);
    CHECK(yeye__pl_neon_eye_event(p, 4, &s) == 1 && s.kind == YEYE__PL_K_KEEPALIVE);
    yeye__pl_put32(p, 6);
    CHECK(yeye__pl_neon_eye_event(p, 12, &s) == YEYE__PL_E_BAD);
    /* time echo */
    {
        uint8_t a[16];
        uint64_t ms = 0;
        yeye__pl_put64(a, 42); yeye__pl_put64(a + 8, 1744625968135ULL);
        CHECK(yeye__pl_te_reply(a, 16, 42, &ms) == 0 && ms == 1744625968135ULL);
        CHECK(yeye__pl_te_reply(a, 16, 43, &ms) == YEYE__PL_E_PROTO);
        CHECK(yeye__pl_te_reply(a, 15, 42, &ms) == YEYE__PL_E_SHORT);
    }
    /* status */
    {
        const char* js =
            "{\"message\": \"Success\", \"result\": [{\"model\": \"Phone\", \"data\": {\"battery_level\": 87, "
            "\"device_id\": \"abc\\\"d\", \"device_name\": \"N\\u00e9on\", \"ip\": \"10.0.0.2\", \"time_echo_port\": 12321}}, "
            "{\"model\": \"Sensor\", \"data\": {\"sensor\": \"gaze\", \"conn_type\": \"WEBSOCKET\", \"connected\": true, "
            "\"port\": 1, \"ip\": \"x\", \"params\": \"no\"}}, {\"model\": \"Sensor\", \"data\": {\"sensor\": \"gaze\", "
            "\"conn_type\": \"DIRECT\", \"connected\": true, \"port\": 8086, \"ip\": \"10.0.0.2\", \"params\": "
            "\"camera=gaze&audioenable=on\", \"protocol\": \"rtsp\", \"extra\": [1, {\"deep\": [[]]}]}}, "
            "{\"model\": \"Hardware\", \"data\": {\"version\": \"2\", \"module_serial\": \"M1\"}}, "
            "{\"model\": \"Unknown\", \"data\": null}]}";
        yeye__pl_neon_status st;
        char ev[128];
        CHECK(yeye__pl_neon_status_parse(js, strlen(js), &st) == 0);
        CHECK(st.have_phone && strcmp(st.device_id, "abc\"d") == 0 && strcmp(st.device_name, "N?on") == 0);
        CHECK(st.time_echo_port == 12321 && st.battery_level == 87);
        CHECK(st.gaze.present && st.gaze.connected && st.gaze.port == 8086 &&
              strcmp(st.gaze.params, "camera=gaze&audioenable=on") == 0);
        CHECK(!st.eye_events.present && strcmp(st.module_serial, "M1") == 0);
        CHECK(yeye__pl_neon_status_parse(js, strlen(js) - 3, &st) < 0);
        CHECK(yeye__pl_neon_event_json(ev, sizeof ev, "a\"b\n", 1700000000123456789LL) > 0);
        CHECK(strcmp(ev, "{\"name\": \"a\\\"b\\u000a\", \"timestamp\": 1700000000123456789}") == 0);
    }
}

/* -------------------------------------------------------------- network */


/* What the merge added to the formats: notifications, the tick bias. */
static void unit_merge(void) {
    uint8_t m[128];
    yeye__pl_sample s;
    int k;
    /* {"subject": "calibration.failed", "reason": "Not enough ref points"} */
    yeye__pl_mpw w;
    w.p = m; w.cap = sizeof m; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 2);
    yeye__pl_mpw_cstr(&w, "subject");
    yeye__pl_mpw_cstr(&w, "calibration.failed");
    yeye__pl_mpw_cstr(&w, "reason");
    yeye__pl_mpw_cstr(&w, "Not enough ref points");
    CHECK(!w.err);
    k = yeye__pl_core_decode("notify.calibration.failed", 25, m, w.n, &s);
    CHECK(k == 1 && s.kind == YEYE__PL_K_NOTE);
    CHECK(s.text_len == 18 && memcmp(s.text, "calibration.failed", 18) == 0);
    CHECK(s.text2 && s.text2_len == 21 && memcmp(s.text2, "Not enough ref points", 21) == 0);
    /* no timestamp is needed in a notification, but a gaze datum needs one */
    k = yeye__pl_core_notify(m, sizeof m, "calibration.should_start");
    CHECK(k == 1 + 8 + 25);
    CHECK(yeye__pl_core_decode("notify.calibration.should_start", 31, m, (size_t)k, &s) == 1 && !s.text2);
    CHECK(yeye__pl_core_decode("gaze.3d.01.", 11, m, (size_t)k, &s) == YEYE__PL_E_BAD);
    CHECK(yeye__pl_core_notify(m, 8, "calibration.should_start") == YEYE__PL_E_BIG);
    /* dual monocular gaze: no binocular point */
    {
        uint8_t g[17];
        put_f32(g, 10.0f); put_f32(g + 4, 20.0f); g[8] = 255; put_f32(g + 9, 30.0f); put_f32(g + 13, 40.0f);
        CHECK(yeye__pl_neon_gaze(g, 17, 5, &s) == 1 && (s.flags & YEYE__PL_F_NOBINO));
        CHECK(yeye__pl_neon_gaze(g, 9, 5, &s) == 1 && !(s.flags & YEYE__PL_F_NOBINO));
    }
    /* the fit's ticks: negative device times and the crossing of zero */
    CHECK(yeye__dev_of_ticks(yeye__ticks(-5000000000LL)) == -5000000000LL);
    CHECK(yeye__ticks(-1) < yeye__ticks(0) && yeye__ticks(0) < yeye__ticks(1));
    CHECK(yeye__ticks(-((int64_t)1 << 61)) > 0u);
    CHECK(yeye__dev_of_ticks(yeye__ticks(1797168725000000000LL)) == 1797168725000000000LL);
    {
        /* a BRACKET fit across zero maps as a straight line */
        yrt_fit f;
        yrt_fit_desc fd;
        int i;
        int64_t worst = 0;
        memset(&fd, 0, sizeof fd);
        fd.mode = YRT_FIT_BRACKET;
        fd.ns_per_tick = 1.0;
        fd.max_width_ns = YRT_MS(5);
        CHECK(yrt_fit_open(&f, &fd));
        for (i = 0; i < 100; i++) {
            int64_t host = YRT_S(1000) + (int64_t)i * YRT_MS(100);
            int64_t dev = -YRT_S(5) + (int64_t)i * YRT_MS(100);   /* crosses 0 at i = 50 */
            yrt_fit_add(&f, yeye__ticks(dev), host + 20000, 40000);
        }
        for (i = 0; i < 100; i++) {
            int64_t dev = -YRT_S(5) + (int64_t)i * YRT_MS(100) + 12345;
            int64_t want = YRT_S(1000) + (int64_t)i * YRT_MS(100) + 12345 + 20000;
            int64_t d = yrt_fit_map(&f, yeye__ticks(dev)) - want;
            if (d < 0) d = -d;
            if (d > worst) worst = d;
        }
        printf("unit: a BRACKET fit across device time 0: worst %lld ns\n", (long long)worst);
        CHECK(worst < 1000);
    }
}

/* yeye_pupil_core_notify()'s payload (v0.7.0): the subject first, the caller's pairs
 * after it, unchanged; what Capture would misread is refused. */
static void unit_notify_merge(void) {
    uint8_t m[YEYE_PUPIL_CORE_NOTIFY_MAX + 160], p[YEYE_PUPIL_CORE_NOTIFY_MAX + 8];
    char why[96];
    yeye__pl_mpw w;
    yeye__pl_mp r;
    yeye__pl_mpv v;
    int k, i;
    /* no payload: {"subject": "ysp.x"}, as yeye__pl_core_notify() */
    k = yeye__pl_core_notify_merge(m, sizeof m, "ysp.x", NULL, 0, why, sizeof why);
    CHECK(k == 1 + 8 + 6 && m[0] == 0x81);
    /* {"label": "go", "n": [1, {"a": nil}]}: 3 pairs out, the caller's bytes
     * after the subject */
    w.p = p; w.cap = sizeof p; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 2);
    yeye__pl_mpw_cstr(&w, "label");
    yeye__pl_mpw_cstr(&w, "go");
    yeye__pl_mpw_cstr(&w, "n");
    p[w.n++] = 0x92; p[w.n++] = 0x01; p[w.n++] = 0x81; p[w.n++] = 0xa1; p[w.n++] = 'a'; p[w.n++] = 0xc0;
    CHECK(!w.err);
    k = yeye__pl_core_notify_merge(m, sizeof m, "ysp.x", p, w.n, why, sizeof why);
    CHECK(k == 1 + 8 + 6 + (int)w.n - 1);
    CHECK(m[0] == 0x83 && memcmp(m + 1, "\xa7subject\xa5ysp.x", 14) == 0 && memcmp(m + 15, p + 1, w.n - 1) == 0);
    yeye__pl_mp_init(&r, m, (size_t)k);
    CHECK(yeye__pl_mp_skip(&r) == 0 && r.i == (size_t)k);
    /* an empty map: the subject alone */
    p[0] = 0x80;
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "ysp.x", p, 1, why, sizeof why) == 15 && m[0] == 0x81);
    /* 15 pairs and the subject: a map16 header */
    w.p = p; w.cap = sizeof p; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 15);
    for (i = 0; i < 15; i++) {
        char key[4];
        snprintf(key, sizeof key, "k%d", i);
        yeye__pl_mpw_cstr(&w, key);
        p[w.n++] = (uint8_t)i;
    }
    k = yeye__pl_core_notify_merge(m, sizeof m, "ysp.x", p, w.n, why, sizeof why);
    CHECK(k > 0 && m[0] == 0xde && m[1] == 0 && m[2] == 16);
    yeye__pl_mp_init(&r, m, (size_t)k);
    CHECK(yeye__pl_mp_read(&r, &v) == 0 && v.type == YEYE__PL_MP_MAP && v.len == 16);
    yeye__pl_mp_init(&r, m, (size_t)k);
    CHECK(yeye__pl_mp_skip(&r) == 0 && r.i == (size_t)k);
    /* refused: not a map, a key that is not a string, the reserved keys,
     * a map that ends early, bytes after it */
    p[0] = 0x91; p[1] = 0x01;
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 2, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "not a msgpack map"));
    p[0] = 0x81; p[1] = 0x01; p[2] = 0x02;
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 3, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "key 0"));
    memcpy(p, "\x81\xa7subject\xa1x", 11);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 11, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "\"subject\""));
    memcpy(p, "\x82\xa1x\x01\xa5topic\x02", 10);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 10, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "\"topic\""));
    /* keys that only start the same, or have its length, are the caller's */
    memcpy(p, "\x81\xa7subjecx\x01", 10);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 10, why, sizeof why) > 0);
    memcpy(p, "\x81\xa6subjec\x01", 9);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 9, why, sizeof why) > 0);
    memcpy(p, "\x81\xa4topi\x01", 7);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 7, why, sizeof why) > 0);
    memcpy(p, "\x82\xa1x\x01\xa1y", 6);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 6, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "ends early"));
    memcpy(p, "\x81\xa1x\x01\x01", 5);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 5, why, sizeof why) == YEYE__PL_E_BAD && strstr(why, "1 bytes after"));
    /* a map32 that claims 2^32 - 1 pairs ends at the input's end */
    memcpy(p, "\xdf\xff\xff\xff\xff\xa1x\x01", 8);
    CHECK(yeye__pl_core_notify_merge(m, sizeof m, "s", p, 8, why, sizeof why) == YEYE__PL_E_BAD);
    /* the output's room */
    p[0] = 0x80;
    CHECK(yeye__pl_core_notify_merge(m, 10, "ysp.x", p, 1, why, sizeof why) == YEYE__PL_E_BIG);
}

/* ---------------------------------------------------- review fixes (unit) */

/* A listening TCP socket on 127.0.0.1; *port gets its port. */
static yeye__pl_fd listen_local(int* port) {
    struct sockaddr_in a;
    yeye__pl_fd fd = socket(AF_INET, SOCK_STREAM, 0);
#if defined(_WIN32)
    int al = (int)sizeof a;
#else
    socklen_t al = (socklen_t)sizeof a;
#endif
    if (fd == YEYE__PL_BADFD) return fd;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(0x7f000001u);
    if (bind(fd, (struct sockaddr*)&a, al) != 0 || listen(fd, 4) != 0 ||
        getsockname(fd, (struct sockaddr*)&a, &al) != 0) {
        yeye__pl_fd_close(&fd);
        return fd;
    }
    *port = ntohs(a.sin_port);
    return fd;
}

/* A REP peer that answers 't' with 200 digits: the reply must not be read
 * past the caller's 64-byte buffer. One thread: the peer's bytes are
 * written before the client reads them. */
static void unit_hostile_rep(void) {
    static yeye__pl_core c;
    static uint8_t out[1024];
    char ones[200], r[64];
    int port = 0, k, rc;
    size_t n = 0;
    double ds = 0.0;
    int64_t t0 = 0, dev = 0, t1 = 0;
    yeye__pl_fd ls, srv;
    yeye__pl_net_up();
    ls = listen_local(&port);
    CHECK(ls != YEYE__PL_BADFD);
    if (ls == YEYE__PL_BADFD) { yeye__pl_net_down(); return; }
    memset(&c, 0, sizeof c);
    yeye__pl_zconn_init(&c.req, c.req_buf, sizeof c.req_buf);
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &c.req.fd, NULL) == 0);
    srv = accept(ls, NULL, NULL);
    CHECK(srv != YEYE__PL_BADFD);
    memset(ones, '1', sizeof ones);
    yeye__pl_zmtp_greeting(out);
    n = 64;
    k = yeye__pl_zmtp_ready(out + n, sizeof out - n, "REP");
    n += (size_t)k;
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x01, "", 0);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x00, ones, sizeof ones);
    /* then a reply of exactly 64 bytes (no room for the NUL), then one that fits */
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x01, "", 0);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x00, ones, 64);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x01, "", 0);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x00, "123.5", 5);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x01, "", 0);
    n += (size_t)yeye__pl_zmtp_frame(out + n, sizeof out - n, 0x00, "5e9", 3);   /* 2^62.1 ns */
    CHECK(yeye__pl_send_all(srv, out, n, YRT_S(1)) == 0);
    rc = yeye__pl_core_time(&c, YRT_S(1), &t0, &dev, &ds, &t1);
    CHECK(rc == YEYE__PL_E_PROTO && !c.broken);
    rc = yeye__pl_core_request(&c, "t", NULL, 0, r, sizeof r, YRT_S(1), NULL, NULL);
    CHECK(rc == YEYE__PL_E_PROTO && r[0] == 0 && !c.broken);
    rc = yeye__pl_core_time(&c, YRT_S(1), &t0, &dev, &ds, &t1);
    CHECK(rc == 0 && dev == 123500000000LL && t1 >= t0);
    CHECK(yeye__pl_core_time(&c, YRT_S(1), &t0, &dev, &ds, &t1) == YEYE__PL_E_PROTO);
    yeye__pl_fd_close(&srv);
    yeye__pl_fd_close(&ls);
    yeye__pl_core_close(&c);
    yeye__pl_net_down();
}

/* An HTTP peer on its own thread: answers each request on a connection
 * with "{}", closing after the reply when g_http.close_after is set. */
static struct {
    yeye__pl_fd ls;
    int accepts, requests, close_after, cl0;
    char last[1024];
} g_http;

#if defined(_WIN32)
static DWORD WINAPI http_peer(LPVOID arg)
#else
static void* http_peer(void* arg)
#endif
{
    int want = 3;
    (void)arg;
    while (g_http.requests < want) {
        yeye__pl_fd fd = accept(g_http.ls, NULL, NULL);
        char buf[2048];
        size_t n = 0;
        if (fd == YEYE__PL_BADFD) break;
        g_http.accepts++;
        for (;;) {
            char* e;
            int got = yeye__pl_recv(fd, buf + n, sizeof buf - 1 - n, YRT_S(3));
            if (got <= 0) break;
            n += (size_t)got;
            buf[n] = 0;
            while ((e = strstr(buf, "\r\n\r\n")) != NULL) {
                static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}";
                static const char okc[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 2\r\n\r\n{}";
                size_t hl = (size_t)(e - buf) + 4;
                yeye__pl_copy(g_http.last, sizeof g_http.last, buf, hl);
                if (strstr(g_http.last, "Content-Length: 0\r\n")) g_http.cl0++;
                memmove(buf, buf + hl, n - hl + 1);
                n -= hl;
                g_http.requests++;
                if (g_http.close_after) {
                    (void)yeye__pl_send_all(fd, okc, sizeof okc - 1, YRT_S(1));
                    n = 0;
                    goto next;
                }
                (void)yeye__pl_send_all(fd, ok, sizeof ok - 1, YRT_S(1));
            }
        }
    next:
        yeye__pl_fd_close(&fd);
    }
    return 0;
}

static void unit_http_keep(void) {
    static char buf[4096];
    int port = 0, st = 0;
    yeye__pl_fd keep = YEYE__PL_BADFD;
    int64_t at = 0;
#if defined(_WIN32)
    HANDLE th;
#else
    pthread_t th;
#endif
    yeye__pl_net_up();
    memset(&g_http, 0, sizeof g_http);
    g_http.ls = listen_local(&port);
    CHECK(g_http.ls != YEYE__PL_BADFD);
    if (g_http.ls == YEYE__PL_BADFD) { yeye__pl_net_down(); return; }
#if defined(_WIN32)
    th = CreateThread(NULL, 0, http_peer, NULL, 0, NULL);
#else
    CHECK(pthread_create(&th, NULL, http_peer, NULL) == 0);
#endif
    /* a body-less POST says Content-Length: 0, as aiohttp does */
    CHECK(yeye__pl_http_call("127.0.0.1", port, &keep, &at, "POST", "/api/recording:start", NULL, buf, sizeof buf, &st,
                             YRT_S(2)) == 2 && st == 200 && strcmp(buf, "{}") == 0);
    CHECK(keep != YEYE__PL_BADFD && at > 0);
    /* the second call reuses the connection */
    CHECK(yeye__pl_http_call("127.0.0.1", port, &keep, &at, "GET", "/api/status", NULL, buf, sizeof buf, &st,
                             YRT_S(2)) == 2 && st == 200);
    CHECK(strncmp(g_http.last, "GET /api/status HTTP/1.1\r\n", 26) == 0 && !strstr(g_http.last, "Connection: close"));
    g_http.close_after = 1;
    CHECK(yeye__pl_http_call("127.0.0.1", port, &keep, &at, "GET", "/api/status", NULL, buf, sizeof buf, &st,
                             YRT_S(2)) == 2 && st == 200);
    CHECK(keep == YEYE__PL_BADFD);   /* the server said close */
#if defined(_WIN32)
    WaitForSingleObject(th, 5000);
    CloseHandle(th);
#else
    pthread_join(th, NULL);
#endif
    printf("unit: HTTP keep-alive: %d requests on %d connection(s), %d with Content-Length: 0\n", g_http.requests,
           g_http.accepts, g_http.cl0);
    CHECK(g_http.requests == 3 && g_http.accepts == 1 && g_http.cl0 == 1);
    yeye__pl_fd_close(&g_http.ls);
    yeye__pl_net_down();
}

/* A send to a peer that reads nothing, on ysp/rt.h's virtual clock: the
 * deadline is real time, as the OS wait is (v0.6.2). On yrt_now_ns(),
 * which stands still while the driver waits, the send retried forever, so
 * a watchdog on the real clock ends the process instead of hanging. It
 * sleeps with the OS: a yrt sleep off the driver thread waits for it. */
static volatile long g_wd_stop = 0;
#if defined(_WIN32)
#define WD_LD(p)    InterlockedOr((p), 0)
#define WD_ST(p, v) ((void)InterlockedExchange((p), (v)))
#else
#define WD_LD(p)    __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define WD_ST(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#endif
#if defined(_WIN32)
static DWORD WINAPI send_watchdog(LPVOID arg)
#else
static void* send_watchdog(void* arg)
#endif
{
    int64_t end = yrt_real_ns() + YRT_S(20);
    (void)arg;
    while (!WD_LD(&g_wd_stop)) {
        if (yrt_real_ns() > end) {
            printf("FAIL line %d: a send to a full buffer on the virtual clock still waits after 20 s\n", __LINE__);
            fflush(stdout);
#if defined(_WIN32)
            ExitProcess(1);
#else
            _exit(1);
#endif
        }
#if defined(_WIN32)
        Sleep(20);
#else
        {
            struct timespec ts = { 0, 20000000L };
            nanosleep(&ts, NULL);
        }
#endif
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void unit_virtual_send(void) {
    static uint8_t chunk[65536];
    int port = 0, k, rc = 0;
    int64_t t0 = 0, dt;
    yeye__pl_fd ls, c = YEYE__PL_BADFD, srv;
#if defined(_WIN32)
    HANDLE th;
#else
    pthread_t th;
#endif
    yeye__pl_net_up();
    ls = listen_local(&port);
    CHECK(ls != YEYE__PL_BADFD);
    if (ls == YEYE__PL_BADFD) { yeye__pl_net_down(); return; }
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &c, NULL) == 0);
    srv = accept(ls, NULL, NULL);
    CHECK(srv != YEYE__PL_BADFD);
#if defined(_WIN32)
    th = CreateThread(NULL, 0, send_watchdog, NULL, 0, NULL);
#else
    CHECK(pthread_create(&th, NULL, send_watchdog, NULL) == 0);
#endif
    CHECK(yrt_virtual_begin(0) == 0);
    /* loopback buffers take some MB before a send waits */
    for (k = 0; k < 4096; k++) {
        t0 = yrt_real_ns();
        rc = yeye__pl_send_all(c, chunk, sizeof chunk, YRT_MS(50));
        if (rc != 0) break;
    }
    dt = yrt_real_ns() - t0;
    yrt_virtual_end();
    WD_ST(&g_wd_stop, 1);
#if defined(_WIN32)
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
#else
    pthread_join(th, NULL);
#endif
    printf("unit: a send to a full buffer on the virtual clock: rc %d after %d chunks, the last %.1f ms\n", rc, k,
           (double)dt / 1e6);
    CHECK(rc == YEYE__PL_E_TIMEOUT && dt >= YRT_MS(50) && dt < YRT_S(2));
    yeye__pl_fd_close(&c);
    yeye__pl_fd_close(&srv);
    yeye__pl_fd_close(&ls);
    yeye__pl_net_down();
}

/* Neon's Time Echo reply that comes between the probe's take and its
 * clock read, the request past max_width_ns by then: a pair, not a timeout
 * (v0.10.0). desc.now sends the reply at the probe's deadline check, waits
 * until it can be read, and returns a time past the deadline. */
static yeye__pl_fd g_te_srv = YEYE__PL_BADFD, g_te_cli = YEYE__PL_BADFD;
static int g_te_sent = 0;
static int64_t te_now(void* ctx) {
    (void)ctx;
    if (!g_te_sent) {
        uint8_t a[16];
        fd_set rs;
        struct timeval tv;
        g_te_sent = 1;
        yeye__pl_put64(a, 42);
        yeye__pl_put64(a + 8, 1744625968135ULL);
        (void)yeye__pl_send_all(g_te_srv, a, 16, YRT_S(1));
        FD_ZERO(&rs);
        FD_SET(g_te_cli, &rs);
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        (void)select((int)g_te_cli + 1, &rs, NULL, NULL, &tv);
    }
    return YRT_MS(1025);
}

static void unit_neon_te_late(void) {
    static yeye_tracker e;
    yeye__plb* b;
    int port = 0, bits;
    int64_t dev = 0, t0 = 0, t1 = 0, sd = 0, st = 0, sw = 0;
    yeye__pl_fd ls;
    yeye__pl_net_up();
    ls = listen_local(&port);
    CHECK(ls != YEYE__PL_BADFD);
    if (ls == YEYE__PL_BADFD) { yeye__pl_net_down(); return; }
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &g_te_cli, NULL) == 0);
    g_te_srv = accept(ls, NULL, NULL);
    CHECK(g_te_srv != YEYE__PL_BADFD);
    memset(&e, 0, sizeof e);
    e.d.backend = YEYE_BACKEND_PUPIL_NEON;
    e.d.max_width_ns = YRT_MS(20);
    e.d.now = te_now;
    b = yeye__plb_of(&e);
    b->u.n.te = g_te_cli;
    b->te_wait = 1;
    b->te_tok = 42;
    b->te_t0 = YRT_MS(1000);   /* the request, 25 ms before the clock's time */
    g_te_sent = 0;
    bits = yeye__plb_probe(&e, 1, &dev, &t0, &t1, &sd, &st, &sw);
    printf("unit: a Time Echo reply between the take and the clock: bits %d\n", bits);
    CHECK(g_te_sent && bits == YEYE__PROBE_BRACKET);
    CHECK(dev == 1744625968135LL * 1000000 && t0 == YRT_MS(1000) && t1 == YRT_MS(1025));
    CHECK(b->te_wait == 1 && !b->down);   /* the next request went out */
    yeye__pl_fd_close(&g_te_cli);
    yeye__pl_fd_close(&g_te_srv);
    yeye__pl_fd_close(&ls);
    yeye__pl_net_down();
}

static void unit_ranges(void) {
    uint8_t m[160], p[64];
    yeye__pl_sample s;
    yeye__pl_mpw w;
    double d = 0.0;
    int64_t ns = 0;
    int k;
    /* a fixation whose time plus duration would pass int64 */
    w.p = m; w.cap = sizeof m; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 4);
    yeye__pl_mpw_cstr(&w, "topic"); yeye__pl_mpw_cstr(&w, "fixations");
    yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 9e9);
    yeye__pl_mpw_cstr(&w, "id"); yeye__pl_mpw_f64(&w, 1.0);
    yeye__pl_mpw_cstr(&w, "duration"); yeye__pl_mpw_f64(&w, 1e12);
    k = yeye__pl_core_decode("fixations", 9, m, w.n, &s);
    if (k != YEYE__PL_E_BAD) printf("  fixation 9e9: rc %d, t %lld, end %lld\n", k, (long long)s.t_ns, (long long)s.end_ns);
    CHECK(!w.err && k == YEYE__PL_E_BAD);
    /* each inside the bound alone, the end outside */
    w.n = 0;
    yeye__pl_mpw_map(&w, 4);
    yeye__pl_mpw_cstr(&w, "topic"); yeye__pl_mpw_cstr(&w, "fixations");
    yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 4.5e9);
    yeye__pl_mpw_cstr(&w, "id"); yeye__pl_mpw_f64(&w, 1.0);
    yeye__pl_mpw_cstr(&w, "duration"); yeye__pl_mpw_f64(&w, 2e11);   /* ms: 2e17 ns */
    CHECK(!w.err && yeye__pl_core_decode("fixations", 9, m, w.n, &s) == YEYE__PL_E_BAD);
    w.n = 0;
    yeye__pl_mpw_map(&w, 4);
    yeye__pl_mpw_cstr(&w, "topic"); yeye__pl_mpw_cstr(&w, "fixations");
    yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 4.5e9);
    yeye__pl_mpw_cstr(&w, "id"); yeye__pl_mpw_f64(&w, 1.0);
    yeye__pl_mpw_cstr(&w, "duration"); yeye__pl_mpw_f64(&w, 100.0);
    CHECK(!w.err && yeye__pl_core_decode("fixations", 9, m, w.n, &s) == 1 && s.end_ns == 4500000000100000000LL);
    CHECK(yeye__pl_s_to_ns(4.5e9, &ns) && !yeye__pl_s_to_ns(4.7e9, &ns) && !yeye__pl_s_to_ns(-4.7e9, &ns));
    CHECK(yeye__pl_parse_seconds("4e9", 3, &d, &ns) == 0 && ns == 4000000000000000000LL);
    CHECK(yeye__pl_parse_seconds("5e9", 3, &d, &ns) == YEYE__PL_E_BAD);
    CHECK(yeye__pl_parse_seconds("-5e9", 4, &d, &ns) == YEYE__PL_E_BAD);
    /* Neon eye events: times outside +-2^62, an end before the start */
    memset(p, 0, sizeof p);
    yeye__pl_put32(p, 4); yeye__pl_put64(p + 4, 0x7fffffffffffff00ULL); yeye__pl_put64(p + 12, 0x7fffffffffffffffULL);
    CHECK(yeye__pl_neon_eye_event(p, 20, &s) == YEYE__PL_E_BAD);
    yeye__pl_put64(p + 4, 0x8000000000000000ULL); yeye__pl_put64(p + 12, 0);
    CHECK(yeye__pl_neon_eye_event(p, 20, &s) == YEYE__PL_E_BAD);
    yeye__pl_put64(p + 4, 2000); yeye__pl_put64(p + 12, 1000);
    CHECK(yeye__pl_neon_eye_event(p, 20, &s) == YEYE__PL_E_BAD);
    yeye__pl_put64(p + 4, 1000); yeye__pl_put64(p + 12, 2000);
    CHECK(yeye__pl_neon_eye_event(p, 20, &s) == 1 && s.end_ns == 2000);
    yeye__pl_put32(p, 3); yeye__pl_put64(p + 4, 0xc000000000000000ULL);   /* -2^62 */
    CHECK(yeye__pl_neon_eye_event(p, 12, &s) == YEYE__PL_E_BAD);
    yeye__pl_put32(p, 0); yeye__pl_put64(p + 4, 5); yeye__pl_put64(p + 12, 4);
    CHECK(yeye__pl_neon_eye_event(p, 60, &s) == YEYE__PL_E_BAD);
    /* an RTP time past the bound (a report plus 2^31 ticks can pass it) is
     * dropped before it becomes an item */
    {
        static yeye_tracker e;
        yeye__item it[2];
        memset(&e, 0, sizeof e);
        e.d.backend = YEYE_BACKEND_PUPIL_NEON;
        memset(&s, 0, sizeof s);
        s.kind = YEYE__PL_K_GAZE;
        s.t_ns = YEYE__PL_T_MAX;
        CHECK(yeye__plb_take(&e, &s, it) == 0 && yeye__plb_of(&e)->range_n == 1);
        s.t_ns = 5;
        CHECK(yeye__plb_take(&e, &s, it) == 1 && it[0].dev_ns == 5);
    }
    /* the latest NTP time (era 1's last second) stays inside the bound */
    CHECK(yeye__pl_t_ok(yeye__pl_ntp_unix_ns(0x7fffffffu, 0xffffffffu)));
}

static void unit_sdp_more(void) {
    yeye__pl_sdp s;
    /* no rtpmap: no clock to time the stream with */
    const char* a = "v=0\r\nm=application 0 RTP/AVP 96\r\na=control:x\r\n";
    /* a text m-line first: its control is not the session's; the last
     * valid rtpmap of the primary media wins; a session rtpmap is not it */
    const char* b = "v=0\r\na=rtpmap:95 bad/1\r\nm=text 0 RTP/AVP 98\r\na=control:notme\r\n"
                    "m=application 0 RTP/AVP 96\r\na=rtpmap:96 first/1000\r\na=rtpmap:97 second/90000\r\n"
                    "a=rtpmap:99 broken\r\na=rtpmap:98 trailing/5 x\r\nm=video 0 RTP/AVP 100\r\na=rtpmap:100 v/7\r\n";
    const char* c = "v=0\r\nm=application 0 RTP/AVP 96\r\na=rtpmap:96 zero/0\r\n";
    CHECK(yeye__pl_sdp_parse(a, strlen(a), &s) == YEYE__PL_E_BAD);
    CHECK(yeye__pl_sdp_parse(b, strlen(b), &s) == 0 && s.control[0] == 0 && s.pt == 97 && s.clock_rate == 90000 &&
          strcmp(s.encoding, "second") == 0);
    CHECK(yeye__pl_sdp_parse(c, strlen(c), &s) == YEYE__PL_E_BAD);
}

/* A new SSRC drops the old sender report; a receiver report parses as RTCP. */
static void unit_ssrc_rr(void) {
    static yeye__pl_rtsp r;
    uint8_t p[32], rr[128];
    yeye__pl_sample s;
    yeye__pl_sr sr;
    int k;
    yeye__pl_rtsp_init(&r);
    r.sdp.clock_rate = 90000;
    r.have_sr = 1;
    r.sr.rtp_ts = 1000;
    r.sr.unix_ns = 1700000000000000000LL;
    memset(p, 0, sizeof p);
    p[0] = 0x80; p[1] = 96;
    yeye__pl_put16(p + 2, 7); yeye__pl_put32(p + 4, 1090); yeye__pl_put32(p + 8, 0xaaaa0001u);
    put_f32(p + 12, 1.0f); put_f32(p + 16, 2.0f); p[20] = 255;
    CHECK(yeye__pl_neon_rtp(&r, 0, p, 21, &s) == 1 && s.t_ns == 1700000000000000000LL + 1000000);
    yeye__pl_put16(p + 2, 8); yeye__pl_put32(p + 8, 0xbbbb0002u);   /* the phone restarted its stream */
    CHECK(yeye__pl_neon_rtp(&r, 0, p, 21, &s) == 0 && !r.have_sr && r.no_sr == 1 && r.ssrc == 0xbbbb0002u);
    k = yeye__pl_rtcp_rr(rr, sizeof rr, 0x11111111u, 0xbbbb0002u, 64, 3, 0x00010008u, 0x12345678u, 65536);
    CHECK(k == 48 && rr[0] == 0x81 && rr[1] == 201 && rr[3] == 7 && rr[32] == 0x81 && rr[33] == 202 && rr[35] == 3);
    CHECK(yeye__pl_be32(rr + 8) == 0xbbbb0002u && yeye__pl_be32(rr + 12) == ((64u << 24) | 3u) &&
          yeye__pl_be32(rr + 24) == 0x12345678u && yeye__pl_be32(rr + 28) == 65536u);
    CHECK(yeye__pl_rtcp_sr(rr, (size_t)k, &sr) == 0);   /* the lengths walk to the end */
    CHECK(yeye__pl_rtcp_rr(rr, 40, 1, 2, 0, 0, 0, 0, 0) == YEYE__PL_E_BIG);
}

/* ------------------------------------------- the clock before the look */

/* v0.12.1: a wait or a silence check that ends reads the clock, then looks
 * once more, and decides from that look. Each test stalls the code at one
 * clock read (a seam's clock jumps there) while the peer's bytes arrive in
 * the stall: the old order, a look and then the clock, gave up on bytes in
 * hand. A clock from its at-th read on runs hook once, then jumps step at
 * each read, as a thread preempted before each read would see it. */
typedef struct {
    int at, calls, once;   /* once: the jump at the at-th read only */
    void (*hook)(void);
    int64_t step, skew;
} pl_clock;
static pl_clock g_real_c, g_now_c;
static int64_t pl_tick(pl_clock* c, int64_t t) {
    /* unarmed: no write, as other tests' peer threads send too */
    if (!c->at) return t;
    c->calls++;
    if (c->calls >= c->at && (!c->once || c->calls == c->at)) {
        if (c->hook && c->calls == c->at) c->hook();
        c->skew += c->step;
    }
    return t + c->skew;
}
static long long pl_real(void) { return (long long)pl_tick(&g_real_c, yrt_real_ns()); }
static long long pl_now(void) { return (long long)pl_tick(&g_now_c, yrt_now_ns()); }
static void pl_arm(pl_clock* c, int at, void (*hook)(void), int64_t step) {
    memset(c, 0, sizeof *c);
    c->at = at;
    c->hook = hook;
    c->step = step;
}

/* The peer's side, without the seams' clocks: a blocking send, and a
 * wait until the client end has the bytes. */
static yeye__pl_fd g_po_srv = YEYE__PL_BADFD, g_po_cli = YEYE__PL_BADFD, g_po_ls = YEYE__PL_BADFD;
static const uint8_t* g_po_bytes;
static size_t g_po_n;
static void po_send(yeye__pl_fd fd, const void* b, size_t n) {
    const char* p = (const char*)b;
    while (n) {
        long k = (long)send(fd, p, (int)n, 0);
        if (k <= 0) break;
        p += k;
        n -= (size_t)k;
    }
}
static void po_until_readable(void) { (void)yeye__pl_wait1(g_po_cli, 1, YRT_S(1)); }
/* hook: the bytes go out, and the client end has them */
static void po_hook_send(void) {
    po_send(g_po_srv, g_po_bytes, g_po_n);
    po_until_readable();
}
/* hook: the connection the code under test made (its socket in
 * *g_po_watch) is taken, then as above */
static yeye__pl_fd* g_po_watch;
static void po_hook_accept_send(void) {
    if (g_po_srv == YEYE__PL_BADFD && yeye__pl_wait1(g_po_ls, 1, YRT_S(1)) > 0) g_po_srv = accept(g_po_ls, NULL, NULL);
    if (g_po_srv != YEYE__PL_BADFD) po_send(g_po_srv, g_po_bytes, g_po_n);
    if (g_po_watch && *g_po_watch != YEYE__PL_BADFD) (void)yeye__pl_wait1(*g_po_watch, 1, YRT_S(1));
}
/* hook: the peer reads until the client end can write again */
static void po_hook_drain(void) {
    static char sink_buf[65536];
    int64_t give_up = yrt_real_ns() + YRT_S(2);
    while (yrt_real_ns() < give_up) {
        while (yeye__pl_wait1(g_po_srv, 1, 0) > 0)
            if (recv(g_po_srv, sink_buf, (int)sizeof sink_buf, 0) <= 0) break;
        if (yeye__pl_wait1(g_po_cli, 2, YRT_MS(10)) > 0) return;
    }
}
static int po_pair(int* port) {
    yeye__pl_net_up();
    g_po_ls = listen_local(port);
    if (g_po_ls == YEYE__PL_BADFD) return -1;
    return 0;
}
static void po_close(void) {
    yeye__pl_fd_close(&g_po_srv);
    yeye__pl_fd_close(&g_po_cli);
    yeye__pl_fd_close(&g_po_ls);
    yeye__pl_net_down();
    memset(&g_real_c, 0, sizeof g_real_c);
    memset(&g_now_c, 0, sizeof g_now_c);
}

/* Capture's gaze message: [topic][msgpack] as ZMTP frames. */
static size_t core_gaze_msg(uint8_t* out, size_t cap) {
    uint8_t b[128];
    yeye__pl_mpw w;
    size_t n = 0;
    w.p = b; w.cap = sizeof b; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 3);
    yeye__pl_mpw_cstr(&w, "norm_pos");
    { uint8_t a = 0x92; yeye__pl_mpw_raw(&w, &a, 1); }
    yeye__pl_mpw_f64(&w, 0.25); yeye__pl_mpw_f64(&w, 0.75);
    yeye__pl_mpw_cstr(&w, "confidence"); yeye__pl_mpw_f64(&w, 0.9);
    yeye__pl_mpw_cstr(&w, "timestamp"); yeye__pl_mpw_f64(&w, 1234.5);
    n += (size_t)yeye__pl_zmtp_frame(out + n, cap - n, 0x01, "gaze.3d.01.", 11);
    n += (size_t)yeye__pl_zmtp_frame(out + n, cap - n, 0x00, b, w.n);
    return n;
}

/* A gaze RTP packet interleaved on RTSP's TCP (channel 0), seq given. */
static size_t neon_gaze_unit(uint8_t* out, uint16_t seq) {
    uint8_t* p = out + 4;
    memset(out, 0, 32);
    out[0] = '$'; out[1] = 0; out[2] = 0; out[3] = 21;
    p[0] = 0x80; p[1] = 96;
    yeye__pl_put16(p + 2, seq); yeye__pl_put32(p + 4, 1090); yeye__pl_put32(p + 8, 0xaaaa0001u);
    put_f32(p + 12, 1.0f); put_f32(p + 16, 2.0f); p[20] = 255;
    return 25;
}

static void unit_core_silence(void) {
    static yeye__pl_core c;
    static uint8_t out[512];
    yeye__pl_sample s;
    int port = 0, rc;
    size_t n = 0;
    int64_t t_read = 0;
    if (po_pair(&port) < 0) { CHECK(0); return; }
    memset(&c, 0, sizeof c);
    yeye__pl_zconn_init(&c.sub, c.sub_buf, sizeof c.sub_buf);
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &c.sub.fd, NULL) == 0);
    g_po_cli = c.sub.fd;
    g_po_srv = accept(g_po_ls, NULL, NULL);
    yeye__pl_zmtp_greeting(out);
    n = 64;
    n += (size_t)yeye__pl_zmtp_ready(out + n, sizeof out - n, "XPUB");
    po_send(g_po_srv, out, n);
    po_until_readable();
    c.silence_ns = YRT_MS(500);
    c.last_rx_ns = yrt_now_ns();
    /* nothing yet, not silent: a timeout */
    CHECK(yeye__pl_core_poll(&c, 0, &s, &t_read) == 0);
    /* the clock read that finds the silence stalls 1 s while a gaze
     * message comes (pupil-57) */
    g_po_n = core_gaze_msg(out, sizeof out);
    g_po_bytes = out;
    pl_arm(&g_now_c, 1, po_hook_send, YRT_S(1));
    rc = yeye__pl_core_poll(&c, 0, &s, &t_read);
    printf("unit: Core, a gaze message in the silence check's stall: %d (%s)\n", rc,
           rc < 0 ? yeye__pl_strerror(rc) : "a sample");
    CHECK(g_now_c.calls >= 1 && rc == 1 && s.kind == YEYE__PL_K_GAZE);
    /* the same stall with nothing sent: SILENT */
    pl_arm(&g_now_c, 1, NULL, YRT_S(1));
    c.last_rx_ns = yrt_now_ns();
    CHECK(yeye__pl_core_poll(&c, 0, &s, &t_read) == YEYE__PL_E_SILENT);
    yeye__pl_fd_close(&c.sub.fd);
    g_po_cli = YEYE__PL_BADFD;
    po_close();
}

/* One socket in several slots, as Neon over TCP names its connection
 * three times: each of its slots readable, and poll() never sees it twice.
 * Under macOS's rules only the last slot was (v0.12.2). */
static void unit_wait_dups(void) {
    yeye__pl_fd fds[4];
    int ready[4], port = 0, rc, dups = g_poll_dups;
    if (po_pair(&port) < 0) { CHECK(0); return; }
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &g_po_cli, NULL) == 0);
    g_po_srv = accept(g_po_ls, NULL, NULL);
    po_send(g_po_srv, "x", 1);
    po_until_readable();
    fds[0] = fds[1] = fds[2] = g_po_cli;
    rc = yeye__pl_wait(fds, 3, 1, 0, ready);
    printf("unit: one socket in 3 slots, readable: %d ready (%d %d %d)\n", rc, ready[0], ready[1], ready[2]);
    CHECK(rc == 3 && ready[0] && ready[1] && ready[2]);
    /* the peer's end, with nothing to read, between them */
    fds[0] = g_po_cli; fds[1] = g_po_srv; fds[2] = g_po_cli; fds[3] = g_po_srv;
    rc = yeye__pl_wait(fds, 4, 1, 0, ready);
    CHECK(rc == 2 && ready[0] && !ready[1] && ready[2] && !ready[3]);
    /* writable: the same for the other event */
    rc = yeye__pl_wait(fds, 4, 2, 0, ready);
    CHECK(rc == 4 && ready[0] && ready[1] && ready[2] && ready[3]);
    CHECK(g_poll_dups == dups);
    po_close();
}

static void unit_neon_silence(void) {
    static yeye__pl_neon nn;
    uint8_t u[32], rtcp[12];
    yeye__pl_sample s;
    int port = 0, rc, dups = g_poll_dups;
    int64_t t_read = 0;
    if (po_pair(&port) < 0) { CHECK(0); return; }
    memset(&nn, 0, sizeof nn);
    yeye__pl_rtsp_init(&nn.gaze);
    yeye__pl_rtsp_init(&nn.events);
    nn.te = nn.http_fd = YEYE__PL_BADFD;
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &nn.gaze.ctl, NULL) == 0);
    g_po_cli = nn.gaze.ctl;
    g_po_srv = accept(g_po_ls, NULL, NULL);
    nn.gaze.tcp = 1;
    nn.gaze.have_sr = 1;
    nn.gaze.sr.rtp_ts = 1000;
    nn.gaze.sr.unix_ns = 1700000000000000000LL;
    nn.gaze.sdp.clock_rate = 90000;
    nn.gaze.keepalive_at = INT64_MAX;
    nn.silence_ns = YRT_MS(500);
    nn.gaze.last_rx_ns = yrt_now_ns();
    CHECK(yeye__pl_neon_poll(&nn, 0, &s, &t_read) == 0);
    /* after a look that found nothing: the drain's clock read (1), then the
     * silence check's (2), which stalls while a gaze packet comes
     * (pupil-58) */
    g_po_n = neon_gaze_unit(u, 7);
    g_po_bytes = u;
    pl_arm(&g_now_c, 2, po_hook_send, YRT_S(1));
    rc = yeye__pl_neon_poll(&nn, 0, &s, &t_read);
    printf("unit: Neon, a gaze packet in the silence check's stall after an empty look: %d (%s)\n", rc,
           rc < 0 ? yeye__pl_strerror(rc) : "a sample");
    CHECK(g_now_c.calls >= 2 && rc == 1 && s.seq == 7);
    /* after a look that found only RTCP: the drains' reads (1, 2), then the
     * silence check's (3) (pupil-58) */
    nn.gaze.last_rx_ns = yrt_now_ns();
    memset(rtcp, 0, sizeof rtcp);
    rtcp[0] = '$'; rtcp[1] = 1; rtcp[3] = 8;
    po_send(g_po_srv, rtcp, sizeof rtcp);
    po_until_readable();
    g_po_n = neon_gaze_unit(u, 8);
    pl_arm(&g_now_c, 3, po_hook_send, YRT_S(1));
    rc = yeye__pl_neon_poll(&nn, 0, &s, &t_read);
    printf("unit: Neon, a gaze packet in the silence check's stall after an RTCP packet: %d (%s)\n", rc,
           rc < 0 ? yeye__pl_strerror(rc) : "a sample");
    CHECK(g_now_c.calls >= 3 && rc == 1 && s.seq == 8);
    /* a gaze packet that gives no sample (seq 8 again, a duplicate) in the
     * silence check's stall: the look after the clock saw gaze arrive, so
     * not SILENT, and the clock jumps once (pupil-63) */
    nn.gaze.last_rx_ns = yrt_now_ns();
    g_po_n = neon_gaze_unit(u, 8);
    pl_arm(&g_now_c, 2, po_hook_send, YRT_S(1));
    g_now_c.once = 1;
    rc = yeye__pl_neon_poll(&nn, 0, &s, &t_read);
    printf("unit: Neon, a duplicate gaze packet in the silence check's stall: %d (%s)\n", rc,
           rc < 0 ? yeye__pl_strerror(rc) : rc ? "a sample" : "no sample");
    CHECK(g_now_c.calls >= 3 && rc == 0);
    /* nothing sent: SILENT */
    nn.gaze.last_rx_ns = yrt_now_ns();
    pl_arm(&g_now_c, 2, NULL, YRT_S(1));
    CHECK(yeye__pl_neon_poll(&nn, 0, &s, &t_read) == YEYE__PL_E_SILENT);
    /* the look after the clock does not wait: an RTCP packet ends the first
     * look of a 3 s poll, the clock then says silent, SILENT at once
     * (pupil-64; the reader polls with timeout 0, where it waits 0 anyway) */
    {
        int64_t t0;
        nn.gaze.last_rx_ns = yrt_now_ns();
        po_send(g_po_srv, rtcp, sizeof rtcp);
        po_until_readable();
        pl_arm(&g_now_c, 2, NULL, YRT_S(1));
        t0 = yrt_real_ns();
        rc = yeye__pl_neon_poll(&nn, YRT_S(3), &s, &t_read);
        t0 = yrt_real_ns() - t0;
        printf("unit: Neon, SILENT in a 3 s poll after %.1f ms\n", (double)t0 / 1e6);
        CHECK(rc == YEYE__PL_E_SILENT && t0 < YRT_S(1));
    }
    /* the TCP connection in three slots reached poll() once each look */
    CHECK(g_poll_dups == dups);
    yeye__pl_fd_close(&nn.gaze.ctl);
    g_po_cli = YEYE__PL_BADFD;
    po_close();
}

/* The open's waits: a send, a ZMTP handshake, an HTTP and an RTSP reply.
 * Each stalls 1 s at each clock read from its second on (the first sets
 * the end), past a 100 ms timeout. */
static void unit_open_waits(void) {
    static uint8_t out[512];
    static char buf[256];
    int port = 0, rc, k, status = 0;
    size_t n;
    /* a send into a full buffer: the peer reads in the stall (pupil-59) */
    if (po_pair(&port) < 0) { CHECK(0); return; }
    CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &g_po_cli, NULL) == 0);
    g_po_srv = accept(g_po_ls, NULL, NULL);
    for (k = 0; k < 100000; k++) {
        long w = (long)send(g_po_cli, (const char*)out, (int)sizeof out, 0);
        if (w <= 0) break;
    }
    pl_arm(&g_real_c, 2, po_hook_drain, YRT_S(1));
    rc = yeye__pl_send_all(g_po_cli, out, 64, YRT_MS(100));
    printf("unit: a send into a full buffer drained in the stall: %d (%s)\n", rc, rc < 0 ? yeye__pl_strerror(rc) : "sent");
    CHECK(g_real_c.calls >= 2 && rc == 0);
    /* a full buffer that stays full: TIMEOUT */
    for (k = 0; k < 100000; k++) {
        long w = (long)send(g_po_cli, (const char*)out, (int)sizeof out, 0);
        if (w <= 0) break;
    }
    pl_arm(&g_real_c, 2, NULL, YRT_S(1));
    CHECK(yeye__pl_send_all(g_po_cli, out, 64, YRT_MS(100)) == YEYE__PL_E_TIMEOUT);
    po_close();

    /* the ZMTP handshake: greeting and READY come in the stall of the
     * greeting's send (read 2); the READY loop's read (3) is past the end
     * (pupil-60) */
    {
        static yeye__pl_zconn z;
        static uint8_t zb[1024];
        if (po_pair(&port) < 0) { CHECK(0); return; }
        yeye__pl_zconn_init(&z, zb, sizeof zb);
        yeye__pl_zmtp_greeting(out);
        n = 64;
        n += (size_t)yeye__pl_zmtp_ready(out + n, sizeof out - n, "REP");
        g_po_bytes = out;
        g_po_n = n;
        g_po_watch = &z.fd;
        pl_arm(&g_real_c, 2, po_hook_accept_send, YRT_S(1));
        rc = yeye__pl_zconn_open(&z, "127.0.0.1", port, "REQ", "REP", YRT_MS(100));
        g_po_watch = NULL;
        printf("unit: a ZMTP READY in the stall: %d (%s)\n", rc, rc < 0 ? yeye__pl_strerror(rc) : "open");
        CHECK(g_real_c.calls >= 3 && rc == 0);
        yeye__pl_fd_close(&z.fd);
        po_close();
    }

    /* an HTTP reply in the stall of the request's send (pupil-61) */
    {
        static const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}";
        yeye__pl_fd keep = YEYE__PL_BADFD;
        if (po_pair(&port) < 0) { CHECK(0); return; }
        g_po_bytes = (const uint8_t*)reply;
        g_po_n = sizeof reply - 1;
        g_po_watch = &keep;
        pl_arm(&g_real_c, 2, po_hook_accept_send, YRT_S(1));
        rc = yeye__pl_http_call("127.0.0.1", port, &keep, NULL, "GET", "/api/status", NULL, buf, sizeof buf, &status,
                                YRT_MS(100));
        printf("unit: an HTTP reply in the stall: %d (%s), status %d\n", rc, rc < 0 ? yeye__pl_strerror(rc) : "a body",
               status);
        CHECK(g_real_c.calls >= 3 && rc == 2 && status == 200 && strcmp(buf, "{}") == 0);
        g_po_watch = NULL;
        yeye__pl_fd_close(&keep);
        po_close();
    }

    /* an RTSP reply there before the request: the reply loop's first read
     * (3) is past the end (pupil-62) */
    {
        static yeye__pl_rtsp r;
        static const char reply[] = "RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n";
        yeye__pl_http h;
        int hl = 0, total = 0;
        if (po_pair(&port) < 0) { CHECK(0); return; }
        yeye__pl_rtsp_init(&r);
        CHECK(yeye__pl_connect("127.0.0.1", port, YRT_S(1), &r.ctl, NULL) == 0);
        g_po_cli = r.ctl;
        g_po_srv = accept(g_po_ls, NULL, NULL);
        po_send(g_po_srv, reply, sizeof reply - 1);
        po_until_readable();
        pl_arm(&g_real_c, 2, NULL, YRT_S(1));
        rc = yeye__pl_rtsp_ask(&r, "OPTIONS", "rtsp://127.0.0.1/x", NULL, &h, &hl, &total, YRT_MS(100));
        printf("unit: an RTSP reply in hand at the end: %d\n", rc);
        CHECK(g_real_c.calls >= 3 && rc == 200);
        yeye__pl_fd_close(&r.ctl);
        g_po_cli = YEYE__PL_BADFD;
        po_close();
    }
}

/* ------------------------------------------------------------------ live */

static FILE* g_out;
static yin_event g_ev[8192];
static volatile int g_nev;
static unsigned char g_ring_mem[YRT_RING_BYTES(1 << 14)];
static yrt_ring g_ring;
static int g_marks;
static int put_marks(void);

static void sink(void* ctx, const yin_event* ev) {
    (void)ctx;
    if (g_nev < (int)(sizeof g_ev / sizeof g_ev[0])) g_ev[g_nev++] = *ev;
}

static void put_samples(yeye_stream* st, int* n, int* host_time, int64_t* prev_dev, int* back) {
    yeye_sample s[256];
    int k, i;
    while ((k = yeye_stream_read(st, s, 256)) > 0) {
        for (i = 0; i < k; i++) {
            fprintf(g_out, "S\t%u\t%lld\t%lld\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t%u\t%u\n", s[i].seq,
                    (long long)s[i].t, (long long)s[i].dev_ns, (double)s[i].x[0], (double)s[i].y[0], (double)s[i].x[1],
                    (double)s[i].y[1], (double)s[i].pupil[0], (double)s[i].pupil[1], (double)s[i].q[0],
                    (double)s[i].q[1], s[i].flags, s[i].unc_us);
            if (s[i].flags & YEYE_HOST_TIME) (*host_time)++;
            if (s[i].dev_ns <= *prev_dev) (*back)++;
            *prev_dev = s[i].dev_ns;
        }
        *n += k;
    }
    (void)put_marks();
}

static void put_events(void) {
    int i;
    for (i = 0; i < g_nev; i++)
        fprintf(g_out, "E\t%u\t%u\t%u\t%lld\t%u\t%.9g\t%.9g\t%.9g\t%u\n", g_ev[i].control, g_ev[i].type, g_ev[i].code,
                (long long)g_ev[i].t, g_ev[i].ticks, (double)g_ev[i].x, (double)g_ev[i].y, (double)g_ev[i].value,
                g_ev[i].mods);
}

/* The MARK records: the device time each mark went with. */
static int put_marks(void) {
    yrt_event ev[256];
    int n, i;
    while ((n = yrt_ring_drain(&g_ring, ev, 256)) > 0)
        for (i = 0; i < n; i++)
            if (ev[i].source == YRT_SRC_EYE && ev[i].kind == YEYE_REC_MARK) {
                fprintf(g_out, "M\t%u\t%lld\t%u\n", ev[i].u.u16[19], (long long)ev[i].u.i64[2], ev[i].u.u16[18]);
                CHECK(ev[i].u.u16[18] & YEYE_MARK_DEVTIME);
                g_marks++;
            }
    return g_marks;
}

static int count_events(uint32_t control, uint8_t type) {
    int i, n = 0;
    for (i = 0; i < g_nev; i++) n += g_ev[i].control == control && g_ev[i].type == type;
    return n;
}

static void base(yeye_desc* d, int backend, int port, yeye_stream* st) {
    memset(d, 0, sizeof *d);
    d->backend = backend;
    d->address = "127.0.0.1";
    d->port = port;
    d->device = 3;
    d->sink = sink;
    d->stream = st;
    d->ring = &g_ring;
    d->no_elevate = true;
}

/* Waits for a state other than RUNNING: LOST within limit_ns. */
static int64_t wait_lost(yeye_tracker* e, int64_t limit_ns) {
    int64_t end = yrt_now_ns() + limit_ns;
    while (yrt_now_ns() < end) {
        if (yeye_state(e) == YEYE_LOST) {
            yeye_stats st;
            yeye_stats_get(e, &st);
            return yrt_now_ns() - st.last_rx_ns;
        }
        yrt_sleep_ns(YRT_MS(2));
    }
    return -1;
}

static void report(const char* who, yeye_tracker* e) {
    yeye_stats st;
    yeye_stats_get(e, &st);
    printf("%s: samples %llu, events %llu, probes %llu (no reply %llu), BRACKET pairs %u, rejected %u, points %u, "
           "width %.1f us, spread %.1f us, latency max %.2f ms, clamped %llu, rate %.1f Hz\n", who,
           (unsigned long long)st.samples, (unsigned long long)st.events, (unsigned long long)st.probes,
           (unsigned long long)st.probe_timeouts, st.bracket.pairs, st.bracket.rejected, st.bracket.points,
           (double)st.bracket.width_ns / 1e3, (double)st.bracket.spread_ns / 1e3, (double)st.latency_max_ns / 1e6,
           (unsigned long long)st.clamped, st.measured_hz);
}

static unsigned char g_mem[YEYE_STREAM_BYTES(16384)];

/* yeye_close() while the mock answers each step of the connect late: the
 * connect checks the stop flag between steps, so the close waits for at
 * most the step in progress. */
static int slow_close(const char* who, yeye_tracker* e, int64_t step_ns) {
    int64_t t;
    yrt_sleep_ns(YRT_MS(300));
    CHECK(yeye_state(e) == YEYE_OPENING);
    t = yrt_now_ns();
    yeye_close(e);
    t = yrt_now_ns() - t;
    printf("%s slowclose: yeye_close took %.0f ms (one step %.0f ms)\n", who, (double)t / 1e6, (double)step_ns / 1e6);
    CHECK(t < step_ns + YRT_MS(200));
    return 0;
}

static int run_core(int port, const char* sc) {
    static yeye_tracker e;
    yeye_stream st;
    yeye_desc d;
    yeye_info info;
    yeye_stats stats;
    char reply[64];
    int n = 0, host_time = 0, back = 0, rc;
    int64_t prev = INT64_MIN, start;
    int normal = strcmp(sc, "normal") == 0 || strcmp(sc, "big") == 0 || strcmp(sc, "negative") == 0;
    yeye_stream_init(&st, g_mem, sizeof g_mem);
    base(&d, YEYE_BACKEND_PUPIL_CORE, port, &st);
    if (strcmp(sc, "freeze") == 0) d.silent_ns = YRT_MS(500);
    if (strcmp(sc, "normal") == 0) {
        /* v0.7.0: Pupil Remote requests at the connect; one refused */
        d.commands = "c\nnope_at_connect";
    }
    CHECK(yeye_open(&e, &d));
    if (strcmp(sc, "slowclose") == 0) return slow_close("core", &e, YRT_MS(1500));
    rc = yeye_wait_running(&e, YRT_S(5));
    CHECK(rc == YEYE_RUNNING);
    if (rc != YEYE_RUNNING) { printf("core: %s\n", yeye_error(&e)); yeye_close(&e); return 1; }
    yeye_info_get(&e, &info);
    printf("core: model '%s', lib '%s', units %d, pupil %d, calibration %d\n", info.model, info.lib, info.units,
           info.pupil_unit, info.calibration);
    CHECK(strcmp(info.model, "Pupil Capture 3.5.1") == 0);
    CHECK(info.units == YEYE_UNITS_SCENE_NORM && info.pupil_unit == YEYE_PUPIL_MM && info.calibration);
    CHECK(info.scene_w == 0 && info.backend == YEYE_BACKEND_PUPIL_CORE);
    CHECK(info.serial[0] == '\0');   /* Pupil Remote reports no unit (v0.2.0) */
    yeye_stats_get(&e, &stats);
    CHECK(stats.commands_failed == (strcmp(sc, "normal") == 0 ? 1 : 0));   /* v0.7.0 */
    CHECK(yeye_file_open(&e, "S01", YRT_S(1)) == YEYE_ERR_NA);
    CHECK(yeye_cal_key(&e, 'c') == YEYE_OK);   /* queued; the backend refuses it */
    CHECK(yeye_cal_shown(&e, 1, yrt_now_ns()) == YEYE_ERR_NA);   /* Capture draws its own targets (v0.6.0) */
    if (strcmp(sc, "hostile") == 0) {
        /* 't' answered with 200 digits: refused, never read past the buffer */
        int64_t late = wait_lost(&e, YRT_S(5));
        printf("core hostile: LOST %.1f ms after the last arrival: %s\n", (double)late / 1e6, yeye_error(&e));
        CHECK(late >= 0);
        yeye_close(&e);
        return 0;
    }
    if (normal) {
        CHECK(yeye_record_start(&e, YRT_S(2)) == YEYE_OK);
        CHECK(yeye_record_state(&e) == YEYE_RECORD_ON);
        CHECK(yeye_command(&e, "v", reply, sizeof reply, YRT_S(2)) == YEYE_OK && strcmp(reply, "3.5.1") == 0);
        CHECK(yeye_command(&e, "bogus", reply, sizeof reply, YRT_S(2)) == YEYE_ERR_TRACKER &&
              strcmp(reply, "Unknown command.") == 0);
        CHECK(yeye_eyelink_read(&e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_NA);   /* v0.7.0 */
        /* v0.7.0: notifications; run_pupil_tests.py reads them in the mock's
         * log as Capture's backbone gets them */
        CHECK(yeye_pupil_core_notify(&e, "ysp.test", "\x82\xa5label\xa2go\xa1n\x03", 13, YRT_S(2)) == YEYE_OK);
        CHECK(yeye_pupil_core_notify(&e, "ysp.empty", NULL, 0, YRT_S(2)) == YEYE_OK);
        CHECK(yeye_pupil_core_notify(&e, "ysp.queued", NULL, 0, 0) == YEYE_OK);
        CHECK(yeye_pupil_core_notify(&e, "ysp bad", NULL, 0, YRT_S(2)) == YEYE_ERR_ARG);
        CHECK(yeye_pupil_core_notify(&e, "ysp.bad", "\x81\xa7subject\xa1x", 11, YRT_S(2)) == YEYE_ERR_ARG &&
              strstr(yeye_error(&e), "subject"));
        yrt_sleep_ns(YRT_MS(300));
        CHECK(yeye_mark(&e, "ysp_mark", yrt_now_ns() - YRT_MS(20)) >= 1);
        {
            yeye_cal c;
            int64_t until;
            CHECK(yeye_cal_start(&e, YEYE_CAL_CALIBRATE, 0.0f, 0.0f) == YEYE_OK);
            until = yrt_now_ns() + YRT_S(5);
            do { yeye_cal_poll(&e, &c); yrt_sleep_ns(YRT_MS(5)); } while (c.state < YEYE_CAL_DONE && yrt_now_ns() < until);
            printf("core: calibration state %d, result %d, '%s'\n", c.state, c.result, c.message);
            CHECK(c.state == YEYE_CAL_DONE && c.result == 0 && !c.visible);
            CHECK(yeye_cal_start(&e, YEYE_CAL_VALIDATE, 0.0f, 0.0f) == YEYE_OK);
            until = yrt_now_ns() + YRT_S(5);
            do { yeye_cal_poll(&e, &c); yrt_sleep_ns(YRT_MS(5)); } while (c.state < YEYE_CAL_DONE && yrt_now_ns() < until);
            printf("core: validation state %d, '%s'\n", c.state, c.message);
            CHECK(c.state == YEYE_CAL_DONE);
            CHECK(yeye_cal_start(&e, YEYE_CAL_DRIFT, 1.0f, 1.0f) == YEYE_OK);
            until = yrt_now_ns() + YRT_S(2);
            do { yeye_cal_poll(&e, &c); yrt_sleep_ns(YRT_MS(5)); } while (c.state < YEYE_CAL_DONE && yrt_now_ns() < until);
            CHECK(c.state == YEYE_CAL_FAILED);
        }
    }
    start = yrt_now_ns();
    while (yrt_now_ns() - start < YRT_S(normal ? 3 : 1)) {
        put_samples(&st, &n, &host_time, &prev, &back);
        yrt_sleep_ns(YRT_MS(5));
    }
    if (!normal) {
        int64_t late = wait_lost(&e, YRT_S(10));
        printf("core %s: LOST %.1f ms after the last arrival\n", sc, (double)late / 1e6);
        CHECK(late >= 0);
        if (strcmp(sc, "freeze") == 0) CHECK(late >= YRT_MS(500) && late < YRT_MS(800));
        else CHECK(late >= 0 && late < YRT_MS(100));
        CHECK(yeye_record_state(&e) == YEYE_RECORD_OFF);
    } else {
        CHECK(yeye_record_stop(&e, YRT_S(2)) == YEYE_OK);
    }
    put_samples(&st, &n, &host_time, &prev, &back);
    yeye_stats_get(&e, &stats);
    report("core", &e);
    if (normal) {
        yeye__plb* b = yeye__plb_of(&e);
        printf("core %s: %d samples (%d before a map), events: fixation %d/%d, blink %d/%d; dropped (too big) %u, "
               "malformed %u\n", sc, n, host_time, count_events(YIN_EYE_FIXATION, YIN_PRESS),
               count_events(YIN_EYE_FIXATION, YIN_RELEASE), count_events(YIN_EYE_BLINK, YIN_PRESS),
               count_events(YIN_EYE_BLINK, YIN_RELEASE), b->u.c.dropped, b->u.c.bad);
        CHECK(n > 300 && stats.bracket.ready && stats.bracket.rejected == 0);
        CHECK(host_time < 20);
        CHECK(stats.latency_max_ns < YRT_MS(50));
        CHECK(count_events(YIN_EYE_FIXATION, YIN_PRESS) >= 2 && count_events(YIN_EYE_FIXATION, YIN_RELEASE) >= 1);
        CHECK(count_events(YIN_EYE_BLINK, YIN_PRESS) >= 1 && count_events(YIN_EYE_BLINK, YIN_RELEASE) >= 1);
        CHECK(b->u.c.bad == 0);
        if (strcmp(sc, "big") == 0) CHECK(b->u.c.dropped >= 1);
        else CHECK(b->u.c.dropped == 0);
    }
    yeye_close(&e);
    yeye_close(&e);
    put_events();
    if (normal) CHECK(put_marks() == 1);
    return 0;
}

/* desc.serial (v0.2.0) against the mock's module serial: "wrongunit" names
 * another unit, "longserial" the first 63 of a 70-character serial (the
 * mock runs with --serial of 70), "swap" the mock's own until the mock
 * reports another after a freeze: each ends FAILED before any sample of
 * the other unit. */
static int run_neon_unit(int port, int tcp, const char* sc) {
    static yeye_tracker e;
    static const char long70[] = "LONG-SERIAL-0123456789012345678901234567890123456789012345678901234567";
    char want[64];
    yeye_stream st;
    yeye_desc d;
    yeye_info info;
    yeye_stats stats;
    uint64_t at_lost = 0;
    int64_t end;
    int saw_lost = 0, rc;
    yeye_stream_init(&st, g_mem, sizeof g_mem);
    base(&d, YEYE_BACKEND_PUPIL_NEON, port, &st);
    d.neon_tcp = tcp != 0;
    d.silent_ns = YRT_MS(500);
    d.retry_ns = YRT_MS(200);
    if (strcmp(sc, "longserial") == 0) {
        CHECK(strlen(long70) == 70);
        memcpy(want, long70, 63);
        want[63] = '\0';
        d.serial = want;
    } else {
        d.serial = strcmp(sc, "swap") == 0 ? "MOCK-MODULE-1" : "NOT-THIS-UNIT";
    }
    CHECK(yeye_open(&e, &d));
    if (strcmp(sc, "swap") == 0) {
        rc = yeye_wait_running(&e, YRT_S(5));
        CHECK(rc == YEYE_RUNNING);
        yeye_info_get(&e, &info);
        CHECK(strcmp(info.serial, "MOCK-MODULE-1") == 0);
    }
    end = yrt_now_ns() + YRT_S(10);
    while (yrt_now_ns() < end && yeye_state(&e) != YEYE_FAILED) {
        if (!saw_lost && yeye_state(&e) == YEYE_LOST) {
            saw_lost = 1;
            yeye_stats_get(&e, &stats);
            at_lost = stats.samples;
        }
        yrt_sleep_ns(YRT_MS(2));
    }
    yeye_stats_get(&e, &stats);
    printf("neon %s: %s; samples %llu (%llu at LOST), opens %u\n", sc, yeye_error(&e), (unsigned long long)stats.samples,
           (unsigned long long)at_lost, (unsigned)stats.opens);
    CHECK(yeye_state(&e) == YEYE_FAILED);
    CHECK(yeye_wait_running(&e, 0) == YEYE_ERR_STATE);
    /* the info names the unit that answered, as the error does */
    yeye_info_get(&e, &info);
    printf("neon %s: info.serial \"%s\" after FAILED\n", sc, info.serial);
    CHECK(strcmp(info.serial, strcmp(sc, "swap") == 0 ? "MOCK-MODULE-2" : strcmp(sc, "longserial") == 0 ? "" : "MOCK-MODULE-1") == 0);
    if (strcmp(sc, "swap") == 0) {
        CHECK(saw_lost && stats.samples == at_lost && stats.opens == 1);
        CHECK(strstr(yeye_error(&e), "is unit MOCK-MODULE-2; desc.serial names MOCK-MODULE-1") != NULL);
    } else {
        CHECK(stats.samples == 0 && stats.opens == 0);
        CHECK(strstr(yeye_error(&e), strcmp(sc, "longserial") == 0 ? "is unit (no serial of 1 to 63 characters)"
                                                                     : "is unit MOCK-MODULE-1; desc.serial names NOT-THIS-UNIT") != NULL);
    }
    yeye_close(&e);
    if (strcmp(sc, "longserial") == 0) {
        /* without desc.serial the unit runs, with no serial kept */
        d.serial = NULL;
        CHECK(yeye_open(&e, &d));
        CHECK(yeye_wait_running(&e, YRT_S(5)) == YEYE_RUNNING);
        yeye_info_get(&e, &info);
        CHECK(info.serial[0] == '\0');
        yeye_close(&e);
    }
    put_events();
    return 0;
}

static int run_neon(int port, int tcp, const char* sc) {
    static yeye_tracker e;
    yeye_stream st;
    yeye_desc d;
    yeye_info info;
    yeye_stats stats;
    int n = 0, host_time = 0, back = 0, rc;
    int64_t prev = INT64_MIN, start;
    int normal = strcmp(sc, "normal") == 0;
    if (strcmp(sc, "swap") == 0 || strcmp(sc, "wrongunit") == 0 || strcmp(sc, "longserial") == 0)
        return run_neon_unit(port, tcp, sc);
    yeye_stream_init(&st, g_mem, sizeof g_mem);
    base(&d, YEYE_BACKEND_PUPIL_NEON, port, &st);
    d.neon_tcp = tcp != 0;
    d.silent_ns = YRT_MS(500);
    CHECK(yeye_open(&e, &d));
    if (strcmp(sc, "slowclose") == 0) return slow_close("neon", &e, YRT_MS(1500));
    if (strcmp(sc, "unplugged") == 0) {
        CHECK(yeye_wait_running(&e, YRT_MS(1500)) == YEYE_ERR_TIMEOUT && yeye_state(&e) == YEYE_OPENING);
        printf("neon unplugged: %s, state %s\n", yeye_error(&e), yeye_state_name(yeye_state(&e)));
        yeye_close(&e);
        return 0;
    }
    rc = yeye_wait_running(&e, YRT_S(5));
    CHECK(rc == YEYE_RUNNING);
    if (rc != YEYE_RUNNING) { printf("neon: %s\n", yeye_error(&e)); yeye_close(&e); return 1; }
    yeye_info_get(&e, &info);
    printf("neon (%s): model '%s', lib '%s', units %d, scene %d x %d\n", tcp ? "tcp" : "udp", info.model, info.lib,
           info.units, info.scene_w, info.scene_h);
    CHECK(info.units == YEYE_UNITS_SCENE_PX && info.scene_w == 1600 && info.scene_h == 1200);
    CHECK(info.pupil_unit == YEYE_PUPIL_MM && !info.calibration && strstr(info.model, "Neon") == info.model);
    CHECK(strcmp(info.serial, "MOCK-MODULE-1") == 0);   /* the mock's module serial (v0.2.0) */
    CHECK(yeye_cal_start(&e, YEYE_CAL_CALIBRATE, 0.0f, 0.0f) == YEYE_ERR_NA);
    CHECK(yeye_cal_shown(&e, 1, yrt_now_ns()) == YEYE_ERR_NA);
    CHECK(yeye_command(&e, "x", NULL, 0, YRT_S(1)) == YEYE_ERR_NA);
    CHECK(yeye_eyelink_read(&e, "x", NULL, 0, YRT_S(1)) == YEYE_ERR_NA);
    CHECK(yeye_pupil_core_notify(&e, "x", NULL, 0, YRT_S(1)) == YEYE_ERR_NA);
    if (strcmp(sc, "noevents") == 0) {
        int k;
        printf("neon noevents: lib '%s'\n", info.lib);
        CHECK(strstr(info.lib, "no eye events") != NULL);
        start = yrt_now_ns();
        while (yrt_now_ns() - start < YRT_S(2)) {
            put_samples(&st, &n, &host_time, &prev, &back);
            yrt_sleep_ns(YRT_MS(5));
        }
        CHECK(yeye_state(&e) == YEYE_RUNNING);
        yeye_close(&e);
        put_samples(&st, &n, &host_time, &prev, &back);
        for (k = 0; k < g_nev; k++) CHECK(g_ev[k].type == YIN_PROXIMITY);   /* no eye events */
        printf("neon noevents: %d samples, %d events\n", n, g_nev);
        CHECK(n > 100);
        return 0;
    }
    if (normal) {
        CHECK(yeye_record_start(&e, YRT_S(2)) == YEYE_OK);
        CHECK(yeye_record_state(&e) == YEYE_RECORD_ON);
        yrt_sleep_ns(YRT_MS(300));
        CHECK(yeye_mark(&e, "ysp_mark", yrt_now_ns() - YRT_MS(20)) >= 1);
    }
    start = yrt_now_ns();
    while (yrt_now_ns() - start < YRT_S(normal ? 3 : 1)) {
        put_samples(&st, &n, &host_time, &prev, &back);
        yrt_sleep_ns(YRT_MS(5));
    }
    if (!normal) {
        int64_t late = wait_lost(&e, YRT_S(10));
        printf("neon %s: LOST %.1f ms after the last arrival\n", sc, (double)late / 1e6);
        CHECK(late >= 0);
        if (strcmp(sc, "freeze") == 0) CHECK(late >= YRT_MS(500) && late < YRT_MS(800));
        else CHECK(late >= 0 && late < YRT_MS(100));
    } else {
        CHECK(yeye_record_stop(&e, YRT_S(2)) == YEYE_OK);
        CHECK(yeye_record_state(&e) == YEYE_RECORD_OFF);
    }
    put_samples(&st, &n, &host_time, &prev, &back);
    yeye_stats_get(&e, &stats);
    report("neon", &e);
    {
        yeye__plb* b = yeye__plb_of(&e);
        printf("neon %s: %d samples (%d before a map, %d not after the one before), RTP packets %u, lost %u, "
               "malformed %u; events: fixation %d/%d, saccade %d/%d, blink %d/%d\n", sc, n, host_time, back,
               b->u.n.gaze.packets, b->u.n.gaze.lost, b->u.n.gaze.bad, count_events(YIN_EYE_FIXATION, YIN_PRESS),
               count_events(YIN_EYE_FIXATION, YIN_RELEASE), count_events(YIN_EYE_SACCADE, YIN_PRESS),
               count_events(YIN_EYE_SACCADE, YIN_RELEASE), count_events(YIN_EYE_BLINK, YIN_PRESS),
               count_events(YIN_EYE_BLINK, YIN_RELEASE));
        CHECK(back == 0);
        if (normal) {
            CHECK(n > 300 && stats.bracket.ready);
            CHECK(host_time < 40);
            CHECK(b->u.n.gaze.bad == 0 && b->u.n.events.bad == 0);
            CHECK(count_events(YIN_EYE_FIXATION, YIN_RELEASE) >= 1 && count_events(YIN_EYE_SACCADE, YIN_RELEASE) >= 1);
            CHECK(count_events(YIN_EYE_BLINK, YIN_PRESS) >= 1 &&
                  count_events(YIN_EYE_BLINK, YIN_PRESS) == count_events(YIN_EYE_BLINK, YIN_RELEASE));
        }
    }
    yeye_close(&e);
    yeye_close(&e);
    put_events();
    if (normal) CHECK(put_marks() == 1);
    return 0;
}

/* The mock run on this binary, as ctest and the mutants run it. */
static int run_live(const char* self) {
    char cmd[2048], dir[512];
    const char* src = getenv("YEYE_PUPIL_TESTS");   /* tests/eye */
    int rc;
#if defined(_WIN32)
    /* the mocks and the harness have run on Linux only */
    (void)self; (void)src; (void)cmd; (void)dir; (void)rc;
    printf("live: SKIP (not checked on Windows)\n");
    return 77;
#else
    if (system("uv --version > /dev/null 2>&1") != 0) {
        printf("live: SKIP (no uv)\n");
        return 77;
    }
    snprintf(dir, sizeof dir, "%s", getenv("YEYE_PUPIL_WORK") ? getenv("YEYE_PUPIL_WORK") : "eye_pupil_work");
    snprintf(cmd, sizeof cmd, "uv run --no-project --python 3.12 python -I \"%s/run_pupil_tests.py\" --quick --bin \"%s\" "
             "--work \"%s\"", src ? src : "tests/eye", self, dir);
    rc = system(cmd);
    if (rc == -1) return 2;
    if (WIFEXITED(rc)) rc = WEXITSTATUS(rc);
    return rc;
#endif
}

int main(int argc, char** argv) {
    const char* mode = argc >= 2 ? argv[1] : "";
    {
        yrt_ring_desc rd;
        memset(&rd, 0, sizeof rd);
        rd.memory = g_ring_mem;
        rd.bytes = sizeof g_ring_mem;
        if (!yrt_ring_open(&g_ring, &rd)) return 2;
    }
    if (argc < 2 || strcmp(mode, "unit") == 0) {
        unit_msgpack();
        unit_fixtrack();
        unit_seconds();
        unit_zmtp();
        unit_http();
        unit_sdp_url();
        unit_rtp();
        unit_neon();
        unit_serial();
        unit_merge();
        unit_notify_merge();
        unit_hostile_rep();
        unit_http_keep();
        unit_virtual_send();
        unit_neon_te_late();
        unit_ranges();
        unit_sdp_more();
        unit_ssrc_rr();
        unit_core_silence();
        unit_wait_dups();
        unit_neon_silence();
        unit_open_waits();
        printf("unit: %d checks, %d failed\n", g_checks, g_fail);
        if (g_fail) return 1;
        if (argc < 2 && getenv("YEYE_PUPIL_LIVE")) {
            char self[1024];
#if defined(__linux__)
            ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1);
            if (k <= 0) return 2;
            self[k] = '\0';
#else
            snprintf(self, sizeof self, "%s", argv[0]);
#endif
            return run_live(self);
        }
        return 0;
    } else if (strcmp(mode, "live") == 0) {
        return run_live(argv[0]);
    } else if (argc >= 5 && strcmp(mode, "core") == 0) {
        g_out = fopen(argv[3], "w");
        if (!g_out) return 2;
        run_core(atoi(argv[2]), argv[4]);
        fclose(g_out);
    } else if (argc >= 6 && strcmp(mode, "neon") == 0) {
        g_out = fopen(argv[3], "w");
        if (!g_out) return 2;
        run_neon(atoi(argv[2]), strcmp(argv[4], "tcp") == 0, argv[5]);
        fclose(g_out);
    } else {
        fprintf(stderr, "usage: eye_pupil_test [unit | live | core PORT OUT.tsv SCENARIO | "
                        "neon PORT OUT.tsv tcp|udp SCENARIO]\n");
        return 2;
    }
    printf("%s: %d checks, %d failed\n", mode, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
