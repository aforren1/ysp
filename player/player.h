/* player/player.h - the ysp player's internal interface.
 *
 * The player loads a pack, checks its definition (ysp/experiment.h) against
 * the pack and the rig, lowers it onto the ysp headers and runs it: in a
 * real window with the rig's devices, or on the simulated display (--sim).
 * docs/player.md describes what is built and the decisions lowering forced.
 *
 * The code is split so that one test can reach each part: eval.c (values),
 * host.c (the loader's checks that need the pack and the rig), lower.c (the
 * definition to desc structs and op tables), run.c (the tree, the trial
 * state, the data set, the frame), main.c (the command line). Everything
 * the frame path touches is sized and allocated at load.
 */
#ifndef YSP_PLAYER_H_INCLUDED
#define YSP_PLAYER_H_INCLUDED

/* yrsp_feed_screen() and yrsp_sdl_source() exist only when SDL's event
 * header comes before ysp/input.h and ysp/response.h */
#if !defined(YSCR_NO_SDL)
#include <SDL3/SDL_events.h>
#endif
#include "ysp/experiment.h"
#include "ysp/gfx.h"
#include "ysp/timeline.h"
#include "ysp/trials.h"
#include "ysp/stair.h"
#include "ysp/quest.h"
#include "ysp/aep.h"
#include "ysp/audio.h"
#include "ysp/response.h"
#include "ysp/rdk.h"
#include "ysp/rigfile.h"
#include "ysp/dataset.h"
#include "ysp/pack.h"
#include "ysp/sig.h"
/* again after ysp/device.h (through ysp/rigfile.h): the response rule's
 * helpers (ysp/response.h, RESPONSE TRIGGERS) */
#include "ysp/response.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PL_VERSION_STRING "0.30.1"
/* The newest format version this player lowers (2: format part 3, in
 * v2.c). session.json's format_version is the definition's. */
#define PL_FORMAT_VERSION 2

enum {
    PL_BASE_TRIAL     = 1,   /* the timeline base a trial runs on            */
    PL_FIRED_CAP      = 512,
    PL_MAX_PATH       = 2048,
    PL_ROW_TEXT       = 65536,
    PL_PENDING_ROWS   = 16,  /* trials can end faster than flips complete    */
    PL_MAX_FIELDS     = 64,
    PL_FRAME_RING     = 256, /* frame number to trial index, until its record */
    PL_REC_DELAY_CAP  = 64,  /* tests: flip records held back             */
    PL_ONSET_DELAY_MAX = 8,  /* tests: frames that --test-onset-delay takes */
    PL_MAX_DEPTH_STACK = 34,
    PL_MAX_TEXTURES   = 512,
    PL_EVENT_QUEUE    = 4096,
    PL_RDK_STEPS      = 64,    /* an RDK's step buffer (about 1 s at 60 Hz); a full
                              * one goes to its stream mid-trial, so a
                              * trial has no length limit                    */
    PL_SEED_LOG       = 65536, /* leaf runs whose seeds session.json lists;
                              * later ones are counted, and every seed
                              * re-derives from the session seed (D8)        */
    PL_MAX_CONTAINER_VISITS = 10000000, /* container starts a tree can make:
                              * each costs a walk step, 4096 a frame, so
                              * this is at most about 41 s of blank frames  */
    PL_MAX_TEXT       = 4096,  /* bytes of one value's text: ysp/table.h's
                              * longest field, so the files read back         */
    PL_WALK_PER_FRAME = 4096,  /* tree-walk steps before the frame goes on    */
    PL_OUT_PENDING    = 64,    /* a channel's codes between the fire and its
                              * device record (a real run)                  */
    PL_RULE_ARMS      = 8,     /* a channel's last rule arms: a rule's record
                              * goes to the arm its press falls in          */
    PL_DEV_RING       = 4096,  /* device records between two frames          */
    PL_DEV_DRAIN      = 256,   /* records read per drain call                */

    PL_WRITE_QUEUE    = 8192   /* writes the writer may lag behind: about a
                              * minute of frames and their events at 60 Hz  */
};
/* A row's rsp_flags bit, the player's own, in the bits ysp/response.h
 * leaves to its caller (15 to 31; YRSP_R_* keep 0 to 14): `after` was
 * built from a live result that named another response than the row's
 * final one. */
#define PL_RSP_AFTER_LIVE 0x8000u
/* An out row's flags bit, the player's own (ysp/device.h's YDEV_OUT_* end at
 * 0x0200): the record came after its trial's row was written, so that row
 * counted the code failed. */
#define PL_OUT_AFTER_ROW 0x4000u
/* An out row's flags bit, the player's own (ysp/dpx.h's own OUT flags end at
 * 0x0400): t_s is the device's time of the edge (a VPixx device's marker),
 * mapped to ysp_rt, and ticks its device ns; without it, t_s is the write's
 * start. */
#define PL_OUT_MARKED 0x2000u
/* The ring's record of an eye tracker's or a VPixx device's input event
 * (devices.c): source and kind 1, the role's index in aux, the yin_event
 * after its t in the payload. */
#define PL_SRC_INPUT YRT_SRC_USER
/* Which header opens a role's device (devices.c): none (ysp/device.h, or no
 * device), ysp/eye.h or ysp/dpx.h. */
enum { PL_X_NONE = 0, PL_X_EYE = 1, PL_X_DPX = 2 };
enum {
    PL_WAIT_FINAL_NS = 1000000000, /* the safety net of a response's wait for
                                    * the landing frame's flip record: every
                                    * record comes 1 to 2 frames after its
                                    * vblank on GLX_OML, so 1 s is 60 frames
                                    * past any record the screen delivers; it
                                    * fires only when records stop (docs/
                                    * player.md) */
    /* Spans of time. The first four are counted in frames at the display's
     * rate (pl_frames_of(); the lead-in in pl_lead_in()), each a whole
     * number of frames at 60 Hz, given beside it; the sound's lead stays a
     * time (pl_sound_ahead() in run.c) */
    PL_OUT_WAIT_NS = 500000000,     /* a row waits this long after its last
                                     * frame for its codes' device records,
                                     * then is written with the missing ones
                                     * as failed (30 frames at 60 Hz)        */
    PL_LEAD_IN_NS = 500000000,      /* a real run's blank frames before the
                                     * data set opens (30 at 60 Hz)          */
    PL_END_DRAIN_NS = 133333336,    /* the session's last flips that bring in
                                     * the last records (8 at 60 Hz)          */
    PL_RECORD_LAG_NS = 33333334,    /* a flip record comes this long after its
                                     * flip at most (2 frames at 60 Hz on
                                     * GLX_OML, docs/player.md)               */
    PL_SOUND_LEAD_NS = 40000000,    /* a sound's yau_play_at() this long ahead
                                     * of its onset at least: the shortest safe
                                     * lead docs/audio.md measured at the
                                     * defaults (WASAPI shared queue 2, ALSA
                                     * exclusive 480-frame periods)          */
    PL_SOUND_PLAYS = 128,           /* plays with no row yet: twice audio.h's
                                     * most voices                           */
    PL_WORK_BIN_NS = 100,           /* --measure's histogram: 100 ns bins */
    PL_WORK_BINS = 200000,          /* up to 20 ms; more goes in the last */
    PL_WRITER_PERIOD_NS = 2000000   /* the writer looks at its queue this often:
                                     * a row is on disk 2 ms after it is final */
};
/* pl_val.flags beyond the loader's: a trial seed (text is "x" and 16 hex digits,
 * the spelling of the trial_seed column); a session field that was not given
 * (text is empty, a number reads as 0). */
#define PL_VF_SEED   0x40u
#define PL_VF_ABSENT 0x80u
#define PL_MARK_END ((int32_t)0x7fffffff)  /* the internal end of a trial; not
                                            * a mark index, so no definition
                                            * name can collide with it */
/* Version 2's own marks (v2.c), above every mark index too: a flag step
 * (+ flag x 2 + value) and a recenter step (+ its index in the template's
 * list) act when they land. */
#define PL_MARK_FLAG     ((int32_t)0x7f000000)
#define PL_MARK_RECENTER ((int32_t)0x7e000000)
/* in a YTL_OP_WAIT's code, which the timeline does not read: the wait is a
 * step's stagger (v2_table_take()) */
#define PL_WAIT_STAGGER  1
/* in an event's user: no step of the definition, so it has no landing row */
#define PL_EV_OWN        1u

typedef struct pl_v2 pl_v2;          /* a template's version 2 runtime (v2.c) */
typedef struct pl_v2_row pl_v2_row;  /* a row's version 2 cells (v2.c)        */

typedef struct pl_player pl_player;

/* A device sink's gate into the screen's input bridge (devices.c): the
 * close shuts it before the screen goes, and waits for a push in progress
 * (pl_xdev_quiet()). */
typedef struct pl_gate { long off, busy; } pl_gate;
#define PL_GATE_WAIT_NS 1500000000LL   /* the close's wait for one gate */

/* --- values (2.2) ----------------------------------------------------- */

typedef struct pl_val {
    uint8_t  kind;      /* yexp_vkind: NONE, BOOL, NUMBER, STRING or ARRAY   */
    uint8_t  flags;     /* YEXP_VF_INT: i is exact; YEXP_VF_DURATION: i is ns */
    uint32_t n;         /* ARRAY: items                                      */
    double   num;
    int64_t  i;
    const char* str;
    const yexp_value* items;
} pl_val;

/* The variable environment of one evaluation. */
typedef struct pl_env {
    const yexp_node*     node;     /* the node in scope (a leaf during a trial) */
    const yexp_template* t;        /* the template during a trial; else NULL */
    const ytr_trials*    trials;   /* open during a trial; else NULL         */
    const ytr_trial_info* ti;      /* the current trial's; else NULL         */
    int      phase;                /* PL_PH_*: which built-ins are known     */
    const char* method;            /* during a track trial; else NULL        */
    double   level, estimate, contrast_shown;
    bool     have_shown;           /* a michelson stimulus is in the trial   */
    const char* response;          /* the response's choice key, or NULL     */
    int64_t  rt_ns;                /* YRSP_NO_TIME: none                     */
    bool     responded, correct, has_correct;
    const char* outcome;           /* "correct", "wrong", "timeout", or NULL */
    bool     key_answer_known;
    int      extreme;              /* the check at load: 0 off, 1 low, 2 high */
} pl_env;

enum { PL_PH_SESSION = 0, PL_PH_TRIAL = 1, PL_PH_AFTER = 2, PL_PH_ROW = 3 };

int  pl_eval(pl_player* p, const pl_env* env, const yexp_value* v, pl_val* out);
int  pl_eval_ns(pl_player* p, const pl_env* env, const yexp_value* v, int64_t* ns);
int  pl_eval_num(pl_player* p, const pl_env* env, const yexp_value* v, double* out);
int  pl_eval_int(pl_player* p, const pl_env* env, const yexp_value* v, int64_t* out);
int  pl_eval_bool(pl_player* p, const pl_env* env, const yexp_value* v, bool* out);
/* The value's text, as a lookup key or a data cell: a bool is true or false,
 * a number its canonical text. */
int  pl_val_text(const pl_val* v, char* buf, size_t cap);
int  pl_var(pl_player* p, const pl_env* env, const char* name, pl_val* out);
int  pl_eval_text(pl_player* p, const pl_env* env, const yexp_value* v, char* buf, size_t cap);

/* --- channels and stimuli --------------------------------------------- */

/* A property a step drives. */
typedef struct pl_chan {
    const yexp_stim* stim;
    const char* prop;           /* NULL: the visible channel                 */
    int  stim_index;            /* into pl_player.stim, by the template pass  */
} pl_chan;

/* A key of a stimulus that the player writes straight into a float or a
 * small integer field of ygfx_stim. */
typedef struct pl_write {
    const yexp_prop* prop;
    uint8_t  kind;              /* PL_W_* */
    uint8_t  width;             /* bytes of an enum or int field             */
    uint16_t offset;
    const yexp_value* value;
    float*   target;            /* a float field outside ygfx_stim: NULL or  */
} pl_write;

enum { PL_W_FLOAT, PL_W_ENUM, PL_W_ANCHOR, PL_W_COLOR, PL_W_SPECIAL };

typedef struct pl_stim {
    const yexp_stim* def;
    int   ch_visible;           /* -1: no step shows it; channel index       */
    ygfx_stim gs;               /* what ygfx_draw() draws                    */
    pl_write* writes; int n_writes;   /* variable keys, applied at trial start */
    /* text */
    ygfx_stim* text_runs; int max_runs; int n_runs;  /* this trial's runs     */
    ypak_text_style style;
    const yexp_value* text_value;
    float text_box[2];
    float color[3];
    /* rdk */
    yrdk_field field;
    ygfx_buf buf;
    float* xy;
    int rdk_count;
    bool rdk_moving;
    int64_t rdk_t0;
    uint64_t rdk_seed;
    yrdk_step* steps; int n_steps; int stream; int max_steps;
    int n_flushed;              /* this trial's steps already in the stream  */
    /* michelson */
    const yexp_value* michelson;
    bool  text_after;           /* its text depends on the response         */
    /* sound */
    yau_buf sound;
    yau_id sound_id;            /* the trial's first play whose onset landed, or 0 */
    float last_color[3];
} pl_stim;

/* A sound's play, from its yau_play_at() to its row. */
typedef struct pl_play {
    yau_id   id;
    pl_stim* s;
    int      trial;
    int      event;             /* its onset's event id, -1 once that fired */
    int64_t  due;               /* the onset's RT time                      */
    bool     canceled;
} pl_play;

/* --- methods (2.8) ---------------------------------------------------- */

typedef struct pl_method {
    const yexp_method* def;
    yst_stair* stair;
    yqst_quest* quest;
    yaep_gp* aep;
    double (*next_level)(struct pl_method* m);
    int (*update)(struct pl_method* m, double value, int correct);
    double (*estimate)(struct pl_method* m);
    double (*done)(struct pl_method* m);
    bool log_domain;        /* method_value is floored before its log       */
    double aep_x[8];
} pl_method;

/* --- templates --------------------------------------------------------- */

typedef struct pl_marks {
    const char** names; int n, cap;
} pl_marks;

typedef struct pl_tmpl {
    const yexp_template* def;
    yrsp_collector* collector;  /* NULL: no response                         */
    int   n_choices;
    const char** choice_keys;
    uint32_t* choice_codes;     /* response.trigger's per-choice code        */
    int   from_ch;              /* the visible channel of `from`, or -1       */
    int   role;                 /* the response role, into pl_player.roles    */
    int   from_sound;
    ytl_op* ops;  int ops_cap;  /* big enough for events + after + the rest  */
    /* record list */
    int*  record_stims; int n_record;
    bool* stim_used;            /* the stimuli this template shows or changes */
    pl_v2* v2;                  /* format 2's states, graph and forms; NULL:
                                 * the version 1 path                        */
} pl_tmpl;

/* A role of the definition (2.9) and what it is bound to. In --sim no role
 * has a device: the participant and the sink stand in. */
typedef struct pl_xdev pl_xdev;

/* A slot of the writer's side buffer (pl_wjob, below): the longest text
 * row of events.csv, with its NUL. */
enum { PL_WQ_ROW_BYTES = 296 };

/* A box's TEXT records (ysp/device.h) joined into one events.csv row
 * (devices.c): device.h cuts a text into numbered records
 * of 36 minus the word's length characters, and a key can be 300. */
typedef struct pl_dev_text {
    char    text[PL_WQ_ROW_BYTES];
    size_t  n;                 /* bytes in text; 0: no text joining          */
    size_t  what;              /* the length of its "<what> "                */
    int64_t t_ns;              /* its first record's time                    */
    int     trial;
    bool    cut;               /* longer than text: cut                      */
    bool    lossy;             /* a record of it is missing                  */
    bool    after_gap;         /* whole texts before it are missing          */
    uint8_t no;                /* its number (ysp/device.h, YDEV_TEXT_NO)    */
    uint8_t piece;             /* its last record's index (YDEV_TEXT_PIECE)  */
    /* the role's texts so far: numbers are consecutive per instance */
    bool    seen;              /* a text came                                */
    uint8_t next_no;           /* the number the next text should have       */
    uint32_t texts_lost;       /* numbers skipped: devices_end texts_lost    */
} pl_dev_text;

/* device_text rows' flags: CUT longer than the row's slot, LOSS a
 * record of this text missing, BEFORE whole texts of the role before this
 * one missing (this text is whole unless LOSS is set too) */
enum { PL_DEV_TEXT_CUT = 1, PL_DEV_TEXT_LOSS = 2, PL_DEV_TEXT_BEFORE = 4 };

typedef struct pl_role {
    const yexp_role* def;
    const yrig_role* rig;      /* the rig's binding, or NULL                   */
    bool        keyboard;      /* an input role that lists "keyboard" and that
                                * the rig binds to no device (a real run)     */
    int         trigger;       /* its trigger channel; -1 for an input role   */
    ydev_device* dev;          /* open in a real run when the rig binds it    */
    ydev_rule*  rule;          /* an input device's response rule (2.6)      */
    int         rule_out;      /* the rule's output: a trigger channel        */
    yin_source  source;        /* its events' tier and bounds                 */
    bool        below;         /* its tier is worse than its min_tier          */
    int         tier;          /* the rig's tier for it (pl_roles_tier())      */
    pl_xdev*    x;             /* an eye tracker or a VPixx device (devices.c) */
    uint32_t    device;        /* its events' device and its records' aux: the
                                * index in dev_roles; 0 without a device     */
    int         stream;        /* an eye role's samples (devices.c); -1 none  */
    int         clock_stream;  /* an eye role's CLOCKS records (devices.c);
                                * -1 none                                     */
    /* the clock stream's name: pl_check() keeps a pointer to each stream's
     * name for the later names' checks, so it outlives pl_xdev_streams() */
    char        clock_name[YDS_MAX_NAME + 8];
    pl_dev_text dev_text;      /* a box's TEXT records (devices.c)          */
} pl_role;

/* A code a trigger channel fired, until the device's record of the write
 * (a real run): records of one channel come in fire order. */
typedef struct pl_out_fire { int trial; uint32_t code; int64_t deadline; } pl_out_fire;
/* A rule's window opened (a real run): its records go to the trial whose
 * arm their press follows. */
typedef struct pl_rule_arm { int trial; int64_t from; } pl_rule_arm;

/* --- the tree ---------------------------------------------------------- */

typedef struct pl_table_ref {
    const char* name;
    ytb_table*  table;
    void*       arena;
} pl_table_ref;

/* A leaf's prepared desc. */
typedef struct pl_leaf {
    const yexp_node* node;
    pl_tmpl*  tmpl;
    ytr_desc  desc;              /* from ytr_rules(), seed and rng set per run */
    const ytb_table* table;
    void*     arena;
    size_t    arena_size;
    int       n_tracks;
    pl_method* tracks[YTR_MAX_TRACKS];
    int       n_vars;
    const yexp_rule_var* rule_vars;
    const char* var_names[YTR_MAX_VARS];
} pl_leaf;

typedef struct pl_stack {
    const yexp_node* node;
    const yexp_node* children;   /* the array being walked                  */
    int n_children, child;
    int rep, n_reps;
    int row, n_rows;             /* a container's rows; 1 with no table     */
    const ytb_table* table;
    int iteration;               /* of this node within its parent's run    */
    int child_iters[256];        /* starts so far of each child, for D8     */
    int loop_pass;
    int n_correct, n_counted;    /* loop's accuracy over this iteration      */
    bool active;                 /* skipped by if/unless                     */
    bool opened;
} pl_stack;

/* --- data rows ---------------------------------------------------------- */

enum { PL_COL_FIXED, PL_COL_SET };

typedef struct pl_col {
    char     name[YTB_MAX_NAME + 1];
    int      type;       /* ytr_col_type                                     */
    int      idx;        /* in the writer                                    */
} pl_col;

/* One recorded stimulus over a trial (D10): first onset, last offset, and
 * frames, tier, drops and flags over every frame it was shown. */
typedef struct pl_stim_stats {
    int     stim;
    int64_t onset_frame, offset_frame;
    int64_t onset_ns, offset_ns, residual_ns;
    int     frames;
    int     tier;       /* worst */
    int     dropped;
    int     flags;
} pl_stim_stats;

typedef struct pl_out_stats {
    int      n, failed;
    int64_t  lag_max;
    int      owed;      /* a real run: codes asked for whose device record
                         * has not come; a row waits for them (a bound) */
} pl_out_stats;

typedef struct pl_row {
    bool    used, final;
    bool    last_in;         /* its last frame's flip record has come     */
    int     trial_index;
    int64_t first_frame, last_frame;
    int     tier_worst, frames_dropped;
    int     flip_flags;
    pl_stim_stats* stats;     /* one per recorded stimulus of the template */
    int     n_stats;
    pl_out_stats* out;
    bool    ended, write_row;
    int64_t elapsed_ns;
    /* the row's values; written when its frames' records are in */
    struct { int col; int type; int64_t i; double d; const char* s; } cells[YTR_DATA_MAX_COLS];
    int     n_cells;
    char*   text;            /* row_text_cap bytes, sized at load           */
    size_t  text_len;
    yrsp_result res;
    bool    has_res;
    pl_v2_row* v2;           /* version 2's cells known at the flush        */
    int     queued;          /* handed to the writer and not yet written:
                              * the slot is not free (read and written
                              * atomically: the writer thread clears it) */
} pl_row;

/* A write for the data set's writer (pl_wq_*, run.c): a real run's frame
 * thread never calls write() itself, because on ext4 one append blocked a
 * frame for 18 ms while the kernel wrote the file back (docs/player.md). */
enum { PL_WJ_FRAME = 1, PL_WJ_EVENT, PL_WJ_STREAM, PL_WJ_ROW, PL_WJ_ROWBUF, PL_WJ_EVENT_TEXT };
/* A version 2 trace row (v2.c) is too wide for the job: it waits in the
 * queue's side buffer (pl_player.wq_rows), in its job's slot, so the job
 * stays 160 bytes and the side buffer exists only for a session with traces
 * or eye roles. An eye tracker's TEXT row (PL_WJ_EVENT_TEXT) keeps its text
 * there too, and so does a box's: the frame thread's copy is
 * reused before the writer runs. PL_WQ_ROW_BYTES is a slot's size. */
typedef struct pl_rdk_step_row { int trial_index, update; int64_t t_ns; double coherence, direction, speed; } pl_rdk_step_row;
typedef struct pl_wjob {
    int type;
    int id;                  /* STREAM: the stream; ROW: the row's slot   */
    union { yds_frame frame; yds_event event; pl_rdk_step_row step; } u;
} pl_wjob;

/* --- arguments ---------------------------------------------------------- */

typedef struct pl_field_arg { const char* name, *value; } pl_field_arg;

typedef struct pl_args {
    const char* pack_path;
    const char* out_dir;
    bool  sim;
    bool  have_seed;
    uint64_t seed;
    const char* rig_path;
    const char* cal_path;
    int   n_fields;
    pl_field_arg fields[PL_MAX_FIELDS];
    const char* participant;   /* "correct" (default), "silent", "p=0.8" or
                                * "script:FILE"                               */
    double rt_s;               /* the participant's RT; default 0.3 s        */
    int   max_trials;          /* a budget for the fuzz target; 0: none      */
    int64_t max_seconds;       /* virtual seconds before giving up; default 2 days */
    bool  quiet;
    bool  measure;             /* real-clock cost of each frame's work      */
    bool  windowed;            /* a real run in a window (development)      */
    const char* allow_below;   /* ROLE[,ROLE...]: these roles start below
                                * their min_tier; NULL: none                */
    int64_t record_late_ns;    /* tests (--sim): every flip record's onset this much late */
    int record_delay;          /* tests (--sim): records handed on this many frames late */
    int onset_delay;           /* tests (--sim): and to the response's collector */
    int64_t poll_lead_ns;      /* tests (--sim): a frame's input poll comes this long before its onset */
    int live_cap;              /* tests (a real run): raw mouse samples one poll holds; 0 the default */
    int eye_mouse_hz;          /* tests (a real run): the mouse emulation's
                                * rate, 1 to 2000; 0 its default (1000)    */
    int64_t eye_split_ns;      /* tests (a real run): gaze stamps this much
                                * early, and a poll's last right eye goes to
                                * the next poll; 0: off                     */
    int64_t plan_early_ns;     /* tests: a response's plan onset this much
                                * before the timeline's (--sim)             */
    int   lose_code;           /* tests: the screen never writes the Nth code
                                * at a flip (1 = the first); 0: none        */
    int   hang_trial;          /* tests: the frame loop stops in session
                                * trial hang_trial - 1 (the panic watchdog's
                                * case); 0: never                          */
    int64_t stall_ns;          /* tests (a real run): the frame loop sleeps
                                * this long once, in the first trial       */
    const char* trace_path;    /* a test's view of every channel per frame  */
    int   rdk_buffer;          /* tests: an RDK's step buffer, to make it
                                * flush often; 0 is PL_RDK_STEPS             */
    const char* def_text;      /* the fuzz target: use these bytes for the
                                * experiment entry, keeping the pack's tables */
    size_t def_len;
    /* version 2, --sim: the scripted participant of signal roles */
    const char* samples_path;  /* t_s,role,x,y: device counts per sample    */
    int   n_gains;
    pl_field_arg gains[16];    /* --sim-gain ROLE=UNITS: the --sim adapter's
                                * scale per count (G18 has no rig block)     */
    const char* draws_path;    /* tests: every leaf's trials and variables,
                                * written without running (--test-draws)    */
    bool  profile;             /* --profile: the trace ring's zones to
                                * DIR/profile.csv (a YSP_TRACE_RING build)  */
    int64_t sim_period_ns;     /* --sim-hz: the simulated display's period;
                                * 0 is screen.h's default (60 Hz)           */
    int   n_lates;
    pl_field_arg lates[16];    /* tests (--sim): --test-sample-late ROLE=S,
                                * a role's samples reach the player S
                                * seconds after their time                  */
    int   n_bounds;
    pl_field_arg bounds[16];   /* tests (--sim): --test-sample-bound ROLE=S,
                                * the lateness bound the player waits for
                                * (default: the role's --test-sample-late),
                                * so a report can come later than its bound */
    bool  feed_each;           /* tests (--sim): --test-feed-each, each sample
                                * in its own ysig_feed() and its hits taken
                                * before the next (3.11 rule 4's reading), not
                                * a poll's in one ysig_feed_n()             */
} pl_args;

typedef struct pl_script_row { int trial; char* resp; bool silent; double rt_s, hold_s; } pl_script_row;

typedef struct pl_node_seed_rec { const char* path; int iteration; uint64_t seed; } pl_node_seed_rec;

typedef struct pl_csrc pl_csrc;

/* --- the check (lower.c): the load without side effects ------------------- */

/* pl_check()'s answer: the definition loaded and lowered, the loader refused
 * it (tier 1), or the player refused it after the loader (tier 2). */
enum { PL_CHECK_OK = 0, PL_CHECK_DEFINITION = 1, PL_CHECK_REFUSED = 2 };
/* The object a refusal names, for a link to it. */
enum { PL_OBJ_NONE = 0, PL_OBJ_NODE, PL_OBJ_STIMULUS, PL_OBJ_TEMPLATE, PL_OBJ_METHOD, PL_OBJ_SIGNAL_ROLE, PL_OBJ_FIELD };
/* What a real run asks of the rig or the session (tier 3). The check goes
 * on with a stand-in for each (docs/player.md, "Reference: pl_check()"). */
enum {
    PL_NEED_FIELD = 1,      /* a required session field: --field NAME=VALUE  */
    PL_NEED_CALIBRATION,    /* display.calibration "required"                */
    PL_NEED_VIEW,           /* display.units deg (value 1) or cm (2): a view;
                             * 3: px, and the signal role (name), in
                             * workspace_cm, drives a cursor                 */
    PL_NEED_DISPLAY_TIER,   /* display.min_tier (value)                      */
    PL_NEED_DEVICE,         /* a required role that the keyboard cannot take:
                             * a device in the rig profile (value: direction) */
    PL_NEED_ROLE_TIER,      /* a role's min_tier (value)                     */
    PL_NEED_SIGNAL,         /* a signal role: its adapter in the rig profile
                             * (value 1: required)                          */
    PL_NEED_SIM_GAIN        /* a relative signal role: --sim needs --sim-gain
                             * or the rig's signal                          */
};

typedef struct pl_need {
    int         kind;       /* PL_NEED_*                                     */
    const char* name;       /* the field or role; NULL for the display's own */
    int         value;      /* by kind, above; FIELD: 1 text, 0 integer       */
} pl_need;

typedef struct pl_check_desc {
    ypak_desc   pack;       /* data and size, or a reader; a path is mapped
                             * read-only                                     */
    const char* def_text;   /* the definition; NULL: the pack's experiment   */
    size_t      def_len;
    uint64_t    seed;       /* the session seed (D8)                          */
    const ycol_cal* cal;    /* the stand-in for a required calibration; NULL:
                             * pl_check_nominal_cal()'s, made on each call   */
} pl_check_desc;

/* Every pointer stays valid until pl_close(). */
typedef struct pl_check_result {
    int                status;      /* PL_CHECK_*                            */
    const yexp_report* report;      /* tier 1: yexp_load()'s diagnostics,
                                     * errors and warnings; NULL when the
                                     * loader did not run                   */
    const char*        message;     /* tier 2: the refusal; "" with none     */
    int                object;      /* PL_OBJ_*: what the refusal names      */
    const char*        object_name; /* a node's path, or the object's name   */
    const pl_need*     needs;       /* tier 3, in the order the load met them */
    int                n_needs;
} pl_check_result;

/* --- the player --------------------------------------------------------- */

struct pl_player {
    pl_args   args;
    uint64_t  seed;
    uint64_t  participant_rng;
    char      error[1024];
    int       failed;
    bool      bad_arg;   /* the failure is a bad argument: exit 2 (main.c) */
    void*     blocks;
    int       c_tables;
    bool      channels_assigned;
    float**   chan_src;
    ytr_desc  extreme_desc;
    int64_t   participant;
    ygfx_tex  tex[PL_MAX_TEXTURES];
    const char* tex_names[PL_MAX_TEXTURES];
    int       n_tex;
    const yexp_node** def_leaves;
    ypak_runs runs;
    bool      runs_open;
    ygfx_cset* csets;
    int*      col_family;
    pl_csrc*  csrc;
    pl_node_seed_rec* node_seeds;
    int       n_node_seeds;
    int       leaf_iter, leaf_loop_pass, leaf_n_correct, leaf_n_counted, iter_counter;
    int       leaf_pass_trials;  /* trials this loop pass of the leaf gave    */
    int       leaf_requeues;     /* requeues since the leaf opened           */
    char*     key_answer;      /* max_text + 1 bytes, sized at load          */
    size_t    max_text;        /* the longest value text the session can make */
    char*     text_buf;        /* max_text + 1: a cell, a lookup's key        */
    char*     runs_key;        /* a glyph-run block's key                     */
    size_t    row_text_cap;    /* bytes of a row's text arena                 */
    long long n_seeds_unlogged; /* leaf runs past PL_SEED_LOG               */
    pl_stim_stats* stat_pool[PL_PENDING_ROWS];
    pl_out_stats*  out_pool[PL_PENDING_ROWS];
    pl_stim_stats* stats_now;
    pl_out_stats*  out_now;
    int       pool_stats;
    uint8_t*  frame_vis;      /* PL_FRAME_RING x pool_stats: was record k shown on that frame */
    float*    chan_base;      /* a literal key's value: every trial starts from it */
    bool*     chan_dyn;       /* the key holds a variable: read it per trial      */
    int64_t   ops_latest;     /* the latest time pl_build_ops() scheduled         */
    bool      ops_entry;      /* the table of a state left as it starts (v2.c,
                               * v2_entry_steps()): no tween that takes time */
    int64_t   ops_origin;     /* what at_s counts from: a version 2 state's entry
                               * (3.11 rule 6), else the trial's start (0)      */
    int       walk_steps, walk_frame_steps;
    void*     trace_file;
    int       now_tier, now_dropped, now_flags;
    bool      pending_stop;
    bool      release_due;
    yrsp_collector* release_to;
    yrsp_input release_ev;
    int       n_leaves_tmp;

    /* the pack and the definition */
    ypak_pack pack;
    bool      pack_open;
    yjs_arena arena;
    bool      arena_open;
    yexp_def* def;
    yexp_report report;
    const char* canon; size_t canon_n;
    char      experiment_id[65], stored_id[65];
    char      pack_id[72];
    int       n_field_values;
    pl_val*   field_values;

    /* the rig and the color path */
    yrig_profile* rig;
    bool      have_rig;
    char      rig_hash[65];
    char      rig_path[PL_MAX_PATH];   /* the profile's file ("" without one) */
    int64_t   onset_offset_ns; /* the rig's display.onset_offset_s, given to the
                                * screen: 0 without a profile that sets it  */
    ycol_cal  cal;
    bool      have_cal;
    ycol_ctx  cx;
    ycol_shown gray_sh;

    /* the screen */
    yscr_screen scr;
    bool        scr_open;
    ygfx_gfx    gfx;
    bool        gfx_open;
    yscr_caps   caps;
    yau_audio   audio;
    bool        audio_open;
    pl_play     plays[PL_SOUND_PLAYS];
    int         n_plays;
    yrt_ring    ring;   /* device records (a real run) */
    unsigned char* ring_mem;
    bool        ring_open;
    yrt_event*  dev_recs;          /* PL_DEV_DRAIN, for the drain        */
    uint64_t    ring_lost;         /* records the full ring refused      */
    bool        devices_end_set;   /* pl_run()'s end wrote devices_end   */
    ygfx_file_cache pcache;        /* compiled programs (a real run)     */
    ygfx_view   view;              /* deg: from the mode the screen got  */

    /* roles (2.9), in the definition's order */
    pl_role*    roles;
    ydev_roles  dev_roles;         /* ysp/device.h's role table          */
    pl_out_fire* out_fires;        /* 2 x PL_OUT_PENDING per trigger channel:
                                    * the flips' codes, then the frame
                                    * loop's (a response's on a keyboard role) */
    int*        out_head;          /* per queue: the next record's fire   */
    int*        out_tail;
    pl_rule_arm rule_arms[YSCR_MAX_TRIGGERS][PL_RULE_ARMS];   /* per output channel */
    int         n_rule_arms[YSCR_MAX_TRIGGERS];
    int         n_flip_codes;      /* codes at a flip so far (--test-lose-code) */
    yrsp_collector* collectors;    /* one per template with a response, in
                                    * one array: every one hears every input */
    int         n_collectors;

    /* the abort (ysp/screen.h, ABORT): the operator stopped the session */
    bool        aborted;
    uint32_t    abort_reasons;
    int         abort_presses;
    int64_t     abort_ns;
    int         abort_trial;       /* the trial that was running, or -1  */
    char        panic_path[PL_MAX_PATH];   /* DIR/panic.json             */

    /* the data set's writer (a real run; --sim writes in place) */
    yrt_worker  writer;
    bool        writer_open;
    pl_wjob*    wq;                /* PL_WRITE_QUEUE                     */
    unsigned char* wq_rows;        /* PL_WRITE_QUEUE x PL_WQ_ROW_BYTES, or NULL */
    int         wq_head, wq_tail;  /* the writer's, the frame thread's;
                                    * read across threads atomically     */
    int         wq_stop;           /* the writer's job runs once more    */
    int         wfail;             /* the writer failed: werror says why */
    char        werror[512];

    /* channels: one per stimulus visibility and per driven property */
    ytl_timeline tl;
    ytl_desc   tl_desc;
    float*     tl_initial;
    ytl_event* tl_events;
    ytl_key*   tl_keys;
    int        n_channels;
    pl_chan*   channels;
    ygfx_bind* binds; int n_binds;
    ytl_event* peek;
    ytl_event* fired;
    int        fired_cap;
    pl_marks   marks;

    /* stimuli (sorted by name, as in the definition) */
    pl_stim*  stims; int n_stims;
    int*      draw_order;

    /* trigger roles, in the order of the role names (2.9) */
    int       n_triggers;
    const yexp_role** trigger_roles;
    volatile int trigger_fired;  /* the worker's count; a check at the end  */

    pl_method* methods; int n_methods;
    pl_tmpl*   tmpls; int n_tmpls;
    pl_table_ref* tables; int n_tables;
    pl_leaf*   leaves; int n_leaves;

    /* the tree walk */
    pl_stack  stack[PL_MAX_DEPTH_STACK];
    int       sp;
    bool      walk_done;
    ytr_trials trials;
    bool      trials_open;
    pl_leaf*  leaf;
    uint64_t  leaf_rng;

    /* the data set */
    yds_dataset ds;
    bool        ds_open;
    pl_col*   cols; int n_cols;
    ytr_col*  ytr_cols;
    pl_row    rows[PL_PENDING_ROWS];
    int       row_head, row_tail;
    int       frame_trial[PL_FRAME_RING];
    int       last_outcome_val; /* tests: the last trial's ytr_update() value */
    yscr_record rec_q[PL_REC_DELAY_CAP];   /* tests: held records (--test-record-*) */
    yscr_record od_q[PL_ONSET_DELAY_MAX + 1];  /* tests: the last frames' (--test-onset-delay) */
    int       rec_head, rec_n;
    yds_event* events; int n_events;
    int64_t   t0_session;   /* the first frame's onset, for time_elapsed_s */

    /* the trial */
    pl_env    env;
    pl_tmpl*  tmpl;
    ytr_trial_info ti;
    ytl_seq   q;
    int       global_trial;     /* over the whole session; joins the tables */
    bool      in_trial, responding, after_built;
    int64_t   events_end;       /* base time after the events table         */
    int64_t   trial_first_frame;
    int       cur_row;          /* index into rows[]                        */
    bool      from_landed;
    int64_t   from_frame;
    int64_t   trial_start_onset;
    yscr_frame held_frame;     /* the end frame of a trial that waits for the
                                * next poll (v2_hold_start()), and the
                                * frame whose poll it took */
    int64_t   held_poll;
    pl_method* track;
    yrsp_result live_res;       /* the result `after` was built from        */
    bool      have_live;
    /* the participant */
    bool      press_planned;
    bool      press_pending;
    int64_t   press_at, release_at;
    int       press_choice;
    double    press_rt;
    double    press_hold;
    bool      silent;
    pl_script_row* script; int n_script;
    int       script_k;       /* the script row of the planned press, -1 none */
    int64_t   press_onset;    /* the onset the trial's presses count from     */
    int       trials_done;
    /* measured frame work: real ns, no clock read on the frame path when
     * measure is false */
    bool      measure;
    int64_t   work_max_ns, work_trial_max_ns, work_n, work_over_16ms;
    int64_t   work_max_frame;
    int64_t   work_over_period;   /* frames whose work took more than a period */
    int       out_wait_frames;    /* PL_OUT_WAIT_NS, PL_END_DRAIN_NS and   */
    int       end_frames;         /* PL_RECORD_LAG_NS in frames of the     */
    int       rec_lag_frames;     /* display's period (pl_frames_of())     */
    uint32_t* work_hist;          /* per-frame work in PL_WORK_BIN_NS bins     */
    int64_t   work_input_max_ns, work_input_max_frame;   /* a real run's input: SDL's pump */
    /* --sim writes in place on the frame thread, where a real run queues
     * the write to its writer thread: under --measure that time is kept
     * out of the frame work (an ext4 write-back held one for 17 ms) */
    int64_t   work_wr_ns;                                /* in-place writes so far */
    int64_t   work_wr_max_ns, work_wr_max_frame;         /* the most in one frame */
    /* version 2 (v2.c) */
    struct pl_v2_session* v2s;
    /* --profile */
    yrt_ring  profile_ring;
    void*     profile_mem;
    yrt_event* profile_buf;
    void*     profile_file;
    /* pl_check() */
    /* eye trackers and VPixx devices (devices.c) */
    bool      xdev_feeds;     /* a role's family takes the screen's mouse  */
    bool      xdev_ending;    /* the session's end: no recording restarts  */
    const void* test_eyelink_fns;        /* tests: a yeye_eyelink_fns table   */
    bool    (*test_dpx_fill)(void* lib); /* tests: fills a ydpx_lib with a fake
                                          * and calls ydpx_lib_init()         */
    bool      checking;       /* stand-ins for the rig, the session, the
                               * screen and the audio device; no stderr     */
    bool      pack_reader;    /* entries come whole through a cursor       */
    bool      stalled;        /* --test-stall ran                          */
    pl_gate   dev_gate;       /* the boxes' sink (pl_xdev_quiet())         */
    const ycol_cal* check_cal; /* pl_check_desc.cal                        */
    pl_need*  needs; int n_needs, c_needs;
    int       at_obj;         /* the object the load is at (PL_OBJ_*)      */
    const char* at_name;
    int       fail_obj;       /* at_obj and at_name at the first pl_fail() */
    const char* fail_name;
    const char** check_streams; /* the streams named so far, for          */
    int       n_check_streams;    /* yds_stream_check()                     */
    ytr_data* check_scratch;  /* the column checks' writer, which discards */
};

/* --- load (lower.c) ------------------------------------------------------ */

int  pl_load(pl_player* p, const pl_args* a);
/* The load of pl_load() as --sim does it, with no side effects outside
 * memory: no file is written or read but the pack (and its path), no rig
 * profile, device, window, GL, audio device, thread or clock change. Returns
 * r->status. Call pl_close() after reading r, before p's next pl_check(). */
int  pl_check(pl_player* p, const pl_check_desc* d, pl_check_result* r);
/* pl_check()'s stand-in calibration, player_make_rig's nominal one. Making
 * it is most of a check's time (docs/player.md, "Reference: pl_check()"):
 * a caller that checks often makes it once and gives it in d->cal. 0, or < 0. */
int  pl_check_nominal_cal(ycol_cal* out);
void pl_close(pl_player* p);
void pl_fail(pl_player* p, const char* fmt, ...);
/* The object a refusal from here on names (PL_OBJ_NONE: none). */
void pl_at(pl_player* p, int obj, const char* name);
/* A gfx on ysp/gfx.h's null backend, with no screen and no GL (impl.c). */
bool pl_gfx_open_null(ygfx_gfx* g, ygfx_desc* d);
void* pl_alloc(pl_player* p, size_t n);
/* A span of time in whole frames of the display's period, rounded up. */
int pl_frames_of(const pl_player* p, int64_t ns);
const ytb_table* pl_table_get(pl_player* p, const char* name);
pl_stim* pl_stim_by_name(pl_player* p, const char* name);
/* The channel of a stimulus's property, or of its visibility when prop is
 * NULL; -1 when no step drives it. */
int  pl_channel(pl_player* p, const char* stim, const char* prop);
int  pl_chan_add(pl_player* p, const char* stim, const char* prop);
void pl_chan_steps(pl_player* p, const yexp_step* st, int n);
int  pl_trigger_channel(pl_player* p, const char* role);
/* The role of the definition by name, or NULL. */
pl_role* pl_role_get(pl_player* p, const char* name);
/* The node's seed by D8 for its path and the iterations of the node's chain;
 * iters[k] is node k of the chain's iteration, k = 0 the outermost. */
uint64_t pl_node_seed(uint64_t session_seed, const char* path, const int* iters, int n);

/* Op tables (lower.c): the ops of steps[0..n), filled from env. Returns the
 * count written, < 0 on an error. cursor (the base time at the start) moves
 * to the end time of what was emitted. ops has room for pl_ops_bound(). */
int  pl_build_ops(pl_player* p, const yexp_step* steps, int n, ytl_op* ops, int cap, int64_t* cursor);
int  pl_ops_bound(const yexp_step* steps, int n);
int  pl_mark_index(pl_player* p, const char* name);

/* The host for yexp_load() (host.c). */
void pl_host_init(pl_player* p, yexp_host* h);

/* --- format version 2 (v2.c) --------------------------------------------- */

/* Load: the steps' channels (from pl_channels_assign()), then the graphs,
 * the forms' binds and the samples after the stimuli and the timeline. */
int  pl_v2_channels(pl_player* p);
int  pl_v2_load(pl_player* p);
void pl_v2_close(pl_player* p);
int  pl_v2_ops_bound(const yexp_template* t);
int  pl_v2_waiting(const pl_player* p);   /* events that states can leave waiting */
/* A leaf's run: its `uniform` draws (D29). */
int  pl_v2_leaf_open(pl_player* p, uint64_t leaf_seed);
/* A walk2d or uniform variable's value, or 0 when name is none of them. */
int  pl_v2_var(pl_player* p, const pl_env* e, const char* name, pl_val* out);
/* A template's flag by name: 1 and *out, or 0. */
int  pl_v2_flag(pl_player* p, const char* name, bool* out);
/* Version 2's row cells, before the frame path. */
int  pl_v2_rows(pl_player* p);
/* A template's runtime-state steps: the count (k -1), or state k's. */
int  pl_v2_rs_steps(pl_player* p, int ti, int k, const yexp_step** st, int* n);
/* The trial: its start, each frame's parts, its end and its row. */
int  pl_v2_trial_start(pl_player* p, const yscr_frame* f);
int  pl_v2_frame_input(pl_player* p, const yscr_frame* f);
int  pl_v2_frame_eval(pl_player* p, const yscr_frame* f);
int  pl_v2_on_mark(pl_player* p, const ytl_event* e);
int  pl_v2_trial_end(pl_player* p, const yscr_frame* f, int choice, int* outcome_val, bool* requeue);
int  pl_v2_row_fill(pl_player* p, pl_row* r);
int  pl_v2_column(pl_player* p, pl_row* r, int col, const yexp_value* f, pl_val* out, bool* deferred);
const char* pl_v2_rsp_role(pl_player* p, const yrsp_result* res);
int  pl_v2_trial_rows(pl_player* p);
int  pl_v2_barrier_wait(pl_player* p);
/* G18: a real run's signal roles from the rig profile (v2.c). polls: the
 * frame polls the screen once (pl_v2_poll_screen()) and feeds its inputs
 * to the collectors later (pl_v2_feed_keys()); bind_wait: 1 while a role
 * waits for a click, so no trial starts; sigrole_check: the host's
 * sigrole() */
bool pl_v2_polls(const pl_player* p);
#if !defined(YSCR_NO_SDL)
int  pl_v2_poll_screen(pl_player* p, const yscr_frame* f);
#endif
void pl_v2_feed_keys(pl_player* p);
int  pl_v2_bind_wait(pl_player* p);
int  pl_v2_sigrole_check(pl_player* p, const yexp_sigrole* r, char* msg, size_t cap);
/* A cursor that a role in workspace_cm drives, and that role (format 3.4):
 * it needs the rig's view; NULL for none */
const char* pl_v2_cm_cursor(const pl_player* p, const char** role);
/* The rig's eye signals against the definition's device roles,
 * before a device or the screen opens; whether an eye signal reads the
 * device role (its tracker sends gaze events, devices.c) */
int  pl_v2_eye_roles(pl_player* p);
bool pl_v2_gaze_wanted(const pl_player* p, const char* role);
int  pl_v2_response(pl_player* p, const yrsp_result* r, const yscr_frame* f);
void pl_v2_on_onset(pl_player* p, const ytl_event* e, int stim);
void pl_v2_landed(pl_player* p, const ytl_event* e, int stim);
void pl_stim_landed(pl_player* p, const ytl_event* e, const yexp_stim* s);
int  pl_response_over(pl_player* p, yrsp_result* r);
int  pl_response_end(pl_player* p, const yscr_frame* f);
int  pl_response_due(pl_player* p, const yscr_frame* f, int64_t now);
int  pl_play_cancel(pl_player* p, bool all);
bool pl_v2_lost_due(pl_player* p, const yscr_frame* f);
int  pl_v2_lost_press(pl_player* p, const yscr_frame* f);
int64_t pl_v2_lost_frame(const pl_player* p);
bool pl_v2_lost_waits(const pl_player* p);
bool pl_v2_lost_past(const pl_player* p, int64_t onset);
int  pl_v2_lost_early(const pl_player* p);
int  pl_v2_step_ops(pl_player* p, const yexp_step* s, ytl_op* ops, int c, int cap);
int  pl_v2_clear_ops(pl_player* p, const char* stim, const char* prop, ytl_op* ops, int c, int cap);
bool pl_v2_reads(pl_player* p, const yexp_template* t, const char* name);
int  pl_on_fired(pl_player* p, const yscr_frame* f, int n);
int  pl_v2_row_flush(pl_player* p, pl_row* r, ytr_data* w);
bool pl_v2_row_waits(const pl_row* r);
int  pl_row_cell_value(pl_player* p, pl_row* r, int col, const pl_val* x);
int  pl_v2_on_record(pl_player* p, const yscr_record* rec);
int  pl_v2_columns(pl_player* p);
/* --test-draws: every leaf's trials and variables, no frames. */
int  pl_v2_draws(pl_player* p);
const float* pl_v2_values(pl_player* p, const float* tl_values);
const ygfx_bind* pl_v2_binds(pl_player* p, int* n);
int  pl_v2_session_json(pl_player* p, yjs_arena* a, yjs_value* s);
int  pl_v2_session_end(pl_player* p, yjs_arena* a);
/* ysp/sig.h's arm counts summed over the session's graphs: caught up, past
 * off, far, full, hits superseded, retracted, rows stale, derived stale.
 * Returns the number of graphs. */
#define PL_ARM_COUNTS 19
int  pl_v2_arm_counts(pl_player* p, int64_t c[PL_ARM_COUNTS]);
int  pl_v2_late_frames(pl_player* p, int64_t* n);
int  pl_v2_exit_lag_max(pl_player* p, int64_t* ns);
int64_t pl_v2_collector_now(pl_player* p, const yscr_frame* f);
bool pl_v2_held(const pl_player* p);
int  pl_v2_held_end(pl_player* p, const yscr_frame* f);
bool pl_v2_any_graph(pl_player* p);
int  pl_v2_streams(pl_player* p);
/* The running template's version 2 runtime, or none (a version 1 template). */
void pl_v2_select(pl_player* p);

/* --- run (run.c) --------------------------------------------------------- */

int  pl_run(pl_player* p);
/* One frame: the frame loop is this call between yscr_begin() and
 * yscr_flip(), so the callback form of rig_spec 4.2.1 can take it over.
 * 0 to go on, 1 when the session is over, < 0 on an error. */
int  pl_frame(pl_player* p, const yscr_frame* f);
void pl_stim_apply(pl_player* p);
enum { PL_KEY_LOAD, PL_KEY_TRIAL, PL_KEY_AFTER };
bool pl_value_after(const yexp_value* v);
int  pl_apply_writes(pl_player* p, pl_stim* s, int pass);
int  pl_apply_prop(pl_player* p, pl_stim* s, const yexp_prop* pr);
int  pl_stim_set_text(pl_player* p, pl_stim* s);
int  pl_walk_next_leaf(pl_player* p);
int  pl_start_trial(pl_player* p, const yscr_frame* f);
int  pl_end_trial(pl_player* p, const yscr_frame* f);
int  pl_extreme_ns(pl_player* p, const yexp_value* v, int64_t* ns);
/* The longest a trial of t can run, over the leaves that run it at their
 * extremes; -1 in *ns when nothing bounds it (a response with no deadline). */
int  pl_eval_var_bool(pl_player* p, const pl_env* env, const char* name, bool* out);
int  pl_channels_assign(pl_player* p);
int  pl_columns_build(pl_player* p);
/* A stream of the data set: its id, or < 0 with pl_fail(). pl_check() runs
 * yds_stream()'s checks with no data set (yds_stream_check()). */
int  pl_stream(pl_player* p, const char* name, const ytr_col* cols, int n);
pl_leaf* pl_leaf_of(pl_player* p, const yexp_node* n);
bool pl_track_done(void* ctx);
void pl_row_write_oldest(pl_player* p);
int  pl_event_queue(pl_player* p, const yds_event* ev);
int  pl_events_flush(pl_player* p, bool all);
/* An events.csv row whose text the caller reuses at once: the text goes
 * with the row into the writer's side buffer, cut to PL_WQ_ROW_BYTES - 1
 * bytes. After the rows queued before it. */
int  pl_event_text(pl_player* p, const yds_event* ev, const char* text);
void pl_trigger_sink(void* ctx, const yscr_trigger_info* info);
/* A code queued on trigger channel ch (queue q: 0 a flip's, 1 the frame
 * loop's) until its device record comes (run.c; a test reaches it). */
void pl_out_push(pl_player* p, int ch, int q, int trial, int64_t deadline, uint32_t code);
/* The data set's writer thread (a real run). */
int  pl_writer_open(pl_player* p);
int  pl_wq_push_row(pl_player* p, int stream, const void* row, size_t n);
int  pl_after_build(pl_player* p, int64_t start);
int  pl_v2_events_response(pl_player* p, int64_t bt);
void pl_v2_record_times(pl_player* p, pl_row* r, const yscr_record* rec);
int  pl_v2_finish(pl_player* p);
int  pl_v2_frame_timed(pl_player* p, const yscr_frame* f);
int  pl_v2_tweens_take(pl_player* p, ytl_op* ops, int n);
int  pl_v2_tweens_post(pl_player* p, const yscr_frame* f);
int64_t pl_v2_steps_limit(pl_player* p, int* first);
void pl_sounds_end(pl_player* p);
int  pl_window_check(pl_player* p, const yexp_template* d, int64_t dur, int64_t minrt);
int  pl_writer_close(pl_player* p);
/* Eye trackers and VPixx devices as roles (devices.c). */
int  pl_xdev_kind(const char* family);            /* PL_X_*                      */
bool pl_role_eye_stream(const yexp_role* r);      /* it lists an eye family      */
int  pl_xdev_open(pl_player* p, pl_role* r, bool screen_open);
yscr_trigger_desc pl_xdev_trigger(pl_player* p, pl_role* r);
int  pl_xdev_out_now(pl_player* p, pl_role* r, uint32_t code, int64_t t_ns);
bool pl_xdev_input_of(const yrt_event* r, yin_event* out);
bool pl_xdev_mark_of(const yrt_event* r, int64_t* t0, int64_t* t1, int64_t* t_ns, uint32_t* flags);
int  pl_xdev_frame(pl_player* p);
void pl_xdev_input(pl_player* p, const yin_event* in);
int  pl_xdev_end(pl_player* p);
void pl_xdev_quiet(pl_player* p);
bool pl_gate_enter(pl_gate* g);   /* true: push, then pl_gate_leave() */
void pl_gate_leave(pl_gate* g);
void pl_gate_off(pl_gate* g);
bool pl_gate_wait(pl_gate* g, int64_t wait_ns);   /* false: still busy */
void pl_xdev_close(pl_player* p, pl_role* r);
/* -1: take r as it is; 0: r is held or used; 1: take *ready now */
int  pl_xdev_out_hold(pl_player* p, const yrt_event* r, yrt_event* ready);
bool pl_xdev_out_stale(pl_player* p, int64_t before, yrt_event* ready);
/* An eye tracker's log record (ysp/eye.h, RECORDS) as a row of the data:
 * 1 taken, 0 not one (MARK is the caller's), -1 a write failed.
 * flush: the TEXT rows still joining, at the end. */
int  pl_xdev_log(pl_player* p, const yrt_event* r);
int  pl_xdev_log_flush(pl_player* p);
/* A box's TEXT record (ysp/device.h: role, port, key, ident, pin, refused)
 * as a device_text row of events.csv, its pieces joined: 1 taken,
 * 0 not one, -1 a write failed. pl_xdev_log_flush() ends a text still
 * joining. */
int  pl_dev_log(pl_player* p, const yrt_event* r);
/* session.json's device row of a box's role, at the start: the port, the
 * device's answer and which physical device (ydev_stats). */
void pl_dev_session(const pl_role* r, yjs_arena* a, yjs_value* o);
/* The end, after the files: each tracker's counts taken, then closed, so
 * its close's records (the restore list) reach the ring. */
void pl_xdev_close_eyes(pl_player* p);
/* An early end's close before the data set closes: the trackers
 * whose pushes stopped; the number closed. open: a tracker not closed. */
int  pl_xdev_close_eyes_early(pl_player* p);
bool pl_xdev_eyes_open(const pl_player* p);
/* The device ring's records since the last drain into the data (run.c; a
 * test reaches it). A LOSS record adds to ring_lost. */
int  pl_devices_drain(pl_player* p);
void* pl_xdev_instance(const pl_role* r);   /* the yeye_tracker or ydpx_dev (tests) */
uint32_t pl_xdev_texts_lost(const pl_role* r);   /* an eye role's texts lost whole */
/* devices_end's texts_lost after the last drain and flush: 0, or
 * -1 when session.json fails */
int  pl_xdev_session_texts(pl_player* p);
pl_gate* pl_xdev_gate(pl_role* r);         /* its sink's gate into the bridge (tests) */
int  pl_xdev_streams(pl_player* p);
void pl_xdev_session(pl_player* p, const pl_role* r, yjs_arena* a, yjs_value* o);
yjs_value* pl_xdev_session_end(pl_player* p, yjs_arena* a);
const char* pl_xdev_versions(int kind);
/* The tracker's file (EyeLink's EDF): copied into the data set at the end;
 * the copies that failed. pending: a file no copy took yet; left: a start
 * that failed before the data set, the names to stderr. */
int  pl_xdev_edf(pl_player* p);
bool pl_xdev_edf_pending(const pl_player* p);
void pl_xdev_edf_left(pl_player* p);
#if defined(YSP_EYE_H_INCLUDED)
/* An eye role's open from a filled desc (the rig's glue, or a test's). */
int  pl_xdev_open_eye(pl_player* p, pl_role* r, yeye_desc* d);
#endif
extern volatile int pl_loop_active;   /* the frame loop is running: a test counts allocations against it */

#ifdef __cplusplus
}
#endif
#endif
