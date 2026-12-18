/* ysp_parallel.c - MATLAB/Octave MEX binding for ysp/parallel.h (builds to ysp_parallel.<mexext>)
 *
 * Command-dispatch interface in the style of widmann's ppdev-mex: the first
 * argument is a command string, the second (when needed) is an opaque uint64
 * port handle returned by 'open'.
 *
 *     h = ysp_parallel('open')                          % the only port listed
 *     h = ysp_parallel('open', 'ppdev', '/dev/parport1') % ppdev device (Linux)
 *     h = ysp_parallel('open', 'direct', 888)           % raw x86 I/O @ base (root)
 *     h = ysp_parallel('open', 'inpout', 888)           % Windows inpout @ base
 *     % the other form ('ppdev', 888; 'inpout', 'LPT2') is ysp_parallel:open
 *     % optional trailing struct tunes the async-worker RT reservation (s):
 *     h = ysp_parallel('open', struct('runtime',5e-4,'deadline',2e-3))
 *
 *     ysp_parallel('write',      h, value)     % data register (0..255)
 *     d = ysp_parallel('read',   h)            % read data register
 *     ysp_parallel('setdir',     h, isInput)   % data direction
 *     ysp_parallel('pulse',      h, value, width)      % blocking, width in s
 *     ysp_parallel('pulseasync', h, value, width)      % non-blocking
 *     s = ysp_parallel('status', h)            % {'ack', 'busy'}: status bits set
 *     c = ysp_parallel('control',h)            % control bits set, a cell
 *     ysp_parallel('control',    h, {'init', 'select'})  % write control register
 *     rt = ysp_parallel('sched', h)            % effective RT params struct (s)
 *     i  = ysp_parallel('info', h)             % backend, name, base_addr: what opened
 *     t  = ysp_parallel('now')                 % library clock (s), no handle
 *     [v, hv] = ysp_parallel('version')        % binding and header versions
 *     ysp_parallel('close',      h)
 *
 * Enums: the backend, the status and control bits and the worker's policy
 * are lower-case names, in any case; a set of bits is a cell of names ({}
 * for none). The names come from the tables that ysp.parallel uses
 * (bindings/python/ysp_parallel/ysp_parallel_bind.h) and, for the policy,
 * ysp.rt's (bindings/share/ysp_rt_enums.h): docs/bindings.md, "One way:
 * enums". A register's bits that ysp/parallel.h does not name are dropped
 * on a read and written as 0. The data byte stays a number.
 *
 * Every time is seconds, as in every ysp binding; the C API takes int64 ns,
 * and this file converts once, at the boundary.
 *
 * Build with build.m (MATLAB or Octave). See README.md.
 *
 * NOTE: the handle table is freed (and every open port closed) on 'clear mex'
 * via mexAtExit, so a forgotten close cannot leave an async worker thread
 * pointing at a freed port. A handle is a small counter, not a pointer: a
 * freed port struct can be reallocated at the same address, and a stale
 * pointer handle would then silently drive the port that took its place.
 */
/* clock_gettime/nanosleep/pthread_*: ensure the feature macro is set before any
 * header. Guarded because some mex toolchains (MATLAB) already define it on the
 * command line, while others (Octave mkoctfile) do not. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mex.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>

#define YSP_PARALLEL_IMPLEMENTATION
#include "ysp/parallel.h"

#define PM_MOD "ysp_parallel"
#include "ysp_mex_util.h"
#include "ysp_rt_enums.h"
#include "../python/ysp_parallel/ysp_parallel_bind.h"
#include "ysp_mex_enum.h"

/* The binding's own version, apart from ysp/parallel.h's (the second output
 * of 'version'): 2.1.0 has 'info' (ysp/parallel.h 0.6.0: an empty 'open'
 * takes the only port listed, and 'info' says which); 2.0.0 takes and gives
 * names (docs/bindings.md, "One way: enums"); before it, the binding had no
 * number of its own. */
#define PP_BINDING_VERSION "2.1.0"

/* ---- handle table: tracks every open port for cleanup ------------------ */
/* The handle is `id`, not the port address. malloc happily hands a new port
 * the address a closed one just released, so a pointer handle held in a stale
 * MATLAB variable would pass the lookup and drive someone else's port. Ids
 * are never reused, so a stale handle always raises ysp_parallel:handle. */
typedef struct pp_node {
    uint64_t        id;
    ypar_port*      port;
    struct pp_node* next;
} pp_node;

static pp_node* g_ports = NULL;
static uint64_t g_next_id = 1;
static int      g_atexit_registered = 0;

static void pp_cleanup(void) {
    pp_node* n = g_ports;
    while (n) {
        pp_node* next = n->next;
        if (n->port) { ypar_close(n->port); free(n->port); }
        free(n);
        n = next;
    }
    g_ports = NULL;
}

/* Takes ownership of `port` on success. On allocation failure the port is
 * closed here: it would otherwise stay open with no handle to reach it. */
static uint64_t pp_register(ypar_port* port) {
    pp_node* n = (pp_node*)malloc(sizeof(*n));
    if (!n) {
        ypar_close(port);
        free(port);
        mexErrMsgIdAndTxt("ysp_parallel:mem", "out of memory");
        return 0;
    }
    n->id = g_next_id++;
    n->port = port;
    n->next = g_ports;
    g_ports = n;
    if (!g_atexit_registered) { mexAtExit(pp_cleanup); g_atexit_registered = 1; }
    return n->id;
}

static void pp_unregister(ypar_port* port) {
    pp_node** pp = &g_ports;
    while (*pp) {
        if ((*pp)->port == port) { pp_node* dead = *pp; *pp = dead->next; free(dead); return; }
        pp = &(*pp)->next;
    }
}

/* Resolve a handle arg to a registered port pointer; error if unknown. */
static ypar_port* pp_handle(const mxArray* a) {
    uint64_t id;
    if (mxIsUint64(a))
        id = *(const uint64_t*)mxGetData(a);
    else if (mxIsDouble(a) && mxGetNumberOfElements(a) == 1)
        id = (uint64_t)mxGetScalar(a);
    else {
        mexErrMsgIdAndTxt("ysp_parallel:handle", "handle must be a scalar uint64");
        return NULL;
    }
    for (pp_node* n = g_ports; n; n = n->next)
        if (n->id == id) return n->port;
    mexErrMsgIdAndTxt("ysp_parallel:handle", "invalid or closed port handle");
    return NULL;
}

static uint8_t pp_byte(const mxArray* a, const char* what) {
    if (!mxIsNumeric(a) || mxGetNumberOfElements(a) != 1)
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be a numeric scalar", what);
    double d = mxGetScalar(a);
    /* Reject fractions explicitly; a silent (uint8_t) truncation of 42.7 would
     * send trigger 42 with no warning. */
    if (d < 0 || d > 255 || d != (double)(uint8_t)d)
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be an integer in 0..255", what);
    return (uint8_t)d;
}

/* Seconds to int64 ns, rounded to the nearest ns. The whole seconds convert
 * exactly and only the fraction is scaled, so a large value does not lose
 * nanoseconds to the product's rounding. `keep_positive`: a positive value
 * never rounds to 0, which in a desc means "library default". A negative,
 * NaN or infinite value is refused here, before the library sees it. */
static int64_t pp_seconds(const mxArray* a, const char* what, int keep_positive) {
    if (!mxIsNumeric(a) || mxIsComplex(a) || mxGetNumberOfElements(a) != 1)
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be a real numeric scalar (seconds)", what);
    double s = mxGetScalar(a);
    /* Comparisons, not isnan()/isinf(): MinGW's macros convert through
     * float and warn under -Wfloat-conversion. The test is false for NaN. */
    if (!(s >= 0 && s < HUGE_VAL))
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be finite seconds >= 0", what);
    if (s >= 9223372036.0)   /* INT64_MAX ns is 9223372036.85 s */
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be < 9223372036 seconds (int64 ns)", what);
    double whole = floor(s);
    int64_t ns = (int64_t)whole * 1000000000 + (int64_t)llround((s - whole) * 1e9);
    if (ns == 0 && s > 0 && keep_positive) ns = 1;
    return ns;
}

static uint32_t pp_u32(const mxArray* a, const char* what) {
    if (!mxIsNumeric(a) || mxGetNumberOfElements(a) != 1)
        mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be a numeric scalar", what);
    double d = mxGetScalar(a);
    if (d < 0) mexErrMsgIdAndTxt("ysp_parallel:arg", "%s must be >= 0", what);
    return (uint32_t)d;
}

static mxArray* pp_scalar_u8(uint8_t v) {
    mxArray* a = mxCreateNumericMatrix(1, 1, mxUINT8_CLASS, mxREAL);
    *(uint8_t*)mxGetData(a) = v;
    return a;
}

static void check(ypar_port* port, int ok) {
    if (!ok) mexErrMsgIdAndTxt("ysp_parallel:io", "%s", ypar_error(port));
}

/* Read an async-worker RT reservation from a struct with fields runtime /
 * deadline / period in seconds (any subset; missing fields stay 0, which
 * ypar_open resolves: a 0 period means "same as deadline"). A field from
 * the old ns form is refused by name: read as seconds, 5e5 would be a
 * reservation of six days. */
static void pp_read_sched(const mxArray* s, ypar_desc* d) {
    static const char* old[3] = { "runtime_ns", "deadline_ns", "period_ns" };
    const mxArray* f;
    for (int i = 0; i < 3; i++)
        if (mxGetFieldNumber(s, old[i]) >= 0)
            mexErrMsgIdAndTxt("ysp_parallel:arg",
                "open: field '%s' is gone; give runtime, deadline and period in seconds", old[i]);
    if ((f = mxGetField(s, 0, "runtime")))  d->sched.runtime_ns  = pp_seconds(f, "runtime", 1);
    if ((f = mxGetField(s, 0, "deadline"))) d->sched.deadline_ns = pp_seconds(f, "deadline", 1);
    if ((f = mxGetField(s, 0, "period")))   d->sched.period_ns   = pp_seconds(f, "period", 1);
}

/* ---- 'open' ------------------------------------------------------------ */
static void cmd_open(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    ypar_desc desc;
    memset(&desc, 0, sizeof(desc));
    char* devbuf = NULL;

    /* Optional trailing async-worker RT reservation as a struct with fields
     * runtime/deadline/period in seconds (matches the 'sched' query). A struct is unambiguous against the device string
     * and the scalar base address. ypar_open validates the values. */
    if (nrhs >= 2 && mxIsStruct(prhs[nrhs - 1])) {
        pp_read_sched(prhs[nrhs - 1], &desc);
        nrhs--; /* consume it before parsing device/mode/base */
    }

    /* 'open', backend, [where]: the backend is a name ('ppdev', 'direct',
     * ...), where a device path (a string) or a base address (a number).
     * One form: a bare path is refused with the backend names, not taken
     * for a device, so a misspelled backend cannot open a device of that
     * name. */
    if (nrhs >= 2) desc.backend = (ypar_backend)pm_enum_arg(prhs[1], &ypb_e_backend, "backend");
    if (nrhs >= 3) {
        if (mxIsChar(prhs[2])) {
            devbuf = mxArrayToString(prhs[2]);
            desc.device = devbuf;
        } else {
            uint32_t base = pp_u32(prhs[2], "base address");
            if (base > 0xFFFFu) mexErrMsgIdAndTxt("ysp_parallel:arg", "base address must fit in 16 bits");
            desc.base_addr = (uint16_t)base;
        }
    }
    if (nrhs >= 4) mexErrMsgIdAndTxt("ysp_parallel:usage", "open: ysp_parallel('open', [backend], [device or base], [rt struct])");

    ypar_port* port = (ypar_port*)calloc(1, sizeof(*port));
    if (!port) mexErrMsgIdAndTxt("ysp_parallel:mem", "out of memory");
    int ok = ypar_open(port, &desc);
    if (devbuf) mxFree(devbuf);
    if (!ok) {
        char msg[300];
        snprintf(msg, sizeof(msg), "%s", ypar_error(port));
        free(port);
        mexErrMsgIdAndTxt("ysp_parallel:open", "%s", msg);
    }
    uint64_t id = pp_register(port);

    mxArray* h = mxCreateNumericMatrix(1, 1, mxUINT64_CLASS, mxREAL);
    *(uint64_t*)mxGetData(h) = id;
    plhs[0] = h;
    (void)nlhs;
}

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    if (nrhs < 1 || !mxIsChar(prhs[0]))
        mexErrMsgIdAndTxt("ysp_parallel:usage", "first argument must be a command string");

    char* cmd = mxArrayToString(prhs[0]);

    if (strcmp(cmd, "open") == 0) {
        cmd_open(nlhs, plhs, nrhs, prhs);
        mxFree(cmd);
        return;
    }

    if (strcmp(cmd, "list") == 0) {
        int n = ypar_list_ports(NULL, 0);
        if (n < 0) n = 0;
        ypar_port_info* v = NULL;
        if (n > 0) {
            v = (ypar_port_info*)mxMalloc((size_t)n * sizeof(*v));
            int got = ypar_list_ports(v, n);
            if (got < n) n = got;
        }
        const char* fields[] = { "name", "backend", "base_addr" };
        mxArray* s = mxCreateStructMatrix(n ? 1 : 0, n ? (size_t)n : 0, 3, fields);
        for (int i = 0; i < n; i++) {
            mxSetField(s, i, "name", mxCreateString(v[i].name));
            mxSetField(s, i, "backend", pm_enum_out(&ypb_e_backend, (int)v[i].backend));
            mxSetField(s, i, "base_addr", mxCreateDoubleScalar((double)v[i].base_addr));
        }
        if (v) mxFree(v);
        plhs[0] = s;
        mxFree(cmd);
        return;
    }

    if (strcmp(cmd, "version") == 0) {
        plhs[0] = mxCreateString(PP_BINDING_VERSION);
        if (nlhs >= 2) plhs[1] = mxCreateString(YPAR_VERSION_STRING);
        mxFree(cmd);
        return;
    }

    if (strcmp(cmd, "now") == 0) {
        /* The clock the library times its own deadlines against, from
         * ysp/rt.h, in seconds. Bracket a write with it so your timestamps
         * and the library's share one base. ysp_serial('now') reads the same
         * clock. Seconds in a double step by 1.9 ns between 97 and 194 days
         * of uptime and by 3.7 ns up to 388 days: finer than
         * QueryPerformanceCounter's 100 ns tick. */
        plhs[0] = mxCreateDoubleScalar((double)yrt_now_ns() / 1e9);
        mxFree(cmd);
        return;
    }

    /* all other commands take a handle as the 2nd argument */
    if (nrhs < 2) mexErrMsgIdAndTxt("ysp_parallel:usage", "'%s' needs a port handle", cmd);
    ypar_port* port = pp_handle(prhs[1]);

    if (strcmp(cmd, "write") == 0) {
        if (nrhs < 3) mexErrMsgIdAndTxt("ysp_parallel:usage", "write needs a value");
        check(port, ypar_write_data(port, pp_byte(prhs[2], "value")) >= 0);

    } else if (strcmp(cmd, "read") == 0) {
        int v = ypar_read_data(port);
        check(port, v >= 0);
        plhs[0] = pp_scalar_u8((uint8_t)v);

    } else if (strcmp(cmd, "status") == 0) {
        int v = ypar_read_status(port);
        check(port, v >= 0);
        plhs[0] = pm_flags_out(&ypb_e_status, v);

    } else if (strcmp(cmd, "sched") == 0) {
        /* effective async-worker RT params (seconds) plus the policy the
         * worker actually obtained */
        const char* fields[] = { "runtime", "deadline", "period", "policy" };
        mxArray* s = mxCreateStructMatrix(1, 1, 4, fields);
        mxSetField(s, 0, "runtime",  mxCreateDoubleScalar((double)port->sched.runtime_ns / 1e9));
        mxSetField(s, 0, "deadline", mxCreateDoubleScalar((double)port->sched.deadline_ns / 1e9));
        mxSetField(s, 0, "period",   mxCreateDoubleScalar((double)port->sched.period_ns / 1e9));
        mxSetField(s, 0, "policy", pm_enum_out(&ysp_rt_policy, (int)port->async_policy));
        plhs[0] = s;

    } else if (strcmp(cmd, "info") == 0) {
        /* what the open drove: an empty 'open' takes the only port listed */
        const char* fields[] = { "backend", "name", "base_addr" };
        mxArray* s = mxCreateStructMatrix(1, 1, 3, fields);
        mxSetField(s, 0, "backend", pm_enum_out(&ypb_e_backend, (int)port->backend));
        mxSetField(s, 0, "name", mxCreateString(port->name));
        mxSetField(s, 0, "base_addr", mxCreateDoubleScalar((double)port->base_addr));
        plhs[0] = s;

    } else if (strcmp(cmd, "control") == 0) {
        if (nrhs >= 3) {                       /* write control: a cell of names */
            int v = pm_flags_arg(prhs[2], &ypb_e_control, "control");
            check(port, ypar_write_control(port, (uint8_t)v) >= 0);
        } else {                               /* read control */
            int v = ypar_read_control(port);
            check(port, v >= 0);
            plhs[0] = pm_flags_out(&ypb_e_control, v);
        }

    } else if (strcmp(cmd, "setdir") == 0) {
        if (nrhs < 3) mexErrMsgIdAndTxt("ysp_parallel:usage", "setdir needs isInput");
        /* mxGetScalar yields 0/1 for logical and numeric alike. */
        check(port, ypar_set_data_dir(port, mxGetScalar(prhs[2]) != 0) >= 0);

    } else if (strcmp(cmd, "pulse") == 0) {
        if (nrhs < 4) mexErrMsgIdAndTxt("ysp_parallel:usage", "pulse needs value, width (s)");
        uint8_t v = pp_byte(prhs[2], "value");
        check(port, ypar_pulse(port, v, pp_seconds(prhs[3], "width", 0)) >= 0);

    } else if (strcmp(cmd, "pulseasync") == 0) {
        if (nrhs < 4) mexErrMsgIdAndTxt("ysp_parallel:usage", "pulseasync needs value, width (s)");
        uint8_t v = pp_byte(prhs[2], "value");
        check(port, ypar_pulse_async(port, v, pp_seconds(prhs[3], "width", 0)) >= 0);

    } else if (strcmp(cmd, "close") == 0) {
        ypar_close(port);
        pp_unregister(port);
        free(port);

    } else {
        char msg[128];
        snprintf(msg, sizeof(msg), "unknown command '%s'", cmd);
        mxFree(cmd);
        mexErrMsgIdAndTxt("ysp_parallel:usage", "%s", msg);
    }
    mxFree(cmd);
}
