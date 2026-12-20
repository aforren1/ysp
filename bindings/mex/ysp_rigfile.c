/* ysp_rigfile.c - MATLAB/Octave MEX binding for ysp/rigfile.h (builds to ysp_rigfile.<mexext>)
 *
 * Command dispatch: the first argument is a command string; 'load',
 * 'load_file', 'parse' and 'new' return a uint64 counter handle to a
 * profile, never reused.
 *
 *     p = ysp_rigfile('load');                   % the user's profile.json
 *     info = ysp_rigfile('info', p);             % rig, notes, hash, roles, view, ppd, signals, audio, monitor
 *     cellfun(@disp, info.notes);                % what the checks found
 *     h = ysp_device('open', ysp_rigfile('desc', p, 'resp'));
 *     src = ysp_rigfile('source', p, ysp_device('info', h));   % tier 't1' only when checked
 *     e = ysp_eye('open', ysp_rigfile('desc', p, 'gaze'));     % an eye tracker role
 *     x = ysp_dpx('open', ysp_rigfile('desc', p, 'io'));       % a VPixx role
 *     ysp_rigfile('close', p);
 *
 * A role's device opens through the MEX file of its header: 'desc' gives
 * the struct that ysp_device('open', ...), ysp_eye('open', ...) or
 * ysp_dpx('open', ...) takes (yrig_desc(), yrig_eye_desc(),
 * yrig_dpx_desc()), so the MEX files stay apart, as their headers' Python
 * distributions do. Every time is seconds; lengths are mm, as in the file.
 * Errors: ysp_rigfile:missing (no file, no role), :folder (no rig folder,
 * or one that another user can write), :json, :format, :io, :arg, :full.
 *
 * ENUMS: names in and out, from the tables ysp.rigfile's Python module
 * reads (ysp_rigfile_bind.h, bindings/share/): a role's family is a
 * ysp/box.h family name or 'lsl', 'eyelink', 'pupil_neon', 'pupil_core',
 * 'dpx', 'mouse', 'webcam'; a check is 'ok', 'missing', ...; a source's kind and tier are
 * ysp_device's names; an eye role's backend and clock ysp_eye's; a dpx
 * role's pixel_mode and model ysp_dpx's. A number is refused.
 *
 * Build with build.m.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define PM_MOD "ysp_rigfile"
#include "ysp_mex_util.h"
#include "ysp_mex_enum.h"

/* declarations only: ysp/rigfile.h then defines yrig_eye_desc() and
 * yrig_dpx_desc(), and nothing of the two is linked */
#include "ysp/eye.h"
#include "ysp/dpx.h"
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"
#include "ysp_input_enums.h"
#include "ysp_box_enums.h"
#include "../python/ysp_rigfile/ysp_rigfile_bind.h"

/* 2.0.0: enums as names in and out (family, check, kind, tier, clock,
 * pixel_mode, model), no family_id, *_name or 'check_name'; 'desc' for eye
 * and dpx roles. 1.2.0: role eye and dpx, 'set_option' (ysp/rigfile.h
 * v0.7.0); 1.1.0: info.signals (v0.6.0). 2.1.0: kinds 'user+1' to 'user+7'
 * in and out (the caller's 9 to 15). 2.2.0: families 'mouse' and 'webcam'
 * (ysp/rigfile.h v0.8.0); role eye has camera, camera_size, threads,
 * workers, cpus; 'desc' of a mouse role has no address, of a webcam role
 * is refused (ysp_eye opens no webcam). 2.3.0: 'desc' of a webcam role,
 * with a cam struct of what the rig names (ysp_eye 2.2.0 opens it). 2.4.0
 * (ysp/rigfile.h v0.9.0): role eye has edf, false when the program opens
 * no data file on an EyeLink Host PC. 2.4.1 (v0.10.0): the bind message
 * gives the lsl key rule. 2.4.2 (v0.10.1): a ' binds in any key that the
 * load takes; the message names control characters and UTF-8. 2.5.0
 * (v0.11.0): role eye has commands and restore, cell rows; 'desc' of an
 * eye role carries them for ysp_eye('open') (ysp_eye 2.4.0); 'set_option'
 * takes a cell array of strings as a JSON list. 3.0.0 (v0.11.1): 'desc' of
 * an eyelink role names the restore list eyelink_restore, the field of
 * ysp_eye 3.0.0's open; role eye keeps restore, the profile's option.
 * 3.1.0 (v0.12.0): info.signals has tracker and eye, the eye adapter's
 * role and eye ('left', 'right', 'both'; '' for a raw mouse); an eye
 * signal's per_count and device are empty. 3.2.0 (v0.13.0): info.audio
 * and info.monitor, the sound device and the display the program opens;
 * 'set_audio', 'clear_audio', 'set_monitor' and 'clear_monitor'. */
#define RM_BINDING_VERSION "3.2.0"

static void rm_destroy(void* p) { free(p); }

/* A string with no char(0): mxArrayToString stops at the first, so the
 * profile would keep a name the caller did not give. */
static char* rm_string(const mxArray* a, const char* what) {
    const mxChar* c;
    size_t i, n;
    if (!mxIsChar(a)) pm_err("arg", "%s must be a string", what);
    c = mxGetChars(a);
    n = mxGetNumberOfElements(a);
    for (i = 0; c && i < n; i++)
        if (!c[i]) pm_err("arg", "%s: char(0) is refused", what);
    return mxArrayToString(a);
}

static void rm_fail(int rc, const char* msg) {
    const char* id = rc != YRIG_OK ? ysp_enum_name(&yrb_err, rc) : NULL;
    pm_err(id ? id : "arg", "%s", msg && msg[0] ? msg : "ysp_rig: error");
}

/* A value for 'set_option' as the JSON text yrig_set_option() takes: [] is
 * null, a logical or real scalar a literal, a scalar struct of those an
 * object (din), a cell array of strings a list (commands, restore). A char value goes as it is, so the option keeps the file's
 * one set of checks. False when it does not fit in cap or has another
 * type. */
static bool rm_json(const mxArray* a, char* out, size_t cap, bool top) {
    size_t n = strlen(out);
    int k;
    if (n >= cap) return false;
    if (mxIsChar(a)) {
        char* s = mxArrayToString(a);
        const char* c;
        bool ok = s != NULL;
        if (ok && top) ok = (size_t)snprintf(out + n, cap - n, "%s", s) < cap - n;
        else if (ok) {   /* a string inside a struct: quoted, escaped */
            ok = n + 1 < cap;
            if (ok) out[n++] = '"';
            for (c = s; ok && *c; c++) {
                int w = (unsigned char)*c < 0x20 ? snprintf(out + n, cap - n, "\\u%04x", (unsigned)(unsigned char)*c)
                      : (*c == '"' || *c == '\\') ? snprintf(out + n, cap - n, "\\%c", *c) : snprintf(out + n, cap - n, "%c", *c);
                ok = w > 0 && (size_t)w < cap - n;
                n += ok ? (size_t)w : 0;
            }
            ok = ok && (size_t)snprintf(out + n, cap - n, "\"") < cap - n;
        }
        mxFree(s);
        return ok;
    }
    if (mxIsCell(a) && top) {   /* before the [] test: {} is an empty list */
        size_t i, cn = mxGetNumberOfElements(a);
        if ((size_t)snprintf(out + n, cap - n, "[") >= cap - n) return false;
        for (i = 0; i < cn; i++) {
            const mxArray* c = mxGetCell(a, (mwIndex)i);
            n = strlen(out);
            if (!c || !mxIsChar(c) || (i && (size_t)snprintf(out + n, cap - n, ", ") >= cap - n) || !rm_json(c, out, cap, false))
                return false;
        }
        n = strlen(out);
        return (size_t)snprintf(out + n, cap - n, "]") < cap - n;
    }
    if (mxIsEmpty(a)) return (size_t)snprintf(out + n, cap - n, "null") < cap - n;
    if (mxGetNumberOfElements(a) != 1) return false;
    if (mxIsLogical(a)) return (size_t)snprintf(out + n, cap - n, "%s", mxIsLogicalScalarTrue(a) ? "true" : "false") < cap - n;
    if (mxIsNumeric(a) && !mxIsComplex(a)) {
        double d = mxGetScalar(a);
        return isfinite(d) && (size_t)snprintf(out + n, cap - n, "%.17g", d) < cap - n;
    }
    if (mxIsStruct(a) && top) {
        int nf = mxGetNumberOfFields(a);
        if ((size_t)snprintf(out + n, cap - n, "{") >= cap - n) return false;
        for (k = 0; k < nf; k++) {
            const mxArray* f = mxGetFieldByNumber(a, 0, k);
            n = strlen(out);
            if (!f || (size_t)snprintf(out + n, cap - n, "%s\"%s\": ", k ? ", " : "", mxGetFieldNameByNumber(a, k)) >= cap - n ||
                mxIsStruct(f) || !rm_json(f, out, cap, false))
                return false;
        }
        n = strlen(out);
        return (size_t)snprintf(out + n, cap - n, "}") < cap - n;
    }
    return false;
}

static mxArray* rm_d(double v) { return mxCreateDoubleScalar(v); }
static mxArray* rm_empty(void) { return mxCreateDoubleMatrix(0, 0, mxREAL); }
static double rm_s(int64_t ns) { return (double)ns / 1e9; }

static mxArray* rm_lb(const yrig_loopback* lb, int latency) {
    static const char* fl[] = { "n", "p5", "median", "p95", "max", "date", "sha256", "check" };
    static const char* fb[] = { "n", "lo", "hi", "date", "sha256", "check" };
    mxArray* s;
    if (!lb->set) return rm_empty();
    if (latency) {
        s = mxCreateStructMatrix(1, 1, 8, fl);
        mxSetField(s, 0, "p5", rm_d(rm_s(lb->p5_ns)));
        mxSetField(s, 0, "median", rm_d(rm_s(lb->median_ns)));
        mxSetField(s, 0, "p95", rm_d(rm_s(lb->p95_ns)));
        mxSetField(s, 0, "max", rm_d(rm_s(lb->max_ns)));
    } else {
        s = mxCreateStructMatrix(1, 1, 6, fb);
        mxSetField(s, 0, "lo", rm_d(rm_s(lb->lo_ns)));
        mxSetField(s, 0, "hi", rm_d(rm_s(lb->hi_ns)));
    }
    mxSetField(s, 0, "n", rm_d(lb->n));
    mxSetField(s, 0, "date", mxCreateString(lb->date));
    mxSetField(s, 0, "sha256", mxCreateString(lb->sha256));
    mxSetField(s, 0, "check", pm_enum_out(&yrb_check, lb->check));
    return s;
}

static mxArray* rm_opt_s(int64_t ns) { return ns < 0 ? rm_empty() : rm_d(rm_s(ns)); }

/* A yrig_eye line list (commands, restore) as a cell row; empty lines are
 * none, as ysp/eye.h reads them. */
static mxArray* rm_lines(const char* s) {
    const char* p;
    mwSize n = 0, k = 0;
    mxArray* c;
    for (p = s; *p; p++)
        if (*p != '\n' && (p == s || p[-1] == '\n')) n++;
    c = mxCreateCellMatrix(1, n);
    while (*s) {
        size_t len = strcspn(s, "\n");
        if (len) {
            char buf[256];
            if (len >= sizeof buf) len = sizeof buf - 1;   /* the reader's limit is 240 */
            memcpy(buf, s, len);
            buf[len] = '\0';
            mxSetCell(c, k++, mxCreateString(buf));
        }
        s += strcspn(s, "\n");
        if (*s) s++;
    }
    return c;
}

/* [] off the eye families, so a script can test the family with isempty. */
static mxArray* rm_eye(const yrig_role* r) {
    static const char* f[] = { "host", "port", "serial", "clock", "max_width", "tcp",
                               "camera", "camera_size", "threads", "workers", "cpus", "edf", "commands", "restore" };
    mxArray *s, *cpus;
    int c, n = 0;
    if (!YRIG__EYE(r->family_id)) return rm_empty();
    s = mxCreateStructMatrix(1, 1, 14, f);
    mxSetField(s, 0, "host", mxCreateString(r->eye.host));
    mxSetField(s, 0, "port", rm_d(r->eye.port));
    mxSetField(s, 0, "serial", mxCreateString(r->eye.serial));
    mxSetField(s, 0, "clock", pm_enum_out(&yrb_clock, r->eye.clock == YRIG_CLOCK_SDK ? YEYE_CLOCK_SDK : YEYE_CLOCK_BRACKET));
    mxSetField(s, 0, "max_width", rm_opt_s(r->eye.max_width_ns));
    mxSetField(s, 0, "tcp", mxCreateLogicalScalar(r->eye.tcp));
    /* the option as the profile spells it: false turns the EDF off */
    mxSetField(s, 0, "edf", mxCreateLogicalScalar(!r->eye.edf_off));
    mxSetField(s, 0, "commands", rm_lines(r->eye.commands));
    mxSetField(s, 0, "restore", rm_lines(r->eye.restore));
    mxSetField(s, 0, "camera", mxCreateString(r->eye.camera));
    if (r->eye.cam_w > 0 && r->eye.cam_h > 0) {
        mxArray* wh = mxCreateDoubleMatrix(1, 2, mxREAL);
        mxGetPr(wh)[0] = r->eye.cam_w;
        mxGetPr(wh)[1] = r->eye.cam_h;
        mxSetField(s, 0, "camera_size", wh);
    } else
        mxSetField(s, 0, "camera_size", rm_empty());
    mxSetField(s, 0, "threads", r->eye.threads > 0 ? rm_d(r->eye.threads) : rm_empty());
    mxSetField(s, 0, "workers", r->eye.workers > 0 ? rm_d(r->eye.workers) : rm_empty());
    for (c = 0; c < 1024; c++) n += (r->eye.cpus[c / 64] >> (c % 64)) & 1;
    cpus = mxCreateDoubleMatrix(1, (mwSize)n, mxREAL);
    for (c = 0, n = 0; c < 1024; c++)
        if ((r->eye.cpus[c / 64] >> (c % 64)) & 1) mxGetPr(cpus)[n++] = c;
    mxSetField(s, 0, "cpus", cpus);
    return s;
}

static mxArray* rm_dpx(const yrig_role* r) {
    static const char* f[] = { "model", "din", "debounce", "pixel_mode", "rear", "ceiling" };
    static const char* fd[] = { "box", "sync", "active_low" };
    const yrig_dpx* d = &r->dpx;
    mxArray* s;
    int mv;
    if (r->family_id != YRIG_FAMILY_DPX) return rm_empty();
    s = mxCreateStructMatrix(1, 1, 6, f);
    /* ysp_dpx's model name ('viewpixx'); '' for any */
    mv = yrb_model_value(d->model);
    mxSetField(s, 0, "model", mv < 0 ? mxCreateString("") : pm_enum_out(&yrb_model, mv));
    if (d->din_set) {
        mxArray* din = mxCreateStructMatrix(1, 1, 3, fd);
        mxSetField(din, 0, "box", rm_d(d->box_bits));
        mxSetField(din, 0, "sync", rm_d(d->sync_bits));
        mxSetField(din, 0, "active_low", rm_d(d->active_low));
        mxSetField(s, 0, "din", din);
    } else {
        mxSetField(s, 0, "din", rm_empty());
    }
    mxSetField(s, 0, "debounce", mxCreateLogicalScalar(d->debounce));
    mxSetField(s, 0, "pixel_mode", pm_enum_out(&yrb_pixel, yrb_pixel_value(d->pixel_mode)));
    mxSetField(s, 0, "rear", mxCreateLogicalScalar(d->rear));
    mxSetField(s, 0, "ceiling", mxCreateLogicalScalar(d->ceiling));
    return s;
}

static void rm_role_into(mxArray* s, size_t k, const yrig_role* r) {
    static const char* fbtn[] = { "code", "name" };
    mxArray* b = mxCreateStructMatrix(1, (size_t)r->n_buttons, 2, fbtn);
    int i;
    for (i = 0; i < r->n_buttons && i < YRIG_MAX_BUTTONS; i++) {
        mxSetField(b, (size_t)i, "code", mxCreateString(r->buttons[i].code));
        mxSetField(b, (size_t)i, "name", mxCreateString(r->buttons[i].name));
    }
    mxSetField(s, k, "name", mxCreateString(r->name));
    mxSetField(s, k, "family", pm_enum_out(yrb_family_set(r->family_id) ? yrb_family_set(r->family_id) : &yrb_family,
                                           r->family_id));
    mxSetField(s, k, "key", mxCreateString(r->key));
    mxSetField(s, k, "baud", rm_d(r->baud));
    mxSetField(s, k, "latched", mxCreateLogicalScalar(r->latched));
    mxSetField(s, k, "ftdi_latency", rm_opt_s(r->ftdi_latency_ns));
    mxSetField(s, k, "pulse", rm_opt_s(r->pulse_ns));
    mxSetField(s, k, "buttons", b);
    mxSetField(s, k, "latency", rm_lb(&r->latency, 1));
    mxSetField(s, k, "bounds", rm_lb(&r->bounds, 0));
    mxSetField(s, k, "eye", rm_eye(r));
    mxSetField(s, k, "dpx", rm_dpx(r));
}

static const char* rm_role_fields[] = { "name", "family", "key", "baud", "latched", "ftdi_latency", "pulse",
                                        "buttons", "latency", "bounds", "eye", "dpx" };
#define RM_ROLE_NF ((int)(sizeof rm_role_fields / sizeof rm_role_fields[0]))

static mxArray* rm_info(const yrig_profile* p) {
    static const char* f[] = { "rig", "written", "dir", "notes", "hash", "ppd", "view", "display", "roles", "signals",
                               "audio", "monitor" };
    static const char* fs[] = { "name", "adapter", "units", "per_count", "device", "lo", "hi", "late", "tracker", "eye" };
    static const char* fv[] = { "distance_mm", "width_mm", "width_px" };
    static const char* fd[] = { "onset_offset", "latency", "calibration", "calibration_sha256", "calibration_check" };
    static const char* fa[] = { "device" };
    static const char* fm[] = { "name", "bounds" };
    mxArray* s = mxCreateStructMatrix(1, 1, 12, f);
    mxArray *notes, *roles, *sigs;
    char hex[65];
    int i;
    mxSetField(s, 0, "rig", mxCreateString(p->rig));
    mxSetField(s, 0, "written", mxCreateString(p->written));
    mxSetField(s, 0, "dir", mxCreateString(p->dir));
    notes = mxCreateCellMatrix(1, (size_t)p->n_notes);
    for (i = 0; i < p->n_notes && i < YRIG_MAX_NOTES; i++) mxSetCell(notes, (size_t)i, mxCreateString(p->notes[i]));
    mxSetField(s, 0, "notes", notes);
    mxSetField(s, 0, "hash", mxCreateString(yrig_hash(p, hex) == YRIG_OK ? hex : ""));
    mxSetField(s, 0, "ppd", rm_d(yrig_ppd(p)));
    if (p->view.set) {
        mxArray* v = mxCreateStructMatrix(1, 1, 3, fv);
        mxSetField(v, 0, "distance_mm", rm_d(p->view.distance_mm));
        mxSetField(v, 0, "width_mm", rm_d(p->view.width_mm));
        mxSetField(v, 0, "width_px", rm_d(p->view.width_px));
        mxSetField(s, 0, "view", v);
    } else {
        mxSetField(s, 0, "view", rm_empty());
    }
    if (p->display.set) {
        mxArray* d = mxCreateStructMatrix(1, 1, 5, fd);
        mxSetField(d, 0, "onset_offset", rm_d(rm_s(p->display.onset_offset_ns)));
        mxSetField(d, 0, "latency", rm_lb(&p->display.latency, 1));
        mxSetField(d, 0, "calibration", mxCreateString(p->display.calibration));
        mxSetField(d, 0, "calibration_sha256", mxCreateString(p->display.calibration_sha256));
        mxSetField(d, 0, "calibration_check", pm_enum_out(&yrb_check, p->display.check));
        mxSetField(s, 0, "display", d);
    } else {
        mxSetField(s, 0, "display", rm_empty());
    }
    roles = mxCreateStructMatrix(1, (size_t)p->n_roles, RM_ROLE_NF, rm_role_fields);
    for (i = 0; i < p->n_roles && i < YRIG_MAX_ROLES; i++) rm_role_into(roles, (size_t)i, &p->role[i]);
    mxSetField(s, 0, "roles", roles);
    sigs = mxCreateStructMatrix(1, (size_t)p->n_signals, 10, fs);
    for (i = 0; i < p->n_signals && i < YRIG_MAX_SIGNALS; i++) {
        const yrig_signal* g = &p->signal[i];
        bool eye = g->adapter == YRIG_ADAPTER_EYE;
        mxSetField(sigs, (size_t)i, "name", mxCreateString(g->name));
        mxSetField(sigs, (size_t)i, "adapter", pm_enum_out(&yrb_adapter, g->adapter));
        mxSetField(sigs, (size_t)i, "units", pm_enum_out(&yrb_units, g->units));
        /* an eye signal has no scale and no mouse; a raw mouse no tracker */
        if (eye) {
            mxSetField(sigs, (size_t)i, "per_count", rm_empty());
            mxSetField(sigs, (size_t)i, "device", rm_empty());
            mxSetField(sigs, (size_t)i, "tracker", mxCreateString(g->role));
            mxSetField(sigs, (size_t)i, "eye", pm_enum_out(&yrb_eye, g->eye));
        } else {
            mxArray* pc = mxCreateDoubleMatrix(1, 2, mxREAL);
            mxGetPr(pc)[0] = g->per_count[0];
            mxGetPr(pc)[1] = g->per_count[1];
            mxSetField(sigs, (size_t)i, "per_count", pc);
            mxSetField(sigs, (size_t)i, "device", pm_enum_out(&yrb_sigdev, g->device));
            mxSetField(sigs, (size_t)i, "tracker", mxCreateString(""));
            mxSetField(sigs, (size_t)i, "eye", mxCreateString(""));
        }
        if (g->bounded) {
            mxArray* lo = mxCreateDoubleMatrix(1, 2, mxREAL);
            mxArray* hi = mxCreateDoubleMatrix(1, 2, mxREAL);
            mxGetPr(lo)[0] = g->lo[0]; mxGetPr(lo)[1] = g->lo[1];
            mxGetPr(hi)[0] = g->hi[0]; mxGetPr(hi)[1] = g->hi[1];
            mxSetField(sigs, (size_t)i, "lo", lo);
            mxSetField(sigs, (size_t)i, "hi", hi);
        } else {
            mxSetField(sigs, (size_t)i, "lo", rm_empty());
            mxSetField(sigs, (size_t)i, "hi", rm_empty());
        }
        mxSetField(sigs, (size_t)i, "late", rm_opt_s(g->late_ns));
    }
    mxSetField(s, 0, "signals", sigs);
    /* OUTPUTS (v0.13.0): [] when the profile does not say; a monitor's name
     * '' and bounds [] for the field it leaves out, as 'find_display' takes them */
    if (p->audio.set) {
        mxArray* a = mxCreateStructMatrix(1, 1, 1, fa);
        mxSetField(a, 0, "device", mxCreateString(p->audio.device));
        mxSetField(s, 0, "audio", a);
    } else {
        mxSetField(s, 0, "audio", rm_empty());
    }
    if (p->monitor.set) {
        mxArray* m = mxCreateStructMatrix(1, 1, 2, fm);
        mxSetField(m, 0, "name", mxCreateString(p->monitor.name));
        if (p->monitor.has_bounds) {
            mxArray* b = mxCreateDoubleMatrix(1, 4, mxREAL);
            mxGetPr(b)[0] = p->monitor.x;
            mxGetPr(b)[1] = p->monitor.y;
            mxGetPr(b)[2] = p->monitor.w;
            mxGetPr(b)[3] = p->monitor.h;
            mxSetField(m, 0, "bounds", b);
        } else {
            mxSetField(m, 0, "bounds", rm_empty());
        }
        mxSetField(s, 0, "monitor", m);
    } else {
        mxSetField(s, 0, "monitor", rm_empty());
    }
    return s;
}

static mxArray* rm_source(const yin_source* src) {
    static const char* f[] = { "kind", "tier", "partial", "device", "lo", "hi", "note" };
    mxArray* s = mxCreateStructMatrix(1, 1, 7, f);
    mxSetField(s, 0, "kind", pm_enum_out(&ysp_input_kind, src->kind));
    mxSetField(s, 0, "tier", pm_enum_out(&ysp_input_tier, src->tier));
    mxSetField(s, 0, "partial", mxCreateLogicalScalar(src->partial != 0));
    mxSetField(s, 0, "device", rm_d(src->device));
    mxSetField(s, 0, "lo", rm_d(rm_s(src->lo_ns)));
    mxSetField(s, 0, "hi", rm_d(rm_s(src->hi_ns)));
    mxSetField(s, 0, "note", mxCreateString(src->note ? src->note : ""));
    return s;
}

/* A family name from either table; a number is refused. */
static int rm_family(const mxArray* a) {
    char list[512];
    size_t n;
    int f;
    if (mxIsChar(a)) {
        char* s = pm_string(a, "family");
        if (yrb_family_value(s, &f) == 0) return f;
    }
    ysp_enum_list(&ysp_box_family, list, sizeof list);
    n = strlen(list);
    if (n + 2 < sizeof list) {
        list[n++] = ',';
        list[n++] = ' ';
        ysp_enum_list(&yrb_family, list + n, sizeof list - n);
    }
    pm_err("arg", "family: a name, one of %s", list);
    return 0;
}

/* ysp_eye('open')'s cam struct for a webcam role (yrig_eye_cam_desc()):
 * only the fields the rig names, so the rest stays ysp_eye's default;
 * model_dir and the calibration's settings are the caller's to add. */
static mxArray* rm_desc_cam(yrig_profile* p, const char* name) {
    yeye_cam_desc c;
    char err[256];
    mxArray* s;
    int rc, k, n = 0;
    memset(&c, 0, sizeof c);
    err[0] = '\0';
    rc = yrig_eye_cam_desc(p, name, &c, err, sizeof err);
    if (rc != YRIG_OK) rm_fail(rc, err);
    s = mxCreateStructMatrix(1, 1, 0, NULL);
    if (c.max_w > 0) {
        mxAddField(s, "max_w");
        mxSetField(s, 0, "max_w", rm_d(c.max_w));
        mxAddField(s, "max_h");
        mxSetField(s, 0, "max_h", rm_d(c.max_h));
    }
    if (c.threads > 0) {
        mxAddField(s, "threads");
        mxSetField(s, 0, "threads", rm_d(c.threads));
    }
    if (c.workers > 0) {
        mxAddField(s, "workers");
        mxSetField(s, 0, "workers", rm_d(c.workers));
    }
    for (k = 0; k < 1024; k++) n += (int)(c.cpus[k / 64] >> (k % 64) & 1u);
    if (n > 0) {
        mxArray* v = mxCreateDoubleMatrix(1, (mwSize)n, mxREAL);
        double* d = mxGetPr(v);
        for (k = 0; k < 1024; k++)
            if (c.cpus[k / 64] >> (k % 64) & 1u) *d++ = k;
        mxAddField(s, "cpus");
        mxSetField(s, 0, "cpus", v);
    }
    if (c.ppd > 0.0f) {
        mxAddField(s, "ppd");
        mxSetField(s, 0, "ppd", rm_d(c.ppd));
    }
    return s;
}

/* The struct of ysp_eye('open', ...) for an eye role (yrig_eye_desc()). */
static mxArray* rm_desc_eye(yrig_profile* p, const char* name) {
    static const char* f[] = { "backend", "port", "role", "clock", "neon_tcp" };
    yeye_desc d;
    char err[256];
    mxArray* s;
    int rc;
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_eye_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) rm_fail(rc, err);
    /* address, serial and max_width only when the rig names them (the
     * mouse has no address): ysp_eye('open') refuses [] for them, so leave
     * the fields out instead */
    s = mxCreateStructMatrix(1, 1, 5, f);
    mxSetField(s, 0, "backend", pm_enum_out(&yrb_backend, d.backend));
    if (d.address) {
        mxAddField(s, "address");
        mxSetField(s, 0, "address", mxCreateString(d.address));
    }
    mxSetField(s, 0, "port", rm_d(d.port));
    mxSetField(s, 0, "role", mxCreateString(d.role ? d.role : ""));
    mxSetField(s, 0, "clock", pm_enum_out(&yrb_clock, d.clock));
    mxSetField(s, 0, "neon_tcp", mxCreateLogicalScalar(d.neon_tcp));
    if (d.serial) {
        mxAddField(s, "serial");
        mxSetField(s, 0, "serial", mxCreateString(d.serial));
    }
    if (d.max_width_ns > 0) {
        mxAddField(s, "max_width");
        mxSetField(s, 0, "max_width", rm_d(rm_s(d.max_width_ns)));
    }
    if (d.commands) {   /* a cell row, as ysp_eye('open') takes it */
        mxAddField(s, "commands");
        mxSetField(s, 0, "commands", rm_lines(d.commands));
    }
    if (d.eyelink_restore) {
        mxAddField(s, "eyelink_restore");
        mxSetField(s, 0, "eyelink_restore", rm_lines(d.eyelink_restore));
    }
    if (d.backend == YEYE_BACKEND_WEBCAM) {
        mxAddField(s, "cam");
        mxSetField(s, 0, "cam", rm_desc_cam(p, name));
    }
    return s;
}

/* The struct of ysp_dpx('open', ...) for a dpx role (yrig_dpx_desc()). The
 * trigger width has no open field: it is the role's pulse, for
 * ysp_dpx('pulse', ...); pixel_mode, rear and ceiling are the role's too,
 * for ysp_dpx('pixel_mode', ...) and ysp_dpx('orient', ...) after the open. */
static mxArray* rm_desc_dpx(yrig_profile* p, const char* name) {
    static const char* f[] = { "role", "key", "debounce" };
    ydpx_desc d;
    char err[256];
    mxArray* s;
    int rc;
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_dpx_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) rm_fail(rc, err);
    s = mxCreateStructMatrix(1, 1, 3, f);
    mxSetField(s, 0, "role", mxCreateString(d.role ? d.role : ""));
    mxSetField(s, 0, "key", mxCreateString(d.key ? d.key : "dpx:"));
    mxSetField(s, 0, "debounce", mxCreateLogicalScalar(d.debounce));
    if (d.din_custom) {
        mxAddField(s, "box_bits");
        mxSetField(s, 0, "box_bits", rm_d(d.box_bits));
        mxAddField(s, "sync_bits");
        mxSetField(s, 0, "sync_bits", rm_d(d.sync_bits));
        mxAddField(s, "active_low");
        mxSetField(s, 0, "active_low", rm_d(d.active_low));
    }
    return s;
}

static yrig_profile* rm_new(void) {
    yrig_profile* p = (yrig_profile*)calloc(1, sizeof *p);
    if (!p) pm_err("memory", "out of memory");
    return p;
}

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    char* cmd;
    char err[512];
    yrig_profile* p;
    int rc;
    pm_destroy = rm_destroy;
    if (nrhs < 1 || !mxIsChar(prhs[0])) pm_err("usage", "first argument must be a command string");
    cmd = mxArrayToString(prhs[0]);
    err[0] = '\0';

    if (strcmp(cmd, "version") == 0) {
        plhs[0] = mxCreateString(RM_BINDING_VERSION);
        if (nlhs > 1) plhs[1] = mxCreateString(yrig_version());
        return;
    }
    if (strcmp(cmd, "dir") == 0 || strcmp(cmd, "path") == 0) {
        char d[512], path[700];
        if (yrig_dir(d, sizeof d) != YRIG_OK)
            rm_fail(YRIG_ERR_FOLDER, "no rig folder: the user's config folder is not set, or another user can write it");
        if (cmd[0] == 'd') { plhs[0] = mxCreateString(d); return; }
        rc = yrig_path(d, nrhs > 1 ? pm_string(prhs[1], "name") : NULL, path, sizeof path);
        if (rc != YRIG_OK) rm_fail(rc, "path: a profile name is 1 to 63 of A-Z a-z 0-9 _ -");
        plhs[0] = mxCreateString(path);
        return;
    }
    if (strcmp(cmd, "load") == 0 || strcmp(cmd, "load_file") == 0 || strcmp(cmd, "parse") == 0 ||
        strcmp(cmd, "new") == 0) {
        char* a1 = nrhs > 1 && !mxIsEmpty(prhs[1]) ? pm_string(prhs[1], cmd[0] == 'p' ? "text" : "name") : NULL;
        if ((strcmp(cmd, "load_file") == 0 || cmd[0] == 'p') && !a1) pm_err("usage", "ysp_rigfile('%s', %s)", cmd, cmd[0] == 'p' ? "text, [dir]" : "path");
        p = rm_new();
        if (cmd[0] == 'n') {
            if (a1 && (strlen(a1) < 1 || strlen(a1) > 63)) { free(p); pm_err("arg", "rig: 1 to 63 bytes"); }
            yrig_init(p, a1 ? a1 : "rig");
            rc = YRIG_OK;
        } else if (strcmp(cmd, "load") == 0) {
            rc = yrig_load(p, a1, err, sizeof err);
        } else if (cmd[0] == 'l') {
            rc = yrig_load_file(p, a1, err, sizeof err);
        } else {
            char* dir = nrhs > 2 && !mxIsEmpty(prhs[2]) ? pm_string(prhs[2], "dir") : NULL;
            rc = yrig_parse(p, a1, strlen(a1), dir, err, sizeof err);
        }
        if (rc != YRIG_OK) { free(p); rm_fail(rc, err); }
        plhs[0] = pm_handle_out(pm_register(p));
        return;
    }

    pm_nargs(nrhs, 2, "ysp_rigfile(command, profile, ...)");
    p = (yrig_profile*)pm_lookup(prhs[1]);
    if (strcmp(cmd, "close") == 0) { pm_unregister(p); free(p); return; }
    if (strcmp(cmd, "info") == 0) { plhs[0] = rm_info(p); return; }
    if (strcmp(cmd, "hash") == 0) {
        char hex[65];
        if (yrig_hash(p, hex) != YRIG_OK) rm_fail(YRIG_ERR_FORMAT, "hash: the profile has a value the format cannot hold");
        plhs[0] = mxCreateString(hex);
        return;
    }
    if (strcmp(cmd, "text") == 0) {
        size_t n = yrig_write(p, NULL, 0);
        char* buf;
        if (n == 0) rm_fail(YRIG_ERR_FORMAT, "text: the profile has a value the format cannot hold");
        buf = (char*)mxMalloc(n + 1);
        (void)yrig_write(p, buf, n + 1);
        plhs[0] = mxCreateString(buf);
        return;
    }
    if (strcmp(cmd, "role") == 0) {
        const yrig_role* r;
        char* name;
        pm_nargs(nrhs, 3, "r = ysp_rigfile('role', p, name)");
        name = pm_string(prhs[2], "name");
        r = yrig_find(p, name);
        if (!r) pm_err("missing", "the rig profile \"%s\" has no role \"%.31s\"", p->rig, name);
        plhs[0] = mxCreateStructMatrix(1, 1, RM_ROLE_NF, rm_role_fields);
        rm_role_into(plhs[0], 0, r);
        return;
    }
    if (strcmp(cmd, "desc") == 0) {
        static const char* f[] = { "role", "family", "key", "baud", "latched", "pulse" };
        ydev_desc d;
        const yrig_role* r;
        char* name;
        pm_nargs(nrhs, 3, "desc = ysp_rigfile('desc', p, role)");
        name = pm_string(prhs[2], "role");
        r = yrig_find(p, name);
        if (r && YRIG__EYE(r->family_id)) {
            plhs[0] = rm_desc_eye(p, name);
            return;
        }
        if (r && r->family_id == YRIG_FAMILY_DPX) {
            plhs[0] = rm_desc_dpx(p, name);
            return;
        }
        memset(&d, 0, sizeof d);
        rc = yrig_desc(p, name, &d, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);
        /* pulse only when the rig fixes it: ysp_device('open') reads [] as
         * the default, so leave the field out instead */
        plhs[0] = mxCreateStructMatrix(1, 1, d.pulse_ns > 0 ? 6 : 5, f);
        mxSetField(plhs[0], 0, "role", mxCreateString(d.role));
        mxSetField(plhs[0], 0, "family", pm_enum_out(&ysp_box_family, d.family));
        mxSetField(plhs[0], 0, "key", mxCreateString(d.key));
        mxSetField(plhs[0], 0, "baud", rm_d(d.baud));
        mxSetField(plhs[0], 0, "latched", mxCreateLogicalScalar(d.latched));
        if (d.pulse_ns > 0) mxSetField(plhs[0], 0, "pulse", rm_d(rm_s(d.pulse_ns)));
        return;
    }
    if (strcmp(cmd, "source") == 0) {
        yin_source s;
        pm_nargs(nrhs, 3, "src = ysp_rigfile('source', p, role_or_device_info)");
        if (mxIsChar(prhs[2])) {
            memset(&s, 0, sizeof s);
            s = yrig_source_role(p, pm_string(prhs[2], "role"), s);
        } else {
            /* ysp_device('info', h): role, family, kind, device, the fields
             * ydev_source() reads */
            const mxArray* a = prhs[2];
            const mxArray *r, *f, *k, *dv;
            ydev_device* dev;
            if (!mxIsStruct(a) || !(r = mxGetField(a, 0, "role")) || !(f = mxGetField(a, 0, "family")) ||
                !(k = mxGetField(a, 0, "kind")) || !(dv = mxGetField(a, 0, "device")))
                pm_err("arg", "source: a role name, or the struct of ysp_device('info', h)");
            dev = (ydev_device*)mxCalloc(1, sizeof *dev);
            dev->d.role = pm_string(r, "role");
            dev->d.family = pm_enum_arg(f, &ysp_box_family, "family");
            dev->d.kind = pm_enum_arg(k, &ysp_input_kind, "kind");
            dev->d.device = (uint32_t)pm_int(dv, "device");
            s = yrig_source(p, dev);
        }
        plhs[0] = rm_source(&s);
        return;
    }
    if (strcmp(cmd, "bind") == 0) {
        pm_nargs(nrhs, 5, "ysp_rigfile('bind', p, role, family, key)");
        rc = yrig_bind(p, pm_string(prhs[2], "role"), rm_family(prhs[3]), pm_string(prhs[4], "key"));
        if (rc == YRIG_ERR_FULL) rm_fail(rc, "bind: the profile has 32 roles (YRIG_MAX_ROLES)");
        if (rc == YRIG_ERR_FORMAT) {
            /* rigfile.h v0.12.0: the one format refusal of a bind */
            int i;
            const char* role = pm_string(prhs[2], "role");
            for (i = 0; i < p->n_signals; i++)
                if (p->signal[i].adapter == YRIG_ADAPTER_EYE && strcmp(p->signal[i].role, role) == 0)
                    rm_fail(rc, "bind: an eye signal reads the role: an eye tracker family only, or remove the signal first");
        }
        if (rc != YRIG_OK)
            rm_fail(rc, "bind: a role name of 1 to 31 of A-Z a-z 0-9 _ . -, a key below 160 bytes of UTF-8 without a control character "
                        "(an lsl key: no field, %XX decoded, with a control byte or both ' and \"); "
                        "'lsl:', 'eyelink:', 'pupil_neon:', 'pupil_core:', 'dpx:', 'mouse:' and 'webcam:' keys for "
                        "their own family only, an eyelink key a dotted IPv4 address, a pupil_neon or pupil_core key "
                        "a host and port (IPv6 for pupil_core only), a dpx key below 80 bytes, a mouse key 'mouse:' "
                        "alone, a webcam key a camera name below 128 bytes");
        return;
    }
    if (strcmp(cmd, "remove") == 0) {
        /* false when there was no such role, or an eye signal reads it
         * (rigfile.h v0.12.0: remove or change the signal first) */
        pm_nargs(nrhs, 3, "removed = ysp_rigfile('remove', p, role)");
        plhs[0] = mxCreateLogicalScalar(yrig_remove(p, pm_string(prhs[2], "role")));
        return;
    }
    if (strcmp(cmd, "set_option") == 0) {
        static char v[4096];
        pm_nargs(nrhs, 5, "ysp_rigfile('set_option', p, role, name, value)");
        v[0] = '\0';
        if (!rm_json(prhs[4], v, sizeof v, true))
            pm_err("arg", "set_option: value is a string (JSON, a bare word a string), [], a logical or real scalar, "
                          "a scalar struct of those, or a cell array of strings, below 4096 bytes as JSON");
        rc = yrig_set_option(p, pm_string(prhs[2], "role"), pm_string(prhs[3], "name"), v, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);
        return;
    }
    if (strcmp(cmd, "set_view") == 0) {
        double dist, width, px;
        pm_nargs(nrhs, 5, "ysp_rigfile('set_view', p, distance_mm, width_mm, width_px)");
        dist = pm_finite(prhs[2], "distance_mm");
        width = pm_finite(prhs[3], "width_mm");
        px = pm_int(prhs[4], "width_px");
        if (!(dist > 0 && dist <= 100000) || !(width > 0 && width <= 100000) || px < 1 || px > 100000)
            pm_err("arg", "set_view: distance_mm and width_mm above 0 and at most 100000, width_px 1 to 100000");
        p->view.set = true;
        p->view.distance_mm = dist;
        p->view.width_mm = width;
        p->view.width_px = (int32_t)px;
        return;
    }
    if (strcmp(cmd, "clear_view") == 0) { memset(&p->view, 0, sizeof p->view); return; }
    if (strcmp(cmd, "set_audio") == 0) {
        char* dev;
        pm_nargs(nrhs, 3, "ysp_rigfile('set_audio', p, device)");
        dev = rm_string(prhs[2], "set_audio: device");
        /* "" would clear it in C; 'clear_audio' says so */
        if (!dev[0]) pm_err("arg", "set_audio: the rig profile: audio.device: must be 1 to 255 bytes ('clear_audio' removes it)");
        rc = yrig_set_audio(p, dev, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);   /* YRIG_ERR_ARG: a refused value, which changed nothing */
        return;
    }
    if (strcmp(cmd, "clear_audio") == 0) { memset(&p->audio, 0, sizeof p->audio); return; }
    if (strcmp(cmd, "set_monitor") == 0) {
        char* name = NULL;
        int32_t b[4];
        bool has_b = false;
        int k;
        pm_nargs(nrhs, 4, "ysp_rigfile('set_monitor', p, name, [x y w h])");
        if (!mxIsEmpty(prhs[2])) name = rm_string(prhs[2], "set_monitor: name");
        if (!mxIsEmpty(prhs[3])) {
            const double* bp;
            if (!mxIsDouble(prhs[3]) || mxIsComplex(prhs[3]) || mxGetNumberOfDimensions(prhs[3]) != 2 ||
                mxGetM(prhs[3]) != 1 || mxGetN(prhs[3]) != 4)
                pm_err("arg", "set_monitor: bounds is [x y w h] (1x4 double) or []");
            bp = mxGetPr(prhs[3]);
            /* the file's range is the reader's; this keeps the value in an int32 first */
            for (k = 0; k < 4; k++) {
                if (!(bp[k] >= -2e9 && bp[k] <= 2e9) || bp[k] != floor(bp[k]))
                    pm_err("arg", "set_monitor: bounds(%d) is not a whole number of pixels in range", k + 1);
                b[k] = (int32_t)bp[k];
            }
            has_b = true;
        }
        if ((!name || !name[0]) && !has_b)
            pm_err("arg", "set_monitor: the rig profile: monitor: needs name, bounds or both ('clear_monitor' removes it)");
        rc = yrig_set_monitor(p, name, has_b ? b : NULL, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);   /* YRIG_ERR_ARG: a refused value, which changed nothing */
        return;
    }
    if (strcmp(cmd, "clear_monitor") == 0) { memset(&p->monitor, 0, sizeof p->monitor); return; }
    if (strcmp(cmd, "save") == 0) {
        rc = yrig_save(p, nrhs > 2 && !mxIsEmpty(prhs[2]) ? pm_string(prhs[2], "name") : NULL, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);
        return;
    }
    if (strcmp(cmd, "save_file") == 0) {
        pm_nargs(nrhs, 3, "ysp_rigfile('save_file', p, path)");
        rc = yrig_save_file(p, pm_string(prhs[2], "path"), err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);
        return;
    }
    pm_err("usage", "unknown command '%s'", cmd);
}
