/* audio_alsa_test.c - ysp/audio.h's ALSA exclusive mode and device choice
 * on real sound hardware.
 *
 * Needs a card ALSA can open as hw: (YAU_ALSA_TEST_DEVICE, default
 * "hw:0,0", which must be the default card's first playback device) and
 * plays about 15 s of silence, so ctest does not run it. CMake builds it as
 * test_audio_alsa on Linux with miniaudio; the mutation list
 * (tests/mutate/audio.toml, alsa-*) runs it.
 *
 *   0. AUTO with a float project: ALSA exclusive on the default card's
 *      first playback device at 32 bits. Where a PulseAudio server runs
 *      (pactl answers): open() suspended it (the describe line says so),
 *      the card's sinks are SUSPENDED while the device is open and not
 *      after close, and a sink on no card (a null sink this test loads,
 *      playing silence) is not suspended; with desc.keep_sound_server the
 *      open fails and names YAU_BACKEND_PULSE.
 *   1. yau_list_devices(ALSA) lists the test device's id.
 *   2. Exclusive mode with no device is refused (miniaudio would take
 *      "default", the sound server's plugin), and so is a name part that
 *      two devices share, with their ids in the message (only where two
 *      devices share a name; this machine has "HDA Intel PCH, HDMI 1"
 *      twice).
 *   3. "hw:0,0" and ":0,0" name the same device.
 *   3b. The rate: exclusive asks for the project's. A rate the card offers
 *      other than 48000 Hz (YAU_ALSA_TEST_RATE, default 44100) opens at
 *      it; 12345 Hz, which no card offers, is refused with the rate advice
 *      (not as a conversion), for the output and for an input of its own
 *      on the same device (skipped where it has no input). Where PulseAudio
 *      runs and ALSA's "default" is a plugin, shared mode asks for no
 *      rate: a 16-bit project at that rate is refused at 48000 Hz, with
 *      advice that names YAU_BACKEND_PULSE (skipped at 48000 Hz).
 *   4. Exclusive at 64-frame periods for 10 s: the position source is
 *      ALSA's status, no underrun or halt, the fit's spread under 50 us,
 *      the drift within 100 ppm, and the frame written last plays after
 *      now and within 1 s.
 *   5. AUTO's card (v0.10.0): the rule on its facts; then this program
 *      again, with each case's environment, says what AUTO takes and
 *      why: ALSA_CARD and ALSA_PCM_CARD (which wins; skipped with one
 *      card), a variable that names no card (refused, named), alsa-lib's
 *      defaults.pcm.card, a pcm.!default of type hw, one with a
 *      slave.pcm "hw:N" and the string "plughw:N", each also with a
 *      device (and "hw:DEV=D,CARD=N", and defaults.pcm.device; skipped
 *      with one card), a slave.pcm with a key AUTO does not read (passed
 *      over to defaults.pcm.card), one on a card that is not there and
 *      a device the card does not have (refused, named), from an
 *      ALSA_CONFIG_PATH file with no sound server (PULSE_SERVER at no
 *      socket), the sound server's default sink when it is a card's
 *      (a null sink this test loads with alsa.card and alsa.device, made
 *      the default for the run and put back), and not when it is on no
 *      card. AUTO never takes a device the card does not have (miniaudio
 *      lists ":1,0" for an hdmi: hint on a card whose PCMs start at 3).
 *      The describe line of part 0 has the device's id and auto-card=.
 *      Parts 0 and 5 change PulseAudio's sinks and put them back at exit.
 *      The test runs in a child; this process (the guard) sends SIGINT,
 *      SIGTERM or SIGHUP on to it as SIGTERM, kills it 3 s later if it
 *      has not exited, and puts them back after it, and when the child
 *      dies by a signal. Ctrl-Z stops both. After a kill -9 of the guard itself, by hand: pactl
 *      suspend-sink 0, pactl suspend-source 0, pactl list short modules |
 *      grep ysp_alsa_test (unload each with pactl unload-module N) and
 *      pactl set-default-sink <the desktop's sink>.
 *
 * Exit 0 on pass, 1 on a failed check; 0 with "SKIP" when the device does
 * not open, unless YAU_ALSA_TEST_REQUIRE=1 (the mutation list).
 */
#define YSP_AUDIO_IMPLEMENTATION
#include "ysp/audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <dlfcn.h>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "audio_alsa_test: FAIL line %d: %s\n", __LINE__, #c); g_failures++; } } while (0)

static yau_device_entry g_list[128];

/* Whether ALSA's "default" playback PCM is a sound server's plugin (an
 * ioplug, as PulseAudio's and PipeWire's are). Opened only, with no
 * hw_params: no stream reaches the server. */
static int default_is_plugin(void) {
    void* so = dlopen("libasound.so.2", RTLD_NOW);
    int (*op)(void**, const char*, int, int);
    int (*cl)(void*);
    int (*ty)(void*);
    const char* (*tn)(int);
    void* pcm = NULL;
    int yes = 0;
    if (!so) return 0;
    *(void**)&op = dlsym(so, "snd_pcm_open");
    *(void**)&cl = dlsym(so, "snd_pcm_close");
    *(void**)&ty = dlsym(so, "snd_pcm_type");
    *(void**)&tn = dlsym(so, "snd_pcm_type_name");
    /* stream 0 is playback; mode 1 is SND_PCM_NONBLOCK */
    if (op && cl && ty && tn && op(&pcm, "default", 0, 1) == 0) {
        const char* name = tn(ty(pcm));
        yes = name && strcmp(name, "IOPLUG") == 0;
        cl(pcm);
    }
    dlclose(so);
    return yes;
}

/* Part 5's child: AUTO's playback (or, with "c", capture) device and why,
 * under this process's environment. */
static int auto_child(int capture) {
    ma_context ctx;
    ma_backend b = ma_backend_alsa;
    ma_device_info* infos = NULL;
    ma_uint32 n = 0;
    ma_device_id* pick;
    char err[512], id[256];
    int from = 0;
    if (ma_context_init(&b, 1, NULL, &ctx) != MA_SUCCESS) { printf("ERR context\n"); return 1; }
    if ((capture ? ma_context_get_devices(&ctx, NULL, NULL, &infos, &n)
                 : ma_context_get_devices(&ctx, &infos, &n, NULL, NULL)) != MA_SUCCESS) {
        printf("ERR list\n");
        return 1;
    }
    err[0] = 0;
    pick = yau__ma_alsa_auto(&ctx, capture, infos, n, &from, err, sizeof err);
    if (pick) {
        yau__ma_id_str(b, pick, id, sizeof id);
        printf("%s %s\n", id, yau__card_from(from));
    } else {
        printf("ERR %s\n", err);
    }
    ma_context_uninit(&ctx);
    return 0;
}

/* Runs this program as part 5's child with env before it; out gets its
 * line. */
static char g_self[512];
static void run_child(const char* env, const char* arg, char* out, size_t cap) {
    char cmd[2048];
    FILE* f;
    out[0] = 0;
    /* every child without the caller's ALSA variables: a case sets the
     * ones it tests, and one left set would answer before its rule */
    snprintf(cmd, sizeof cmd, "env -u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE %s '%s' %s 2>&1", env, g_self, arg);
    f = popen(cmd, "r");
    if (!f) return;
    if (!fgets(out, (int)cap, f)) out[0] = 0;
    pclose(f);
    out[strcspn(out, "\r\n")] = 0;
}

/* The default sink before part 5 changed it, put back at every exit. */
static char g_def_sink[256] = "", g_mod5[2][32] = { "", "" };
static void undo_default_sink(void) {
    char cmd[400];
    int k;
    if (g_def_sink[0]) { snprintf(cmd, sizeof cmd, "pactl set-default-sink '%s'", g_def_sink); (void)!system(cmd); g_def_sink[0] = 0; }
    for (k = 0; k < 2; k++)
        if (g_mod5[k][0]) { snprintf(cmd, sizeof cmd, "pactl unload-module %s", g_mod5[k]); (void)!system(cmd); g_mod5[k][0] = 0; }
}

/* The lowest playback PCM of a card from the kernel's list, and the next
 * one above it (-1 when none). */
static int card_pcms(int card, int* second) {
    int d, first = -1;
    char path[64];
    *second = -1;
    for (d = 0; d < 64; d++) {
        snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp", card, d);
        if (access(path, F_OK) != 0) continue;
        if (first < 0) first = d;
        else if (*second < 0) *second = d;
    }
    return first;
}

static void part5(void) {
    char line[600], want[64], conf[600], env[900];
    int c, other = 0, d0, d1, card, dev;
    FILE* f;
    int server = access("/usr/bin/pactl", X_OK) == 0 && system("pactl info > /dev/null 2>&1") == 0;
    /* the rule alone */
    CHECK(yau__alsa_rule(2, 1, 3, 0, 5, &card, &dev) == YAU__CARD_ENV && card == 2 && dev == -1);
    CHECK(yau__alsa_rule(-2, 1, 3, 0, 5, &card, &dev) == YAU__CARD_ENV && card == -2);
    CHECK(yau__alsa_rule(-1, 1, 3, 0, 5, &card, &dev) == YAU__CARD_PULSE && card == 1 && dev == 3);
    CHECK(yau__alsa_rule(-1, -1, -1, 2, -1, &card, &dev) == YAU__CARD_CONF && card == 2 && dev == -1);
    CHECK(yau__alsa_rule(-1, -1, -1, 2, 7, &card, &dev) == YAU__CARD_CONF && card == 2 && dev == 7);
    CHECK(yau__alsa_rule(-1, -1, -1, -1, -1, &card, &dev) == YAU__CARD_ZERO && card == 0 && dev == -1);
    {   /* a PCM's name: its card's text and device */
        static const struct { const char* s; const char* card; int dev; } hw[] = {
            { "hw:1", "1", -1 }, { "hw:1,7", "1", 7 }, { "plughw:2,3", "2", 3 },
            { "hw:CARD=PCH,DEV=8", "PCH", 8 }, { "hw:CARD=PCH", "PCH", -1 }, { "dmix:1", "", -1 }, { "hw:", "", -1 },
            /* keys in any order, by place and by key mixed, quotes */
            { "hw:DEV=3,CARD=1", "1", 3 }, { "plughw:DEV=3,SUBDEV=0,CARD=PCH", "PCH", 3 }, { "hw:1,DEV=7", "1", 7 },
            { "hw:CARD=\"PCH\",DEV=\"8\"", "PCH", 8 }, { "hw:1,2,0", "1", 2 },
            /* forms this does not read: no card, another key, a device
             * that is no number, a fourth place */
            { "hw:DEV=3", "", -1 }, { "hw:CARD=1,FOO=2", "", -1 }, { "hw:1,x", "", -1 }, { "hw:1,2,0,5", "", -1 },
            { "hw:1,", "1", -1 }, { "hw:,3", "", -1 },
            /* card text other than a number or an id: alsa-lib takes
             * "{CARD 1}"; it is not refused, it goes on */
            { "hw:{CARD 1}", "", -1 }, { "hw:\"", "", -1 }, { "hw:1 ,3", "", -1 }, { "plughw:CARD=a.b", "", -1 } };
        char cn[64];
        int k, dv;
        for (k = 0; k < (int)(sizeof hw / sizeof hw[0]); k++) {
            int got = yau__alsa_hw_name(hw[k].s, cn, sizeof cn, &dv);
            if (strcmp(cn, hw[k].card) != 0 || dv != hw[k].dev || got != (hw[k].card[0] != 0))
                printf("  hw name '%s': '%s' %d (%d), want '%s' %d\n", hw[k].s, cn, dv, got, hw[k].card, hw[k].dev);
            CHECK(strcmp(cn, hw[k].card) == 0 && dv == hw[k].dev && got == (hw[k].card[0] != 0));
        }
    }
    CHECK(strcmp(yau__card_from(YAU__CARD_PULSE), "pulse-default") == 0);
    /* the highest card with a playback PCM: the case of a USB interface or
     * an HDMI codec beside card 0 */
    for (c = 0; c < 32; c++) if (card_pcms(c, &d1) >= 0) other = c;
    d0 = card_pcms(other, &d1);
    printf("part 5: the other card is %d, its PCMs %d and %d\n", other, d0, d1);
    snprintf(want, sizeof want, ":%d,%d", other, d0);
    snprintf(env, sizeof env, "ALSA_CARD=%d", other);
    run_child(env, "--auto", line, sizeof line);
    printf("  ALSA_CARD=%d: %s\n", other, line);
    CHECK(strncmp(line, want, strlen(want)) == 0 && line[strlen(want)] == ' ' && strstr(line, " env") != NULL);
    if (other == 0) {
        printf("  ALSA_PCM_CARD against ALSA_CARD: skipped (one card: both name card 0)\n");
    } else {
        snprintf(env, sizeof env, "ALSA_CARD=0 ALSA_PCM_CARD=%d", other);
        run_child(env, "--auto", line, sizeof line);
        printf("  ALSA_PCM_CARD=%d ALSA_CARD=0: %s\n", other, line);
        CHECK(strncmp(line, want, strlen(want)) == 0 && strstr(line, " env") != NULL);
    }
    run_child("ALSA_CARD=no_such_card", "--auto", line, sizeof line);
    printf("  ALSA_CARD=no_such_card: %s\n", line);
    CHECK(strncmp(line, "ERR ", 4) == 0 && strstr(line, "ALSA_CARD='no_such_card'") != NULL);
    {   /* ALSA_PCM_DEVICE, which alsa.conf's hw and plughw read */
        int miss = 1;
        char path[64], want_d[64];
        for (; miss < 64; miss++) {
            snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp", other, miss);
            if (access(path, F_OK) != 0) break;
        }
        if (d1 < 0) {
            printf("  ALSA_PCM_DEVICE: skipped (card %d has one playback PCM)\n", other);
        } else {
            snprintf(want_d, sizeof want_d, ":%d,%d ", other, d1);
            snprintf(env, sizeof env, "ALSA_PCM_CARD=%d ALSA_PCM_DEVICE=%d", other, d1);
            run_child(env, "--auto", line, sizeof line);
            printf("  %s: %s\n", env, line);
            CHECK(strncmp(line, want_d, strlen(want_d)) == 0 && strstr(line, " env") != NULL);
        }
        snprintf(env, sizeof env, "ALSA_CARD=%d ALSA_PCM_DEVICE=%d", other, miss);
        run_child(env, "--auto", line, sizeof line);
        printf("  %s (no device %d): %s\n", env, miss, line);
        snprintf(path, sizeof path, "ALSA_PCM_DEVICE=%d,", miss);
        CHECK(strncmp(line, "ERR ", 4) == 0 && strstr(line, path) != NULL);
        run_child("ALSA_CARD=0 ALSA_PCM_DEVICE=x", "--auto", line, sizeof line);
        printf("  ALSA_PCM_DEVICE=x: %s\n", line);
        CHECK(strncmp(line, "ERR ", 4) == 0 && strstr(line, "ALSA_PCM_DEVICE='x'") != NULL);
    }
    /* alsa-lib's configuration, no sound server */
    snprintf(conf, sizeof conf, "/tmp/ysp_alsa_test_%d.conf", (int)getpid());
    f = fopen(conf, "w");
    CHECK(f != NULL);
    if (f) { fprintf(f, "defaults.pcm.card %d\n", other); fclose(f); }
    snprintf(env, sizeof env, "-u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE PULSE_SERVER=unix:/nonexistent/ysp "
             "ALSA_CONFIG_PATH=/usr/share/alsa/alsa.conf:%s", conf);
    run_child(env, "--auto", line, sizeof line);
    printf("  defaults.pcm.card %d, no server: %s\n", other, line);
    CHECK(strncmp(line, want, strlen(want)) == 0 && strstr(line, " alsa-conf") != NULL);
    {   /* a user's pcm.!default, which alsa-lib opens before defaults.pcm.card */
        enum { NF = 9 };
        static const char* const forms[NF] = { "pcm.!default { type hw card %d }\n",
                                               "pcm.!default { type plug slave.pcm \"hw:%d\" }\n",
                                               "pcm.!default \"plughw:%d\"\n",
                                               "pcm.!default { type hw card %d device %d }\n",
                                               "pcm.!default { type plug slave.pcm \"hw:%d,%d\" }\n",
                                               "pcm.!default \"hw:%d,%d\"\n",
                                               "pcm.!default { type plug slave.pcm \"hw:DEV=%2$d,CARD=%1$d\" }\n",
                                               "defaults.pcm.card %d\ndefaults.pcm.device %d\n",
                                               /* another key: not read, so defaults.pcm.card 0 decides */
                                               "pcm.!default { type plug slave.pcm \"hw:CARD=%d,FOO=%d\" }\n" };
        static const char* const what[NF] = { "hw", "plug of hw:N", "the string plughw:N", "hw with a device",
                                              "plug of hw:N,D", "the string hw:N,D", "plug of hw:DEV=D,CARD=N",
                                              "defaults.pcm.card N with defaults.pcm.device D", "plug of an unknown key" };
        char want_d[64];
        int k;
        snprintf(want_d, sizeof want_d, ":%d,%d", other, d1);
        for (k = 0; k < NF; k++) {
            const char* w = k == 8 ? ":0," : k >= 3 ? want_d : want;
            size_t wl = strlen(w);
            if (other == 0) {   /* defaults.pcm.card 0 would give the same */
                printf("  pcm.!default %s: skipped (one card: the case cannot tell it from defaults.pcm.card)\n", what[k]);
                continue;
            }
            if (k >= 3 && d1 < 0) {
                printf("  pcm.!default %s: skipped (card %d has one playback PCM)\n", what[k], other);
                continue;
            }
            f = fopen(conf, "w");
            CHECK(f != NULL);
            if (f) { fprintf(f, "defaults.pcm.card 0\n"); fprintf(f, forms[k], other, d1); fclose(f); }
            run_child(env, "--auto", line, sizeof line);
            printf("  %s, card %d, no server: %s\n", what[k], other, line);
            CHECK(strncmp(line, w, wl) == 0 && (k == 8 || line[wl] == ' ') && strstr(line, " alsa-conf") != NULL);
        }
        if (other != 0) {   /* ALSA_PCM_DEVICE: a hw name's device, as alsa.conf's pcm.plughw takes it; never
                             * defaults.pcm.card's, which the stock default PCM opens without it */
            enum { NE = 6 };
            static const char* const pcm[NE] = { "pcm.!default \"plughw:%d\"\n", "pcm.!default \"plughw:%d\"\n",
                                                 "pcm.!default \"plughw:%d\"\n", "pcm.!default \"hw:%d,%d\"\n",
                                                 "defaults.pcm.card %d\n", "defaults.pcm.card %d\n" };
            char env2[1000], want_e[64], dv[NE][16], text[64];
            int miss = 1, e;
            for (; miss < 64; miss++) {
                char path[64];
                snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp", other, miss);
                if (access(path, F_OK) != 0) break;
            }
            snprintf(dv[0], 16, "%d", d1);
            snprintf(dv[1], 16, "x");
            snprintf(dv[2], 16, "%d", miss);
            snprintf(dv[3], 16, "%d", miss);   /* the configuration's device, equal to the variable */
            snprintf(dv[4], 16, "%d", d0 == 0 ? d1 : 0);   /* 0 on an HDMI card: 4b63834f refused it */
            snprintf(dv[5], 16, "x");
            for (e = 0; e < NE; e++) {
                int ok;
                if (e == 0 && d1 < 0) { printf("  plughw:%d with ALSA_PCM_DEVICE: skipped (one playback PCM)\n", other); continue; }
                if (e == 4 && d0 == 0 && d1 < 0) continue;
                f = fopen(conf, "w");
                CHECK(f != NULL);
                snprintf(text, sizeof text, pcm[e], other, miss);
                if (f) { fprintf(f, "defaults.pcm.card 0\n%s", text); fclose(f); }
                snprintf(env2, sizeof env2, "%s ALSA_PCM_DEVICE=%.15s", env, dv[e]);
                run_child(env2, "--auto", line, sizeof line);
                printf("  %.*s with ALSA_PCM_DEVICE=%s, no server: %s\n", (int)strcspn(text, "\n"), text, dv[e], line);
                if (e == 0) snprintf(want_e, sizeof want_e, ":%d,%d ", other, d1);
                else snprintf(want_e, sizeof want_e, ":%d,%d ", other, d0);
                if (e == 1) ok = strncmp(line, "ERR ", 4) == 0 && strstr(line, "ALSA_PCM_DEVICE='x'") != NULL;
                else if (e == 2) ok = strncmp(line, "ERR ", 4) == 0 && strstr(line, "ALSA_PCM_DEVICE, which") != NULL;
                else if (e == 3) ok = strncmp(line, "ERR ", 4) == 0 && strstr(line, "ALSA_PCM_DEVICE") == NULL
                                      && strstr(line, "asound.conf") != NULL;
                else ok = strncmp(line, want_e, strlen(want_e)) == 0 && strstr(line, " alsa-conf") != NULL;
                CHECK(ok);
            }
        }
        {   /* a device the configuration names that the card does not
             * have: refused, as alsa-lib's default PCM fails on it */
            int miss = 1;
            char path[64], name_d[64];
            for (; miss < 64; miss++) {
                snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp", other, miss);
                if (access(path, F_OK) != 0) break;
            }
            snprintf(name_d, sizeof name_d, "names device %d of card '%d'", miss, other);
            for (k = 0; k < 2; k++) {
                f = fopen(conf, "w");
                CHECK(f != NULL);
                if (f) {
                    if (k == 0) fprintf(f, "pcm.!default \"hw:%d,%d\"\n", other, miss);
                    else fprintf(f, "defaults.pcm.card %d\ndefaults.pcm.device %d\n", other, miss);
                    fclose(f);
                }
                run_child(env, "--auto", line, sizeof line);
                printf("  %s device %d of card %d (not there), no server: %s\n", k ? "defaults.pcm" : "pcm.!default",
                       miss, other, line);
                CHECK(strncmp(line, "ERR ", 4) == 0 && strstr(line, name_d) != NULL);
            }
        }
        /* a card that is not there: refused, as alsa-lib's default PCM fails */
        f = fopen(conf, "w");
        CHECK(f != NULL);
        if (f) { fprintf(f, "pcm.!default { type hw card 31 }\n"); fclose(f); }
        run_child(env, "--auto", line, sizeof line);
        printf("  pcm.!default on card 31, no server: %s\n", line);
        CHECK(strncmp(line, "ERR ", 4) == 0 && strstr(line, "names card '31'") != NULL);
    }
    remove(conf);
    /* every card's AUTO device is one the kernel lists */
    for (c = 0; c <= other; c++) {
        int dd = -1, cc = -1;
        char path[64];
        if (card_pcms(c, &d1) < 0) continue;
        snprintf(env, sizeof env, "ALSA_CARD=%d", c);
        run_child(env, "--auto", line, sizeof line);
        CHECK(sscanf(line, ":%d,%d", &cc, &dd) == 2 && cc == c);
        snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp", cc, dd);
        CHECK(access(path, F_OK) == 0);
    }
    if (!server) { printf("  no PulseAudio: the sound server's cases skipped\n"); return; }
    /* the sound server's default sink */
    f = popen("pactl get-default-sink 2>/dev/null", "r");
    if (f) { if (!fgets(g_def_sink, sizeof g_def_sink, f)) g_def_sink[0] = 0; pclose(f); }
    g_def_sink[strcspn(g_def_sink, "\r\n")] = 0;
    CHECK(g_def_sink[0] != 0);
    if (!g_def_sink[0]) return;
    atexit(undo_default_sink);
    run_child("-u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE", "--auto", line, sizeof line);
    printf("  the desktop's default sink %s: %s\n", g_def_sink, line);
    if (strncmp(g_def_sink, "alsa_", 5) == 0) CHECK(strstr(line, " pulse-default") != NULL);
    if (strncmp(g_def_sink, "alsa_", 5) == 0) {   /* a malformed ALSA_PCM_DEVICE that no rule uses is not refused */
        run_child("ALSA_PCM_DEVICE=x", "--auto", line, sizeof line);
        printf("  the desktop's default sink with ALSA_PCM_DEVICE=x: %s\n", line);
        CHECK(strstr(line, " pulse-default") != NULL);
    }
    {   /* a default source that is a sink's monitor is no capture device */
        char src[256] = { 0 };
        f = popen("pactl get-default-source 2>/dev/null", "r");
        if (f) { if (!fgets(src, sizeof src, f)) src[0] = 0; pclose(f); }
        src[strcspn(src, "\r\n")] = 0;
        run_child("-u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE", "--auto c", line, sizeof line);
        printf("  the desktop's default source %s: capture %s\n", src, line);
        if (strlen(src) > 8 && strcmp(src + strlen(src) - 8, ".monitor") == 0) CHECK(strstr(line, " alsa-conf") != NULL);
        else if (strncmp(src, "alsa_input", 10) == 0) CHECK(strstr(line, " pulse-default") != NULL);
    }
    snprintf(want, sizeof want, ":%d,%d", other, d1 >= 0 ? d1 : d0);
    snprintf(line, sizeof line, "pactl load-module module-null-sink sink_name=ysp_alsa_test5 "
             "'sink_properties=\"alsa.card=%d alsa.device=%d\"' 2>/dev/null", other, d1 >= 0 ? d1 : d0);
    f = popen(line, "r");
    if (f) { if (!fgets(g_mod5[0], sizeof g_mod5[0], f)) g_mod5[0][0] = 0; pclose(f); }
    g_mod5[0][strcspn(g_mod5[0], "\r\n")] = 0;
    f = popen("pactl load-module module-null-sink sink_name=ysp_alsa_test5n 2>/dev/null", "r");
    if (f) { if (!fgets(g_mod5[1], sizeof g_mod5[1], f)) g_mod5[1][0] = 0; pclose(f); }
    g_mod5[1][strcspn(g_mod5[1], "\r\n")] = 0;
    CHECK(g_mod5[0][0] && g_mod5[1][0]);
    CHECK(system("pactl set-default-sink ysp_alsa_test5") == 0);
    run_child("-u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE", "--auto", line, sizeof line);
    printf("  default sink on card %d device %d: %s\n", other, d1 >= 0 ? d1 : d0, line);
    CHECK(strncmp(line, want, strlen(want)) == 0 && strstr(line, " pulse-default") != NULL);
    CHECK(system("pactl set-default-sink ysp_alsa_test5n") == 0);
    run_child("-u ALSA_CARD -u ALSA_PCM_CARD -u ALSA_PCM_DEVICE", "--auto", line, sizeof line);
    printf("  default sink on no card: %s\n", line);
    CHECK(strstr(line, " alsa-conf") != NULL);
    undo_default_sink();
}

/* the null sink and its player, gone at every exit (a failed check
 * returns early) */
static char g_mod[32] = "";
static pid_t g_pacat;
static void undo_null_sink(void) {
    char cmd[64];
    if (g_pacat > 0) { kill(g_pacat, SIGKILL); waitpid(g_pacat, NULL, 0); g_pacat = 0; }
    if (g_mod[0]) { snprintf(cmd, sizeof cmd, "pactl unload-module %s", g_mod); (void)!system(cmd); g_mod[0] = 0; }
}

/* The guard. The test runs in a child in its own process group, and
 * this process, which starts no thread, waits for it with SIGINT, SIGTERM
 * and SIGHUP blocked. A signal here goes on to the child as SIGTERM, which
 * one thread of the child takes and exits on, so audio.h's atexit()
 * handler resumes the sound server; the group is killed if it is not gone
 * 3 s later. Then, and when the child dies by a signal of its own (a
 * crash, a kill -9), this process puts the desktop back from outside:
 * every sink and source but the test's resumed, whatever its state at the
 * start (with module-suspend-on-idle an idle sink reads SUSPENDED, and
 * resuming it is harmless: the server suspends it again), the test's null
 * sinks unloaded, the default sink set back. A handler on every thread
 * cannot do this: audio.h's and miniaudio's threads take signals too, and
 * exit() from two threads at once split the atexit() handlers, which left
 * the sinks suspended (docs/audio.md, "The ALSA test's guard"). */
static char g_guard_sink[256];
static struct { char name[200]; int sink; } g_awake[64];
static int g_n_awake;

static void guard_snapshot(void) {
    char row[512], name[200];
    int k;
    FILE* f = popen("pactl get-default-sink 2>/dev/null", "r");
    g_guard_sink[0] = 0;
    if (f) { if (!fgets(g_guard_sink, sizeof g_guard_sink, f)) g_guard_sink[0] = 0; pclose(f); }
    g_guard_sink[strcspn(g_guard_sink, "\r\n")] = 0;
    for (k = 0; k < 2; k++) {
        f = popen(k ? "pactl list short sources 2>/dev/null" : "pactl list short sinks 2>/dev/null", "r");
        if (!f) continue;
        while (fgets(row, sizeof row, f) && g_n_awake < 64) {
            /* index, name, driver, sample spec, state: tabs between */
            char* t1 = strchr(row, '\t');
            char* t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (!t1 || !t2) continue;
            snprintf(name, sizeof name, "%.*s", (int)(t2 - t1 - 1), t1 + 1);
            if (strstr(name, "ysp_alsa_test")) continue;
            snprintf(g_awake[g_n_awake].name, sizeof g_awake[g_n_awake].name, "%s", name);
            g_awake[g_n_awake++].sink = !k;
        }
        pclose(f);
    }
}

static void guard_restore(void) {
    char cmd[512];
    int k;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    (void)!system("pactl list short modules 2>/dev/null | awk '/ysp_alsa_test/{print $1}' | "
                  "xargs -r -n1 pactl unload-module");
    for (k = 0; k < g_n_awake; k++) {
        snprintf(cmd, sizeof cmd, "pactl %s '%.200s' 0 2>/dev/null", g_awake[k].sink ? "suspend-sink" : "suspend-source",
                 g_awake[k].name);
        (void)!system(cmd);
    }
    if (g_guard_sink[0]) {
        snprintf(cmd, sizeof cmd, "pactl set-default-sink '%s' 2>/dev/null", g_guard_sink);
        (void)!system(cmd);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    fprintf(stderr, "audio_alsa_test: the guard put the sound server back (%d sinks and sources, default %s) in %.0f ms\n",
            g_n_awake, g_guard_sink[0] ? g_guard_sink : "(none)",
            (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6);
}

#define GUARD_NAME "audio_alsa_test"
/* The child's end: INT, TERM and HUP stay blocked in every thread the
 * test starts, and this thread alone takes them and calls exit(), so the
 * headers' atexit() handlers run once, on one thread. */
static sigset_t g_term_set;
static void* guard_child_watch(void* arg) {
    int sig = 0;
    (void)arg;
    while (sigwait(&g_term_set, &sig) != 0) {}
    fprintf(stderr, "%s: signal %d: exit() so the headers put back what they changed\n", GUARD_NAME, sig);
    exit(128 + sig);
    return NULL;
}

/* Waits for the child; the first INT, TERM or HUP is sent on as TERM, and
 * the child's group is killed GUARD_GRACE_S later, or at a second signal.
 * Ctrl-Z (TSTP) stops the child's group and then this process; CONT goes
 * on to the group. The signal that stopped the test, 0 for none. */
#define GUARD_GRACE_S 3
static int guard_wait(pid_t pid, const sigset_t* set, int* st) {
    struct timespec dl = { 0, 0 };
    int got = 0, armed = 0, sig = 0;
    for (;;) {
        if (armed) {
            struct timespec now, left;
            clock_gettime(CLOCK_MONOTONIC, &now);
            left.tv_sec = dl.tv_sec - now.tv_sec;
            left.tv_nsec = dl.tv_nsec - now.tv_nsec;
            if (left.tv_nsec < 0) { left.tv_sec--; left.tv_nsec += 1000000000L; }
            if (left.tv_sec < 0) {
                fprintf(stderr, "%s: the test did not exit in %d s: killed\n", GUARD_NAME, GUARD_GRACE_S);
                kill(-pid, SIGKILL);
                armed = 0;
                continue;
            }
            sig = sigtimedwait(set, NULL, &left);
            if (sig < 0) continue;
        } else if (sigwait(set, &sig) != 0) {
            continue;
        }
        if (sig == SIGCHLD) {
            if (waitpid(pid, st, WNOHANG) == pid) return got;
        } else if (sig == SIGTSTP) {
            kill(-pid, SIGSTOP);
            raise(SIGSTOP);
        } else if (sig == SIGCONT) {
            kill(-pid, SIGCONT);
        } else if (!got) {
            got = sig;
            kill(-pid, SIGTERM);
            kill(-pid, SIGCONT);   /* a stopped test takes the TERM only when it runs */
            clock_gettime(CLOCK_MONOTONIC, &dl);
            dl.tv_sec += GUARD_GRACE_S;
            armed = 1;
        } else {
            kill(-pid, SIGKILL);
            armed = 0;
        }
    }
}

/* 0 in the child, which runs the test; in this process, the exit status
 * to return. */
static int guard(int* is_child) {
    sigset_t set, old;
    pid_t pid, parent = getpid();
    int st = 0, got = 0, k;
    *is_child = 0;
    /* SIG_IGN, inherited, would reap the child unseen, and the wait below
     * would never end; system() and pclose() fail under it too */
    signal(SIGCHLD, SIG_DFL);
    if (access("/usr/bin/pactl", X_OK) != 0 || system("pactl info > /dev/null 2>&1") != 0) { *is_child = 1; return 0; }
    guard_snapshot();
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGHUP);
    sigaddset(&set, SIGCHLD);
    sigaddset(&set, SIGTSTP);
    sigaddset(&set, SIGCONT);
    sigprocmask(SIG_BLOCK, &set, &old);
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0) { sigprocmask(SIG_SETMASK, &old, NULL); *is_child = 1; return 0; }
    if (pid == 0) {
        pthread_t t;
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);   /* this process killed: the test stops too */
        if (getppid() != parent) _exit(1);
        sigemptyset(&g_term_set);
        sigaddset(&g_term_set, SIGINT);
        sigaddset(&g_term_set, SIGTERM);
        sigaddset(&g_term_set, SIGHUP);
        sigprocmask(SIG_SETMASK, &old, NULL);
        pthread_sigmask(SIG_BLOCK, &g_term_set, NULL);
        if (pthread_create(&t, NULL, guard_child_watch, NULL) == 0) pthread_detach(t);
        *is_child = 1;
        return 0;
    }
    setpgid(pid, pid);
    got = guard_wait(pid, &set, &st);
    /* what is left of the group: the test's own children (the AUTO children, pacat) */
    kill(-pid, SIGKILL);
    for (k = 0; k < 200 && kill(-pid, 0) == 0; k++) usleep(10000);
    /* after the child's atexit() too: a handler may not have run, or not
     * to the end */
    if (got || WIFSIGNALED(st)) guard_restore();
    if (got) return 128 + got;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int main(int argc, char** argv) {
    static yau_audio au;
    yau_desc d;
    yau_caps c;
    char line[512], id[64];
    const char* dev = getenv("YAU_ALSA_TEST_DEVICE");
    const char* req = getenv("YAU_ALSA_TEST_REQUIRE");
    int n, i, j, found = 0, dup = -1;
    int64_t end, t_now, t_last;
    if (!dev || !dev[0]) dev = "hw:0,0";
    if (argc > 1 && strcmp(argv[1], "--auto") == 0) return auto_child(argc > 2);
    {
        int is_child = 0, rc = guard(&is_child);
        if (!is_child) return rc;
    }
    {
        ssize_t k = readlink("/proc/self/exe", g_self, sizeof g_self - 1);
        g_self[k > 0 ? k : 0] = 0;
    }
    /* 0 */
    {
        int server = access("/usr/bin/pactl", X_OK) == 0 && system("pactl info > /dev/null 2>&1") == 0;
        char* mod = g_mod;
        if (server) {
            /* a sink on no card, kept RUNNING: AUTO must leave it alone */
            FILE* f = popen("pactl load-module module-null-sink sink_name=ysp_alsa_test 2>/dev/null", "r");
            atexit(undo_null_sink);
            if (f) { if (!fgets(mod, sizeof g_mod, f)) mod[0] = 0; pclose(f); }
            mod[strcspn(mod, "\r\n")] = 0;
            /* this process's child, not a shell's: it dies with the test
             * (PDEATHSIG), also when the guard is killed with -9 */
            pid_t self = getpid();
            g_pacat = fork();
            if (g_pacat == 0) {
                sigset_t all;
                int nul = open("/dev/null", O_WRONLY);
                prctl(PR_SET_PDEATHSIG, SIGKILL);
                if (getppid() != self) _exit(1);   /* the test died before the prctl */
                sigfillset(&all);
                sigprocmask(SIG_UNBLOCK, &all, NULL);   /* not the test's blocked TERM */
                if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
                execlp("pacat", "pacat", "-d", "ysp_alsa_test", "/dev/zero", (char*)NULL);
                _exit(127);
            }
            yrt_sleep_ns(YRT_MS(500));
        }
        memset(&d, 0, sizeof d);
        if (!yau_open(&au, &d)) {
            if (req && req[0] == '1') { fprintf(stderr, "audio_alsa_test: FAIL AUTO open: %s\n", yau_error(&au)); return 1; }
            printf("audio_alsa_test: SKIP (AUTO: %s)\n", yau_error(&au));
            return 0;
        }
        yrt_sleep_ns(YRT_MS(1000));
        (void)yau_update(&au);
        yau_describe(&au, line, sizeof line);
        printf("AUTO: %s\n", line);
        CHECK(strstr(line, "backend=ALSA") != NULL);
        CHECK(strstr(line, "share=exclusive") != NULL);
        CHECK(strstr(line, "out=s32") != NULL);
        CHECK(strstr(line, "pos=device") != NULL);
        CHECK(strstr(line, "auto-card=") != NULL);   /* v0.10.0: where the card came from */
        {
            char want_id[80];
            int k, nd, defs = 0, hit = 0;
            snprintf(want_id, sizeof want_id, "id=':%s'", strncmp(dev, "hw:", 3) == 0 ? dev + 3 : dev);
            CHECK(strstr(line, want_id) != NULL);
            /* the list's name for the id: miniaudio's own is "Playback Device" */
            CHECK(strstr(line, "device='Playback Device'") == NULL && strstr(line, "device=''") == NULL);
            /* the list marks AUTO's device, and only it */
            nd = yau_list_devices(YAU_BACKEND_AUTO, g_list, 128);
            for (k = 0; k < nd && k < 128; k++)
                if (g_list[k].is_default) {
                    defs++;
                    if (strncmp(want_id + 4, g_list[k].id, strlen(g_list[k].id)) == 0 && want_id[4 + strlen(g_list[k].id)] == '\'') hit = 1;
                }
            CHECK(defs == 1 && hit);
        }
        {   /* the default card's first device is the one running */
            int cc = 0, dd = 0;
            char path[96];
            FILE* f;
            if (sscanf(dev, "hw:%d,%d", &cc, &dd) == 2) {
                snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/sub0/status", cc, dd);
                f = fopen(path, "r");
                CHECK(f != NULL);
                if (f) {
                    char st[64] = { 0 };
                    CHECK(fgets(st, sizeof st, f) != NULL && strstr(st, "RUNNING") != NULL);
                    fclose(f);
                }
            }
        }
        if (server) {
            CHECK(strstr(line, "sound-server-suspended") != NULL);
            CHECK(system("pactl list short sinks | grep -q SUSPENDED") == 0);
            if (mod[0] && g_pacat > 0) {
                CHECK(system("pactl list short sinks | grep ysp_alsa_test | grep -q RUNNING") == 0);
                printf("a sink on no card while AUTO holds card 0: %s\n",
                       system("pactl list short sinks | grep ysp_alsa_test | grep -q RUNNING") == 0 ? "RUNNING" : "not RUNNING");
            }
        }
        yau_close(&au);
        undo_null_sink();
        if (server) {
            yrt_sleep_ns(YRT_MS(300));
            CHECK(system("pactl list short sinks | grep -q SUSPENDED") != 0);   /* resumed */
            memset(&d, 0, sizeof d);
            d.keep_sound_server = true;
            CHECK(!yau_open(&au, &d));
            printf("keep_sound_server: %s\n", yau_error(&au));
            CHECK(strstr(yau_error(&au), "YAU_BACKEND_PULSE") != NULL);
            if (yau_is_open(&au)) yau_close(&au);
        }
    }
    /* only a busy open suspends the sound server: no other failure on this
     * machine reaches that line, so the predicate is checked here */
    CHECK(yau__ma_suspend_on(MA_BUSY));
    CHECK(!yau__ma_suspend_on(MA_FORMAT_NOT_SUPPORTED) && !yau__ma_suspend_on(MA_ERROR) && !yau__ma_suspend_on(MA_INVALID_ARGS));
    /* 1 */
    n = yau_list_devices(YAU_BACKEND_ALSA, g_list, 128);
    printf("ALSA lists %d playback devices\n", n);
    CHECK(n > 0);
    snprintf(id, sizeof id, ":%s", strncmp(dev, "hw:", 3) == 0 ? dev + 3 : dev);
    for (i = 0; i < n && i < 128; i++) {
        if (!strcmp(g_list[i].id, id)) found = 1;
        for (j = 0; j < i && dup < 0; j++) if (!strcmp(g_list[i].name, g_list[j].name)) dup = i;
    }
    CHECK(found);
    /* 2 */
    memset(&d, 0, sizeof d);
    d.backend = YAU_BACKEND_ALSA;
    d.exclusive = true;
    d.format.sample = YAU_S16;
    CHECK(!yau_open(&au, &d));
    printf("no device: %s\n", yau_error(&au));
    CHECK(strstr(yau_error(&au), "needs a card's device") != NULL);
    if (dup >= 0) {
        memset(&d, 0, sizeof d);
        d.backend = YAU_BACKEND_ALSA;
        d.format.sample = YAU_S16;
        d.device = g_list[dup].name;
        CHECK(!yau_open(&au, &d));
        printf("shared name: %s\n", yau_error(&au));
        CHECK(strstr(yau_error(&au), "give one's id") != NULL);
    }
    /* 3 and 4 */
    memset(&d, 0, sizeof d);
    d.backend = YAU_BACKEND_ALSA;
    d.exclusive = true;
    d.format.sample = YAU_S16;
    d.period = 64;
    d.device = dev;
    if (!yau_open(&au, &d)) {
        if (req && req[0] == '1') {
            fprintf(stderr, "audio_alsa_test: FAIL open %s: %s\n", dev, yau_error(&au));
            return 1;
        }
        printf("audio_alsa_test: SKIP (%s)\n", yau_error(&au));
        return g_failures ? 1 : 0;
    }
    end = yrt_now_ns() + 10000000000LL;
    while (yrt_now_ns() < end) {
        (void)yau_update(&au);
        yrt_sleep_ns(YRT_MS(20));
    }
    (void)yau_update(&au);
    yau_get_caps(&au, &c);
    yau_describe(&au, line, sizeof line);
    printf("%s\n", line);
    CHECK(c.pos_source == YAU_POS_DEVICE);
    CHECK(strstr(line, "alsa:status") != NULL);
    CHECK(strstr(line, "share=exclusive") != NULL);
    CHECK(c.xruns == 0);
    CHECK(c.fit_spread_ns > 0 && c.fit_spread_ns < 50000);
    CHECK(fabs(c.drift_ppm) < 100);
    t_now = yrt_now_ns();
    t_last = yau_time_of(&au, au.w);
    printf("frame written last plays %.2f ms from now\n", (double)(t_last - t_now) / 1e6);
    CHECK(t_last > t_now);
    CHECK(t_last < t_now + 1000000000LL);
    yau_close(&au);
    /* the other spelling of the same device */
    d.device = id;
    d.period = 0;
    CHECK(yau_open(&au, &d));
    if (yau_is_open(&au)) yau_close(&au);
    /* 3b */
    {
        static yau_capture cap;
        yau_capture_desc cd;
        const char* rs = getenv("YAU_ALSA_TEST_RATE");
        unsigned rate = rs && rs[0] ? (unsigned)atoi(rs) : 44100u;
        d.device = dev;
        d.format.rate = rate;
        if (yau_open(&au, &d)) {
            yau_get_caps(&au, &c);
            printf("exclusive at %u Hz: open at %u Hz\n", rate, (unsigned)c.rate);
            CHECK(c.rate == rate);
            yau_close(&au);
        } else {
            fprintf(stderr, "audio_alsa_test: FAIL exclusive at %u Hz (set YAU_ALSA_TEST_RATE to a rate the card "
                            "offers other than 48000): %s\n", rate, yau_error(&au));
            g_failures++;
        }
        d.format.rate = 12345;
        CHECK(!yau_open(&au, &d));
        printf("exclusive at 12345 Hz: %s\n", yau_error(&au));
        CHECK(strstr(yau_error(&au), "runs at") != NULL);
        CHECK(strstr(yau_error(&au), "does not offer the project rate") != NULL);
        if (yau_is_open(&au)) yau_close(&au);
        d.format.rate = 0;
        memset(&cd, 0, sizeof cd);
        cd.backend = YAU_BACKEND_ALSA;
        cd.exclusive = true;
        cd.device = dev;
        cd.format.rate = 12345;
        if (yau_capture_open(&cap, &cd)) {
            CHECK(!"an input at 12345 Hz opened");
            yau_capture_close(&cap);
        } else if (strstr(yau_capture_error(&cap), "runs at") || strstr(yau_capture_error(&cap), "convert")) {
            printf("input at 12345 Hz: %s\n", yau_capture_error(&cap));
            CHECK(strstr(yau_capture_error(&cap), "does not offer the project rate") != NULL);
        } else {
            printf("input at 12345 Hz: SKIP (%s)\n", yau_capture_error(&cap));
        }
        /* the plugin takes any rate it is asked for (docs/audio.md,
         * "Measured: the ALSA rate"), so only an open that asks for none
         * is refused; at 48000 Hz, the rate it asks for, it opens */
        if (rate == 48000 || access("/usr/bin/pactl", X_OK) != 0 || system("pactl info > /dev/null 2>&1") != 0
            || !default_is_plugin()) {
            printf("shared at %u Hz: SKIP (the rate is 48000 Hz, or ALSA's default is not a sound server's plugin)\n",
                   rate);
        } else {
            yau_desc sd;
            memset(&sd, 0, sizeof sd);
            sd.backend = YAU_BACKEND_ALSA;
            sd.format.sample = YAU_S16;
            sd.format.rate = rate;
            CHECK(!yau_open(&au, &sd));
            printf("shared at %u Hz: %s\n", rate, yau_error(&au));
            CHECK(strstr(yau_error(&au), "runs at 48000 Hz") != NULL);
            CHECK(strstr(yau_error(&au), "YAU_BACKEND_PULSE") != NULL);
            if (yau_is_open(&au)) yau_close(&au);
        }
    }
    /* 5 */
    part5();
    if (g_failures) return 1;
    printf("audio_alsa_test: all checks passed\n");
    return 0;
}
