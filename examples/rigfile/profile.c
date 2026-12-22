/* profile.c - list, check, create and change rig profiles (ysp/rigfile.h,
 * docs/device.md, "The rig profile file").
 *
 *   rigfile_profile [--rig NAME | --file PATH] [--dir DIR] [--canonical]
 *       Loads the profile (the user's profile.json, NAME.json, or PATH),
 *       checks every loopback and calibration file it names by SHA-256,
 *       and prints its roles, what the checks found, and its hash (the one
 *       a data file header copies). --canonical prints its canonical bytes
 *       instead.
 *   rigfile_profile --list [--dir DIR]
 *       The profiles (*.json) in the rig folder.
 *   rigfile_profile --new RIGNAME [--rig NAME | --file PATH] [--dir DIR]
 *       Writes an empty profile for the rig RIGNAME where there is none.
 *   rigfile_profile --bind ROLE FAMILY KEY [--rig NAME | --file PATH] [--dir DIR]
 *       Binds ROLE to the device at match key KEY (ysp/device.h, MATCH
 *       KEYS) of a ysp/box.h FAMILY, drops the role's old loopback
 *       numbers, and writes the profile. device_out_latency --list gives
 *       the keys of the serial ports. FAMILY lsl binds ROLE to a Lab
 *       Streaming Layer stream (ysp/net.h); net_stream_view --list gives
 *       the keys of the streams. FAMILY eyelink, pupil_neon or pupil_core
 *       binds ROLE to an eye tracker (ysp/eye.h; KEY eyelink:IPV4 or
 *       pupil_neon:HOST:PORT), mouse to ysp/eye.h's mouse emulation (KEY
 *       mouse:), webcam to its webcam tracker (KEY webcam: for the first
 *       camera or webcam:NAME, the camera's SDL name), dpx to a VPixx
 *       device (ysp/dpx.h; KEY dpx: or dpx:SERIAL). A binding to another
 *       family drops the options it refuses.
 *   rigfile_profile --option ROLE NAME VALUE [--rig NAME | --file PATH] [--dir DIR]
 *       Sets option NAME of ROLE (ysp/rigfile.h v0.7.0, yrig_set_option()):
 *       for example clock sdk, max_width_s 0.002 or tcp true on an eye
 *       tracker; camera_size '[1280, 720]', threads 2, workers 1 or cpus
 *       '[2, 3]' on a webcam; model VIEWPixx, pixel_mode rgb, rear true, debounce true
 *       or din '{"box": 31, "sync": 256, "active_low": 31}' on a dpx role;
 *       baud 115200 on a serial box. VALUE is JSON, a bare word a string;
 *       null removes the option. The load's checks refuse a value (1).
 *   rigfile_profile --pulse ROLE SECONDS [--rig NAME | --file PATH] [--dir DIR]
 *       Sets the fixed pulse width of ROLE (pulse_s, docs/device.md), for
 *       example 0.002; null removes it. The load's checks refuse a width
 *       (1): above 0 and at most 10 s, 100 ns to 4.294967295 s on a dpx
 *       role, and any width on a family without a pulse (lsl, eyelink,
 *       pupil_neon, pupil_core, mouse, webcam). SECONDS is a JSON number,
 *       rounded to the ns as the load rounds it; another word is a usage
 *       error (2), before the role is looked up.
 *   rigfile_profile --view DISTANCE_MM WIDTH_MM WIDTH_PX [--rig NAME | --file PATH] [--dir DIR]
 *       Sets the viewing geometry (ysp/rigfile.h v0.5.0, VIEWING
 *       GEOMETRY): the eye to the screen's center, the lit image's width,
 *       and the pixels across it, from a tape or a ruler; writes the
 *       profile and prints the pixels per degree.
 *   rigfile_profile --signal ROLE UNITS PER_COUNT DEVICE [--rig NAME | --file PATH] [--dir DIR]
 *       Sets the adapter of the signal role ROLE (ysp/rigfile.h v0.6.0,
 *       SIGNALS): a raw mouse, UNITS one of display_px, display_cm,
 *       display_deg, workspace_cm, device; PER_COUNT the scale per count,
 *       X or X,Y (a negative Y turns y up); DEVICE any or click. Other
 *       units drop the role's bounds, which were in the old ones; late_s
 *       stays. Edit the file for bounds and late_s.
 *   rigfile_profile --eye-signal ROLE TRACKER EYE UNITS [--rig NAME | --file PATH] [--dir DIR]
 *       Sets an eye adapter for the gaze signal role ROLE (ysp/rigfile.h
 *       v0.12.0): the gaze of TRACKER, an eye tracker role of the profile;
 *       EYE left, right or both; UNITS display_px (EyeLink, the mouse
 *       emulation) or device (Pupil's scene camera units). late_s stays;
 *       edit the file for it.
 *   rigfile_profile --unsignal ROLE [--rig NAME | --file PATH] [--dir DIR]
 *       Removes the signal role ROLE.
 *   rigfile_profile --audio DEVICE|null [--rig NAME | --file PATH] [--dir DIR]
 *       Sets the sound device the program plays to (ysp/rigfile.h v0.13.0,
 *       OUTPUTS): ysp/audio.h's desc.device, an id or a part of a name
 *       that only one device has (yau_list_devices(); the describe line's
 *       device= and id=). null removes it. The load's checks refuse a
 *       value (1): 1 to 255 bytes, no control character.
 *   rigfile_profile --monitor NAME|-|null [X,Y,W,H] [--rig NAME | --file PATH] [--dir DIR]
 *       Sets the display the program opens (OUTPUTS): its name as
 *       ysp/screen.h's yscr_displays() gives it ("-" for none), and its
 *       desktop bounds in pixels. Every part given must match one display,
 *       and only one. null removes it. Bounds that are not four integers
 *       are a usage error (2); the load's checks refuse a value (1).
 *   --dir DIR is a rig folder other than the user's (yrig_dir()).
 *
 * Exit code 0 when the profile is valid and every file it names checks; 3
 * when it is valid but a file is missing or changed (those roles run with
 * tier UNKNOWN); 1 when it is refused or cannot be read or written; 2 for
 * a usage error.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <dirent.h>
#endif

static yrig_profile g_p;

static void usage(void) {
    fprintf(stderr, "usage: rigfile_profile [--rig NAME | --file PATH] [--dir DIR] [--canonical]\n"
                    "       rigfile_profile --list [--dir DIR]\n"
                    "       rigfile_profile --new RIGNAME [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --bind ROLE FAMILY KEY [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --option ROLE NAME VALUE [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --pulse ROLE SECONDS|null [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --view DISTANCE_MM WIDTH_MM WIDTH_PX [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --signal ROLE UNITS PER_COUNT DEVICE [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --eye-signal ROLE TRACKER EYE UNITS [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --unsignal ROLE [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --audio DEVICE|null [--rig NAME | --file PATH] [--dir DIR]\n"
                    "       rigfile_profile --monitor NAME|-|null [X,Y,W,H] [--rig NAME | --file PATH] [--dir DIR]\n");
}

static int list(const char* dir) {
    int n = 0;
    printf("rig folder: %s\n", dir);
#if defined(_WIN32)
    {
        wchar_t w[700];
        WIN32_FIND_DATAW fd;
        HANDLE h;
        char pat[700];
        snprintf(pat, sizeof pat, "%s\\*.json", dir);
        if (!MultiByteToWideChar(CP_UTF8, 0, pat, -1, w, 700)) return 1;
        h = FindFirstFileW(w, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char name[600];
                if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL) > 0) {
                    printf("  %s\n", name);
                    n++;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
#else
    {
        DIR* d = opendir(dir);
        struct dirent* e;
        if (d) {
            while ((e = readdir(d)) != NULL) {
                size_t k = strlen(e->d_name);
                if (k > 5 && strcmp(e->d_name + k - 5, ".json") == 0) {
                    printf("  %s\n", e->d_name);
                    n++;
                }
            }
            closedir(d);
        }
    }
#endif
    if (!n) printf("  (no profiles)\n");
    return 0;
}

static void secs(char* out, size_t cap, int64_t ns) {
    snprintf(out, cap, "%s%lld.%09lld", ns < 0 ? "-" : "", (long long)((ns < 0 ? -ns : ns) / 1000000000),
             (long long)((ns < 0 ? -ns : ns) % 1000000000));
}

static int show(const yrig_profile* p, const char* path) {
    char hash[65], a[32], b[32];
    int i, k, bad = 0;
    printf("profile: %s\nrig: %s\nwritten: %s\nroles: %d\n", path, p->rig, p->written, p->n_roles);
    for (i = 0; i < p->n_roles; i++) {
        const yrig_role* r = &p->role[i];
        printf("  %-12s %-10s %s", r->name, r->family, r->key);
        if (r->baud) printf("  baud %u", (unsigned)r->baud);
        if (r->latched) printf("  latched");
        if (r->ftdi_latency_ns >= 0) printf("  ftdi %lld ms", (long long)(r->ftdi_latency_ns / 1000000));
        if (r->pulse_ns >= 0) { secs(a, sizeof a, r->pulse_ns); printf("  pulse %s s", a); }
        if ((r->family_id >= YRIG_FAMILY_EYELINK && r->family_id <= YRIG_FAMILY_PUPIL_CORE) || r->family_id == YRIG_FAMILY_MOUSE ||
            r->family_id == YRIG_FAMILY_WEBCAM) {
            if (r->eye.clock == YRIG_CLOCK_SDK) printf("  clock sdk");
            if (r->eye.max_width_ns >= 0) { secs(a, sizeof a, r->eye.max_width_ns); printf("  max_width %s s", a); }
            if (r->eye.tcp) printf("  tcp");
            if (r->eye.edf_off) printf("  edf off");
            if (r->eye.cam_w > 0) printf("  camera_size %dx%d", (int)r->eye.cam_w, (int)r->eye.cam_h);
            if (r->eye.threads > 0) printf("  threads %d", (int)r->eye.threads);
            if (r->eye.workers > 0) printf("  workers %d", (int)r->eye.workers);
            for (k = 0; k < 1024; k++)
                if ((r->eye.cpus[k / 64] >> (k % 64)) & 1) printf("  cpu %d", k);
        }
        if (r->family_id == YRIG_FAMILY_DPX) {
            static const char* const pm[4] = { "off", "rgb", "gb", "b" };
            if (r->dpx.model[0]) printf("  model %s", r->dpx.model);
            if (r->dpx.din_set)
                printf("  din box 0x%04x sync 0x%04x active_low 0x%04x", (unsigned)r->dpx.box_bits,
                       (unsigned)r->dpx.sync_bits, (unsigned)r->dpx.active_low);
            if (r->dpx.debounce) printf("  debounce");
            if (r->dpx.pixel_mode > 0 && r->dpx.pixel_mode < 4) printf("  pixel_mode %s", pm[r->dpx.pixel_mode]);
            if (r->dpx.rear) printf("  rear");
            if (r->dpx.ceiling) printf("  ceiling");
        }
        printf("\n");
        for (k = 0; k < r->n_buttons; k++) printf("               button %s = %s\n", r->buttons[k].code, r->buttons[k].name);
        if (r->latency.set) {
            secs(a, sizeof a, r->latency.median_ns);
            secs(b, sizeof b, r->latency.p95_ns);
            printf("               latency median %s s, p95 %s s, n %d, %s, file %.12s... %s\n", a, b, (int)r->latency.n, r->latency.date,
                   r->latency.sha256, yrig_check_name(r->latency.check));
            if (r->latency.check != YRIG_CHECK_OK) bad = 1;
        }
        if (r->bounds.set) {
            secs(a, sizeof a, r->bounds.lo_ns);
            secs(b, sizeof b, r->bounds.hi_ns);
            printf("               bounds %s to %s s, n %d, %s, file %.12s... %s\n", a, b, (int)r->bounds.n, r->bounds.date, r->bounds.sha256,
                   yrig_check_name(r->bounds.check));
            if (r->bounds.check != YRIG_CHECK_OK) bad = 1;
        }
    }
    if (p->display.set) {
        secs(a, sizeof a, p->display.onset_offset_ns);
        printf("display: onset offset %s s", a);
        if (p->display.calibration[0]) {
            printf(", calibration %s %s", p->display.calibration, yrig_check_name(p->display.check));
            if (p->display.check != YRIG_CHECK_OK) bad = 1;
        }
        printf("\n");
        if (p->display.latency.set) {
            const yrig_loopback* l = &p->display.latency;
            secs(a, sizeof a, l->p5_ns);
            secs(b, sizeof b, l->p95_ns);
            printf("               photodiode run p5 %s s, p95 %s s, n %d, %s, file %.12s... %s\n", a, b, (int)l->n, l->date, l->sha256,
                   yrig_check_name(l->check));
            if (l->check != YRIG_CHECK_OK) bad = 1;
        }
    }
    if (p->view.set)
        printf("view: %g mm away, %g mm across %d px: %.4f px/deg\n", p->view.distance_mm, p->view.width_mm, (int)p->view.width_px,
               yrig_ppd(p));
    for (i = 0; i < p->n_signals; i++) {
        const yrig_signal* s = &p->signal[i];
        if (s->adapter == YRIG_ADAPTER_EYE)
            printf("signal %-12s %s %s, role %s, eye %s", s->name, yrig_adapter_name(s->adapter), yrig_units_name(s->units), s->role,
                   yrig_eye_name(s->eye));
        else
            printf("signal %-12s %s %s, %g,%g per count, device %s", s->name, yrig_adapter_name(s->adapter), yrig_units_name(s->units),
                   s->per_count[0], s->per_count[1], s->device == YRIG_DEVICE_CLICK ? "click" : "any");
        if (s->bounded) printf(", bounds %g,%g to %g,%g", s->lo[0], s->lo[1], s->hi[0], s->hi[1]);
        if (s->late_ns >= 0) { secs(a, sizeof a, s->late_ns); printf(", late %s s", a); }
        printf("\n");
    }
    if (p->audio.set) printf("audio: device \"%s\"\n", p->audio.device);
    if (p->monitor.set) {
        printf("monitor:");
        if (p->monitor.name[0]) printf(" name \"%s\"", p->monitor.name);
        if (p->monitor.has_bounds)
            printf(" bounds %d,%d %dx%d", (int)p->monitor.x, (int)p->monitor.y, (int)p->monitor.w, (int)p->monitor.h);
        printf("\n");
    }
    for (i = 0; i < p->n_notes; i++) printf("note: %s\n", p->notes[i]);
    if (yrig_hash(p, hash) == YRIG_OK) printf("sha256 %s\n", hash);
    return bad ? 3 : 0;
}

int main(int argc, char** argv) {
    const char* name = NULL;
    const char* file = NULL;
    const char* dir_arg = NULL;
    const char* new_rig = NULL;
    const char* bind[3] = { NULL, NULL, NULL };
    const char* view[3] = { NULL, NULL, NULL };
    const char* opt[3] = { NULL, NULL, NULL };
    const char* pulse[2] = { NULL, NULL };
    const char* sig[4] = { NULL, NULL, NULL, NULL };
    const char* esig[4] = { NULL, NULL, NULL, NULL };
    const char* unsig = NULL;
    const char* audio = NULL;
    const char* mon[2] = { NULL, NULL };
    int changes, i, do_list = 0, canonical = 0, rc;
    char dir[600], path[700], err[512];
    for (i = 1; i < argc; i++) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--rig") == 0 && v) { name = v; i++; }
        else if (strcmp(a, "--file") == 0 && v) { file = v; i++; }
        else if (strcmp(a, "--dir") == 0 && v) { dir_arg = v; i++; }
        else if (strcmp(a, "--list") == 0) do_list = 1;
        else if (strcmp(a, "--canonical") == 0) canonical = 1;
        else if (strcmp(a, "--new") == 0 && v) { new_rig = v; i++; }
        else if (strcmp(a, "--bind") == 0 && i + 3 < argc) { bind[0] = argv[i + 1]; bind[1] = argv[i + 2]; bind[2] = argv[i + 3]; i += 3; }
        else if (strcmp(a, "--option") == 0 && i + 3 < argc) { opt[0] = argv[i + 1]; opt[1] = argv[i + 2]; opt[2] = argv[i + 3]; i += 3; }
        else if (strcmp(a, "--pulse") == 0 && i + 2 < argc) { pulse[0] = argv[i + 1]; pulse[1] = argv[i + 2]; i += 2; }
        else if (strcmp(a, "--view") == 0 && i + 3 < argc) { view[0] = argv[i + 1]; view[1] = argv[i + 2]; view[2] = argv[i + 3]; i += 3; }
        else if (strcmp(a, "--signal") == 0 && i + 4 < argc) {
            sig[0] = argv[i + 1]; sig[1] = argv[i + 2]; sig[2] = argv[i + 3]; sig[3] = argv[i + 4];
            i += 4;
        }
        else if (strcmp(a, "--eye-signal") == 0 && i + 4 < argc) {
            esig[0] = argv[i + 1]; esig[1] = argv[i + 2]; esig[2] = argv[i + 3]; esig[3] = argv[i + 4];
            i += 4;
        }
        else if (strcmp(a, "--unsignal") == 0 && v) { unsig = v; i++; }
        else if (strcmp(a, "--audio") == 0 && v) { audio = v; i++; }
        else if (strcmp(a, "--monitor") == 0 && v) {
            mon[0] = v;
            i++;
            /* bounds are optional; "-1920,0,..." starts with one '-', an option with two */
            if (i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0) { mon[1] = argv[i + 1]; i++; }
        }
        else { usage(); return 2; }
    }
    changes = (bind[0] != NULL) + (opt[0] != NULL) + (pulse[0] != NULL) + (view[0] != NULL) + (sig[0] != NULL) + (esig[0] != NULL) + (unsig != NULL) +
              (audio != NULL) + (mon[0] != NULL);
    if ((name && file) || (new_rig && changes) || changes > 1 || (do_list && (file || new_rig || changes))) {
        usage();
        return 2;
    }
    if (dir_arg) snprintf(dir, sizeof dir, "%s", dir_arg);
    else if (!file && yrig_dir(dir, sizeof dir) != YRIG_OK) {
        fprintf(stderr, "rigfile_profile: no rig folder: the config folder is missing, or another user can write it\n");
        return 1;
    }
    if (do_list) return list(dir);
    if (file) snprintf(path, sizeof path, "%s", file);
    else if (yrig_path(dir, name, path, sizeof path) != YRIG_OK) {
        fprintf(stderr, "rigfile_profile: \"%s\" is not a profile name (1 to 63 of A-Z a-z 0-9 _ -)\n", name);
        return 2;
    }
    rc = yrig_load_file(&g_p, path, err, sizeof err);
    if (new_rig) {
        if (rc != YRIG_ERR_MISSING) {
            fprintf(stderr, "rigfile_profile: %s exists; it is not replaced\n", path);
            return 1;
        }
        yrig_init(&g_p, new_rig);
    } else if (rc != YRIG_OK) {
        fprintf(stderr, "rigfile_profile: %s\n", err);
        return 1;
    }
    if (bind[0]) {
        int fam = yrig_family_id(bind[1]), k;
        if (!fam) {
            fprintf(stderr, "rigfile_profile: \"%s\" is not a family:", bind[1]);
            for (k = 1; k <= YBOX_FAMILY_LAST; k++) fprintf(stderr, " %s", ybox_family_name(k));
            for (k = YRIG_FAMILY_LSL; k <= YRIG_FAMILY_WEBCAM; k++) fprintf(stderr, " %s", yrig_family_name(k));
            fprintf(stderr, "\n");
            return 2;
        }
        rc = yrig_bind(&g_p, bind[0], fam, bind[2]);
        if (rc != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: cannot bind \"%s\": %s\n", bind[0],
                    rc == YRIG_ERR_FULL ? "the profile has its 32 roles" : "a role is 1 to 31 of A-Z a-z 0-9 _ . -, a key 1 to 159 bytes of UTF-8 with no control character; "
                    "a key that starts with lsl:, eyelink:, pupil_neon:, pupil_core:, mouse:, webcam: or dpx: "
                    "needs that family, an eyelink key a dotted IPv4 address, a pupil_neon or pupil_core key a host "
                    "and port (IPv6 for pupil_core only), a mouse key mouse: alone, a webcam key a camera name of at "
                    "most 127 bytes, a dpx key at most 79 bytes");
            return 2;
        }
    }
    if (opt[0]) {
        rc = yrig_set_option(&g_p, opt[0], opt[1], opt[2], err, sizeof err);
        if (rc != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: --option: %s\n", err);
            return rc == YRIG_ERR_ARG ? 2 : 1;
        }
    }
    if (pulse[0]) {
        yrig_role* r = yrig_find(&g_p, pulse[0]);
        int clear = strcmp(pulse[1], "null") == 0, prc = YJS_OK;
        int64_t ns = -1;
        /* the reader's conversion (yjs_fixed(), to the nearest ns), so the
         * width written is the width the next load reads */
        if (!clear) prc = yjs_parse_fixed(pulse[1], strlen(pulse[1]), 9, &ns);
        if (prc != YJS_OK && prc != YJS_ERR_RANGE) {
            fprintf(stderr, "rigfile_profile: --pulse takes ROLE and SECONDS (a JSON number) or null\n");
            return 2;
        }
        if (!r) {
            fprintf(stderr, "rigfile_profile: the profile has no role \"%s\"\n", pulse[0]);
            return 1;
        }
        /* in memory a negative width means none, which the writer leaves
         * out; the save's read-back checks the rest (range, family, dpx) */
        if (!clear && (prc != YJS_OK || ns <= 0)) {
            fprintf(stderr, "rigfile_profile: roles.%s.pulse_s: %s is out of range\n", r->name, pulse[1]);
            return 1;
        }
        r->pulse_ns = ns;
    }
    if (view[0]) {
        /* the same ranges as the file's, so a typo is refused here, not at the next load */
        char* e[3];
        double d = strtod(view[0], &e[0]), w = strtod(view[1], &e[1]);
        long px = strtol(view[2], &e[2], 10);
        if (*e[0] || *e[1] || *e[2] || !(d > 0.0 && d <= 100000.0) || !(w > 0.0 && w <= 100000.0) || px < 1 || px > 100000) {
            fprintf(stderr, "rigfile_profile: --view takes DISTANCE_MM and WIDTH_MM above 0 and at most 100000, "
                            "and WIDTH_PX 1 to 100000\n");
            return 2;
        }
        g_p.view.set = true;
        g_p.view.distance_mm = d;
        g_p.view.width_mm = w;
        g_p.view.width_px = (int32_t)px;
    }
    if (sig[0]) {
        int units = 0, k;
        double x, y;
        char* e;
        yrig_signal* s;
        for (k = 1; k <= 5; k++)
            if (strcmp(yrig_units_name(k), sig[1]) == 0) units = k;
        x = strtod(sig[2], &e);
        y = x;
        if (*e == ',') y = strtod(e + 1, &e);
        /* the ranges are the read-back's (yrig_save_file()); only the shape is checked here */
        if (!units || *e || e == sig[2] || (strcmp(sig[3], "any") != 0 && strcmp(sig[3], "click") != 0)) {
            fprintf(stderr, "rigfile_profile: --signal takes ROLE, UNITS (display_px, display_cm, display_deg, workspace_cm or "
                            "device), PER_COUNT (X or X,Y) and DEVICE (any or click)\n");
            return 2;
        }
        s = yrig_add_signal(&g_p, sig[0]);
        if (!s) {
            fprintf(stderr, "rigfile_profile: cannot set \"%s\": a role is 1 to 31 of A-Z a-z 0-9 _ . -, and a profile has at most %d "
                            "signals\n", sig[0], YRIG_MAX_SIGNALS);
            return 2;
        }
        if (s->units != units) s->bounded = false;   /* bounds in the old units mean nothing in the new */
        s->adapter = YRIG_ADAPTER_RAW_MOUSE;
        s->units = units;
        s->per_count[0] = x;
        s->per_count[1] = y;
        s->device = strcmp(sig[3], "click") == 0 ? YRIG_DEVICE_CLICK : YRIG_DEVICE_ANY;
        s->role[0] = '\0';   /* an eye signal's, which a raw mouse has not */
        s->eye = 0;
    }
    if (esig[0]) {
        int units = 0, eye = 0, k;
        yrig_signal* s;
        for (k = 1; k <= 5; k++)
            if (strcmp(yrig_units_name(k), esig[3]) == 0) units = k;
        for (k = 1; k <= 3; k++)
            if (strcmp(yrig_eye_name(k), esig[2]) == 0) eye = k;
        /* the role's checks are the read-back's (yrig_save_file()) */
        if (!units || !eye || strlen(esig[1]) >= sizeof s->role) {
            fprintf(stderr, "rigfile_profile: --eye-signal takes ROLE, TRACKER (a role of the profile), EYE (left, right or both) and "
                            "UNITS (display_px or device)\n");
            return 2;
        }
        s = yrig_add_signal(&g_p, esig[0]);
        if (!s) {
            fprintf(stderr, "rigfile_profile: cannot set \"%s\": a role is 1 to 31 of A-Z a-z 0-9 _ . -, and a profile has at most %d "
                            "signals\n", esig[0], YRIG_MAX_SIGNALS);
            return 2;
        }
        s->adapter = YRIG_ADAPTER_EYE;
        s->units = units;
        s->per_count[0] = s->per_count[1] = 1.0;
        s->bounded = false;
        s->device = YRIG_DEVICE_ANY;
        snprintf(s->role, sizeof s->role, "%s", esig[1]);
        s->eye = eye;
    }
    if (audio) {
        rc = yrig_set_audio(&g_p, strcmp(audio, "null") == 0 ? NULL : audio, err, sizeof err);
        if (rc != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: --audio: %s\n", err);
            return 1;
        }
    }
    if (mon[0]) {
        int32_t b[4];
        const char* nm = strcmp(mon[0], "-") == 0 || strcmp(mon[0], "null") == 0 ? NULL : mon[0];
        if (strcmp(mon[0], "null") == 0 && mon[1]) { usage(); return 2; }
        if (mon[1]) {
            const char* at = mon[1];
            char* e;
            int k;
            for (k = 0; k < 4; k++) {
                long x = strtol(at, &e, 10);
                /* the load's range comes after; this only keeps a long's value in an int32 */
                if (e == at || (k < 3 ? *e != ',' : *e != '\0') || x < -2000000000L || x > 2000000000L) {
                    fprintf(stderr, "rigfile_profile: --monitor takes NAME (or - for none) and optional bounds X,Y,W,H, four integers\n");
                    return 2;
                }
                b[k] = (int32_t)x;
                at = e + 1;
            }
        } else if (!nm && strcmp(mon[0], "null") != 0) {
            fprintf(stderr, "rigfile_profile: --monitor - needs bounds X,Y,W,H\n");
            return 2;
        }
        rc = yrig_set_monitor(&g_p, nm, mon[1] ? b : NULL, err, sizeof err);
        if (rc != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: --monitor: %s\n", err);
            return 1;
        }
    }
    if (unsig && !yrig_remove_signal(&g_p, unsig)) {
        fprintf(stderr, "rigfile_profile: the profile has no signal \"%s\"\n", unsig);
        return 1;
    }
    if (new_rig || changes) {
        if (yrig_save_file(&g_p, path, err, sizeof err) != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: %s\n", err);
            return 1;
        }
        printf("written: %s\n", path);
        rc = yrig_load_file(&g_p, path, err, sizeof err);
        if (rc != YRIG_OK) {
            fprintf(stderr, "rigfile_profile: %s\n", err);
            return 1;
        }
    }
    if (canonical) {
        static char buf[1 << 20];
        size_t n = yrig_write(&g_p, buf, sizeof buf);
        if (!n || n >= sizeof buf) return 1;
        fwrite(buf, 1, n, stdout);
        return 0;
    }
    return show(&g_p, path);
}
