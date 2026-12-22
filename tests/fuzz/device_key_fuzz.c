/* device_key_fuzz.c - fuzz target for ysp/device.h's match keys:
 * ydev_port_key() over any port fields and ydev_key_match() over any
 * pattern (a rig profile's key is the pattern, and a rig profile is
 * untrusted input). The input bytes:
 *   bytes 0 to 3    vid, pid (little-endian)
 *   byte 4          a buffer size for a second, short ydev_port_key()
 *   then            the serial number (64 bytes, a full one without a NUL
 *                   too: the key reads 63), the location (32), the rest a
 *                   pattern (cut at its first NUL)
 * Checks (a failed check aborts):
 *   - the key of any port fits YDEV_PORT_KEY_MAX and holds only bytes
 *     0x21 to 0x7E; a ':' in its first four fields is a separator
 *   - the key matches itself, "serial:", the key of its vid and pid with
 *     empty fields, and "serial:::<its serial field>"
 *   - the short buffer gets the same key or -1 and ""
 *   - a key that holds none of the escaped bytes is the plain key, with
 *     no escapes (old_key())
 *   - a port without a vid and pid: "port:" and its name, which
 *     the serial field's bytes give; -1 and "" without a name
 *   - ydev_key_match() on the pattern both ways and on itself returns,
 *     and a "serial:" or "port:" pattern matches itself
 *
 * Self-driven (gcc; on this kernel ASan needs setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/device_key_fuzz.c -o device_key_self -lm -lpthread && setarch -R ./device_key_self 1000000
 * N = 0 runs each seed once (ctest device_key_fuzz_seeds). libFuzzer:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/device_key_fuzz.c -o device_key_fuzz
 * Replay of files: -DYSP_FUZZ_REPLAY, the files as arguments.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL() do { fprintf(stderr, "device_key_fuzz: check failed at line %d\n", __LINE__); abort(); } while (0)

#define HEAD 5
#define SER  ((int)sizeof(((yser_port_info*)0)->serial_number))
#define LOC  ((int)sizeof(((yser_port_info*)0)->location))

static unsigned long long g_runs, g_escaped, g_cut, g_pat_hits;

/* The plain key, with no escapes, for a port without the bytes that
 * ydev_port_key() escapes. */
static void old_key(const yser_port_info* p, char* out, size_t cap) {
    snprintf(out, cap, "serial:%04X:%04X:%.*s:%.*s", (unsigned)p->vid, (unsigned)p->pid, SER - 1,
             p->serial_number, LOC - 1, p->location);
}

static int run_one(const uint8_t* d, size_t n) {
    yser_port_info p;
    char key[YDEV_PORT_KEY_MAX + 8], shortk[YDEV_PORT_KEY_MAX + 8], pat[YDEV_PORT_KEY_MAX + 32];
    char pattern[1024];
    size_t i, len, fields;
    int k, ks, cap, plain = 1;
    g_runs++;
    memset(&p, 0, sizeof p);
    if (n >= 4) { p.vid = (uint16_t)(d[0] | d[1] << 8); p.pid = (uint16_t)(d[2] | d[3] << 8); }
    cap = n > 4 ? d[4] : 0;
    cap = cap == 0 ? 1 : cap * 2;   /* 2 to 510: around every limit */
    for (i = 0; i < (size_t)SER && HEAD + i < n; i++) p.serial_number[i] = (char)d[HEAD + i];
    for (i = 0; i < (size_t)LOC && HEAD + SER + i < n; i++) p.location[i] = (char)d[HEAD + SER + i];
    len = 0;
    for (i = HEAD + SER + LOC; i < n && d[i] && len + 1 < sizeof pattern; i++) pattern[len++] = (char)d[i];
    pattern[len] = '\0';

    if (p.vid == 0 && p.pid == 0) {
        /* no USB identity, so the key is "port:" and the name; the
         * serial field's bytes stand in for a name */
        memcpy(p.name, p.serial_number, sizeof p.serial_number);
        memset(key, 'x', sizeof key);
        k = ydev_port_key(&p, key, YDEV_PORT_KEY_MAX);
        for (len = 0; len < sizeof p.name - 1 && p.name[len]; len++) {}
        if (len == 0) {
            if (k != -1 || key[0] != '\0') FAIL();
        } else {
            if (k != (int)(5 + len) || strncmp(key, "port:", 5) != 0 || memcmp(key + 5, p.name, len) != 0 || key[k])
                FAIL();
            if (!ydev_key_match(key, key) || ydev_key_match("serial:", key)) FAIL();
            ks = ydev_port_key(&p, shortk, (size_t)cap);
            if (ks >= 0 ? (ks != k || strcmp(shortk, key) != 0) : (shortk[0] != '\0' || k < cap)) FAIL();
        }
        if (ydev_key_match(pattern, key)) g_pat_hits++;
        (void)ydev_key_match(key, pattern);
        return 0;
    }
    memset(key, 'x', sizeof key);
    k = ydev_port_key(&p, key, YDEV_PORT_KEY_MAX);
    if (k < 17 || k > YDEV_PORT_KEY_MAX - 1 || key[k] != '\0' || (int)strlen(key) != k) FAIL();
    fields = 0;
    for (i = 0; i < (size_t)k; i++) {
        unsigned char c = (unsigned char)key[i];
        if (c < 0x21 || c > 0x7E) FAIL();
        if (c == ':') fields++;
    }
    /* four separators, and the location's own ':' (it keeps them) */
    for (i = 0; i < (size_t)LOC - 1 && p.location[i]; i++)
        if (p.location[i] == ':') fields--;
    if (fields != 4) FAIL();
    for (i = 0; i < (size_t)SER - 1 && p.serial_number[i]; i++) {
        unsigned char c = (unsigned char)p.serial_number[i];
        if (c == '%' || c == ':' || c <= 0x20 || c >= 0x7F) plain = 0;
    }
    for (i = 0; i < (size_t)LOC - 1 && p.location[i]; i++) {
        unsigned char c = (unsigned char)p.location[i];
        if (c == '%' || c <= 0x20 || c >= 0x7F) plain = 0;
    }
    if (plain) {
        char ok[YDEV_PORT_KEY_MAX];
        old_key(&p, ok, sizeof ok);
        if (strcmp(ok, key) != 0) FAIL();
    } else {
        g_escaped++;
    }
    if (!ydev_key_match(key, key)) FAIL();
    if (!ydev_key_match("serial:", key)) FAIL();
    snprintf(pat, sizeof pat, "serial:%04x:%04x::", (unsigned)p.vid, (unsigned)p.pid);
    if (!ydev_key_match(pat, key)) FAIL();
    {
        /* the serial field alone: decoded, it is the serial number */
        const char* s = key + 17;
        const char* e = strchr(s, ':');
        if (!e) FAIL();
        snprintf(pat, sizeof pat, "serial:::%.*s", (int)(e - s), s);
        if (!ydev_key_match(pat, key)) FAIL();
        if (e > s) {
            /* one more byte in the serial number: another device */
            snprintf(pat, sizeof pat, "serial:::%.*sQ", (int)(e - s), s);
            if (ydev_key_match(pat, key)) FAIL();
        }
    }

    memset(shortk, 'x', sizeof shortk);
    ks = ydev_port_key(&p, shortk, (size_t)cap);
    if (ks >= 0) {
        if (ks != k || strcmp(shortk, key) != 0 || ks >= cap) FAIL();
    } else {
        if (ks != -1 || shortk[0] != '\0' || k < cap) FAIL();
        g_cut++;
    }

    /* the pattern from the input: any bytes, both ways */
    if (ydev_key_match(pattern, key)) g_pat_hits++;
    (void)ydev_key_match(key, pattern);
    if ((strncmp(pattern, "serial:", 7) == 0 || strncmp(pattern, "port:", 5) == 0) && !ydev_key_match(pattern, pattern))
        FAIL();
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS) || defined(YSP_FUZZ_REPLAY)
static size_t put_str(uint8_t* o, size_t at, size_t width, const char* s) {
    size_t n = strlen(s);
    memset(o + at, 0, width);
    memcpy(o + at, s, n < width ? n : width);
    return at + width;
}

/* Seeds: a Windows and a Linux port, serial numbers with ':', '%', a
 * space, control and high bytes, a full field, and patterns of each
 * kind; ports without a vid and pid. */
static size_t seed(int v, uint8_t* o, size_t cap) {
    static const char* const ser[] = { "1234560", "", "AB:12", "50%", "A B\x01\xC3\xA9", "%zz", ":::", "FT4ABC12" };
    static const char* const loc[] = { "Port_#0003.Hub_#0001", "1-1.4:1.0", "", "A", "a%b:c", "1-1.4:1.1", "", "1-2" };
    static const char* const pat[] = { "serial:16C0:0483::", "serial:::AB%3A12", "serial::::1-1.4", "serial:::50%",
                                       "serial:::50%25:", "port:COM5", "serial:%", "serial:::%3a%3A%3a:" };
    size_t at;
    (void)cap;
    o[0] = 0xC0; o[1] = 0x16; o[2] = 0x83; o[3] = 0x04;
    o[4] = (uint8_t)(v * 9);
    at = put_str(o, HEAD, SER, ser[v % 8]);
    if (v == 8) memset(o + HEAD, ':', SER);       /* the longest key */
    if (v == 9) memset(o + HEAD, 'S', SER);       /* a full field without a NUL */
    at = put_str(o, at, LOC, loc[v % 8]);
    if (v == 8) memset(o + HEAD + SER, '%', LOC);
    if (v >= 10) {
        /* no vid and pid: a UART's name (10), none (11) */
        memset(o, 0, 4);
        at = put_str(o, HEAD, SER, v == 10 ? "/dev/ttyS1" : "");
        at = put_str(o, at, LOC, "");
    }
    memcpy(o + at, pat[v % 8], strlen(pat[v % 8]));
    return at + strlen(pat[v % 8]);
}
#define NSEEDS 12
#endif

#if defined(YSP_FUZZ_REPLAY)
int main(int argc, char** argv) {
    static uint8_t b[1 << 12];
    int i;
    for (i = 1; i < argc; i++) {
        FILE* fh = fopen(argv[i], "rb");
        size_t n;
        if (!fh) continue;
        n = fread(b, 1, sizeof b, fh);
        fclose(fh);
        run_one(b, n);
    }
    printf("device_key_fuzz replay: %d files\n", argc - 1);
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
/* Bytes that the key grammar treats specially come often. */
static uint8_t pick(void) {
    static const uint8_t sp[] = { ':', '%', '3', 'A', 'a', '2', '5', ' ', 0, 0x01, 0x7F, 0x80, 0xFF, 'F' };
    uint64_t m = mix();
    return m % 2 ? sp[(m >> 8) % sizeof sp] : (uint8_t)(m >> 16);
}
int main(int argc, char** argv) {
    static uint8_t buf[1 << 10];
    long long per = argc > 1 ? atoll(argv[1]) : 100000, it;
    int i;
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    for (i = 0; i < NSEEDS; i++) run_one(buf, seed(i, buf, sizeof buf));
    if (per == 0) {
        printf("device_key_fuzz: %d seeds, %llu with escapes\n", NSEEDS, g_escaped);
        return 0;
    }
    for (it = 0; it < per; it++) {
        size_t n, k;
        uint64_t m = mix();
        if (m % 4 == 0) {
            n = (size_t)(mix() % 400);
            for (k = 0; k < n; k++) buf[k] = pick();
        } else {
            int edits = 1 + (int)(mix() % 8), e;
            n = seed((int)((m >> 8) % NSEEDS), buf, sizeof buf);
            for (e = 0; e < edits; e++) {
                size_t at = (size_t)(mix() % n);
                switch (mix() % 5) {
                case 0: case 1: buf[at] = pick(); break;
                case 2: if (n + 1 < sizeof buf) { memmove(buf + at + 1, buf + at, n - at); buf[at] = pick(); n++; } break;
                case 3: if (n > 1) { memmove(buf + at, buf + at + 1, n - at - 1); n--; } break;
                default: if (n + 1 < sizeof buf) buf[n++] = pick(); break;
                }
            }
        }
        run_one(buf, n);
    }
    printf("device_key_fuzz: %lld inputs, %llu with escapes, %llu refused by the short buffer, %llu pattern matches\n",
           per, g_escaped, g_cut, g_pat_hits);
    return 0;
}
#elif defined(YSP_FUZZ_SEEDS)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 10];
    int i;
    if (argc < 2) { fprintf(stderr, "usage: seeds DIR\n"); return 1; }
    for (i = 0; i < NSEEDS; i++) {
        char path[1024];
        FILE* f;
        size_t n = seed(i, buf, sizeof buf);
        snprintf(path, sizeof path, "%s/key_seed_%02d", argv[1], i);
        f = fopen(path, "wb");
        if (!f) return 1;
        fwrite(buf, 1, n, f);
        fclose(f);
    }
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) { return run_one(data, size); }
#endif
