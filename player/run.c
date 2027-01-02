/* player/run.c - the tree, the trial and the frame.
 *
 * pl_frame() is the whole frame loop body. rig_spec 4.2.1 proposes a callback
 * form of the loop; that form replaces only pl_run()'s for-loop, because
 * everything between begin and flip already lives here.
 *
 * The order inside a frame is the order the C programs use, and the one
 * ysp/response.h documents: the input, yrsp_update_frame(), ytl_evaluate()
 * and the landing, then the draw.
 */
#include "player.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------- */

pl_stim* pl_stim_by_name(pl_player* p, const char* name) {
    int lo = 0, hi = p->n_stims - 1;
    while (lo <= hi) {
        int m = lo + (hi - lo) / 2;
        int c = strcmp(name, p->stims[m].def->name);
        if (c == 0) return &p->stims[m];
        if (c < 0) hi = m - 1;
        else lo = m + 1;
    }
    return NULL;
}

/* The worker's sink for --sim's trigger channels: the screen has fired the
 * code at its deadline; a count shows at the end that none was lost. */
void pl_trigger_sink(void* ctx, const yscr_trigger_info* info) {
    pl_player* p = (pl_player*)ctx;
    (void)info;
    if (info->flags & YSCR_TRIG_FLUSHED) return;
#if defined(__GNUC__)
    __atomic_add_fetch(&p->trigger_fired, 1, __ATOMIC_RELAXED);
#else
    p->trigger_fired++;
#endif
}

/* --- the data set's writer ----------------------------------------------- */

/* One int that two threads read and write: the queue's ends and a row's
 * queued flag. */
#if defined(_MSC_VER)
#include <intrin.h>
static int pl_ld(const int* x) { return (int)_InterlockedCompareExchange((volatile long*)(uintptr_t)x, 0, 0); }
static void pl_st(int* x, int v) { (void)_InterlockedExchange((volatile long*)x, (long)v); }
#else
static int pl_ld(const int* x) { return __atomic_load_n(x, __ATOMIC_ACQUIRE); }
static void pl_st(int* x, int v) { __atomic_store_n(x, v, __ATOMIC_RELEASE); }
#endif

static int pl_row_flush(pl_player* p, pl_row* r);
static ydev_rule* pl_rule_of(pl_player* p, const pl_tmpl* t);

/* One write. The writer thread's, or the frame thread's in --sim; the
 * message goes to werror, which only this side writes until wfail is set. */
static int pl_wq_run(pl_player* p, pl_wjob* j) {
    int rc = 0;
    switch (j->type) {
    case PL_WJ_FRAME:
        if (yds_write_frame(&p->ds, &j->u.frame) < 0) { snprintf(p->werror, sizeof p->werror, "frames.csv: %s", yds_error(&p->ds)); rc = -1; }
        break;
    case PL_WJ_EVENT_TEXT:   /* the text waits in its slot of the side buffer */
        j->u.event.text = (const char*)(p->wq_rows + (size_t)(j - p->wq) * PL_WQ_ROW_BYTES);
        /* fall through */
    case PL_WJ_EVENT:
        if (yds_write_event(&p->ds, &j->u.event) < 0) { snprintf(p->werror, sizeof p->werror, "events.csv: %s", yds_error(&p->ds)); rc = -1; }
        break;
    case PL_WJ_STREAM:
        if (yds_write_stream(&p->ds, j->id, &j->u.step) < 0) { snprintf(p->werror, sizeof p->werror, "an rdk's stream: %s", yds_error(&p->ds)); rc = -1; }
        break;
    case PL_WJ_ROWBUF:   /* the row waits in its slot of the side buffer */
        if (yds_write_stream(&p->ds, j->id, p->wq_rows + (size_t)(j - p->wq) * PL_WQ_ROW_BYTES) < 0) {
            snprintf(p->werror, sizeof p->werror, "a trace's stream: %s", yds_error(&p->ds));
            rc = -1;
        }
        break;
    case PL_WJ_ROW:
        rc = pl_row_flush(p, &p->rows[j->id]);
        pl_st(&p->rows[j->id].queued, 0);
        break;
    default:
        break;
    }
    if (rc < 0) pl_st(&p->wfail, 1);
    return rc;
}

/* The writer's job: every write queued so far, in order; then it runs
 * again PL_WRITER_PERIOD_NS later. The frame thread only stores the
 * queue's tail: it never takes the writer's lock, which a SCHED_FIFO frame
 * thread waiting on a SCHED_OTHER writer would make a priority inversion. */
static void pl_wq_job(void* ctx, const yrt_job_info* info) {
    pl_player* p = (pl_player*)ctx;
    int h = pl_ld(&p->wq_head);
    while (h != pl_ld(&p->wq_tail)) {
        if (!pl_ld(&p->wfail)) (void)pl_wq_run(p, &p->wq[h % PL_WRITE_QUEUE]);
        h++;
        pl_st(&p->wq_head, h);
    }
    if (info && !info->flushed && !pl_ld(&p->wq_stop))
        (void)yrt_worker_submit(&p->writer, info->deadline_ns + PL_WRITER_PERIOD_NS, pl_wq_job, p);
}

/* Queue a write; --sim (no writer) writes it in place. A full queue (the
 * writer a minute behind) waits for room: the frame is late, and the data
 * stays whole. */
static int pl_wq_push(pl_player* p, const pl_wjob* j) {
    if (!p->writer_open) {
        pl_wjob c = *j;
        int rc;
        int64_t w0 = p->args.measure ? yrt_real_ns() : 0;
        YRT_ZONE(zw, "pl.write_inplace");   /* --sim: the write itself */
        YRT_ZONE_VALUE(zw, j->type);
        rc = pl_wq_run(p, &c);
        YRT_ZONE_END(zw);
        if (p->args.measure) p->work_wr_ns += yrt_real_ns() - w0;
        if (rc < 0) { pl_fail(p, "%s", p->werror); return -1; }
        return 0;
    }
    if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    while (p->wq_tail - pl_ld(&p->wq_head) >= PL_WRITE_QUEUE) {
        yrt_sleep_ns(YRT_MS(1));
        if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    }
    p->wq[p->wq_tail % PL_WRITE_QUEUE] = *j;
    pl_st(&p->wq_tail, p->wq_tail + 1);
    return 0;
}

/* A stream row wider than a job (a version 2 trace's): copied into its
 * job's slot of the side buffer; --sim writes it in place. */
int pl_wq_push_row(pl_player* p, int stream, const void* row, size_t n) {
    int slot;
    if (!p->writer_open) {
        int rc;
        int64_t w0 = p->args.measure ? yrt_real_ns() : 0;
        YRT_ZONE(zw, "pl.write_inplace");
        YRT_ZONE_VALUE(zw, PL_WJ_ROWBUF);
        rc = yds_write_stream(&p->ds, stream, row);
        YRT_ZONE_END(zw);
        if (p->args.measure) p->work_wr_ns += yrt_real_ns() - w0;
        if (rc < 0) { pl_fail(p, "a trace's stream: %s", yds_error(&p->ds)); return -1; }
        return 0;
    }
    if (!p->wq_rows || n > PL_WQ_ROW_BYTES) { pl_fail(p, "a trace's stream: no room in the writer's side buffer"); return -1; }
    if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    while (p->wq_tail - pl_ld(&p->wq_head) >= PL_WRITE_QUEUE) {
        yrt_sleep_ns(YRT_MS(1));
        if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    }
    slot = p->wq_tail % PL_WRITE_QUEUE;
    memcpy(p->wq_rows + (size_t)slot * PL_WQ_ROW_BYTES, row, n);
    p->wq[slot].type = PL_WJ_ROWBUF;
    p->wq[slot].id = stream;
    pl_st(&p->wq_tail, p->wq_tail + 1);
    return 0;
}

int pl_event_text(pl_player* p, const yds_event* ev, const char* text) {
    pl_wjob j;
    size_t n = strlen(text);
    int slot;
    if (n > (size_t)PL_WQ_ROW_BYTES - 1) n = (size_t)PL_WQ_ROW_BYTES - 1;
    /* the rows queued before it go first: events.csv keeps the drain's order */
    if (pl_events_flush(p, false) < 0) return -1;
    j.id = 0;
    j.u.event = *ev;
    if (!p->writer_open) {
        char buf[PL_WQ_ROW_BYTES];
        memcpy(buf, text, n);
        buf[n] = '\0';
        j.type = PL_WJ_EVENT;
        j.u.event.text = buf;   /* written before the call returns */
        return pl_wq_push(p, &j);
    }
    if (!p->wq_rows) { pl_fail(p, "events.csv: no room in the writer's side buffer for a text"); return -1; }
    if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    while (p->wq_tail - pl_ld(&p->wq_head) >= PL_WRITE_QUEUE) {
        yrt_sleep_ns(YRT_MS(1));
        if (pl_ld(&p->wfail)) { pl_fail(p, "%s", p->werror); return -1; }
    }
    slot = p->wq_tail % PL_WRITE_QUEUE;
    memcpy(p->wq_rows + (size_t)slot * PL_WQ_ROW_BYTES, text, n);
    p->wq_rows[(size_t)slot * PL_WQ_ROW_BYTES + n] = '\0';
    j.type = PL_WJ_EVENT_TEXT;
    j.u.event.text = NULL;   /* the writer points it at the slot */
    p->wq[slot] = j;
    pl_st(&p->wq_tail, p->wq_tail + 1);
    return 0;
}

/* The writer, before the screen: its thread starts SCHED_OTHER and stays
 * there (ysp/rt.h), whatever the frame thread gets later. */
int pl_writer_open(pl_player* p) {
    yrt_worker_desc wd;
    if (p->args.sim) return 0;
    p->wq = (pl_wjob*)pl_alloc(p, sizeof(pl_wjob) * PL_WRITE_QUEUE);
    if (!p->wq) return -1;
    memset(&wd, 0, sizeof wd);
    wd.no_elevate = true;   /* it waits on the disk; a frame never waits on it */
    wd.spin_ns = 1;         /* a write may come a little late: no spinning */
    if (!yrt_worker_open(&p->writer, &wd)) { pl_fail(p, "the data set's writer: %s", yrt_worker_error(&p->writer)); return -1; }
    p->writer_open = true;
    if (yrt_worker_submit(&p->writer, yrt_now_ns() + PL_WRITER_PERIOD_NS, pl_wq_job, p) < 0) { pl_fail(p, "the data set's writer did not start"); return -1; }
    return 0;
}

/* Every queued write done, the writer's thread joined. */
int pl_writer_close(pl_player* p) {
    if (!p->writer_open) return 0;
    pl_st(&p->wq_stop, 1);
    yrt_worker_close(&p->writer);   /* runs a pending job first */
    p->writer_open = false;
    pl_wq_job(p, NULL);             /* anything queued after that job began */
    if (p->wfail) { pl_fail(p, "%s", p->werror); return -1; }
    return 0;
}

/* --- columns (2.10) ---------------------------------------------------- */

enum {
    CS_FIELD, CS_NODE, CS_TRIAL_TYPE, CS_TRIAL_INDEX, CS_ELAPSED,
    CS_T_INDEX, CS_BLOCK, CS_REP, CS_CONDITION, CS_TRACK, CS_PRACTICE, CS_WARMUP, CS_REQUEUED,
    CS_AFTER_BREAK, CS_FIRST_IN_BLOCK,
    CS_VAR, CS_SEED, CS_DATA, CS_METHOD, CS_LEVEL, CS_ESTIMATE,
    CS_STIM_ONSET, CS_STIM_OFFSET, CS_STIM_FRAMES, CS_STIM_RESIDUAL, CS_STIM_TIER, CS_STIM_DROPPED, CS_STIM_FLAGS,
    CS_RDK_SEED, CS_RDK_UPDATES, CS_RDK_DIGEST,
    CS_TIER_WORST, CS_FRAMES_DROPPED, CS_FLIP_FLAGS,
    CS_ROLE_N, CS_ROLE_FAILED, CS_ROLE_LAG,
    CS_RSP_RESPONSE, CS_CORRECT, CS_OUTCOME, CS_RSP_OTHER, CS_COLUMN,
    CS_V2_FLAG, CS_V2_RSP_ROLE, CS_V2_LATE_FRAMES, CS_V2_EXIT_LAG
};

typedef struct pl_csrc { int source; int ref; } pl_csrc;

static int pl_col_add(pl_player* p, const char* name, int type, int source, int ref, int family) {
    int i;
    pl_col* c;
    if (strlen(name) > YTB_MAX_NAME) {
        pl_fail(p, "the data column '%s' is longer than %d bytes: shorten the stimulus, role or column name", name, YTB_MAX_NAME);
        return -1;
    }
    for (i = 0; i < p->n_cols; i++)
        if (strcmp(p->cols[i].name, name) == 0) {
            if (p->col_family[i] != family) {
                pl_fail(p, "the data column '%s' comes from two sources (a table, a template's columns, a built-in column, ...)", name);
                return -1;
            }
            /* one name, a jitter in one leaf and a text in another: the
             * column holds text, and a duration is its exact decimal */
            if (p->cols[i].type != type) p->cols[i].type = YTR_COL_STRING;
            return i;
        }
    if (p->n_cols >= YTR_DATA_MAX_COLS) {
        pl_fail(p, "the session's rows need more than %d columns", YTR_DATA_MAX_COLS);
        return -1;
    }
    c = &p->cols[p->n_cols];
    snprintf(c->name, sizeof c->name, "%s", name);
    c->type = type;
    p->csrc[p->n_cols].source = source;
    p->csrc[p->n_cols].ref = ref;
    p->col_family[p->n_cols] = family;
    return p->n_cols++;
}

enum { CF_TABLE = 1, CF_VAR, CF_BUILTIN, CF_COLUMN, CF_RSP };

/* A column for each table column, var and jitter that a leaf has, in the
 * order of the tree, and the template's columns after the response's. */
static int pl_columns_tree(pl_player* p, int pass) {
    int i;
    for (i = 0; i < p->n_leaves; i++) {
        const yexp_node* n;
        const pl_leaf* lf = &p->leaves[i];
        /* 2.10 item 3's order: tables, vars, jitters; trial_seed and the
         * data come after (pass 1) */
        if (pass == 1) {
            for (n = lf->node; n; n = n->parent) {
                int k;
                for (k = 0; k < n->n_data; k++)
                    if (pl_col_add(p, n->data[k].key, YTR_COL_STRING, CS_VAR, 0, CF_VAR) < 0) return -1;
            }
            continue;
        }
        /* a leaf's table, then the containers' tables (2.10 item 3) */
        for (n = lf->node; n; n = n->parent) {
            if (n->table) {
                const ytb_table* t = pl_table_get(p, n->table);
                int c;
                if (!t) return -1;
                for (c = 0; c < t->n_cols; c++)
                    if (pl_col_add(p, ytb_col_name(t, c), YTR_COL_STRING, CS_VAR, c, CF_VAR) < 0) return -1;
            }
        }
        for (n = lf->node; n; n = n->parent) {
            int k;
            for (k = 0; k < n->n_vars; k++) {
                int kind = n->vars[k].value->kind;
                if ((kind == YEXP_V_WALK2D || kind == YEXP_V_UNIFORM) && !pl_v2_reads(p, lf->node->trial, n->vars[k].key)) continue;
                if (kind == YEXP_V_WALK2D) {
                    /* 3.14: a walk's five columns */
                    static const char* const sfx[5] = { "_x", "_y", "_from_x", "_from_y", "_deg" };
                    int c5;
                    for (c5 = 0; c5 < 5; c5++) {
                        char nm[YTB_MAX_NAME + 8];
                        snprintf(nm, sizeof nm, "%s%s", n->vars[k].key, sfx[c5]);
                        if (pl_col_add(p, nm, YTR_COL_STRING, CS_VAR, 0, CF_VAR) < 0) return -1;
                    }
                    continue;
                }
                if (pl_col_add(p, n->vars[k].key, YTR_COL_STRING, CS_VAR, 0, CF_VAR) < 0) return -1;
            }
            for (k = 0; k < n->n_rule_vars; k++)
                if (pl_col_add(p, n->rule_vars[k].name, YTR_COL_STRING, CS_VAR, 0, CF_VAR) < 0) return -1;
        }
        for (n = lf->node; n; n = n->parent) {
            int k;
            for (k = 0; k < n->n_jitters; k++)
                if (pl_col_add(p, n->jitters[k], YTR_COL_TIME_NS, CS_VAR, 0, CF_VAR) < 0) return -1;
        }
    }
    return 0;
}

static int pl_columns_stim(pl_player* p) {
    int i;
    char name[128];
    /* <s>_* for each recorded stimulus, in the order first recorded */
    for (i = 0; i < p->n_tmpls; i++) {
        int k;
        for (k = 0; k < p->tmpls[i].n_record; k++) {
            const char* s = p->tmpls[i].def->record[k];
            static const struct { const char* suf; int type; int src; } R[] = {
                { "_onset_s", YTR_COL_TIME_NS, CS_STIM_ONSET }, { "_offset_s", YTR_COL_TIME_NS, CS_STIM_OFFSET },
                { "_frames", YTR_COL_INT, CS_STIM_FRAMES }, { "_residual_s", YTR_COL_TIME_NS, CS_STIM_RESIDUAL },
                { "_tier", YTR_COL_INT, CS_STIM_TIER }, { "_dropped", YTR_COL_INT, CS_STIM_DROPPED },
                { "_flags", YTR_COL_INT, CS_STIM_FLAGS },
            };
            size_t j;
            for (j = 0; j < sizeof R / sizeof R[0]; j++) {
                snprintf(name, sizeof name, "%s%s", s, R[j].suf);
                if (strlen(name) > YTB_MAX_NAME) { pl_fail(p, "the column '%s' is longer than %d bytes", name, YTB_MAX_NAME); return -1; }
                if (pl_col_add(p, name, R[j].type, R[j].src, p->tmpls[i].record_stims[k], CF_BUILTIN) < 0) return -1;
            }
        }
    }
    /* <s>_seed, _updates, _digest: every rdk */
    for (i = 0; i < p->n_stims; i++)
        if (p->stims[i].def->kind == YEXP_RDK) {
            const char* s = p->stims[i].def->name;
            snprintf(name, sizeof name, "%s_seed", s);
            if (pl_col_add(p, name, YTR_COL_STRING, CS_RDK_SEED, i, CF_BUILTIN) < 0) return -1;
            snprintf(name, sizeof name, "%s_updates", s);
            if (pl_col_add(p, name, YTR_COL_INT, CS_RDK_UPDATES, i, CF_BUILTIN) < 0) return -1;
            snprintf(name, sizeof name, "%s_digest", s);
            if (pl_col_add(p, name, YTR_COL_STRING, CS_RDK_DIGEST, i, CF_BUILTIN) < 0) return -1;
        }
    return 0;
}

static yjs_value* pl_header_versions(pl_player* p, yjs_arena* a) {
    yjs_value* o = yjs_new(a, YJS_OBJECT);
    yjs_set(a, o, "experiment", yjs_new_stringz(a, yexp_version()));
    yjs_set(a, o, "trials", yjs_new_stringz(a, ytr_version()));
    yjs_set(a, o, "timeline", yjs_new_stringz(a, ytl_version()));
    yjs_set(a, o, "response", yjs_new_stringz(a, yrsp_version()));
    yjs_set(a, o, "rdk", yjs_new_stringz(a, yrdk_version()));
    yjs_set(a, o, "dataset", yjs_new_stringz(a, yds_version()));
    yjs_set(a, o, "screen", yjs_new_stringz(a, yscr_version()));
    yjs_set(a, o, "gfx", yjs_new_stringz(a, ygfx_version()));
    yjs_set(a, o, "color", yjs_new_stringz(a, ycol_version()));
    yjs_set(a, o, "table", yjs_new_stringz(a, ytb_version()));
    yjs_set(a, o, "json", yjs_new_stringz(a, yjs_version()));
    yjs_set(a, o, "pack", yjs_new_stringz(a, YPAK_VERSION_STRING));
    yjs_set(a, o, "rigfile", yjs_new_stringz(a, yrig_version()));
    yjs_set(a, o, "stair", yjs_new_stringz(a, yst_version()));
    yjs_set(a, o, "quest", yjs_new_stringz(a, yqst_version()));
    yjs_set(a, o, "aep", yjs_new_stringz(a, yaep_version()));
    yjs_set(a, o, "audio", yjs_new_stringz(a, yau_version()));
    if (p->def->format_version >= 2) yjs_set(a, o, "sig", yjs_new_stringz(a, ysig_version()));
    {
        /* the device headers a role's family names (devices.c) */
        int i, k, has[3] = { 0, 0, 0 };
        for (i = 0; i < p->def->n_roles; i++)
            for (k = 0; k < p->def->roles[i].n_family; k++) has[pl_xdev_kind(p->def->roles[i].family[k])] = 1;
        if (has[PL_X_EYE]) yjs_set(a, o, "eye", yjs_new_stringz(a, pl_xdev_versions(PL_X_EYE)));
        if (has[PL_X_DPX]) yjs_set(a, o, "dpx", yjs_new_stringz(a, pl_xdev_versions(PL_X_DPX)));
    }
    return o;
}

static int pl_dataset_open(pl_player* p) {
    yds_desc d;
    yjs_arena a;
    yjs_value* s, *fields;
    char line[1024], seedbuf[32];
    int i;
    memset(&d, 0, sizeof d);
    yjs_arena_init_heap(&a, 0);
    s = yjs_new(&a, YJS_OBJECT);
    fields = yjs_new(&a, YJS_OBJECT);
    yjs_set(&a, s, "experiment_id", yjs_new_stringz(&a, p->experiment_id));
    yjs_set(&a, s, "experiment_id_stored", yjs_new_stringz(&a, p->stored_id));
    yjs_set(&a, s, "pack_id", yjs_new_stringz(&a, p->pack_id));
    yjs_set(&a, s, "rig_profile_sha256", yjs_new_stringz(&a, p->rig_hash));
    snprintf(seedbuf, sizeof seedbuf, "%llu", (unsigned long long)p->seed);
    yjs_set(&a, s, "seed", yjs_new_stringz(&a, seedbuf));
    yjs_set(&a, s, "player_version", yjs_new_stringz(&a, PL_VERSION_STRING));
    yjs_set(&a, s, "format_version", yjs_new_int(&a, p->def->format_version));
    if (pl_v2_session_json(p, &a, s) < 0) { yjs_arena_free(&a); return -1; }
    yjs_set(&a, s, "headers", pl_header_versions(p, &a));
    for (i = 0; i < p->def->n_fields; i++) {
        pl_val_text(&p->field_values[i], p->text_buf, p->max_text + 1);
        yjs_set(&a, fields, p->def->fields[i].name, yjs_new_stringz(&a, p->text_buf));
    }
    yjs_set(&a, s, "session_fields", fields);
    yscr_describe(&p->scr, line, sizeof line);
    yjs_set(&a, s, "screen", yjs_new_stringz(&a, line));
    {   /* the display the window is on: an SDL id names it for
         * this process only, so its name and bounds too */
        yscr_display_info di;
        yscr_get_display(&p->scr, &di);
        if (di.id) {
            yjs_value* o = yjs_new(&a, YJS_OBJECT);
            yjs_value* b = yjs_new(&a, YJS_ARRAY);
            yjs_set(&a, o, "name", yjs_new_stringz(&a, di.name));
            yjs_push(&a, b, yjs_new_int(&a, di.x));
            yjs_push(&a, b, yjs_new_int(&a, di.y));
            yjs_push(&a, b, yjs_new_int(&a, di.w));
            yjs_push(&a, b, yjs_new_int(&a, di.h));
            yjs_set(&a, o, "bounds", b);
            yjs_set(&a, o, "primary", yjs_new(&a, di.primary ? YJS_TRUE : YJS_FALSE));
            /* two monitors of one model at one set of bounds on two X
             * screens differ only by it */
            if (di.x_display[0]) yjs_set(&a, o, "x_display", yjs_new_stringz(&a, di.x_display));
            yjs_set(&a, o, "from_rig", yjs_new(&a, p->have_rig && p->rig->monitor.set && !p->args.sim ? YJS_TRUE : YJS_FALSE));
            yjs_set(&a, s, "display", o);
        }
    }
    if (!p->args.sim || p->have_rig) {
        /* every onset of the data includes it (docs/player.md, "Reference:
         * data"); the check says whether the photodiode run behind it is
         * the file the profile names. A --sim run without a profile keeps
         * its bytes. */
        yjs_set(&a, s, "display_onset_offset_s", yjs_new_fixed(&a, p->onset_offset_ns, 9));
        if (p->have_rig && p->rig->display.set)
            yjs_set(&a, s, "display_onset_offset_check", yjs_new_stringz(&a, yrig_check_name(p->rig->display.latency.check)));
    }
    if (p->have_cal) {
        ycol_ctx_describe(&p->cx, line, sizeof line);
        yjs_set(&a, s, "color", yjs_new_stringz(&a, line));
    }
    if (p->audio_open) {
        yau_caps ac;
        yau_describe(&p->audio, line, sizeof line);
        yjs_set(&a, s, "audio", yjs_new_stringz(&a, line));
        /* the device by its id too: names repeat */
        yau_get_caps(&p->audio, &ac);
        {
            yjs_value* o = yjs_new(&a, YJS_OBJECT);
            yjs_set(&a, o, "name", yjs_new_stringz(&a, ac.name));
            yjs_set(&a, o, "id", yjs_new_stringz(&a, ac.id));
            yjs_set(&a, o, "from_rig", yjs_new(&a, p->have_rig && p->rig->audio.set && !p->args.sim ? YJS_TRUE : YJS_FALSE));
            yjs_set(&a, s, "audio_device", o);
        }
    }
    /* 2.10's device rows: in --sim each role is the scripted participant or
     * the in-process sink; there is no device, port or serial number. A
     * real run gives the binding, the port found, what the device said it
     * is, which physical device it is, and its events' tier
     * (devices_spec 11.4). */
    {
        yjs_value* roles = yjs_new(&a, YJS_ARRAY);
        for (i = 0; i < p->def->n_roles; i++) {
            yjs_value* o = yjs_new(&a, YJS_OBJECT);
            const pl_role* r = &p->roles[i];
            yjs_set(&a, o, "role", yjs_new_stringz(&a, p->def->roles[i].name));
            yjs_set(&a, o, "direction", yjs_new_stringz(&a, p->def->roles[i].direction == 0 ? "in" : p->def->roles[i].direction == 1 ? "out" : "both"));
            if (p->args.sim) {
                const yrig_role* rr = p->have_rig ? yrig_find(p->rig, p->def->roles[i].name) : NULL;
                yjs_set(&a, o, "bound", yjs_new_stringz(&a, rr && rr->family[0] ? rr->family : "sim"));
            } else {
                yjs_set(&a, o, "bound", yjs_new_stringz(&a, r->rig ? r->rig->family : r->keyboard ? "keyboard" : "none"));
                if (r->rig) yjs_set(&a, o, "key", yjs_new_stringz(&a, r->rig->key));
                pl_dev_session(r, &a, o);   /* a box: its port and which device (devices.c) */
                if (r->x) pl_xdev_session(p, r, &a, o);   /* an eye tracker, a VPixx device */
                if (r->rig || r->keyboard) yjs_set(&a, o, "tier", yjs_new_int(&a, r->def->direction != 1 ? (int)r->source.tier : 0));
                if (r->def->min_tier) yjs_set(&a, o, "min_tier", yjs_new_int(&a, r->def->min_tier));
                if (r->below) yjs_set(&a, o, "below_tier", yjs_new(&a, YJS_TRUE));
                if (r->rule) yjs_set(&a, o, "rule", yjs_new_stringz(&a, p->trigger_roles[r->rule_out]->name));
            }
            yjs_push(&a, roles, o);
        }
        yjs_set(&a, s, "devices", roles);
    }
    if (!p->args.sim) {
        /* which profile bound the roles: a real run with no --rig takes the
         * user's own, so the data says which file that was */
        yjs_set(&a, s, "rig_profile", p->rig_path[0] ? yjs_new_stringz(&a, p->rig_path) : yjs_new(&a, YJS_NULL));
        if (p->args.allow_below) yjs_set(&a, s, "allow_below_tier", yjs_new_stringz(&a, p->args.allow_below));
        /* the gfx's programs: from the cache or compiled at open */
        ygfx_describe(&p->gfx, line, sizeof line);
        yjs_set(&a, s, "gfx", yjs_new_stringz(&a, line));
        if (p->def->units_deg) {
            yjs_set(&a, s, "view_distance_mm", yjs_new_double(&a, (double)p->view.distance_mm));
            yjs_set(&a, s, "view_width_mm", yjs_new_double(&a, (double)p->view.width_mm));
        }
    }
    /* a sim's start date is fixed so that two runs are byte-identical */
    if (p->args.sim) yjs_set(&a, s, "start_utc", yjs_new_stringz(&a, "1970-01-01T00:00:00Z"));
    d.dir = p->args.out_dir;
    d.session = s;
    d.trial_cols = p->ytr_cols;
    d.n_trial_cols = p->n_cols;
    if (!yds_open(&p->ds, &d)) { pl_fail(p, "the data set '%s': %s", p->args.out_dir, yds_error(&p->ds)); yjs_arena_free(&a); return -1; }
    yjs_arena_free(&a);
    p->ds_open = true;
    return 0;
}

/* pl_check()'s writer for the column checks, which discards: one, made
 * once (38 KB). */
static ytr_data* pl_check_scratch(pl_player* p) {
    if (!p->check_scratch) p->check_scratch = (ytr_data*)pl_alloc(p, sizeof(ytr_data));
    return p->check_scratch;
}

int pl_stream(pl_player* p, const char* name, const ytr_col* cols, int n) {
    int id;
    if (p->checking) {
        char err[sizeof p->ds.error];
        ytr_data* w = pl_check_scratch(p);
        if (!p->check_streams) p->check_streams = (const char**)pl_alloc(p, sizeof(char*) * (YDS_MAX_STREAMS + 1));
        if (!w || !p->check_streams) return -1;
        id = yds_stream_check(p->check_streams, p->n_check_streams, name, cols, n, w, err, sizeof err);
        if (id < 0) { pl_fail(p, "the stream '%s': %s", name, err); return -1; }
        /* below YDS_MAX_STREAMS: the check refuses the one past it */
        p->check_streams[p->n_check_streams] = name;
        return p->n_check_streams++;
    }
    id = yds_stream(&p->ds, name, cols, n);
    if (id < 0) { pl_fail(p, "the stream '%s': %s", name, yds_error(&p->ds)); return -1; }
    return id;
}

/* A stream per rdk (2.7), then version 2's traces: after the data set's
 * open, or in pl_check() with none. */
static int pl_streams_open(pl_player* p) {
    static const ytr_col rdk_cols[] = {
        YTR_COL(pl_rdk_step_row, trial_index, YTR_COL_INT), YTR_COL(pl_rdk_step_row, update, YTR_COL_INT),
        YTR_COL_D(pl_rdk_step_row, t_ns, YTR_COL_TIME_NS, 9),
        YTR_COL_D(pl_rdk_step_row, coherence, YTR_COL_DOUBLE, 0), YTR_COL_D(pl_rdk_step_row, direction, YTR_COL_DOUBLE, 0),
        YTR_COL_D(pl_rdk_step_row, speed, YTR_COL_DOUBLE, 0),
    };
    int i;
    for (i = 0; i < p->n_stims; i++)
        if (p->stims[i].def->kind == YEXP_RDK) {
            int sid;
            pl_at(p, PL_OBJ_STIMULUS, p->stims[i].def->name);
            if ((sid = pl_stream(p, p->stims[i].def->name, rdk_cols, (int)(sizeof rdk_cols / sizeof rdk_cols[0]))) < 0) return -1;
            p->stims[i].stream = sid;
        }
    pl_at(p, PL_OBJ_NONE, NULL);
    if (pl_xdev_streams(p) < 0) return -1;   /* an eye role's samples */
    return pl_v2_streams(p);
}

/* pl_check(): yds_open()'s check of trials.csv's columns (a writer that
 * discards), with no folder; the streams' checks follow (pl_stream()). */
static bool pl_discard(void* ctx, const void* bytes, size_t n) {
    (void)ctx;
    (void)bytes;
    (void)n;
    return true;
}
static int pl_columns_check(pl_player* p) {
    ytr_data* w = pl_check_scratch(p);
    ytr_data_desc dd;
    if (!w) return -1;
    memset(&dd, 0, sizeof dd);
    dd.write = pl_discard;
    dd.cols = p->ytr_cols;
    dd.n_cols = p->n_cols;
    if (!ytr_data_open(w, &dd)) {
        pl_fail(p, "the data set: yds_open: trial_cols: %s", ytr_data_error(w));
        ytr_data_close(w);
        return -1;
    }
    ytr_data_close(w);
    return 0;
}

/* 2.10's order; a column every leaf has is one column, and a leaf that lacks
 * one leaves it empty. */
int pl_columns_build(pl_player* p) {
    int i;
    static const ytr_col rsp[] = { YRSP_DATA_COLS };
    p->cols = (pl_col*)pl_alloc(p, sizeof(pl_col) * YTR_DATA_MAX_COLS);
    p->csrc = (pl_csrc*)pl_alloc(p, sizeof(pl_csrc) * YTR_DATA_MAX_COLS);
    p->col_family = (int*)pl_alloc(p, sizeof(int) * YTR_DATA_MAX_COLS);
    p->ytr_cols = (ytr_col*)pl_alloc(p, sizeof(ytr_col) * YTR_DATA_MAX_COLS);
    if (!p->cols || !p->csrc || !p->col_family || !p->ytr_cols) return -1;
    for (i = 0; i < p->def->n_fields; i++)
        if (pl_col_add(p, p->def->fields[i].name, YTR_COL_STRING, CS_FIELD, i, CF_BUILTIN) < 0) return -1;
    {
        static const struct { const char* n; int type; int src; } H[] = {
            { "node", YTR_COL_STRING, CS_NODE }, { "trial_type", YTR_COL_STRING, CS_TRIAL_TYPE },
            { "trial_index", YTR_COL_INT, CS_TRIAL_INDEX }, { "time_elapsed_s", YTR_COL_TIME_NS, CS_ELAPSED },
            { "index", YTR_COL_INT, CS_T_INDEX }, { "block", YTR_COL_INT, CS_BLOCK }, { "rep", YTR_COL_INT, CS_REP },
            { "condition", YTR_COL_INT, CS_CONDITION }, { "track", YTR_COL_INT, CS_TRACK },
            { "practice", YTR_COL_BOOL, CS_PRACTICE }, { "warmup", YTR_COL_BOOL, CS_WARMUP },
            { "requeued", YTR_COL_BOOL, CS_REQUEUED }, { "after_break", YTR_COL_BOOL, CS_AFTER_BREAK },
            { "first_in_block", YTR_COL_BOOL, CS_FIRST_IN_BLOCK },
        };
        size_t j;
        for (j = 0; j < sizeof H / sizeof H[0]; j++)
            if (pl_col_add(p, H[j].n, H[j].type, H[j].src, 0, CF_BUILTIN) < 0) return -1;
    }
    if (pl_columns_tree(p, 0) < 0) return -1;
    if (pl_col_add(p, "trial_seed", YTR_COL_STRING, CS_SEED, 0, CF_BUILTIN) < 0) return -1;
    if (pl_columns_tree(p, 1) < 0) return -1;
    if (pl_col_add(p, "method", YTR_COL_STRING, CS_METHOD, 0, CF_BUILTIN) < 0) return -1;
    if (pl_col_add(p, "level", YTR_COL_DOUBLE, CS_LEVEL, 0, CF_BUILTIN) < 0) return -1;
    if (pl_col_add(p, "estimate", YTR_COL_DOUBLE, CS_ESTIMATE, 0, CF_BUILTIN) < 0) return -1;
    if (pl_columns_stim(p) < 0) return -1;
    if (pl_col_add(p, "tier_worst", YTR_COL_INT, CS_TIER_WORST, 0, CF_BUILTIN) < 0) return -1;
    if (pl_col_add(p, "frames_dropped", YTR_COL_INT, CS_FRAMES_DROPPED, 0, CF_BUILTIN) < 0) return -1;
    if (pl_col_add(p, "flip_flags", YTR_COL_INT, CS_FLIP_FLAGS, 0, CF_BUILTIN) < 0) return -1;
    for (i = 0; i < p->n_triggers; i++) {
        char name[128];
        const char* r = p->trigger_roles[i]->name;
        snprintf(name, sizeof name, "%s_n", r);
        if (pl_col_add(p, name, YTR_COL_INT, CS_ROLE_N, i, CF_BUILTIN) < 0) return -1;
        snprintf(name, sizeof name, "%s_failed", r);
        if (pl_col_add(p, name, YTR_COL_INT, CS_ROLE_FAILED, i, CF_BUILTIN) < 0) return -1;
        snprintf(name, sizeof name, "%s_lag_max_s", r);
        if (pl_col_add(p, name, YTR_COL_TIME_NS, CS_ROLE_LAG, i, CF_BUILTIN) < 0) return -1;
    }
    for (i = 0; i < (int)(sizeof rsp / sizeof rsp[0]); i++)
        if (pl_col_add(p, rsp[i].name, rsp[i].type, CS_RSP_OTHER, i, CF_RSP) < 0) return -1;
    for (i = 0; i < p->n_tmpls; i++)
        if (p->tmpls[i].def->response && p->tmpls[i].def->response->signal_choices) {
            /* 3.15 item 8: the signal role whose sample crossed */
            if (pl_col_add(p, "rsp_role", YTR_COL_STRING, CS_V2_RSP_ROLE, 0, CF_RSP) < 0) return -1;
            break;
        }
    if (pl_col_add(p, "correct", YTR_COL_BOOL, CS_CORRECT, 0, CF_RSP) < 0) return -1;
    if (pl_col_add(p, "outcome", YTR_COL_STRING, CS_OUTCOME, 0, CF_RSP) < 0) return -1;
    for (i = 0; i < p->n_tmpls; i++) {
        int k;
        const yexp_template* t = p->tmpls[i].def;
        for (k = 0; k < t->n_columns; k++)
            if (pl_col_add(p, t->columns[k].key, t->columns[k].value->kind == YEXP_V_TIME ? YTR_COL_TIME_NS : YTR_COL_STRING,
                           CS_COLUMN, 0, CF_COLUMN) < 0) return -1;
    }
    for (i = 0; i < p->n_tmpls; i++) {
        /* 3.15 item 10: each flag, in the order of flags */
        int k;
        const yexp_template* t = p->tmpls[i].def;
        for (k = 0; k < t->n_flags; k++)
            if (pl_col_add(p, t->flags[k], YTR_COL_BOOL, CS_V2_FLAG, k, CF_COLUMN) < 0) return -1;
    }
    /* the trial's frames that a late report (sig.h) changed after they
     * were drawn */
    if (pl_v2_any_graph(p) && pl_col_add(p, "late_frames", YTR_COL_INT, CS_V2_LATE_FRAMES, 0, CF_BUILTIN) < 0) return -1;
    if (pl_v2_any_graph(p) && pl_col_add(p, "exit_lag_max_s", YTR_COL_TIME_NS, CS_V2_EXIT_LAG, 0, CF_BUILTIN) < 0) return -1;
    for (i = 0; i < p->n_cols; i++) {
        memset(&p->ytr_cols[i], 0, sizeof p->ytr_cols[i]);
        p->ytr_cols[i].name = p->cols[i].name;
        p->ytr_cols[i].type = (ytr_col_type)p->cols[i].type;
        p->ytr_cols[i].offset = YTR_UNBOUND;
    }
    if (p->checking ? pl_columns_check(p) < 0 : pl_dataset_open(p) < 0) return -1;
    return pl_streams_open(p);
}

/* --- the participant --------------------------------------------------- */

int pl_script_load(pl_player* p, const char* path) {
    FILE* fp = fopen(path, "r");
    char line[512];
    int cap = 0;
    if (!fp) { pl_fail(p, "the script '%s' cannot be read", path); return -1; }
    if (!fgets(line, sizeof line, fp)) { fclose(fp); return 0; }   /* the header */
    while (fgets(line, sizeof line, fp)) {
        char resp[128] = "";
        int trial = -1;
        double rt = 0.3, hold = 0.08;
        int n;
        char* c1, *c2, *c3;
        size_t L = strcspn(line, "\r\n");
        line[L] = 0;
        c1 = strchr(line, ',');
        if (!c1) continue;
        *c1 = 0;
        trial = atoi(line);
        c2 = strchr(c1 + 1, ',');
        if (c2) *c2 = 0;
        snprintf(resp, sizeof resp, "%s", c1 + 1);
        if (c2) {
            c3 = strchr(c2 + 1, ',');
            if (c3) { *c3 = 0; hold = atof(c3 + 1); }
            rt = atof(c2 + 1);
        }
        (void)n;
        if (p->n_script == cap) {
            int nc = cap ? cap * 2 : 256;
            pl_script_row* q = (pl_script_row*)pl_alloc(p, sizeof(pl_script_row) * (size_t)nc);
            if (!q) { fclose(fp); return -1; }
            if (p->n_script) memcpy(q, p->script, sizeof(pl_script_row) * (size_t)p->n_script);
            p->script = q;
            cap = nc;
        }
        /* several presses a trial: rows of one trial index together, each
         * pressed after the previous one's release (a key's events go in
         * time order) */
        /* in ns, each value rounded as the presses are: a double sum can
         * round past a press that player.md's "at least" allows */
        if (p->n_script > 0 && p->script[p->n_script - 1].trial == trial && resp[0] &&
            (p->script[p->n_script - 1].silent ||
             llround(rt * 1e9) < llround(p->script[p->n_script - 1].rt_s * 1e9) + llround(p->script[p->n_script - 1].hold_s * 1e9))) {
            fclose(fp);
            pl_fail(p, "the script '%s': trial %d: a second press must follow the first's release (rt_s at least the last row's rt_s + hold_s) and a silent row is the trial's only row", path, trial);
            return -1;
        }
        p->script[p->n_script].trial = trial;
        p->script[p->n_script].silent = !resp[0];
        p->script[p->n_script].rt_s = rt;
        p->script[p->n_script].hold_s = hold;
        p->script[p->n_script].resp = resp[0] ? (char*)pl_alloc(p, strlen(resp) + 1) : NULL;
        if (resp[0]) strcpy(p->script[p->n_script].resp, resp);
        p->n_script++;
    }
    fclose(fp);
    return 0;
}

volatile int pl_loop_active;

static double pl_participant_rand(pl_player* p) { return ytr_splitmix(&p->participant_rng); }

/* Decide this trial's press. Called once the response is armed. */
/* trial: the session trial being planned (version 2 counts it before the
 * plan, version 1 after) */
static void pl_participant_plan(pl_player* p, int trial) {
    pl_tmpl* t = p->tmpl;
    int answer = -1, i;
    p->press_planned = false;
    p->press_pending = false;
    p->silent = true;
    p->script_k = -1;
    if (!t->collector || !p->args.sim) return;   /* a real run's participant is real */
    if (p->env.key_answer_known) {
        for (i = 0; i < t->n_choices; i++)
            if (strcmp(t->choice_keys[i], p->key_answer) == 0) answer = i;
    }
    p->press_rt = p->args.rt_s > 0 ? p->args.rt_s : 0.3;
    p->press_hold = 0.08;
    /* a script with no rows is a script: every trial silent, not `correct` */
    if (p->args.participant && strncmp(p->args.participant, "script:", 7) == 0) {
        int k = -1;
        if (trial >= 0 && trial < p->n_script && p->script[trial].trial == trial) k = trial;
        else for (i = 0; i < p->n_script; i++) if (p->script[i].trial == trial) k = i;
        if (k < 0) return;   /* not in the script: silent */
        while (k > 0 && p->script[k - 1].trial == trial) k--;   /* its first row */
        if (p->script[k].silent) return;
        p->press_choice = -1;
        for (i = 0; i < t->n_choices; i++)
            if (strcmp(t->choice_keys[i], p->script[k].resp) == 0 ||
                strcmp(t->collector->ch[i].name ? t->collector->ch[i].name : "", p->script[k].resp) == 0)
                p->press_choice = i;
        if (p->press_choice < 0) { pl_fail(p, "trial %d: the script's response '%s' is not a choice", trial, p->script[k].resp); return; }
        p->press_rt = p->script[k].rt_s;
        p->press_hold = p->script[k].hold_s;
        p->silent = false;
        p->script_k = k;
        return;
    }
    {
        const char* m = p->args.participant ? p->args.participant : "correct";
        if (strcmp(m, "silent") == 0) return;
        if (t->n_choices == 0) { p->press_choice = -1; p->silent = false; return; }
        if (answer < 0) answer = 0;
        p->press_choice = answer;
        if (m[0] == 'p' && m[1] == '=') {
            double correct_p = atof(m + 2);
            if (pl_participant_rand(p) >= correct_p) p->press_choice = (answer + 1) % t->n_choices;
        }
        p->silent = false;
    }
}

static void pl_participant_arm(pl_player* p, int64_t onset) {
    if (p->silent || p->press_planned) return;
    p->press_onset = onset;
    p->press_at = onset + (int64_t)llround(p->press_rt * 1e9);
    p->release_at = p->press_at + (int64_t)llround(p->press_hold * 1e9);
    p->press_planned = true;
    p->press_pending = true;
}

/* --- trials ------------------------------------------------------------ */

static void pl_env_trial(pl_player* p) {
    pl_env* e = &p->env;
    memset(e, 0, sizeof *e);
    e->node = p->leaf->node;
    e->t = p->tmpl->def;
    e->trials = &p->trials;
    e->ti = &p->ti;
    e->phase = PL_PH_TRIAL;
    e->rt_ns = YRSP_NO_TIME;
    if (p->track) e->method = p->track->def->name;
}

static double pl_to_stim_units(const pl_method* m, double x) { return m->def->log10 ? pow(10.0, x) : x; }

static int pl_stim_begin_trial(pl_player* p, const yscr_frame* f) {
    int i;
    /* The michelson stimulus first: any other stimulus's key may read
     * $contrast_shown, and stimuli are sorted by name. Its direction keys
     * come before the contrast that depends on them. */
    for (i = 0; i < p->n_stims; i++) {
        pl_stim* s = &p->stims[i];
        ycol_shown sh;
        double m;
        ycol_rgb dir;
        int k;
        if (s->def->kind == YEXP_RDK) s->rdk_moving = false;   /* a template that does not use it must not see the last one's */
        if (!p->tmpl->stim_used[i] || !s->michelson) continue;
        for (k = 0; k < s->def->n_props; k++)
            if (strncmp(s->def->props[k].key, "dir_", 4) == 0 && pl_apply_prop(p, s, &s->def->props[k]) < 0) return -1;
        dir.r = s->gs.dir[0];
        dir.g = s->gs.dir[1];
        dir.b = s->gs.dir[2];
        if (!p->have_cal) { pl_fail(p, "stimulus '%s': a michelson contrast needs a calibration", s->def->name); return -1; }
        if (pl_eval_num(p, &p->env, s->michelson, &m) < 0) return -1;
        if (ycol_michelson(&p->cx, m, dir, 8, &sh) < 0) { pl_fail(p, "stimulus '%s': %s", s->def->name, sh.why ? sh.why : "michelson"); return -1; }
        s->gs.contrast = (float)sh.scene;
        /* the loader allows one michelson stimulus shown per template, so
         * one $contrast_shown per trial */
        p->env.contrast_shown = sh.shown;
        p->env.have_shown = true;
    }
    for (i = 0; i < p->n_stims; i++) {
        pl_stim* s = &p->stims[i];
        if (!p->tmpl->stim_used[i]) continue;
        if (pl_apply_writes(p, s, PL_KEY_TRIAL) < 0) return -1;
        if (s->def->kind == YEXP_TEXT && !pl_value_after(s->text_value)) {
            if (pl_stim_set_text(p, s) < 0) return -1;
        } else if (s->def->kind == YEXP_TEXT) {
            s->n_runs = 0;   /* no text until `after` is built */
        }
        if (s->def->kind == YEXP_IMAGE) {
            const yexp_prop* tx = yexp_prop_get(s->def->props, s->def->n_props, "texture");
            pl_val v;
            int k;
            if (pl_eval(p, &p->env, tx->value, &v) < 0) return -1;
            if (v.kind != YEXP_V_STRING) { pl_fail(p, "stimulus '%s': 'texture' is not an entry name", s->def->name); return -1; }
            for (k = 0; k < p->n_tex; k++)
                if (strcmp(p->tex_names[k], v.str) == 0) { s->gs.tex = p->tex[k]; break; }
            if (k == p->n_tex) { pl_fail(p, "stimulus '%s': the texture '%s' was not preloaded", s->def->name, v.str); return -1; }
        }
        if (s->def->kind == YEXP_RDK) {
            s->n_steps = 0;
            s->n_flushed = 0;
            s->rdk_seed = ytr_trial_seed(&p->trials, p->ti.index);
        }
        if (s->def->kind == YEXP_SOUND) {
            s->sound_id = 0;
        }
    }
    (void)f;
    return 0;
}

/* The initial value of each channel: 0 for a visibility, the stimulus's
 * value for a property, so each trial starts from its own values and the
 * previous trial's last tween cannot leak (ytl_open() resets the handle). */
static int pl_timeline_reset(pl_player* p) {
    int i;
    /* a literal key's value is read from the load's copy: the field itself
     * holds whatever the last trial's channel wrote */
    for (i = 0; i < p->n_channels; i++)
        p->tl_initial[i] = !p->chan_src[i] ? 0.0f : p->chan_dyn[i] ? *p->chan_src[i] : p->chan_base[i];
    if (!ytl_open(&p->tl, &p->tl_desc)) { pl_fail(p, "the timeline: %s", ytl_error(&p->tl)); return -1; }
    return 0;
}

static int pl_build_after(pl_player* p, int64_t start) {
    const yexp_template* d = p->tmpl->def;
    ytl_op* ops = p->tmpl->ops;
    int cap = p->tmpl->ops_cap, n = 0;
    int64_t cursor = start;
    int r, i;
    for (i = 0; i < p->n_stims; i++) {
        pl_stim* s = &p->stims[i];
        if (!p->tmpl->stim_used[i]) continue;
        if (pl_apply_writes(p, s, PL_KEY_AFTER) < 0) return -1;
        if (s->def->kind == YEXP_TEXT && pl_value_after(s->text_value) && pl_stim_set_text(p, s) < 0) return -1;
    }
    memset(&ops[0], 0, sizeof ops[0]);
    ops[0].op = YTL_OP_AT;
    ops[0].t_ns = start;
    n = 1;
    p->ops_latest = start;
    r = pl_build_ops(p, d->after, d->n_after, ops + n, cap - n - 2, &cursor);
    if (r < 0) return -1;
    n += r;
    /* a backward at_s leaves the cursor before steps already scheduled: the
     * end goes at the latest of them, so none is dropped */
    memset(&ops[n], 0, sizeof ops[n]);
    ops[n].op = YTL_OP_AT;
    ops[n].t_ns = p->ops_latest;
    n++;
    memset(&ops[n], 0, sizeof ops[n]);
    ops[n].op = YTL_OP_MARK;
    ops[n].code = PL_MARK_END;
    n++;
    n = pl_v2_tweens_take(p, ops, n);
    if (n < 0) return -1;
    p->q = ytl_seq_on(&p->tl, PL_BASE_TRIAL);
    r = ytl_run(&p->q, ops, n);
    if (r != 0 || p->q.err) { pl_fail(p, "template '%s': the 'after' table: %s (op %d)", d->name, ytl_strerror(r ? r : p->q.err), p->q.err_call); return -1; }
    return 0;
}

/* Version 2's events templates build `after` when their events are done. */
int pl_after_build(pl_player* p, int64_t start) { return pl_build_after(p, start); }

/* One leaf finished or could not start: push its iteration's loop rule. */
static void pl_leaf_close(pl_player* p) {
    if (p->trials_open) {
        ytr_close(&p->trials);
        p->trials_open = false;
    }
    p->leaf = NULL;
}

static int pl_stack_iters(pl_player* p, int* iters, int cap) {
    int i, n = 0;
    for (i = 1; i < p->sp && n < cap; i++) iters[n++] = p->stack[i].iteration;
    return n;
}

static int pl_leaf_open_body(pl_player* p, pl_leaf* lf, int iter);
/* A leaf's run: its seed, its ytr_open(), its variables' draws. */
static int pl_leaf_open(pl_player* p, pl_leaf* lf, int iter) {
    int rc;
    YRT_ZONE(z, "pl.leaf_open");
    rc = pl_leaf_open_body(p, lf, iter);
    YRT_ZONE_END(z);
    return rc;
}

static int pl_leaf_open_body(pl_player* p, pl_leaf* lf, int iter) {
    int iters[PL_MAX_DEPTH_STACK];
    int n = pl_stack_iters(p, iters, PL_MAX_DEPTH_STACK - 1);
    uint64_t seed;
    iters[n++] = iter;
    seed = pl_node_seed(p->seed, lf->node->path, iters, n);
    /* compare.py and the operator use these; the session's seed is enough to
     * rederive each (D8), so a full log counts the rest and goes on */
    if (p->n_node_seeds < PL_SEED_LOG) {
        p->node_seeds[p->n_node_seeds].path = lf->node->path;
        p->node_seeds[p->n_node_seeds].iteration = iter;
        p->node_seeds[p->n_node_seeds].seed = seed;
        p->n_node_seeds++;
    } else {
        p->n_seeds_unlogged++;
    }
    p->leaf_rng = seed;
    lf->desc.seed = seed;
    lf->desc.rng = ytr_splitmix;
    lf->desc.rng_ctx = &p->leaf_rng;
    if (!ytr_open(&p->trials, &lf->desc)) { pl_fail(p, "node '%s': %s", lf->node->path, ytr_error(&p->trials)); return -1; }
    p->trials_open = true;
    p->leaf = lf;
    if (pl_v2_leaf_open(p, seed) < 0) return -1;
    p->leaf_iter = iter;
    p->leaf_loop_pass = 0;
    p->leaf_n_correct = p->leaf_n_counted = 0;
    p->leaf_pass_trials = 0;
    p->leaf_requeues = 0;
    return 0;
}

/* Walk the tree to the next leaf that has a trial to give. */
int pl_walk_next_leaf(pl_player* p) {
    for (;;) {
        pl_stack* top;
        if (p->sp == 0) { p->walk_done = true; return 0; }
        /* a tree that loops over skipped nodes: spread over frames, so a frame
         * keeps its time; the walk is finite (repetitions and loop max are
         * bounded) and a tree in which no leaf can run is refused at load */
        if (++p->walk_frame_steps > PL_WALK_PER_FRAME) return 2;
        top = &p->stack[p->sp - 1];
        if (top->child >= top->n_children) {
            top->row++;
            if (top->row >= top->n_rows) { top->row = 0; top->rep++; }
            if (top->rep < top->n_reps) { top->child = 0; continue; }
            /* the iteration is complete: loop? */
            {
                const yexp_node* n = top->node;
                if (n && n->has_loop) {
                    double acc = top->n_counted > 0 ? (double)top->n_correct / top->n_counted : 0.0;
                    top->loop_pass++;
                    if (acc < n->loop_until && top->loop_pass < n->loop_max) {
                        top->rep = top->row = top->child = 0;
                        top->n_correct = top->n_counted = 0;
                        continue;
                    }
                }
            }
            p->sp--;
            continue;
        }
        {
            const yexp_node* n = &top->children[top->child++];
            int iter = top->child_iters[top->child - 1]++;
            /* if / unless read when the node starts (2.4) */
            {
                pl_env env;
                bool cond = true;
                memset(&env, 0, sizeof env);
                env.node = top->node;
                env.phase = PL_PH_SESSION;
                if (n->if_var) {
                    if (pl_eval_var_bool(p, &env, n->if_var, &cond) < 0) return -1;
                    if (!cond) continue;
                }
                if (n->unless_var) {
                    if (pl_eval_var_bool(p, &env, n->unless_var, &cond) < 0) return -1;
                    if (cond) continue;
                }
            }
            if (n->trial) {
                pl_leaf* lf = pl_leaf_of(p, n);
                if (!lf) { pl_fail(p, "node '%s': no leaf", n->path); return -1; }
                if (pl_leaf_open(p, lf, iter) < 0) return -1;
                p->walk_frame_steps += 64;   /* a ytr_open() is heavier than a node step */
                return 1;
            }
            if (p->sp >= PL_MAX_DEPTH_STACK) { pl_fail(p, "nodes nest more than %d levels", PL_MAX_DEPTH_STACK); return -1; }
            {
                pl_stack* s = &p->stack[p->sp++];
                memset(s, 0, sizeof *s);
                s->node = n;
                s->children = n->children;
                s->n_children = n->n_children;
                s->n_reps = n->repetitions > 0 ? n->repetitions : 1;
                s->iteration = iter;
                s->table = n->table ? pl_table_get(p, n->table) : NULL;
                s->n_rows = s->table ? (s->table->n_rows > 0 ? s->table->n_rows : 0) : 1;
                if (n->table && !s->table) { pl_fail(p, "node '%s': no table '%s'", n->path, n->table); return -1; }
                if (s->n_rows == 0) p->sp--;   /* a table with no rows runs nothing */
            }
        }
    }
}

int pl_eval_var_bool(pl_player* p, const pl_env* env, const char* name, bool* out) {
    pl_val v;
    if (pl_var(p, env, name, &v) < 0) return -1;
    if (v.kind == YEXP_V_BOOL) { *out = v.i != 0; return 0; }
    if (v.kind == YEXP_V_NUMBER && (v.num == 0.0 || v.num == 1.0)) { *out = v.num == 1.0; return 0; }
    pl_fail(p, "'$%s' in an 'if' or 'unless' is neither true nor false (0 or 1)", name);
    return -1;
}

/* The next trial of the session, through the leaves. 1 with a trial started,
 * 0 when the session is over, < 0 on an error. */
int pl_start_trial(pl_player* p, const yscr_frame* f) {
    int rc;
    p->walk_frame_steps = 0;
    for (;;) {
        if (!p->leaf) {
            rc = pl_walk_next_leaf(p);
            if (rc <= 0 || rc == 2) return rc;
        }
        if (p->args.max_trials && p->global_trial >= p->args.max_trials) { p->walk_done = true; pl_leaf_close(p); return 0; }
        {
            /* the trial's draws: its variables, jitters and walks */
            YRT_ZONE(zn, "pl.trial_next");
            rc = ytr_next(&p->trials, &p->ti);
            YRT_ZONE_END(zn);
        }
        if (rc >= 0) { p->leaf_pass_trials++; break; }
        if (rc != YTR_DONE) { pl_fail(p, "node '%s': %s", p->leaf->node->path, ytr_error(&p->trials)); return -1; }
        /* the leaf ran its last trial: its loop, else on to the next */
        {
            const yexp_node* n = p->leaf->node;
            if (n->has_loop) {
                double acc = p->leaf_n_counted > 0 ? (double)p->leaf_n_correct / p->leaf_n_counted : 0.0;
                p->leaf_loop_pass++;
                /* a pass with no trials (a done track) changes no accuracy,
                 * so the next would run none either: the loop ends */
                if (acc < n->loop_until && p->leaf_loop_pass < n->loop_max && p->leaf_pass_trials > 0) {
                    pl_leaf* lf = p->leaf;
                    int pass = p->leaf_loop_pass;
                    pl_leaf_close(p);
                    p->iter_counter = p->stack[p->sp - 1].child_iters[p->stack[p->sp - 1].child - 1]++;
                    if (pl_leaf_open(p, lf, p->iter_counter) < 0) return -1;
                    p->leaf_loop_pass = pass;
                    /* a reopen is a walk step as heavy as a leaf open: a
                     * frame yields past the budget, as the walk does */
                    p->walk_frame_steps += 64;
                    if (p->walk_frame_steps > PL_WALK_PER_FRAME) return 2;
                    continue;
                }
            }
            pl_leaf_close(p);
        }
    }

    p->walk_steps = 0;
    p->tmpl = p->leaf->tmpl;
    p->track = NULL;
    if (p->ti.track >= 0) {
        p->track = p->leaf->tracks[p->ti.track];
    }
    pl_env_trial(p);
    if (p->track) {
        double x = p->track->next_level(p->track);
        if (x != x) { pl_fail(p, "method '%s': no proposal", p->track->def->name); return -1; }
        p->env.level = pl_to_stim_units(p->track, x);
    }
    {
        YRT_ZONE(zb, "pl.stim_begin");
        rc = pl_stim_begin_trial(p, f);
        YRT_ZONE_END(zb);
        if (rc < 0) return -1;
    }
    {
        YRT_ZONE(zr, "pl.timeline_reset");
        rc = pl_timeline_reset(p);
        YRT_ZONE_END(zr);
        if (rc < 0) return -1;
    }
    if (ytl_anchor(&p->tl, PL_BASE_TRIAL, f->onset, 0) != 0) { pl_fail(p, "ytl_anchor: %s", ytl_error(&p->tl)); return -1; }
    p->trial_start_onset = f->onset;
    pl_v2_select(p);
    if (p->tmpl->v2) {
        /* version 2: states, the graph, the forms (v2.c) */
        p->trial_first_frame = f->index;
        p->global_trial++;
        p->frame_trial[f->index % PL_FRAME_RING] = p->global_trial - 1;
        {
            int rc2;
            YRT_ZONE(zv, "pl.v2_trial_start");
            rc2 = pl_v2_trial_start(p, f);
            YRT_ZONE_END(zv);
            if (rc2 < 0) return -1;
        }
        if (pl_rule_of(p, p->tmpl)) {
            /* a new window for the device's rule, and the trial its codes
             * belong to from here on. The collector has just armed with no
             * onset, so the rule is closed; pl_frame() gives it the bounds on
             * the frame that plans `from`, before the light */
            pl_role* ro = &p->roles[p->tmpl->role];
            pl_rule_arm* a = &p->rule_arms[ro->rule_out][p->n_rule_arms[ro->rule_out]++ % PL_RULE_ARMS];
            yrsp_rule_arm(ro->rule, p->tmpl->collector);
            a->trial = p->global_trial - 1;
            a->from = f->onset;
        }
        if (p->tmpl->collector && !p->tmpl->def->response->signal_choices) {
            pl_participant_plan(p, p->global_trial - 1);
            if (p->failed) return -1;
        }
        return 1;
    }
    {
        const yexp_template* d = p->tmpl->def;
        ytl_op* ops = p->tmpl->ops;
        int64_t cursor = 0;
        int n, r;
        p->ops_latest = 0;
        {
            /* the lowering of the trial's events (version 1) */
            YRT_ZONE(zo, "pl.build_ops");
            n = pl_build_ops(p, d->events, d->n_events, ops, p->tmpl->ops_cap, &cursor);
            YRT_ZONE_END(zo);
        }
        if (n < 0) return -1;
        if (d->response) {
            /* An `if` can leave `from` unshown, and then the window never
             * opens and no deadline can end the trial. */
            int ch = pl_channel(p, d->response->from, NULL), k, found = 0;
            for (k = 0; k < n; k++) if (ops[k].op == YTL_OP_ON && ops[k].ch == ch) found = 1;
            if (!found) {
                pl_fail(p, "template '%s', trial %d: the response's 'from' stimulus '%s' is not shown on this trial (its 'on' is inside an 'if' that is false), so the response can never end",
                        d->name, p->global_trial, d->response->from);
                return -1;
            }
        }
        p->q = ytl_seq_on(&p->tl, PL_BASE_TRIAL);
        r = n ? ytl_run(&p->q, ops, n) : 0;
        if (r != 0 || p->q.err) {
            pl_fail(p, "template '%s': the events table: %s (op %d)", d->name, ytl_strerror(r ? r : p->q.err), p->q.err_call);
            return -1;
        }
        p->events_end = p->q.t > p->ops_latest ? p->q.t : p->ops_latest;
        p->from_landed = false;
        p->from_frame = -1;
        p->press_pending = false;
        p->responding = false;
        p->in_trial = true;
        if (d->response) {
            yrsp_collector* c = p->tmpl->collector;
            int64_t dur = 0, minrt = 0;
            if (pl_eval_ns(p, &p->env, d->response->duration, &dur) < 0 || pl_eval_ns(p, &p->env, d->response->min_rt, &minrt) < 0) return -1;
            if (pl_window_check(p, d, dur, minrt) < 0) return -1;
            yrsp_arm(c, f->onset);
            yrsp_set_window(c, minrt, dur);
            /* a press or the deadline ends the window only once the landing
             * frame's flip record is in (yrsp_update_frame(), shown or not),
             * so `after` and the row hear one result, and a window with no
             * deadline cannot end on a press the record makes early
             * (player.md). PL_WAIT_FINAL_NS is a safety net only. */
            yrsp_set_wait_final(c, PL_WAIT_FINAL_NS);
            p->have_live = false;
            if (pl_rule_of(p, p->tmpl)) {
                /* a new window for the device's rule, and the trial its
                 * codes belong to from the arm on */
                pl_role* ro = &p->roles[p->tmpl->role];
                pl_rule_arm* a = &p->rule_arms[ro->rule_out][p->n_rule_arms[ro->rule_out]++ % PL_RULE_ARMS];
                yrsp_rule_arm(ro->rule, c);
                a->trial = p->global_trial;
                a->from = f->onset;
            }
            p->responding = true;
            p->env.key_answer_known = false;
            if (d->response->key_answer) {
                if (pl_eval_text(p, &p->env, d->response->key_answer, p->key_answer, p->max_text + 1) < 0) return -1;
                p->env.key_answer_known = true;
            }
            pl_participant_plan(p, p->global_trial);
            if (p->failed) return -1;
        } else {
            /* with no response, `after` follows the events at once (2.5) */
            int64_t start = p->events_end;
            p->env.phase = PL_PH_AFTER;
            if (pl_build_after(p, start) < 0) return -1;
        }
    }
    p->trial_first_frame = f->index;
    p->global_trial++;
    p->frame_trial[f->index % PL_FRAME_RING] = p->global_trial - 1;
    return 1;
}

/* The trial's window, before the trial runs, by name, for values known
 * only at run time (the loader refuses the ones it knows). 2.6, a reading
 * that follows ysp/response.h: a minimum rt at or past a deadline leaves
 * no time (the collector refuses it, and the trial would wait without
 * end). F37: a key response that a press does not end, with no count,
 * needs a deadline. */
int pl_window_check(pl_player* p, const yexp_template* d, int64_t dur, int64_t minrt) {
    const yexp_response* r = d->response;
    if (r && dur > 0 && minrt >= dur) {
        pl_fail(p, "template '%s': response: minimum_valid_rt_s %.9g s leaves no time in a duration_s of %.9g s on this trial; give minimum_valid_rt_s below duration_s (ysp/response.h refuses the window; 2.6)",
                d->name, (double)minrt / 1e9, (double)dur / 1e9);
        return -1;
    }
    if (!r || r->signal_choices || r->ends_trial || r->max_responses > 0 || dur > 0) return 0;
    pl_fail(p, "template '%s': response: duration_s is 0 on this trial, with response_ends_trial false and max_responses 0: nothing would end it; give duration_s above 0, max_responses, or response_ends_trial true (F37)", d->name);
    return -1;
}

/* --- rows ------------------------------------------------------------- */

static pl_row* pl_row_new(pl_player* p) {
    pl_row* r = &p->rows[p->row_head];
    if (r->used) {
        /* full: the frame records cannot keep up, or rows are faster than
         * the pipeline. Write the oldest with what it has. */
        pl_row_write_oldest(p);
        r = &p->rows[p->row_head];
    }
    /* the writer still reads the slot's last row: 16 trials behind, so
     * only a stalled disk gets here */
    while (pl_ld(&r->queued)) yrt_sleep_ns(YRT_MS(1));
    {
        char* keep = r->text;
        memset(r, 0, offsetof(pl_row, text));
        r->text = keep;
    }
    r->used = true;
    r->tier_worst = 0;
    p->row_head = (p->row_head + 1) % PL_PENDING_ROWS;
    r->text_len = 0;
    return r;
}

static size_t p_row_cap;   /* pl_run sets it; one session per process */

static char* pl_row_str(pl_row* r, const char* s) {
    size_t n = strlen(s);
    char* out;
    if (r->text_len + n + 1 > p_row_cap) return NULL;
    out = r->text + r->text_len;
    memcpy(out, s, n + 1);
    r->text_len += n + 1;
    return out;
}

/* A value's text as a row cell, in the row's arena. A value too long is a
 * named refusal: a cut value would be wrong data with nothing to flag it. */
static int pl_cell_text(pl_player* p, pl_row* r, const char* name, const pl_val* x, const char** out) {
    char* buf = p->text_buf;
    int rc = pl_val_text(x, buf, p->max_text + 1);
    if (rc == -2) { pl_fail(p, "internal: the column '%s' has a value longer than the load's bound of %zu bytes", name, p->max_text); return -1; }
    if (rc < 0) { pl_fail(p, "the column '%s': the value has no text", name); return -1; }
    *out = pl_row_str(r, buf);
    if (!*out) { pl_fail(p, "internal: the row's text for '%s' is over the load's bound of %zu bytes", name, p->row_text_cap); return -1; }
    return 0;
}

/* A column's value as a cell, set after the fill: a version 2 signal
 * column read at the trial's flush (pl_v2_trial_rows()). */
int pl_row_cell_value(pl_player* p, pl_row* r, int col, const pl_val* x) {
    const char* s = NULL;
    if (r->n_cells >= YTR_DATA_MAX_COLS) { pl_fail(p, "too many cells"); return -1; }
    if (pl_cell_text(p, r, p->cols[col].name, x, &s) < 0) return -1;
    r->cells[r->n_cells].col = col;
    r->cells[r->n_cells].type = 3;
    r->cells[r->n_cells].i = 0;
    r->cells[r->n_cells].d = 0;
    r->cells[r->n_cells].s = s;
    r->n_cells++;
    return 0;
}

/* Set the cells of the row's own columns, per trial, from the environment. */
static int pl_row_fill(pl_player* p, pl_row* r) {
    int i;
    if (pl_v2_row_fill(p, r) < 0) return -1;
    for (i = 0; i < p->n_cols; i++) {
        int src = p->csrc[i].source;
        const char* name = p->cols[i].name;
        const char* s = NULL;
        int64_t v = 0;
        double d = 0;
        int have = 0;   /* 0 none, 1 int64, 2 double, 3 string, 4 time ns, 5 bool */
        switch (src) {
        case CS_FIELD: {
            int f = p->csrc[i].ref;
            if (pl_cell_text(p, r, name, &p->field_values[f], &s) < 0) return -1;
            have = 3;
            break;
        }
        case CS_NODE: s = p->leaf->node->path; have = 3; break;
        case CS_TRIAL_TYPE: s = p->tmpl->def->name; have = 3; break;
        case CS_TRIAL_INDEX: v = r->trial_index; have = 1; break;
        case CS_ELAPSED: v = r->elapsed_ns; have = 4; break;
        case CS_T_INDEX: v = p->ti.index; have = 1; break;
        case CS_BLOCK: v = p->ti.block; have = 1; break;
        case CS_REP: v = p->ti.rep; have = 1; break;
        case CS_CONDITION: v = p->ti.condition; have = 1; break;
        case CS_TRACK: v = p->ti.track; have = 1; break;
        case CS_PRACTICE: v = p->ti.practice; have = 5; break;
        case CS_WARMUP: v = p->ti.warmup; have = 5; break;
        case CS_REQUEUED: v = p->ti.requeued; have = 5; break;
        case CS_AFTER_BREAK: v = p->ti.after_break; have = 5; break;
        case CS_FIRST_IN_BLOCK: v = p->ti.first_in_block; have = 5; break;
        case CS_VAR: {
            pl_val x;
            if (p->col_family[i] == CF_VAR) {
                int rc2 = pl_v2_var(p, &p->env, name, &x);
                if (rc2 < 0) return -1;
                if (rc2 > 0) {
                    /* a uniform (an array is one JSON cell) or a walk's column (3.14) */
                    if (pl_cell_text(p, r, name, &x, &s) < 0) return -1;
                    have = 3;
                    break;
                }
            }
            if (p->col_family[i] == CF_VAR) {
                /* per leaf: this name can be a `vars` here and `data` elsewhere */
                const yexp_node* n;
                const yexp_value* dv = NULL;
                int is_var = 0;
                for (n = p->leaf->node; n && !is_var && !dv; n = n->parent) {
                    int k;
                    for (k = 0; k < n->n_vars; k++)
                        if (strcmp(n->vars[k].key, name) == 0) {
                            /* a uniform or walk this leaf does not draw (3.14): empty */
                            int kd = n->vars[k].value->kind;
                            if (kd == YEXP_V_UNIFORM || kd == YEXP_V_WALK2D) { dv = NULL; is_var = 0; goto pl_var_none; }
                            is_var = 1;
                        }
                    for (k = 0; k < n->n_jitters; k++) if (strcmp(n->jitters[k], name) == 0) is_var = 1;
                    for (k = 0; k < n->n_rule_vars; k++) if (strcmp(n->rule_vars[k].name, name) == 0) is_var = 1;
                    if (!is_var) for (k = 0; k < n->n_data; k++) if (strcmp(n->data[k].key, name) == 0) dv = n->data[k].value;
                }
                if (is_var || dv) {
                    if (is_var ? pl_var(p, &p->env, name, &x) < 0 : pl_eval(p, &p->env, dv, &x) < 0) return -1;
                    if (p->cols[i].type == YTR_COL_TIME_NS) {
                        if (x.kind == YEXP_V_NUMBER) { v = x.flags & YEXP_VF_DURATION ? x.i : (int64_t)llround(x.num * 1e9); have = 4; }
                    } else {
                        if (pl_cell_text(p, r, name, &x, &s) < 0) return -1;
                        have = 3;
                    }
                    break;
                }
            }
            {
                /* a table column, here; in another leaf the same name can be
                 * a `vars` or `data` (the loader's order: vars, then tables) */
                const yexp_node* n;
                const ytb_table* tb = NULL;
                int col = -1, row = -1;
                for (n = p->leaf->node; n; n = n->parent) {
                    if (!n->table) continue;
                    tb = pl_table_get(p, n->table);
                    if (!tb) continue;
                    col = ytb_col(tb, name);
                    if (col < 0) continue;
                    if (n == p->leaf->node) row = p->ti.condition;
                    else {
                        int st;
                        for (st = p->sp - 1; st >= 0; st--)
                            if (p->stack[st].node == n) row = p->stack[st].row;
                    }
                    break;
                }
                if (col < 0 || row < 0) break;
                s = ytb_text(tb, row, col);
                have = s ? 3 : 0;
                break;
            }
        pl_var_none:
            break;
        }
        case CS_SEED: {
            char t[YDS_SEED_TEXT];
            if (p->leaf->desc.seed || p->leaf->desc.n_vars) {
                yds_seed_text(ytr_trial_seed(&p->trials, p->ti.index), t);
                s = pl_row_str(r, t);
                have = 3;
            }
            break;
        }
        case CS_METHOD: if (p->track) { s = p->track->def->name; have = 3; } break;
        case CS_LEVEL: if (p->track) { d = p->env.level; have = 2; } break;
        case CS_ESTIMATE: if (p->track) { d = p->env.estimate; have = 2; } break;
        case CS_RDK_SEED: {
            char t[32];
            snprintf(t, sizeof t, "%llu", (unsigned long long)p->stims[p->csrc[i].ref].rdk_seed);
            if (p->stims[p->csrc[i].ref].rdk_moving) { s = pl_row_str(r, t); have = 3; }
            break;
        }
        case CS_RDK_UPDATES: if (p->stims[p->csrc[i].ref].rdk_moving) { v = p->stims[p->csrc[i].ref].n_flushed + p->stims[p->csrc[i].ref].n_steps; have = 1; } break;
        case CS_RDK_DIGEST: {
            char t[20];
            if (p->stims[p->csrc[i].ref].rdk_moving) {
                snprintf(t, sizeof t, "%016llx", (unsigned long long)yrdk_digest(&p->stims[p->csrc[i].ref].field));
                s = pl_row_str(r, t);
                have = 3;
            }
            break;
        }
        case CS_CORRECT:
            if (p->env.has_correct) { v = p->env.correct; have = 5; }
            break;
        case CS_OUTCOME:
            if (p->env.outcome) { s = p->env.outcome; have = 3; }
            break;
        case CS_COLUMN: {
            int k;
            const yexp_value* val = NULL;
            for (k = 0; k < p->tmpl->def->n_columns; k++)
                if (strcmp(p->tmpl->def->columns[k].key, name) == 0) val = p->tmpl->def->columns[k].value;
            if (!val) break;
            {
                pl_val x;
                bool deferred = false;
                if (p->tmpl->v2) {
                    /* the forms of 3.15; a time waits for the flush */
                    if (pl_v2_column(p, r, i, val, &x, &deferred) < 0) return -1;
                    if (deferred || x.kind == YEXP_V_NONE) break;
                } else if (pl_eval(p, &p->env, val, &x) < 0) return -1;
                if (pl_cell_text(p, r, name, &x, &s) < 0) return -1;
            }
            have = 3;
            break;
        }
        case CS_V2_FLAG: {
            bool b;
            if (pl_v2_flag(p, name, &b) == 1) { v = b; have = 5; }
            break;
        }
        case CS_V2_RSP_ROLE:
            if (r->has_res && (s = pl_v2_rsp_role(p, &r->res)) != NULL) have = 3;
            break;
        case CS_V2_LATE_FRAMES:
            if (pl_v2_late_frames(p, &v) == 1) have = 1;
            break;
        case CS_V2_EXIT_LAG:
            if (pl_v2_exit_lag_max(p, &v) == 1) have = 4;
            break;
        default: break;
        }
        if (have) {
            if (r->n_cells >= YTR_DATA_MAX_COLS) { pl_fail(p, "too many cells"); return -1; }
            r->cells[r->n_cells].col = i;
            r->cells[r->n_cells].type = have;
            r->cells[r->n_cells].i = v;
            r->cells[r->n_cells].d = d;
            r->cells[r->n_cells].s = s;
            r->n_cells++;
        }
    }
    return 0;
}

static int pl_stat_index(const pl_row* r, int stim_i) {
    int i;
    for (i = 0; i < r->n_stats; i++)
        if (r->stats[i].stim == stim_i) return i;
    return -1;
}

/* The row's flip-record-dependent columns, then the row. */
static int pl_rdk_flush(pl_player* p, pl_stim* s);

/* A row to trials.csv: the writer's side (pl_wq_run()). */
static int pl_row_flush(pl_player* p, pl_row* r) {
    ytr_data* w = yds_trials_writer(&p->ds);
    int i;
    for (i = 0; i < r->n_cells; i++) {
        int rc = 0;
        switch (r->cells[i].type) {
        case 1: rc = p->cols[r->cells[i].col].type == YTR_COL_BOOL
                         ? ytr_data_set_bool(w, r->cells[i].col, r->cells[i].i != 0)
                         : ytr_data_set_int(w, r->cells[i].col, (int)r->cells[i].i); break;
        case 2: rc = ytr_data_set_double(w, r->cells[i].col, r->cells[i].d); break;
        case 3: rc = ytr_data_set_string(w, r->cells[i].col, r->cells[i].s); break;
        case 4: rc = ytr_data_set_time_ns(w, r->cells[i].col, r->cells[i].i); break;
        case 5: rc = ytr_data_set_bool(w, r->cells[i].col, r->cells[i].i != 0); break;
        default: break;
        }
        if (rc < 0) { snprintf(p->werror, sizeof p->werror, "the row of trial %d: %s", r->trial_index, ytr_data_error(w)); return -1; }
    }
    for (i = 0; i < p->n_cols; i++) {
        int src = p->csrc[i].source;
        int ref = p->csrc[i].ref;
        int si;
        const pl_stim_stats* st;
        switch (src) {
        /* the outputs' counts now: their device records came after the
         * row was filled (pl_devices_drain()) */
        case CS_ROLE_N: ytr_data_set_int(w, i, r->out[ref].n); break;
        case CS_ROLE_FAILED: ytr_data_set_int(w, i, r->out[ref].failed + (r->out[ref].owed > 0 ? r->out[ref].owed : 0)); break;
        case CS_ROLE_LAG: ytr_data_set_time_ns(w, i, r->out[ref].lag_max); break;
        case CS_TIER_WORST: ytr_data_set_int(w, i, r->tier_worst); break;
        case CS_FRAMES_DROPPED: ytr_data_set_int(w, i, r->frames_dropped); break;
        case CS_FLIP_FLAGS: ytr_data_set_int(w, i, r->flip_flags); break;
        case CS_STIM_ONSET: case CS_STIM_OFFSET: case CS_STIM_FRAMES: case CS_STIM_RESIDUAL:
        case CS_STIM_TIER: case CS_STIM_DROPPED: case CS_STIM_FLAGS:
            si = pl_stat_index(r, ref);
            if (si < 0) break;
            st = &r->stats[si];
            if (src == CS_STIM_ONSET && st->onset_ns != YTR_MISSING_NS) ytr_data_set_time_ns(w, i, st->onset_ns);
            if (src == CS_STIM_OFFSET && st->offset_ns != YTR_MISSING_NS) ytr_data_set_time_ns(w, i, st->offset_ns);
            if (src == CS_STIM_RESIDUAL && st->residual_ns != YTR_MISSING_NS) ytr_data_set_time_ns(w, i, st->residual_ns);
            if (src == CS_STIM_FRAMES && st->onset_frame >= 0) ytr_data_set_int(w, i, st->frames);
            if (src == CS_STIM_TIER && st->onset_frame >= 0) ytr_data_set_int(w, i, st->tier);
            if (src == CS_STIM_DROPPED && st->onset_frame >= 0) ytr_data_set_int(w, i, st->dropped);
            if (src == CS_STIM_FLAGS && st->onset_frame >= 0) ytr_data_set_int(w, i, st->flags);
            break;
        default:
            break;
        }
    }
    if (pl_v2_row_flush(p, r, w) < 0) return -1;
    if (r->has_res) {
        if (yrsp_data_set(w, &r->res) < 0) { snprintf(p->werror, sizeof p->werror, "the row of trial %d: %s", r->trial_index, ytr_data_error(w)); return -1; }
    }
    if (yds_write_trial(&p->ds, NULL) < 0) { snprintf(p->werror, sizeof p->werror, "the trial row: %s", yds_error(&p->ds)); return -1; }
    return 0;
}

/* A finished row leaves the pending ring for the writer. The slot is free
 * again when the writer clears queued. record_data false: nothing is set,
 * or the values would stay on the writer and land in the next row that
 * does not set those columns. */
static int pl_row_hand(pl_player* p, pl_row* r) {
    pl_wjob j;
    if (!r->used) return 0;
    r->used = false;
    if (!r->write_row) return 0;
    pl_st(&r->queued, 1);
    memset(&j, 0, sizeof j);
    j.type = PL_WJ_ROW;
    j.id = (int)(r - p->rows);
    return pl_wq_push(p, &j);
}

void pl_row_write_oldest(pl_player* p) {
    pl_row* r = &p->rows[p->row_tail];
    if (!r->used) return;
    (void)pl_row_hand(p, r);
    p->row_tail = (p->row_tail + 1) % PL_PENDING_ROWS;
}

/* D10 is silent on a stimulus shown twice. Here: the first onset and the
 * last offset, and frames, tier, drops and flags over every frame it was
 * shown (frame_vis, written when the frame was drawn). */
static void pl_stats_update(const pl_player* p, pl_stim_stats* stats, int n, const yscr_record* rec, int64_t end_frame) {
    int k;
    const uint8_t* vis = p->frame_vis + (size_t)(rec->index % PL_FRAME_RING) * (size_t)p->pool_stats;
    for (k = 0; k < n; k++) {
        pl_stim_stats* st = &stats[k];
        if (rec->index == st->onset_frame) {
            st->onset_ns = rec->onset ? rec->onset : rec->planned;
            st->residual_ns = rec->onset ? rec->residual : YTR_MISSING_NS;
        }
        if (rec->index == st->offset_frame) st->offset_ns = rec->onset ? rec->onset : rec->planned;
        if (!vis[k]) continue;
        /* still shown on the trial's last frame: its offset is the trial's end */
        if (rec->index == end_frame) st->offset_ns = rec->onset ? rec->onset : rec->planned;
        st->frames++;
        if (st->tier < rec->tier) st->tier = rec->tier;
        st->dropped += (int)rec->dropped;
        st->flags |= rec->flags;
    }
}

/* Whether a row still waits for a code's device record, per channel: one
 * channel's extra record (a write the player did not count) must not hide
 * another's missing one. */
static bool pl_row_owed(const pl_player* p, const pl_row* r) {
    int k;
    for (k = 0; k < p->n_triggers; k++)
        if (r->out[k].owed > 0) return true;
    return false;
}

/* A frame's flip record: its trial's counts, its stimuli's onsets. */
static int pl_on_record(pl_player* p, const yscr_record* rec) {
    int trial = p->frame_trial[rec->index % PL_FRAME_RING];
    yds_frame fr;
    int i;
    yds_frame_from_screen(&fr, rec, trial);
    if (p->args.sim) {
        /* the phase durations are real CPU costs (ysp/rt.h, COSTS), not the
         * virtual clock's, so two --sim runs would differ only in them */
        fr.evaluate_ns = fr.script_ns = fr.draw_ns = fr.upload_ns = fr.swap_ns = fr.gpu_ns = fr.extension_ns = YTR_MISSING_NS;
    }
    {
        pl_wjob j;
        j.type = PL_WJ_FRAME;
        j.id = 0;
        j.u.frame = fr;
        if (pl_wq_push(p, &j) < 0) return -1;
    }
    if (p->in_trial && trial == p->global_trial - 1) {
        /* the running trial: its row does not exist yet */
        pl_stats_update(p, p->stats_now, p->tmpl->n_record, rec, -1);
        if (p->tmpl->v2) pl_v2_record_times(p, NULL, rec);
        if (p->now_tier < rec->tier) p->now_tier = rec->tier;
        p->now_dropped += (int)rec->dropped;
        p->now_flags |= rec->flags;
    } else {
        for (i = 0; i < PL_PENDING_ROWS; i++) {
            pl_row* r = &p->rows[(p->row_tail + i) % PL_PENDING_ROWS];
            if (!r->used || r->trial_index != trial) continue;
            pl_stats_update(p, r->stats, r->n_stats, rec, r->last_frame);
            if (r->v2) pl_v2_record_times(p, r, rec);
            if (r->tier_worst < rec->tier) r->tier_worst = rec->tier;
            r->frames_dropped += (int)rec->dropped;
            r->flip_flags |= rec->flags;
            if (r->ended && rec->index >= r->last_frame) r->last_in = true;
            break;
        }
    }
    /* a row is written when its last frame's record is in and every code
     * it asked for has its device record, or PL_OUT_WAIT_NS later (in
     * frames), with the missing ones counted failed */
    for (i = 0; i < PL_PENDING_ROWS; i++) {
        pl_row* r = &p->rows[i];
        /* a version 2 row also waits for its signal columns (the flush) */
        if (!r->used || r->final || !r->last_in || pl_v2_row_waits(r)) continue;
        if (!pl_row_owed(p, r) || rec->index >= r->last_frame + p->out_wait_frames) r->final = true;
    }
    while (p->rows[p->row_tail].used && p->rows[p->row_tail].final) {
        if (pl_row_hand(p, &p->rows[p->row_tail]) < 0) return -1;
        p->row_tail = (p->row_tail + 1) % PL_PENDING_ROWS;
    }
    if (pl_v2_on_record(p, rec) < 0) return -1;
    (void)pl_events_flush;
    return pl_events_flush(p, false);
}

/* One flip record, and the scripted press planned from its onset. */
static int pl_record_in(pl_player* p, const yscr_record* rec) {
    if (pl_on_record(p, rec) < 0) return -1;
    if (((p->from_landed && rec->index == p->from_frame) || rec->index == pl_v2_lost_frame(p)) && !p->press_planned && p->tmpl && p->tmpl->collector && !p->silent)
        pl_participant_arm(p, rec->onset ? rec->onset : rec->planned);
    return 0;
}

static const yrsp_result* pl_finish(pl_player* p, yrsp_result* r) {
    yrsp_finish(p->tmpl->collector, r);
    r->n_early += pl_v2_lost_early(p);
    return r;
}

static void pl_env_response(pl_player* p, const yrsp_result* r) {
    pl_env* e = &p->env;
    pl_tmpl* t = p->tmpl;
    const yexp_response* d = t->def->response;
    e->phase = PL_PH_AFTER;
    e->responded = (r->flags & YRSP_R_RESPONDED) != 0;   /* 2.3; an any-key response has no choice index */
    e->response = !e->responded ? NULL : r->response >= 0 ? t->choice_keys[r->response] : yrsp_key_name(r->control);
    if (e->responded && !e->response) e->response = "";
    e->rt_ns = r->rt_ns;
    e->has_correct = d->key_answer != NULL;
    e->correct = e->has_correct && e->responded && strcmp(e->response, p->key_answer) == 0;
    if (!e->responded) e->outcome = "timeout";
    else if (e->has_correct) e->outcome = e->correct ? "correct" : "wrong";
    else e->outcome = "responded";   /* no key_answer: the format has no name
                                      * for it; see docs/player.md */
}

static void pl_loop_count(pl_player* p, bool counted, bool correct) {
    int i;
    if (!counted) return;
    p->leaf_n_counted++;
    if (correct) p->leaf_n_correct++;
    for (i = 1; i < p->sp; i++) {
        p->stack[i].n_counted++;
        if (correct) p->stack[i].n_correct++;
    }
}

/* The method hears the value in its own domain. A value of 0 or less in a
 * log domain has no logarithm; the C program floors the level at 1e-4 before
 * the log, so a trial at the lowest contrast is told as "very low", not
 * lost. The definition has no key for the floor (a finding). */
static double pl_method_input(const pl_method* m, double value) {
    if (m->log_domain && value < 1e-4) value = 1e-4;
    return m->def->log10 ? log10(value) : value;
}

/* --- device records (a real run) ----------------------------------------- */

/* The template's response rule: its response role's, when the template
 * asks for a response trigger. A template on the same role with no
 * trigger runs with the rule disarmed: it sends no code (2.6). */
static ydev_rule* pl_rule_of(pl_player* p, const pl_tmpl* t) {
    if (!t || !t->collector || !t->def->response->trigger_role) return NULL;
    return p->roles[t->role].rule;
}

static pl_role* pl_trigger_role(pl_player* p, int ch) {
    int k;
    for (k = 0; k < p->def->n_roles; k++)
        if (p->roles[k].trigger == ch) return &p->roles[k];
    return NULL;
}

static void pl_out_expire(pl_player* p, int ch, int trial);

/* Queue q of channel ch: 0 the flips' codes, 1 the frame loop's. */
void pl_out_push(pl_player* p, int ch, int q, int trial, int64_t deadline, uint32_t code) {
    int k = ch * 2 + q;
    pl_out_fire* f;
    if (!p->out_fires) return;
    /* a device that never writes back (unplugged) must not hold the queue:
     * the oldest goes, unmatched, before its slot takes the new fire */
    if (p->out_tail[k] - p->out_head[k] >= PL_OUT_PENDING) pl_out_expire(p, ch, p->out_fires[k * PL_OUT_PENDING + p->out_head[k]++ % PL_OUT_PENDING].trial);
    f = &p->out_fires[k * PL_OUT_PENDING + p->out_tail[k] % PL_OUT_PENDING];
    f->trial = trial;
    f->deadline = deadline;
    f->code = code;
    p->out_tail[k]++;
    p->out_now[ch].owed++;
}

/* The fire a record answers. Records of one queue come in fire order, but
 * a code can get none: a trigger whose flip was not shown (CANCELED), a
 * full ring, a test's lost code. A flip's record answers the last queued
 * fire of its code whose deadline is not after the record's (a trigger
 * MOVED to a later vblank has a later one); a frame loop's write answers
 * the first of its code. The fires before it got no record: expired. */
static bool pl_out_pop(pl_player* p, int ch, int q, uint32_t code, int64_t deadline, pl_out_fire* out) {
    int k = ch * 2 + q, i, hit = -1;
    if (!p->out_fires) return false;
    for (i = p->out_head[k]; i != p->out_tail[k]; i++) {
        const pl_out_fire* f = &p->out_fires[k * PL_OUT_PENDING + i % PL_OUT_PENDING];
        if (q == 0 && f->deadline > deadline) break;
        if (f->code == code) {
            hit = i;
            if (q == 1) break;
        }
    }
    if (hit < 0) return false;   /* a write the player did not ask for */
    while (p->out_head[k] != hit) pl_out_expire(p, ch, p->out_fires[k * PL_OUT_PENDING + p->out_head[k]++ % PL_OUT_PENDING].trial);
    *out = p->out_fires[k * PL_OUT_PENDING + p->out_head[k]++ % PL_OUT_PENDING];
    return true;
}

/* The fire an eye tracker's mark answers: its record has the mark's time
 * and no code. The first fire of queue q at that time; with exact false,
 * else the last before it (a trigger MOVED to a later vblank). */
static bool pl_out_pop_at(pl_player* p, int ch, int q, int64_t deadline, bool exact, pl_out_fire* out) {
    int k = ch * 2 + q, i, hit = -1;
    if (!p->out_fires) return false;
    for (i = p->out_head[k]; i != p->out_tail[k]; i++) {
        const pl_out_fire* f = &p->out_fires[k * PL_OUT_PENDING + i % PL_OUT_PENDING];
        if (f->deadline == deadline) { hit = i; break; }
        if (f->deadline > deadline) break;
        if (!exact) hit = i;
    }
    if (hit < 0) return false;
    while (p->out_head[k] != hit) pl_out_expire(p, ch, p->out_fires[k * PL_OUT_PENDING + p->out_head[k]++ % PL_OUT_PENDING].trial);
    *out = p->out_fires[k * PL_OUT_PENDING + p->out_head[k]++ % PL_OUT_PENDING];
    return true;
}

/* The role whose instance has index device (ydev_roles), or NULL. */
static pl_role* pl_role_of_device(pl_player* p, uint32_t device) {
    int k;
    for (k = 0; device && k < p->def->n_roles; k++)
        if (p->roles[k].device == device) return &p->roles[k];
    return NULL;
}

/* The output counts of a trial: the running trial's, or a row that waits
 * for its records; NULL once the row is written. */
static pl_out_stats* pl_out_of(pl_player* p, int trial) {
    int i;
    if (trial < 0) return NULL;
    if (p->in_trial && trial == p->global_trial - 1) return p->out_now;
    for (i = 0; i < PL_PENDING_ROWS; i++)
        if (p->rows[i].used && p->rows[i].trial_index == trial) return p->rows[i].out;
    return NULL;
}

/* A fire that will get no record: its trial counts it failed, since the
 * data cannot show that it went out. */
static void pl_out_expire(pl_player* p, int ch, int trial) {
    pl_out_stats* o = pl_out_of(p, trial);
    if (!o) return;
    o[ch].owed--;
    o[ch].failed++;
}

/* The trial of a box's or a VPixx device's write: a rule's by the arm its
 * press falls in, any other's by its queued fire. -1: a write the player
 * did not ask for (the 0 a box gets after it opens). */
static int pl_out_match(pl_player* p, int ch, uint32_t fl, uint32_t code, pl_out_fire* fire) {
    int k;
    if (fl & YDEV_OUT_RULE) {
        /* the arm whose window the press falls in: the last one that
         * opened before it (two input roles may share the output) */
        for (k = 0; k < p->n_rule_arms[ch] && k < PL_RULE_ARMS; k++) {
            const pl_rule_arm* a = &p->rule_arms[ch][(p->n_rule_arms[ch] - 1 - k) % PL_RULE_ARMS];
            if (a->from <= fire->deadline) { fire->trial = a->trial; break; }
        }
        return 0;
    } else {
        pl_out_fire q;
        if (!pl_out_pop(p, ch, (fl & YDEV_OUT_FLIP) ? 0 : 1, code, fire->deadline, &q)) return -1;
        fire->trial = q.trial;
        if (!(fl & YDEV_OUT_FLIP)) fire->deadline = q.deadline;   /* the frame loop's: the press */
    }
    return 0;
}

/* Each output write since the last frame (YDEV_REC_OUT) goes to events.csv
 * with the device's own times, the write's start as t_s (a VPixx device's:
 * its marker's, PL_OUT_MARKED), and its lag (t_s minus deadline) and
 * failure to its trial's row. The trailing edge of a pulse is in the
 * device's log, not here: one row per code, as --sim. */
static int pl_device_rec(pl_player* p, const yrt_event* r) {
    const pl_role* ro;
    uint32_t fl, code;
    int ch = -1;
    int64_t t0, t1, mark_t;
    pl_out_fire fire;
    pl_out_stats* o;
    yds_event ev;
    yin_event in;
    if (pl_xdev_input_of(r, &in)) {
        /* an eye tracker's or a VPixx device's event (2.10: device events),
         * in the trial whose first onset it is at or after */
        if (!(ro = pl_role_of_device(p, r->aux))) return 0;
        yds_event_from_input(&ev, &in, ro->def->name, p->in_trial && in.t >= p->trial_start_onset ? p->global_trial - 1 : YTR_MISSING_INT);
        return pl_event_queue(p, &ev);
    }
    /* an eye tracker's log: its commands, state, file and clocks;
     * a box's texts: its port, key, pin and refusals */
    {
        int rc = pl_xdev_log(p, r);
        if (rc == 0) rc = pl_dev_log(p, r);
        if (rc != 0) return rc < 0 ? -1 : 0;
    }
    if (pl_xdev_mark_of(r, &t0, &t1, &mark_t, &fl)) {
        /* an eye tracker's mark: its record has no code, so it is matched
         * by its time, a press's (the frame loop's, exact) or a flip's */
        if (!(ro = pl_role_of_device(p, r->aux)) || (ch = ro->trigger) < 0) return 0;
        if (pl_out_pop_at(p, ch, 1, mark_t, true, &fire)) {
        } else if (pl_out_pop_at(p, ch, 0, mark_t, false, &fire)) {
            fl |= YDEV_OUT_FLIP;
        } else {
            return 0;
        }
        code = fire.code;
    } else {
        if (r->source != YRT_SRC_DEVICE || r->kind != YDEV_REC_OUT) return 0;
        fl = r->u.u16[18];
        if (fl & (YDEV_OUT_TRAILING | YDEV_OUT_REPORTED | YDEV_OUT_FLUSHED)) return 0;
        /* a box's write, or a VPixx device's: ysp/dpx.h's OUT record has
         * ysp/device.h's layout and its low flags */
        if (!(ro = pl_role_of_device(p, r->aux)) || (ch = ro->trigger) < 0) return 0;
        t0 = r->u.i64[0];
        t1 = r->u.i64[1];
        code = r->u.u32[8];
        fire.trial = -1;
        fire.deadline = r->u.i64[3];   /* FLIP: the vblank; RULE: the press */
        if (pl_out_match(p, ch, fl, code, &fire) < 0) return 0;
    }
    o = pl_out_of(p, fire.trial);
    if (o) {
        int64_t lag = t0 - fire.deadline;
        o += ch;
        o->owed--;   /* a rule's fires are owed from the trial's end (pl_end_trial()) */
        if (fl & YDEV_OUT_FAILED) o->failed++;
        if (lag > o->lag_max) o->lag_max = lag;
    } else if (fire.trial >= 0) {
        /* the trial's row was written without it (the 30-frame bound): the
         * row counted it failed, and this row says so */
        fl |= PL_OUT_AFTER_ROW;
    }
    yds_event_init(&ev);
    ev.t_ns = t0;
    ev.end_ns = t1;
    ev.deadline_ns = fire.deadline;
    ev.trial_index = fire.trial;
    ev.kind = "out";
    ev.role = p->trigger_roles[ch]->name;
    ev.code = (int64_t)code;
    ev.flags = (int)fl;
    if (fl & PL_OUT_MARKED) ev.ticks = r->u.i64[2];
    return pl_event_queue(p, &ev);
}

/* How long a VPixx output's record waits for its marker before it goes with
 * the write's times: the marker comes with the next poll (1 ms) after the
 * write, and a vsync write returns before its sync (up to a frame). */
#define PL_MARK_WAIT_NS 100000000LL

int pl_devices_drain(pl_player* p) {
    int n, i;
    yrt_event ready;
    if (!p->ring_open) return 0;
    while ((n = yrt_ring_drain(&p->ring, p->dev_recs, PL_DEV_DRAIN)) > 0) {
        for (i = 0; i < n; i++) {
            const yrt_event* r = &p->dev_recs[i];
            int h;
            /* the ring refused records since the last drain: counted for
             * session.json; a producer never waits for room */
            if (r->source == YRT_SRC_RT && r->kind == YRT_KIND_LOSS) {
                p->ring_lost += r->u.u64[0];
                continue;
            }
            h = pl_xdev_out_hold(p, r, &ready);
            if (h == 0) continue;
            if (pl_device_rec(p, h > 0 ? &ready : r) < 0) return -1;
        }
    }
    while (pl_xdev_out_stale(p, p->xdev_ending ? INT64_MAX : yrt_now_ns() - PL_MARK_WAIT_NS, &ready))
        if (pl_device_rec(p, &ready) < 0) return -1;
    return 0;
}

/* A response's code on its output role (2.6). --sim has no reader thread
 * for a device rule, so the code goes out when the frame loop sees the
 * response, as a keyboard role's would: ysp/response.h's rule window and
 * its mismatch flag are not exercised here (docs/player.md). */
static int pl_response_trigger(pl_player* p, const yrsp_result* r) {
    const yexp_response* d = p->tmpl->def->response;
    int ch;
    int64_t code = 0;
    yds_event ev;
    if (!d->trigger_role || !p->env.responded) return 0;
    ch = pl_trigger_channel(p, d->trigger_role);
    if (ch < 0) { pl_fail(p, "response.trigger: '%s' is not an output role", d->trigger_role); return -1; }
    if (pl_eval_int(p, &p->env, d->trigger_code, &code) < 0) return -1;
    if (code < 0 || code > 255) { pl_fail(p, "the response's trigger code %lld is not in 0..255", (long long)code); return -1; }
    if (!p->args.sim) {
        /* a device role's rule wrote it on the reader thread: its record
         * comes through pl_devices_drain(). A keyboard role has no reader:
         * the frame loop writes it now, up to a frame after the press. */
        const pl_role* o = pl_trigger_role(p, ch);
        if (pl_rule_of(p, p->tmpl)) return 0;
        if (o && o->dev) {
            p->out_now[ch].n++;
            pl_out_push(p, ch, 1, p->global_trial - 1, r->t_response, (uint32_t)code);
            (void)ydev_out_mark(o->dev, (uint32_t)code, NULL);   /* as the role's pulse_s says; a failure is in its record */
            return 0;
        }
        if (o && o->x) {
            /* a DOUT pulse, or a mark at the press (devices.c); a refused
             * write has no record, and its row counts it failed */
            p->out_now[ch].n++;
            pl_out_push(p, ch, 1, p->global_trial - 1, r->t_response, (uint32_t)code);
            (void)pl_xdev_out_now(p, (pl_role*)o, (uint32_t)code, r->t_response);
            return 0;
        }
    }
    p->out_now[ch].n++;
    yds_event_init(&ev);
    ev.t_ns = r->t_response;
    ev.trial_index = p->global_trial - 1;
    ev.kind = "out";
    ev.role = p->trigger_roles[ch]->name;
    ev.code = code;
    ev.deadline_ns = r->t_response;
    ev.flags = 1;   /* from the response, not a flip's planned vblank */
    return pl_event_queue(p, &ev);
}

/* The MARK fired: the trial is over. */
static int pl_end_trial_(pl_player* p, const yscr_frame* f);
static int pl_from_sound(pl_player* p);
/* the zone outside the body: the body returns at every failure */
int pl_end_trial(pl_player* p, const yscr_frame* f) {
    int rc;
    YRT_ZONE(z, "pl.trial_end");
    rc = pl_end_trial_(p, f);
    YRT_ZONE_END(z);
    return rc;
}

static int pl_end_trial_(pl_player* p, const yscr_frame* f) {
    pl_tmpl* t = p->tmpl;
    const yexp_template* d = t->def;
    yrsp_result res;
    pl_row* row = pl_row_new(p);
    int cancel_rc = pl_play_cancel(p, true);
    int outcome_val = YTR_INVALID;
    bool requeue = false;
    bool have_res = false;
    /* every read is under have_res, but MSVC's C4701 (an error under /WX)
     * does not follow that */
    memset(&res, 0, sizeof res);
    if (cancel_rc < 0) return -1;
    if (t->collector) {
        /* the rule's codes, so the result flags a code its final response
         * does not match (SENT_MISMATCH in rsp_flags) */
        ydev_rule* rule = pl_rule_of(p, t);
        if (rule) {
            /* the rule's fires: owed to this row until their records come */
            int ch = p->roles[t->role].rule_out, nf;
            /* disarmed first: a press on the reader thread between the
             * count and the disarm would be a fire the row does not count */
            ydev_rule_disarm(rule);
            nf = ydev_rule_fires(rule, NULL, 0);
            (void)yrsp_rule_sent(rule, t->collector);
            p->out_now[ch].n += nf;
            p->out_now[ch].owed += nf;
        }
        pl_finish(p, &res);
        /* the row's response is the final result's: data must not claim a
         * response the final onset makes early. `after` was built from the
         * live one; when the two name another response (a box's press read
         * late with an earlier stamp, or the wait's safety net), the row
         * says so in rsp_flags (PL_RSP_AFTER_LIVE) */
        if (p->have_live && (res.entry != p->live_res.entry || ((res.flags ^ p->live_res.flags) & YRSP_R_RESPONDED))) res.flags |= PL_RSP_AFTER_LIVE;
        p->have_live = false;
        pl_env_response(p, &res);
        if (t->v2 && pl_v2_response(p, &res, f) < 0) return -1;   /* the response's time for the columns */
        have_res = true;
    } else {
        /* no response: outcome is empty; no value to tally */
        p->env.phase = PL_PH_AFTER;
    }
    /* the method hears a track trial with a response (2.4) */
    if (p->track && d->method_value && have_res && p->env.responded) {
        double value;
        if (pl_eval_num(p, &p->env, d->method_value, &value) < 0) return -1;
        if (p->track->update(p->track, pl_method_input(p->track, value), p->env.correct) < 0) {
            pl_fail(p, "method '%s': the update failed", p->track->def->name);
            return -1;
        }
    }
    if (p->track) {
        double x = p->track->estimate(p->track);
        p->env.estimate = pl_to_stim_units(p->track, x);
    }
    /* ytr_update(): the template's outcome (2.5); version 2's (D36) */
    if (t->v2) {
        int rc;
        YRT_ZONE(zo, "pl.v2_trial_end");
        rc = pl_v2_trial_end(p, f, have_res ? res.response : -1, &outcome_val, &requeue);
        YRT_ZONE_END(zo);
        if (rc < 0) return -1;
    } else if (d->response) {
        if (d->outcome && d->outcome->kind == YEXP_V_STRING && strcmp(d->outcome->str, "correct") == 0) {
            if (p->env.responded) {
                if (p->env.has_correct) outcome_val = p->env.correct ? 1 : 0;
                else outcome_val = res.response >= 0 ? res.response : 0;   /* a category, the choice; 0 for any key */
            } else if (p->leaf->node->requeue_no_response && !p->ti.practice && !p->ti.warmup && p->ti.track < 0) {
                requeue = true;
            }
        } else if (d->outcome && p->env.responded) {
            int64_t x;
            if (pl_eval_int(p, &p->env, d->outcome, &x) < 0) return -1;
            outcome_val = x < 0 ? YTR_INVALID : (int)x;
        } else if (!p->env.responded && p->leaf->node->requeue_no_response && !p->ti.practice && !p->ti.warmup && p->ti.track < 0) {
            requeue = true;
        }
    }
    p->env.phase = PL_PH_ROW;
    {
        const yexp_node* n = p->leaf->node;
        row->trial_index = p->global_trial - 1;
        row->last_frame = f->index;
        row->first_frame = p->trial_first_frame;
        row->elapsed_ns = f->onset - p->t0_session;
        row->has_res = have_res;
        if (have_res) {
            row->res = res;
            /* an any-key response has no choice name: the key's is the data */
            if (!row->res.response_name && p->env.responded) row->res.response_name = p->env.response;
        }
        row->write_row = true;
        {
            const yexp_node* q;
            for (q = n; q; q = q->parent) if (!q->record_data) row->write_row = false;   /* inherited (2.4) */
        }
        row->ended = true;
        row->n_stats = t->n_record;
        row->tier_worst = p->now_tier;
        row->frames_dropped = p->now_dropped;
        row->flip_flags = p->now_flags;
        row->stats = p->stat_pool[row - p->rows];
        memset(row->stats, 0, sizeof(pl_stim_stats) * (size_t)p->pool_stats);
        row->out = p->out_pool[row - p->rows];
        memcpy(row->out, p->out_now, sizeof(pl_out_stats) * (size_t)p->n_triggers);
        {
            int k;
            for (k = 0; k < t->n_record; k++) {
                row->stats[k] = p->stats_now[k];
                row->stats[k].stim = t->record_stims[k];
            }
        }
        {
            int rc;
            YRT_ZONE(zr, "pl.row_fill");
            rc = pl_row_fill(p, row);
            YRT_ZONE_END(zr);
            if (rc < 0) return -1;
        }
    }
    if (have_res && p->env.responded) {
        yds_event ev;
        yds_event_init(&ev);
        ev.t_ns = res.t_response;
        ev.trial_index = p->global_trial - 1;
        ev.kind = "response";
        ev.role = d->response->role ? d->response->role : pl_v2_rsp_role(p, &res);
        ev.control = res.control;
        ev.code = res.code;
        ev.tier = res.stamp_tier;
        ev.text = p->env.response;
        if (pl_event_queue(p, &ev) < 0) return -1;
    }
    /* version 2: the traces' rows of the trial, the state rows (3.15) */
    if (t->v2) {
        int rc;
        YRT_ZONE(zv, "pl.v2_trial_rows");
        rc = pl_v2_trial_rows(p);
        YRT_ZONE_END(zv);
        if (rc < 0) return -1;
    }
    /* the steps of each moving rdk, to its stream (2.7) */
    {
        int i;
        for (i = 0; i < p->n_stims; i++) {
            pl_stim* s = &p->stims[i];
            if (s->def->kind != YEXP_RDK || !s->rdk_moving) continue;
            if (pl_rdk_flush(p, s) < 0) return -1;
        }
    }
    if (requeue) {
        int r = ytr_requeue(&p->trials);
        if (r == YTR_ERR_FULL) {
            /* the leaf's history holds every requeued copy: a trial that
             * never gets a response fills it; the stop is named, not silent */
            pl_fail(p, "node '%s': session trial %d (the leaf's trial %d) got no response, and 'requeue: no_response' had requeued %d trials of this leaf "
                       "until ysp/trials.h's history of %d trials was full; the session stops here", p->leaf->node->path, p->global_trial - 1, p->ti.index,
                    p->leaf_requeues, YTR_MAX_TRIALS);
            return -1;
        }
        if (r < 0) { pl_fail(p, "node '%s': %s", p->leaf->node->path, ytr_error(&p->trials)); return -1; }
        p->leaf_requeues++;
    } else {
        int r;
        YRT_ZONE(zu, "pl.trial_update");
        p->last_outcome_val = outcome_val;
        r = ytr_update(&p->trials, outcome_val, NULL);
        YRT_ZONE_END(zu);
        if (r < 0) { pl_fail(p, "node '%s': %s", p->leaf->node->path, ytr_error(&p->trials)); return -1; }
    }
    pl_loop_count(p, have_res, have_res && p->env.responded && p->env.correct);
    p->in_trial = false;
    p->trials_done++;
    return 0;
}

/* --- the frame --------------------------------------------------------- */

/* Sounds are scheduled ahead on the audio clock (rig_spec 4.5.1): each
 * frame peeks the next two frames' events for a sound's onset, and on a
 * display fast enough that two frames are less than PL_SOUND_LEAD_NS
 * past the next frame, that far: a sound first seen one frame before its
 * onset would start late. */
static int64_t pl_sound_ahead(int64_t period) {
    return 2 * period > PL_SOUND_LEAD_NS + period ? 2 * period : PL_SOUND_LEAD_NS + period;
}
/* The row of play k, from the device's record, once its onset is known; at
 * the session's end (all) with what is known. A canceled play that never
 * started has none. 1 when the play is done, 0 when it waits. */
static int pl_play_row(pl_player* p, const pl_play* k, bool all) {
    yau_onset r;
    yds_event ev;
    int rc;
    memset(&r, 0, sizeof r);
    rc = yau_result(&p->audio, k->id, &r);
    if (rc == YAU_PENDING && !all) return 0;
    if (k->event >= 0 && rc != YAU_OK) return 1;   /* a session that failed: queued, not heard */
    if (k->canceled) {
        if (rc != YAU_OK || (r.flags & YAU_ONSET_CANCELED)) return 1;
        if (!r.end_frame && !all) return 0;   /* it started: STOPPED comes with its end */
    }
    yds_event_init(&ev);
    ev.trial_index = k->trial;
    ev.kind = "sound";
    ev.stimulus = k->s->def->name;
    ev.planned_ns = k->due;
    ev.flags = rc == YAU_OK || rc == YAU_PENDING ? (int)r.flags : (int)YAU_ONSET_LOST;
    if (rc == YAU_OK && r.onset) {
        ev.t_ns = r.onset;
        ev.residual_ns = r.onset - k->due;
        ev.tier = r.tier;
    }
    return pl_event_queue(p, &ev) < 0 ? -1 : 1;
}

/* The rows of the plays whose record is in, in the order they were made. */
static int pl_play_rows(pl_player* p, bool all) {
    int i, m = 0;
    for (i = 0; i < p->n_plays; i++) {
        /* a play whose step has not landed can still be canceled */
        int rc = p->plays[i].event >= 0 && !all ? 0 : pl_play_row(p, &p->plays[i], all);
        if (rc < 0) return -1;
        if (!rc) p->plays[m++] = p->plays[i];
    }
    p->n_plays = m;
    return 0;
}

/* pl_close() after a session that failed: the rows of what played. */
void pl_sounds_end(pl_player* p) {
    if (p->n_plays && pl_play_rows(p, true) == 0) (void)pl_events_flush(p, true);
}

static int pl_play_start(pl_player* p, pl_stim* s, int event, int64_t due) {
    pl_play* k;
    yau_id id;
    if (p->n_plays == PL_SOUND_PLAYS) { pl_fail(p, "'%s': %d sounds wait for the device's record", s->def->name, PL_SOUND_PLAYS); return -1; }
    id = yau_play_at(&p->audio, s->sound, due);
    if (id < 0) { pl_fail(p, "'%s': %s", s->def->name, yau_error(&p->audio)); return -1; }
    k = &p->plays[p->n_plays++];
    k->id = id;
    k->s = s;
    k->trial = p->global_trial - 1;
    k->event = event;
    k->due = due;
    k->canceled = false;
    return 0;
}

/* Whether s already plays at due: seen on an earlier frame, or the second of
 * two onsets at one time, which are one sound, not one twice as loud. */
static bool pl_play_same(const pl_player* p, const pl_stim* s, int64_t due) {
    int i;
    for (i = 0; i < p->n_plays; i++)
        if (p->plays[i].s == s && p->plays[i].due == due && !p->plays[i].canceled) return true;
    return false;
}

/* A play made ahead whose step will not land (an exit took it, or the trial
 * ended) must not sound. */
int pl_play_cancel(pl_player* p, bool all) {
    int i;
    for (i = 0; i < p->n_plays; i++) {
        pl_play* k = &p->plays[i];
        if (k->event < 0 || (!all && ytl_find(&p->tl, k->event))) continue;
        if (yau_cancel(&p->audio, k->id) < 0) { pl_fail(p, "'%s': %s", k->s->def->name, yau_error(&p->audio)); return -1; }
        k->event = -1;
        k->canceled = true;
    }
    return 0;
}

static int pl_sounds(pl_player* p, const yscr_frame* f) {
    int64_t limit;
    int i, first = 0;
    if (pl_play_cancel(p, false) < 0) return -1;
    limit = pl_v2_steps_limit(p, &first);
    for (i = 0; i < p->n_stims; i++) {
        pl_stim* s = &p->stims[i];
        int k, n;
        if (s->def->kind != YEXP_SOUND || s->ch_visible < 0) continue;
        /* from the oldest pending event, not from this frame: a state's
         * first step is due at the exit that led to it, before the frame */
        n = ytl_peek(&p->tl, PL_BASE_TRIAL, -((int64_t)1 << 61), f->onset + pl_sound_ahead(f->period) + 1, p->peek, p->fired_cap);
        for (k = 0; k < n && k < p->fired_cap; k++) {
            /* every onset once: a sound can play more than once in a trial */
            if (p->peek[k].kind != YTL_ONSET || p->peek[k].target != s->ch_visible) continue;
            if (p->peek[k].onset >= limit && p->peek[k].id >= first) continue;   /* a timed exit will take it: not queued, then cut */
            if (!pl_play_same(p, s, p->peek[k].onset) && pl_play_start(p, s, p->peek[k].id, p->peek[k].onset) < 0) return -1;
        }
    }
    return 0;
}

/* A sound's onset fired. One that no frame could see ahead (a state that a
 * hit starts in the frame's evaluate) plays now, as soon as the device can. */
static int pl_sound_fired(pl_player* p, pl_stim* s, const ytl_event* e) {
    int64_t due = e->onset;
    int j;
    for (j = 0; j < p->n_plays; j++)
        if (p->plays[j].event == e->id) break;
    if (j == p->n_plays) {
        (void)ytl_rt_time(&p->tl, PL_BASE_TRIAL, e->time_ns, &due);
        if (pl_play_same(p, s, due)) return 0;
        if (pl_play_start(p, s, -1, due) < 0) return -1;
    }
    p->plays[j].event = -1;
    /* a response's `from` is the first sound that landed: one queued ahead
     * can still be canceled, and its plan must open no window */
    if (s->sound_id == 0) s->sound_id = p->plays[j].id;
    return pl_from_sound(p);
}

/* The audio onset of the response's `from`, when `from` is a sound. */
static int pl_from_sound(pl_player* p) {
    yau_onset on;
    const pl_stim* s;
    if (!p->in_trial || !p->tmpl->collector || p->from_landed) return 0;
    s = pl_stim_by_name(p, p->tmpl->def->response->from);
    if (!s || s->def->kind != YEXP_SOUND || s->sound_id == 0) return 0;
    if (yau_update(&p->audio) < 0) { pl_fail(p, "audio: %s", yau_error(&p->audio)); return -1; }
    if (yau_result(&p->audio, s->sound_id, &on) < 0) { pl_fail(p, "audio: %s", yau_error(&p->audio)); return -1; }
    if (on.onset) {
        yrsp_onset o = yrsp_onset_audio(&on);
        if (o.final) {
            /* the record can be in at the landing: the plan first, which the
             * collector keeps the landing's residual from */
            yrsp_onset plan = o;
            plan.t_ns = on.target;
            plan.residual_ns = 0;
            plan.final = 0;
            yrsp_set_onset(p->tmpl->collector, &plan);
        }
        yrsp_set_onset(p->tmpl->collector, &o);
        if (o.final) {
            p->from_landed = true;
            if (!p->silent) pl_participant_arm(p, on.onset);
        }
    }
    return 0;
}

/* A stimulus's onset or offset: its record, and the window of a response
 * from it. */
void pl_stim_landed(pl_player* p, const ytl_event* e, const yexp_stim* s) {
    int k;
    for (k = 0; k < p->tmpl->n_record; k++)
        if (p->tmpl->record_stims[k] >= 0 && p->stims[p->tmpl->record_stims[k]].def == s) {
            pl_stim_stats* st = &p->stats_now[k];
            if (e->kind == YTL_ONSET && st->onset_frame < 0) st->onset_frame = e->frame;
            if (e->kind == YTL_OFFSET) st->offset_frame = e->frame;
        }
    /* one that shows after the response has ended opens no window */
    if (e->kind == YTL_ONSET && !p->from_landed && p->tmpl->collector && (p->responding || !p->tmpl->v2) && !pl_v2_lost_past(p, e->onset) &&
        s->kind != YEXP_SOUND && strcmp(p->tmpl->def->response->from, s->name) == 0) {
        yrsp_onset o = yrsp_onset_landing(e);
        /* tests: a plan earlier than the flip record will say, as
         * a landing frame shown late gives (player_test.py) */
        o.t_ns -= p->args.plan_early_ns;
        yrsp_set_onset(p->tmpl->collector, &o);
        if (!p->tmpl->def->response->signal_choices && pl_v2_lost_frame(p) >= 0) {
            /* the scripted participant answers what is now on the screen */
            p->press_planned = p->press_pending = false;
            if (p->script_k >= 0) pl_participant_plan(p, p->script[p->script_k].trial);
        }
        p->from_landed = true;
        p->from_frame = e->frame;
    }
}

/* The response is over: its result, for the row and for what follows. */
int pl_response_over(pl_player* p, yrsp_result* r) {
    pl_finish(p, r);
    p->live_res = *r;   /* what `after` shows; the row keeps it (pl_end_trial()) */
    p->have_live = true;
    pl_env_response(p, r);
    return pl_response_trigger(p, r);
}

/* The response has ended, on frame f: what follows it. */
int pl_response_end(pl_player* p, const yscr_frame* f) {
    yrsp_result live;
    int64_t bt = 0;
    if (pl_response_over(p, &live) < 0) return -1;
    if (p->tmpl->v2) {
        /* version 2: an exit on the response (3.11 rule 11); an
         * events template's `after` once its events are done too */
        if (pl_v2_response(p, &live, f) < 0) return -1;
        ytl_base_time(&p->tl, PL_BASE_TRIAL, f->onset, &bt);
        if (pl_v2_events_response(p, bt) < 0) return -1;
    } else {
        ytl_base_time(&p->tl, PL_BASE_TRIAL, f->onset, &bt);
        if (pl_build_after(p, bt > p->events_end ? bt : p->events_end) < 0) return -1;
    }
    p->responding = false;
    return 0;
}

/* The response's collector at `now`, on frame f: what its input so far and
 * its deadline end, and what follows. 1 when the response ended. */
int pl_response_due(pl_player* p, const yscr_frame* f, int64_t now) {
    yscr_frame fc = *f;
    int st;
    fc.onset = now;
    if (p->args.onset_delay) {
        /* tests: a real display's record comes frames after its flip, and a
         * movement meanwhile is a response once it is in */
        int i;
        int64_t k = p->args.onset_delay < 0 ? -1 : f->index - 1 - p->args.onset_delay;
        for (i = 0; i < f->n_done; i++) p->od_q[f->done[i].index % (PL_ONSET_DELAY_MAX + 1)] = f->done[i];
        fc.done = &p->od_q[k >= 0 ? k % (PL_ONSET_DELAY_MAX + 1) : 0];
        fc.n_done = k >= 0 && fc.done->index == k;
    }
    st = yrsp_update_frame(p->tmpl->collector, &fc);
    if (p->responding && pl_v2_lost_press(p, &fc) < 0) return -1;
    /* the window's own response waits for an earlier press's turn */
    if (!p->responding || pl_v2_lost_waits(p) || !(st == YRSP_ENDED || pl_v2_lost_due(p, &fc))) return 0;
    return pl_response_end(p, f) < 0 ? -1 : 1;
}

int pl_on_fired(pl_player* p, const yscr_frame* f, int n) {
    int i;
    for (i = 0; i < n; i++) {
        const ytl_event* e = &p->fired[i];
        switch (e->kind) {
        case YTL_ONSET: case YTL_OFFSET: case YTL_SET: {
            const pl_chan* c = &p->channels[e->target];
            yds_event ev;
            if (c->prop && c->prop[0] == '\x01') break;   /* version 2's selector or value channel: no landing row */
            if (e->user == PL_EV_OWN) break;
            yds_event_from_timeline(&ev, e, c->stim->name, p->global_trial - 1);
            if (pl_event_queue(p, &ev) < 0) return -1;
            if (c->prop || e->kind == YTL_SET) break;
            /* version 2: a later step can win over an `on`, so whether the
             * frame shows it is known after its last evaluate (v2_shown()).
             * A sound plays for each landing */
            if (p->tmpl->v2 && e->kind == YTL_ONSET && c->stim->kind != YEXP_SOUND) { pl_v2_landed(p, e, (int)(c->stim - p->def->stimuli)); break; }
            if (e->kind == YTL_ONSET && c->stim->kind == YEXP_SOUND) {
                if (p->tmpl->v2) pl_v2_on_onset(p, e, (int)(c->stim - p->def->stimuli));
                if (pl_sound_fired(p, &p->stims[c->stim - p->def->stimuli], e) < 0) return -1;
            }
            pl_stim_landed(p, e, c->stim);
            break;
        }
        case YTL_TRIGGER: {
            yds_event ev;
            /* tests: a code that the screen never writes, as a trigger of a
             * flip that was not shown (CANCELED) gets no device record */
            bool lose = p->args.lose_code && ++p->n_flip_codes == p->args.lose_code;
            int ok = lose ? YSCR_OK : yscr_trigger(&p->scr, e->target, (uint32_t)e->code);
            pl_out_stats* o = &p->out_now[e->target];
            o->n++;
            if (ok != YSCR_OK) o->failed++;
            if (ok == YSCR_OK && p->ring_open && (pl_trigger_role(p, e->target)->dev || pl_trigger_role(p, e->target)->x)) {
                /* a device writes it at the vblank: its record gives the
                 * times (pl_devices_drain()) */
                pl_out_push(p, e->target, 0, p->global_trial - 1, e->onset, (uint32_t)e->code);
                break;
            }
            yds_event_from_timeline(&ev, e, NULL, p->global_trial - 1);
            ev.kind = "out";
            ev.role = p->trigger_roles[e->target]->name;
            ev.deadline_ns = e->onset;
            ev.t_ns = e->onset;
            if (pl_event_queue(p, &ev) < 0) return -1;
            break;
        }
        case YTL_MARK: {
            yds_event ev;
            {
                int r2 = p->tmpl && p->tmpl->v2 ? pl_v2_on_mark(p, e) : 0;
                if (r2 < 0) return -1;
                if (r2 > 0) break;   /* version 2's end (after its ysig_frame), a flag, a recenter */
            }
            if (e->code == PL_MARK_END) {
                if (pl_end_trial(p, f) < 0) return -1;
                break;
            }
            yds_event_from_timeline(&ev, e, NULL, p->global_trial - 1);
            ev.text = e->code >= 0 && e->code < p->marks.n ? p->marks.names[e->code] : NULL;
            if (pl_event_queue(p, &ev) < 0) return -1;
            break;
        }
        default:
            break;
        }
    }
    return 0;
}

/* An RDK's buffered steps to its stream, numbered on from the steps this
 * trial already wrote, so a flushed trial's stream equals an unflushed
 * one's. */
static int pl_rdk_flush(pl_player* p, pl_stim* s) {
    int k;
    for (k = 0; k < s->n_steps; k++) {
        pl_rdk_step_row sr;
        sr.trial_index = p->global_trial - 1;
        sr.update = s->n_flushed + k;
        sr.t_ns = s->steps[k].t;
        sr.coherence = s->steps[k].coherence;
        sr.direction = s->steps[k].direction;
        sr.speed = s->steps[k].speed;
        {
            pl_wjob j;
            j.type = PL_WJ_STREAM;
            j.id = s->stream;
            j.u.step = sr;
            if (pl_wq_push(p, &j) < 0) return -1;
        }
    }
    s->n_flushed += s->n_steps;
    s->n_steps = 0;
    return 0;
}

/* Who was on screen this frame: the row's counts need it per frame, and a
 * stimulus can be shown more than once (D10). */
static void pl_frame_vis(pl_player* p, const yscr_frame* f) {
    uint8_t* vis = p->frame_vis + (size_t)(f->index % PL_FRAME_RING) * (size_t)p->pool_stats;
    const float* values = ytl_values(&p->tl);
    int k;
    for (k = 0; k < p->tmpl->n_record; k++) {
        int si = p->tmpl->record_stims[k];
        int ch = si >= 0 ? p->stims[si].ch_visible : -1;
        vis[k] = (uint8_t)(ch >= 0 && values[ch] >= 0.5f);
    }
}

static int pl_draw(pl_player* p, const yscr_frame* f) {
    int i;
    ygfx_begin(&p->gfx, f);
    for (i = 0; i < p->n_stims; i++) {
        pl_stim* s = &p->stims[p->draw_order[i]];
        /* a stimulus no step shows has no channel and is never drawn */
        if (s->def->kind == YEXP_SOUND || s->ch_visible < 0) continue;
        if (s->def->kind == YEXP_RDK) {
            if (s->gs.visible >= 0.5f) {
                if (!s->rdk_moving) {
                    s->rdk_t0 = f->onset;
                    yrdk_start(&s->field, s->rdk_seed, 0);
                    s->rdk_moving = true;
                }
                if (s->n_steps >= s->max_steps && pl_rdk_flush(p, s) < 0) return -1;
                if (yrdk_update(&s->field, f->onset - s->rdk_t0) < 0) { pl_fail(p, "'%s': %s", s->def->name, yrdk_error(&s->field)); return -1; }
                s->steps[s->n_steps++] = s->field.last;
                yrdk_xy(&s->field, s->xy);
                ygfx_buffer_update(&p->gfx, s->buf, 0, s->xy, sizeof(float) * 2 * (size_t)s->rdk_count);
            }
            ygfx_draw(&p->gfx, &s->gs);
            continue;
        }
        if (s->def->kind == YEXP_TEXT) {
            int r;
            for (r = 0; r < s->n_runs; r++) {
                ygfx_stim* run = &s->text_runs[r];
                run->visible = s->gs.visible;
                run->x = s->gs.x;
                run->y = s->gs.y;
                run->ori = s->gs.ori;
                memcpy(run->color, s->gs.color, sizeof run->color);
                run->opacity = s->gs.opacity;
                run->gate = s->gs.gate;
                ygfx_draw(&p->gfx, run);
            }
            continue;
        }
        ygfx_draw(&p->gfx, &s->gs);
    }
    ygfx_end(&p->gfx);
    return 0;
}

int pl_frame(pl_player* p, const yscr_frame* f) {
    int i, rc, n;
    bool drawn, key_first;
    /* a real run's device records before the flip records: a row is
     * written when its last frame's record comes, and its outputs' lags
     * must be in it by then */
    {
        /* profiling (docs/player.md): one zone per phase; nothing with the
         * instrumentation off (ysp/rt.h, THE MODE) */
        YRT_ZONE(zd, "pl.devices_drain");
        rc = pl_devices_drain(p);
        /* an eye tracker's samples to its stream (devices.c) */
        if (rc == 0) rc = pl_xdev_frame(p);
        YRT_ZONE_END(zd);
        if (rc < 0) return -1;
    }
    /* flip records first: a trial's press is planned from its stimulus's
     * record, and rows wait for their last frame's record */
    {
        YRT_ZONE(zr, "pl.flip_records");
        YRT_ZONE_VALUE(zr, f->n_done);
        rc = 0;
        for (i = 0; i < f->n_done && rc == 0; i++) {
            const yscr_record* rec = &f->done[i];
            if (p->args.record_late_ns || p->args.record_delay) {
                /* tests: records later than planned, or coming frames later */
                yscr_record* q;
                if (p->rec_n >= PL_REC_DELAY_CAP) { pl_fail(p, "--test-record-delay: more than %d records held", PL_REC_DELAY_CAP); return -1; }
                q = &p->rec_q[(p->rec_head + p->rec_n++) % PL_REC_DELAY_CAP];
                *q = *rec;
                if (q->onset) q->onset += p->args.record_late_ns;
                continue;
            }
            if (pl_record_in(p, rec) < 0) { rc = -1; break; }
        }
        while (rc == 0 && p->rec_n > 0 && p->rec_q[p->rec_head].index + p->args.record_delay < f->index) {
            yscr_record rec = p->rec_q[p->rec_head];
            p->rec_head = (p->rec_head + 1) % PL_REC_DELAY_CAP;
            p->rec_n--;
            if (pl_record_in(p, &rec) < 0) rc = -1;
        }
        YRT_ZONE_END(zr);
        if (rc < 0) return -1;
    }
    p->frame_trial[f->index % PL_FRAME_RING] = YTR_MISSING_INT;   /* until a trial claims it */
    if (p->t0_session == 0) p->t0_session = f->onset;
#if !defined(YSCR_NO_SDL)
    /* a real run with signal roles: the screen's queue once, here, so the
     * raw mice's counts reach the graphs before a trial's reset at this
     * onset; its keys go to the collectors where they did (below) */
    if (pl_v2_polls(p) && p->held_poll != f->index) {
        int prc;
        YRT_ZONE(zp, "pl.v2_poll");
        prc = pl_v2_poll_screen(p, f);
        YRT_ZONE_END(zp);
        if (prc < 0) return -1;
    }
#endif
    if (!p->in_trial) {
        int64_t t0 = p->args.measure ? yrt_real_ns() : 0, wr0 = p->work_wr_ns;
        int bwait = 0;
        if (p->pending_stop) return 1;
        if (p->v2s) {
            /* version 2: the samples up to this onset before the trial's
             * reset and its arms at the onset, so none of them is input
             * later than an arm or a barrier that it precedes (sig.h's
             * reference order keeps input in call order) */
            YRT_ZONE(zi, "pl.v2_input");
            rc = pl_v2_frame_input(p, f);
            YRT_ZONE_END(zi);
            if (rc < 0) return -1;
            /* the last trial's flush waits for the input to its barrier */
            bwait = pl_v2_barrier_wait(p);
            if (bwait < 0) return -1;
        }
        /* a signal role waiting for its mouse's click (G18) */
        if (bwait == 0 && p->v2s) bwait = pl_v2_bind_wait(p);
        if (bwait == 1) {
            rc = 2;   /* no trial on this frame: it draws nothing, as a yield */
        } else {
            YRT_ZONE(zt, "pl.trial_start");
            rc = pl_start_trial(p, f);
            YRT_ZONE_END(zt);
        }
        if (p->args.measure) {
            int64_t d = yrt_real_ns() - t0 - (p->work_wr_ns - wr0);
            if (d > p->work_trial_max_ns) p->work_trial_max_ns = d;
        }
        if (rc < 0) return -1;
        if (rc == 0) {
            p->pending_stop = true;
            return 1;
        }
    }
    drawn = p->in_trial;
    if (p->in_trial) p->frame_trial[f->index % PL_FRAME_RING] = p->global_trial - 1;
    /* the input (ysp/response.h, "The order in a frame"). A real run reads
     * the screen's queue (keys, and the devices' events over its bridge)
     * into every collector, between trials too: a collector that misses a
     * release takes the key's next press for a held one. --sim feeds the
     * scripted participant's key, on the frames it falls in (as the C
     * programs feed theirs). */
#if !defined(YSCR_NO_SDL)
    if (!p->args.sim) {
        int64_t t0 = p->args.measure ? yrt_real_ns() : 0;
        YRT_ZONE(zf, "pl.feed_screen");
        if (pl_v2_polls(p)) pl_v2_feed_keys(p);
        else if (p->xdev_feeds) {
            /* yrsp_feed_screen()'s loop, and the mouse's positions to an
             * eye role whose family takes them (devices.c) */
            SDL_Event sev;
            yrsp_input in;
            int k;
            while (yscr_poll(&p->scr, &sev, NULL))
                if (yscr_event_input(&p->scr, &sev, &in)) {
                    for (k = 0; k < p->n_collectors; k++) yrsp_feed(&p->collectors[k], &in);
                    pl_xdev_input(p, &in);
                }
        } else (void)yrsp_feed_screen(&p->scr, p->collectors, p->n_collectors);
        YRT_ZONE_END(zf);
        if (p->args.measure && yrt_real_ns() - t0 > p->work_input_max_ns) {
            p->work_input_max_ns = yrt_real_ns() - t0;
            p->work_input_max_frame = f->index;
        }
    }
#endif
    /* version 2: the scripted samples to the graphs, the hits, the exits,
     * the timed exits the window reaches (3.11 rules 2 and 4) */
    /* a key response's end and the hits order by time (rule 4): its
     * collector goes first and feeds the samples up to its end itself
     * (pl_v2_response()); a signal response's collector needs the samples */
    key_first = p->v2s && p->in_trial && p->tmpl && p->tmpl->v2 && p->tmpl->collector && p->tmpl->def->response &&
                !p->tmpl->def->response->signal_choices;
    if (p->v2s && !key_first) {
        YRT_ZONE(zi, "pl.v2_input");
        rc = pl_v2_frame_input(p, f);
        YRT_ZONE_END(zi);
        if (rc < 0) return -1;
    }
    /* every press due by this onset, each after the release before it, so
     * two presses in one frame's interval both reach this frame's poll in
     * time order (one a frame put the second a frame late) */
    while (p->in_trial && p->press_pending && p->tmpl->collector && p->press_at <= f->onset - p->args.poll_lead_ns) {
        yrsp_input ev;
        pl_tmpl* t = p->tmpl;
        /* the last press's release first, if it is still due: a key's
         * events must arrive in time order */
        if (p->release_due) { yrsp_feed(p->release_to, &p->release_ev); p->release_due = false; }
        memset(&ev, 0, sizeof ev);
        ev.t = p->press_at;
        ev.type = YRSP_PRESS;
        ev.stamp = YRSP_TIER_SIM;
        ev.value = 1.0f;
        if (p->press_choice >= 0) {
            ev.kind = t->collector->ch[p->press_choice].kind;
            ev.control = t->collector->ch[p->press_choice].control;
        } else {
            ev.kind = YRSP_KIND_KEYBOARD;
            ev.control = (uint32_t)yrsp_scancode("space");
        }
        yrsp_feed(t->collector, &ev);
        p->press_pending = false;
        p->release_due = true;
        p->release_to = t->collector;   /* the release goes where the press went */
        p->release_ev = ev;
        p->release_ev.t = p->release_at;
        p->release_ev.type = YRSP_RELEASE;
        p->release_ev.value = 0.0f;
        /* the script's next row for this trial: another press, from the
         * same onset (max_responses above 1) */
        if (p->script_k >= 0 && p->script_k + 1 < p->n_script && p->script[p->script_k + 1].trial == p->script[p->script_k].trial) {
            const pl_script_row* q = &p->script[++p->script_k];
            int ci;
            p->press_choice = -1;
            for (ci = 0; ci < t->n_choices; ci++)
                if (strcmp(t->choice_keys[ci], q->resp) == 0 || strcmp(t->collector->ch[ci].name ? t->collector->ch[ci].name : "", q->resp) == 0) p->press_choice = ci;
            if (p->press_choice < 0) { pl_fail(p, "trial %d: the script's response '%s' is not a choice", q->trial, q->resp); return -1; }
            p->press_at = p->press_onset + (int64_t)llround(q->rt_s * 1e9);
            p->release_at = p->press_at + (int64_t)llround(q->hold_s * 1e9);
            p->press_pending = true;
        }
    }
    /* a key held past its trial's end: its collector still hears the release,
     * whatever trial (and template) runs now */
    if (p->release_due && p->release_ev.t <= f->onset - p->args.poll_lead_ns) {
        yrsp_feed(p->release_to, &p->release_ev);
        p->release_due = false;
    }
    if (p->in_trial && p->tmpl->collector) {
        /* a signal choice's clock is the horizon when its template
         * waits for late input (docs/player.md, "The response window") */
        int64_t now = f->onset;
        YRT_ZONE(zu, "pl.update_frame");
        if (p->tmpl->v2) now = pl_v2_collector_now(p, f);
        rc = p->failed ? -1 : pl_response_due(p, f, now);
        YRT_ZONE_END(zu);
        if (rc < 0) return -1;
    }
    /* version 2: the timed exits after the response's collector, so a
     * response's end and an after_s exit at one time go by list order */
    if (key_first) {
        YRT_ZONE(zi, "pl.v2_input");
        rc = pl_v2_frame_input(p, f);
        YRT_ZONE_END(zi);
        if (rc < 0) return -1;
    }
    if (p->in_trial && p->tmpl->v2 && pl_v2_frame_timed(p, f) < 0) return -1;
    if (p->n_plays && pl_play_rows(p, false) < 0) return -1;
    if (p->in_trial && p->audio_open && (pl_sounds(p, f) < 0 || pl_from_sound(p) < 0)) return -1;
    n = 0;
    if (p->in_trial) {   /* false only on a frame where the walk yielded */
        if (p->tmpl->v2 && pl_v2_tweens_post(p, f) < 0) return -1;
        {
            YRT_ZONE(ze, "pl.evaluate");
            n = ytl_evaluate(&p->tl, &(ytl_frame){ f->onset, f->period, f->index }, p->fired, p->fired_cap);
            YRT_ZONE_VALUE(ze, n);
            YRT_ZONE_END(ze);
        }
        if (n < 0) { pl_fail(p, "ytl_evaluate: %s", ytl_strerror(n)); return -1; }
        {
            YRT_ZONE(zl, "pl.landing");
            rc = pl_on_fired(p, f, n);
            YRT_ZONE_END(zl);
            if (rc < 0) return -1;
        }
        /* version 2: the graph's frame, its hits, the end after it (v2.c);
         * a state its hits start lands on this frame (rule 5), so the
         * frame's visibility is read after it */
        if (p->tmpl->v2) {
            YRT_ZONE(zg, "pl.v2_frame");
            rc = pl_v2_frame_eval(p, f);
            YRT_ZONE_END(zg);
            if (rc < 0) return -1;
            /* a state that a hit of this frame left or started */
            if (p->in_trial && p->audio_open && pl_sounds(p, f) < 0) return -1;
        }
        pl_frame_vis(p, f);
    }
    /* the device's rule follows the onset, which the landing and the flip
     * record move (ysp/response.h, RESPONSE TRIGGERS) */
    if (p->in_trial && pl_rule_of(p, p->tmpl)) {
        YRT_ZONE(zw, "pl.rule_window");
        yrsp_rule_window(p->roles[p->tmpl->role].rule, p->tmpl->collector);
        YRT_ZONE_END(zw);
    }
    /* also on the end's frame: a step that lands with the trial's last event
     * must reach this frame's draw */
    if (p->global_trial > 0) {
        YRT_ZONE(za, "pl.apply");
        if (p->tmpl && p->tmpl->v2) {
            /* the forms' properties come from the graph's channels */
            int nb;
            const ygfx_bind* b = pl_v2_binds(p, &nb);
            const float* vals = pl_v2_values(p, ytl_values(&p->tl));
            ygfx_apply(b, nb, vals);
        } else ygfx_apply(p->binds, p->n_binds, ytl_values(&p->tl));
        YRT_ZONE_END(za);
    }
    if (p->trace_file && drawn) {   /* the frames that draw stimuli */
        const float* values = ytl_values(&p->tl);
        int k;
        for (k = 0; k < p->n_channels; k++)
            fprintf((FILE*)p->trace_file, "%lld,%d,%s,%s,%.6f\n", (long long)f->index, p->global_trial - 1, p->channels[k].stim->name,
                    p->channels[k].prop ? p->channels[k].prop : "visible", (double)values[k]);
    }
    yscr_mark(&p->scr, YSCR_PHASE_EVALUATE);
    if (drawn) {
        YRT_ZONE(zdr, "pl.draw");
        rc = pl_draw(p, f);
        YRT_ZONE_END(zdr);
        if (rc < 0) return -1;
    } else {
        /* before the first trial and on a frame where the walk yielded:
         * nothing is shown, as on any frame between two trials */
        ygfx_begin(&p->gfx, f);
        ygfx_end(&p->gfx);
    }
    if (p->args.stall_ns > 0 && !p->stalled && p->in_trial && f->index - p->trial_first_frame >= 10) {
        /* tests: one long frame, as a stalled disk or a busy machine's */
        p->stalled = true;
        yrt_sleep_ns(p->args.stall_ns);
    }
    if (p->args.hang_trial && p->in_trial && p->global_trial == p->args.hang_trial && f->index - p->trial_first_frame >= 10) {
        /* tests: a loop that never comes back, as a hung program's, so the
         * panic watchdog's case can run (ysp/screen.h, PANIC) */
        for (;;) yrt_sleep_ns(YRT_MS(100));
    }
    if (p->args.max_seconds && f->onset - (p->t0_session ? p->t0_session : f->onset) > p->args.max_seconds * 1000000000LL) {
        pl_fail(p, "the session passed its budget of %lld virtual seconds (a window with no deadline and no scripted press?)", (long long)p->args.max_seconds);
        return -1;
    }
    return 0;
}

/* A trial that ended on the last frame, up to half a frame before its exact
 * end, and whose response waited for this frame's input (v2.c, v2_hold()):
 * first, so its row is there for the frame's flip records. */
static int pl_held_end(pl_player* p, const yscr_frame* f) {
    if (!pl_v2_held(p)) return 0;
#if !defined(YSCR_NO_SDL)
    if (f && pl_v2_polls(p)) {
        if (pl_v2_poll_screen(p, f) < 0) return -1;
        p->held_poll = f->index;
    }
#endif
    return pl_v2_held_end(p, f);
}

/* The event queue goes out with the row of its trial, between trials. */
int pl_events_flush(pl_player* p, bool all) {
    int i;
    (void)all;
    for (i = 0; i < p->n_events; i++) {
        pl_wjob j;
        j.type = PL_WJ_EVENT;
        j.id = 0;
        j.u.event = p->events[i];
        if (pl_wq_push(p, &j) < 0) return -1;
    }
    p->n_events = 0;
    return 0;
}

int pl_event_queue(pl_player* p, const yds_event* ev) {
    if (p->n_events == PL_EVENT_QUEUE && pl_events_flush(p, false) < 0) return -1;
    p->events[p->n_events++] = *ev;
    return 0;
}

static bool pl_rows_owed(const pl_player* p) {
    int i;
    for (i = 0; i < PL_PENDING_ROWS; i++)
        if (p->rows[i].used && pl_row_owed(p, &p->rows[i])) return true;
    return false;
}

/* --profile (docs/player.md, "How-to: profile a run"): the YRT_TRACE_RING
 * build's zones to DIR/profile.csv, drained after each flip, outside every
 * zone, so the file's write is in no measured phase. */
static int pl_profile_open(pl_player* p) {
#if defined(YRT_TRACE_RING)
    yrt_ring_desc rd;
    char path[PL_MAX_PATH];
    size_t bytes = (size_t)16 << 20;
    p->profile_mem = pl_alloc(p, bytes);
    p->profile_buf = (yrt_event*)pl_alloc(p, sizeof(yrt_event) * 1024);
    if (!p->profile_mem || !p->profile_buf) return -1;
    memset(&rd, 0, sizeof rd);
    rd.memory = p->profile_mem;
    rd.bytes = bytes;
    if (!yrt_ring_open(&p->profile_ring, &rd)) { pl_fail(p, "--profile: %s", yrt_ring_error(&p->profile_ring)); return -1; }
    snprintf(path, sizeof path, "%s/profile.csv", p->args.out_dir);
    p->profile_file = fopen(path, "w");
    if (!p->profile_file) { pl_fail(p, "--profile: cannot write %s", path); return -1; }
    fputs("frame,zone,t_ns,dur_ns,value\n", (FILE*)p->profile_file);
    yrt_trace_set_ring(&p->profile_ring);
    YRT_THREAD_INIT("frame loop");
    return 0;
#else
    pl_fail(p, "--profile needs a build with YSP_TRACE_RING (ysp/rt.h's trace ring); this one has no zones");
    p->bad_arg = true;
    return -1;
#endif
}

static int pl_profile_drain(pl_player* p, int64_t frame) {
#if defined(YRT_TRACE_RING)
    int n, k;
    while ((n = yrt_ring_drain(&p->profile_ring, p->profile_buf, 1024)) > 0)
        for (k = 0; k < n; k++) {
            const yrt_event* e = &p->profile_buf[k];
            if (e->source != YRT_SRC_RT) continue;
            if (e->kind == YRT_KIND_ZONE)
                fprintf((FILE*)p->profile_file, "%lld,%s,%lld,%llu,%llu\n", (long long)frame, e->u.zone.loc->name, (long long)e->t_ns,
                        (unsigned long long)e->u.zone.dur_ns, (unsigned long long)e->u.zone.value);
            else if (e->kind == YRT_KIND_LOSS)
                fprintf((FILE*)p->profile_file, "%lld,loss,%lld,%llu,%llu\n", (long long)frame, (long long)e->t_ns,
                        (unsigned long long)e->u.u64[0], (unsigned long long)e->u.u64[1]);
        }
    return 0;
#else
    (void)p;
    (void)frame;
    return 0;
#endif
}

static void pl_profile_close(pl_player* p) {
#if defined(YRT_TRACE_RING)
    if (!p->profile_file) return;
    (void)pl_profile_drain(p, -1);
    yrt_trace_set_ring(NULL);
    fclose((FILE*)p->profile_file);
    p->profile_file = NULL;
#else
    (void)p;
#endif
}

int pl_run(pl_player* p) {
    yscr_frame f;
    int rc = 0, i, r;
    p->sp = 0;
    memset(&p->stack[0], 0, sizeof p->stack[0]);
    p->stack[0].children = p->def->timeline;
    p->stack[0].n_children = p->def->n_timeline;
    p->stack[0].n_rows = 1;
    p->stack[0].n_reps = 1;
    p->sp = 1;
    p->row_head = p->row_tail = 0;
    p->events = (yds_event*)pl_alloc(p, sizeof(yds_event) * PL_EVENT_QUEUE);
    p->peek = (ytl_event*)pl_alloc(p, sizeof(ytl_event) * (size_t)(p->fired_cap + 1));
    if (!p->peek) return -1;
    if (!p->events) return -1;
    p->node_seeds = (pl_node_seed_rec*)pl_alloc(p, sizeof(pl_node_seed_rec) * (size_t)PL_SEED_LOG);
    if (!p->node_seeds) return -1;
    p->pool_stats = 0;
    for (i = 0; i < p->n_tmpls; i++) if (p->tmpls[i].n_record > p->pool_stats) p->pool_stats = p->tmpls[i].n_record;
    p->frame_vis = (uint8_t*)pl_alloc(p, (size_t)PL_FRAME_RING * (size_t)(p->pool_stats + 1));
    if (!p->frame_vis) return -1;
    p->stats_now = (pl_stim_stats*)pl_alloc(p, sizeof(pl_stim_stats) * (size_t)(p->pool_stats + 1));
    if (!p->stats_now) return -1;
    p->out_now = (pl_out_stats*)pl_alloc(p, sizeof(pl_out_stats) * (size_t)(p->n_triggers + 1));
    if (!p->out_now) return -1;
    for (i = 0; i < PL_PENDING_ROWS; i++) {
        p_row_cap = p->row_text_cap;
        p->rows[i].text = (char*)pl_alloc(p, p->row_text_cap + 1);
        if (!p->rows[i].text) return -1;
        p->stat_pool[i] = (pl_stim_stats*)pl_alloc(p, sizeof(pl_stim_stats) * (size_t)(p->pool_stats + 1));
        p->out_pool[i] = (pl_out_stats*)pl_alloc(p, sizeof(pl_out_stats) * (size_t)(p->n_triggers + 1));
        if (!p->stat_pool[i] || !p->out_pool[i]) return -1;
    }
    if (pl_v2_rows(p) < 0) return -1;   /* version 2's row cells, before the frame path */
    if (p->args.profile && pl_profile_open(p) < 0) return -1;
    if (p->args.trace_path) {
        p->trace_file = fopen(p->args.trace_path, "w");
        if (!p->trace_file) { pl_fail(p, "cannot write '%s'", p->args.trace_path); return -1; }
        fputs("frame,trial_index,stimulus,prop,value\n", (FILE*)p->trace_file);
    }
    if (p->args.participant && strncmp(p->args.participant, "script:", 7) == 0 && pl_script_load(p, p->args.participant + 7) < 0) return -1;
    if (p->ring_open && p->n_triggers) {
        p->out_fires = (pl_out_fire*)pl_alloc(p, sizeof(pl_out_fire) * PL_OUT_PENDING * 2 * (size_t)p->n_triggers);
        p->out_head = (int*)pl_alloc(p, sizeof(int) * 2 * (size_t)p->n_triggers);
        p->out_tail = (int*)pl_alloc(p, sizeof(int) * 2 * (size_t)p->n_triggers);
        if (!p->out_fires || !p->out_head || !p->out_tail) return -1;
    }
    for (i = 0; i < PL_FRAME_RING; i++) p->frame_trial[i] = YTR_MISSING_INT;
    p->abort_trial = -1;
    p->held_poll = -1;
    if (p->args.measure) {
        /* percentiles of the frame work, not only its largest frame */
        p->work_hist = (uint32_t*)pl_alloc(p, sizeof(uint32_t) * PL_WORK_BINS);
        if (!p->work_hist) return -1;
        memset(p->work_hist, 0, sizeof(uint32_t) * PL_WORK_BINS);
    }
    if (!p->args.sim) {
        printf("ysp_player: running; Shift+Esc stops the session\n");
        fflush(stdout);
    }
    for (;;) {
        rc = yscr_begin(&p->scr, &f);
        if (rc == YSCR_QUIT) {
            /* the operator stopped it (ysp/screen.h, ABORT): the running
             * trial has no row; every finished one keeps its row */
            p->aborted = true;
            p->abort_reasons = f.abort;
            p->abort_presses = (int)f.abort_presses;
            p->abort_ns = f.abort_ns;
            if (pl_held_end(p, NULL) < 0) return -1;
            p->abort_trial = p->in_trial ? p->global_trial - 1 : -1;
            p->in_trial = false;
            (void)pl_play_cancel(p, true);
            break;
        }
        if (rc != YSCR_OK) { pl_fail(p, "the screen: %s", yscr_error(&p->scr)); return -1; }
        if (pl_held_end(p, &f) < 0) return -1;
        if (p->in_trial == 0) {
            int k;
            for (k = 0; k < p->pool_stats; k++) {
                memset(&p->stats_now[k], 0, sizeof p->stats_now[k]);
                p->stats_now[k].onset_frame = p->stats_now[k].offset_frame = -1;
                p->stats_now[k].onset_ns = p->stats_now[k].offset_ns = p->stats_now[k].residual_ns = YTR_MISSING_NS;
            }
            memset(p->out_now, 0, sizeof(pl_out_stats) * (size_t)(p->n_triggers + 1));
            p->now_tier = p->now_dropped = p->now_flags = 0;
        }
        if (p->args.measure) {
            int64_t t0 = yrt_real_ns(), t1, wr0 = p->work_wr_ns, wr;
            YRT_ZONE(zfr, "pl.frame");
            pl_loop_active = 1;
            r = pl_frame(p, &f);
            pl_loop_active = 0;
            YRT_ZONE_END(zfr);
            t1 = yrt_real_ns();
            wr = p->work_wr_ns - wr0;
            if (wr > p->work_wr_max_ns) { p->work_wr_max_ns = wr; p->work_wr_max_frame = f.index; }
            t1 -= wr;
            p->work_n++;
            if (t1 - t0 > p->work_max_ns) { p->work_max_ns = t1 - t0; p->work_max_frame = f.index; }
            if (t1 - t0 > 16000000) p->work_over_16ms++;
            if (t1 - t0 > f.period) p->work_over_period++;
            if (p->work_hist) {
                int64_t b = (t1 - t0) / PL_WORK_BIN_NS;
                p->work_hist[b < PL_WORK_BINS ? b : PL_WORK_BINS - 1]++;
            }
        } else {
            YRT_ZONE(zfr, "pl.frame");
            pl_loop_active = 1;
            r = pl_frame(p, &f);
            pl_loop_active = 0;
            YRT_ZONE_END(zfr);
        }
        YRT_FRAME_MARK();
        if (p->profile_file && pl_profile_drain(p, f.index) < 0) return -1;
        if (r < 0) return -1;
        if (r == 1) {   /* the session ended before this frame drew: a blank frame */
            ygfx_begin(&p->gfx, &f);
            ygfx_end(&p->gfx);
        }
        {
            int src = yscr_flip(&p->scr);
            if (src != YSCR_OK) { pl_fail(p, "the flip: %s", yscr_error(&p->scr)); return -1; }
        }
        if (r == 1) break;
    }
    /* drain: rows wait for their last frames' records; a few more flips show
     * the end of the session and bring those records in (the pipeline is at
     * most a few frames deep) */
    /* after an abort too: the begin() after the one that reported it starts
     * a frame again, unless the panic released the display */
    if (p->aborted && !(p->abort_reasons & YSCR_ABORT_PANIC)) rc = YSCR_OK;
    /* PL_END_DRAIN_NS (8 frames at 60 Hz), and in a real run up to
     * PL_OUT_WAIT_NS + PL_RECORD_LAG_NS (32 frames) while a row still waits
     * for a code's device record: the end has the rows' bound too, and the
     * flip record that passes it comes up to PL_RECORD_LAG_NS after its
     * flip */
    for (i = 0; rc == YSCR_OK && (i < p->end_frames || (i < p->out_wait_frames + p->rec_lag_frames && pl_rows_owed(p))); i++) {
        int k;
        rc = yscr_begin(&p->scr, &f);
        if (rc != YSCR_OK) break;
        if (pl_devices_drain(p) < 0) return -1;
        p->frame_trial[f.index % PL_FRAME_RING] = YTR_MISSING_INT;
        for (k = 0; k < f.n_done; k++) {
            if (p->args.record_late_ns || p->args.record_delay) {
                yscr_record* q;
                if (p->rec_n >= PL_REC_DELAY_CAP) break;
                q = &p->rec_q[(p->rec_head + p->rec_n++) % PL_REC_DELAY_CAP];
                *q = f.done[k];
                if (q->onset) q->onset += p->args.record_late_ns;
                continue;
            }
            if (pl_on_record(p, &f.done[k]) < 0) return -1;
        }
        /* tests: the held records, the session's last ones too */
        while (p->rec_n > 0 && (p->rec_q[p->rec_head].index + p->args.record_delay < f.index || i == p->end_frames - 1)) {
            yscr_record rec = p->rec_q[p->rec_head];
            p->rec_head = (p->rec_head + 1) % PL_REC_DELAY_CAP;
            p->rec_n--;
            if (pl_on_record(p, &rec) < 0) return -1;
        }
        ygfx_begin(&p->gfx, &f);
        ygfx_end(&p->gfx);
        if (yscr_flip(&p->scr) != YSCR_OK) break;
    }
    /* the trackers' recordings stopped, their last samples and marks in */
    if (!p->args.sim && (pl_xdev_end(p) < 0 || pl_devices_drain(p) < 0)) return -1;
    if (pl_v2_finish(p) < 0) return -1;
    if (p->n_plays && pl_play_rows(p, true) < 0) return -1;
    /* by count, not head != tail: a full ring has head == tail */
    for (i = 0; i < PL_PENDING_ROWS; i++) {
        if (p->rows[p->row_tail].used && pl_row_hand(p, &p->rows[p->row_tail]) < 0) return -1;
        p->row_tail = (p->row_tail + 1) % PL_PENDING_ROWS;
    }
    if (pl_events_flush(p, true) < 0) return -1;
    pl_profile_close(p);
    if (pl_writer_close(p) < 0) return -1;   /* every row on disk before session.json says so */
    /* the trackers' files, after the rows: a copy that fails or takes
     * minutes holds up nothing else, and session.json then says how it went
     * (devices_end); a failure is pl_fail()'s and the run's exit code */
    if (!p->args.sim) (void)pl_xdev_edf(p);
    {
        char buf[32];
        yjs_arena a;
        yjs_value* arr;
        yjs_arena_init_heap(&a, 0);
        arr = yjs_new(&a, YJS_ARRAY);
        for (i = 0; i < p->n_node_seeds; i++) {
            yjs_value* o = yjs_new(&a, YJS_OBJECT);
            yjs_set(&a, o, "path", yjs_new_stringz(&a, p->node_seeds[i].path));
            yjs_set(&a, o, "iteration", yjs_new_int(&a, p->node_seeds[i].iteration));
            snprintf(buf, sizeof buf, "%llu", (unsigned long long)p->node_seeds[i].seed);
            yjs_set(&a, o, "seed", yjs_new_stringz(&a, buf));
            yjs_push(&a, arr, o);
        }
        if (yds_session_set(&p->ds, "node_seeds", arr) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
        if (pl_v2_session_end(p, &a) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
        {
            /* what each eye tracker and VPixx device counted (devices.c) */
            yjs_value* xs = pl_xdev_session_end(p, &a);
            if (xs && yds_session_set(&p->ds, "devices_end", xs) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
            /* an error after this keeps it: the trackers' state as the
             * trials ended, not closed (pl_close_ring()) */
            p->devices_end_set = xs != NULL;
            /* device records the ring refused, all producers: 0 means every
             * record reached its row */
            if (!p->args.sim && yds_session_set(&p->ds, "device_ring_lost", yjs_new_int(&a, (int64_t)p->ring_lost)) < 0)
                pl_fail(p, "session.json: %s", yds_error(&p->ds));
        }
        /* leaf runs past the log: their seeds re-derive from the session's */
        if (yds_session_set(&p->ds, "node_seeds_unlogged", yjs_new_int(&a, p->n_seeds_unlogged)) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
        if (p->aborted) {
            /* who stopped it, when, and the trial that has no row */
            static const struct { uint32_t bit; const char* name; } R[] = {
                { YSCR_ABORT_KEY, "key" }, { YSCR_ABORT_CLOSE, "close" }, { YSCR_ABORT_ALT_F4, "alt_f4" },
                { YSCR_ABORT_QUIT, "quit" }, { YSCR_ABORT_REQUEST, "request" }, { YSCR_ABORT_PANIC, "panic" },
            };
            yjs_value* o = yjs_new(&a, YJS_OBJECT);
            yjs_value* why = yjs_new(&a, YJS_ARRAY);
            size_t k;
            for (k = 0; k < sizeof R / sizeof R[0]; k++)
                if (p->abort_reasons & R[k].bit) yjs_push(&a, why, yjs_new_stringz(&a, R[k].name));
            yjs_set(&a, o, "reasons", why);
            yjs_set(&a, o, "presses", yjs_new_int(&a, p->abort_presses));
            yjs_set(&a, o, "t_s", yjs_new_fixed(&a, p->abort_ns, 9));
            yjs_set(&a, o, "trial_index", p->abort_trial >= 0 ? yjs_new_int(&a, p->abort_trial) : yjs_new(&a, YJS_NULL));
            yjs_set(&a, o, "trials_written", yjs_new_int(&a, p->trials_done));
            if (yds_session_set(&p->ds, "aborted", o) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
        }
        yjs_arena_free(&a);
    }
    if (!p->args.sim) {
        /* then each tracker's close (its restore list), the ring's last
         * records and the texts still joining: rows written in place, as
         * the writer is closed. After session.json's end fields: a close
         * can take seconds (the connect's helper, 500 ms a restore), and a
         * process killed in it, or a drain that fails, then loses these
         * rows only, not devices_end with the file's SHA-256 */
        uint64_t lost = p->ring_lost;
        pl_xdev_close_eyes(p);
        if (pl_devices_drain(p) < 0 || pl_xdev_log_flush(p) < 0 || pl_events_flush(p, true) < 0) return -1;
        /* the texts that drain found lost, or that came late */
        if (pl_xdev_session_texts(p) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
        if (p->ring_lost != lost) {
            yjs_arena a;
            yjs_arena_init_heap(&a, 0);
            if (yds_session_set(&p->ds, "device_ring_lost", yjs_new_int(&a, (int64_t)p->ring_lost)) < 0) pl_fail(p, "session.json: %s", yds_error(&p->ds));
            yjs_arena_free(&a);
        }
    }
    if (p->trace_file) { fclose((FILE*)p->trace_file); p->trace_file = NULL; }
    if (yds_finish(&p->ds) < 0) { pl_fail(p, "the data set: %s", yds_error(&p->ds)); return -1; }
    return p->failed ? -1 : 0;
}

/* --test-draws: every leaf's trials and variables, written without a frame
 * (3.19 item 2): the tree walk, ytr_next() and ytr_update(1) for each
 * trial, and the row's variable cells. The C programs take the order, the
 * walk and the phases from this file, so both run one design. */
int pl_v2_draws(pl_player* p) {
    FILE* out;
    pl_row* r;
    int i, rc, n = 0;
    p->sp = 0;
    memset(&p->stack[0], 0, sizeof p->stack[0]);
    p->stack[0].children = p->def->timeline;
    p->stack[0].n_children = p->def->n_timeline;
    p->stack[0].n_rows = 1;
    p->stack[0].n_reps = 1;
    p->sp = 1;
    p->node_seeds = (pl_node_seed_rec*)pl_alloc(p, sizeof(pl_node_seed_rec) * (size_t)PL_SEED_LOG);
    r = (pl_row*)pl_alloc(p, sizeof(pl_row));
    if (!p->node_seeds || !r) return -1;
    p_row_cap = p->row_text_cap;
    r->text = (char*)pl_alloc(p, p->row_text_cap + 1);
    if (!r->text) return -1;
    out = fopen(p->args.draws_path, "w");
    if (!out) { pl_fail(p, "--test-draws '%s': cannot write it", p->args.draws_path); return -1; }
    fputs("node,index,trial_index", out);
    for (i = 0; i < p->n_cols; i++) if (p->csrc[i].source == CS_VAR) fprintf(out, ",%s", p->cols[i].name);
    fputs("\n", out);
    for (;;) {
        if (!p->leaf) {
            rc = pl_walk_next_leaf(p);
            if (rc < 0) { fclose(out); return -1; }
            if (rc == 0) break;
            if (rc == 2) { p->walk_frame_steps = 0; continue; }
        }
        rc = ytr_next(&p->trials, &p->ti);
        if (rc == YTR_DONE) { pl_leaf_close(p); continue; }
        if (rc < 0) { fclose(out); pl_fail(p, "node '%s': %s", p->leaf->node->path, ytr_error(&p->trials)); return -1; }
        p->tmpl = p->leaf->tmpl;
        p->track = p->ti.track >= 0 ? p->leaf->tracks[p->ti.track] : NULL;
        pl_env_trial(p);
        memset(r->cells, 0, sizeof r->cells);
        r->n_cells = 0;
        r->text_len = 0;
        r->trial_index = n;
        if (pl_row_fill(p, r) < 0) { fclose(out); return -1; }
        fprintf(out, "%s,%d,%d", p->leaf->node->path, p->ti.index, n);
        for (i = 0; i < p->n_cols; i++) {
            int c;
            if (p->csrc[i].source != CS_VAR) continue;
            fputc(',', out);
            for (c = 0; c < r->n_cells; c++)
                if (r->cells[c].col == i) {
                    if (r->cells[c].type == 3 && r->cells[c].s) {
                        /* an array cell has commas: quoted as CSV */
                        if (strchr(r->cells[c].s, ',')) fprintf(out, "\"%s\"", r->cells[c].s);
                        else fputs(r->cells[c].s, out);
                    } else if (r->cells[c].type == 4) fprintf(out, "%.9f", (double)r->cells[c].i / 1e9);
                    else if (r->cells[c].type == 1 || r->cells[c].type == 5) fprintf(out, "%lld", (long long)r->cells[c].i);
                    else if (r->cells[c].type == 2) fprintf(out, "%.17g", r->cells[c].d);
                }
        }
        fputc('\n', out);
        n++;
        if (ytr_update(&p->trials, 1, NULL) < 0) { fclose(out); pl_fail(p, "node '%s': %s", p->leaf->node->path, ytr_error(&p->trials)); return -1; }
    }
    fclose(out);
    printf("ysp_player: %d trials' draws written to %s\n", n, p->args.draws_path);
    return 0;
}
