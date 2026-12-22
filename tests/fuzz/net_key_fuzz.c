/* net_key_fuzz.c - fuzz target for ysp/net.h's match keys:
 * ynet_key_format() over any stream fields, and ynet_key_parse(),
 * ynet_key_match() and ynet_key_predicate() over any pattern (a rig
 * profile's key and a stream's fields come from other people's programs
 * and machines, and the predicate goes to every outlet on the network).
 * The input bytes:
 *   byte 0          a buffer size for a second, short ynet_key_format()
 *   then            name (64 bytes, a full one without a NUL too: the key
 *                   reads 63), type (32), source_id (64), hostname (64),
 *                   the rest a pattern (cut at its first NUL)
 * Checks (a failed check aborts):
 *   - the key of any fields fits YNET_KEY_MAX, holds only bytes 0x21 to
 *     0x7E and three ':' after "lsl:", parses back to the fields, and
 *     matches itself, "lsl:" and its name field alone
 *   - fields without the escaped bytes give the plain key (old_key())
 *   - the short buffer gets the same key or -1 and ""
 *   - a pattern that parses writes a key that parses to the same fields
 *     and that the pattern matches
 *   - the predicate of any parsed key is refused exactly when a field has
 *     a control byte or both quotes (or none is set), and otherwise reads
 *     back, quote by quote, as one term per set field with that field's
 *     bytes: no field can end its literal or add a term
 *
 * Self-driven (gcc; on this kernel ASan needs setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/net_key_fuzz.c -o net_key_self -lm -ldl -lpthread && setarch -R ./net_key_self 1000000
 * N = 0 runs each seed once (ctest net_key_fuzz_seeds). libFuzzer:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/net_key_fuzz.c -o net_key_fuzz -ldl
 * Replay of files: -DYSP_FUZZ_REPLAY, the files as arguments.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_NET_IMPLEMENTATION
#include "ysp/net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL() do { fprintf(stderr, "net_key_fuzz: check failed at line %d\n", __LINE__); abort(); } while (0)

#define HEAD 1
#define FIELDS (64 + 32 + 64 + 64)

static unsigned long long g_runs, g_escaped, g_cut, g_pat_parsed, g_pred_ok, g_pred_refused, g_pat_hits;

static char* fld(ynet_key* k, int f) { return f == 0 ? k->name : f == 1 ? k->type : f == 2 ? k->source_id : k->hostname; }
static size_t fcap(int f) { return f == 1 ? 32 : 64; }

/* The plain key, with no escapes, for fields without the bytes that
 * ynet_key_format() escapes. */
static void old_key(const ynet_key* k, char* out, size_t cap) {
    snprintf(out, cap, "lsl:%.*s:%.*s:%.*s:%.*s", 63, k->name, 31, k->type, 63, k->source_id, 63, k->hostname);
}

/* Reads the predicate back as XPath would tokenize it: terms
 * <name>=<q>...<q> joined by " and ", each literal running to its own
 * quote. Each set field must give one term in order, with its bytes. */
static void check_predicate(const ynet_key* k, const char* p, int n) {
    static const char* const names[4] = { "name", "type", "source_id", "hostname" };
    ynet_key c = *k;
    int f, first = 1;
    size_t i = 0;
    if ((int)strlen(p) != n) FAIL();
    for (f = 0; f < 4; f++) {
        const char* v = fld(&c, f);
        size_t m = strlen(names[f]), e;
        char q;
        if (!v[0]) continue;
        if (!first) {
            if (strncmp(p + i, " and ", 5) != 0) FAIL();
            i += 5;
        }
        first = 0;
        if (strncmp(p + i, names[f], m) != 0 || p[i + m] != '=') FAIL();
        i += m + 1;
        q = p[i++];
        if (q != '\'' && q != '"') FAIL();
        for (e = i; p[e] && p[e] != q; e++) {}
        if (p[e] != q || e - i != strlen(v) || memcmp(p + i, v, e - i) != 0) FAIL();
        i = e + 1;
    }
    if (p[i] != '\0' || first) FAIL();
    for (i = 0; p[i]; i++)
        if ((unsigned char)p[i] < 0x20 || p[i] == 0x7f) FAIL();
}

/* Whether ynet_key_predicate() should refuse k. */
static int pred_refuses(const ynet_key* k) {
    ynet_key c = *k;
    int f, any = 0;
    for (f = 0; f < 4; f++) {
        const char* v = fld(&c, f);
        size_t i;
        if (!v[0]) continue;
        any = 1;
        if (strchr(v, '\'') && strchr(v, '"')) return 1;
        for (i = 0; v[i]; i++)
            if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) return 1;
    }
    return !any;
}

static void predicate(const ynet_key* k) {
    char p[400];
    int n;
    memset(p, 'x', sizeof p);
    n = ynet_key_predicate(k, p, sizeof p);
    if (n >= 0) {
        if (pred_refuses(k)) FAIL();
        check_predicate(k, p, n);
        g_pred_ok++;
    } else {
        if (n != -1 || p[0] != '\0' || !pred_refuses(k)) FAIL();
        g_pred_refused++;
    }
}

static int run_one(const uint8_t* d, size_t n) {
    ynet_key k, k2, kz;
    char key[YNET_KEY_MAX + 8], shortk[YNET_KEY_MAX + 8], pat[YNET_KEY_MAX + 32], pattern[1024];
    size_t i, len, at;
    int f, kl, ks, cap, colons, plain = 1;
    g_runs++;
    memset(&k, 0, sizeof k);
    cap = n > 0 ? d[0] : 0;
    cap = cap == 0 ? 1 : cap * 3;   /* 3 to 765: around every limit */
    at = HEAD;
    for (f = 0; f < 4; f++)
        for (i = 0; i < fcap(f); i++, at++)
            if (at < n) fld(&k, f)[i] = (char)d[at];
    len = 0;
    for (i = HEAD + FIELDS; i < n && d[i] && len + 1 < sizeof pattern; i++) pattern[len++] = (char)d[i];
    pattern[len] = '\0';
    /* the fields as the key reads them: size - 1 bytes, to the first NUL */
    memset(&kz, 0, sizeof kz);
    for (f = 0; f < 4; f++) {
        const char* s = fld(&k, f);
        for (i = 0; i < fcap(f) - 1 && s[i]; i++) fld(&kz, f)[i] = s[i];
    }

    memset(key, 'x', sizeof key);
    kl = ynet_key_format(&k, key, YNET_KEY_MAX);
    if (kl < 7 || kl > YNET_KEY_MAX - 1 || key[kl] != '\0' || (int)strlen(key) != kl) FAIL();
    if (strncmp(key, "lsl:", 4) != 0) FAIL();
    colons = 0;
    for (i = 4; i < (size_t)kl; i++) {
        unsigned char c = (unsigned char)key[i];
        if (c < 0x21 || c > 0x7E) FAIL();
        if (c == ':') colons++;
    }
    if (colons != 3) FAIL();
    for (f = 0; f < 4; f++)
        for (i = 0; fld(&kz, f)[i]; i++) {
            unsigned char c = (unsigned char)fld(&kz, f)[i];
            if (c == '%' || c == ':' || c <= 0x20 || c >= 0x7F) plain = 0;
        }
    if (plain) {
        char ok[YNET_KEY_MAX];
        old_key(&k, ok, sizeof ok);
        if (strcmp(ok, key) != 0) FAIL();
    } else {
        g_escaped++;
    }
    if (!ynet_key_parse(key, &k2) || memcmp(&k2, &kz, sizeof kz) != 0) FAIL();
    if (!ynet_key_match(key, key) || !ynet_key_match("lsl:", key)) FAIL();
    {
        const char* e = strchr(key + 4, ':');
        if (!e) FAIL();
        snprintf(pat, sizeof pat, "%.*s", (int)(e - key), key);
        if (!ynet_key_match(pat, key)) FAIL();
        if (e > key + 4) {
            /* one more byte in the name: another stream */
            snprintf(pat, sizeof pat, "%.*sQ", (int)(e - key), key);
            if (ynet_key_match(pat, key)) FAIL();
        }
    }
    predicate(&kz);

    memset(shortk, 'x', sizeof shortk);
    ks = ynet_key_format(&k, shortk, (size_t)cap);
    if (ks >= 0) {
        if (ks != kl || strcmp(shortk, key) != 0 || ks >= cap) FAIL();
    } else {
        if (ks != -1 || shortk[0] != '\0' || kl < cap) FAIL();
        g_cut++;
    }

    /* the pattern from the input: any bytes */
    if (ynet_key_match(pattern, key)) g_pat_hits++;
    (void)ynet_key_match(key, pattern);
    if (ynet_key_parse(pattern, &k2)) {
        ynet_key k3;
        g_pat_parsed++;
        if (!ynet_key_match(pattern, pattern)) FAIL();
        kl = ynet_key_format(&k2, key, sizeof key);
        if (kl < 7 || !ynet_key_parse(key, &k3) || memcmp(&k2, &k3, sizeof k3) != 0) FAIL();
        if (!ynet_key_match(pattern, key) || !ynet_key_match(key, pattern)) FAIL();
        predicate(&k2);
    } else if (strncmp(pattern, "lsl:", 4) == 0 && ynet_key_match(pattern, pattern)) {
        FAIL();
    }
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS) || defined(YSP_FUZZ_REPLAY)
static size_t put_str(uint8_t* o, size_t at, size_t width, const char* s) {
    size_t n = strlen(s);
    memset(o + at, 0, width);
    memcpy(o + at, s, n < width ? n : width);
    return at + width;
}

/* Seeds: plain fields, fields with ':', '%', ', ", a space, control and
 * high bytes, full fields, and patterns that try to end the predicate's
 * literal. */
static size_t seed(int v, uint8_t* o, size_t cap) {
    static const char* const name[] = { "Data", "a:b", "o'brien", "say \"hi\"", "50%", "caf\xC3\xA9", "", "x' or 'a'='a" };
    static const char* const type[] = { "EEG", "Markers", "", "a\tb", "%zz", ":", "LabStreamer", "\"" };
    static const char* const sid[] = { "ls-0001", "", "dev 1", "%3A", "s", "\x7F", "it's \"x\"", "'" };
    static const char* const host[] = { "host-a", "lab pc", "", "h:1", "fe80::1", "\xFF", "h", "a\r\nb" };
    static const char* const pat[] = { "lsl:Data::", "lsl:a%3Ab", "lsl:o'brien:::", "lsl:x%27 or name!=%27",
                                       "lsl:50%:%zz", "lsl:caf%c3%a9", "lsl:%27%22", "lsl:x%27%5D | //info[name=%27" };
    size_t at;
    (void)cap;
    o[0] = (uint8_t)(v * 29);
    at = put_str(o, HEAD, 64, name[v % 8]);
    at = put_str(o, at, 32, type[v % 8]);
    at = put_str(o, at, 64, sid[v % 8]);
    at = put_str(o, at, 64, host[v % 8]);
    if (v == 8) memset(o + HEAD, ':', FIELDS);           /* the longest key */
    if (v == 9) memset(o + HEAD, 'S', FIELDS);           /* full fields without a NUL */
    memcpy(o + at, pat[v % 8], strlen(pat[v % 8]));
    return at + strlen(pat[v % 8]);
}
#define NSEEDS 10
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
    printf("net_key_fuzz replay: %d files\n", argc - 1);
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
/* Bytes that the key grammar and the predicate treat specially come often. */
static uint8_t pick(void) {
    static const uint8_t sp[] = { ':', '%', '3', 'A', 'a', '2', '7', ' ', 0, 0x01, 0x7F, 0x80, 0xFF, 'F',
                                  '\'', '"', '\r', '\n', 'l', 's' };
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
        printf("net_key_fuzz: %d seeds, %llu with escapes, %llu predicates refused\n", NSEEDS, g_escaped, g_pred_refused);
        return 0;
    }
    for (it = 0; it < per; it++) {
        size_t n, k;
        uint64_t m = mix();
        if (m % 4 == 0) {
            n = (size_t)(mix() % 600);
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
    printf("net_key_fuzz: %lld inputs, %llu with escapes, %llu refused by the short buffer, %llu patterns parsed, "
           "%llu pattern matches, predicates %llu written and %llu refused\n",
           per, g_escaped, g_cut, g_pat_parsed, g_pat_hits, g_pred_ok, g_pred_refused);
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
        snprintf(path, sizeof path, "%s/net_key_seed_%02d", argv[1], i);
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
