/* rigfile_test.c - self-checking test for ysp/rigfile.h. No framework: it returns
 * 0 when every check passed and 1 after printing each failure.
 *
 *     gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror -Iinclude \
 *         -o rigfile_test tests/adapt/rigfile_test.c -lm -lpthread     (Linux)
 *
 * ysp/dpx.h's implementation is in (the glue's setup runs against its fake
 * libdpx), so glibc before 2.34 needs -ldl too.
 *     ... -lsetupapi                                          (MinGW)
 *
 * It writes under ./rig_test_work (the working folder) and points the
 * user config folder there (APPDATA on Windows, XDG_CONFIG_HOME on POSIX)
 * for the user-folder checks, so it never touches the real rig profile.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#if defined(__APPLE__)
/* v0.5.2: a save's F_FULLFSYNC, of the file and of the folder, counted
 * apart. With g_full_refuse set the volume refuses it, as a network volume
 * does, and the save must fall back to fsync(). */
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
static int g_full_calls, g_full_dirs, g_full_refuse;
static int test_fullfsync(int fd) {
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) g_full_dirs++; else g_full_calls++;
    if (g_full_refuse) { errno = ENOTSUP; return -1; }
    return fcntl(fd, F_FULLFSYNC);
}
#define YRIG__FULLFSYNC(fd) test_fullfsync(fd)
#endif
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"
/* v0.7.0's glue: ysp/eye.h's declarations (its desc only), ysp/dpx.h with
 * its implementation over the fake libdpx of dpx_test.c, then this header
 * again, which adds the glue */
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#include "ysp/eye.h"
#include "ysp/rigfile.h"
#include "dpx_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(_WIN32)
#include <direct.h>
#define getcwd _getcwd
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---------------------------------------------------------------- harness */

static int g_failures = 0;
static int g_checks = 0;

static void fail_s(int line, const char* what, const char* got, const char* want) {
    fprintf(stderr, "rigfile_test: FAIL at line %d: %s\n  got:  [%s]\n  want: [%s]\n", line, what, got ? got : "(null)", want ? want : "(null)");
    g_failures++;
}

#define CHECK(cond) do { g_checks++; if (!(cond)) { \
    fprintf(stderr, "rigfile_test: FAIL at line %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)
#define CHECK_I(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); g_checks++; \
    if (g_ != w_) { fprintf(stderr, "rigfile_test: FAIL at line %d: %s (got %lld, want %lld)\n", \
                            __LINE__, #got, g_, w_); g_failures++; } } while (0)
#define CHECK_S(got, want) do { const char* g_ = (got); const char* w_ = (want); g_checks++; \
    if (!g_ || !w_ || strcmp(g_, w_) != 0) fail_s(__LINE__, #got, g_, w_); } while (0)
#define CHECK_HAS(str, sub) do { const char* s_ = (str); g_checks++; \
    if (!s_ || !strstr(s_, (sub))) fail_s(__LINE__, "message lacks a substring", s_, (sub)); } while (0)

static uint64_t g_rng = 0x2545F4914F6CDD1DULL;
static uint64_t rnd64(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return g_rng;
}
static int rnd(int n) { return (int)(rnd64() % (uint64_t)n); }

static yrig_profile g_p, g_q;

/* yrig_find() for a role the check needs: a missing role is a failure,
 * and the check goes on with a scratch role instead of a NULL. A save that
 * failed (YRIG_ERR_IO, a held file) then a load that found no file left
 * g_q empty, and the next yrig_find(...)-> crashed the test (2026-10-27,
 * MSVC ctest -j 4). */
static yrig_role g_no_role;
static yrig_role* role_at(yrig_profile* p, const char* name, int line) {
    yrig_role* r = yrig_find(p, name);
    if (r) return r;
    fprintf(stderr, "rigfile_test: FAIL at line %d: no role \"%s\"\n", line, name ? name : "(null)");
    g_failures++;
    memset(&g_no_role, 0, sizeof g_no_role);
    return &g_no_role;
}
#define ROLE(p, name) role_at((p), (name), __LINE__)
static char g_buf[1 << 16];
static char g_err[512];

#define A64 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define B64 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define C64 "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"

/* The canonical bytes of build_golden()'s profile. */
static const char GOLDEN[] =
    "{\n"
    "  \"display\": {\n"
    "    \"calibration\": {\n"
    "      \"file\": \"display.yspcal\",\n"
    "      \"sha256\": \"" A64 "\"\n"
    "    },\n"
    "    \"onset_offset_s\": 0.0123\n"
    "  },\n"
    "  \"format\": \"ysp-rig 1\",\n"
    "  \"rig\": \"booth-2 \xC3\xA9\",\n"
    "  \"roles\": {\n"
    "    \"mm\": {\n"
    "      \"family\": \"mmbts\",\n"
    "      \"key\": \"serial:2341:0043::\",\n"
    "      \"options\": {\n"
    "        \"latched\": true\n"
    "      }\n"
    "    },\n"
    "    \"resp\": {\n"
    "      \"bounds\": {\n"
    "        \"date\": \"2026-10-08T09:00:00Z\",\n"
    "        \"hi_s\": 0.0011,\n"
    "        \"lo_s\": -0.0003,\n"
    "        \"n\": 200,\n"
    "        \"sha256\": \"" B64 "\"\n"
    "      },\n"
    "      \"family\": \"xid\",\n"
    "      \"key\": \"serial:0403:6001:FT4ABC12:\",\n"
    "      \"options\": {\n"
    "        \"baud\": 115200,\n"
    "        \"buttons\": {\n"
    "          \"1\": \"left\",\n"
    "          \"2\": \"right\"\n"
    "        },\n"
    "        \"ftdi_latency_s\": 0.001\n"
    "      }\n"
    "    },\n"
    "    \"trig\": {\n"
    "      \"family\": \"triggerbox\",\n"
    "      \"key\": \"serial:0403:6001:TB0123:\",\n"
    "      \"latency\": {\n"
    "        \"date\": \"2026-10-09T13:58:12Z\",\n"
    "        \"max_s\": 0.0021,\n"
    "        \"median_s\": 0.000577,\n"
    "        \"n\": 200,\n"
    "        \"p5_s\": 0.000201,\n"
    "        \"p95_s\": 0.000983,\n"
    "        \"sha256\": \"" C64 "\"\n"
    "      },\n"
    "      \"pulse_s\": 2\n"
    "    }\n"
    "  },\n"
    "  \"written\": \"2026-10-09T14:03:00Z\"\n"
    "}\n";

static void build_golden(yrig_profile* p) {
    yrig_role* r;
    yrig_init(p, "booth-2 \xC3\xA9");
    strcpy(p->written, "2026-10-09T14:03:00Z");
    CHECK_I(yrig_bind(p, "trig", YBOX_TRIGGERBOX, "serial:0403:6001:TB0123:"), YRIG_OK);
    r = ROLE(p, "trig");
    r->pulse_ns = 2000000000;
    r->latency.set = true;
    r->latency.n = 200;
    r->latency.p5_ns = 201000;
    r->latency.median_ns = 577000;
    r->latency.p95_ns = 983000;
    r->latency.max_ns = 2100000;
    strcpy(r->latency.date, "2026-10-09T13:58:12Z");
    strcpy(r->latency.sha256, C64);
    CHECK_I(yrig_bind(p, "resp", YBOX_XID, "serial:0403:6001:FT4ABC12:"), YRIG_OK);
    r = ROLE(p, "resp");
    r->baud = 115200;
    r->ftdi_latency_ns = 1000000;
    r->n_buttons = 2;
    strcpy(r->buttons[0].code, "2");
    strcpy(r->buttons[0].name, "right");
    strcpy(r->buttons[1].code, "1");
    strcpy(r->buttons[1].name, "left");
    r->bounds.set = true;
    r->bounds.n = 200;
    r->bounds.lo_ns = -300000;
    r->bounds.hi_ns = 1100000;
    strcpy(r->bounds.date, "2026-10-08T09:00:00Z");
    strcpy(r->bounds.sha256, B64);
    CHECK_I(yrig_bind(p, "mm", YBOX_MMBTS, "serial:2341:0043::"), YRIG_OK);
    ROLE(p, "mm")->latched = true;
    p->display.set = true;
    p->display.onset_offset_ns = 12300000;
    strcpy(p->display.calibration, "display.yspcal");
    strcpy(p->display.calibration_sha256, A64);
}

static void sha_hex(const char* s, size_t n, char out[65]) {
    uint8_t d[32];
    int i;
    yrig_sha256(s, n, d);
    for (i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* ------------------------------------------------------------ the format */

static void check_sha(void) {
    char h[65];
    char* big = (char*)malloc(1000000);
    sha_hex("", 0, h);
    CHECK_S(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha_hex("abc", 3, h);
    CHECK_S(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, h);
    CHECK_S(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    memset(big, 'a', 1000000);
    sha_hex(big, 1000000, h);
    CHECK_S(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    free(big);
}

static void check_round_trip(void) {
    size_t n;
    char h1[65], h2[65], want[65];
    build_golden(&g_p);
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    CHECK_I(n, sizeof GOLDEN - 1);
    CHECK_S(g_buf, GOLDEN);
    CHECK_I(yrig_write(&g_p, NULL, 0), n);
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    sha_hex(GOLDEN, sizeof GOLDEN - 1, want);
    CHECK_S(h1, want);
    /* parse, write: the same bytes, the same hash */
    CHECK_I(yrig_parse(&g_q, GOLDEN, sizeof GOLDEN - 1, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), n);
    CHECK_S(g_buf, GOLDEN);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    CHECK_I(g_q.n_roles, 3);
    CHECK_S(g_q.role[0].name, "mm");
    CHECK(g_q.role[0].latched && g_q.role[0].family_id == YBOX_MMBTS);
    CHECK_I(g_q.role[1].baud, 115200);
    CHECK_I(g_q.role[1].ftdi_latency_ns, 1000000);
    CHECK_I(g_q.role[1].n_buttons, 2);
    CHECK_S(g_q.role[1].buttons[0].code, "1");
    CHECK_S(g_q.role[1].buttons[1].name, "right");
    CHECK_I(g_q.role[1].bounds.lo_ns, -300000);
    CHECK_I(g_q.role[1].bounds.check, YRIG_CHECK_NOT_RUN);
    CHECK_I(g_q.role[2].pulse_ns, 2000000000);
    CHECK_I(g_q.role[2].latency.median_ns, 577000);
    CHECK_I(g_q.role[2].latency.check, YRIG_CHECK_NOT_RUN);
    CHECK_I(g_q.role[0].latency.check, YRIG_CHECK_NONE);
    CHECK_I(g_q.display.onset_offset_ns, 12300000);
    CHECK_I(g_q.display.check, YRIG_CHECK_NOT_RUN);
    CHECK_I(g_q.n_notes, 0);
    /* a hand edit in another spelling: the same canonical bytes and hash */
    {
        static const char hand[] =
            "\xEF\xBB\xBF{ \"written\":\"2026-10-09T14:03:00Z\", \"rig\":\"booth-2 \\u00e9\", \"format\":\"ysp-rig 1\",\r\n"
            "  \"roles\": { \"trig\": { \"pulse_s\": 2.000, \"latency\": { \"sha256\": \"" C64 "\", \"p95_s\": 983e-6,"
            " \"p5_s\": 2.01E-4, \"n\": 200, \"median_s\": 0.0005770, \"max_s\": 0.00210, \"date\": \"2026-10-09T13:58:12Z\" },"
            " \"key\": \"serial:0403:6001:TB0123:\", \"family\": \"triggerbox\", \"options\": {} },\n"
            "  \"mm\": {\"family\": \"mmbts\", \"key\": \"serial:2341:0043::\", \"options\": {\"latched\": true}},\n"
            "  \"resp\": {\"family\": \"xid\", \"key\": \"serial:0403:6001:FT4ABC12:\", \"options\": {\"latched\": false, \"baud\": 115200,"
            " \"ftdi_latency_s\": 1e-3, \"buttons\": {\"2\": \"right\", \"1\": \"left\"}}, \"bounds\": {\"n\": 200, \"lo_s\": -3e-4,"
            " \"hi_s\": 0.0011, \"date\": \"2026-10-08T09:00:00Z\", \"sha256\": \"" B64 "\"}}},\n"
            "  \"display\": {\"onset_offset_s\": 0.012300000, \"calibration\": {\"sha256\": \"" A64 "\", \"file\": \"display.yspcal\"}}}";
        CHECK_I(yrig_parse(&g_q, hand, sizeof hand - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), n);
        CHECK_S(g_buf, GOLDEN);
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
        CHECK_S(h2, h1);
    }
    /* seconds to the nanosecond, both ways */
    {
        static const char t[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{\"x\":{\"family\":\"line\","
                                "\"key\":\"k\",\"pulse_s\":15e-7}}}";
        CHECK_I(yrig_parse(&g_q, t, sizeof t - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(g_q.role[0].pulse_ns, 1500);
        yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK_HAS(g_buf, "\"pulse_s\": 0.0000015\n");
    }
    /* a minimal profile; and the canonical bytes of an empty one */
    {
        static const char minimal[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{}}";
        CHECK_I(yrig_parse(&g_q, minimal, sizeof minimal - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK_S(g_buf, "{\n  \"format\": \"ysp-rig 1\",\n  \"rig\": \"r\",\n  \"roles\": {},\n  \"written\": \"2026-01-01T00:00:00Z\"\n}\n");
    }
    /* a truncated buffer still ends in NUL; the length is the whole */
    {
        char small[10];
        CHECK_I(yrig_write(&g_p, small, sizeof small), n);
        CHECK(small[9] == '\0' && memcmp(small, "{\n  \"disp", 9) == 0);
    }
}

/* ----------------------------------------------------------- refusals */

/* GOLDEN with one edit; the result and a substring of the message. */
static void refuse(int line, const char* find, const char* repl, int code, const char* says) {
    static char t[1 << 16];
    const char* at = strstr(GOLDEN, find);
    size_t fl = strlen(find), rl = strlen(repl), pre;
    int rc;
    g_checks++;
    if (!at) { fprintf(stderr, "rigfile_test: FAIL at line %d: '%s' is not in GOLDEN\n", line, find); g_failures++; return; }
    pre = (size_t)(at - GOLDEN);
    memcpy(t, GOLDEN, pre);
    memcpy(t + pre, repl, rl);
    strcpy(t + pre + rl, at + fl);
    g_err[0] = '\0';
    rc = yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err);
    if (rc != code || !strstr(g_err, says) || g_q.n_roles != 0) {
        fprintf(stderr, "rigfile_test: FAIL at line %d: %d '%s' (want %d '%s')\n", line, rc, g_err, code, says);
        g_failures++;
    }
}
#define REFUSE(f, r, code, says) refuse(__LINE__, f, r, code, says)

static void check_refusals(void) {
    char* big;
    /* not JSON: the line and column */
    REFUSE("\"rig\": \"booth", "\"rig\" \"booth", YRIG_ERR_JSON, "line 10, column 9: ':' is expected");
    REFUSE("\"n\": 200,\n        \"sha256\": \"" B64, "\"n\": 200,,\n        \"sha256\": \"" B64, YRIG_ERR_JSON, "line 24, column 18");
    REFUSE("  \"written\"", "  // a comment\n  \"written\"", YRIG_ERR_JSON, "line 53, column 3");
    REFUSE("\"mm\": {", "\"trig\": {}, \"mm\": {", YRIG_ERR_JSON, "duplicate key \"trig\"");
    REFUSE("0.0123", "0.0123,", YRIG_ERR_JSON, "line 8");
    /* the format */
    REFUSE("\"ysp-rig 1\"", "\"ysp-rig 2\"", YRIG_ERR_FORMAT, "format: \"ysp-rig 2\" is not \"ysp-rig 1\"");
    REFUSE("\"format\": \"ysp-rig 1\",", "", YRIG_ERR_FORMAT, "format: is missing");
    REFUSE("\"ysp-rig 1\"", "1", YRIG_ERR_FORMAT, "format: must be a string");
    REFUSE("\"format\"", "\"Format\"", YRIG_ERR_FORMAT, "unknown key \"Format\"");
    /* the top level */
    REFUSE("\"rig\": \"booth-2 \xC3\xA9\",", "", YRIG_ERR_FORMAT, "rig: is missing");
    REFUSE("\"rig\": \"booth-2 \xC3\xA9\"", "\"rig\": \"\"", YRIG_ERR_FORMAT, "rig: must be 1 to 63 bytes");
    REFUSE("\"rig\": \"booth-2 \xC3\xA9\"", "\"rig\": \"a\\tb\"", YRIG_ERR_FORMAT, "rig: has a control character");
    REFUSE("\"rig\": \"booth-2 \xC3\xA9\"", "\"rig\": [\"booth\"]", YRIG_ERR_FORMAT, "rig: must be a string (line 10, column 10)");
    REFUSE("\"written\": \"2026-10-09T14:03:00Z\"", "\"written\": \"2026-10-09 14:03:00\"", YRIG_ERR_FORMAT, "written: must be a UTC date");
    REFUSE("\"written\": \"2026-10-09T14:03:00Z\"", "\"written\": \"2026-13-09T14:03:00Z\"", YRIG_ERR_FORMAT, "written: must be a UTC date");
    REFUSE(",\n  \"written\": \"2026-10-09T14:03:00Z\"", "", YRIG_ERR_FORMAT, "written: is missing");
    REFUSE("\"roles\": {", "\"roles\": [], \"x\": {", YRIG_ERR_FORMAT, "unknown key \"x\"");
    REFUSE("\"roles\": {\n    \"mm\"", "\"roles\": 5, \"r2\": {\n    \"mm\"", YRIG_ERR_FORMAT, "unknown key \"r2\"");
    REFUSE("\"display\": {", "\"display\": [", YRIG_ERR_JSON, "line");
    REFUSE("  \"display\": {\n    \"calibration\": {\n      \"file\": \"display.yspcal\",\n      \"sha256\": \"" A64 "\"\n    },\n    \"onset_offset_s\": 0.0123\n  },\n", "  \"display\": 0,\n", YRIG_ERR_FORMAT, "display: must be an object");
    /* a role */
    REFUSE("\"mm\": {", "\"m m\": {", YRIG_ERR_FORMAT, "roles: \"m m\" is not a role name");
    REFUSE("\"mm\": {", "\"abcdefghijabcdefghijabcdefghijab\": {", YRIG_ERR_FORMAT, "is not a role name");
    REFUSE("\"mm\": {\n      \"family\": \"mmbts\",", "\"mm\": {\n      \"family\": \"mmbtz\",", YRIG_ERR_FORMAT,
           "roles.mm.family: \"mmbtz\" is not a ysp/box.h family");
    REFUSE("\"family\": \"mmbts\",\n", "", YRIG_ERR_FORMAT, "roles.mm.family: is missing");
    REFUSE("\"key\": \"serial:2341:0043::\",\n", "", YRIG_ERR_FORMAT, "roles.mm.key: is missing");
    REFUSE("\"key\": \"serial:2341:0043::\"", "\"key\": 2341", YRIG_ERR_FORMAT, "roles.mm.key: must be a string");
    REFUSE("\"family\": \"xid\",", "\"family\": \"xid\", \"colour\": 1,", YRIG_ERR_FORMAT, "roles.resp: unknown key \"colour\"");
    REFUSE("\"latched\": true", "\"latched\": 1", YRIG_ERR_FORMAT, "roles.mm.options.latched: must be true or false");
    REFUSE("\"family\": \"mmbts\"", "\"family\": \"biosemi\"", YRIG_ERR_FORMAT, "roles.mm.options.latched: only an mmbts can be latched");
    REFUSE("\"baud\": 115200", "\"baud\": 0", YRIG_ERR_FORMAT, "roles.resp.options.baud: 0 is out of range");
    REFUSE("\"baud\": 115200", "\"baud\": 115200.5", YRIG_ERR_FORMAT, "roles.resp.options.baud: must be an integer");
    REFUSE("\"baud\": 115200", "\"baud\": \"115200\"", YRIG_ERR_FORMAT, "roles.resp.options.baud: must be an integer");
    REFUSE("\"ftdi_latency_s\": 0.001", "\"ftdi_latency_s\": 1", YRIG_ERR_FORMAT, "roles.resp.options.ftdi_latency_s: 1 is out of range");
    REFUSE("\"ftdi_latency_s\": 0.001", "\"ftdi_latency_s\": \"0.001\"", YRIG_ERR_FORMAT, "must be a number (seconds)");
    REFUSE("\"buttons\": {", "\"buttons\": [], \"x\": {", YRIG_ERR_FORMAT, "roles.resp.options: unknown key \"x\"");
    REFUSE("\"1\": \"left\"", "\"1\": 7", YRIG_ERR_FORMAT, "roles.resp.options.buttons.1: must be a string");
    REFUSE("\"1\": \"left\"", "\"1\": \"\"", YRIG_ERR_FORMAT, "roles.resp.options.buttons.1: must be 1 to 31 bytes");
    REFUSE("\"1\": \"left\"", "\"1234567890123456\": \"left\"", YRIG_ERR_FORMAT, "a button code is 1 to 15 bytes");
    REFUSE("\"options\": {\n        \"latched\": true\n      }", "\"options\": {\"latched\": true, \"buttons\": {\"a\":\"1\",\"b\":\"1\",\"c\":\"1\","
           "\"d\":\"1\",\"e\":\"1\",\"f\":\"1\",\"g\":\"1\",\"h\":\"1\",\"i\":\"1\",\"j\":\"1\",\"k\":\"1\",\"l\":\"1\",\"m\":\"1\",\"n\":\"1\",\"o\":\"1\","
           "\"p\":\"1\",\"q\":\"1\"}}", YRIG_ERR_FORMAT, "more than 16 buttons");
    REFUSE("\"pulse_s\": 2", "\"pulse_s\": 0", YRIG_ERR_FORMAT, "roles.trig.pulse_s: 0 is out of range");
    REFUSE("\"pulse_s\": 2", "\"pulse_s\": 0.0000000004", YRIG_ERR_FORMAT, "roles.trig.pulse_s: 0.0000000004 is out of range");
    REFUSE("\"pulse_s\": 2", "\"pulse_s\": 11", YRIG_ERR_FORMAT, "roles.trig.pulse_s: 11 is out of range");
    REFUSE("\"pulse_s\": 2", "\"pulse_s\": null", YRIG_ERR_FORMAT, "roles.trig.pulse_s: must be a number (seconds)");
    /* latency and bounds */
    REFUSE("\"max_s\": 0.0021,\n", "", YRIG_ERR_FORMAT, "roles.trig.latency.max_s: is missing");
    REFUSE("\"median_s\": 0.000577", "\"median_s\": 0.00099", YRIG_ERR_FORMAT, "roles.trig.latency: p5_s <= median_s <= p95_s <= max_s");
    REFUSE("\"p5_s\": 0.000201,\n", "\"p5_s\": 0.000201,\n        \"lo_s\": 0,\n", YRIG_ERR_FORMAT, "roles.trig.latency: unknown key \"lo_s\"");
    REFUSE("\"n\": 200,\n        \"p5_s\"", "\"n\": 0,\n        \"p5_s\"", YRIG_ERR_FORMAT, "roles.trig.latency.n: 0 is out of range");
    REFUSE("\"n\": 200,\n        \"p5_s\"", "\"n\": -1,\n        \"p5_s\"", YRIG_ERR_FORMAT, "roles.trig.latency.n: -1 is out of range");
    REFUSE("\"sha256\": \"" C64 "\"", "\"sha256\": \"" "C" C64 "\"", YRIG_ERR_FORMAT, "roles.trig.latency.sha256: must be 64 lowercase hex digits");
    REFUSE("\"sha256\": \"" C64 "\"", "\"sha256\": \"CCcccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\"", YRIG_ERR_FORMAT,
           "roles.trig.latency.sha256: must be 64 lowercase hex digits");
    REFUSE("\"date\": \"2026-10-09T13:58:12Z\",\n", "", YRIG_ERR_FORMAT, "roles.trig.latency.date: is missing");
    REFUSE("\"date\": \"2026-10-09T13:58:12Z\"", "\"date\": \"2026-10-09T25:58:12Z\"", YRIG_ERR_FORMAT, "roles.trig.latency.date: must be a UTC date");
    REFUSE("\"lo_s\": -0.0003", "\"lo_s\": 0.0012", YRIG_ERR_FORMAT, "roles.resp.bounds: lo_s <= hi_s does not hold");
    REFUSE("\"hi_s\": 0.0011,\n", "", YRIG_ERR_FORMAT, "roles.resp.bounds.hi_s: is missing");
    REFUSE("\"lo_s\": -0.0003", "\"lo_s\": -1e400", YRIG_ERR_FORMAT, "roles.resp.bounds.lo_s: -1e400 is out of range");
    REFUSE("\"bounds\": {", "\"bounds\": [], \"b2\": {", YRIG_ERR_FORMAT, "unknown key \"b2\"");
    REFUSE("\"bounds\": {\n        \"date\"", "\"bounds\": {\"x\": 1,\n        \"date\"", YRIG_ERR_FORMAT, "roles.resp.bounds: unknown key \"x\"");
    /* display */
    REFUSE("\"onset_offset_s\": 0.0123", "\"onset_offset_s\": 2", YRIG_ERR_FORMAT, "display.onset_offset_s: 2 is out of range");
    REFUSE("    \"onset_offset_s\": 0.0123\n", "    \"x\": 0\n", YRIG_ERR_FORMAT, "display: unknown key \"x\"");
    REFUSE("},\n    \"onset_offset_s\": 0.0123\n", "}\n", YRIG_ERR_FORMAT, "display.onset_offset_s: is missing");
    REFUSE("\"file\": \"display.yspcal\"", "\"file\": \"../display.yspcal\"", YRIG_ERR_FORMAT, "display.calibration.file: must be a file name");
    REFUSE("\"file\": \"display.yspcal\"", "\"file\": \"sub/display.yspcal\"", YRIG_ERR_FORMAT, "display.calibration.file: must be a file name");
    REFUSE("\"file\": \"display.yspcal\"", "\"file\": \"c:display.yspcal\"", YRIG_ERR_FORMAT, "display.calibration.file: must be a file name");
    REFUSE("\"file\": \"display.yspcal\",\n", "", YRIG_ERR_FORMAT, "display.calibration.file: is missing");
    REFUSE("\"sha256\": \"" A64 "\"", "\"sha256\": \"" A64 "\", \"z\": 1", YRIG_ERR_FORMAT, "display.calibration: unknown key \"z\"");
    REFUSE("\"sha256\": \"" A64 "\"", "\"sha256\": 5", YRIG_ERR_FORMAT, "display.calibration.sha256: must be 64 lowercase hex digits");
    /* the root is not an object; too deep; too large; too many roles */
    CHECK_I(yrig_parse(&g_q, "[]", 2, NULL, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "the profile: must be an object");
    { static const char deep[] = "{\"format\":[[[[[[[[1]]]]]]]]}"; CHECK_I(yrig_parse(&g_q, deep, sizeof deep - 1, NULL, g_err, sizeof g_err), YRIG_ERR_JSON); }
    CHECK_HAS(g_err, "nested deeper");
    big = (char*)malloc(YRIG_MAX_BYTES + 2);
    memset(big, ' ', YRIG_MAX_BYTES + 1);
    big[0] = '{';
    big[YRIG_MAX_BYTES] = '}';
    CHECK_I(yrig_parse(&g_q, big, YRIG_MAX_BYTES + 1, NULL, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "larger than");
    free(big);
    {
        char t[8192];
        int k, p = 0;
        p += snprintf(t + p, sizeof t - (size_t)p, "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{");
        for (k = 0; k < 33; k++) p += snprintf(t + p, sizeof t - (size_t)p, "%s\"r%d\":{\"family\":\"line\",\"key\":\"k\"}", k ? "," : "", k);
        p += snprintf(t + p, sizeof t - (size_t)p, "}}");
        CHECK_I(yrig_parse(&g_q, t, (size_t)p, NULL, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "roles: more than 32 roles");
        /* 32 is fine */
        p = 0;
        p += snprintf(t + p, sizeof t - (size_t)p, "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{");
        for (k = 0; k < 32; k++) p += snprintf(t + p, sizeof t - (size_t)p, "%s\"r%d\":{\"family\":\"line\",\"key\":\"k\"}", k ? "," : "", k);
        p += snprintf(t + p, sizeof t - (size_t)p, "}}");
        CHECK_I(yrig_parse(&g_q, t, (size_t)p, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(g_q.n_roles, 32);
    }
    CHECK_I(yrig_parse(NULL, "{}", 2, NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_parse(&g_q, NULL, 2, NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_parse(&g_q, "", 0, NULL, NULL, 0), YRIG_ERR_JSON);   /* no message buffer: fine */
    /* a profile in memory that its format cannot hold is not hashed */
    {
        char h[65];
        build_golden(&g_q);
        strcpy(g_q.role[0].name, "bad name");
        CHECK_I(yrig_hash(&g_q, h), YRIG_ERR_FORMAT);
        CHECK_S(h, "");
        build_golden(&g_q);
        strcpy(g_q.rig, "\xFF");
        CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), 0);
        CHECK_I(yrig_hash(&g_q, h), YRIG_ERR_FORMAT);
    }
}

/* ------------------------------------------------- the profile in memory */

static void check_edit(void) {
    int k;
    yrig_role* r;
    char name[16];
    yrig_init(&g_q, NULL);
    CHECK_S(g_q.rig, "rig");
    CHECK(yrig_add(&g_q, "bad name") == NULL);
    CHECK(yrig_add(&g_q, "") == NULL);
    for (k = 0; k < YRIG_MAX_ROLES; k++) {
        snprintf(name, sizeof name, "r%d", k);
        CHECK(yrig_add(&g_q, name) != NULL);
    }
    CHECK(yrig_add(&g_q, "r5") == &g_q.role[5]);        /* found, not added */
    CHECK(yrig_add(&g_q, "one-more") == NULL);
    CHECK_I(yrig_bind(&g_q, "one-more", YBOX_LINE, "k"), YRIG_ERR_FULL);
    CHECK_I(yrig_bind(&g_q, "r1", YBOX_LINE, "k"), YRIG_OK);
    CHECK(yrig_remove(&g_q, "r0"));
    CHECK(!yrig_remove(&g_q, "r0"));
    CHECK_I(g_q.n_roles, 31);
    CHECK_S(g_q.role[0].name, "r1");
    CHECK_S(g_q.role[0].family, "line");
    CHECK_I(yrig_bind(&g_q, "r1", 0, "k"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "r1", YBOX_FAMILY_LAST + 1, "k"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "r1", YBOX_LINE, ""), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "bad name", YBOX_LINE, "k"), YRIG_ERR_ARG);
    /* a binding clears what was measured on the old device */
    build_golden(&g_q);
    r = ROLE(&g_q, "mm");
    CHECK(r && r->latched);
    CHECK_I(yrig_bind(&g_q, "mm", YBOX_LINES, "serial:0403:6001:AD1:"), YRIG_OK);
    CHECK(!r->latched);
    r = ROLE(&g_q, "trig");
    CHECK(r->latency.set);
    CHECK_I(yrig_bind(&g_q, "trig", YBOX_TRIGGERBOX, "serial:0403:6001:TB9999:"), YRIG_OK);
    CHECK(!r->latency.set && r->pulse_ns == 2000000000);
    CHECK(yrig_find(&g_q, NULL) == NULL && yrig_find(NULL, "x") == NULL);
    CHECK_S(yrig_check_name(YRIG_CHECK_DIFFERS), "differs");
    CHECK_S(yrig_check_name(99), "?");
}

/* -------------------------------------------------------- files and checks */

static char g_cwd[700];
static char g_dir[800];

static bool file_exists(const char* p) {
    FILE* f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static bool write_text(const char* path, const char* s) {
    FILE* f = fopen(path, "wb");
    bool ok = f && fwrite(s, 1, strlen(s), f) == strlen(s);
    if (f) fclose(f);
    return ok;
}

/* An output latency file as examples/device/out_latency.c writes it. */
static const char LATFILE[] =
    "# ysp output latency: edge minus the time before the write (docs/devices_spec.md 12)\n"
    "format ysp-out-latency 1\n"
    "date 2026-10-09T13:58:12Z\n"
    "ysp_device 0.2.0\n"
    "out_family lines (simulated)\n"
    "n 200\n"
    "missed 0\n"
    "min_s 0.0001500\n"
    "p5_s 0.0002010\n"
    "median_s 0.0005770\n"
    "p95_s 0.0009830\n"
    "max_s 0.0021000\n"
    "mean_s 0.0006000\n"
    "samples_s 0.0001500 0.0021000\n";

static void check_files(void) {
    char path[900], sha[65], bsha[65], csha[65], lp[1000];
    yrig_loopback lb;
    yrig_role* r;
    int k;
    CHECK(getcwd(g_cwd, sizeof g_cwd) != NULL);
    snprintf(g_dir, sizeof g_dir, "%s" YRIG__SEP "rig_test_work" YRIG__SEP "rig", g_cwd);
    /* the output latency file's summary */
    CHECK_I(yrig_read_latency(LATFILE, strlen(LATFILE), &lb, g_err, sizeof g_err), YRIG_OK);
    CHECK(lb.n == 200 && lb.p5_ns == 201000 && lb.median_ns == 577000 && lb.p95_ns == 983000 && lb.max_ns == 2100000);
    CHECK_S(lb.date, "2026-10-09T13:58:12Z");
    CHECK_I(yrig_read_latency("format other 1\n", 15, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "not an output latency file");
    CHECK_I(yrig_read_latency("format ysp-out-latency 1\nn 0\nmissed 9\n", 37, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "without its summary");
    CHECK_I(yrig_read_latency("n 5\n", 4, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    {
        /* every field but the format line: not this file */
        const char* f = strstr(LATFILE, "format ysp-out-latency 1\n");
        char t[1024];
        size_t pre = (size_t)(f - LATFILE);
        memcpy(t, LATFILE, pre);
        strcpy(t + pre, f + 25);
        CHECK_I(yrig_read_latency(t, strlen(t), &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "no format line");
    }
    CHECK_I(yrig_read_latency("format ysp-out-latency 1\r\nn x\r\n", 31, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "bad n");
    /* store it; the profile names it */
    CHECK_I(yrig_store_loopback(g_dir, LATFILE, strlen(LATFILE), sha, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(sha, lb.sha256);
    snprintf(lp, sizeof lp, "%s" YRIG__SEP "loopback" YRIG__SEP "%s.txt", g_dir, sha);
    CHECK(file_exists(lp));
    CHECK_I(yrig_store_loopback(g_dir, LATFILE, strlen(LATFILE), sha, g_err, sizeof g_err), YRIG_OK);   /* again: same file */
    CHECK_I(yrig_store_loopback(g_dir, "resp bounds\n", 12, bsha, g_err, sizeof g_err), YRIG_OK);
    snprintf(path, sizeof path, "%s" YRIG__SEP "display.yspcal", g_dir);
    CHECK(write_text(path, "a calibration"));
    sha_hex("a calibration", 13, csha);
    build_golden(&g_p);
    r = ROLE(&g_p, "trig");
    r->latency = lb;
    r = ROLE(&g_p, "resp");
    strcpy(r->bounds.sha256, bsha);
    strcpy(g_p.display.calibration_sha256, csha);
    snprintf(path, sizeof path, "%s" YRIG__SEP "profile.json", g_dir);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK(strcmp(g_p.written, "2026-10-09T14:03:00Z") != 0 && g_p.written[19] == 'Z');
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(g_q.dir, g_dir);
    CHECK_I(g_q.n_notes, 0);
    CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_OK);
    CHECK_I(ROLE(&g_q, "mm")->latency.check, YRIG_CHECK_NONE);
    CHECK_I(g_q.display.check, YRIG_CHECK_OK);
    /* the file holds the canonical bytes */
    {
        char* text;
        size_t n;
        char h1[65], h2[65];
        CHECK_I(yrig__read(path, YRIG_MAX_BYTES, &text, &n), YRIG_OK);
        CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), n);
        CHECK(text && memcmp(text, g_buf, n) == 0);
        sha_hex(text, n, h1);
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
        CHECK_S(h2, h1);
        free(text);
    }
    /* the summary edited by hand: DIFFERS */
    ROLE(&g_p, "trig")->latency.median_ns = 578000;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.n_notes, 1);
    CHECK_HAS(g_q.notes[0], "roles.trig.latency");
    CHECK_HAS(g_q.notes[0], "does not match the profile's summary: the role's tier is UNKNOWN");
    ROLE(&g_p, "trig")->latency.median_ns = 577000;
#if defined(__APPLE__)
    g_full_calls = g_full_dirs = 0;
    g_full_refuse = 1;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_full_calls, 1);
    CHECK_I(g_full_dirs, 1);
    g_full_refuse = 0;
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_OK);
    g_full_calls = g_full_dirs = 0;
#endif
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
#if defined(__APPLE__)
    CHECK_I(g_full_calls, 1);
    CHECK_I(g_full_dirs, 1);
#endif
    /* a loopback file changed: CHANGED */
    CHECK(write_text(lp, "format ysp-out-latency 1\nn 1\n"));
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_CHANGED);
    CHECK_HAS(g_q.notes[0], "has changed");
    /* removed: MISSING; the calibration too */
    CHECK(remove(lp) == 0);
    snprintf(path, sizeof path, "%s" YRIG__SEP "display.yspcal", g_dir);
    CHECK(write_text(path, "another calibration"));
    snprintf(path, sizeof path, "%s" YRIG__SEP "profile.json", g_dir);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_MISSING);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_OK);
    CHECK_I(g_q.display.check, YRIG_CHECK_CHANGED);
    CHECK_I(g_q.n_notes, 2);
    CHECK_HAS(g_q.notes[0], "is missing");
    CHECK_HAS(g_q.notes[1], "display.calibration: display.yspcal has changed");
    /* the same text without a folder: NOT_RUN, no notes */
    {
        char* text;
        size_t n;
        CHECK_I(yrig__read(path, YRIG_MAX_BYTES, &text, &n), YRIG_OK);
        CHECK_I(yrig_parse(&g_q, text, n, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_NOT_RUN);
        CHECK_I(g_q.n_notes, 0);
        CHECK_S(g_q.dir, "");
        free(text);
    }
    /* many failing checks: the notes stop at YRIG_MAX_NOTES */
    {
        yrig_init(&g_p, "many");
        for (k = 0; k < 20; k++) {
            char name[8];
            snprintf(name, sizeof name, "r%d", k);
            CHECK_I(yrig_bind(&g_p, name, YBOX_XID, "k"), YRIG_OK);
            r = ROLE(&g_p, name);
            r->bounds.set = true;
            r->bounds.n = 1;
            strcpy(r->bounds.date, "2026-10-09T00:00:00Z");
            strcpy(r->bounds.sha256, C64);
        }
        snprintf(path, sizeof path, "%s" YRIG__SEP "many.json", g_dir);
        CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(g_q.n_notes, YRIG_MAX_NOTES);
    }
    /* files that are not there, or not profiles */
    snprintf(path, sizeof path, "%s" YRIG__SEP "nothing.json", g_dir);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_ERR_MISSING);
    CHECK_HAS(g_err, "no rig profile at");
    snprintf(path, sizeof path, "%s" YRIG__SEP "display.yspcal", g_dir);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_ERR_JSON);
    CHECK_HAS(g_err, "display.yspcal: line 1, column 1");
    CHECK_I(yrig_load_file(&g_q, "", g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_store_loopback("", "x", 1, sha, g_err, sizeof g_err), YRIG_ERR_ARG);
    /* a profile file beside the program: its folder is "." */
    CHECK_I(yrig_save_file(&g_p, "rig_test_here.json", g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, "rig_test_here.json", g_err, sizeof g_err), YRIG_OK);
    CHECK_S(g_q.dir, ".");
    remove("rig_test_here.json");
    printf("  files and checks: ok\n");
}

/* ------------------------------------------------------------ held files */

/* v0.5.1: another program holds the profile. Under MSVC ctest -j 4 a save
 * failed with YRIG_ERR_IO in about 1 run of 150 (ERROR_ACCESS_DENIED from
 * MoveFileExW; the holder is outside the test, likely a scanner), and the
 * test crashed after it. Now the rename tries 5 times, 10 ms apart. */
#if defined(_WIN32)
static HANDLE g_held, g_releaser_up;
static wchar_t g_held_tmp[900];

/* Closes g_held 1 ms after the save's temporary file exists: by then the
 * first rename has failed, and a later try must succeed. It runs at
 * TIME_CRITICAL and spins, and the save starts only once it runs: with a
 * Sleep() in it, it let go too late for the 40 ms of tries in 5 of 1200
 * runs, 4 copies at a time beside ctest -j 4. */
static DWORD WINAPI release_when_saving(LPVOID arg) {
    LARGE_INTEGER t0, t, fq;
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&t0);
    SetEvent(g_releaser_up);
    do QueryPerformanceCounter(&t);
    while (GetFileAttributesW(g_held_tmp) == INVALID_FILE_ATTRIBUTES && t.QuadPart - t0.QuadPart < 2 * fq.QuadPart);
    t0 = t;
    do QueryPerformanceCounter(&t);
    while ((t.QuadPart - t0.QuadPart) * 1000 < fq.QuadPart);
    CloseHandle(g_held);
    return 0;
}

static HANDLE hold(const char* path) {
    wchar_t w[900];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 900);
    /* as a scanner or Python's open() does: no FILE_SHARE_DELETE */
    return CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}
#endif

static void check_held(void) {
#if defined(_WIN32)
    char path[900], tmp[920];
    char* before;
    char* after;
    size_t nb, na;
    LARGE_INTEGER t0, t1, fq;
    HANDLE th;
    int rc;
    snprintf(path, sizeof path, "%s" YRIG__SEP "held.json", g_dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    MultiByteToWideChar(CP_UTF8, 0, tmp, -1, g_held_tmp, 900);
    build_golden(&g_p);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig__read(path, YRIG_MAX_BYTES, &before, &nb), YRIG_OK);
    /* held for the whole save: the tries end, the old file stays, the
     * temporary goes, and the message says why */
    g_held = hold(path);
    CHECK(g_held != INVALID_HANDLE_VALUE);
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&t0);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_ERR_IO);
    QueryPerformanceCounter(&t1);
    CHECK_HAS(g_err, "cannot replace it (Windows error 5");
    CHECK_HAS(g_err, "the old file stays");
    CHECK((t1.QuadPart - t0.QuadPart) * 1000 / fq.QuadPart >= 35);   /* 5 tries, 4 waits of 10 ms */
    /* a load meanwhile: a reader denies no one (v0.5.1; _wfopen_s did) */
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CloseHandle(g_held);
    CHECK(!file_exists(tmp));
    CHECK_I(yrig__read(path, YRIG_MAX_BYTES, &after, &na), YRIG_OK);
    CHECK(before && after && na == nb && memcmp(before, after, nb) == 0);
    free(after);
    /* held, and let go during the save: a later try replaces it */
    g_held = hold(path);
    CHECK(g_held != INVALID_HANDLE_VALUE);
    g_p.display.onset_offset_ns = 4500000;
    g_releaser_up = CreateEventW(NULL, TRUE, FALSE, NULL);
    th = CreateThread(NULL, 0, release_when_saving, NULL, 0, NULL);
    CHECK(th != NULL && g_releaser_up != NULL);
    if (th) WaitForSingleObject(g_releaser_up, INFINITE);
    rc = yrig_save_file(&g_p, path, g_err, sizeof g_err);
    CHECK_I(rc, YRIG_OK);
    if (rc != YRIG_OK) fprintf(stderr, "rigfile_test: %s\n", g_err);
    if (th) {
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
    }
    if (g_releaser_up) CloseHandle(g_releaser_up);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.display.onset_offset_ns, 4500000);
    CHECK(!file_exists(tmp));
    free(before);
    remove(path);
    printf("  held files: the old file stays, a later try replaces it, a load reads it: ok\n");
#else
    printf("  held files: Windows only (POSIX rename replaces an open file)\n");
#endif
}

/* --------------------------------------------------------- the user folder */

static void set_config_home(const char* dir) {
#if defined(_WIN32)
    wchar_t w[800];
    MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 800);
    SetEnvironmentVariableW(L"APPDATA", w);
#elif defined(__APPLE__)
    setenv("HOME", dir, 1);               /* $HOME/Library/Application Support */
#else
    setenv("XDG_CONFIG_HOME", dir, 1);
#endif
}

/* The rig folder yrt_user_dir gives for a config base. */
static void rig_dir_of(const char* base, char* out, size_t cap) {
#if defined(__APPLE__)
    snprintf(out, cap, "%s/Library/Application Support/ysp/rig", base);
#else
    snprintf(out, cap, "%s" YRIG__SEP "ysp" YRIG__SEP "rig", base);
#endif
}

static void check_user_folder(void) {
    char base[800], dir[800], want[900], path[900], home[700];
    snprintf(home, sizeof home, "%s", getenv("HOME") ? getenv("HOME") : "");
    snprintf(base, sizeof base, "%s" YRIG__SEP "rig_test_work" YRIG__SEP "cfg", g_cwd);
    set_config_home(base);
#if !defined(_WIN32)
    if (yrig_dir(dir, sizeof dir) != YRIG_OK && home[0]) {
        /* The working folder is under one that all users can write (/tmp),
         * which yrt_user_dir rightly refuses: use one under HOME. */
        snprintf(base, sizeof base, "%s/.cache/ysp_rigfile_test", home);
        CHECK(yrig__mkdirs(base));
        set_config_home(base);
        printf("  user folder: the working folder is under a folder all users can write; using %s\n", base);
    }
#endif
    CHECK_I(yrig_dir(dir, sizeof dir), YRIG_OK);
    rig_dir_of(base, want, sizeof want);
    CHECK_S(dir, want);
    { char tiny[4]; CHECK_I(yrig_dir(tiny, sizeof tiny), YRIG_ERR_FOLDER); }
    CHECK_I(yrig_dir(NULL, 4), YRIG_ERR_ARG);
    CHECK_I(yrig_path(dir, NULL, path, sizeof path), YRIG_OK);
    snprintf(want, sizeof want, "%s" YRIG__SEP "profile.json", dir);
    CHECK_S(path, want);
    CHECK_I(yrig_path(dir, "profile", path, sizeof path), YRIG_OK);
    CHECK_S(path, want);
    CHECK_I(yrig_path(dir, "booth-2_b", path, sizeof path), YRIG_OK);
    CHECK_I(yrig_path(dir, "../x", path, sizeof path), YRIG_ERR_ARG);
    CHECK_I(yrig_path(dir, "a.json", path, sizeof path), YRIG_ERR_ARG);
    CHECK_I(yrig_path(dir, "a b", path, sizeof path), YRIG_ERR_ARG);
    CHECK_I(yrig_path(dir, "a/b", path, sizeof path), YRIG_ERR_ARG);
    CHECK_I(yrig_path(dir, "a", path, 8), YRIG_ERR_ARG);
    CHECK_S(path, "");
    CHECK_I(yrig_path("", "a", path, sizeof path), YRIG_ERR_ARG);
    /* nothing there yet (a run before this one left its files) */
    remove(want);
    {
        char b2[900];
        CHECK_I(yrig_path(dir, "booth2", b2, sizeof b2), YRIG_OK);
        remove(b2);
    }
    CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_ERR_MISSING);
    /* save makes the folders */
    build_golden(&g_p);
    CHECK_I(yrig_save(&g_p, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(file_exists(want));
    CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(g_q.dir, dir);
    CHECK_I(g_q.n_roles, 3);
    CHECK_I(g_q.n_notes, 3);       /* the golden profile's files are not there */
    strcpy(g_p.rig, "second rig");
    CHECK_I(yrig_save(&g_p, "booth2", g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load(&g_q, "booth2", g_err, sizeof g_err), YRIG_OK);
    CHECK_S(g_q.rig, "second rig");
    CHECK_I(yrig_load(&g_q, "booth3", g_err, sizeof g_err), YRIG_ERR_MISSING);
    CHECK_I(yrig_load(&g_q, "../booth2", g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "is not a profile name");
    CHECK_I(yrig_save(&g_p, "a.b", g_err, sizeof g_err), YRIG_ERR_ARG);
    /* no config folder: a relative variable is none, and nothing else is tried */
    set_config_home("relative" YRIG__SEP "cfg");
#if defined(_WIN32)
    CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_ERR_FOLDER);
    CHECK_HAS(g_err, "no rig folder");
    CHECK_I(yrig_save(&g_p, NULL, g_err, sizeof g_err), YRIG_ERR_FOLDER);
#else
    /* XDG_CONFIG_HOME relative is ignored: HOME's folder; leave HOME alone */
#endif
#if !defined(_WIN32)
    {
        /* a planted folder: all users can write it */
        char planted[900];
        snprintf(planted, sizeof planted, "%s/rig_test_work/planted", g_cwd);
        mkdir(planted, 0777);
        CHECK(chmod(planted, 0777) == 0);
        set_config_home(planted);
        CHECK_I(yrig_dir(dir, sizeof dir), YRIG_ERR_FOLDER);
        CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_ERR_FOLDER);
        CHECK_HAS(g_err, "another user can write it");
        CHECK_I(yrig_save(&g_p, NULL, g_err, sizeof g_err), YRIG_ERR_FOLDER);
        CHECK(!file_exists("rig_test_work/planted/ysp/rig/profile.json"));
        /* a good base with a planted rig folder under it */
        set_config_home(base);
        rig_dir_of(base, planted, sizeof planted);
        CHECK(chmod(planted, 0777) == 0);
        CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_ERR_FOLDER);
        CHECK(chmod(planted, 0700) == 0);
        CHECK_I(yrig_load(&g_q, NULL, g_err, sizeof g_err), YRIG_OK);
        printf("  user folder: planted folders refused\n");
    }
#else
    printf("  user folder: the planted-folder check is POSIX only (yrt_user_dir reads no ACL on Windows)\n");
#endif
#if defined(__APPLE__)
    setenv("HOME", home, 1);
#else
    set_config_home(base);
#endif
}

/* ------------------------------------------------- binding through a fake */

typedef struct fakebox {
    char     key[160];
    uint8_t  bytes[256];
    int      n, opens;
} fakebox;
static fakebox g_fb;
static int64_t g_now = 1000000000;
static int64_t now_fn(void* ctx) { (void)ctx; return g_now; }

static void* f_open(void* user, const char* key, char* found, size_t cap) {
    fakebox* f = (fakebox*)user;
    snprintf(f->key, sizeof f->key, "%s", key);
    f->opens++;
    snprintf(found, cap, "fake");
    return f;
}
static int f_read(void* conn, uint8_t* buf, int cap, int64_t timeout_ns) {
    (void)conn; (void)buf; (void)cap;
    g_now += timeout_ns;
    return 0;
}
static int f_write(void* conn, const uint8_t* buf, int n) {
    fakebox* f = (fakebox*)conn;
    if (f->n + n <= (int)sizeof f->bytes) { memcpy(f->bytes + f->n, buf, (size_t)n); f->n += n; }
    return n;
}
static int f_lines(void* conn, uint32_t code, uint32_t changed) { (void)conn; (void)code; (void)changed; return 0; }
static void f_close(void* conn) { (void)conn; }

static void check_binding(void) {
    static ydev_device dev;
    static ydev_roles roles;
    ydev_desc base, d;
    yin_source s;
    build_golden(&g_p);
    memset(&base, 0, sizeof base);
    base.transport.open = f_open;
    base.transport.read = f_read;
    base.transport.write = f_write;
    base.transport.close = f_close;
    base.transport.lines = f_lines;
    base.transport.user = &g_fb;
    base.manual = true;
    base.now = now_fn;
    base.probe_ns = -1;
    base.no_identify = true;
    base.roles = &roles;
    base.pulse_ns = 5000000;
    /* the desc of each role */
    d = base;
    CHECK_I(yrig_desc(&g_p, "trig", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(d.role, "trig");
    CHECK_I(d.family, YBOX_TRIGGERBOX);
    CHECK_S(d.key, "serial:0403:6001:TB0123:");
    CHECK_I(d.pulse_ns, 2000000000);
    CHECK(d.transport.open == f_open && d.roles == &roles);
    d = base;
    CHECK_I(yrig_desc(&g_p, "mm", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.latched && d.family == YBOX_MMBTS && d.pulse_ns == 5000000);
    d = base;
    CHECK_I(yrig_desc(&g_p, "resp", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.baud == 115200 && d.family == YBOX_XID && !d.latched);
    CHECK_I(yrig_desc(&g_p, "eye", &d, g_err, sizeof g_err), YRIG_ERR_MISSING);
    CHECK_HAS(g_err, "has no role \"eye\"");
    CHECK(yrig_add(&g_p, "unbound") != NULL);
    CHECK_I(yrig_desc(&g_p, "unbound", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.unbound: no device is bound");
    CHECK_I(yrig_desc(NULL, "trig", &d, g_err, sizeof g_err), YRIG_ERR_ARG);
    /* start the output from the profile: the key reaches the transport,
     * the role its index, and the box gets its bytes */
    ROLE(&g_p, "trig")->pulse_ns = 2000000;
    memset(&g_fb, 0, sizeof g_fb);
    CHECK(yrig_open_device(&dev, &g_p, "trig", &base));
    CHECK_I(ydev_wait_running(&dev, YRT_MS(5)), YDEV_RUNNING);
    CHECK_S(g_fb.key, "serial:0403:6001:TB0123:");
    CHECK_I(ydev_role_index(&roles, "trig"), 1);
    CHECK(ydev_role_device(&roles, 1) == &dev);
    CHECK_I(dev.d.pulse_ns, 2000000);
    CHECK_I(ydev_out_set(&dev, 5), YDEV_OK);
    CHECK_I(ydev_out_mark(&dev, 7, "m"), YDEV_OK);      /* desc.pulse_ns from the profile: 2 ms */
    {
        int64_t t0 = g_now;
        while (g_now < t0 + 3000000) (void)ydev_poll(&dev, YRT_MS(1));
    }
    CHECK(g_fb.n == 4 && g_fb.bytes[0] == 0 && g_fb.bytes[1] == 5 && g_fb.bytes[2] == 7 && g_fb.bytes[3] == 0);
    s = yrig_source(&g_p, &dev);
    CHECK_I(s.tier, YIN_TIER_UNKNOWN);                  /* an output: no input bounds */
    {
        /* bounds on an output family, checked: still no tier (tier 1 is a
         * device clock's, and a trigger box has none) */
        yrig_role* tr = ROLE(&g_p, "trig");
        tr->bounds.set = true;
        tr->bounds.check = YRIG_CHECK_OK;
        CHECK_I(yrig_source(&g_p, &dev).tier, YIN_TIER_UNKNOWN);
        tr->bounds.set = false;
        tr->bounds.check = YRIG_CHECK_NONE;
    }
    ydev_close(&dev);
    /* an input role whose bounds were checked: tier 1 with its bounds */
    CHECK(yrig_open_device(&dev, &g_p, "resp", &base));
    s = yrig_source(&g_p, &dev);
    CHECK_I(s.tier, YIN_TIER_UNKNOWN);                  /* NOT_RUN: no folder */
    ROLE(&g_p, "resp")->bounds.check = YRIG_CHECK_OK;
    s = yrig_source(&g_p, &dev);
    CHECK_I(s.tier, YIN_TIER_1);
    CHECK_I(s.lo_ns, -300000);
    CHECK_I(s.hi_ns, 1100000);
    CHECK_I(s.device, (int)dev.d.device);
    CHECK_HAS(s.note, "checked by SHA-256");
    ROLE(&g_p, "resp")->bounds.check = YRIG_CHECK_CHANGED;
    s = yrig_source(&g_p, &dev);
    CHECK(s.tier == YIN_TIER_UNKNOWN && s.lo_ns == 0 && s.hi_ns == 0);
    ROLE(&g_p, "resp")->bounds.check = YRIG_CHECK_OK;
    CHECK_I(yrig_source(&g_q, &dev).tier, YIN_TIER_UNKNOWN);   /* another profile without the role */
    ydev_close(&dev);
    /* a start that the device layer refuses names the role */
    d = base;
    d.device = 0;
    d.roles = NULL;
    CHECK(!yrig_open_device(&dev, &g_p, "trig", &d));
    CHECK_HAS(ydev_error(&dev), "roles.trig: ysp_device: desc.device");
    ydev_close(&dev);                                   /* after a failed open */
    /* refused by the profile before the open: the message is in the
     * device's place too (v0.3.0) */
    CHECK(!yrig_open_device(&dev, &g_p, "eye", &base));
    CHECK_HAS(ydev_error(&dev), "has no role \"eye\"");
    CHECK(!yrig_open_device(&dev, &g_p, "unbound", &base));
    CHECK_HAS(ydev_error(&dev), "roles.unbound: no device is bound");
    ydev_close(&dev);
    ydev_close(&dev);                                   /* twice */
    CHECK(!yrig_open_device(NULL, &g_p, "trig", &base));
    {
        /* the device keeps its own copy of the role and the key: the
         * profile may go (v0.3.0, ysp/device.h copies them) */
        static yrig_profile tmp;
        tmp = g_p;
        CHECK(yrig_open_device(&dev, &tmp, "trig", &base));
        memset(&tmp, 0, sizeof tmp);
        CHECK_S(dev.d.key, "serial:0403:6001:TB0123:");
        CHECK_S(dev.d.role, "trig");
        ydev_close(&dev);
    }
    /* a binder rebinds a role and saves it */
    CHECK_I(yrig_bind(&g_p, "trig", YBOX_LINES, "serial:0403:6001:AD1:"), YRIG_OK);
    d = base;
    CHECK_I(yrig_desc(&g_p, "trig", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.family == YBOX_LINES && strcmp(d.key, "serial:0403:6001:AD1:") == 0);
    printf("  binding through a fake transport: ok\n");
}

/* ---------------------------------------------- random damage, round trips */

/* 20000 random edits of base: each parse is refused with a message and
 * leaves the profile empty, or gives canonical bytes that parse to the same
 * bytes again. Returns the count still valid. */
static int damage(const char* base, size_t gn) {
    static char t[8192], t1[8192], t2[8192];
    int k, ok = 0, bad = 0;
    for (k = 0; k < 20000; k++) {
        size_t n = gn, j;
        int edits = 1 + rnd(3), m;
        memcpy(t, base, gn);
        for (m = 0; m < edits; m++) {
            j = (size_t)rnd((int)n);
            switch (rnd(3)) {
            case 0: {
                static const char tok[] = "{}[]\",:0123456789.e-abtfn \n";
                t[j] = tok[rnd((int)sizeof tok - 1)];
            } break;
            case 1: if (n > 1) { memmove(t + j, t + j + 1, n - j - 1); n--; } break;
            default: if (n < sizeof t - 1) { memmove(t + j + 1, t + j, n - j); t[j] = (char)(32 + rnd(95)); n++; } break;
            }
        }
        g_err[0] = 0;
        if (yrig_parse(&g_q, t, n, NULL, g_err, sizeof g_err) == YRIG_OK) {
            size_t n1 = yrig_write(&g_q, t1, sizeof t1), n2;
            if (!n1 || yrig_parse(&g_q, t1, n1, NULL, g_err, sizeof g_err) != YRIG_OK) { bad++; continue; }
            n2 = yrig_write(&g_q, t2, sizeof t2);
            if (n1 != n2 || memcmp(t1, t2, n1) != 0) bad++;
            ok++;
        } else if (!g_err[0] || g_q.n_roles != 0 || g_q.n_signals != 0 || g_q.audio.set || g_q.monitor.set) {
            bad++;
        }
    }
    CHECK_I(bad, 0);
    return ok;
}

static void check_damage(void) {
    int ok = damage(GOLDEN, sizeof GOLDEN - 1);
    printf("  damage: 20000 edits of the golden profile, %d still valid, each canonical and stable\n", ok);
}

/* ------------------------------------------------- lsl roles (v0.2.0) */

static void check_lsl(void) {
    static const char T[] =
        "{\n"
        "  \"format\": \"ysp-rig 1\",\n"
        "  \"rig\": \"r\",\n"
        "  \"roles\": {\n"
        "    \"lat\": {\n"
        "      \"family\": \"lsl\",\n"
        "      \"key\": \"lsl:Latencies:::\"\n"
        "    },\n"
        "    \"ref\": {\n"
        "      \"bounds\": {\n"
        "        \"date\": \"2026-10-09T09:00:00Z\",\n"
        "        \"hi_s\": 0.0002,\n"
        "        \"lo_s\": -0.0001,\n"
        "        \"n\": 300,\n"
        "        \"sha256\": \"" B64 "\"\n"
        "      },\n"
        "      \"family\": \"lsl\",\n"
        "      \"key\": \"lsl:Data::LabStreamer:\",\n"
        "      \"options\": {\n"
        "        \"buttons\": {\n"
        "          \"1\": \"photodiode\"\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "  },\n"
        "  \"written\": \"2026-10-09T14:03:00Z\"\n"
        "}\n";
    static char t[4096];
    ydev_desc d;
    yin_source s;
    size_t n;
    /* read, written back to the same bytes */
    CHECK_I(yrig_parse(&g_q, T, strlen(T), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.n_roles, 2);
    CHECK_I(ROLE(&g_q, "ref")->family_id, YRIG_FAMILY_LSL);
    CHECK_S(ROLE(&g_q, "ref")->family, "lsl");
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n == strlen(T) && memcmp(g_buf, T, n) == 0);
    /* the binding: refused for ysp/device.h, with the header to use */
    memset(&d, 0, sizeof d);
    CHECK_I(yrig_desc(&g_q, "ref", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.ref is an LSL stream: start it with ysp/net.h");
    CHECK(d.key == NULL);
    /* the tier by role name: 1 only when the bounds checked */
    memset(&s, 0, sizeof s);
    s.kind = YIN_KIND_SYNC;
    s.tier = YIN_TIER_2;
    s.note = "the inlet's";
    CHECK_I(yrig_source_role(&g_q, "ref", s).tier, YIN_TIER_UNKNOWN);   /* NOT_RUN */
    ROLE(&g_q, "ref")->bounds.check = YRIG_CHECK_OK;
    s = yrig_source_role(&g_q, "ref", s);
    CHECK(s.tier == YIN_TIER_1 && s.lo_ns == -100000 && s.hi_ns == 200000 && s.kind == YIN_KIND_SYNC);
    CHECK_I(yrig_source_role(&g_q, "lat", s).tier, YIN_TIER_UNKNOWN);   /* no bounds */
    CHECK_I(yrig_source_role(&g_q, "nobody", s).tier, YIN_TIER_UNKNOWN);
    CHECK_I(yrig_source_role(NULL, "ref", s).tier, YIN_TIER_UNKNOWN);
    /* refusals */
#define LSL_REFUSE(find, repl, says) do { \
        const char* at_ = strstr(T, find); \
        size_t pre_ = at_ ? (size_t)(at_ - T) : 0; \
        g_checks++; \
        if (!at_) { fprintf(stderr, "rigfile_test: FAIL at line %d: not in T\n", __LINE__); g_failures++; break; } \
        memcpy(t, T, pre_); strcpy(t + pre_, repl); strcat(t, at_ + strlen(find)); \
        g_err[0] = '\0'; \
        if (yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err) != YRIG_ERR_FORMAT || !strstr(g_err, says)) { \
            fprintf(stderr, "rigfile_test: FAIL at line %d: '%s' (want '%s')\n", __LINE__, g_err, says); g_failures++; } \
    } while (0)
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"serial:0403:6001::\"", "roles.lat.key: an lsl key is lsl:");
    /* v0.10.0: ysp/net.h 0.4.0's rule, on decoded fields: a field with both
     * quotes or a control byte; one quote is fine */
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:it's \\\"x\\\"\"",
               "roles.lat.key: an lsl key is lsl:<name>:<type>:<source_id>:<hostname>; no field, %XX decoded, with a control "
               "byte or both ' and \"");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:%27%22\"", "roles.lat.key: an lsl key is lsl:");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl::::%27x%22\"", "roles.lat.key: an lsl key is lsl:");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:a%0Ab\"", "roles.lat.key: an lsl key is lsl:");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:a%00\"", "roles.lat.key: an lsl key is lsl:");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:a\\u0009b\"", "roles.lat.key: has a control character");   /* the reader's own */
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:%7f\"", "roles.lat.key: an lsl key is lsl:");
    {
        static const char* const take[5] = { "lsl:o'brien", "lsl:o%27brien", "lsl:say \\\"hi\\\"", "lsl:a%3Ab:::h%3A1",
                                             "lsl:x%27:%22:'" };
        int i_;
        for (i_ = 0; i_ < 5; i_++) {
            const char* at_ = strstr(T, "\"key\": \"lsl:Latencies:::\"");
            size_t pre_ = (size_t)(at_ - T);
            memcpy(t, T, pre_);
            sprintf(t + pre_, "\"key\": \"%s\"", take[i_]);
            strcat(t, at_ + strlen("\"key\": \"lsl:Latencies:::\""));
            CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
        }
        CHECK_S(ROLE(&g_q, "lat")->key, "lsl:x%27:%22:'");
    }
    LSL_REFUSE("\"family\": \"lsl\",\n      \"key\": \"lsl:Latencies", "\"family\": \"line\",\n      \"key\": \"lsl:Latencies",
               "roles.lat.key: an lsl key needs the family lsl");
    LSL_REFUSE("\"key\": \"lsl:Latencies:::\"", "\"key\": \"lsl:Latencies:::\", \"pulse_s\": 0.002", "roles.lat.pulse_s: an lsl role has no pulse");
    LSL_REFUSE("\"buttons\": {", "\"baud\": 9600, \"buttons\": {", "roles.ref.options: an lsl role has no serial options");
    LSL_REFUSE("\"buttons\": {", "\"latched\": false, \"buttons\": {", "roles.ref.options: an lsl role has no serial options");
    LSL_REFUSE("\"family\": \"lsl\",\n      \"key\": \"lsl:Lat", "\"family\": \"lsll\",\n      \"key\": \"lsl:Lat",
               "\"lsll\" is not a ysp/box.h family, lsl, eyelink, pupil_neon, pupil_core, mouse, webcam or dpx");
#undef LSL_REFUSE
    /* bind: family and key must agree; a new lsl binding drops serial options */
    yrig_init(&g_q, "r");
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:Data::"), YRIG_OK);
    CHECK_S(ROLE(&g_q, "ref")->family, "lsl");
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "serial:0403:6001::"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YBOX_LINE, "lsl:Data::"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:it's \"x\""), YRIG_ERR_ARG);   /* v0.10.0 */
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:%27%22"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:a%0Ab"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:a%00"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:a\tb"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "ref", YBOX_LINE, "serial:0403:6001:it's:"), YRIG_OK);   /* v0.10.1: as the load */
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:it's:%22"), YRIG_OK);
    CHECK_S(ROLE(&g_q, "ref")->key, "lsl:it's:%22");
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:it's"), YRIG_OK);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    CHECK_S(ROLE(&g_p, "ref")->key, "lsl:it's");
    CHECK_I(yrig_bind(&g_q, "ref", YRIG_FAMILY_LSL, "lsl:Data::"), YRIG_OK);
    CHECK_I(yrig_bind(&g_q, "ref", 63, "lsl:Data::"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YBOX_XID, "serial:0403:6001:FT1:"), YRIG_OK);
    ROLE(&g_q, "x")->baud = 115200;
    ROLE(&g_q, "x")->pulse_ns = 2000000;
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_LSL, "lsl:Markers"), YRIG_OK);
    CHECK(ROLE(&g_q, "x")->baud == 0 && ROLE(&g_q, "x")->pulse_ns == -1);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
}

/* ------------------------------------- bounds and display onset (v0.4.0) */

/* An input bounds file as examples/rigfile/bounds.c writes it. */
static const char BNDFILE[] =
    "# ysp input bounds: the input's event time minus the reference board's edge (docs/devices_spec.md 12)\n"
    "format ysp-in-bounds 1\n"
    "date 2026-10-13T10:00:00Z\n"
    "in_family xid\n"
    "n 398\n"
    "missed 2\n"
    "lo_s -0.000312000\n"
    "median_s 0.000101000\n"
    "hi_s 0.001104000\n"
    "samples_s -0.000312000 0.001104000\n";

/* A display onset file as examples/rigfile/onset.c writes it. */
static const char ONSFILE[] =
    "# ysp display onset: photodiode edge minus flip onset (docs/devices_spec.md 12)\n"
    "format ysp-display-onset 1\n"
    "date 2026-10-13T10:05:00Z\n"
    "n 1180\n"
    "min_s 0.011900000\n"
    "p5_s 0.012010000\n"
    "median_s 0.012300000\n"
    "p95_s 0.012610000\n"
    "max_s 0.013000000\n"
    "onset_offset_s 0.012300000\n";

/* text with one edit, parsed without a folder: the result and a substring */
static void refuse_in(int line, const char* text, const char* find, const char* repl, int code, const char* says) {
    static char t[1 << 16];
    const char* at = strstr(text, find);
    size_t fl = strlen(find), rl = strlen(repl), pre;
    int rc;
    g_checks++;
    if (!at) { fprintf(stderr, "rigfile_test: FAIL at line %d: '%s' is not in the text\n", line, find); g_failures++; return; }
    pre = (size_t)(at - text);
    memcpy(t, text, pre);
    memcpy(t + pre, repl, rl);
    strcpy(t + pre + rl, at + fl);
    g_err[0] = '\0';
    rc = yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err);
    if (rc != code || !strstr(g_err, says)) {
        fprintf(stderr, "rigfile_test: FAIL at line %d: %d '%s' (want %d '%s')\n", line, rc, g_err, code, says);
        g_failures++;
    }
}

static void check_v04(void) {
    char dir[900], path[1000], bsha[65], osha[65], lsha[65], op[1100];
    yrig_loopback lb, ob;
    yrig_role* r;
    yin_source s, base;
    /* the readers of the three formats */
    CHECK_I(yrig_read_loopback(BNDFILE, strlen(BNDFILE), &lb, g_err, sizeof g_err), YRIG_FILE_IN_BOUNDS);
    CHECK(lb.set && lb.n == 398 && lb.lo_ns == -312000 && lb.hi_ns == 1104000 && lb.check == YRIG_CHECK_OK);
    CHECK_S(lb.date, "2026-10-13T10:00:00Z");
    sha_hex(BNDFILE, strlen(BNDFILE), bsha);
    CHECK_S(lb.sha256, bsha);
    CHECK_I(yrig_read_loopback(ONSFILE, strlen(ONSFILE), &ob, g_err, sizeof g_err), YRIG_FILE_DISPLAY_ONSET);
    CHECK(ob.n == 1180 && ob.p5_ns == 12010000 && ob.median_ns == 12300000 && ob.p95_ns == 12610000 && ob.max_ns == 13000000);
    CHECK_I(ob.offset_ns, 12300000);
    CHECK_I(yrig_read_loopback(LATFILE, strlen(LATFILE), &lb, g_err, sizeof g_err), YRIG_FILE_OUT_LATENCY);
    CHECK_I(yrig_read_latency(BNDFILE, strlen(BNDFILE), &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "not an output latency file (format ysp-in-bounds 1)");
    CHECK_I(yrig_read_loopback("format other 1\n", 15, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "not a loopback file (format other 1)");
    CHECK_I(yrig_read_loopback("n 5\n", 4, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "not a loopback file (no format line)");
    CHECK_I(yrig_read_loopback("format ysp-in-bounds 1\nn 3\nlo_s 0\ndate 2026-10-13T10:00:00Z\n", 59, &lb, g_err, sizeof g_err),
            YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "an input bounds file without its summary");
    {
        /* the onset file without its onset_offset_s line */
        char t[1024];
        const char* f = strstr(ONSFILE, "onset_offset_s");
        memcpy(t, ONSFILE, (size_t)(f - ONSFILE));
        t[f - ONSFILE] = '\0';
        CHECK_I(yrig_read_loopback(t, strlen(t), &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "a display onset file without its summary");
    }
    CHECK_I(yrig_read_loopback("format ysp-in-bounds 1\nformat ysp-out-latency 1\n", 47, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "two format lines");
    CHECK_I(yrig_read_loopback("format ysp-in-bounds 1\nlo_s 1 ms\n", 34, &lb, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "bad lo_s");
    CHECK_I(yrig_read_loopback(NULL, 0, &lb, g_err, sizeof g_err), YRIG_ERR_ARG);

    /* a profile that names both files: stored, checked OK, canonical */
    snprintf(dir, sizeof dir, "%s" YRIG__SEP "rig_test_work" YRIG__SEP "rig4", g_cwd);
    CHECK_I(yrig_store_loopback(dir, BNDFILE, strlen(BNDFILE), bsha, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_store_loopback(dir, ONSFILE, strlen(ONSFILE), osha, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_store_loopback(dir, LATFILE, strlen(LATFILE), lsha, g_err, sizeof g_err), YRIG_OK);
    yrig_init(&g_p, "v04");
    CHECK_I(yrig_bind(&g_p, "resp", YBOX_XID, "serial:0403:6001:FT4ABC12:"), YRIG_OK);
    r = ROLE(&g_p, "resp");
    CHECK_I(yrig_read_loopback(BNDFILE, strlen(BNDFILE), &r->bounds, g_err, sizeof g_err), YRIG_FILE_IN_BOUNDS);
    g_p.display.set = true;
    g_p.display.onset_offset_ns = ob.offset_ns;
    g_p.display.latency = ob;
    snprintf(path, sizeof path, "%s" YRIG__SEP "profile.json", dir);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.n_notes, 0);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_OK);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_OK);
    CHECK(g_q.display.latency.set && g_q.display.latency.median_ns == 12300000 && g_q.display.latency.n == 1180);
    CHECK_S(g_q.display.latency.sha256, osha);
    {
        size_t n = yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK(n > 0 && n < sizeof g_buf);
        CHECK_HAS(g_buf, "  \"display\": {\n    \"latency\": {\n      \"date\": \"2026-10-13T10:05:00Z\",\n      \"max_s\": 0.013,\n"
                         "      \"median_s\": 0.0123,\n      \"n\": 1180,\n      \"p5_s\": 0.01201,\n      \"p95_s\": 0.01261,\n");
        CHECK_HAS(g_buf, "\n    },\n    \"onset_offset_s\": 0.0123\n  },\n");
    }
    /* tier 1 from the checked bounds file, through the role's name */
    memset(&base, 0, sizeof base);
    s = yrig_source_role(&g_q, "resp", base);
    CHECK(s.tier == YIN_TIER_1 && s.lo_ns == -312000 && s.hi_ns == 1104000);

    /* a bounds summary edited by hand: DIFFERS, tier UNKNOWN */
    ROLE(&g_p, "resp")->bounds.hi_ns = 1000000;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.n_notes, 1);
    CHECK_HAS(g_q.notes[0], "roles.resp.bounds: loopback/");
    CHECK_HAS(g_q.notes[0], "does not match the profile's summary: the role's tier is UNKNOWN");
    CHECK_I(yrig_source_role(&g_q, "resp", base).tier, YIN_TIER_UNKNOWN);
    ROLE(&g_p, "resp")->bounds.hi_ns = 1104000;
    ROLE(&g_p, "resp")->bounds.lo_ns = -300000;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_DIFFERS);
    ROLE(&g_p, "resp")->bounds.lo_ns = -312000;
    /* the display's offset edited by hand, its file genuine: DIFFERS */
    g_p.display.onset_offset_ns = 12000000;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_OK);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.n_notes, 1);
    CHECK_HAS(g_q.notes[0], "display.latency: loopback/");
    CHECK_HAS(g_q.notes[0], "does not match the profile's summary: the onset offset is not checked");
    g_p.display.onset_offset_ns = 12300000;
    /* the display's summary edited: DIFFERS */
    g_p.display.latency.p95_ns = 12620000;
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_DIFFERS);
    g_p.display.latency.p95_ns = 12610000;
    g_p.display.latency.date[3] = '7';
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_DIFFERS);
    g_p.display.latency.date[3] = '6';
    /* a genuine file of the wrong kind: the onset file named as the bounds,
     * the bounds file as the display's, an output latency file as either */
    r = ROLE(&g_p, "resp");
    strcpy(r->bounds.sha256, osha);
    strcpy(g_p.display.latency.sha256, bsha);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.n_notes, 2);
    strcpy(r->bounds.sha256, lsha);
    strcpy(g_p.display.latency.sha256, lsha);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_DIFFERS);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_DIFFERS);
    strcpy(r->bounds.sha256, bsha);
    strcpy(g_p.display.latency.sha256, osha);
    {
        /* the display's file named as an output's latency, every field the
         * same: only its kind tells it apart */
        yrig_role* t;
        CHECK_I(yrig_bind(&g_p, "trig", YBOX_TRIGGERBOX, "serial:0403:6001:TB0123:"), YRIG_OK);
        t = ROLE(&g_p, "trig");
        t->latency = g_p.display.latency;
        CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(ROLE(&g_q, "trig")->latency.check, YRIG_CHECK_DIFFERS);
        CHECK_I(g_q.display.latency.check, YRIG_CHECK_OK);
        CHECK(yrig_remove(&g_p, "trig"));
    }
    /* the display's file removed: MISSING, with a note; without a folder: NOT_RUN */
    snprintf(op, sizeof op, "%s" YRIG__SEP "loopback" YRIG__SEP "%s.txt", dir, osha);
    CHECK(remove(op) == 0);
    CHECK_I(yrig_save_file(&g_p, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_load_file(&g_q, path, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.display.latency.check, YRIG_CHECK_MISSING);
    CHECK_I(ROLE(&g_q, "resp")->bounds.check, YRIG_CHECK_OK);
    CHECK_I(g_q.n_notes, 1);
    CHECK_HAS(g_q.notes[0], "is missing: the onset offset is not checked");
    {
        size_t n = yrig_write(&g_p, g_buf, sizeof g_buf);
        CHECK_I(yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(g_q.display.latency.check, YRIG_CHECK_NOT_RUN);
        CHECK_I(g_q.n_notes, 0);
        /* the refusals of display.latency, by field */
        refuse_in(__LINE__, g_buf, "\"max_s\": 0.013,\n", "", YRIG_ERR_FORMAT, "display.latency.max_s: is missing");
        refuse_in(__LINE__, g_buf, "\"max_s\": 0.013,\n", "\"max_s\": 0.013,\n      \"lo_s\": 0,\n", YRIG_ERR_FORMAT,
                  "display.latency: unknown key \"lo_s\"");
        refuse_in(__LINE__, g_buf, "\"median_s\": 0.0123", "\"median_s\": 0.0127", YRIG_ERR_FORMAT,
                  "display.latency: p5_s <= median_s <= p95_s <= max_s");
        refuse_in(__LINE__, g_buf, "\"n\": 1180", "\"n\": 0", YRIG_ERR_FORMAT, "display.latency.n: 0 is out of range");
        refuse_in(__LINE__, g_buf, "\"display\": {\n", "\"display\": {\n    \"latencies\": 1,\n", YRIG_ERR_FORMAT,
                  "display: unknown key \"latencies\"");
    }
    printf("  bounds and display onset files (v0.4.0): ok\n");
}

/* ------------------------------------------- the viewing geometry (v0.5.0) */

static const char VIEW_BLOCK[] =
    "  \"view\": {\n"
    "    \"distance_mm\": 570,\n"
    "    \"width_mm\": 518.4,\n"
    "    \"width_px\": 1920\n"
    "  },\n"
    "  \"written\": \"2026-10-09T14:03:00Z\"\n"
    "}\n";

static void check_view(void) {
    size_t n;
    char h0[65], h1[65], h2[65], want[65];
    const char* at;
    double ppd;
    /* GOLDEN has no view: its bytes and hash are v0.4.0's */
    build_golden(&g_p);
    CHECK(!g_p.view.set);
    CHECK_I(yrig_hash(&g_p, h0), YRIG_OK);
    sha_hex(GOLDEN, sizeof GOLDEN - 1, want);
    CHECK_S(h0, want);
    CHECK(yrig_ppd(&g_p) == 0.0);
    CHECK(yrig_ppd(NULL) == 0.0);
    /* with a view: the block before written, numbers in their shortest form */
    g_p.view.set = true;
    g_p.view.distance_mm = 570.0;
    g_p.view.width_mm = 518.4;
    g_p.view.width_px = 1920;
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    at = strstr(g_buf, "  \"view\"");
    CHECK(at != NULL && strcmp(at, VIEW_BLOCK) == 0);
    CHECK(n == sizeof GOLDEN - 1 + strlen("  \"view\": {\n    \"distance_mm\": 570,\n    \"width_mm\": 518.4,\n    \"width_px\": 1920\n  },\n"));
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    CHECK(strcmp(h1, h0) != 0);
    /* parse back: the same values, bytes and hash */
    CHECK_I(yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(g_q.view.set && g_q.view.distance_mm == 570.0 && g_q.view.width_mm == 518.4 && g_q.view.width_px == 1920);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    /* pixels per degree: 0.27 mm a pixel at 570 mm, the 2AFC example's old
     * constants, and ysp/gfx.h's expression */
    ppd = yrig_ppd(&g_q);
    CHECK(fabs(ppd - 570.0 * tan(3.14159265358979323846 / 180.0) / 0.27) < 1e-12);
    CHECK(fabs(ppd - 36.84958) < 1e-5);
    CHECK(ppd == (double)1920 / 518.4 * 570.0 * tan(3.14159265358979323846 / 180.0));
    /* a hand edit in another spelling: the same canonical bytes */
    {
        static char t[1 << 16];
        static const char hand[] = "  \"view\": {\"width_px\": 1920, \"width_mm\": 518.40, \"distance_mm\": 5.7e2},\n"
                                   "  \"written\": \"2026-10-09T14:03:00Z\"\n}\n";
        size_t pre = (size_t)(strstr(GOLDEN, "  \"written\"") - GOLDEN);
        memcpy(t, GOLDEN, pre);
        strcpy(t + pre, hand);
        CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
        CHECK_S(h2, h1);
    }
    /* view alone, without display or roles */
    {
        static const char t[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},"
                                "\"view\":{\"distance_mm\":600,\"width_mm\":600,\"width_px\":2400}}";
        CHECK_I(yrig_parse(&g_q, t, sizeof t - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK(!g_q.display.set && g_q.view.set && g_q.view.width_px == 2400);
        CHECK(fabs(yrig_ppd(&g_q) - 4.0 * 600.0 * tan(3.14159265358979323846 / 180.0)) < 1e-12);
    }
    /* refusals, by field */
    yrig_write(&g_p, g_buf, sizeof g_buf);
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570,\n", "", YRIG_ERR_FORMAT, "view.distance_mm: is missing");
    refuse_in(__LINE__, g_buf, "    \"width_mm\": 518.4,\n", "", YRIG_ERR_FORMAT, "view.width_mm: is missing");
    refuse_in(__LINE__, g_buf, ",\n    \"width_px\": 1920", "", YRIG_ERR_FORMAT, "view.width_px: is missing");
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570", "\"distance_mm\": 0", YRIG_ERR_FORMAT, "view.distance_mm: 0 is out of range");
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570", "\"distance_mm\": -570", YRIG_ERR_FORMAT, "view.distance_mm: -570 is out of range");
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570", "\"distance_mm\": 100000.5", YRIG_ERR_FORMAT,
              "view.distance_mm: 100000.5 is out of range");
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570", "\"distance_mm\": 100000", YRIG_OK, "");
    refuse_in(__LINE__, g_buf, "\"distance_mm\": 570", "\"distance_mm\": \"570\"", YRIG_ERR_FORMAT, "view.distance_mm: must be a number (mm)");
    refuse_in(__LINE__, g_buf, "\"width_mm\": 518.4", "\"width_mm\": 0", YRIG_ERR_FORMAT, "view.width_mm: 0 is out of range");
    refuse_in(__LINE__, g_buf, "\"width_mm\": 518.4", "\"width_mm\": 1e400", YRIG_ERR_FORMAT, "view.width_mm");
    refuse_in(__LINE__, g_buf, "\"width_mm\": 518.4", "\"width_mm\": null", YRIG_ERR_FORMAT, "view.width_mm: must be a number (mm)");
    refuse_in(__LINE__, g_buf, "\"width_px\": 1920", "\"width_px\": 0", YRIG_ERR_FORMAT, "view.width_px: 0 is out of range");
    refuse_in(__LINE__, g_buf, "\"width_px\": 1920", "\"width_px\": 100001", YRIG_ERR_FORMAT, "view.width_px: 100001 is out of range");
    refuse_in(__LINE__, g_buf, "\"width_px\": 1920", "\"width_px\": 1920.5", YRIG_ERR_FORMAT, "view.width_px: must be an integer");
    refuse_in(__LINE__, g_buf, "\"width_px\": 1920", "\"width_px\": 1920, \"height_px\": 1080", YRIG_ERR_FORMAT,
              "view: unknown key \"height_px\"");
    refuse_in(__LINE__, g_buf, "\"view\": {", "\"view\": [], \"v2\": {", YRIG_ERR_FORMAT, "unknown key \"v2\"");
    refuse_in(__LINE__, g_buf, "  \"view\": {\n    \"distance_mm\": 570,\n    \"width_mm\": 518.4,\n    \"width_px\": 1920\n  },\n",
              "  \"view\": 570,\n", YRIG_ERR_FORMAT, "view: must be an object");
    /* a view in memory that the format cannot hold is not written or hashed */
    g_q = g_p;
    g_q.view.distance_mm = -1.0;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    g_q.view.distance_mm = 570.0;
    g_q.view.width_px = 0;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    CHECK(yrig_ppd(&g_q) == 0.0);
    g_q.view.width_px = 1920;
    g_q.view.width_mm = HUGE_VAL - HUGE_VAL;   /* NaN */
    CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), 0);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    CHECK(yrig_ppd(&g_q) == 0.0);
    /* unset again: the v0.4.0 bytes */
    g_p.view.set = false;
    CHECK(yrig_ppd(&g_p) == 0.0);   /* the numbers are still there; unset is unset */
    CHECK_I(yrig_hash(&g_p, h2), YRIG_OK);
    CHECK_S(h2, h0);
    printf("  viewing geometry (v0.5.0): %.5f px/deg\n", ppd);
}

/* ------------------------------------------------ the signal adapters (v0.6.0) */

static const char SIGNALS_BLOCK[] =
    "  \"signals\": {\n"
    "    \"left\": {\n"
    "      \"adapter\": \"raw_mouse\",\n"
    "      \"device\": \"click\",\n"
    "      \"per_count\": 0.0078125,\n"
    "      \"units\": \"display_cm\"\n"
    "    },\n"
    "    \"right\": {\n"
    "      \"adapter\": \"raw_mouse\",\n"
    "      \"bounds\": {\n"
    "        \"hi\": [20, 15.5],\n"
    "        \"lo\": [-20, -15]\n"
    "      },\n"
    "      \"device\": \"click\",\n"
    "      \"late_s\": 0.004,\n"
    "      \"per_count\": [0.0078125, -0.0078125],\n"
    "      \"units\": \"display_cm\"\n"
    "    }\n"
    "  },\n"
    "  \"written\": \"2026-10-09T14:03:00Z\"\n"
    "}\n";

static void set_signals(yrig_profile* p) {
    yrig_signal* s = yrig_add_signal(p, "right");
    s->adapter = YRIG_ADAPTER_RAW_MOUSE;
    s->units = YRIG_UNITS_DISPLAY_CM;
    s->device = YRIG_DEVICE_CLICK;
    s->per_count[0] = 0.0078125;
    s->per_count[1] = -0.0078125;
    s->bounded = true;
    s->lo[0] = -20.0; s->lo[1] = -15.0;
    s->hi[0] = 20.0;  s->hi[1] = 15.5;
    s->late_ns = 4000000;
    s = yrig_add_signal(p, "left");
    s->adapter = YRIG_ADAPTER_RAW_MOUSE;
    s->units = YRIG_UNITS_DISPLAY_CM;
    s->device = YRIG_DEVICE_CLICK;
    s->per_count[0] = s->per_count[1] = 0.0078125;
}

/* The written profile with one signal (a raw mouse, device any) in the
 * place of SIGNALS_BLOCK's two, for the refusals. */
static const char SIG_ONE[] =
    "  \"signals\": {\n"
    "    \"hand\": {\n"
    "      \"adapter\": \"raw_mouse\",\n"
    "      \"bounds\": {\"lo\": [-1, -2], \"hi\": [1, 2]},\n"
    "      \"late_s\": 0.004,\n"
    "      \"per_count\": [0.25, 0.25],\n"
    "      \"units\": \"display_px\"\n"
    "    }\n"
    "  },\n"
    "  \"written\": \"2026-10-09T14:03:00Z\"\n"
    "}\n";

static void check_signals(void) {
    static char t[1 << 16], one[1 << 16];
    size_t n, pre;
    char h0[65], h1[65], h2[65], want[65];
    const char* at;
    yrig_signal* s;
    int i;
    double f;
    /* GOLDEN has no signals: its bytes and hash are v0.5.2's */
    build_golden(&g_p);
    CHECK_I(g_p.n_signals, 0);
    CHECK_I(yrig_hash(&g_p, h0), YRIG_OK);
    sha_hex(GOLDEN, sizeof GOLDEN - 1, want);
    CHECK_S(h0, want);
    CHECK(yrig_find_signal(&g_p, "left") == NULL);
    /* with two: the block before written, in name order, defaults left out */
    set_signals(&g_p);
    CHECK_I(g_p.n_signals, 2);
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    at = strstr(g_buf, "  \"signals\"");
    CHECK(at != NULL && strcmp(at, SIGNALS_BLOCK) == 0);
    CHECK(n == sizeof GOLDEN - 1 + strlen(SIGNALS_BLOCK) - strlen("  \"written\": \"2026-10-09T14:03:00Z\"\n}\n"));
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    CHECK(strcmp(h1, h0) != 0);
    /* parse back: the values, the bytes and the hash */
    CHECK_I(yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.n_signals, 2);
    s = yrig_find_signal(&g_q, "right");
    CHECK(s != NULL);
    if (s) {
        CHECK(s->adapter == YRIG_ADAPTER_RAW_MOUSE && s->units == YRIG_UNITS_DISPLAY_CM && s->device == YRIG_DEVICE_CLICK);
        CHECK(s->per_count[0] == 0.0078125 && s->per_count[1] == -0.0078125);
        CHECK(s->bounded && s->lo[0] == -20.0 && s->lo[1] == -15.0 && s->hi[0] == 20.0 && s->hi[1] == 15.5);
        CHECK_I(s->late_ns, 4000000);
    }
    s = yrig_find_signal(&g_q, "left");
    CHECK(s != NULL);
    if (s) {
        CHECK(s->per_count[0] == 0.0078125 && s->per_count[1] == 0.0078125 && !s->bounded && s->late_ns == -1);
        CHECK(s->device == YRIG_DEVICE_CLICK);
    }
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    /* a hand edit in another spelling: [x, x] is one number, 0.0040 is
     * 0.004, the keys in another order; the same canonical bytes */
    {
        static const char hand[] =
            "  \"signals\": {\"right\": {\"units\": \"display_cm\", \"late_s\": 0.0040, \"device\": \"click\", "
            "\"bounds\": {\"lo\": [-2e1, -15.0], \"hi\": [20, 1.55e1]}, \"per_count\": [7.8125e-3, -0.0078125], \"adapter\": \"raw_mouse\"},\n"
            "  \"left\": {\"per_count\": [0.0078125, 0.00781250], \"adapter\": \"raw_mouse\", \"device\": \"click\", \"units\": \"display_cm\"}},\n"
            "  \"written\": \"2026-10-09T14:03:00Z\"\n}\n";
        pre = (size_t)(strstr(GOLDEN, "  \"written\"") - GOLDEN);
        memcpy(t, GOLDEN, pre);
        strcpy(t + pre, hand);
        CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
        CHECK_S(h2, h1);
    }
    /* device "any" written out is the default, left out */
    pre = (size_t)(strstr(GOLDEN, "  \"written\"") - GOLDEN);
    memcpy(one, GOLDEN, pre);
    strcpy(one + pre, SIG_ONE);
    CHECK_I(yrig_parse(&g_q, one, strlen(one), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    s = yrig_find_signal(&g_q, "hand");
    CHECK(s && s->device == YRIG_DEVICE_ANY && s->units == YRIG_UNITS_DISPLAY_PX && s->per_count[0] == 0.25 && s->per_count[1] == 0.25);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(strstr(g_buf, "\"device\"") == NULL && strstr(g_buf, "\"per_count\": 0.25,") != NULL);
    refuse_in(__LINE__, one, "\"late_s\": 0.004,", "\"device\": \"any\", \"late_s\": 0.004,", YRIG_OK, "");
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    /* the refusals, each naming the field */
    refuse_in(__LINE__, one, "      \"adapter\": \"raw_mouse\",\n", "", YRIG_ERR_FORMAT, "signals.hand.adapter: is missing");
    refuse_in(__LINE__, one, "\"raw_mouse\"", "\"pen\"", YRIG_ERR_FORMAT, "signals.hand.adapter: must be \"raw_mouse\"");
    refuse_in(__LINE__, one, "\"raw_mouse\"", "\"raw_mous\"", YRIG_ERR_FORMAT, "signals.hand.adapter: must be");
    refuse_in(__LINE__, one, "\"raw_mouse\"", "\"raw_mouse \"", YRIG_ERR_FORMAT, "signals.hand.adapter: must be");
    refuse_in(__LINE__, one, "\"raw_mouse\"", "1", YRIG_ERR_FORMAT, "signals.hand.adapter: must be");
    refuse_in(__LINE__, one, ",\n      \"units\": \"display_px\"", "", YRIG_ERR_FORMAT, "signals.hand.units: is missing");
    refuse_in(__LINE__, one, "\"display_px\"", "\"px\"", YRIG_ERR_FORMAT, "signals.hand.units: must be display_px");
    refuse_in(__LINE__, one, "\"display_px\"", "\"\"", YRIG_ERR_FORMAT, "signals.hand.units: must be display_px");
    refuse_in(__LINE__, one, "\"display_px\"", "[\"display_px\"]", YRIG_ERR_FORMAT, "signals.hand.units: must be display_px");
    refuse_in(__LINE__, one, "      \"per_count\": [0.25, 0.25],\n", "", YRIG_ERR_FORMAT, "signals.hand.per_count: is missing");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "0", YRIG_ERR_FORMAT, "signals.hand.per_count: must not be 0");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "-0.0", YRIG_ERR_FORMAT, "signals.hand.per_count: must not be 0");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[0.25, 0]", YRIG_ERR_FORMAT, "signals.hand.per_count: must not be 0");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[0, 0.25]", YRIG_ERR_FORMAT, "signals.hand.per_count: must not be 0");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "1000000", YRIG_OK, "");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "-1000000", YRIG_OK, "");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "1e-300", YRIG_OK, "");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "1000000.0001", YRIG_ERR_FORMAT, "signals.hand.per_count: a magnitude above 1e+06");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[1, -1000001]", YRIG_ERR_FORMAT, "signals.hand.per_count: a magnitude above");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "1e400", YRIG_ERR_FORMAT, "signals.hand.per_count");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[0.25]", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[0.25, 0.25, 1]", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[]", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "\"0.25\"", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[0.25, \"0.25\"]", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "[\"0.25\", 0.25]", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "[0.25, 0.25]", "{\"x\": 0.25}", YRIG_ERR_FORMAT, "signals.hand.per_count: must be a number or [x, y]");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": [1, -2]", YRIG_ERR_FORMAT, "signals.hand.bounds: lo below hi does not hold in x");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": [-1, 2]", YRIG_ERR_FORMAT, "signals.hand.bounds: lo below hi does not hold in y");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": [-1, 3]", YRIG_ERR_FORMAT, "signals.hand.bounds: lo below hi does not hold in y");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": [-1e9, -2]", YRIG_OK, "");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": [-1000000000.5, -2]", YRIG_ERR_FORMAT, "signals.hand.bounds.lo: a magnitude above 1e+09");
    refuse_in(__LINE__, one, "\"hi\": [1, 2]", "\"hi\": [1, 2e9]", YRIG_ERR_FORMAT, "signals.hand.bounds.hi: a magnitude above");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2]", "\"lo\": -1", YRIG_ERR_FORMAT, "signals.hand.bounds.lo: must be [x, y]");
    refuse_in(__LINE__, one, "\"hi\": [1, 2]", "\"hi\": [1]", YRIG_ERR_FORMAT, "signals.hand.bounds.hi: must be [x, y]");
    refuse_in(__LINE__, one, "\"lo\": [-1, -2], ", "", YRIG_ERR_FORMAT, "signals.hand.bounds.lo: is missing");
    refuse_in(__LINE__, one, ", \"hi\": [1, 2]", "", YRIG_ERR_FORMAT, "signals.hand.bounds.hi: is missing");
    refuse_in(__LINE__, one, "\"hi\": [1, 2]}", "\"hi\": [1, 2], \"mid\": [0, 0]}", YRIG_ERR_FORMAT, "signals.hand.bounds: unknown key \"mid\"");
    refuse_in(__LINE__, one, "{\"lo\": [-1, -2], \"hi\": [1, 2]}", "[[-1, -2], [1, 2]]", YRIG_ERR_FORMAT, "signals.hand.bounds: must be an object");
    refuse_in(__LINE__, one, "\"late_s\": 0.004,", "\"device\": \"first\",", YRIG_ERR_FORMAT, "signals.hand.device: must be \"any\" or \"click\"");
    refuse_in(__LINE__, one, "\"late_s\": 0.004,", "\"device\": \"\",", YRIG_ERR_FORMAT, "signals.hand.device: must be");
    refuse_in(__LINE__, one, "\"late_s\": 0.004,", "\"device\": 0,", YRIG_ERR_FORMAT, "signals.hand.device: must be");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_s\": 0", YRIG_OK, "");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_s\": 1", YRIG_OK, "");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_s\": -0.000000001", YRIG_ERR_FORMAT, "signals.hand.late_s: -0.000000001 is out of range");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_s\": 1.000000001", YRIG_ERR_FORMAT, "signals.hand.late_s: 1.000000001 is out of range");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_s\": \"0.004\"", YRIG_ERR_FORMAT, "signals.hand.late_s: must be a number (seconds)");
    refuse_in(__LINE__, one, "\"late_s\": 0.004", "\"late_ms\": 4", YRIG_ERR_FORMAT, "signals.hand: unknown key \"late_ms\"");
    refuse_in(__LINE__, one, "\"hand\": {", "\"bad name\": {", YRIG_ERR_FORMAT, "signals: \"bad name\" is not a role name");
    refuse_in(__LINE__, one, "\"hand\": {", "\"\": {", YRIG_ERR_FORMAT, "signals: \"\" is not a role name");
    refuse_in(__LINE__, one, "\"hand\": {", "\"h234567890123456789012345678901\": {", YRIG_OK, "");
    refuse_in(__LINE__, one, "\"hand\": {", "\"h2345678901234567890123456789012\": {", YRIG_ERR_FORMAT, "is not a role name");
    refuse_in(__LINE__, one, "\"hand\": {", "\"hand\": [], \"x\": {", YRIG_ERR_FORMAT, "signals.hand: must be an object");
    refuse_in(__LINE__, one, "  \"signals\": {\n", "  \"signals\": [], \"s2\": {\n", YRIG_ERR_FORMAT, "unknown key \"s2\"");
    {
        static const char t2[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},\"signals\":7}";
        refuse_in(__LINE__, t2, "7", "[]", YRIG_ERR_FORMAT, "signals: must be an object");
        refuse_in(__LINE__, t2, "7", "{}", YRIG_OK, "");
        CHECK_I(g_q.n_signals, 0);
        /* "signals": {} writes as no signals, the v0.5.2 bytes */
        n = yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK(strstr(g_buf, "signals") == NULL);
    }
    /* "any" must be the only raw_mouse signal */
    {
        static const char two[] =
            "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},\"signals\":{"
            "\"a\":{\"adapter\":\"raw_mouse\",\"units\":\"device\",\"per_count\":1,\"device\":\"click\"},"
            "\"b\":{\"adapter\":\"raw_mouse\",\"units\":\"device\",\"per_count\":1,\"device\":\"click\"}}}";
        refuse_in(__LINE__, two, "\"a\"", "\"a\"", YRIG_OK, "");   /* no edit: two clicks are fine */
        refuse_in(__LINE__, two, ",\"device\":\"click\"}}}", "}}}", YRIG_ERR_FORMAT,
                  "signals.b: device \"any\" takes every mouse, so it must be the only raw_mouse signal");
        refuse_in(__LINE__, two, ",\"device\":\"click\"},", "},", YRIG_ERR_FORMAT, "signals.a: device \"any\"");
        refuse_in(__LINE__, two, ",\"device\":\"click\"},", ",\"device\":\"any\"},", YRIG_ERR_FORMAT, "signals.a: device \"any\"");
        refuse_in(__LINE__, two, "\"device\":\"click\"}}}", "\"device\":\"any\"}}}", YRIG_ERR_FORMAT, "signals.b: device \"any\"");
    }
    /* at most 16 */
    {
        char* w = t;
        w += sprintf(w, "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},\"signals\":{");
        for (i = 0; i < 17; i++)
            w += sprintf(w, "%s\"s%02d\":{\"adapter\":\"raw_mouse\",\"units\":\"device\",\"per_count\":1,\"device\":\"click\"}", i ? "," : "", i);
        strcpy(w, "}}");
        refuse_in(__LINE__, t, "\"s16\":{\"adapter\":\"raw_mouse\",\"units\":\"device\",\"per_count\":1,\"device\":\"click\"}", "\"s16\":{}",
                  YRIG_ERR_FORMAT, "signals: more than 16 signals");
        refuse_in(__LINE__, t, ",\"s16\":{\"adapter\":\"raw_mouse\",\"units\":\"device\",\"per_count\":1,\"device\":\"click\"}", "", YRIG_OK, "");
        CHECK_I(g_q.n_signals, 16);
        CHECK(yrig_find_signal(&g_q, "s15") == &g_q.signal[15]);
        CHECK(yrig_add_signal(&g_q, "s15") == &g_q.signal[15]);   /* found, not added */
        CHECK(yrig_add_signal(&g_q, "s16") == NULL);              /* full */
        CHECK(yrig_remove_signal(&g_q, "s00"));
        CHECK(!yrig_remove_signal(&g_q, "s00"));
        CHECK_I(g_q.n_signals, 15);
        CHECK_S(g_q.signal[0].name, "s01");
        CHECK_S(g_q.signal[14].name, "s15");
        s = yrig_add_signal(&g_q, "s16");
        CHECK(s == &g_q.signal[15]);
        if (s) {
            CHECK(s->adapter == 0 && s->units == 0 && s->device == YRIG_DEVICE_ANY && s->late_ns == -1 && !s->bounded);
            CHECK(s->per_count[0] == 1.0 && s->per_count[1] == 1.0);
        }
        /* adapter and units unset: no bytes, no hash */
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        if (s) {
            s->adapter = YRIG_ADAPTER_RAW_MOUSE;
            s->units = YRIG_UNITS_DEVICE;
        }
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) > 0);
        /* any beside 15 clicks: written, but the read-back refuses it */
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        if (s) s->device = YRIG_DEVICE_CLICK;
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    }
    CHECK(yrig_add_signal(&g_q, "bad name") == NULL);
    CHECK(yrig_add_signal(&g_q, "") == NULL);
    CHECK(yrig_add_signal(&g_q, NULL) == NULL);
    CHECK(yrig_add_signal(NULL, "x") == NULL);
    CHECK(yrig_find_signal(NULL, "x") == NULL && yrig_find_signal(&g_q, NULL) == NULL);
    CHECK(!yrig_remove_signal(NULL, "x"));
    /* values in memory that the format cannot hold: no bytes or no hash */
    build_golden(&g_q);
    set_signals(&g_q);
    s = yrig_find_signal(&g_q, "left");
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    if (s) {
        s->units = 6;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->units = 0;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->units = YRIG_UNITS_DISPLAY_CM;
        s->adapter = 2;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->adapter = YRIG_ADAPTER_RAW_MOUSE;
        s->device = 2;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->device = -1;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->device = YRIG_DEVICE_CLICK;
        s->per_count[1] = 0.0;
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        s->per_count[1] = HUGE_VAL - HUGE_VAL;   /* NaN */
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        s->per_count[1] = 0.0078125;
        s->bounded = true;                       /* lo == hi == 0 */
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        s->bounded = false;
        s->late_ns = 1000000001;
        CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
        s->late_ns = -1;
        CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    }
    g_q.n_signals = YRIG_MAX_SIGNALS + 1;
    CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
    g_q.n_signals = -1;
    CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
    g_q.n_signals = 2;
    /* names */
    CHECK_S(yrig_units_name(YRIG_UNITS_DISPLAY_PX), "display_px");
    CHECK_S(yrig_units_name(YRIG_UNITS_DISPLAY_CM), "display_cm");
    CHECK_S(yrig_units_name(YRIG_UNITS_DISPLAY_DEG), "display_deg");
    CHECK_S(yrig_units_name(YRIG_UNITS_WORKSPACE_CM), "workspace_cm");
    CHECK_S(yrig_units_name(YRIG_UNITS_DEVICE), "device");
    CHECK_S(yrig_units_name(0), "");
    CHECK_S(yrig_units_name(6), "");
    CHECK_S(yrig_units_name(-1), "");
    CHECK_S(yrig_adapter_name(YRIG_ADAPTER_RAW_MOUSE), "raw_mouse");
    CHECK_S(yrig_adapter_name(0), "");
    CHECK_S(yrig_adapter_name(YRIG_ADAPTER_EYE), "eye");
    CHECK_S(yrig_adapter_name(3), "");
    CHECK_S(yrig_adapter_name(-1), "");
    /* the factors: the same units 1 with no view; display units through
     * view; workspace_cm and device to nothing else */
    build_golden(&g_q);
    for (i = 1; i <= 5; i++) {
        CHECK(yrig_units_factor(&g_q, i, i) == 1.0);
        CHECK(yrig_units_factor(NULL, i, i) == 1.0);
    }
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, YRIG_UNITS_DISPLAY_DEG) == 0.0);
    CHECK(yrig_units_factor(NULL, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX) == 0.0);
    g_q.view.set = true;
    g_q.view.distance_mm = 570.0;
    g_q.view.width_mm = 518.4;
    g_q.view.width_px = 1920;
    f = yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX);
    CHECK(f == 10.0 * 1920.0 / 518.4);
    CHECK(fabs(f - 1920.0 / 51.84) < 1e-12);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, YRIG_UNITS_DISPLAY_CM) == 1.0 / f);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_DEG, YRIG_UNITS_DISPLAY_PX) == yrig_ppd(&g_q));
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, YRIG_UNITS_DISPLAY_DEG) == 1.0 / yrig_ppd(&g_q));
    /* a degree at 570 mm is 570 tan(1 deg) mm on the screen */
    f = yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_DEG, YRIG_UNITS_DISPLAY_CM);
    CHECK(fabs(f - 57.0 * tan(3.14159265358979323846 / 180.0)) < 1e-12);
    CHECK(fabs(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_DEG) * f - 1.0) < 1e-15);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_WORKSPACE_CM, YRIG_UNITS_DISPLAY_CM) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_WORKSPACE_CM) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DEVICE, YRIG_UNITS_DISPLAY_PX) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, YRIG_UNITS_DEVICE) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DEVICE, YRIG_UNITS_WORKSPACE_CM) == 0.0);
    CHECK(yrig_units_factor(&g_q, 0, 0) == 0.0);
    CHECK(yrig_units_factor(&g_q, 6, 6) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, 6) == 0.0);
    CHECK(yrig_units_factor(&g_q, 0, YRIG_UNITS_DISPLAY_PX) == 0.0);
    /* a view that does not hold gives no factor */
    g_q.view.width_px = 0;
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX) == 0.0);
    g_q.view.width_px = 1920;
    g_q.view.width_mm = 0.0;
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX) == 0.0);
    g_q.view.width_mm = 518.4;
    g_q.view.set = false;
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_CM, YRIG_UNITS_DISPLAY_PX) == 0.0);
    CHECK(yrig_units_factor(&g_q, YRIG_UNITS_DISPLAY_PX, YRIG_UNITS_DISPLAY_PX) == 1.0);
    /* damage to the signals block, as to the golden profile */
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    CHECK(n > 0 && n < 8192);
    i = damage(g_buf, n);
    CHECK(i > 0);
    printf("  damage: 20000 edits of a profile with signals, %d still valid, each canonical and stable\n", i);
    /* removing both gives the v0.5.2 bytes again */
    CHECK(yrig_remove_signal(&g_p, "left") && yrig_remove_signal(&g_p, "right"));
    CHECK_I(yrig_hash(&g_p, h2), YRIG_OK);
    CHECK_S(h2, h0);
    printf("  signal adapters (v0.6.0): ok\n");
}

/* ------------------------- eye trackers and VPixx devices (v0.7.0) */

/* The canonical bytes of a profile with one role of each new family. */
static const char EYEDPX[] =
    "{\n"
    "  \"format\": \"ysp-rig 1\",\n"
    "  \"rig\": \"eye-rig\",\n"
    "  \"roles\": {\n"
    "    \"core\": {\n"
    "      \"family\": \"pupil_core\",\n"
    "      \"key\": \"pupil_core:[::1]:50020\"\n"
    "    },\n"
    "    \"eye\": {\n"
    "      \"bounds\": {\n"
    "        \"date\": \"2026-12-13T09:00:00Z\",\n"
    "        \"hi_s\": 0.0025,\n"
    "        \"lo_s\": -0.0005,\n"
    "        \"n\": 50,\n"
    "        \"sha256\": \"" A64 "\"\n"
    "      },\n"
    "      \"family\": \"eyelink\",\n"
    "      \"key\": \"eyelink:100.1.1.1\",\n"
    "      \"latency\": {\n"
    "        \"date\": \"2026-12-13T09:10:00Z\",\n"
    "        \"max_s\": 0.0013,\n"
    "        \"median_s\": 0.0008,\n"
    "        \"n\": 40,\n"
    "        \"p5_s\": 0.0005,\n"
    "        \"p95_s\": 0.0012,\n"
    "        \"sha256\": \"" B64 "\"\n"
    "      },\n"
    "      \"options\": {\n"
    "        \"clock\": \"sdk\",\n"
    "        \"max_width_s\": 0.002\n"
    "      }\n"
    "    },\n"
    "    \"neon\": {\n"
    "      \"family\": \"pupil_neon\",\n"
    "      \"key\": \"pupil_neon:neon-phone.lab:8080\",\n"
    "      \"options\": {\n"
    "        \"max_width_s\": 0.02,\n"
    "        \"tcp\": true\n"
    "      }\n"
    "    },\n"
    "    \"vpixx\": {\n"
    "      \"bounds\": {\n"
    "        \"date\": \"2026-12-13T09:20:00Z\",\n"
    "        \"hi_s\": 0.0002,\n"
    "        \"lo_s\": -0.0001,\n"
    "        \"n\": 300,\n"
    "        \"sha256\": \"" C64 "\"\n"
    "      },\n"
    "      \"family\": \"dpx\",\n"
    "      \"key\": \"dpx:DP3-123456\",\n"
    "      \"options\": {\n"
    "        \"buttons\": {\n"
    "          \"1\": \"red\",\n"
    "          \"2\": \"yellow\"\n"
    "        },\n"
    "        \"ceiling\": true,\n"
    "        \"debounce\": true,\n"
    "        \"din\": {\n"
    "          \"active_low\": 31,\n"
    "          \"box\": 31,\n"
    "          \"sync\": 256\n"
    "        },\n"
    "        \"model\": \"DATAPixx3\",\n"
    "        \"pixel_mode\": \"rgb\",\n"
    "        \"rear\": true\n"
    "      },\n"
    "      \"pulse_s\": 0.001\n"
    "    }\n"
    "  },\n"
    "  \"written\": \"2026-12-13T10:00:00Z\"\n"
    "}\n";

/* dst = src with its first find replaced by repl; false when find is not in src */
static bool subst(char* dst, const char* src, const char* find, const char* repl) {
    const char* at = strstr(src, find);
    size_t pre;
    if (!at) return false;
    pre = (size_t)(at - src);
    memcpy(dst, src, pre);
    strcpy(dst + pre, repl);
    strcat(dst, at + strlen(find));
    return true;
}

#define ED_REFUSE(find, repl, says) refuse_in(__LINE__, EYEDPX, find, repl, YRIG_ERR_FORMAT, says)
#define ED_TAKES(find, repl) refuse_in(__LINE__, EYEDPX, find, repl, YRIG_OK, "")

static void check_eye_dpx(void) {
    static char t[8192];
    char h0[65], h1[65], sha[65];
    yrig_role* r;
    ydev_desc d;
    yin_source s;
    size_t n;
    int k;
    /* the family table: every number and name both ways */
    for (k = 1; k <= YBOX_FAMILY_LAST; k++) CHECK_I(yrig_family_id(yrig_family_name(k)), k);
    for (k = YRIG_FAMILY_LSL; k <= YRIG_FAMILY_WEBCAM; k++) CHECK_I(yrig_family_id(yrig_family_name(k)), k);
    CHECK_S(yrig_family_name(YRIG_FAMILY_EYELINK), "eyelink");
    CHECK_S(yrig_family_name(YRIG_FAMILY_PUPIL_NEON), "pupil_neon");
    CHECK_S(yrig_family_name(YRIG_FAMILY_PUPIL_CORE), "pupil_core");
    CHECK_S(yrig_family_name(YRIG_FAMILY_DPX), "dpx");
    CHECK_S(yrig_family_name(0), "");
    CHECK_S(yrig_family_name(YBOX_FAMILY_LAST + 1), "");
    CHECK_S(yrig_family_name(YRIG_FAMILY_WEBCAM + 1), "");
    CHECK_I(yrig_family_id("eyelinks"), 0);
    CHECK_I(yrig_family_id(""), 0);
    CHECK_I(yrig_family_id(NULL), 0);

    /* read, every field, written back to the same bytes, the hash of them */
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.n_roles, 4);
    r = ROLE(&g_q, "eye");
    CHECK_I(r->family_id, YRIG_FAMILY_EYELINK);
    CHECK_S(r->eye.host, "100.1.1.1");
    CHECK_I(r->eye.port, 0);
    CHECK_I(r->eye.clock, YRIG_CLOCK_SDK);
    CHECK_I(r->eye.max_width_ns, 2000000);
    CHECK(!r->eye.tcp && r->pulse_ns == -1 && r->baud == 0 && r->n_buttons == 0);
    CHECK(r->bounds.set && r->bounds.lo_ns == -500000 && r->bounds.hi_ns == 2500000 && r->bounds.check == YRIG_CHECK_NOT_RUN);
    CHECK(r->latency.set && r->latency.median_ns == 800000);
    r = ROLE(&g_q, "neon");
    CHECK_I(r->family_id, YRIG_FAMILY_PUPIL_NEON);
    CHECK_S(r->eye.host, "neon-phone.lab");
    CHECK_I(r->eye.port, 8080);
    CHECK(r->eye.tcp && r->eye.clock == YRIG_CLOCK_BRACKET && r->eye.max_width_ns == 20000000);
    r = ROLE(&g_q, "core");
    CHECK_I(r->family_id, YRIG_FAMILY_PUPIL_CORE);
    CHECK_S(r->eye.host, "::1");   /* without the brackets: getaddrinfo() takes it so */
    CHECK_I(r->eye.port, 50020);
    CHECK_I(r->eye.max_width_ns, -1);
    r = ROLE(&g_q, "vpixx");
    CHECK_I(r->family_id, YRIG_FAMILY_DPX);
    CHECK_S(r->dpx.model, "DATAPixx3");
    CHECK(r->dpx.din_set && r->dpx.box_bits == 31 && r->dpx.sync_bits == 256 && r->dpx.active_low == 31);
    CHECK(r->dpx.debounce && r->dpx.rear && r->dpx.ceiling && r->dpx.pixel_mode == YRIG_PIXEL_RGB);
    CHECK(r->pulse_ns == 1000000 && r->n_buttons == 2 && r->eye.host[0] == '\0' && r->eye.max_width_ns == -1);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n == strlen(EYEDPX) && memcmp(g_buf, EYEDPX, n) == 0);
    sha_hex(EYEDPX, strlen(EYEDPX), sha);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);
    CHECK_S(h0, sha);
    /* a hand edit's spelling: the stated defaults go, the hash stays */
    {
        static char t2[8192];
        CHECK(subst(t, EYEDPX, "\"key\": \"pupil_core:[::1]:50020\"\n", "\"key\": \"pupil_core:[::1]:50020\", \"options\": {}\n"));
        CHECK(subst(t2, t, "\"pulse_s\": 0.001\n", "\"pulse_s\": 0.0010\n"));
        CHECK(subst(t, t2, "\"max_width_s\": 0.002\n", "\"max_width_s\": 0.00200\n"));
        CHECK(subst(t2, t, "\"rear\": true\n", "\"rear\": true, \"pixel_mode\": \"rgb\"\n"));   /* a duplicate: refused */
        CHECK_I(yrig_parse(&g_p, t2, strlen(t2), NULL, g_err, sizeof g_err), YRIG_ERR_JSON);
        CHECK_I(yrig_parse(&g_p, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
        CHECK_S(h1, h0);
        /* the stated defaults of the new options: read, not written */
        CHECK(subst(t2, EYEDPX, "\"clock\": \"sdk\"", "\"clock\": \"bracket\""));
        CHECK(subst(t, t2, "\"pixel_mode\": \"rgb\"", "\"pixel_mode\": \"off\""));
        CHECK(subst(t2, t, "\"tcp\": true", "\"tcp\": false"));
        CHECK(subst(t, t2, "\"rear\": true", "\"rear\": false"));
        CHECK(subst(t2, t, "\"ceiling\": true", "\"ceiling\": false"));
        CHECK(subst(t, t2, "\"debounce\": true", "\"debounce\": false"));
        CHECK_I(yrig_parse(&g_p, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK(ROLE(&g_p, "vpixx")->dpx.pixel_mode == YRIG_PIXEL_OFF && ROLE(&g_p, "eye")->eye.clock == YRIG_CLOCK_BRACKET);
        n = yrig_write(&g_p, g_buf, sizeof g_buf);
        CHECK(n > 0 && !strstr(g_buf, "pixel_mode") && !strstr(g_buf, "clock") && !strstr(g_buf, "tcp") && !strstr(g_buf, "rear") &&
              !strstr(g_buf, "ceiling") && !strstr(g_buf, "debounce") && strstr(g_buf, "\"max_width_s\": 0.02\n"));
    }
    ED_TAKES("\"pixel_mode\": \"rgb\"", "\"pixel_mode\": \"off\"");
    ED_TAKES("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[2001:db8::1]:1\"");
    ED_TAKES("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[fe8::1]:1\"");     /* 0fe8: not link-local */
    ED_TAKES("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[fec0::1]:1\"");
    ED_TAKES("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:255.255.255.255\"");
    ED_TAKES("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:0.0.0.0\"");
    ED_TAKES("\"pulse_s\": 0.001", "\"pulse_s\": 1e-7");
    ED_TAKES("\"pulse_s\": 0.001", "\"pulse_s\": 4.294967295");
    ED_TAKES("\"1\": \"red\"", "\"16\": \"red\"");
    ED_TAKES("\"1\": \"red\"", "\"9\": \"red\"");
    ED_TAKES("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:capture_host:65535\"");
    ED_TAKES("\"key\": \"pupil_core:[::1]:50020\"",
             "\"key\": \"pupil_core:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa:1\"");   /* 63 */
    ED_TAKES("\"key\": \"dpx:DP3-123456\"", "\"key\": \"dpx:\"");
    ED_TAKES("\"key\": \"dpx:DP3-123456\"",
             "\"key\": \"dpx:" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"");   /* 79 */
    ED_TAKES("\"din\": {\n          \"active_low\": 31,\n          \"box\": 31,\n          \"sync\": 256\n        }",
             "\"din\": {\"active_low\": 0, \"box\": 0, \"sync\": 65535}");

    /* refusals, each naming its field */
    ED_REFUSE("\"family\": \"eyelink\"", "\"family\": \"eyelinkx\"",
              "roles.eye.family: \"eyelinkx\" is not a ysp/box.h family, lsl, eyelink, pupil_neon, pupil_core, mouse, webcam or dpx");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"serial:0403:6001::\"", "roles.eye.key: an eyelink key is eyelink:<IPv4 address>");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:\"", "roles.eye.key: an eyelink key is eyelink:<IPv4 address>");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1 \"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:[fe80::1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:[]\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:[1.2.3.4]\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:[fe80::g]\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"",
              "\"key\": \"eyelink:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"",   /* 64 */
              "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1:8080\"", "roles.eye.key: an eyelink key is");
    /* libeyelink_core parses a dotted IPv4 address only (2.0.0.548) */
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"",
              "\"key\": \"pupil_core:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa:1\"",   /* 64 */
              "roles.core.key: a pupil_core key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:tracker.lab\"",
              "roles.eye.key: an eyelink key is eyelink:<IPv4 address> (dotted, as libeyelink_core takes it)");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:[::1]\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1.1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:256.1.1.1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.256\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:01.1.1.1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.00\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:1000.1.1.1\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:1.2.3.4x\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:1..3.4\"", "roles.eye.key: an eyelink key is");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:.1.2.3.4\"", "roles.eye.key: an eyelink key is");
    /* ysp/eye.h's Neon client cannot put an IPv6 host in its requests */
    /* the unit's serial: a Neon key's only (eye.h v0.2.0) */
    ED_TAKES("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:8080/MOCK-MODULE-1\"");
    ED_TAKES("\"key\": \"pupil_neon:neon-phone.lab:8080\"",
             "\"key\": \"pupil_neon:n:1/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"");   /* 63 */
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1/SN1\"",
              "roles.eye.key: a eyelink key takes no serial: the tracker reports none (ysp/eye.h)");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[::1]:50020/SN1\"",
              "roles.core.key: a pupil_core key takes no serial");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:8080/\"",
              "roles.neon.key: a pupil_neon key is pupil_neon:<host>:<port>[/<serial>]");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:8080/a b\"",
              "roles.neon.key: a pupil_neon key is");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:8080/a/b\"",
              "roles.neon.key: a pupil_neon key is");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab/S:8080\"",
              "roles.neon.key: a pupil_neon key is");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"",
              "\"key\": \"pupil_neon:n:1/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"",   /* 64 */
              "roles.neon.key: a pupil_neon key is");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:[2001:db8::1]:8080\"",
              "roles.neon.key: a pupil_neon key is pupil_neon:<host>:<port>[/<serial>] (a name or an IPv4 address; 1 to 65535");
    /* link-local needs a zone */
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[fe80::1:2]:1\"",
              "roles.core.key: a pupil_core key is pupil_core:<host>:<port> (a name, an IPv4 address or [an IPv6 address, not link-local]");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[FEBF::1]:1\"", "roles.core.key: a pupil_core key is");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[fe80::1%eth0]:1\"", "roles.core.key: a pupil_core key is");
    /* ydpx_out_pulse()'s widths */
    ED_REFUSE("\"pulse_s\": 0.001", "\"pulse_s\": 5", "roles.vpixx.pulse_s: a dpx pulse is 100 ns to 4.294967295 s (ysp/dpx.h)");
    ED_REFUSE("\"pulse_s\": 0.001", "\"pulse_s\": 5e-8", "roles.vpixx.pulse_s: a dpx pulse is 100 ns");
    ED_REFUSE("\"pulse_s\": 0.001", "\"pulse_s\": 9.9e-8", "roles.vpixx.pulse_s: a dpx pulse is 100 ns");
    ED_REFUSE("\"pulse_s\": 0.001", "\"pulse_s\": 4.294967296", "roles.vpixx.pulse_s: a dpx pulse is 100 ns");
    /* a dpx button code is the event's control */
    ED_REFUSE("\"1\": \"red\"", "\"99\": \"red\"", "roles.vpixx.options.buttons.99: a dpx button code is a DIN bit + 1, 1 to 16");
    ED_REFUSE("\"1\": \"red\"", "\"0\": \"red\"", "roles.vpixx.options.buttons.0: a dpx button code");
    ED_REFUSE("\"1\": \"red\"", "\"17\": \"red\"", "roles.vpixx.options.buttons.17: a dpx button code");
    ED_REFUSE("\"1\": \"red\"", "\"01\": \"red\"", "roles.vpixx.options.buttons.01: a dpx button code");
    ED_REFUSE("\"1\": \"red\"", "\"A\": \"red\"", "roles.vpixx.options.buttons.A: a dpx button code");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab\"",
              "roles.neon.key: a pupil_neon key is pupil_neon:<host>:<port>");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:0\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:65536\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:08080\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:80a\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon:neon-phone.lab:123456\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_neon:neon-phone.lab:8080\"", "\"key\": \"pupil_neon::8080\"", "roles.neon.key: a pupil_neon key");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[::1]\"", "roles.core.key: a pupil_core key is");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_neon:[::1]:50020\"",
              "roles.core.key: a key that starts with pupil_neon: needs the family pupil_neon");
    ED_REFUSE("\"family\": \"pupil_core\",\n      \"key\": \"pupil_core", "\"family\": \"line\",\n      \"key\": \"pupil_core",
              "roles.core.key: a key that starts with pupil_core: needs the family pupil_core");
    ED_REFUSE("\"key\": \"dpx:DP3-123456\"", "\"key\": \"dpx\"", "roles.vpixx.key: a dpx key is dpx: or dpx:<serial>");
    ED_REFUSE("\"key\": \"dpx:DP3-123456\"", "\"key\": \"serial:0403:6001::\"", "roles.vpixx.key: a dpx key is");
    ED_REFUSE("\"key\": \"dpx:DP3-123456\"",
              "\"key\": \"dpx:" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"",   /* 80 */
              "roles.vpixx.key: a dpx key is");
    ED_REFUSE("\"family\": \"dpx\"", "\"family\": \"xid\"", "roles.vpixx.key: a key that starts with dpx: needs the family dpx");
    ED_REFUSE("\"key\": \"eyelink:100.1.1.1\",", "\"key\": \"eyelink:100.1.1.1\", \"pulse_s\": 0.002,",
              "roles.eye.pulse_s: family eyelink has no pulse");
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"baud\": 9600,", "roles.eye.options.baud: family eyelink has no baud");
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"buttons\": {},", "roles.eye.options.buttons: family eyelink has no buttons");
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"tcp\": true,", "roles.eye.options.tcp: family eyelink has no tcp");
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"model\": \"VIEWPixx\",", "roles.eye.options.model: family eyelink has no model");
    ED_REFUSE("\"tcp\": true", "\"tcp\": true, \"clock\": \"sdk\"", "roles.neon.options.clock: family pupil_neon has no clock");
    ED_REFUSE("\"tcp\": true", "\"tcp\": true, \"rear\": true", "roles.neon.options.rear: family pupil_neon has no rear");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[::1]:50020\", \"options\": {\"tcp\": false}",
              "roles.core.options.tcp: family pupil_core has no tcp");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"max_width_s\": 0.001", "roles.vpixx.options.max_width_s: family dpx has no max_width_s");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"ftdi_latency_s\": 0.001", "roles.vpixx.options.ftdi_latency_s: family dpx has no ftdi_latency_s");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"latched\": false", "roles.vpixx.options.latched: family dpx has no latched");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"clock\": \"sdk\"", "roles.vpixx.options.clock: family dpx has no clock");
    ED_REFUSE("\"clock\": \"sdk\"", "\"clock\": \"fast\"", "roles.eye.options.clock: must be \"bracket\" or \"sdk\"");
    ED_REFUSE("\"clock\": \"sdk\"", "\"clock\": 1", "roles.eye.options.clock: must be");
    ED_REFUSE("\"max_width_s\": 0.002", "\"max_width_s\": 0", "roles.eye.options.max_width_s: 0 is out of range");
    ED_REFUSE("\"max_width_s\": 0.002", "\"max_width_s\": 1.000000001", "roles.eye.options.max_width_s: 1.000000001 is out of range");
    ED_TAKES("\"max_width_s\": 0.002", "\"max_width_s\": 1");
    ED_REFUSE("\"tcp\": true", "\"tcp\": 1", "roles.neon.options.tcp: must be true or false");
    ED_REFUSE("\"model\": \"DATAPixx3\"", "\"model\": \"PROPixx\"", "roles.vpixx.options.model: must be DATAPixx, DATAPixx2");
    ED_REFUSE("\"model\": \"DATAPixx3\"", "\"model\": \"datapixx3\"", "roles.vpixx.options.model: must be");
    ED_REFUSE("\"box\": 31,\n          \"sync\": 256", "\"box\": 31", "roles.vpixx.options.din.sync: is missing");
    ED_REFUSE("\"box\": 31,", "\"box\": 65536,", "roles.vpixx.options.din.box: 65536 is out of range");
    ED_REFUSE("\"box\": 31,", "\"box\": -1,", "roles.vpixx.options.din.box: -1 is out of range");
    ED_REFUSE("\"box\": 31,", "\"box\": 1.5,", "roles.vpixx.options.din.box: must be an integer");
    ED_REFUSE("\"box\": 31,", "\"box\": 31, \"bits\": 3,", "roles.vpixx.options.din: unknown key \"bits\"");
    ED_REFUSE("\"sync\": 256", "\"sync\": 272", "roles.vpixx.options.din: box and sync share a bit");
    ED_REFUSE("\"pixel_mode\": \"rgb\"", "\"pixel_mode\": \"rgba\"", "roles.vpixx.options.pixel_mode: must be \"off\", \"rgb\", \"gb\" or \"b\"");
    ED_REFUSE("\"rear\": true", "\"rear\": 1", "roles.vpixx.options.rear: must be true or false");
    ED_REFUSE("\"ceiling\": true", "\"ceiling\": \"yes\"", "roles.vpixx.options.ceiling: must be true or false");
    ED_REFUSE("\"debounce\": true", "\"debounce\": null", "roles.vpixx.options.debounce: must be true or false");
    /* an older profile's role keeps refusing the new options */
    refuse_in(__LINE__, GOLDEN, "\"latched\": true", "\"latched\": true, \"din\": {\"box\": 1, \"sync\": 2, \"active_low\": 0}",
              YRIG_ERR_FORMAT, "roles.mm.options.din: family mmbts has no din");
    refuse_in(__LINE__, GOLDEN, "\"ftdi_latency_s\": 0.001", "\"ftdi_latency_s\": 0.001, \"clock\": \"sdk\"", YRIG_ERR_FORMAT,
              "roles.resp.options.clock: family xid has no clock");

    /* ysp/device.h refuses them, naming the header to use */
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    memset(&d, 0, sizeof d);
    CHECK_I(yrig_desc(&g_q, "neon", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.neon is an eye tracker (pupil_neon): open it with ysp/eye.h");
    CHECK_I(yrig_desc(&g_q, "vpixx", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx is a VPixx device: open it with ysp/dpx.h");
    CHECK(d.key == NULL);

    /* the tier by role name: 1 when the bounds checked, for both kinds */
    memset(&s, 0, sizeof s);
    s.kind = YIN_KIND_EYE;
    s.tier = YIN_TIER_2;
    CHECK_I(yrig_source_role(&g_q, "eye", s).tier, YIN_TIER_UNKNOWN);   /* NOT_RUN */
    ROLE(&g_q, "eye")->bounds.check = YRIG_CHECK_OK;
    s = yrig_source_role(&g_q, "eye", s);
    CHECK(s.tier == YIN_TIER_1 && s.lo_ns == -500000 && s.hi_ns == 2500000 && s.kind == YIN_KIND_EYE);
    CHECK_I(yrig_source_role(&g_q, "neon", s).tier, YIN_TIER_UNKNOWN);   /* no bounds */
    s.kind = YIN_KIND_BOX;
    ROLE(&g_q, "vpixx")->bounds.check = YRIG_CHECK_OK;
    s = yrig_source_role(&g_q, "vpixx", s);
    CHECK(s.tier == YIN_TIER_1 && s.lo_ns == -100000 && s.hi_ns == 200000);
    ROLE(&g_q, "vpixx")->bounds.check = YRIG_CHECK_CHANGED;
    CHECK_I(yrig_source_role(&g_q, "vpixx", s).tier, YIN_TIER_UNKNOWN);

    /* bind: the key must be the family's; the options the new family
     * refuses go, so the profile still writes */
    yrig_init(&g_q, "r");
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1"), YRIG_OK);
    CHECK_S(ROLE(&g_q, "eye")->family, "eyelink");
    CHECK_S(ROLE(&g_q, "eye")->eye.host, "100.1.1.1");
    CHECK_I(ROLE(&g_q, "eye")->eye.max_width_ns, -1);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "pupil_neon:h:1"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_NEON, "pupil_neon:h"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_neon:h:1"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YBOX_LINE, "eyelink:100.1.1.1"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_DPX, "serial:0403:6001::"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YBOX_LINE, "dpx:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_DPX,
                      "dpx:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), YRIG_ERR_ARG);   /* 80 */
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_WEBCAM + 1, "dpx:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:tracker.lab"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_NEON, "pupil_neon:[2001:db8::1]:8080"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_core:[fe80::1]:50020"), YRIG_ERR_ARG);
    CHECK_S(ROLE(&g_q, "eye")->key, "eyelink:100.1.1.1");   /* the refused binds changed nothing */
    ROLE(&g_q, "eye")->eye.clock = YRIG_CLOCK_SDK;
    ROLE(&g_q, "eye")->eye.max_width_ns = 3000000;
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_NEON, "pupil_neon:192.168.1.20:8080/MOD-7"), YRIG_OK);
    r = ROLE(&g_q, "eye");
    CHECK(r->eye.clock == YRIG_CLOCK_BRACKET && r->eye.max_width_ns == 3000000 && r->eye.port == 8080);
    CHECK_S(r->eye.host, "192.168.1.20");
    CHECK_S(r->eye.serial, "MOD-7");
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_core:h:1/MOD-7"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_NEON, "pupil_neon:192.168.1.20:8080"), YRIG_OK);
    CHECK_S(r->eye.serial, "");
    r->eye.tcp = true;
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_core:localhost:50020"), YRIG_OK);
    CHECK(!r->eye.tcp && r->eye.max_width_ns == 3000000 && r->eye.port == 50020);
    /* an xid with every serial option, a pulse and buttons, then a tracker */
    CHECK_I(yrig_bind(&g_q, "x", YBOX_XID, "serial:0403:6001:FT1:"), YRIG_OK);
    r = ROLE(&g_q, "x");
    r->baud = 115200;
    r->ftdi_latency_ns = 2000000;
    r->pulse_ns = 2000000;
    r->n_buttons = 1;
    strcpy(r->buttons[0].code, "1");
    strcpy(r->buttons[0].name, "left");
    r->bounds.set = true;
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.9"), YRIG_OK);
    CHECK(r->baud == 0 && r->ftdi_latency_ns == -1 && r->pulse_ns == -1 && r->n_buttons == 0 && !r->bounds.set);
    /* then a VPixx device: buttons and a pulse are its, the tracker's options are not */
    r->eye.clock = YRIG_CLOCK_SDK;
    r->eye.max_width_ns = 1000000;
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_DPX, "dpx:"), YRIG_OK);
    CHECK(r->eye.clock == YRIG_CLOCK_BRACKET && r->eye.max_width_ns == -1 && r->eye.host[0] == '\0' && r->eye.port == 0);
    r->pulse_ns = 1000000;
    r->n_buttons = 1;
    r->dpx.din_set = true;
    r->dpx.box_bits = 1;
    r->dpx.pixel_mode = YRIG_PIXEL_B;
    strcpy(r->dpx.model, "VIEWPixx");
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_DPX, "dpx:VP-1"), YRIG_OK);   /* the same wiring: kept */
    CHECK(r->pulse_ns == 1000000 && r->n_buttons == 1 && r->dpx.din_set && r->dpx.pixel_mode == YRIG_PIXEL_B);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    CHECK_S(ROLE(&g_p, "x")->dpx.model, "VIEWPixx");
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_LSL, "lsl:Markers"), YRIG_OK);
    CHECK(!r->dpx.din_set && r->dpx.model[0] == '\0' && r->dpx.pixel_mode == 0 && r->pulse_ns == -1 && r->n_buttons == 1);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    /* from a box to dpx: its buttons go (another code space), and its
     * pulse when ysp/dpx.h cannot send it */
    CHECK_I(yrig_bind(&g_q, "b", YBOX_XID, "serial:0403:6001:FT2:"), YRIG_OK);
    r = ROLE(&g_q, "b");
    r->pulse_ns = 5000000000LL;
    r->n_buttons = 1;
    strcpy(r->buttons[0].code, "99");
    strcpy(r->buttons[0].name, "far");
    CHECK_I(yrig_bind(&g_q, "b", YRIG_FAMILY_DPX, "dpx:"), YRIG_OK);
    CHECK(r->pulse_ns == -1 && r->n_buttons == 0);
    CHECK_I(yrig_bind(&g_q, "b", YBOX_XID, "serial:0403:6001:FT2:"), YRIG_OK);
    r->pulse_ns = 2000000;
    CHECK_I(yrig_bind(&g_q, "b", YRIG_FAMILY_DPX, "dpx:"), YRIG_OK);
    CHECK_I(r->pulse_ns, 2000000);
    r->pulse_ns = 50;   /* in memory: the read-back refuses it */
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    r->pulse_ns = 100;
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK(yrig_remove(&g_q, "b"));
    r = ROLE(&g_q, "x");
    /* a value the format cannot hold is not written */
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_DPX, "dpx:"), YRIG_OK);
    r->dpx.pixel_mode = 4;
    CHECK_I(yrig_write(&g_q, g_buf, sizeof g_buf), 0);
    r->dpx.pixel_mode = 0;
    strcpy(r->dpx.model, "PROPixx");
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    r->dpx.model[0] = '\0';
    r->eye.tcp = true;   /* the read-back refuses tcp on dpx */
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    r->eye.tcp = false;
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);

    /* damage: each edit refused with a message, or canonical and stable */
    k = damage(EYEDPX, strlen(EYEDPX));
    printf("  damage: 20000 edits of a profile with eye trackers and a VPixx device, %d still valid\n", k);
    printf("  eye trackers and VPixx devices (v0.7.0): ok\n");
}

/* ------------------------------------------------ the glue (v0.7.0) */

static ydpx_lib g_dlib;
static ydpx_dev g_ddev;

static void check_glue(void) {
    yeye_desc e;
    ydpx_desc d;
    ydpxfake* f;
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    /* an eye tracker: the profile's fields, the caller's left */
    memset(&e, 0, sizeof e);
    e.device = 5;
    e.screen_w = 1920;
    e.max_width_ns = 7;
    CHECK_I(yrig_eye_desc(&g_q, "eye", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK(e.backend == YEYE_BACKEND_EYELINK && e.port == 0 && e.clock == YEYE_CLOCK_SDK && e.max_width_ns == 2000000 && !e.neon_tcp);
    CHECK_S(e.address, "100.1.1.1");
    CHECK_S(e.role, "eye");
    CHECK(e.device == 5 && e.screen_w == 1920);
    memset(&e, 0, sizeof e);
    e.max_width_ns = 7;
    CHECK_I(yrig_eye_desc(&g_q, "neon", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK(e.backend == YEYE_BACKEND_PUPIL_NEON && e.port == 8080 && e.clock == YEYE_CLOCK_BRACKET && e.max_width_ns == 20000000 &&
          e.neon_tcp);
    CHECK_S(e.address, "neon-phone.lab");
    memset(&e, 0, sizeof e);
    e.max_width_ns = 7;
    CHECK_I(yrig_eye_desc(&g_q, "core", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK(e.backend == YEYE_BACKEND_PUPIL_CORE && e.port == 50020 && e.max_width_ns == 7);   /* unset: the caller's */
    CHECK_S(e.address, "::1");
    CHECK_I(yrig_eye_desc(&g_q, "vpixx", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx is family dpx, not one of ysp/eye.h's");
    CHECK_I(yrig_eye_desc(&g_q, "nobody", &e, g_err, sizeof g_err), YRIG_ERR_MISSING);
    CHECK_HAS(g_err, "has no role \"nobody\"");
    CHECK_I(yrig_eye_desc(&g_q, "eye", NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_eye_desc(NULL, "eye", &e, NULL, 0), YRIG_ERR_ARG);
    (void)yrig_add(&g_q, "unbound");
    CHECK_I(yrig_eye_desc(&g_q, "unbound", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.unbound: no device is bound");
    {   /* the key in memory decides, not the host a load left: an edited
         * key that the family refuses, or one that no longer matches */
        yrig_role* r = ROLE(&g_q, "eye");
        char host[64];
        int32_t port = -1;
        strcpy(r->key, "eyelink:tracker.lab");
        CHECK_I(yrig_eye_desc(&g_q, "eye", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "roles.eye.key: \"eyelink:tracker.lab\" is not a eyelink key");
        strcpy(r->key, "eyelink:100.1.1.7");
        memset(&e, 0, sizeof e);
        CHECK_I(yrig_eye_desc(&g_q, "eye", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "roles.eye.key: changed in memory since the load or the bind; bind it with yrig_bind()");
        CHECK(e.address == NULL);
        CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.7"), YRIG_OK);
        CHECK_I(yrig_eye_desc(&g_q, "eye", &e, g_err, sizeof g_err), YRIG_OK);
        CHECK_S(e.address, "100.1.1.7");
        strcpy(ROLE(&g_q, "core")->key, "pupil_core:[::1]:50021");
        CHECK_I(yrig_eye_desc(&g_q, "core", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "roles.core.key: changed in memory");
        CHECK(yrig_eye_key(YRIG_FAMILY_PUPIL_CORE, "pupil_core:[2001:db8::1]:50020", host, &port, NULL));
        CHECK(strcmp(host, "2001:db8::1") == 0 && port == 50020);
        CHECK(yrig_eye_key(YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1", NULL, NULL, NULL));
        CHECK(!yrig_eye_key(YRIG_FAMILY_PUPIL_NEON, "pupil_core:h:1", host, &port, NULL));
        CHECK(!yrig_eye_key(YRIG_FAMILY_DPX, "dpx:", host, &port, NULL));
        CHECK(!yrig_eye_key(YRIG_FAMILY_EYELINK, NULL, host, &port, NULL));
        {
            char serial[64];
            CHECK(yrig_eye_key(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:10.0.0.2:8080/MOCK-MODULE-1", host, &port, serial));
            CHECK(strcmp(host, "10.0.0.2") == 0 && port == 8080 && strcmp(serial, "MOCK-MODULE-1") == 0);
            CHECK(yrig_eye_key(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:10.0.0.2:8080", host, &port, serial) && serial[0] == '\0');
            CHECK(!yrig_eye_key(YRIG_FAMILY_PUPIL_CORE, "pupil_core:10.0.0.2:50020/M1", host, &port, serial));
            CHECK(!yrig_eye_key(YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1/M1", host, &port, serial));
            CHECK(!yrig_eye_key(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:10.0.0.2/M1:8080", host, &port, serial));
        }
        CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    }
    {   /* the unit's serial into the desc: ysp/eye.h checks it at each connect */
        memset(&e, 0, sizeof e);
        CHECK_I(yrig_eye_desc(&g_q, "neon", &e, g_err, sizeof g_err), YRIG_OK);
        CHECK(e.serial == NULL);   /* no serial in the key: any unit */
        CHECK_I(yrig_bind(&g_q, "neon", YRIG_FAMILY_PUPIL_NEON, "pupil_neon:neon-phone.lab:8080/MOCK-MODULE-1"), YRIG_OK);
        memset(&e, 0, sizeof e);
        CHECK_I(yrig_eye_desc(&g_q, "neon", &e, g_err, sizeof g_err), YRIG_OK);
        CHECK_S(e.address, "neon-phone.lab");
        CHECK(e.serial != NULL && strcmp(e.serial, "MOCK-MODULE-1") == 0);
        memset(&e, 0, sizeof e);
        CHECK_I(yrig_eye_desc(&g_q, "eye", &e, g_err, sizeof g_err), YRIG_OK);
        CHECK(e.serial == NULL);   /* EyeLink: never a serial, which yeye_open() would refuse */
        /* a serial edited into the key in memory */
        strcpy(ROLE(&g_q, "neon")->key, "pupil_neon:neon-phone.lab:8080/OTHER-2");
        CHECK_I(yrig_eye_desc(&g_q, "neon", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
        CHECK_HAS(g_err, "roles.neon.key: changed in memory");
        CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    }

    /* a VPixx device's desc */
    memset(&d, 0, sizeof d);
    d.device = 3;
    d.trigger_width_ns = 9;
    d.debounce = true;
    CHECK_I(yrig_dpx_desc(&g_q, "vpixx", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(d.role, "vpixx");
    CHECK_S(d.key, "dpx:DP3-123456");
    CHECK(d.din_custom && d.box_bits == 31 && d.sync_bits == 256 && d.active_low == 31 && d.debounce);
    CHECK(d.trigger_width_ns == 1000000 && d.device == 3);
    CHECK_I(yrig_dpx_desc(&g_q, "eye", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.eye is family eyelink, not one of ysp/dpx.h's");
    CHECK_I(yrig_dpx_setup(&g_q, "core", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    {   /* no din, no debounce, no pulse: dpx.h's defaults, the caller's width */
        memset(&d, 0, sizeof d);
        d.trigger_width_ns = 9;
        d.debounce = true;
        CHECK_I(yrig_bind(&g_p, "v", YRIG_FAMILY_DPX, "dpx:"), YRIG_OK);
        CHECK_I(yrig_dpx_desc(&g_p, "v", &d, g_err, sizeof g_err), YRIG_OK);
        CHECK(!d.din_custom && d.box_bits == 0 && !d.debounce && d.trigger_width_ns == 9);
    }
    {   /* a width set in memory: the load's range, and d left as it was */
        static const int64_t bad[] = { 0, 99, (int64_t)4294967296LL };
        static const int64_t good[] = { 100, (int64_t)4294967295LL };
        yrig_role* vr = ROLE(&g_q, "vpixx");
        int i;
        for (i = 0; i < 3; i++) {
            memset(&d, 0, sizeof d);
            d.trigger_width_ns = 9;
            vr->pulse_ns = bad[i];
            CHECK_I(yrig_dpx_desc(&g_q, "vpixx", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
            CHECK_HAS(g_err, "roles.vpixx.pulse_s: a dpx pulse is 100 ns to 4.294967295 s");
            CHECK(d.trigger_width_ns == 9 && d.role == NULL && !d.din_custom);
        }
        for (i = 0; i < 2; i++) {
            vr->pulse_ns = good[i];
            CHECK_I(yrig_dpx_desc(&g_q, "vpixx", &d, g_err, sizeof g_err), YRIG_OK);
            CHECK(d.trigger_width_ns == good[i]);
        }
        vr->pulse_ns = 1000000;
    }

    /* the setup against the fake libdpx: a DATAPixx3 (DP3-123456) with a
     * PROPixx and a TRACKPixx */
    ydpxfake_reset();
    f = ydpxfake_ctl();
    CHECK(ydpxfake_fill(&g_dlib));
    memset(&d, 0, sizeof d);
    d.lib = &g_dlib;
    d.device = 3;
    d.manual = true;
    CHECK_I(yrig_dpx_desc(&g_q, "vpixx", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(ydpx_open(&g_ddev, &d));
    CHECK_I(f->d_pixel, 0);
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
    CHECK(f->d_pixel == 1 && f->d_rear == 1 && f->d_ceiling == 1);
    CHECK(f->din_debounce == 1);
    /* the profile names another model: refused before any setting */
    strcpy(ROLE(&g_q, "vpixx")->dpx.model, "VIEWPixx");
    ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_GB;
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx.options.model: the profile names a VIEWPixx, the device is a DATAPixx3 (serial DP3-123456)");
    CHECK_I(f->d_pixel, 1);
    /* a Pixel Mode the device does not take */
    ROLE(&g_q, "vpixx")->dpx.model[0] = '\0';
    f->accept_pixel = 1;   /* RGB only */
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx.options.pixel_mode: ");
    ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_OFF;
    ROLE(&g_q, "vpixx")->dpx.rear = false;
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
    CHECK(f->d_pixel == 0 && f->d_rear == 0 && f->d_ceiling == 1);   /* off is written, not skipped */
    ROLE(&g_q, "vpixx")->dpx.ceiling = false;
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
    CHECK(f->d_pixel == 0 && f->d_rear == 0 && f->d_ceiling == 0);
    ydpx_close(&g_ddev);
    /* registers a former program left: off and false put them back */
    ydpxfake_reset();
    f->c_pixel = f->d_pixel = 1;
    f->c_rear = f->d_rear = 1;
    f->c_ceiling = f->d_ceiling = 1;
    CHECK(ydpx_open(&g_ddev, &d));
    CHECK(f->d_pixel == 1 && f->d_rear == 1 && f->d_ceiling == 1);   /* the open leaves them */
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
    CHECK(f->d_pixel == 0 && f->d_rear == 0 && f->d_ceiling == 0);
    ydpx_close(&g_ddev);
    /* no PROPixx, front and floor: nothing to put back, and not refused */
    ydpxfake_reset();
    f->models = (1u << 3) | (1u << 7);
    f->c_pixel = f->d_pixel = 1;
    CHECK(ydpx_open(&g_ddev, &d));
    CHECK_I(f->d_pixel, 1);
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(f->d_pixel, 0);
    ydpx_close(&g_ddev);
    /* a VIEWPixx, a DATAPixx2, a PROPixx controller and a DATAPixx alone,
     * with no Pixel Mode in the profile: libdpx's Pixel Mode B functions act
     * on a DATAPixx3 only, its RGB and GB functions not on a DATAPixx, and
     * dpx.h 0.1.2 calls them on nothing else */
    {
        static const int alone[4] = { 4, 2, 5, 1 };
        int k;
        ROLE(&g_q, "vpixx")->dpx.rear = false;
        ROLE(&g_q, "vpixx")->dpx.ceiling = false;
        ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_OFF;
        for (k = 0; k < 4; k++) {
            ydpxfake_reset();
            f->models = (1u << alone[k]) | (alone[k] == 5 ? 1u << 6 : 0u);
            f->fw[alone[k]] = 50;
            strcpy(f->serial[alone[k]], "DP3-123456");   /* the profile's key */
            CHECK(ydpx_open(&g_ddev, &d));
            CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
            CHECK_I(f->pixel_b_refused, 0);
            ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_RGB;
            if (alone[k] == 1) {
                CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
                CHECK_HAS(g_err, "roles.vpixx.options.pixel_mode: ");
            } else {
                CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_OK);
                CHECK_I(f->d_pixel, 1);
            }
            ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_B;
            CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
            CHECK_HAS(g_err, "roles.vpixx.options.pixel_mode: ");
            ROLE(&g_q, "vpixx")->dpx.pixel_mode = YRIG_PIXEL_OFF;
            CHECK_I(f->pixel_b_refused, 0);
            CHECK_I(f->pixel_refused, 0);
            CHECK_I(f->select_errors, 0);
            ydpx_close(&g_ddev);
        }
    }
    /* no PROPixx: the orientation is refused, naming the option */
    ydpxfake_reset();
    f->models = (1u << 3) | (1u << 7);
    ROLE(&g_q, "vpixx")->dpx.rear = true;
    CHECK(ydpx_open(&g_ddev, &d));
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", &g_ddev, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx.options.rear: ");
    CHECK_I(yrig_dpx_setup(&g_q, "vpixx", NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    ydpx_close(&g_ddev);
    ydpx_lib_close(&g_dlib);
    printf("  the glue for ysp/eye.h and ysp/dpx.h (v0.7.0): ok\n");
}

/* yrig_set_option(): the reader's checks and messages on one option, no
 * change when refused, and only the options copied back. */
static yrig_profile g_so;
#define SO_OK(role, name, value) CHECK_I(yrig_set_option(&g_q, role, name, value, g_err, sizeof g_err), YRIG_OK)
#define SO_REFUSE(role, name, value, code, says) so_refuse(__LINE__, role, name, value, code, says)
static void so_refuse(int line, const char* role, const char* name, const char* value, int code, const char* says) {
    int rc;
    g_so = g_q;
    g_err[0] = '\0';
    rc = yrig_set_option(&g_q, role, name, value, g_err, sizeof g_err);
    g_checks += 3;
    if (rc != code) { g_failures++; fprintf(stderr, "rigfile_test.c:%d: set_option %s %s %s: rc %d, want %d (%s)\n", line, role, name, value, rc, code, g_err); }
    if (!strstr(g_err, says) || strstr(g_err, "(line ")) {
        g_failures++;
        fprintf(stderr, "rigfile_test.c:%d: set_option %s %s %s: \"%s\" lacks \"%s\" or has a line\n", line, role, name, value, g_err, says);
    }
    if (memcmp(&g_so, &g_q, sizeof g_q) != 0) { g_failures++; fprintf(stderr, "rigfile_test.c:%d: a refused set_option changed the profile\n", line); }
}

static void check_set_option(void) {
    char h0[65], h1[65];
    static char t[8192];
    size_t n;
    yrig_role* r;
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);

    /* eyelink: a bare word, a quoted string, back to the same hash */
    r = ROLE(&g_q, "eye");
    SO_OK("eye", "clock", "bracket");
    CHECK_I(r->eye.clock, YRIG_CLOCK_BRACKET);
    SO_OK("eye", "clock", " \"sdk\" ");
    CHECK_I(r->eye.clock, YRIG_CLOCK_SDK);
    SO_REFUSE("eye", "clock", "fast", YRIG_ERR_FORMAT, "the profile in memory: roles.eye.options.clock: must be \"bracket\" or \"sdk\"");
    SO_REFUSE("eye", "clock", "\"sdk", YRIG_ERR_FORMAT, "roles.eye.options.clock: column");
    SO_REFUSE("eye", "tcp", "true", YRIG_ERR_FORMAT, "roles.eye.options.tcp: family eyelink has no tcp");
    SO_REFUSE("eye", "max_width_s", "2", YRIG_ERR_FORMAT, "roles.eye.options.max_width_s");
    SO_OK("eye", "max_width_s", "null");
    CHECK_I(r->eye.max_width_ns, -1);
    SO_OK("eye", "max_width_s", "null");   /* not there: nothing to remove */
    SO_OK("eye", "max_width_s", "0.002");
    CHECK_I(r->eye.max_width_ns, 2000000);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK_S(h1, h0);

    /* pupil_neon and pupil_core; the first option of a role with none */
    r = ROLE(&g_q, "neon");
    SO_OK("neon", "tcp", "false");
    CHECK(!r->eye.tcp);
    SO_REFUSE("neon", "tcp", "yes", YRIG_ERR_FORMAT, "roles.neon.options.tcp: must be true or false");
    SO_REFUSE("neon", "clock", "sdk", YRIG_ERR_FORMAT, "family pupil_neon has no clock");
    SO_OK("neon", "tcp", "true");
    r = ROLE(&g_q, "core");
    SO_OK("core", "max_width_s", "0.01");
    CHECK_I(r->eye.max_width_ns, 10000000);
    SO_OK("core", "max_width_s", "null");
    CHECK_I(r->eye.max_width_ns, -1);
    /* null removes, but only a name the family has, as the reader */
    SO_REFUSE("core", "tcp", "null", YRIG_ERR_FORMAT, "the profile in memory: roles.core.options.tcp: family pupil_core has no tcp");
    SO_REFUSE("neon", "clock", "null", YRIG_ERR_FORMAT, "roles.neon.options.clock: family pupil_neon has no clock");
    SO_REFUSE("core", "bogus", "null", YRIG_ERR_FORMAT, "the profile in memory: roles.core.options: unknown key \"bogus\"");
    SO_REFUSE("core", "bogus", "1", YRIG_ERR_FORMAT, "roles.core.options: unknown key \"bogus\"");
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK_S(h1, h0);

    /* dpx: each option, and the reader's cross-checks */
    r = ROLE(&g_q, "vpixx");
    SO_OK("vpixx", "model", "PROPixx controller");
    CHECK_S(r->dpx.model, "PROPixx controller");
    SO_REFUSE("vpixx", "model", "PROPixx", YRIG_ERR_FORMAT, "roles.vpixx.options.model: must be DATAPixx");
    SO_OK("vpixx", "model", "null");
    CHECK_S(r->dpx.model, "");
    SO_OK("vpixx", "din", "{\"box\": 1, \"sync\": 2, \"active_low\": 0}");
    CHECK(r->dpx.din_set && r->dpx.box_bits == 1 && r->dpx.sync_bits == 2 && r->dpx.active_low == 0);
    SO_REFUSE("vpixx", "din", "{\"box\": 3, \"sync\": 2, \"active_low\": 0}", YRIG_ERR_FORMAT, "roles.vpixx.options.din: box and sync share a bit");
    SO_REFUSE("vpixx", "din", "{\"box\": 1, \"sync\": 2}", YRIG_ERR_FORMAT, "roles.vpixx.options.din.active_low");
    SO_REFUSE("vpixx", "din", "{\"box\": 1", YRIG_ERR_FORMAT, "roles.vpixx.options.din: column");
    SO_REFUSE("vpixx", "din", "{\"box\": 1, \"sync\": 2, \"active_low\": 0, \"x\": 1}", YRIG_ERR_FORMAT, "unknown key \"x\"");
    SO_OK("vpixx", "pixel_mode", "b");
    CHECK_I(r->dpx.pixel_mode, YRIG_PIXEL_B);
    SO_REFUSE("vpixx", "pixel_mode", "rg", YRIG_ERR_FORMAT, "roles.vpixx.options.pixel_mode: must be \"off\"");
    SO_OK("vpixx", "rear", "false");
    SO_OK("vpixx", "ceiling", "null");
    SO_OK("vpixx", "debounce", "false");
    CHECK(!r->dpx.rear && !r->dpx.ceiling && !r->dpx.debounce);
    SO_REFUSE("vpixx", "rear", "1", YRIG_ERR_FORMAT, "roles.vpixx.options.rear: must be true or false");
    SO_OK("vpixx", "buttons", "{\"16\": \"blue\"}");
    CHECK(r->n_buttons == 1 && strcmp(r->buttons[0].code, "16") == 0 && strcmp(r->buttons[0].name, "blue") == 0);
    SO_REFUSE("vpixx", "buttons", "{\"17\": \"x\"}", YRIG_ERR_FORMAT, "a dpx button code is a DIN bit + 1, 1 to 16");
    SO_REFUSE("vpixx", "baud", "9600", YRIG_ERR_FORMAT, "family dpx has no baud");
    SO_REFUSE("vpixx", "colour", "red", YRIG_ERR_FORMAT, "roles.vpixx.options: unknown key \"colour\"");
    /* what the setters left reads back the same */
    n = yrig_write(&g_q, t, sizeof t);
    CHECK(n > 0 && n < sizeof t);
    CHECK_I(yrig_parse(&g_so, t, n, NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_so, "vpixx");
    CHECK(r->dpx.pixel_mode == YRIG_PIXEL_B && r->dpx.din_set && r->dpx.sync_bits == 2 && r->n_buttons == 1 && !r->dpx.model[0]);

    /* the arguments */
    SO_REFUSE("nope", "tcp", "true", YRIG_ERR_MISSING, "no role \"nope\"");
    SO_REFUSE("neon", "a b", "true", YRIG_ERR_ARG, "is not an option name");
    SO_REFUSE("neon", "", "true", YRIG_ERR_ARG, "is not an option name");
    CHECK_I(yrig_set_option(NULL, "neon", "tcp", "true", g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_set_option(&g_q, "neon", "tcp", NULL, NULL, 0), YRIG_ERR_ARG);
    CHECK_I(yrig_set_option(&g_q, "neon", "tcp", "maybe", NULL, 0), YRIG_ERR_FORMAT);
    {   /* too large: a format error naming the field, not out of memory */
        size_t big = YRIG_MAX_BYTES, i;
        char* v = (char*)malloc(big + 2);
        CHECK(v != NULL);
        if (v) {
            memset(v, 'a', big + 1);
            v[big + 1] = '\0';
            SO_REFUSE("vpixx", "model", v, YRIG_ERR_FORMAT, "roles.vpixx.options.model: larger than 1048576 bytes, a profile's limit");
            v[0] = '"';
            v[big] = '"';
            SO_REFUSE("vpixx", "model", v, YRIG_ERR_FORMAT, "roles.vpixx.options.model: larger than 1048576 bytes");
            v[big] = '\0';   /* at the limit: its own check refuses it */
            SO_REFUSE("vpixx", "model", v + 1, YRIG_ERR_FORMAT, "roles.vpixx.options.model: must be DATAPixx");
            /* at the limit, more JSON values than the check's arena holds */
            v[0] = '[';
            for (i = 1; i + 1 < big; i += 2) { v[i] = '1'; v[i + 1] = ','; }
            v[big - 2] = '1';   /* "...,11]": exactly big bytes */
            v[big - 1] = ']';
            v[big] = '\0';
            CHECK(strlen(v) == big);
            SO_REFUSE("vpixx", "din", v, YRIG_ERR_FORMAT, "roles.vpixx.options.din: too large to check (16 MB of parsed JSON)");
            free(v);
        }
    }

    /* a key edited in memory stays edited: yrig_eye_desc() still sees it */
    r = ROLE(&g_q, "neon");
    strcpy(r->key, "pupil_neon:other.lab:8080");
    SO_OK("neon", "tcp", "false");
    CHECK_S(r->eye.host, "neon-phone.lab");
    CHECK_S(r->key, "pupil_neon:other.lab:8080");

    /* the ysp/box.h families' options too */
    CHECK_I(yrig_bind(&g_q, "resp", YBOX_XID, "serial:0403:6001:FT4ABC12:"), YRIG_OK);
    SO_OK("resp", "baud", "115200");
    CHECK_I(ROLE(&g_q, "resp")->baud, 115200);
    SO_OK("resp", "ftdi_latency_s", "0.002");
    CHECK_I(ROLE(&g_q, "resp")->ftdi_latency_ns, 2000000);
    SO_REFUSE("resp", "latched", "true", YRIG_ERR_FORMAT, "roles.resp.options.latched: only an mmbts can be latched");
    SO_REFUSE("resp", "baud", "0", YRIG_ERR_FORMAT, "roles.resp.options.baud");
    printf("  yrig_set_option() (v0.7.0): ok\n");
}

/* ------------------------------ the mouse and the webcam (v0.8.0) */

/* The canonical bytes of a profile with a mouse and a webcam role. */
static const char MOUSECAM[] =
    "{\n"
    "  \"format\": \"ysp-rig 1\",\n"
    "  \"rig\": \"desk\",\n"
    "  \"roles\": {\n"
    "    \"cam\": {\n"
    "      \"bounds\": {\n"
    "        \"date\": \"2026-12-14T09:00:00Z\",\n"
    "        \"hi_s\": 0.09,\n"
    "        \"lo_s\": 0.03,\n"
    "        \"n\": 60,\n"
    "        \"sha256\": \"" A64 "\"\n"
    "      },\n"
    "      \"family\": \"webcam\",\n"
    "      \"key\": \"webcam:HD Pro Webcam C920: HD Pro/1\",\n"
    "      \"options\": {\n"
    "        \"camera_size\": [1280, 720],\n"
    "        \"cpus\": [2, 5, 64],\n"
    "        \"threads\": 3,\n"
    "        \"workers\": 1\n"
    "      }\n"
    "    },\n"
    "    \"emu\": {\n"
    "      \"family\": \"mouse\",\n"
    "      \"key\": \"mouse:\"\n"
    "    },\n"
    "    \"eye\": {\n"
    "      \"family\": \"eyelink\",\n"
    "      \"key\": \"eyelink:100.1.1.1\"\n"
    "    }\n"
    "  },\n"
    "  \"view\": {\n"
    "    \"distance_mm\": 570,\n"
    "    \"width_mm\": 518.4,\n"
    "    \"width_px\": 1920\n"
    "  },\n"
    "  \"written\": \"2026-12-14T10:00:00Z\"\n"
    "}\n";

#define MC_REFUSE(find, repl, says) refuse_in(__LINE__, MOUSECAM, find, repl, YRIG_ERR_FORMAT, says)
#define MC_TAKES(find, repl) refuse_in(__LINE__, MOUSECAM, find, repl, YRIG_OK, "")
#define MC_CAMKEY "\"key\": \"webcam:HD Pro Webcam C920: HD Pro/1\""
#define MC_CAMOPT "\"camera_size\": [1280, 720],"
#define MC_EMUKEY "\"key\": \"mouse:\""

static bool cpu_in(const yrig_role* r, int c) { return (r->eye.cpus[c / 64] >> (c % 64)) & 1u; }

static void check_mouse_webcam(void) {
    static char t[8192], t2[8192];
    char h0[65], h1[65], sha[65];
    yrig_role* r;
    ydev_desc d;
    yin_source s;
    size_t n;
    int k, nset;
    CHECK_S(yrig_family_name(YRIG_FAMILY_MOUSE), "mouse");
    CHECK_S(yrig_family_name(YRIG_FAMILY_WEBCAM), "webcam");
    CHECK_I(yrig_family_id("mouse"), YRIG_FAMILY_MOUSE);
    CHECK_I(yrig_family_id("webcam"), YRIG_FAMILY_WEBCAM);
    CHECK_I(yrig_family_id("raw_mouse"), 0);

    /* read, every field, written back to the same bytes */
    CHECK_I(yrig_parse(&g_q, MOUSECAM, strlen(MOUSECAM), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "emu");
    CHECK_I(r->family_id, YRIG_FAMILY_MOUSE);
    CHECK(r->eye.host[0] == '\0' && r->eye.port == 0 && r->eye.serial[0] == '\0' && r->eye.camera[0] == '\0');
    CHECK(r->eye.max_width_ns == -1 && r->pulse_ns == -1 && r->eye.cam_w == 0 && r->eye.threads == 0);
    r = ROLE(&g_q, "cam");
    CHECK_I(r->family_id, YRIG_FAMILY_WEBCAM);
    CHECK_S(r->eye.camera, "HD Pro Webcam C920: HD Pro/1");   /* ':' and '/' are the name's */
    CHECK(r->eye.host[0] == '\0' && r->eye.port == 0 && r->eye.serial[0] == '\0');
    CHECK(r->eye.cam_w == 1280 && r->eye.cam_h == 720 && r->eye.threads == 3 && r->eye.workers == 1);
    for (k = 0, nset = 0; k <= 1023; k++) nset += cpu_in(r, k);
    CHECK(nset == 3 && cpu_in(r, 2) && cpu_in(r, 5) && cpu_in(r, 64));
    CHECK(r->bounds.set && r->bounds.lo_ns == 30000000 && r->bounds.hi_ns == 90000000);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n == strlen(MOUSECAM) && memcmp(g_buf, MOUSECAM, n) == 0);
    sha_hex(MOUSECAM, strlen(MOUSECAM), sha);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);
    CHECK_S(h0, sha);
    /* a hand edit's spelling: the CPUs in any order, one hash */
    CHECK(subst(t, MOUSECAM, "\"cpus\": [2, 5, 64]", "\"cpus\": [64, 2, 5]"));
    CHECK(subst(t2, t, MC_EMUKEY "\n", MC_EMUKEY ", \"options\": {}\n"));
    CHECK_I(yrig_parse(&g_p, t2, strlen(t2), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    CHECK_S(h1, h0);
    MC_TAKES(MC_CAMKEY, "\"key\": \"webcam:\"");   /* the first camera the program finds */
    CHECK_S(ROLE(&g_q, "cam")->eye.camera, "");
    MC_TAKES("\"cpus\": [2, 5, 64]", "\"cpus\": [0, 1023]");
    MC_TAKES(MC_CAMOPT, "\"camera_size\": [16, 8192],");
    MC_TAKES("\"workers\": 1", "\"workers\": 2");
    MC_TAKES("\"threads\": 3", "\"threads\": 64");
    {   /* a 127-byte name, the longest */
        static char k127[200];
        strcpy(k127, "\"key\": \"webcam:");
        memset(k127 + strlen(k127), 'c', 127);
        strcpy(k127 + strlen("\"key\": \"webcam:") + 127, "\"");
        MC_TAKES(MC_CAMKEY, k127);
        CHECK_I((int)strlen(ROLE(&g_q, "cam")->eye.camera), 127);
        strcpy(k127 + strlen("\"key\": \"webcam:") + 127, "c\"");
        MC_REFUSE(MC_CAMKEY, k127, "roles.cam.key: a webcam key is webcam: or webcam:<camera name>, the name 1 to 127 bytes");
    }

    /* the keys */
    MC_REFUSE(MC_EMUKEY, "\"key\": \"mouse:0\"", "roles.emu.key: a mouse key is mouse: (the emulation has no device to name)");
    MC_REFUSE(MC_EMUKEY, "\"key\": \"mouse:/x\"", "roles.emu.key: a mouse key is mouse:");
    MC_REFUSE(MC_EMUKEY, "\"key\": \"mouse\"", "roles.emu.key: a mouse key is mouse:");
    MC_REFUSE(MC_EMUKEY, "\"key\": \"webcam:\"", "roles.emu.key: a key that starts with webcam: needs the family webcam");
    MC_REFUSE(MC_CAMKEY, "\"key\": \"mouse:\"", "roles.cam.key: a key that starts with mouse: needs the family mouse");
    MC_REFUSE(MC_CAMKEY, "\"key\": \"webcam:a\\tb\"", "roles.cam.key: has a control character");
    MC_REFUSE(MC_CAMKEY, "\"key\": \"webcam:a\\u007fb\"", "roles.cam.key: has a control character");
    MC_REFUSE(MC_CAMKEY, "\"key\": \"cam0\"", "roles.cam.key: a webcam key is");
    MC_REFUSE("\"family\": \"mouse\"", "\"family\": \"line\"", "roles.emu.key: a key that starts with mouse: needs the family mouse");

    /* the options, each on its family only */
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"threads\": 2}", "roles.emu.options.threads: family mouse has no threads");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"clock\": \"sdk\"}", "roles.emu.options.clock: family mouse has no clock");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"max_width_s\": 0.001}", "roles.emu.options.max_width_s: family mouse has no max_width_s");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"buttons\": {}}", "roles.emu.options.buttons: family mouse has no buttons");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"baud\": 9600}", "roles.emu.options.baud: family mouse has no baud");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"rate_hz\": 500}", "roles.emu.options: unknown key \"rate_hz\"");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"tcp\": true,", "roles.cam.options.tcp: family webcam has no tcp");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"max_width_s\": 0.01,", "roles.cam.options.max_width_s: family webcam has no max_width_s");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"clock\": \"sdk\",", "roles.cam.options.clock: family webcam has no clock");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"model_dir\": \"/opt/m\",", "roles.cam.options: unknown key \"model_dir\"");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"buttons\": {},", "roles.cam.options.buttons: family webcam has no buttons");
    MC_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1\", \"options\": {\"camera_size\": [640, 480]}",
              "roles.eye.options.camera_size: family eyelink has no camera_size");
    MC_REFUSE("\"key\": \"eyelink:100.1.1.1\"", "\"key\": \"eyelink:100.1.1.1\", \"options\": {\"cpus\": [1]}",
              "roles.eye.options.cpus: family eyelink has no cpus");
    refuse_in(__LINE__, EYEDPX, "\"rear\": true", "\"rear\": true, \"workers\": 1", YRIG_ERR_FORMAT,
              "roles.vpixx.options.workers: family dpx has no workers");
    refuse_in(__LINE__, GOLDEN, "\"latched\": true", "\"latched\": true, \"threads\": 2", YRIG_ERR_FORMAT,
              "roles.mm.options.threads: family mmbts has no threads");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": [15, 720],", "roles.cam.options.camera_size: 15 is out of range (16 to 8192)");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": [1280, 8193],", "roles.cam.options.camera_size: 8193 is out of range");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": [1280],", "roles.cam.options.camera_size: must be [w, h], pixels");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": [1280, 720, 30],", "roles.cam.options.camera_size: must be [w, h]");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": [1280, 720.5],", "roles.cam.options.camera_size: must be [w, h]");
    MC_REFUSE(MC_CAMOPT, "\"camera_size\": \"1280x720\",", "roles.cam.options.camera_size: must be [w, h]");
    MC_REFUSE("\"threads\": 3", "\"threads\": 0", "roles.cam.options.threads: 0 is out of range");
    MC_REFUSE("\"threads\": 3", "\"threads\": 65", "roles.cam.options.threads: 65 is out of range");
    MC_REFUSE("\"workers\": 1", "\"workers\": 0", "roles.cam.options.workers: 0 is out of range");
    MC_REFUSE("\"workers\": 1", "\"workers\": 3", "roles.cam.options.workers: 3 is out of range");
    MC_REFUSE("\"workers\": 1", "\"workers\": true", "roles.cam.options.workers: must be an integer");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": []", "roles.cam.options.cpus: must be a list of CPU numbers, at least one");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": 2", "roles.cam.options.cpus: must be a list of CPU numbers");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": [2, \"5\"]", "roles.cam.options.cpus: must be a list of CPU numbers");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": [1024]", "roles.cam.options.cpus: 1024 is out of range (0 to 1023)");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": [-1]", "roles.cam.options.cpus: -1 is out of range");
    MC_REFUSE("\"cpus\": [2, 5, 64]", "\"cpus\": [2, 5, 2]", "roles.cam.options.cpus: CPU 2 is listed twice");
    /* no pulse, no output latency; no loopback at all for the emulation */
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"pulse_s\": 0.001", "roles.emu.pulse_s: family mouse has no pulse");
    MC_REFUSE(MC_CAMKEY, MC_CAMKEY ", \"pulse_s\": 0.001", "roles.cam.pulse_s: family webcam has no pulse");
    {
        static const char lat[] = ", \"latency\": {\"n\": 2, \"p5_s\": 0.001, \"median_s\": 0.001, \"p95_s\": 0.001, \"max_s\": 0.001, "
                                  "\"date\": \"2026-12-14T09:00:00Z\", \"sha256\": \"" B64 "\"}";
        static const char bnd[] = ", \"bounds\": {\"n\": 2, \"lo_s\": 0, \"hi_s\": 0.001, \"date\": \"2026-12-14T09:00:00Z\", "
                                  "\"sha256\": \"" B64 "\"}";
        strcpy(t, MC_EMUKEY);
        strcat(t, lat);
        MC_REFUSE(MC_EMUKEY, t, "roles.emu.latency: family mouse has no latency to measure");
        strcpy(t, MC_EMUKEY);
        strcat(t, bnd);
        MC_REFUSE(MC_EMUKEY, t, "roles.emu.bounds: family mouse is an emulation: no loopback measures it");
        strcpy(t, MC_CAMKEY);
        strcat(t, lat);
        MC_REFUSE(MC_CAMKEY, t, "roles.cam.latency: family webcam has no latency to measure");
        strcpy(t, "\"key\": \"eyelink:100.1.1.1\"");
        strcat(t, bnd);
        MC_TAKES("\"key\": \"eyelink:100.1.1.1\"", t);
    }

    /* ysp/device.h refuses them, naming ysp/eye.h */
    CHECK_I(yrig_parse(&g_q, MOUSECAM, strlen(MOUSECAM), NULL, g_err, sizeof g_err), YRIG_OK);
    memset(&d, 0, sizeof d);
    CHECK_I(yrig_desc(&g_q, "emu", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.emu is an eye tracker (mouse): open it with ysp/eye.h");
    CHECK_I(yrig_desc(&g_q, "cam", &d, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.cam is an eye tracker (webcam): open it with ysp/eye.h");

    /* the tier: never 1. The webcam's stamp is not a fitted device clock;
     * the mouse keeps its source's SIM */
    memset(&s, 0, sizeof s);
    s.kind = YIN_KIND_EYE;
    s.tier = YIN_TIER_2;
    ROLE(&g_q, "cam")->bounds.check = YRIG_CHECK_OK;
    s = yrig_source_role(&g_q, "cam", s);
    CHECK(s.tier == YIN_TIER_UNKNOWN && s.lo_ns == 0 && s.hi_ns == 0);
    s.tier = YIN_TIER_SIM;
    s.note = "sim";
    s = yrig_source_role(&g_q, "emu", s);
    CHECK(s.tier == YIN_TIER_SIM && strcmp(s.note, "sim") == 0);
    s.tier = YIN_TIER_2;   /* not the emulation's own: no claim kept */
    CHECK_I(yrig_source_role(&g_q, "emu", s).tier, YIN_TIER_UNKNOWN);
    s.tier = YIN_TIER_SIM;   /* SIM from another family's source is not kept */
    CHECK_I(yrig_source_role(&g_q, "cam", s).tier, YIN_TIER_UNKNOWN);
    CHECK_I(yrig_source_role(&g_q, "eye", s).tier, YIN_TIER_UNKNOWN);

    /* bind: the camera from the key; the webcam's options go with the family */
    yrig_init(&g_q, "r");
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "webcam:Cam A"), YRIG_OK);
    r = ROLE(&g_q, "x");
    CHECK_S(r->eye.camera, "Cam A");
    CHECK(r->eye.host[0] == '\0' && r->eye.port == 0 && r->eye.max_width_ns == -1);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "webcam:a\tb"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "mouse:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_MOUSE, "mouse:m"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_MOUSE, "webcam:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YBOX_LINE, "webcam:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM + 1, "webcam:"), YRIG_ERR_ARG);
    CHECK_S(r->key, "webcam:Cam A");   /* the refused binds changed nothing */
    r->eye.cam_w = 640;
    r->eye.cam_h = 480;
    r->eye.threads = 2;
    r->eye.workers = 2;
    r->eye.cpus[0] = 0x6;
    r->bounds.set = true;
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "webcam:Cam B"), YRIG_OK);   /* another camera of the machine: kept */
    CHECK(r->eye.cam_w == 640 && r->eye.threads == 2 && r->eye.workers == 2 && r->eye.cpus[0] == 0x6 && !r->bounds.set);
    CHECK_S(r->eye.camera, "Cam B");
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    CHECK(ROLE(&g_p, "x")->eye.cam_h == 480 && ROLE(&g_p, "x")->eye.cpus[0] == 0x6);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_MOUSE, "mouse:"), YRIG_OK);
    CHECK(r->eye.camera[0] == '\0' && r->eye.cam_w == 0 && r->eye.cam_h == 0 && r->eye.threads == 0 && r->eye.workers == 0 &&
          r->eye.cpus[0] == 0);
    CHECK_S(r->family, "mouse");
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_p, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "webcam:"), YRIG_OK);
    r->eye.cpus[15] = (uint64_t)1 << 63;   /* CPU 1023 */
    r->eye.workers = 1;
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.2"), YRIG_OK);
    CHECK(r->eye.cpus[15] == 0 && r->eye.workers == 0 && r->eye.camera[0] == '\0');
    /* from a box with a pulse and buttons to the mouse: they go */
    CHECK_I(yrig_bind(&g_q, "b", YBOX_XID, "serial:0403:6001:FT2:"), YRIG_OK);
    ROLE(&g_q, "b")->pulse_ns = 2000000;
    ROLE(&g_q, "b")->n_buttons = 1;
    strcpy(ROLE(&g_q, "b")->buttons[0].code, "1");
    strcpy(ROLE(&g_q, "b")->buttons[0].name, "left");
    CHECK_I(yrig_bind(&g_q, "b", YRIG_FAMILY_MOUSE, "mouse:"), YRIG_OK);
    CHECK(ROLE(&g_q, "b")->pulse_ns == -1 && ROLE(&g_q, "b")->n_buttons == 0);
    /* in memory, a value the format cannot hold: the read-back refuses it */
    CHECK_I(yrig_bind(&g_q, "x", YRIG_FAMILY_WEBCAM, "webcam:"), YRIG_OK);
    r = ROLE(&g_q, "x");
    r->eye.cam_w = 640;   /* the height unset */
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    r->eye.cam_h = 480;
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    r->eye.workers = 3;
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    r->eye.workers = 0;
    ROLE(&g_q, "b")->eye.threads = 2;   /* on the mouse */
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    ROLE(&g_q, "b")->eye.threads = 0;
    ROLE(&g_q, "b")->bounds.set = true;   /* the mouse has none */
    CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
    ROLE(&g_q, "b")->bounds.set = false;
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);

    /* yrig_set_option() on the new options */
    CHECK_I(yrig_parse(&g_q, MOUSECAM, strlen(MOUSECAM), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "cam");
    SO_OK("cam", "camera_size", "[640, 480]");
    CHECK(r->eye.cam_w == 640 && r->eye.cam_h == 480);
    SO_REFUSE("cam", "camera_size", "[640]", YRIG_ERR_FORMAT, "the profile in memory: roles.cam.options.camera_size: must be [w, h]");
    SO_OK("cam", "camera_size", "null");
    CHECK(r->eye.cam_w == 0 && r->eye.cam_h == 0);
    SO_OK("cam", "workers", "2");
    CHECK_I(r->eye.workers, 2);
    SO_OK("cam", "threads", "null");
    CHECK_I(r->eye.threads, 0);
    SO_OK("cam", "cpus", "[7, 3]");
    CHECK(r->eye.cpus[0] == 0x88 && r->eye.cpus[1] == 0);
    SO_REFUSE("cam", "cpus", "[3, 3]", YRIG_ERR_FORMAT, "roles.cam.options.cpus: CPU 3 is listed twice");
    SO_REFUSE("emu", "threads", "2", YRIG_ERR_FORMAT, "roles.emu.options.threads: family mouse has no threads");
    SO_REFUSE("emu", "cpus", "null", YRIG_ERR_FORMAT, "roles.emu.options.cpus: family mouse has no cpus");
    n = yrig_write(&g_q, t, sizeof t);
    CHECK(n > 0 && n < sizeof t && strstr(t, "\"cpus\": [3, 7]") && strstr(t, "\"workers\": 2") && !strstr(t, "camera_size") &&
          !strstr(t, "threads"));

    /* damage: each edit refused with a message, or canonical and stable */
    k = damage(MOUSECAM, strlen(MOUSECAM));
    printf("  damage: 20000 edits of a profile with a mouse and a webcam, %d still valid\n", k);
    printf("  the mouse and the webcam (v0.8.0): ok\n");
}

/* The glue of the mouse and the webcam: yrig_eye_desc() and
 * yrig_eye_cam_desc(). */
static void check_glue_mouse_webcam(void) {
    yeye_desc e;
    yeye_cam_desc c;
    yrig_role* r;
    CHECK_I(yrig_parse(&g_q, MOUSECAM, strlen(MOUSECAM), NULL, g_err, sizeof g_err), YRIG_OK);
    /* the mouse: backend and role; no address; the knobs are the caller's */
    memset(&e, 0, sizeof e);
    e.address = "100.1.1.1";   /* left from a tracker's desc */
    e.port = 9;
    e.max_width_ns = 7;
    e.clock = YEYE_CLOCK_SDK;
    e.neon_tcp = true;
    e.serial = "S";
    e.device = 4;
    CHECK_I(yrig_eye_desc(&g_q, "emu", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK(e.backend == YEYE_BACKEND_MOUSE && e.address == NULL && e.port == 0 && e.clock == YEYE_CLOCK_BRACKET && !e.neon_tcp &&
          e.serial == NULL && e.max_width_ns == 7 && e.device == 4 && e.mouse == NULL && e.cam == NULL);
    CHECK_S(e.role, "emu");
    /* the webcam */
    memset(&e, 0, sizeof e);
    e.address = "x";
    CHECK_I(yrig_eye_desc(&g_q, "cam", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK(e.backend == YEYE_BACKEND_WEBCAM && e.address == NULL && e.port == 0 && e.serial == NULL && e.cam == NULL);
    CHECK_S(e.role, "cam");
    /* its camera edited into the key in memory: refused until bound */
    r = ROLE(&g_q, "cam");
    strcpy(r->key, "webcam:Other");
    CHECK_I(yrig_eye_desc(&g_q, "cam", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.cam.key: changed in memory since the load or the bind");
    strcpy(r->key, "webcam:a\tb");
    CHECK_I(yrig_eye_desc(&g_q, "cam", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "is not a webcam key");
    CHECK_I(yrig_bind(&g_q, "cam", YRIG_FAMILY_WEBCAM, "webcam:Other"), YRIG_OK);
    CHECK_I(yrig_eye_desc(&g_q, "cam", &e, g_err, sizeof g_err), YRIG_OK);
    CHECK_S(r->eye.camera, "Other");
    strcpy(ROLE(&g_q, "emu")->key, "mouse:x");
    CHECK_I(yrig_eye_desc(&g_q, "emu", &e, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.emu.key: \"mouse:x\" is not a mouse key");
    CHECK(yrig_eye_key(YRIG_FAMILY_MOUSE, "mouse:", NULL, NULL, NULL));
    CHECK(!yrig_eye_key(YRIG_FAMILY_MOUSE, "mouse:x", NULL, NULL, NULL));
    CHECK(yrig_eye_key(YRIG_FAMILY_WEBCAM, "webcam:Cam: 1/2", NULL, NULL, NULL));
    CHECK(!yrig_eye_key(YRIG_FAMILY_WEBCAM, "mouse:", NULL, NULL, NULL));
    CHECK_I(yrig_parse(&g_q, MOUSECAM, strlen(MOUSECAM), NULL, g_err, sizeof g_err), YRIG_OK);

    /* the camera's desc: the rig's fields, the method's left */
    memset(&c, 0, sizeof c);
    c.model_dir = "/opt/models";
    c.settle_ns = 5;
    c.lambda = 2.0f;
    c.image_mode = true;
    c.ppd = 1.0f;
    CHECK_I(yrig_eye_cam_desc(&g_q, "cam", &c, g_err, sizeof g_err), YRIG_OK);
    CHECK(c.max_w == 1280 && c.max_h == 720 && c.threads == 3 && c.workers == 1);
    CHECK(c.cpus[0] == ((1u << 2) | (1u << 5)) && c.cpus[1] == 1u && c.cpus[2] == 0);
    CHECK(fabs((double)c.ppd - yrig_ppd(&g_q)) < 1e-4 && c.ppd > 36.0f && c.ppd < 37.0f);
    CHECK(strcmp(c.model_dir, "/opt/models") == 0 && c.settle_ns == 5 && c.lambda == 2.0f && c.image_mode);
    /* nothing stated: every field the caller's */
    CHECK_I(yrig_bind(&g_q, "cam2", YRIG_FAMILY_WEBCAM, "webcam:"), YRIG_OK);
    g_q.view.set = false;
    memset(&c, 0, sizeof c);
    c.max_w = 640;
    c.max_h = 480;
    c.threads = 4;
    c.workers = 2;
    c.cpus[3] = 9;
    c.ppd = 20.0f;
    CHECK_I(yrig_eye_cam_desc(&g_q, "cam2", &c, g_err, sizeof g_err), YRIG_OK);
    CHECK(c.max_w == 640 && c.max_h == 480 && c.threads == 4 && c.workers == 2 && c.cpus[3] == 9 && c.cpus[0] == 0 && c.ppd == 20.0f);
    /* the CPU set replaces the caller's whole */
    CHECK_I(yrig_eye_cam_desc(&g_q, "cam", &c, g_err, sizeof g_err), YRIG_OK);
    CHECK(c.cpus[3] == 0 && c.cpus[1] == 1u && c.ppd == 20.0f);
    /* refusals */
    CHECK_I(yrig_eye_cam_desc(&g_q, "emu", &c, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.emu is family mouse: yrig_eye_cam_desc() takes a webcam role");
    CHECK_I(yrig_eye_cam_desc(&g_q, "eye", &c, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.eye is family eyelink: yrig_eye_cam_desc() takes a webcam role");
    CHECK_I(yrig_eye_cam_desc(&g_q, "nobody", &c, g_err, sizeof g_err), YRIG_ERR_MISSING);
    CHECK_I(yrig_eye_cam_desc(&g_q, "cam", NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_eye_cam_desc(NULL, "cam", &c, NULL, 0), YRIG_ERR_ARG);
    (void)yrig_add(&g_q, "unbound");
    CHECK_I(yrig_eye_cam_desc(&g_q, "unbound", &c, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.unbound: no device is bound");
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_eye_cam_desc(&g_q, "vpixx", &c, g_err, sizeof g_err), YRIG_ERR_FORMAT);
    CHECK_HAS(g_err, "roles.vpixx is family dpx, not one of ysp/eye.h's");
    printf("  the glue of the mouse and the webcam (v0.8.0): ok\n");
}

/* v0.9.0: an eyelink role's edf option. false is written; true is the
 * default and is not, so a profile without it keeps v0.8.0's bytes. */
static void check_edf(void) {
    static char t[8192], w[8192];
    char h0[65], h1[65], h2[65];
    yrig_role* r;
    yeye_desc e0, e1;
    size_t n;
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(!ROLE(&g_q, "eye")->eye.edf_off);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);
    memset(&e0, 0, sizeof e0);
    CHECK_I(yrig_eye_desc(&g_q, "eye", &e0, g_err, sizeof g_err), YRIG_OK);

    /* false: read, written in its canonical place, a hash of its own */
    CHECK(subst(t, EYEDPX, "\"clock\": \"sdk\",\n", "\"clock\": \"sdk\",\n        \"edf\": false,\n"));
    CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "eye");
    CHECK(r->eye.edf_off);
    n = yrig_write(&g_q, w, sizeof w);
    CHECK_I(n, strlen(t));
    CHECK_S(w, t);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK(strcmp(h1, h0) != 0);
    /* not a desc field: the desc is the one without it */
    memset(&e1, 0, sizeof e1);
    CHECK_I(yrig_eye_desc(&g_q, "eye", &e1, g_err, sizeof g_err), YRIG_OK);
    CHECK(e1.backend == e0.backend && e1.clock == e0.clock && e1.max_width_ns == e0.max_width_ns && !e1.neon_tcp);

    /* true is the default: v0.8.0's bytes and hash */
    CHECK(subst(t, EYEDPX, "\"clock\": \"sdk\",\n", "\"clock\": \"sdk\",\n        \"edf\": true,\n"));
    CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(!ROLE(&g_q, "eye")->eye.edf_off);
    n = yrig_write(&g_q, w, sizeof w);
    CHECK_I(n, strlen(EYEDPX));
    CHECK_S(w, EYEDPX);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h0);

    /* refused by field: another type, and every other family */
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"edf\": 0,", "roles.eye.options.edf: must be true or false");
    ED_REFUSE("\"clock\": \"sdk\",", "\"clock\": \"sdk\", \"edf\": \"false\",", "roles.eye.options.edf: must be true or false");
    ED_REFUSE("\"tcp\": true", "\"tcp\": true, \"edf\": false", "roles.neon.options.edf: family pupil_neon has no edf");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[::1]:50020\", \"options\": {\"edf\": true}",
              "roles.core.options.edf: family pupil_core has no edf");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"edf\": false", "roles.vpixx.options.edf: family dpx has no edf");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"edf\": false}", "roles.emu.options.edf: family mouse has no edf");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"edf\": false,", "roles.cam.options.edf: family webcam has no edf");

    /* yrig_set_option(): false, true, null, and the hashes */
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "eye");
    SO_OK("eye", "edf", "false");
    CHECK(r->eye.edf_off);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    SO_OK("eye", "edf", "true");
    CHECK(!r->eye.edf_off);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h0);
    SO_OK("eye", "edf", "false");
    SO_OK("eye", "edf", "null");
    CHECK(!r->eye.edf_off);
    SO_OK("eye", "edf", "false");
    SO_REFUSE("eye", "edf", "off", YRIG_ERR_FORMAT, "the profile in memory: roles.eye.options.edf: must be true or false");
    SO_REFUSE("neon", "edf", "false", YRIG_ERR_FORMAT, "roles.neon.options.edf: family pupil_neon has no edf");
    SO_REFUSE("vpixx", "edf", "null", YRIG_ERR_FORMAT, "roles.vpixx.options.edf: family dpx has no edf");
    CHECK(r->eye.edf_off);

    /* a bind: kept on another tracker of the family, dropped off it */
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.2"), YRIG_OK);
    CHECK(r->eye.edf_off);
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_core:127.0.0.1:50020"), YRIG_OK);
    CHECK(!r->eye.edf_off);
    CHECK(yrig_write(&g_q, w, sizeof w) > 0);
    /* set in memory on another family: the read-back refuses the write */
    ROLE(&g_q, "neon")->eye.edf_off = true;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    ROLE(&g_q, "neon")->eye.edf_off = false;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    printf("  the edf option (v0.9.0): ok\n");
}

/* v0.11.0: the lists commands (eyelink, pupil_core) and restore
 * (eyelink), as ysp/eye.h's desc.commands and desc.eyelink_restore take them. */
#define LS_CMDS "\"commands\": [\"calibration_type = HV5\", \"sample_rate = 500\"],\n"
#define LS_RS "\"restore\": [\"sample_rate\", \"screen_pixel_coords\"]\n"
#define LS_REFUSE(cmds, says) ED_REFUSE("\"max_width_s\": 0.002\n", "\"max_width_s\": 0.002, \"commands\": " cmds "\n", says)
#define LS_RS_REFUSE(names, says) ED_REFUSE("\"max_width_s\": 0.002\n", "\"max_width_s\": 0.002, \"restore\": " names "\n", says)
/* n JSON strings of len bytes each, "a..a" ("b..b", ...), as a list */
static const char* ls_list(char* buf, int n, int len) {
    char* p = buf;
    int i, k;
    *p++ = '[';
    for (i = 0; i < n; i++) {
        if (i) { *p++ = ','; *p++ = ' '; }
        *p++ = '"';
        for (k = 0; k < len; k++) *p++ = (char)('a' + i % 26);
        *p++ = '"';
    }
    *p++ = ']';
    *p = '\0';
    return buf;
}

static void check_lists(void) {
    static char t[16384], w[16384], l[8192], m[8192];
    char h0[65], h1[65], h2[65];
    yrig_role* r;
    yeye_desc d;
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);
    r = ROLE(&g_q, "eye");
    CHECK(r->eye.commands[0] == '\0' && r->eye.restore[0] == '\0');
    memset(&d, 0, sizeof d);
    d.commands = d.eyelink_restore = "stale";
    CHECK_I(yrig_eye_desc(&g_q, "eye", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.commands == NULL && d.eyelink_restore == NULL);

    /* read, written in their canonical place, a hash of their own */
    CHECK(subst(t, EYEDPX, "        \"max_width_s\": 0.002\n",
                "        " LS_CMDS "        \"max_width_s\": 0.002,\n        " LS_RS));
    CHECK(subst(w, t, "\"key\": \"pupil_core:[::1]:50020\"\n",
                "\"key\": \"pupil_core:[::1]:50020\",\n      \"options\": {\n        \"commands\": [\"C\"]\n      }\n"));
    strcpy(t, w);
    CHECK_I(yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "eye");
    CHECK_S(r->eye.commands, "calibration_type = HV5\nsample_rate = 500");
    CHECK_S(r->eye.restore, "sample_rate\nscreen_pixel_coords");
    CHECK_S(ROLE(&g_q, "core")->eye.commands, "C");
    CHECK_I(yrig_write(&g_q, w, sizeof w), strlen(t));
    CHECK_S(w, t);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK(strcmp(h1, h0) != 0);
    /* the glue: pointers into the profile, NULL off the roles that state none */
    memset(&d, 0, sizeof d);
    CHECK_I(yrig_eye_desc(&g_q, "eye", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.commands == r->eye.commands && d.eyelink_restore == r->eye.restore);
    CHECK_I(yrig_eye_desc(&g_q, "core", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.commands == ROLE(&g_q, "core")->eye.commands && d.eyelink_restore == NULL);
    CHECK_I(yrig_eye_desc(&g_q, "neon", &d, g_err, sizeof g_err), YRIG_OK);
    CHECK(d.commands == NULL && d.eyelink_restore == NULL);

    /* the limits ysp/eye.h's yeye_open() has: 16 of each; 240-byte
     * commands; 63-byte names; the buffers, 1023 and 511 bytes joined */
    ED_TAKES("\"max_width_s\": 0.002\n", "\"max_width_s\": 0.002, \"commands\": [\"x\", \"\\u00e9 = 1\"]\n");
    CHECK_S(ROLE(&g_q, "eye")->eye.commands, "x\n\xc3\xa9 = 1");
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %s\n", ls_list(l, 16, 10));
    ED_TAKES("\"max_width_s\": 0.002\n", m);
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %s\n", ls_list(l, 17, 1));
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.commands: at most 16 commands");
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %s\n", ls_list(l, 1, 240));
    ED_TAKES("\"max_width_s\": 0.002\n", m);
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %s\n", ls_list(l, 1, 241));
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.commands: [0] is not a command (1 to 240 bytes, no control character)");
    /* 4 of 240, 3 newlines, 1 more and 59: 1023 */
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %.*s, \"%059d\"]\n", (int)strlen(ls_list(l, 4, 240)) - 1, l, 0);
    ED_TAKES("\"max_width_s\": 0.002\n", m);
    CHECK_I(strlen(ROLE(&g_q, "eye")->eye.commands), 1023);
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"commands\": %.*s, \"%060d\"]\n", (int)strlen(ls_list(l, 4, 240)) - 1, l, 0);
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.commands: longer than 1023 bytes, one newline between each two");
    LS_REFUSE("\"C\"", "roles.eye.options.commands: must be a list of commands, at least one");
    LS_REFUSE("[]", "roles.eye.options.commands: must be a list of commands, at least one");
    LS_REFUSE("[\"a\", \"\"]", "roles.eye.options.commands: [1] is not a command");
    LS_REFUSE("[\"a\", 1]", "roles.eye.options.commands: [1] is not a command");
    LS_REFUSE("[[\"a\"]]", "roles.eye.options.commands: [0] is not a command");
    LS_REFUSE("[\"a\\tb\"]", "roles.eye.options.commands: [0] is not a command");
    LS_REFUSE("[\"a\\nb\"]", "roles.eye.options.commands: [0] is not a command");
    LS_REFUSE("[\"a\\u007f\"]", "roles.eye.options.commands: [0] is not a command");
    LS_RS_REFUSE("[\"sample rate\"]", "roles.eye.options.restore: [0] is not a variable's name (1 to 63 of A-Z a-z 0-9 _)");
    LS_RS_REFUSE("[\"ok\", \"sample-rate\"]", "roles.eye.options.restore: [1] is not a variable's name");
    LS_RS_REFUSE("[\"\"]", "roles.eye.options.restore: [0] is not a variable's name");
    LS_RS_REFUSE("{}", "roles.eye.options.restore: must be a list of variable names, at least one");
    LS_RS_REFUSE("[]", "roles.eye.options.restore: must be a list of variable names, at least one");
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"restore\": %s\n", ls_list(l, 1, 63));
    ED_TAKES("\"max_width_s\": 0.002\n", m);
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"restore\": %s\n", ls_list(l, 1, 64));
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.restore: [0] is not a variable's name");
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"restore\": %s\n", ls_list(l, 17, 1));
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.restore: at most 16 names");
    /* 8 of 63 and 7 newlines: 511 */
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"restore\": %s\n", ls_list(l, 8, 63));
    ED_TAKES("\"max_width_s\": 0.002\n", m);
    CHECK_I(strlen(ROLE(&g_q, "eye")->eye.restore), 511);
    snprintf(m, sizeof m, "\"max_width_s\": 0.002, \"restore\": %.*s, \"x\"]\n", (int)strlen(ls_list(l, 8, 63)) - 1, l);
    ED_REFUSE("\"max_width_s\": 0.002\n", m, "roles.eye.options.restore: longer than 511 bytes, one newline between each two");
    /* the families */
    ED_REFUSE("\"tcp\": true", "\"tcp\": true, \"commands\": [\"x\"]", "roles.neon.options.commands: family pupil_neon has no commands");
    ED_REFUSE("\"key\": \"pupil_core:[::1]:50020\"", "\"key\": \"pupil_core:[::1]:50020\", \"options\": {\"restore\": [\"x\"]}",
              "roles.core.options.restore: family pupil_core has no restore");
    ED_REFUSE("\"rear\": true", "\"rear\": true, \"commands\": [\"x\"]", "roles.vpixx.options.commands: family dpx has no commands");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"commands\": [\"x\"]}", "roles.emu.options.commands: family mouse has no commands");
    MC_REFUSE(MC_EMUKEY, MC_EMUKEY ", \"options\": {\"restore\": [\"x\"]}", "roles.emu.options.restore: family mouse has no restore");
    MC_REFUSE(MC_CAMOPT, MC_CAMOPT " \"commands\": [\"x\"],", "roles.cam.options.commands: family webcam has no commands");

    /* yrig_set_option(): a list, null, a bare word, and the hashes */
    CHECK_I(yrig_parse(&g_q, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
    r = ROLE(&g_q, "eye");
    SO_OK("eye", "commands", "[\"calibration_type = HV5\", \"sample_rate = 500\"]");
    SO_OK("eye", "restore", "[\"sample_rate\", \"screen_pixel_coords\"]");
    SO_OK("core", "commands", "[\"C\"]");
    CHECK_S(r->eye.commands, "calibration_type = HV5\nsample_rate = 500");
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    SO_OK("eye", "restore", "null");
    CHECK(r->eye.restore[0] == '\0');
    SO_REFUSE("eye", "commands", "C", YRIG_ERR_FORMAT, "roles.eye.options.commands: must be a list of commands, at least one");
    SO_REFUSE("eye", "restore", "[\"a b\"]", YRIG_ERR_FORMAT, "roles.eye.options.restore: [0] is not a variable's name");
    SO_REFUSE("core", "restore", "[\"x\"]", YRIG_ERR_FORMAT, "roles.core.options.restore: family pupil_core has no restore");
    SO_REFUSE("neon", "commands", "[\"x\"]", YRIG_ERR_FORMAT, "roles.neon.options.commands: family pupil_neon has no commands");
    CHECK_S(r->eye.commands, "calibration_type = HV5\nsample_rate = 500");
    SO_OK("eye", "restore", "[\"sample_rate\"]");

    /* in memory: empty lines are none, as ysp/eye.h reads them; a list the
     * reader refuses fails the read-back */
    strcpy(r->eye.commands, "\na\n\nb\n");
    CHECK(yrig_write(&g_q, w, sizeof w) > 0);
    CHECK(strstr(w, "\"commands\": [\"a\", \"b\"]") != NULL);
    strcpy(r->eye.restore, "bad name");
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    strcpy(r->eye.restore, "sample_rate");
    ROLE(&g_q, "neon")->eye.commands[0] = 'x';
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    ROLE(&g_q, "neon")->eye.commands[0] = '\0';
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);

    /* a bind: kept on another tracker of the family; commands dropped at
     * another family, restore off eyelink */
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.2"), YRIG_OK);
    CHECK_S(r->eye.commands, "\na\n\nb\n");
    CHECK_S(r->eye.restore, "sample_rate");
    CHECK_I(yrig_bind(&g_q, "core", YRIG_FAMILY_PUPIL_CORE, "pupil_core:127.0.0.1:50020"), YRIG_OK);
    CHECK_S(ROLE(&g_q, "core")->eye.commands, "C");
    CHECK_I(yrig_bind(&g_q, "core", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.3"), YRIG_OK);
    CHECK(ROLE(&g_q, "core")->eye.commands[0] == '\0');
    CHECK_I(yrig_bind(&g_q, "eye", YRIG_FAMILY_PUPIL_CORE, "pupil_core:127.0.0.1:50021"), YRIG_OK);
    CHECK(r->eye.commands[0] == '\0' && r->eye.restore[0] == '\0');
    CHECK(yrig_write(&g_q, w, sizeof w) > 0);
    printf("  the commands and restore lists (v0.11.0): ok\n");
}

/* ------------------------- keys and quotes (v0.10.1) */

/* s as the inside of a JSON string */
static void json_str(char* out, const char* s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { *out++ = '\\'; *out++ = (char)c; }
        else if (c < 0x20 || c == 0x7F) out += sprintf(out, "\\u%04x", c);
        else *out++ = (char)c;
    }
    *out = '\0';
}

/* One role of family fam with key: the load and yrig_bind() agree, with
 * want; a key taken reads back the same after a bind, a write and a
 * load; a key refused at the load gets a message with says. */
static void key_case(int line, int fam, const char* key, bool want, const char* says) {
    static char t[2048], k[1024];
    const char* fname = yrig_family_name(fam);
    int rl, rb;
    size_t n;
    json_str(k, key);
    snprintf(t, sizeof t,
             "{\"format\": \"ysp-rig 1\", \"rig\": \"q\", \"roles\": {\"r\": {\"family\": \"%s\", \"key\": \"%s\"}}, "
             "\"written\": \"2026-12-16T10:00:00Z\"}",
             fname, k);
    g_err[0] = '\0';
    rl = yrig_parse(&g_q, t, strlen(t), NULL, g_err, sizeof g_err);
    yrig_init(&g_p, "q");
    rb = yrig_bind(&g_p, "r", fam, key);
    g_checks++;
    if ((rl == YRIG_OK) != want || (rb == YRIG_OK) != want || (!want && rb != YRIG_ERR_ARG)) {
        fprintf(stderr, "rigfile_test: FAIL at line %d: %s key '%s': load %d '%s', bind %d (want %s)\n", line, fname, key, rl, g_err, rb,
                want ? "taken" : "refused");
        g_failures++;
        return;
    }
    if (!want) {
        CHECK_HAS(g_err, "roles.r.key: ");
        CHECK_HAS(g_err, says);
        return;
    }
    CHECK_S(ROLE(&g_q, "r")->key, key);
    CHECK_S(ROLE(&g_p, "r")->key, key);
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    CHECK(n > 0 && yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
    CHECK_S(ROLE(&g_q, "r")->key, key);
    CHECK_I(ROLE(&g_q, "r")->family_id, fam);
    if (fam == YRIG_FAMILY_WEBCAM) {
        CHECK_S(ROLE(&g_p, "r")->eye.camera, key + 7);   /* as it is: no decoding */
        CHECK_S(ROLE(&g_q, "r")->eye.camera, key + 7);
    }
}
#define KEY_TAKEN(fam, key) key_case(__LINE__, (fam), (key), true, "")
#define KEY_REFUSED(fam, key, says) key_case(__LINE__, (fam), (key), false, (says))

static void check_key_quotes(void) {
    int f;
    /* every ysp/box.h family: ysp/device.h compares decoded fields and
     * opens a port: name as it is; no query, no command line */
    for (f = 1; f <= YBOX_FAMILY_LAST; f++) {
        KEY_TAKEN(f, "serial:0403:6001:FT4ABC12:");
        KEY_TAKEN(f, "serial:0403:6001:it's:");
        KEY_TAKEN(f, "serial:0403:6001:it%27s:");
        KEY_TAKEN(f, "port:/dev/serial/by-id/usb-Bob's_Board-if00");
        KEY_TAKEN(f, "serial:0403:6001:a%0Ab:");   /* device.h's escape of a control byte */
        KEY_TAKEN(f, "serial:0403:6001:say \"hi\":");
        KEY_REFUSED(f, "serial:0403:6001:a\nb:", "has a control character");
        KEY_REFUSED(f, "serial:0403:6001:a\x7f:", "has a control character");
    }
    /* dpx: the serial compared as text */
    KEY_TAKEN(YRIG_FAMILY_DPX, "dpx:DP3-123456");
    KEY_TAKEN(YRIG_FAMILY_DPX, "dpx:DP3'123456");
    KEY_TAKEN(YRIG_FAMILY_DPX, "dpx:DP3%27123456");
    KEY_REFUSED(YRIG_FAMILY_DPX, "dpx:DP3\t1", "has a control character");
    /* webcam: the camera name compared as text */
    KEY_TAKEN(YRIG_FAMILY_WEBCAM, "webcam:USB Camera/2: HD");
    KEY_TAKEN(YRIG_FAMILY_WEBCAM, "webcam:Bob's Camera");
    KEY_TAKEN(YRIG_FAMILY_WEBCAM, "webcam:Bob%27s Camera");
    KEY_REFUSED(YRIG_FAMILY_WEBCAM, "webcam:a\tb", "has a control character");
    KEY_TAKEN(YRIG_FAMILY_WEBCAM, "webcam:Cam\xc3\xa9ra");
    /* invalid UTF-8: no JSON text holds it, so the load cannot take it */
    yrig_init(&g_p, "q");
    CHECK_I(yrig_bind(&g_p, "r", YBOX_XID, "serial:0403:6001:\xdb:"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_p, "r", YRIG_FAMILY_WEBCAM, "webcam:\xc3"), YRIG_ERR_ARG);
    CHECK_I(yrig_bind(&g_p, "r", YRIG_FAMILY_DPX, "dpx:\xed\xa0\x80"), YRIG_ERR_ARG);   /* a surrogate */
    /* the grammar of the tracker keys has no ' and no % */
    KEY_TAKEN(YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1");
    KEY_REFUSED(YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1'", "an eyelink key is eyelink:<IPv4 address>");
    KEY_REFUSED(YRIG_FAMILY_EYELINK, "eyelink:100.1.1.%27", "an eyelink key is eyelink:<IPv4 address>");
    KEY_TAKEN(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:neon-phone.lab:8080/MOD-1");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:bob's-phone:8080", "a pupil_neon key is pupil_neon:<host>:<port>");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:bob%27s-phone:8080", "a pupil_neon key is pupil_neon:<host>:<port>");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:phone:8080/MOD'1", "a pupil_neon key is pupil_neon:<host>:<port>");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:phone:8080/MOD%271", "a pupil_neon key is pupil_neon:<host>:<port>");
    KEY_TAKEN(YRIG_FAMILY_PUPIL_CORE, "pupil_core:[::1]:50020");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_CORE, "pupil_core:bob's-pc:50020", "a pupil_core key is pupil_core:<host>:<port>");
    KEY_REFUSED(YRIG_FAMILY_PUPIL_CORE, "pupil_core:bob%27s-pc:50020", "a pupil_core key is pupil_core:<host>:<port>");
    KEY_TAKEN(YRIG_FAMILY_MOUSE, "mouse:");
    KEY_REFUSED(YRIG_FAMILY_MOUSE, "mouse:'", "a mouse key is mouse:");
    KEY_REFUSED(YRIG_FAMILY_MOUSE, "mouse:%27", "a mouse key is mouse:");
    /* lsl: ysp/net.h's rule (check_lsl() has the rest) */
    KEY_TAKEN(YRIG_FAMILY_LSL, "lsl:EEG:EEG:abc:host");
    KEY_TAKEN(YRIG_FAMILY_LSL, "lsl:o'brien");
    KEY_TAKEN(YRIG_FAMILY_LSL, "lsl:o%27brien");
    KEY_REFUSED(YRIG_FAMILY_LSL, "lsl:o'brien \"x\"", "an lsl key is lsl:");
    KEY_REFUSED(YRIG_FAMILY_LSL, "lsl:%27%22", "an lsl key is lsl:");
    KEY_REFUSED(YRIG_FAMILY_LSL, "lsl:a\tb", "has a control character");
    /* a bound profile loads: max_width_s goes at a bind to the mouse or
     * the webcam, which refuse it; it stays across the trackers */
    {
        static const int to[3] = { YRIG_FAMILY_MOUSE, YRIG_FAMILY_WEBCAM, YRIG_FAMILY_PUPIL_CORE };
        static const char* const tk[3] = { "mouse:", "webcam:", "pupil_core:h:1" };
        size_t n;
        for (f = 0; f < 3; f++) {
            CHECK_I(yrig_parse(&g_p, EYEDPX, strlen(EYEDPX), NULL, g_err, sizeof g_err), YRIG_OK);
            CHECK_I(yrig_bind(&g_p, "eye", to[f], tk[f]), YRIG_OK);
            CHECK_I(ROLE(&g_p, "eye")->eye.max_width_ns, f == 2 ? 2000000 : -1);
            n = yrig_write(&g_p, g_buf, sizeof g_buf);
            CHECK(n > 0 && yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err) == YRIG_OK);
        }
    }
    printf("  keys and quotes, the load and yrig_bind() (v0.10.1): ok\n");
}


/* ------------------------------------------------- the eye adapter (v0.12.0) */

/* The canonical bytes: an EyeLink role read by two eye signals (one eye
 * each), the mouse emulation by one of both eyes, a raw mouse beside them. */
static const char EYESIG[] =
    "{\n"
    "  \"format\": \"ysp-rig 1\",\n"
    "  \"rig\": \"eyes\",\n"
    "  \"roles\": {\n"
    "    \"emu\": {\n"
    "      \"family\": \"mouse\",\n"
    "      \"key\": \"mouse:\"\n"
    "    },\n"
    "    \"resp\": {\n"
    "      \"family\": \"xid\",\n"
    "      \"key\": \"serial:0403:6001:XID001:\"\n"
    "    },\n"
    "    \"tracker\": {\n"
    "      \"family\": \"eyelink\",\n"
    "      \"key\": \"eyelink:100.1.1.1\"\n"
    "    }\n"
    "  },\n"
    "  \"signals\": {\n"
    "    \"desk\": {\n"
    "      \"adapter\": \"eye\",\n"
    "      \"eye\": \"both\",\n"
    "      \"role\": \"emu\",\n"
    "      \"units\": \"display_px\"\n"
    "    },\n"
    "    \"gaze\": {\n"
    "      \"adapter\": \"eye\",\n"
    "      \"eye\": \"left\",\n"
    "      \"late_s\": 0.006,\n"
    "      \"role\": \"tracker\",\n"
    "      \"units\": \"display_px\"\n"
    "    },\n"
    "    \"hand\": {\n"
    "      \"adapter\": \"raw_mouse\",\n"
    "      \"per_count\": 0.25,\n"
    "      \"units\": \"display_px\"\n"
    "    },\n"
    "    \"right\": {\n"
    "      \"adapter\": \"eye\",\n"
    "      \"eye\": \"right\",\n"
    "      \"role\": \"tracker\",\n"
    "      \"units\": \"device\"\n"
    "    }\n"
    "  },\n"
    "  \"written\": \"2026-12-16T10:00:00Z\"\n"
    "}\n";

#define ES_REFUSE(find, repl, says) refuse_in(__LINE__, EYESIG, find, repl, YRIG_ERR_FORMAT, says)
#define ES_TAKES(find, repl) refuse_in(__LINE__, EYESIG, find, repl, YRIG_OK, "")
#define ES_GAZE "\"eye\": \"left\",\n      \"late_s\": 0.006,\n      \"role\": \"tracker\",\n      \"units\": \"display_px\"\n"

static void check_eye_signals(void) {
    static char t[1 << 14];
    char h0[65], h1[65], sha[65];
    yrig_signal* s;
    size_t n;
    int i;
    CHECK_S(yrig_eye_name(YRIG_EYE_LEFT), "left");
    CHECK_S(yrig_eye_name(YRIG_EYE_RIGHT), "right");
    CHECK_S(yrig_eye_name(YRIG_EYE_BOTH), "both");
    CHECK_S(yrig_eye_name(0), "");
    CHECK_S(yrig_eye_name(4), "");
    CHECK_S(yrig_eye_name(-1), "");
    /* read, every field, and written back to the same bytes */
    CHECK_I(yrig_parse(&g_q, EYESIG, strlen(EYESIG), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(g_q.n_signals, 4);
    s = yrig_find_signal(&g_q, "gaze");
    CHECK(s && s->adapter == YRIG_ADAPTER_EYE && s->eye == YRIG_EYE_LEFT && s->units == YRIG_UNITS_DISPLAY_PX && s->late_ns == 6000000);
    CHECK(s && strcmp(s->role, "tracker") == 0 && s->device == YRIG_DEVICE_ANY && !s->bounded);
    CHECK(s && s->per_count[0] == 1.0 && s->per_count[1] == 1.0);
    s = yrig_find_signal(&g_q, "desk");
    CHECK(s && s->eye == YRIG_EYE_BOTH && strcmp(s->role, "emu") == 0 && s->late_ns == -1);
    s = yrig_find_signal(&g_q, "right");
    CHECK(s && s->eye == YRIG_EYE_RIGHT && s->units == YRIG_UNITS_DEVICE);
    s = yrig_find_signal(&g_q, "hand");
    CHECK(s && s->adapter == YRIG_ADAPTER_RAW_MOUSE && s->role[0] == '\0' && s->eye == 0);
    n = yrig_write(&g_q, g_buf, sizeof g_buf);
    CHECK(n == strlen(EYESIG) && memcmp(g_buf, EYESIG, n) == 0);
    sha_hex(EYESIG, strlen(EYESIG), sha);
    CHECK_I(yrig_hash(&g_q, h0), YRIG_OK);
    CHECK_S(h0, sha);
    /* built in memory: the same bytes */
    {
        yrig_role* r;
        yrig_init(&g_p, "eyes");
        snprintf(g_p.written, sizeof g_p.written, "2026-12-16T10:00:00Z");
        CHECK_I(yrig_bind(&g_p, "tracker", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1"), YRIG_OK);
        CHECK_I(yrig_bind(&g_p, "emu", YRIG_FAMILY_MOUSE, "mouse:"), YRIG_OK);
        CHECK_I(yrig_bind(&g_p, "resp", YBOX_XID, "serial:0403:6001:XID001:"), YRIG_OK);
        r = yrig_find(&g_p, "resp");
        CHECK(r != NULL);
        s = yrig_add_signal(&g_p, "gaze");
        if (s) {
            s->adapter = YRIG_ADAPTER_EYE;
            s->units = YRIG_UNITS_DISPLAY_PX;
            snprintf(s->role, sizeof s->role, "tracker");
            s->eye = YRIG_EYE_LEFT;
            s->late_ns = 6000000;
        }
        s = yrig_add_signal(&g_p, "right");
        if (s) {
            s->adapter = YRIG_ADAPTER_EYE;
            s->units = YRIG_UNITS_DEVICE;
            snprintf(s->role, sizeof s->role, "tracker");
            s->eye = YRIG_EYE_RIGHT;
        }
        s = yrig_add_signal(&g_p, "hand");
        if (s) {
            s->adapter = YRIG_ADAPTER_RAW_MOUSE;
            s->units = YRIG_UNITS_DISPLAY_PX;
            s->per_count[0] = s->per_count[1] = 0.25;
        }
        s = yrig_add_signal(&g_p, "desk");
        if (s) {
            s->adapter = YRIG_ADAPTER_EYE;
            s->units = YRIG_UNITS_DISPLAY_PX;
            snprintf(s->role, sizeof s->role, "emu");
            s->eye = YRIG_EYE_BOTH;
        }
        CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
        CHECK_S(h1, h0);
    }
    /* a hand edit's spelling and key order: one hash */
    CHECK(subst(t, EYESIG, ES_GAZE, "\"units\": \"display_px\", \"role\": \"tracker\", \"late_s\": 6e-3, \"eye\": \"left\"\n"));
    CHECK_I(yrig_parse(&g_p, t, strlen(t), NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    CHECK_S(h1, h0);
    /* the refusals, each naming the field */
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"units\": \"display_px\"", "signals.gaze.role: is missing");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": \"nobody\",\n      \"units\": \"display_px\"",
              "signals.gaze.role: must name a role of roles bound to an eye tracker");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": \"resp\",\n      \"units\": \"display_px\"",
              "signals.gaze.role: must name a role of roles bound to an eye tracker");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": \"Tracker\",\n      \"units\": \"display_px\"",
              "signals.gaze.role: must name a role");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": \"bad name\",\n      \"units\": \"display_px\"",
              "signals.gaze.role: is not a role name");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": \"\",\n      \"units\": \"display_px\"",
              "signals.gaze.role: must be 1 to 31 bytes");
    ES_REFUSE("\"role\": \"tracker\",\n      \"units\": \"display_px\"", "\"role\": [\"tracker\"],\n      \"units\": \"display_px\"",
              "signals.gaze.role: must be a string");
    ES_REFUSE("\"eye\": \"left\",\n", "", "signals.gaze.eye: is missing");
    ES_REFUSE("\"eye\": \"left\"", "\"eye\": \"cyclops\"", "signals.gaze.eye: must be left, right or both");
    ES_REFUSE("\"eye\": \"left\"", "\"eye\": \"Left\"", "signals.gaze.eye: must be left, right or both");
    ES_REFUSE("\"eye\": \"left\"", "\"eye\": 0", "signals.gaze.eye: must be left, right or both");
    ES_REFUSE("\"eye\": \"left\"", "\"eye\": \"\"", "signals.gaze.eye: must be left, right or both");
    ES_REFUSE(ES_GAZE, "\"eye\": \"left\", \"role\": \"tracker\", \"units\": \"display_cm\"\n",
              "signals.gaze.units: must be display_px or device for the eye adapter");
    ES_REFUSE(ES_GAZE, "\"eye\": \"left\", \"role\": \"tracker\", \"units\": \"display_deg\"\n", "signals.gaze.units: must be display_px or device");
    ES_REFUSE(ES_GAZE, "\"eye\": \"left\", \"role\": \"tracker\", \"units\": \"workspace_cm\"\n", "signals.gaze.units: must be display_px or device");
    ES_REFUSE(ES_GAZE, "\"eye\": \"left\", \"role\": \"tracker\", \"units\": \"pixels\"\n", "signals.gaze.units: must be display_px, display_cm");
    ES_TAKES(ES_GAZE, "\"eye\": \"left\", \"role\": \"tracker\", \"units\": \"device\"\n");
    /* the raw mouse's fields on an eye signal, and the eye's on a raw mouse */
    ES_REFUSE(ES_GAZE, ES_GAZE ", \"per_count\": 1\n", "signals.gaze.per_count: is for the raw_mouse adapter only");
    ES_REFUSE(ES_GAZE, ES_GAZE ", \"bounds\": {\"lo\": [0, 0], \"hi\": [1, 1]}\n", "signals.gaze.bounds: is for the raw_mouse adapter only");
    ES_REFUSE(ES_GAZE, ES_GAZE ", \"device\": \"any\"\n", "signals.gaze.device: is for the raw_mouse adapter only");
    ES_REFUSE(ES_GAZE, ES_GAZE ", \"device\": \"click\"\n", "signals.gaze.device: is for the raw_mouse adapter only");
    ES_REFUSE("\"per_count\": 0.25,", "\"per_count\": 0.25, \"role\": \"emu\",", "signals.hand.role: is for the eye adapter only");
    ES_REFUSE("\"per_count\": 0.25,", "\"per_count\": 0.25, \"eye\": \"left\",", "signals.hand.eye: is for the eye adapter only");
    ES_REFUSE("\"eye\": \"left\",", "\"eye\": \"left\", \"gain\": 1,", "signals.gaze: unknown key \"gain\"");
    ES_REFUSE("\"late_s\": 0.006", "\"late_s\": 1.5", "signals.gaze.late_s: 1.5 is out of range");
    ES_TAKES("\"late_s\": 0.006", "\"late_s\": 1");
    ES_REFUSE("\"adapter\": \"eye\",\n      \"eye\": \"left\"", "\"adapter\": \"eyes\",\n      \"eye\": \"left\"",
              "signals.gaze.adapter: must be \"raw_mouse\" or \"eye\"");
    /* a webcam and the Pupil trackers are eye trackers too; an lsl stream
     * and a VPixx device are not */
    ES_TAKES("\"family\": \"eyelink\",\n      \"key\": \"eyelink:100.1.1.1\"", "\"family\": \"pupil_core\",\n      \"key\": \"pupil_core:127.0.0.1:50020\"");
    ES_TAKES("\"family\": \"eyelink\",\n      \"key\": \"eyelink:100.1.1.1\"", "\"family\": \"pupil_neon\",\n      \"key\": \"pupil_neon:neon.local:8080\"");
    ES_TAKES("\"family\": \"eyelink\",\n      \"key\": \"eyelink:100.1.1.1\"", "\"family\": \"webcam\",\n      \"key\": \"webcam:\"");
    ES_REFUSE("\"family\": \"eyelink\",\n      \"key\": \"eyelink:100.1.1.1\"", "\"family\": \"dpx\",\n      \"key\": \"dpx:\"",
              "signals.gaze.role: must name a role of roles bound to an eye tracker");
    ES_REFUSE("\"family\": \"eyelink\",\n      \"key\": \"eyelink:100.1.1.1\"", "\"family\": \"lsl\",\n      \"key\": \"lsl:a:b:c:d\"",
              "signals.gaze.role: must name a role");
    /* a raw mouse of device any beside eye signals: the any rule counts
     * raw mice only */
    CHECK_I(yrig_parse(&g_q, EYESIG, strlen(EYESIG), NULL, g_err, sizeof g_err), YRIG_OK);
    /* the binding keeps the reference whole: a bind to another eye family
     * goes, to a box is refused and changes nothing; a role an eye signal
     * reads is not removed */
    CHECK_I(yrig_bind(&g_q, "tracker", YRIG_FAMILY_PUPIL_CORE, "pupil_core:127.0.0.1:50020"), YRIG_OK);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK_I(yrig_bind(&g_q, "tracker", YBOX_XID, "serial:0403:6001:XID002:"), YRIG_ERR_FORMAT);
    CHECK_S(yrig_find(&g_q, "tracker")->family, "pupil_core");
    CHECK_I(yrig_bind(&g_q, "tracker", YRIG_FAMILY_DPX, "dpx:"), YRIG_ERR_FORMAT);
    CHECK_I(yrig_bind(&g_q, "tracker", YRIG_FAMILY_LSL, "lsl:a:b:c:d"), YRIG_ERR_FORMAT);
    CHECK_I(yrig_bind(&g_q, "emu", YBOX_XID, "serial:0403:6001:XID002:"), YRIG_ERR_FORMAT);
    CHECK_I(yrig_bind(&g_q, "resp", YRIG_FAMILY_MOUSE, "mouse:"), YRIG_OK);   /* no signal reads it */
    CHECK_I(yrig_bind(&g_q, "resp", YBOX_XID, "serial:0403:6001:XID001:"), YRIG_OK);
    CHECK(!yrig_remove(&g_q, "tracker"));
    CHECK(!yrig_remove(&g_q, "emu"));
    CHECK_I(g_q.n_roles, 3);
    CHECK(yrig_remove_signal(&g_q, "gaze"));
    CHECK(!yrig_remove(&g_q, "tracker"));   /* "right" reads it still */
    CHECK(yrig_remove_signal(&g_q, "right"));
    CHECK(yrig_remove(&g_q, "tracker"));
    CHECK_I(yrig_bind(&g_q, "emu", YRIG_FAMILY_WEBCAM, "webcam:"), YRIG_OK);
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    CHECK(yrig_remove_signal(&g_q, "desk"));
    CHECK_I(yrig_bind(&g_q, "emu", YBOX_XID, "serial:0403:6001:XID002:"), YRIG_OK);
    CHECK(yrig_remove(&g_q, "emu"));
    CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    /* values in memory that the format cannot hold: no bytes or no hash */
    CHECK_I(yrig_parse(&g_q, EYESIG, strlen(EYESIG), NULL, g_err, sizeof g_err), YRIG_OK);
    s = yrig_find_signal(&g_q, "gaze");
    if (s) {
        s->eye = 0;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->eye = 4;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->eye = YRIG_EYE_LEFT;
        s->role[0] = '\0';
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        snprintf(s->role, sizeof s->role, "resp");               /* not an eye tracker */
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) > 0);
        CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
        snprintf(s->role, sizeof s->role, "gone");               /* no such role */
        CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
        snprintf(s->role, sizeof s->role, "tracker");
        s->bounded = true;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->bounded = false;
        s->device = YRIG_DEVICE_CLICK;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->device = YRIG_DEVICE_ANY;
        s->units = YRIG_UNITS_DISPLAY_CM;                       /* written, refused on read-back */
        CHECK_I(yrig_hash(&g_q, h1), YRIG_ERR_FORMAT);
        s->units = YRIG_UNITS_DISPLAY_PX;
        CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
        CHECK_S(h1, h0);
    }
    s = yrig_find_signal(&g_q, "hand");
    if (s) {
        snprintf(s->role, sizeof s->role, "emu");
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->role[0] = '\0';
        s->eye = YRIG_EYE_LEFT;
        CHECK(yrig_write(&g_q, g_buf, sizeof g_buf) == 0);
        s->eye = 0;
        CHECK_I(yrig_hash(&g_q, h1), YRIG_OK);
    }
    /* the signals before the roles in the text: read in either order */
    {
        static const char swapped[] =
            "{\"signals\":{\"g\":{\"adapter\":\"eye\",\"eye\":\"right\",\"role\":\"t\",\"units\":\"display_px\"}},"
            "\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{\"t\":{\"family\":\"mouse\",\"key\":\"mouse:\"}}}";
        CHECK_I(yrig_parse(&g_q, swapped, strlen(swapped), NULL, g_err, sizeof g_err), YRIG_OK);
    }
    /* damage, as for the other blocks */
    i = damage(EYESIG, strlen(EYESIG));
    CHECK(i > 0);
    printf("  damage: 20000 edits of a profile with eye signals, %d still valid, each canonical and stable\n", i);
    printf("  the eye adapter (v0.12.0): ok\n");
}

/* ------------------------------------------- audio and monitor (v0.13.0) */

static const char AUDIO_BLOCK[] =
    "{\n"
    "  \"audio\": {\n"
    "    \"device\": \"ALC3246 Analog\"\n"
    "  },\n"
    "  \"display\": {\n";
static const char MONITOR_BLOCK[] =
    "  \"format\": \"ysp-rig 1\",\n"
    "  \"monitor\": {\n"
    "    \"bounds\": [-1920, 0, 1920, 1080],\n"
    "    \"name\": \"MD-2402 24\\\"\"\n"
    "  },\n"
    "  \"rig\": ";

static void check_outputs(void) {
    size_t n, n0;
    char h0[65], h1[65], h2[65], want[65], d256[257], n64[65];
    int32_t b[4] = { -1920, 0, 1920, 1080 };
    yrig_profile* keep = (yrig_profile*)malloc(sizeof *keep);
    CHECK(keep != NULL);
    if (!keep) return;
    /* GOLDEN has neither: its bytes and hash are v0.12.0's */
    build_golden(&g_p);
    CHECK(!g_p.audio.set && !g_p.monitor.set);
    n0 = yrig_write(&g_p, g_buf, sizeof g_buf);
    CHECK(n0 == sizeof GOLDEN - 1 && memcmp(g_buf, GOLDEN, n0) == 0);
    CHECK_I(yrig_hash(&g_p, h0), YRIG_OK);
    sha_hex(GOLDEN, sizeof GOLDEN - 1, want);
    CHECK_S(h0, want);
    /* the setters, then the canonical bytes: audio first, monitor after
     * format, bounds before name */
    CHECK_I(yrig_set_audio(&g_p, "ALC3246 Analog", g_err, sizeof g_err), YRIG_OK);
    CHECK(g_p.audio.set);
    CHECK_S(g_p.audio.device, "ALC3246 Analog");
    CHECK_I(yrig_set_monitor(&g_p, "MD-2402 24\"", b, g_err, sizeof g_err), YRIG_OK);
    CHECK(g_p.monitor.set && g_p.monitor.has_bounds && g_p.monitor.x == -1920 && g_p.monitor.y == 0 && g_p.monitor.w == 1920 &&
          g_p.monitor.h == 1080);
    CHECK_S(g_p.monitor.name, "MD-2402 24\"");
    n = yrig_write(&g_p, g_buf, sizeof g_buf);
    CHECK(n == n0 + strlen("  \"audio\": {\n    \"device\": \"ALC3246 Analog\"\n  },\n") + strlen(MONITOR_BLOCK) -
                   strlen("  \"format\": \"ysp-rig 1\",\n  \"rig\": "));
    CHECK(memcmp(g_buf, AUDIO_BLOCK, sizeof AUDIO_BLOCK - 1) == 0);
    CHECK(strstr(g_buf, MONITOR_BLOCK) != NULL);
    CHECK_I(yrig_hash(&g_p, h1), YRIG_OK);
    CHECK(strcmp(h1, h0) != 0);
    /* parse back: the same values, bytes and hash */
    CHECK_I(yrig_parse(&g_q, g_buf, n, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(g_q.audio.set && strcmp(g_q.audio.device, "ALC3246 Analog") == 0);
    CHECK(g_q.monitor.set && g_q.monitor.has_bounds && g_q.monitor.x == -1920 && g_q.monitor.w == 1920 && g_q.monitor.h == 1080 &&
          strcmp(g_q.monitor.name, "MD-2402 24\"") == 0);
    CHECK_I(yrig_hash(&g_q, h2), YRIG_OK);
    CHECK_S(h2, h1);
    {   /* damage, as for the other blocks */
        int ok = damage(g_buf, n);
        CHECK(ok > 0);
        printf("  damage: 20000 edits of a profile with audio and monitor, %d still valid, each canonical and stable\n", ok);
    }
    /* a name alone and bounds alone */
    {
        static const char t1[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},"
                                 "\"monitor\":{\"name\":\"DP-1\"}}";
        static const char t2[] = "{\"format\":\"ysp-rig 1\",\"rig\":\"r\",\"written\":\"2026-01-01T00:00:00Z\",\"roles\":{},"
                                 "\"monitor\":{\"bounds\":[0,0,1,1]}}";
        CHECK_I(yrig_parse(&g_q, t1, sizeof t1 - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK(g_q.monitor.set && !g_q.monitor.has_bounds && strcmp(g_q.monitor.name, "DP-1") == 0 && !g_q.audio.set);
        n = yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK(n > 0 && strstr(g_buf, "  \"monitor\": {\n    \"name\": \"DP-1\"\n  },\n") != NULL);
        CHECK(strstr(g_buf, "bounds") == NULL);
        CHECK_I(yrig_parse(&g_q, t2, sizeof t2 - 1, NULL, g_err, sizeof g_err), YRIG_OK);
        CHECK(g_q.monitor.set && g_q.monitor.has_bounds && !g_q.monitor.name[0] && g_q.monitor.w == 1 && g_q.monitor.h == 1);
        n = yrig_write(&g_q, g_buf, sizeof g_buf);
        CHECK(n > 0 && strstr(g_buf, "\"monitor\": {\n    \"bounds\": [0, 0, 1, 1]\n  },\n") != NULL);
        CHECK(strstr(g_buf, "\"name\"") == NULL);
    }
    /* refusals, by field */
    build_golden(&g_p);
    CHECK_I(yrig_set_audio(&g_p, "ALC3246 Analog", g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_set_monitor(&g_p, "MD-2402 24\"", b, g_err, sizeof g_err), YRIG_OK);
    yrig_write(&g_p, g_buf, sizeof g_buf);
    memset(d256, 'd', 256);
    d256[256] = '\0';
    memset(n64, 'n', 64);
    n64[64] = '\0';
    refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", "\"device\": \"\"", YRIG_ERR_FORMAT, "audio.device: must be 1 to 255 bytes");
    {
        static char t[400];
        snprintf(t, sizeof t, "\"device\": \"%s\"", d256);
        refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", t, YRIG_ERR_FORMAT, "audio.device: must be 1 to 255 bytes");
        t[strlen(t) - 2] = '"';
        t[strlen(t) - 1] = '\0';   /* 255 bytes */
        refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", t, YRIG_OK, "");
        snprintf(t, sizeof t, "\"name\": \"%s\"", n64);
        refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", t, YRIG_ERR_FORMAT, "monitor.name: must be 1 to 63 bytes");
        t[strlen(t) - 2] = '"';
        t[strlen(t) - 1] = '\0';   /* 63 bytes */
        refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", t, YRIG_OK, "");
    }
    refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", "\"device\": \"a\\tb\"", YRIG_ERR_FORMAT, "audio.device: has a control character");
    refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", "\"device\": 3", YRIG_ERR_FORMAT, "audio.device: must be a string");
    refuse_in(__LINE__, g_buf, "    \"device\": \"ALC3246 Analog\"\n", "", YRIG_ERR_FORMAT, "audio.device: is missing");
    refuse_in(__LINE__, g_buf, "\"device\": \"ALC3246 Analog\"", "\"device\": \"x\", \"rate\": 48000", YRIG_ERR_FORMAT,
              "audio: unknown key \"rate\"");
    refuse_in(__LINE__, g_buf, "\"audio\": {", "\"audio\": [], \"a2\": {", YRIG_ERR_FORMAT, "unknown key \"a2\"");
    refuse_in(__LINE__, g_buf, "  \"audio\": {\n    \"device\": \"ALC3246 Analog\"\n  },\n", "  \"audio\": \"x\",\n", YRIG_ERR_FORMAT,
              "audio: must be an object");
    refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", "\"name\": \"\"", YRIG_ERR_FORMAT, "monitor.name: must be 1 to 63 bytes");
    refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", "\"name\": \"a\\u0001\"", YRIG_ERR_FORMAT, "monitor.name: has a control character");
    refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", "\"name\": null", YRIG_ERR_FORMAT, "monitor.name: must be a string");
    refuse_in(__LINE__, g_buf, "\"name\": \"MD-2402 24\\\"\"", "\"name\": \"x\", \"id\": 1", YRIG_ERR_FORMAT, "monitor: unknown key \"id\"");
    refuse_in(__LINE__, g_buf, "  \"monitor\": {\n    \"bounds\": [-1920, 0, 1920, 1080],\n    \"name\": \"MD-2402 24\\\"\"\n  },\n",
              "  \"monitor\": {},\n", YRIG_ERR_FORMAT, "monitor: needs name, bounds or both");
    refuse_in(__LINE__, g_buf, "\"monitor\": {", "\"monitor\": 1, \"m2\": {", YRIG_ERR_FORMAT, "unknown key \"m2\"");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, 1080, 1]", YRIG_ERR_FORMAT, "monitor.bounds: must be [x, y, w, h]");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920]", YRIG_ERR_FORMAT, "monitor.bounds: must be [x, y, w, h]");
    refuse_in(__LINE__, g_buf, "[-1920, 0, 1920, 1080]", "{}", YRIG_ERR_FORMAT, "monitor.bounds: must be [x, y, w, h]");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, 1080.5]", YRIG_ERR_FORMAT, "monitor.bounds: must be [x, y, w, h], integers");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, \"1080\"]", YRIG_ERR_FORMAT, "monitor.bounds: must be [x, y, w, h], integers");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "0, 1080]", YRIG_ERR_FORMAT, "monitor.bounds: 0 is out of range");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, 0]", YRIG_ERR_FORMAT, "monitor.bounds: 0 is out of range");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, 1000000]", YRIG_OK, "");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1920, 1000001]", YRIG_ERR_FORMAT, "monitor.bounds: 1000001 is out of range");
    refuse_in(__LINE__, g_buf, "1920, 1080]", "1000001, 1080]", YRIG_ERR_FORMAT, "monitor.bounds: 1000001 is out of range");
    refuse_in(__LINE__, g_buf, "[-1920,", "[-1000000,", YRIG_OK, "");
    refuse_in(__LINE__, g_buf, "[-1920,", "[-1000001,", YRIG_ERR_FORMAT, "monitor.bounds: -1000001 is out of range");
    refuse_in(__LINE__, g_buf, "[-1920,", "[1000001,", YRIG_ERR_FORMAT, "monitor.bounds: 1000001 is out of range");
    refuse_in(__LINE__, g_buf, "[-1920, 0,", "[-1920, -1000001,", YRIG_ERR_FORMAT,
              "monitor.bounds: -1000001 is out of range");
    refuse_in(__LINE__, g_buf, "[-1920, 0,", "[-1920, 1000000,", YRIG_OK, "");
    /* the setters refuse what the load refuses and change nothing */
    *keep = g_p;
    CHECK_I(yrig_set_audio(&g_p, d256, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "audio.device: must be 1 to 255 bytes");
    CHECK_I(yrig_set_audio(&g_p, "a\nb", g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "audio.device: has a control character");
    CHECK_I(yrig_set_monitor(&g_p, n64, NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "monitor.name: must be 1 to 63 bytes");
    b[2] = 0;
    CHECK_I(yrig_set_monitor(&g_p, "x", b, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "monitor.bounds: 0 is out of range");
    b[2] = 1920;
    b[0] = -1000001;
    CHECK_I(yrig_set_monitor(&g_p, NULL, b, g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_HAS(g_err, "monitor.bounds: -1000001 is out of range");
    b[0] = -1920;
    CHECK(memcmp(keep, &g_p, sizeof *keep) == 0);
    CHECK_I(yrig_set_audio(NULL, "x", g_err, sizeof g_err), YRIG_ERR_ARG);
    CHECK_I(yrig_set_monitor(NULL, "x", NULL, g_err, sizeof g_err), YRIG_ERR_ARG);
    /* bounds only through the setter: the name goes */
    CHECK_I(yrig_set_monitor(&g_p, "", b, g_err, sizeof g_err), YRIG_OK);
    CHECK(g_p.monitor.set && g_p.monitor.has_bounds && !g_p.monitor.name[0]);
    CHECK_I(yrig_set_monitor(&g_p, "DP-1", NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(g_p.monitor.set && !g_p.monitor.has_bounds && g_p.monitor.w == 0 && strcmp(g_p.monitor.name, "DP-1") == 0);
    /* clear: back to v0.12.0's bytes and hash */
    CHECK_I(yrig_set_audio(&g_p, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_set_monitor(&g_p, NULL, NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(!g_p.audio.set && !g_p.monitor.set);
    CHECK_I(yrig_hash(&g_p, h2), YRIG_OK);
    CHECK_S(h2, h0);
    CHECK_I(yrig_set_audio(&g_p, "x", g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_set_audio(&g_p, "", g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_set_monitor(&g_p, "x", NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK_I(yrig_set_monitor(&g_p, "", NULL, g_err, sizeof g_err), YRIG_OK);
    CHECK(!g_p.audio.set && !g_p.monitor.set);
    /* a monitor in memory that the format cannot hold is not written or
     * hashed: the writer's bytes go through the reader */
    g_q = g_p;
    g_q.monitor.set = true;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    g_q.monitor.has_bounds = true;
    g_q.monitor.w = 0;
    g_q.monitor.h = 5;
    CHECK_I(yrig_hash(&g_q, h2), YRIG_ERR_FORMAT);
    free(keep);
    printf("  audio and monitor (v0.13.0): ok\n");
}

int main(void) {
    printf("ysp_rig %s (ysp_json %s, ysp_device %s)\n", yrig_version(), yjs_version(), ydev_version());
    CHECK_S(yrig_version(), YRIG_VERSION_STRING);
    check_sha();
    check_round_trip();
    check_refusals();
    check_edit();
    check_files();
    check_held();
    check_user_folder();
    check_binding();
    check_lsl();
    check_v04();
    check_damage();
    check_view();
    check_signals();
    check_eye_dpx();
    check_glue();
    check_set_option();
    check_mouse_webcam();
    check_glue_mouse_webcam();
    check_edf();
    check_key_quotes();
    check_lists();
    check_eye_signals();
    check_outputs();
    if (g_failures) {
        fprintf(stderr, "rigfile_test: %d of %d checks FAILED\n", g_failures, g_checks);
        return 1;
    }
    printf("rigfile_test: all %d checks passed\n", g_checks);
    return 0;
}
