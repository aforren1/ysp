/* ysp_rigfile.c - MATLAB/Octave MEX binding for ysp/rigfile.h (builds to ysp_rigfile.<mexext>)
 *
 * Command dispatch: the first argument is a command string; 'load',
 * 'load_file', 'parse' and 'new' return a uint64 counter handle to a
 * profile, never reused.
 *
 *     p = ysp_rigfile('load');                   % the user's profile.json
 *     info = ysp_rigfile('info', p);             % rig, notes, hash, roles, view, ppd, signals
 *     cellfun(@disp, info.notes);                % what the checks found
 *     h = ysp_device('open', ysp_rigfile('desc', p, 'resp'));
 *     src = ysp_rigfile('source', p, ysp_device('info', h));   % tier 1 only when checked
 *     ysp_rigfile('close', p);
 *
 * A role's device opens through ysp_device: 'desc' gives the struct that
 * ysp_device('open', ...) takes (yrig_desc()), so the two MEX files stay
 * apart, as their headers' Python distributions do. Every time is seconds;
 * lengths are mm, as in the file. Errors: ysp_rigfile:missing (no file, no
 * role), :folder (no rig folder, or one that another user can write),
 * :json, :format, :io, :arg, :full.
 *
 * Build with build.m.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define PM_MOD "ysp_rigfile"
#include "ysp_mex_util.h"

#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

#define RM_BINDING_VERSION "1.2.0"   /* 1.2.0: role eye and dpx, 'set_option' (ysp/rigfile.h v0.7.0); 1.1.0: info.signals (v0.6.0) */

static void rm_destroy(void* p) { free(p); }

static void rm_fail(int rc, const char* msg) {
    const char* id = rc == YRIG_ERR_MISSING ? "missing" : rc == YRIG_ERR_FOLDER ? "folder" : rc == YRIG_ERR_JSON ? "json"
                   : rc == YRIG_ERR_FORMAT ? "format" : rc == YRIG_ERR_IO ? "io" : rc == YRIG_ERR_FULL ? "full" : "arg";
    pm_err(id, "%s", msg && msg[0] ? msg : "ysp_rig: error");
}

/* A value for 'set_option' as the JSON text yrig_set_option() takes: [] is
 * null, a logical or real scalar a literal, a scalar struct of those an
 * object (din). A char value goes as it is, so the option keeps the file's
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
    static const char* fl[] = { "n", "p5", "median", "p95", "max", "date", "sha256", "check", "check_name" };
    static const char* fb[] = { "n", "lo", "hi", "date", "sha256", "check", "check_name" };
    mxArray* s;
    if (!lb->set) return rm_empty();
    if (latency) {
        s = mxCreateStructMatrix(1, 1, 9, fl);
        mxSetField(s, 0, "p5", rm_d(rm_s(lb->p5_ns)));
        mxSetField(s, 0, "median", rm_d(rm_s(lb->median_ns)));
        mxSetField(s, 0, "p95", rm_d(rm_s(lb->p95_ns)));
        mxSetField(s, 0, "max", rm_d(rm_s(lb->max_ns)));
    } else {
        s = mxCreateStructMatrix(1, 1, 7, fb);
        mxSetField(s, 0, "lo", rm_d(rm_s(lb->lo_ns)));
        mxSetField(s, 0, "hi", rm_d(rm_s(lb->hi_ns)));
    }
    mxSetField(s, 0, "n", rm_d(lb->n));
    mxSetField(s, 0, "date", mxCreateString(lb->date));
    mxSetField(s, 0, "sha256", mxCreateString(lb->sha256));
    mxSetField(s, 0, "check", rm_d(lb->check));
    mxSetField(s, 0, "check_name", mxCreateString(yrig_check_name(lb->check)));
    return s;
}

static mxArray* rm_opt_s(int64_t ns) { return ns < 0 ? rm_empty() : rm_d(rm_s(ns)); }

/* [] off the eye families, so a script can test the family with isempty. */
static mxArray* rm_eye(const yrig_role* r) {
    static const char* f[] = { "host", "port", "serial", "clock", "max_width", "tcp" };
    mxArray* s;
    if (r->family_id < YRIG_FAMILY_EYELINK || r->family_id > YRIG_FAMILY_PUPIL_CORE) return rm_empty();
    s = mxCreateStructMatrix(1, 1, 6, f);
    mxSetField(s, 0, "host", mxCreateString(r->eye.host));
    mxSetField(s, 0, "port", rm_d(r->eye.port));
    mxSetField(s, 0, "serial", mxCreateString(r->eye.serial));
    mxSetField(s, 0, "clock", mxCreateString(r->eye.clock == YRIG_CLOCK_SDK ? "sdk" : "bracket"));
    mxSetField(s, 0, "max_width", rm_opt_s(r->eye.max_width_ns));
    mxSetField(s, 0, "tcp", mxCreateLogicalScalar(r->eye.tcp));
    return s;
}

static mxArray* rm_dpx(const yrig_role* r) {
    static const char* f[] = { "model", "din", "debounce", "pixel_mode", "rear", "ceiling" };
    static const char* fd[] = { "box", "sync", "active_low" };
    static const char* pm[4] = { "off", "rgb", "gb", "b" };
    const yrig_dpx* d = &r->dpx;
    mxArray* s;
    if (r->family_id != YRIG_FAMILY_DPX) return rm_empty();
    s = mxCreateStructMatrix(1, 1, 6, f);
    mxSetField(s, 0, "model", mxCreateString(d->model));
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
    mxSetField(s, 0, "pixel_mode", mxCreateString(pm[d->pixel_mode >= 0 && d->pixel_mode < 4 ? d->pixel_mode : 0]));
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
    mxSetField(s, k, "family", mxCreateString(r->family));
    mxSetField(s, k, "family_id", rm_d(r->family_id));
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

static const char* rm_role_fields[] = { "name", "family", "family_id", "key", "baud", "latched", "ftdi_latency", "pulse",
                                        "buttons", "latency", "bounds", "eye", "dpx" };

static mxArray* rm_info(const yrig_profile* p) {
    static const char* f[] = { "rig", "written", "dir", "notes", "hash", "ppd", "view", "display", "roles", "signals" };
    static const char* fs[] = { "name", "adapter", "units", "per_count", "device", "lo", "hi", "late" };
    static const char* fv[] = { "distance_mm", "width_mm", "width_px" };
    static const char* fd[] = { "onset_offset", "latency", "calibration", "calibration_sha256", "calibration_check",
                                "calibration_check_name" };
    mxArray* s = mxCreateStructMatrix(1, 1, 10, f);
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
        mxArray* d = mxCreateStructMatrix(1, 1, 6, fd);
        mxSetField(d, 0, "onset_offset", rm_d(rm_s(p->display.onset_offset_ns)));
        mxSetField(d, 0, "latency", rm_lb(&p->display.latency, 1));
        mxSetField(d, 0, "calibration", mxCreateString(p->display.calibration));
        mxSetField(d, 0, "calibration_sha256", mxCreateString(p->display.calibration_sha256));
        mxSetField(d, 0, "calibration_check", rm_d(p->display.check));
        mxSetField(d, 0, "calibration_check_name", mxCreateString(yrig_check_name(p->display.check)));
        mxSetField(s, 0, "display", d);
    } else {
        mxSetField(s, 0, "display", rm_empty());
    }
    roles = mxCreateStructMatrix(1, (size_t)p->n_roles, 13, rm_role_fields);
    for (i = 0; i < p->n_roles && i < YRIG_MAX_ROLES; i++) rm_role_into(roles, (size_t)i, &p->role[i]);
    mxSetField(s, 0, "roles", roles);
    sigs = mxCreateStructMatrix(1, (size_t)p->n_signals, 8, fs);
    for (i = 0; i < p->n_signals && i < YRIG_MAX_SIGNALS; i++) {
        const yrig_signal* g = &p->signal[i];
        mxArray* pc = mxCreateDoubleMatrix(1, 2, mxREAL);
        mxGetPr(pc)[0] = g->per_count[0];
        mxGetPr(pc)[1] = g->per_count[1];
        mxSetField(sigs, (size_t)i, "name", mxCreateString(g->name));
        mxSetField(sigs, (size_t)i, "adapter", mxCreateString(yrig_adapter_name(g->adapter)));
        mxSetField(sigs, (size_t)i, "units", mxCreateString(yrig_units_name(g->units)));
        mxSetField(sigs, (size_t)i, "per_count", pc);
        mxSetField(sigs, (size_t)i, "device", mxCreateString(g->device == YRIG_DEVICE_CLICK ? "click" : "any"));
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
    return s;
}

static mxArray* rm_source(const yin_source* src) {
    static const char* f[] = { "kind", "tier", "partial", "device", "lo", "hi", "note" };
    mxArray* s = mxCreateStructMatrix(1, 1, 7, f);
    mxSetField(s, 0, "kind", rm_d(src->kind));
    mxSetField(s, 0, "tier", rm_d(src->tier));
    mxSetField(s, 0, "partial", rm_d(src->partial));
    mxSetField(s, 0, "device", rm_d(src->device));
    mxSetField(s, 0, "lo", rm_d(rm_s(src->lo_ns)));
    mxSetField(s, 0, "hi", rm_d(rm_s(src->hi_ns)));
    mxSetField(s, 0, "note", mxCreateString(src->note ? src->note : ""));
    return s;
}

static int rm_family(const mxArray* a) {
    int f;
    if (mxIsChar(a)) {
        char* n = pm_string(a, "family");
        for (f = YBOX_XID; f <= YBOX_FAMILY_LAST; f++)
            if (pm_lower_eq(n, ybox_family_name(f))) return f;
        for (f = YRIG_FAMILY_LSL; f <= YRIG_FAMILY_DPX; f++)
            if (pm_lower_eq(n, yrig_family_name(f))) return f;
        pm_err("arg", "family: unknown name '%s'", n);
    }
    return pm_int(a, "family");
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
    if (strcmp(cmd, "check_name") == 0) {
        pm_nargs(nrhs, 2, "name = ysp_rigfile('check_name', check)");
        plhs[0] = mxCreateString(yrig_check_name(pm_int(prhs[1], "check")));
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
        plhs[0] = mxCreateStructMatrix(1, 1, 13, rm_role_fields);
        rm_role_into(plhs[0], 0, r);
        return;
    }
    if (strcmp(cmd, "desc") == 0) {
        static const char* f[] = { "role", "family", "key", "baud", "latched", "pulse" };
        ydev_desc d;
        pm_nargs(nrhs, 3, "desc = ysp_rigfile('desc', p, role)");
        memset(&d, 0, sizeof d);
        rc = yrig_desc(p, pm_string(prhs[2], "role"), &d, err, sizeof err);
        if (rc != YRIG_OK) rm_fail(rc, err);
        /* pulse only when the rig fixes it: ysp_device('open') reads [] as
         * the default, so leave the field out instead */
        plhs[0] = mxCreateStructMatrix(1, 1, d.pulse_ns > 0 ? 6 : 5, f);
        mxSetField(plhs[0], 0, "role", mxCreateString(d.role));
        mxSetField(plhs[0], 0, "family", rm_d(d.family));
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
            dev->d.family = pm_int(f, "family");
            dev->d.kind = pm_int(k, "kind");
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
        if (rc != YRIG_OK)
            rm_fail(rc, "bind: a role name of 1 to 31 of A-Z a-z 0-9 _ . -, a key below 160 bytes without a quote; "
                        "'lsl:', 'eyelink:', 'pupil_neon:', 'pupil_core:' and 'dpx:' keys for their own family only, "
                        "an eyelink key a dotted IPv4 address, a pupil_neon or pupil_core key a host and port "
                        "(IPv6 for pupil_core only), a dpx key below 80 bytes");
        return;
    }
    if (strcmp(cmd, "remove") == 0) {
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
                          "or a scalar struct of those, below 4096 bytes as JSON");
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
