/* ysp/eye.h - v0.1.0 - public domain single-header eye-tracker glue
 *
 *   One API for eye trackers, with backends: SR Research EyeLink (built),
 *   Pupil Labs Neon and Pupil Labs Core (declared, not built in v0.1.0:
 *   their open fails with "not built"). A tracker instance connects, says
 *   who it is, and runs a lifecycle that survives a lost link; every
 *   sample leaves it on the ysp_rt clock with the device's own time kept,
 *   into a stream ring in caller memory and a lock-free "newest sample"
 *   slot for gaze-contingent displays; fixations, saccades, blinks and
 *   track loss leave as ysp/input.h events through a sink; messages carry a
 *   ysp_rt time; recording, the tracker's data file and calibration are
 *   driven without a blocking call in the frame loop and without drawing
 *   (the caller draws the targets). Every change is a record in a ysp/rt.h
 *   ring. The vendor library is loaded at run time; nothing links it.
 *   docs/eye.md has the decisions, the backend contract and the results.
 *
 *   REQUIRES ysp/rt.h and ysp/input.h beside it; this header includes them,
 *   and its implementation implements ysp/rt.h unless the translation unit
 *   already does. Windows, Linux and macOS. C99 is the floor: it builds as
 *   C99, C11 and C++17. On Linux, link -ldl for dlopen (glibc 2.34 and
 *   later have it in libc) and -pthread.
 *
 *   ---------------------------------------------------------------------
 *   USAGE
 *   ---------------------------------------------------------------------
 *       #define YSP_EYE_IMPLEMENTATION
 *       #include "ysp/eye.h"
 *
 *       static yeye_tracker eye;                        // about 350 KB
 *       static unsigned char mem[YEYE_STREAM_BYTES(8192)];
 *       static yeye_stream samples;
 *       yeye_stream_init(&samples, mem, sizeof mem);
 *
 *       yeye_desc d = { 0 };
 *       d.backend = YEYE_BACKEND_EYELINK;
 *       d.address = "100.1.1.1";                        // NULL: the same
 *       d.device = 5;                                   // the role's index
 *       d.screen_w = 1920; d.screen_h = 1080;           // gaze in display px
 *       d.sink = to_bridge;                             // yscr_push_input()
 *       d.stream = &samples;
 *       d.ring = &log_ring;
 *       if (!yeye_open(&eye, &d)) die(yeye_error(&eye));
 *       // open returns while the reader connects (OPENING)
 *       if (yeye_wait_running(&eye, YRT_S(10)) < 0) die(yeye_error(&eye));
 *       yeye_file_open(&eye, "S01.edf", YRT_S(5));
 *       yeye_record_start(&eye, YRT_S(2));
 *       ...                                             // the frame loop:
 *       yeye_sample s;
 *       if (yeye_newest(&eye, &s) && (s.flags & YEYE_LEFT))
 *           move_window(s.x[0], s.y[0]);
 *       yeye_mark(&eye, "TARGET_ON", flip_time_ns);     // stamped with t
 *       ...
 *       yeye_record_stop(&eye, YRT_S(2));
 *       yeye_file_close(&eye, YRT_S(5));
 *       yeye_file_receive(&eye, "S01.edf", "data/S01.edf", YRT_S(120));
 *       yeye_close(&eye);
 *
 *   ---------------------------------------------------------------------
 *   BACKENDS (desc.backend)
 *   ---------------------------------------------------------------------
 *     YEYE_BACKEND_EYELINK     EyeLink 1000, 1000 Plus, Portable Duo and
 *                              older, through SR Research's libeyelink_core
 *                              (the EyeLink Developers Kit), loaded at run
 *                              time. desc.address is the Host PC's IP
 *                              (default 100.1.1.1). desc.dummy opens the
 *                              library's own simulation (no tracker, no
 *                              samples). One EyeLink instance per process:
 *                              the library keeps one global connection.
 *     YEYE_BACKEND_PUPIL_NEON  Pupil Labs Neon, real-time API. Not built in
 *                              v0.1.0: yeye_open() fails, "not built".
 *     YEYE_BACKEND_PUPIL_CORE  Pupil Labs Core (Pupil Capture's network
 *                              API). Not built in v0.1.0.
 *   yeye_backend_name() names one. What a backend provides is in docs/eye.md,
 *   "The backend contract".
 *
 *   ---------------------------------------------------------------------
 *   LIFECYCLE
 *   ---------------------------------------------------------------------
 *   The states and their numbers are ysp/device.h's:
 *     OPENING  the reader connects, every retry_ns (1 s) after a failed try.
 *              An EyeLink connect without a tracker blocks the reader for
 *              the library's own time-out (2.1 to 2.8 s measured, docs/eye.md)
 *     RUNNING  connected and identified (yeye_info())
 *     LOST     the link went down (the library says so), or the tracker
 *              records and sent no sample for silent_ns (1 s); the reader
 *              closes the link and connects again every retry_ns. Each
 *              connect restarts the clock fits (the tracker's clock may
 *              have restarted); a GAP record gives the last arrival before
 *              the loss and the time it ran again. No sample is invented
 *     FAILED   the library refused the tracker (EyeLink: wrong link
 *              version). No retry
 *     CLOSED   closed
 *   yeye_wait_running(e, timeout_ns) waits for RUNNING. A loss during a
 *   recording ends the recording (record state OFF, reason LOST); after
 *   the reconnect the caller starts it again.
 *
 *   ---------------------------------------------------------------------
 *   TIME
 *   ---------------------------------------------------------------------
 *   Every sample and event carries t (ysp_rt ns), dev_ns (the device's own
 *   clock in ns: EyeLink's ms, plus 0.5 ms for the second sample of a
 *   2 kHz pair; Neon's Unix ns; Core's float seconds rounded to ns) and
 *   unc_us. Two fits of ysp/rt.h (DEVICE CLOCK FIT), both fed every
 *   probe_ns (20 ms, plus a random 0 to 10 ms; every 100 ms left the map
 *   three times later at p99 on the fake, docs/eye.md "Results"):
 *     BRACKET  the tracker's clock read by a round trip (EyeLink:
 *              eyelink_request_time() at t0, eyelink_read_time() answered
 *              at t1). BRACKET mode: pairs wider than max_width_ns (2 ms)
 *              refused; per 200 ms bucket the least late pair wins, which
 *              also removes the reply's 1 ms quantization once the pairs
 *              cover its phase. clock_id = desc.device
 *     SDK      the vendor library's own estimate of the tracker clock
 *              (EyeLink: eyelink_tracker_double_usec(), the local clock
 *              plus the library's offset) read between two ysp_rt reads.
 *              UNBIASED mode: the estimate scatters both ways (SR Research
 *              says it "may jiggle by 50 usec or more").
 *              clock_id = 0x10000 + desc.device
 *   desc.clock picks the map that stamps t: YEYE_CLOCK_BRACKET (default)
 *   or YEYE_CLOCK_SDK. Before the chosen fit has a map the other one
 *   stamps (flag YEYE_SDK_TIME when it is the SDK's); before either, the
 *   arrival time (flag YEYE_HOST_TIME, unc_us 65535). t is never later than
 *   the arrival (a map past it is clamped and counted). unc_us is the
 *   BRACKET map's widest bracket plus its spread, or the SDK map's spread:
 *   the fits' own evidence, not an error bound. A YEYE_REC_CLOCKS record
 *   once a second gives the BRACKET map minus the SDK map, so a session's
 *   log compares the two. No loopback has checked either on a tracker:
 *   yeye_source() is tier UNKNOWN (docs/eye.md says what a photodiode or a
 *   TTL loopback run must measure). yin_event.ticks holds dev_ns in us,
 *   low 32 bits, with YIN_DEVTICKS. yeye_map_time() maps any dev_ns, from
 *   any thread.
 *
 *   ---------------------------------------------------------------------
 *   SAMPLES, COORDINATES AND THE PUPIL
 *   ---------------------------------------------------------------------
 *   A yeye_sample is 64 bytes: t, dev_ns, x[2] and y[2] (gaze, index 0 the
 *   left eye, 1 the right), pupil[2], q[2] (a quality per eye: Core's
 *   confidence 0 to 1; NaN when the tracker has none), ppd_x and ppd_y
 *   (EyeLink's pixels per degree at the gaze; NaN otherwise), seq (the
 *   sample's number since open), flags and unc_us. flags: YEYE_LEFT and
 *   YEYE_RIGHT when that eye's fields are valid (else NaN), YEYE_MAPPED,
 *   YEYE_SDK_TIME, YEYE_HOST_TIME.
 *   The raw gaze is in the backend's units (yeye_info.units):
 *     YEYE_UNITS_SCREEN_PX   EyeLink: the tracker's screen_pixel_coords.
 *                            With desc.screen_w and screen_h > 0 every
 *                            connect sends "screen_pixel_coords = 0 0 w-1
 *                            h-1" and the message "DISPLAY_COORDS 0 0 w-1
 *                            h-1", so the gaze is in display pixels: window
 *                            pixels for a full-screen window
 *     YEYE_UNITS_SCENE_PX    Neon: scene-camera pixels, not the display
 *     YEYE_UNITS_SCENE_NORM  Core: the scene camera, 0 to 1, origin at the
 *                            bottom left
 *   desc.map(ctx, eye, &x, &y), when set, maps every valid gaze point and
 *   calibration target before it leaves (a display surface's homography
 *   for a scene camera, a window offset). It runs on the reader thread for
 *   each point: quick, no lock, no allocation. ysp builds no such map.
 *   The pupil's unit is yeye_info.pupil_unit: YEYE_PUPIL_ARBITRARY for
 *   EyeLink (area or diameter by the tracker's pupil_size_diameter
 *   setting, in its arbitrary units), YEYE_PUPIL_MM, YEYE_PUPIL_PX.
 *   EyeLink marks a missing value with -32768 and a 0 pupil; the sample has
 *   NaN and the eye's flag clear instead.
 *
 *   ---------------------------------------------------------------------
 *   THE STREAM RING AND THE NEWEST SAMPLE
 *   ---------------------------------------------------------------------
 *   desc.stream (a yeye_stream in caller memory, yeye_stream_init()) gets
 *   every sample: one producer (the reader), one consumer
 *   (yeye_stream_read()). A full ring refuses the new sample, counts it,
 *   and writes a YEYE_REC_DROP record at most once a second.
 *   yeye_newest(e, &s) copies the newest sample, from any thread, without a
 *   lock: a sequence lock the reader never waits on; a read that overlaps
 *   a write tries again. Measured in docs/eye.md.
 *
 *   ---------------------------------------------------------------------
 *   EVENTS (desc.sink)
 *   ---------------------------------------------------------------------
 *   The tracker's own events as yin_event, kind YIN_KIND_EYE, device
 *   desc.device, code the eye (YIN_EYE_LEFT, _RIGHT):
 *     YIN_EYE_FIXATION  PRESS at its start (x, y the start gaze, value the
 *                       pupil), RELEASE at its end (x, y the mean gaze,
 *                       value the mean pupil)
 *     YIN_EYE_SACCADE   PRESS at its start (x, y the start), RELEASE at its
 *                       end (x, y the end, value the peak velocity, deg/s)
 *     YIN_EYE_BLINK     PRESS at its start, RELEASE at its end
 *     PROXIMITY         (control YIN_EYE_GAZE) value 0 when a tracked eye's
 *                       sample turns invalid, 1 when it is valid again
 *   desc.gaze_events: every sample also as a YIN_EYE_GAZE SAMPLE event per
 *   valid eye (x, y, value the pupil), for a gaze-contingent signal graph.
 *   Off by default: a 2 kHz binocular tracker would push 4000 events a
 *   second (docs/devices_spec.md 4.8). ysp detects no fixation itself.
 *   desc.sink NULL: yscr_push_input() when the implementation's
 *   translation unit included ysp/screen.h first, else no events (they are
 *   counted). The sink runs on the reader thread: quick and thread-safe,
 *   as yscr_push_input() is.
 *
 *   ---------------------------------------------------------------------
 *   MESSAGES AND COMMANDS
 *   ---------------------------------------------------------------------
 *   yeye_mark(e, text, t_ns) queues a message for the tracker's data file,
 *   about an event at the ysp_rt time t_ns (0: now). Any thread, the frame
 *   thread included: it copies the text under a short lock and returns the
 *   mark's number (>= 1) or a YEYE_ERR_* code, and never writes
 *   yeye_error() (several threads may call it). The reader sends marks in
 *   order, each once its t_ns has passed. EyeLink stamps a message when it
 *   arrives; the delay from t_ns to the send (to the ms) is sent with it:
 *     YEYE_MSG_TEXT (default)  as a leading "<ms> " in the text, the
 *                              convention of SR Research's Data Viewer and
 *                              samples; no prefix when it rounds to 0
 *     YEYE_MSG_EXECTIME        as eyelink_send_message_ex()'s exectime,
 *                              negative for the past, as the SDK header's
 *                              example shows (unverified on a tracker)
 *   Each sent mark is a YEYE_REC_MARK record with t_ns, the times around
 *   the send and the tracker's time of t_ns through the map, so the
 *   analysis can place it on the tracker's clock from the log alone. At
 *   most YEYE_TEXT_MAX - 1 (240) characters; EyeLink cuts at 243.
 *   yeye_command(e, text, reply, cap, timeout_ns) sends a raw command
 *   ("calibration_type = HV9", "file_sample_data = LEFT,RIGHT,GAZE,AREA")
 *   and waits up to timeout_ns for the tracker's answer: YEYE_OK,
 *   YEYE_ERR_TRACKER (the tracker refused it; reply holds its text),
 *   YEYE_ERR_TIMEOUT. timeout_ns 0 queues it and returns.
 *
 *   ---------------------------------------------------------------------
 *   RECORDING AND THE TRACKER'S FILE
 *   ---------------------------------------------------------------------
 *   yeye_record_start(e, timeout_ns) and yeye_record_stop(e, timeout_ns):
 *   the tracker records to its file (when one is open) and sends samples
 *   and events (EyeLink sends them only while it records; Pupil sends
 *   them always). They return YEYE_OK when the tracker is in (out of) its
 *   record mode, YEYE_ERR_TIMEOUT, or with timeout_ns 0 at once (watch
 *   yeye_record_state()). A tracker that leaves its record mode by itself
 *   (the operator's abort) is a YEYE_REC_RECORD record, reason TRACKER.
 *   yeye_file_open(e, name, timeout_ns) opens the tracker's data file
 *   (EyeLink: an EDF on the Host PC; the base name 1 to 8 letters, digits
 *   or underscores, not starting with an underscore, the extension .edf
 *   or none); yeye_file_close(); yeye_file_receive(e, src, dest,
 *   timeout_ns) copies it to the local path dest and returns its size.
 *   The transfer runs on the reader thread and holds it (no samples, no
 *   marks) until it ends; stop recording first. A backend without a file
 *   returns YEYE_ERR_NA.
 *
 *   ---------------------------------------------------------------------
 *   CALIBRATION (no drawing here)
 *   ---------------------------------------------------------------------
 *   The frame loop drives it and draws the targets (docs/devices_spec.md
 *   13). Non-blocking, from the frame thread:
 *     yeye_cal_start(e, what, x, y)   YEYE_CAL_CALIBRATE, _VALIDATE, or
 *                                     _DRIFT at the target x, y
 *     yeye_cal_poll(e, &c)            the state (IDLE, STARTING, SETUP,
 *                                     TARGET, DONE, FAILED, ABORTED), the
 *                                     target (visible, x, y, target_seq
 *                                     counting moves), the result, the
 *                                     tracker's message, and the mean and
 *                                     maximum error in degrees parsed from
 *                                     it (NaN when it has none)
 *     yeye_cal_accept(e)              accept the fixation on the target
 *     yeye_cal_key(e, key)            a key to the tracker (EyeLink's
 *                                     setup keys: 'c', 'v', 'a', Enter 13,
 *                                     Escape 27)
 *     yeye_cal_stop(e)                end it; the tracker goes off line
 *   EyeLink: built on the library's own low-level calls (eyelink_start_
 *   setup, eyelink_target_check, eyelink_accept_trigger, eyelink_cal_
 *   result, eyelink_driftcorr_start), not on do_tracker_setup(), so no
 *   thread blocks inside the library's setup loop and no graphics hook is
 *   installed. A drift check that succeeds is applied
 *   (eyelink_apply_driftcorr). A backend without a screen calibration
 *   (Neon) returns YEYE_ERR_NA, and yeye_info.calibration is false.
 *
 *   ---------------------------------------------------------------------
 *   RECORDS (desc.ring)
 *   ---------------------------------------------------------------------
 *   Source YRT_SRC_EYE, aux = desc.device. Kinds 1, 2 and 3 have the
 *   layouts of ysp/device.h's YDEV_REC_STATE, _GAP and _TEXT; MARK (5) the
 *   layout of ysp/net.h's YNET_REC_OUT: i64[0] the ysp_rt time just before
 *   the send, i64[1] after, i64[2] the tracker's time of t_ns in ns (0
 *   without a map), i64[3] t_ns, i32[8] the delay sent in ms, u16[18]
 *   YEYE_MARK_* flags, u16[19] the mark's number; TEXT records "mark ..."
 *   follow. 32 and up are this header's: IDENT (at each connect: u32[0]
 *   the backend, u32[1] the tracker's kind, i32[2] the eyes, u32[3] the
 *   sample rate when known; TEXT "model", "lib", "path"
 *   follow), RECORD (u32[0] old, u32[1] new record state, u32[2]
 *   YEYE_WHY_*), DATA_GAP (the tracker's own gap flag: i64[0] its dev_ns),
 *   DROP (u64[0] samples the ring refused in all), CLOCKS (once a second:
 *   i64[0] BRACKET map minus SDK map at the record's time, 0 when either
 *   has none; i64[1] the BRACKET width, i64[2] the SDK spread, i64[3] the
 *   newest sample's arrival minus its t; u32[8] BRACKET pairs, u32[9]
 *   probes without a reply), CAL (i32[0] what, i32[1] result, f32[2] mean,
 *   f32[3] max error; TEXT "cal ..."), COMMAND (i32[0] result; TEXT "cmd",
 *   "reply"), FILE (u32[0] the operation, i32[1] the result, i64[1] bytes;
 *   TEXT "file"). The fits' CLOCK and FIT records go to the same ring
 *   (YRT_SRC_RT).
 *
 *   ---------------------------------------------------------------------
 *   THREADS AND MANUAL MODE
 *   ---------------------------------------------------------------------
 *   yeye_open() starts one reader thread with explicit SCHED_OTHER
 *   attributes (POSIX). Every call into the vendor library runs on it:
 *   the EyeLink library documents no thread safety, so the frame thread's
 *   calls only queue work. The reader connects first and elevates
 *   (yrt_thread_elevate(), unless desc.no_elevate) after: libeyelink_core's
 *   open asks for SCHED_RR 99 on the calling thread and then sets that
 *   thread back to SCHED_OTHER (strace, docs/eye.md), so the reader drops
 *   to SCHED_OTHER before each connect and elevates again after it. It
 *   polls the library and sleeps poll_ns (500 us) between polls; a time
 *   probe spins for the reply, at most 5 ms; after a request without a
 *   reply the next request waits 1 s (desc.dummy: no probes). Nothing allocates after
 *   yeye_open() except inside the vendor library. desc.manual: no thread;
 *   call yeye_poll() from your loop (it never sleeps). desc.now replaces
 *   yrt_now_ns() (tests). yeye_close() stops the reader, which stops a
 *   recording, closes a file it opened, and closes the link; a connect in
 *   progress delays it by the library's time-out.
 *
 *   ---------------------------------------------------------------------
 *   LOADING THE VENDOR LIBRARY
 *   ---------------------------------------------------------------------
 *   yeye_open() loads it on the calling thread, so a missing library or
 *   function fails the open at once, with the name. EyeLink: desc.lib_path,
 *   else $YSP_EYELINK_PATH, else libeyelink_core.so, libeyelink_core-2.0.so.0,
 *   libeyelink_core-1.9.so.58, libeyelink_core.so.0 (Linux),
 *   eyelink_core64.dll (eyelink_core.dll on 32-bit) by the safe search,
 *   then in SR Research's default folders (Windows),
 *   /Library/Frameworks/eyelink_core.framework/eyelink_core (macOS). The
 *   33 functions it needs are YEYE_EYELINK_SYMBOLS; checked against
 *   libeyelink_core 2.0.0.548 (docs/eye.md). desc.eyelink_fns, a filled
 *   yeye_eyelink_fns, replaces the library (tests).
 *
 *   ---------------------------------------------------------------------
 *   GLUE
 *   ---------------------------------------------------------------------
 *   With ysp/screen.h included first: yeye_trigger_channel(e, offset)
 *   gives a trigger channel whose callback marks "TRIG <code>" stamped with
 *   the planned vblank.
 *
 *   ---------------------------------------------------------------------
 *   CHANGELOG
 *   ---------------------------------------------------------------------
 *   v0.1.0 - first version: the backend dispatch, the EyeLink backend
 *          (run-time loading, lifecycle with reconnect, BRACKET and SDK
 *          clock fits, samples into a stream ring and a sequence-locked
 *          newest slot, events through a sink, marks with a ysp_rt time,
 *          raw commands, recording, the EDF file, a non-blocking
 *          calibration), Pupil Neon and Pupil Core declared and not built.
 *
 *   STATUS: v0.1.0, 2026-12-13. Linux desktop (i5-14500, gcc 12, Debian 12):
 *   tests/adapt/eye_test.c against a fake libeyelink_core (a shared
 *   library the test builds, and in-process), tests/adapt/eye_sdk_test.c
 *   against the installed libeyelink_core 2.0 in its simulation mode. On
 *   the fake at 2 kHz: the reader 2.2 % of a core (500 us poll),
 *   yeye_newest() 6 to 8 ns, the BRACKET map 5 to 33 us late on average
 *   after 10 s (p99 41 to 44 us). No tracker was attached: docs/eye.md has
 *   the numbers and what they leave open.
 *
 *   ---------------------------------------------------------------------
 *   LICENSE: public domain / MIT-0, see end of file.
 */
#ifndef YSP_EYE_H_INCLUDED
#define YSP_EYE_H_INCLUDED

#define YEYE_VERSION_MAJOR 0
#define YEYE_VERSION_MINOR 1
#define YEYE_VERSION_PATCH 0
#define YEYE_VERSION_STRING "0.1.0"

#include "ysp/rt.h"
#include "ysp/input.h"

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef YEYE_API
#define YEYE_API extern
#endif

/* Results */
#define YEYE_OK             0
#define YEYE_ERR_ARG       -1    /* a bad argument or desc                      */
#define YEYE_ERR_NOLIB     -2    /* the vendor library was not found            */
#define YEYE_ERR_SYMBOL    -3    /* the vendor library lacks a function         */
#define YEYE_ERR_STATE     -4    /* not RUNNING, or not in a state for the call */
#define YEYE_ERR_TRACKER   -5    /* the tracker or its library refused or failed */
#define YEYE_ERR_TIMEOUT   -6    /* no answer within the wait                   */
#define YEYE_ERR_NA        -7    /* not applicable to this backend              */
#define YEYE_ERR_NOT_BUILT -8    /* the backend is not built in this version    */
#define YEYE_ERR_FULL      -9    /* the mark queue is full                      */
#define YEYE_ERR_BUSY     -10    /* another request is in progress              */

/* Backends */
#define YEYE_BACKEND_EYELINK    1
#define YEYE_BACKEND_PUPIL_NEON 2
#define YEYE_BACKEND_PUPIL_CORE 3

/* Lifecycle: ysp/device.h's numbers */
#define YEYE_CLOSED  0
#define YEYE_OPENING 1
#define YEYE_RUNNING 2
#define YEYE_LOST    3
#define YEYE_FAILED  4

/* Why a state or the record state changed (STATE's and RECORD's u32[2]):
 * ysp/device.h's numbers, and more */
#define YEYE_WHY_START        1u
#define YEYE_WHY_OPENED       2u
#define YEYE_WHY_DISCONNECTED 3u
#define YEYE_WHY_SILENT       4u
#define YEYE_WHY_WRONG_DEVICE 5u
#define YEYE_WHY_STOP         6u
#define YEYE_WHY_CALLER       7u   /* RECORD: yeye_record_start() or _stop() */
#define YEYE_WHY_TRACKER      8u   /* RECORD: the tracker left its record mode */
#define YEYE_WHY_LOST         9u   /* RECORD: the link was lost               */

/* Record kinds under YRT_SRC_EYE */
#define YEYE_REC_STATE     1u
#define YEYE_REC_GAP       2u
#define YEYE_REC_TEXT      3u
#define YEYE_REC_MARK      5u
#define YEYE_REC_IDENT    32u
#define YEYE_REC_RECORD   33u
#define YEYE_REC_DATA_GAP 34u
#define YEYE_REC_DROP     35u
#define YEYE_REC_CLOCKS   36u
#define YEYE_REC_CAL      37u
#define YEYE_REC_COMMAND  38u
#define YEYE_REC_FILE     39u

/* YEYE_REC_MARK flags (u16[18]) */
#define YEYE_MARK_FAILED   0x0008u   /* the library refused the send          */
#define YEYE_MARK_EXECTIME 0x0040u   /* the delay went as the exectime        */
#define YEYE_MARK_PREFIX   0x0080u   /* the delay went as a "<ms> " prefix    */
#define YEYE_MARK_NOMAP    0x0100u   /* no map gave the tracker's time of t_ns */

/* yeye_sample.flags */
#define YEYE_LEFT      0x0001u   /* the left eye's fields are valid          */
#define YEYE_RIGHT     0x0002u   /* the right eye's fields are valid         */
#define YEYE_MAPPED    0x0004u   /* desc.map mapped the gaze                 */
#define YEYE_SDK_TIME  0x0008u   /* t from the SDK map                       */
#define YEYE_HOST_TIME 0x0010u   /* t is the arrival: no map yet             */

/* yeye_info.units: the raw gaze's coordinates */
#define YEYE_UNITS_SCREEN_PX  1
#define YEYE_UNITS_SCENE_PX   2
#define YEYE_UNITS_SCENE_NORM 3

/* yeye_info.pupil_unit */
#define YEYE_PUPIL_ARBITRARY 1
#define YEYE_PUPIL_MM        2
#define YEYE_PUPIL_PX        3

/* desc.clock: which fit stamps t */
#define YEYE_CLOCK_BRACKET 0
#define YEYE_CLOCK_SDK     1

/* desc.msg_offset: how a mark's delay reaches EyeLink */
#define YEYE_MSG_TEXT     0
#define YEYE_MSG_EXECTIME 1

/* yeye_record_state() */
#define YEYE_RECORD_OFF      0
#define YEYE_RECORD_STARTING 1
#define YEYE_RECORD_ON       2
#define YEYE_RECORD_STOPPING 3

/* Calibration: what, and the state */
#define YEYE_CAL_CALIBRATE 1
#define YEYE_CAL_VALIDATE  2
#define YEYE_CAL_DRIFT     3
#define YEYE_CAL_IDLE      0
#define YEYE_CAL_STARTING  1   /* asked for; the tracker has not answered yet */
#define YEYE_CAL_SETUP     2   /* the tracker is in setup, no target          */
#define YEYE_CAL_TARGET    3   /* a target procedure runs: see visible, x, y  */
#define YEYE_CAL_DONE      4   /* result 0: accepted                          */
#define YEYE_CAL_FAILED    5   /* result: the tracker's code                  */
#define YEYE_CAL_ABORTED   6

/* YEYE_REC_FILE operations */
#define YEYE_FILE_OPEN    1u
#define YEYE_FILE_CLOSE   2u
#define YEYE_FILE_RECEIVE 3u

/* Text limits, with the NUL */
#define YEYE_TEXT_MAX   241
#define YEYE_ROLE_MAX   32
#define YEYE_ADDR_MAX   64
#define YEYE_PATH_MAX   260
/* Marks the queue holds before yeye_mark() returns YEYE_ERR_FULL */
#define YEYE_QUEUE      32
/* The bytes each instance keeps for its backend's state: fixed, so that a
 * backend added later changes no public struct (docs/eye.md, "The backend
 * contract") */
#define YEYE_BACKEND_BYTES 262144

/* EyeLink's calling convention: WINAPI on Windows (ignored on x64) */
#if defined(_WIN32)
#define YEYE_ELCALL __stdcall
#else
#define YEYE_ELCALL
#endif

/* --- types ----------------------------------------------------------------- */

/* One sample: 64 bytes, a cache line. */
typedef struct yeye_sample {
    int64_t  t;           /* ysp_rt ns                                       */
    int64_t  dev_ns;      /* the device's clock, ns                          */
    float    x[2], y[2];  /* gaze: [0] left, [1] right; NaN when invalid     */
    float    pupil[2];    /* yeye_info.pupil_unit                            */
    float    q[2];        /* quality per eye (Core: confidence); NaN = none  */
    float    ppd_x, ppd_y;/* EyeLink: pixels per degree at the gaze; NaN    */
    uint32_t seq;         /* the sample's number since open, from 1          */
    uint16_t flags;       /* YEYE_LEFT, YEYE_RIGHT, YEYE_MAPPED, ..._TIME    */
    uint16_t unc_us;      /* as yin_event.unc_us                             */
} yeye_sample;

/* Maps a gaze point or a target, in place. */
typedef void (*yeye_map_fn)(void* ctx, int eye, float* x, float* y);
typedef void (*yeye_sink)(void* ctx, const yin_event* e);

/* Bytes of caller memory for a ring of n samples (n a power of two). */
#define YEYE_STREAM_BYTES(n) ((size_t)(n) * sizeof(yeye_sample) + 64u)

typedef struct yeye_stream {
    yeye_sample*      rec;          /* 64-aligned, inside the caller's memory */
    uint32_t          mask, spare_;
    unsigned char     pad0_[48];
    volatile uint32_t head;         /* the producer's                         */
    volatile uint32_t dropped;      /* the producer's: samples refused        */
    unsigned char     pad1_[56];
    volatile uint32_t tail;         /* the consumer's                         */
    unsigned char     pad2_[60];
} yeye_stream;

/* An init (no close): lays out a ring of the largest power of two of
 * samples that fits. 0, or YEYE_ERR_ARG for room for fewer than 2. */
YEYE_API int      yeye_stream_init(yeye_stream* s, void* mem, size_t bytes);
/* Up to max samples, oldest first. The count. The consumer's thread. */
YEYE_API int      yeye_stream_read(yeye_stream* s, yeye_sample* out, int max);
YEYE_API uint32_t yeye_stream_capacity(const yeye_stream* s);
/* Samples refused because the ring was full (32 bits, wrapping). */
YEYE_API uint32_t yeye_stream_dropped(yeye_stream* s);

/* libeyelink_core's functions this header uses, named as the library names
 * them; prototypes from SR Research's eyelink.h and core_expt.h (the
 * buffers are void*: ALLF_DATA). A test may fill this table. */
typedef struct yeye_eyelink_fns {
    int16_t  (YEYE_ELCALL *open_eyelink_connection)(int16_t mode);
    void     (YEYE_ELCALL *close_eyelink_connection)(void);
    int16_t  (YEYE_ELCALL *set_eyelink_address)(char* addr);
    int16_t  (YEYE_ELCALL *eyelink_is_connected)(void);
    int16_t  (YEYE_ELCALL *eyelink_get_tracker_version)(char* c);
    void     (YEYE_ELCALL *eyelink_dll_version)(char* c);
    int16_t  (YEYE_ELCALL *eyelink_eye_available)(void);
    int16_t  (YEYE_ELCALL *eyelink_mode_data)(int16_t* sample_rate, int16_t* crmode, int16_t* file_filter,
                                              int16_t* link_filter);
    int16_t  (YEYE_ELCALL *eyelink_get_next_data)(void* buf);
    int16_t  (YEYE_ELCALL *eyelink_get_float_data)(void* buf);
    uint32_t (YEYE_ELCALL *eyelink_request_time)(void);
    uint32_t (YEYE_ELCALL *eyelink_read_time)(void);
    double   (YEYE_ELCALL *eyelink_tracker_double_usec)(void);
    int16_t  (YEYE_ELCALL *eyelink_reset_data)(int16_t clear);
    int16_t  (YEYE_ELCALL *eyelink_data_start)(uint16_t flags, int16_t lock);
    int16_t  (YEYE_ELCALL *eyelink_data_stop)(void);
    int16_t  (YEYE_ELCALL *eyelink_current_mode)(void);
    int16_t  (YEYE_ELCALL *eyelink_abort)(void);
    int16_t  (YEYE_ELCALL *eyelink_send_command)(char* text);
    int16_t  (YEYE_ELCALL *eyelink_command_result)(void);
    int16_t  (YEYE_ELCALL *eyelink_last_message)(char* buf);
    int16_t  (YEYE_ELCALL *eyelink_send_message_ex)(uint32_t exectime, char* msg);
    int16_t  (YEYE_ELCALL *open_data_file)(char* name);
    int16_t  (YEYE_ELCALL *close_data_file)(void);
    int32_t  (YEYE_ELCALL *receive_data_file)(const char* src, const char* dest, int16_t dest_is_path);
    int16_t  (YEYE_ELCALL *eyelink_start_setup)(void);
    int16_t  (YEYE_ELCALL *eyelink_target_check)(int16_t* x, int16_t* y);
    int16_t  (YEYE_ELCALL *eyelink_accept_trigger)(void);
    int16_t  (YEYE_ELCALL *eyelink_cal_result)(void);
    int16_t  (YEYE_ELCALL *eyelink_cal_message)(char* msg);
    int16_t  (YEYE_ELCALL *eyelink_send_keybutton)(uint16_t code, uint16_t mods, int16_t state);
    int16_t  (YEYE_ELCALL *eyelink_driftcorr_start)(int16_t x, int16_t y);
    int16_t  (YEYE_ELCALL *eyelink_apply_driftcorr)(void);
} yeye_eyelink_fns;

/* The functions' names, in the table's order, for a person to read. */
#define YEYE_EYELINK_SYMBOLS \
    "open_eyelink_connection close_eyelink_connection set_eyelink_address eyelink_is_connected " \
    "eyelink_get_tracker_version eyelink_dll_version eyelink_eye_available eyelink_mode_data " \
    "eyelink_get_next_data eyelink_get_float_data eyelink_request_time eyelink_read_time " \
    "eyelink_tracker_double_usec eyelink_reset_data eyelink_data_start eyelink_data_stop " \
    "eyelink_current_mode eyelink_abort eyelink_send_command eyelink_command_result " \
    "eyelink_last_message eyelink_send_message_ex open_data_file close_data_file receive_data_file " \
    "eyelink_start_setup eyelink_target_check eyelink_accept_trigger eyelink_cal_result " \
    "eyelink_cal_message eyelink_send_keybutton eyelink_driftcorr_start eyelink_apply_driftcorr"

typedef struct yeye_desc {
    int            backend;          /* YEYE_BACKEND_*: required                */
    const char*    address;          /* EyeLink: the Host PC's IP, NULL =
                                      * "100.1.1.1"; Pupil: the host; copied,
                                      * < YEYE_ADDR_MAX characters             */
    int            port;             /* Pupil: 0 = the backend's default         */
    const char*    role;             /* logged; copied, < YEYE_ROLE_MAX; NULL =
                                      * "eye"                                   */
    uint32_t       device;           /* the role's index: events' device and
                                      * records' aux, > 0                       */
    const char*    lib_path;         /* the vendor library; NULL: LOADING      */
    bool           dummy;            /* EyeLink: the library's simulation      */
    int            screen_w, screen_h; /* EyeLink: > 0 sets the tracker's screen
                                      * coordinates to these display pixels    */
    yeye_sink      sink;             /* events (EVENTS)                         */
    void*          sink_ctx;
    bool           gaze_events;      /* samples to the sink as GAZE events too  */
    yeye_stream*   stream;           /* every sample; NULL = none               */
    yrt_ring*      ring;             /* records; NULL = none                    */
    yeye_map_fn    map;              /* gaze and targets; NULL = as the tracker */
    void*          map_ctx;
    int            clock;            /* YEYE_CLOCK_BRACKET (0) or _SDK          */
    int            msg_offset;       /* YEYE_MSG_TEXT (0) or _EXECTIME          */
    int64_t        probe_ns;         /* time probes: 0 = every 20 ms           */
    int64_t        max_width_ns;     /* BRACKET pairs wider are refused: 0 = 2 ms */
    int64_t        retry_ns;         /* connect again after: 0 = 1 s            */
    int64_t        silent_ns;        /* recording with no sample: LOST after;
                                      * 0 = 1 s, < 0 = never (desc.dummy: never) */
    int64_t        poll_ns;          /* the reader's sleep between polls: 0 = 500 us */
    bool           manual;           /* no thread: call yeye_poll()             */
    bool           no_elevate;
    int64_t      (*now)(void* ctx);  /* the clock; NULL = yrt_now_ns()          */
    void*          now_ctx;
    const yeye_eyelink_fns* eyelink_fns; /* a filled table instead of loading   */
} yeye_desc;

/* Who the tracker is (RUNNING). */
typedef struct yeye_info {
    int      backend;
    int      kind;             /* EyeLink: eyelink_get_tracker_version()'s
                                * number (3: EyeLink 1000 and later)        */
    int      eyes;             /* YIN_EYE_LEFT, _RIGHT, _BOTH, or -1        */
    int      rate_hz;          /* samples per second, when known (else 0)   */
    int      units;            /* YEYE_UNITS_* of the raw gaze              */
    int      pupil_unit;       /* YEYE_PUPIL_*                              */
    bool     calibration;      /* a screen calibration exists               */
    bool     dummy;            /* the library's simulation                  */
    char     model[64];        /* EyeLink: the tracker's version string     */
    char     lib[64];          /* the vendor library's version              */
    char     lib_path[YEYE_PATH_MAX];
} yeye_info;

typedef struct yeye_cal {
    int      state;            /* YEYE_CAL_IDLE ... _ABORTED                */
    int      what;             /* YEYE_CAL_CALIBRATE, _VALIDATE, _DRIFT     */
    bool     visible;          /* a target to draw at x, y                  */
    float    x, y;             /* through desc.map                          */
    uint32_t target_seq;       /* + 1 at each new target position           */
    int      result;           /* the tracker's code (EyeLink: 0 OK, 1 poor,
                                * 27 aborted, -1 failed)                    */
    float    err_mean, err_max;/* degrees, from the message; NaN = none     */
    char     message[256];
} yeye_cal;

typedef struct yeye_stats {
    int          state, record;
    uint32_t     opens;
    uint64_t     samples, events, items, link_gaps, dropped, clamped, no_sink;
    uint64_t     marks, marks_failed, probes, probe_timeouts;
    int64_t      last_rx_ns;       /* ysp_rt time of the last arrival          */
    int64_t      latency_ns;       /* the newest sample: arrival minus t       */
    int64_t      latency_max_ns;   /* the largest since open                   */
    int64_t      busy_ns;          /* time the reader spent in its steps       */
    int64_t      bracket_minus_sdk_ns; /* the newest CLOCKS record's i64[0]    */
    double       measured_hz;      /* samples in the last whole second         */
    int          last_result;      /* the last request's result (YEYE_OK or <0) */
    yrt_fit_info bracket, sdk;
} yeye_stats;

typedef struct yeye__mark_slot {
    int64_t  t;
    uint32_t kind, seq, flags, n;
    char     text[YEYE_TEXT_MAX + 3];
} yeye__mark_slot;

typedef struct yeye__req {
    int      op, state, waiter, result;
    int      what;
    float    x, y;
    int64_t  timeout_ns, deadline, value;
    char     a[YEYE_PATH_MAX], b[YEYE_PATH_MAX];
    char     reply[256];
} yeye__req;

typedef union yeye__mem64 { unsigned char b[64]; void* p; int64_t i; double f; } yeye__mem64;

/* The instance. About 350 KB: static storage. Treat as opaque. */
typedef struct yeye_tracker {
    yeye_desc        d;
    const void*      be;             /* the backend's table                   */
    yrt_fit          bracket, sdk;
    /* the newest sample: a sequence lock (NEWEST) on its own lines */
    unsigned char    pad0_[64];
    volatile uint32_t nseq;
    unsigned char    pad1_[60];
    volatile uint64_t nw[8];
    /* the reader's */
    int              state, record, stop, started, have_thread, claimed;
    uint32_t         seq_no, mark_seq;
    int64_t          next_try, next_probe, next_bracket, next_clock_rec, next_mode, lost_at, last_drop_rec;
    int64_t          rate_t0, record_since;
    uint64_t         rate_n0, rng;
    uint32_t         prox;           /* bits: the eye was valid in the last sample */
    uint32_t         prox_known;
    yeye_stats       st, snap;
    yeye_info        info, info_snap;
    yeye_cal         cal, cal_snap;
    int              cal_pending;    /* the backend's own procedure state      */
    int              file_open;
    /* marks, keys and accepts from any thread */
    yeye__mark_slot  q[YEYE_QUEUE];
    uint32_t         q_head, q_n;
    /* one request at a time (commands, recording, files, calibration) */
    yeye__req        req;
    yeye__mem64      thread_mem, lock_mem, qlock_mem;
    char             role_buf[YEYE_ROLE_MAX];
    char             addr_buf[YEYE_ADDR_MAX];
    char             path_buf[YEYE_PATH_MAX];
    char             err[256];
    union { unsigned char b[YEYE_BACKEND_BYTES]; int64_t i; double f; void* p; } bmem;
} yeye_tracker;

/* --- functions -------------------------------------------------------------- */

YEYE_API const char* yeye_version(void);
YEYE_API const char* yeye_strerror(int code);
YEYE_API const char* yeye_state_name(int state);
YEYE_API const char* yeye_backend_name(int backend);

YEYE_API bool yeye_open(yeye_tracker* e, const yeye_desc* desc);
/* Stops the reader (a recording, a file it opened, the link) and unloads
 * the library. Safe on a zeroed handle, after a failed open, and twice. */
YEYE_API void yeye_close(yeye_tracker* e);
/* Manual mode: one step of the reader, no sleep. The state. */
YEYE_API int  yeye_poll(yeye_tracker* e);
/* Wait at most timeout_ns (0 or less: look once; INT64_MAX: without end)
 * for RUNNING: YEYE_RUNNING, YEYE_ERR_TIMEOUT, or YEYE_ERR_STATE when the
 * tracker ends FAILED or CLOSED. In manual mode it calls yeye_poll(). From
 * the thread that opened e. */
YEYE_API int  yeye_wait_running(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_state(yeye_tracker* e);
YEYE_API void yeye_stats_get(yeye_tracker* e, yeye_stats* out);
YEYE_API void yeye_info_get(yeye_tracker* e, yeye_info* out);
YEYE_API yin_source yeye_source(const yeye_tracker* e);
YEYE_API const char* yeye_error(const yeye_tracker* e);

/* The newest sample, any thread, no lock. false before the first. */
YEYE_API bool yeye_newest(yeye_tracker* e, yeye_sample* out);
/* The ysp_rt time of a device time, from the published fits (the chosen
 * one, else the other); 0 without a map. Any thread. */
YEYE_API int64_t yeye_map_time(yeye_tracker* e, int64_t dev_ns);

/* MESSAGES AND COMMANDS. yeye_mark: any thread; returns the mark's number
 * (>= 1) or YEYE_ERR_ARG, _STATE (closed), _FULL; never writes yeye_error(). */
YEYE_API int  yeye_mark(yeye_tracker* e, const char* text, int64_t t_ns);
YEYE_API int  yeye_command(yeye_tracker* e, const char* text, char* reply, size_t cap, int64_t timeout_ns);

/* RECORDING AND THE TRACKER'S FILE. timeout_ns 0: queue and return. */
YEYE_API int  yeye_record_start(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_record_stop(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_record_state(yeye_tracker* e);
YEYE_API int  yeye_file_open(yeye_tracker* e, const char* name, int64_t timeout_ns);
YEYE_API int  yeye_file_close(yeye_tracker* e, int64_t timeout_ns);
/* The file's size in bytes (> 0), or < 0. */
YEYE_API int64_t yeye_file_receive(yeye_tracker* e, const char* src, const char* dest, int64_t timeout_ns);

/* CALIBRATION: non-blocking, the frame thread. */
YEYE_API int  yeye_cal_start(yeye_tracker* e, int what, float x, float y);
YEYE_API int  yeye_cal_poll(yeye_tracker* e, yeye_cal* out);
YEYE_API int  yeye_cal_accept(yeye_tracker* e);
YEYE_API int  yeye_cal_key(yeye_tracker* e, int key);
YEYE_API int  yeye_cal_stop(yeye_tracker* e);

#ifdef __cplusplus
}
#endif

#endif /* YSP_EYE_H_INCLUDED */

/* Outside the include guard: including this header again after
 * ysp/screen.h adds the glue. */
#if defined(YSP_SCREEN_H_INCLUDED) && defined(YSP_EYE_H_INCLUDED) && !defined(YEYE__SCREEN_GLUE)
#define YEYE__SCREEN_GLUE
#include <stdio.h>
/* A ysp/screen.h trigger channel's callback; ctx is the tracker. */
static inline void yeye_trigger_fn(void* ctx, const yscr_trigger_info* info) {
    char text[24];
    if (info->flags & YSCR_TRIG_FLUSHED) return;   /* the screen's close: no mark then */
    snprintf(text, sizeof text, "TRIG %u", (unsigned)info->code);
    (void)yeye_mark((yeye_tracker*)ctx, text, info->deadline_ns > 0 ? info->deadline_ns : 1);
}
static inline yscr_trigger_desc yeye_trigger_channel(yeye_tracker* e, int64_t offset_ns) {
    yscr_trigger_desc t;
    t.fn = yeye_trigger_fn;
    t.ctx = e;
    t.offset_ns = offset_ns;
    t.name = e->d.role;
    return t;
}
#endif

/* ======================================================================= *
 *                            IMPLEMENTATION                               *
 * ======================================================================= */
#ifdef YSP_EYE_IMPLEMENTATION
#ifndef YSP_EYE_IMPLEMENTATION_GUARD
#define YSP_EYE_IMPLEMENTATION_GUARD

#ifndef YSP_RT_IMPLEMENTATION_GUARD
    #define YSP_RT_IMPLEMENTATION
    #include "ysp/rt.h"
#endif

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #if defined(_MSC_VER)
        #include <intrin.h>
    #endif
#else
    #include <pthread.h>
    #include <sched.h>
    #include <dlfcn.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* --- atomics, locks, threads ------------------------------------------------- */

#if defined(_MSC_VER) && !defined(__clang__)
static uint32_t yeye__ld(volatile uint32_t* p) { return (uint32_t)_InterlockedOr((volatile long*)p, 0); }
static void     yeye__st(volatile uint32_t* p, uint32_t v) { (void)_InterlockedExchange((volatile long*)p, (long)v); }
static int32_t  yeye__xchg(volatile int32_t* p, int32_t v) { return (int32_t)_InterlockedExchange((volatile long*)p, (long)v); }
static uint64_t yeye__ld64r(volatile uint64_t* p) { return *p; }
static void     yeye__st64r(volatile uint64_t* p, uint64_t v) { *p = v; }
static void     yeye__fence_acq(void) { MemoryBarrier(); }
static void     yeye__fence_rel(void) { MemoryBarrier(); }
#else
static uint32_t yeye__ld(volatile uint32_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void     yeye__st(volatile uint32_t* p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static int32_t  yeye__xchg(volatile int32_t* p, int32_t v) { return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL); }
static uint64_t yeye__ld64r(volatile uint64_t* p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static void     yeye__st64r(volatile uint64_t* p, uint64_t v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
static void     yeye__fence_acq(void) { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
static void     yeye__fence_rel(void) { __atomic_thread_fence(__ATOMIC_RELEASE); }
#endif

#if defined(_WIN32)
typedef CRITICAL_SECTION yeye__mutex;
static void yeye__lock_init(yeye__mutex* m) { InitializeCriticalSection(m); }
static void yeye__lock_free(yeye__mutex* m) { DeleteCriticalSection(m); }
static void yeye__lock(yeye__mutex* m)      { EnterCriticalSection(m); }
static void yeye__unlock(yeye__mutex* m)    { LeaveCriticalSection(m); }
#else
typedef pthread_mutex_t yeye__mutex;
static void yeye__lock_init(yeye__mutex* m) { pthread_mutex_init(m, NULL); }
static void yeye__lock_free(yeye__mutex* m) { pthread_mutex_destroy(m); }
static void yeye__lock(yeye__mutex* m)      { pthread_mutex_lock(m); }
static void yeye__unlock(yeye__mutex* m)    { pthread_mutex_unlock(m); }
#endif
/* The locks live in the instance (no allocation). */
typedef char yeye__lock_fits[sizeof(yeye__mutex) <= 64 ? 1 : -1];
typedef char yeye__sample_is_64[sizeof(yeye_sample) == 64 ? 1 : -1];

static yeye__mutex* yeye__mx(yeye_tracker* e)  { return (yeye__mutex*)(void*)e->lock_mem.b; }
static yeye__mutex* yeye__qmx(yeye_tracker* e) { return (yeye__mutex*)(void*)e->qlock_mem.b; }

static int64_t yeye__now(const yeye_tracker* e) { return e->d.now ? e->d.now(e->d.now_ctx) : yrt_now_ns(); }

/* A sleep with no spin: yrt_sleep_ns() spins its last 200 us, which at a
 * 500 us poll kept 40 % of a core busy (docs/eye.md, "Results"). */
static void yeye__nap(int64_t ns) { (void)yrt_sleep_until(yrt_now_ns() + ns, 0); }

/* t + d for a d >= 0, saturated at INT64_MAX ("forever"). */
static int64_t yeye__after(int64_t t, int64_t d) { return d > 0 && t > INT64_MAX - d ? INT64_MAX : t + d; }

YEYE_API const char* yeye_version(void) { return YEYE_VERSION_STRING; }

YEYE_API const char* yeye_strerror(int code) {
    switch (code) {
    case YEYE_OK:            return "ok";
    case YEYE_ERR_ARG:       return "bad argument";
    case YEYE_ERR_NOLIB:     return "vendor library not found";
    case YEYE_ERR_SYMBOL:    return "vendor library lacks a function";
    case YEYE_ERR_STATE:     return "not in a state for this call";
    case YEYE_ERR_TRACKER:   return "the tracker refused or failed";
    case YEYE_ERR_TIMEOUT:   return "no answer in time";
    case YEYE_ERR_NA:        return "not applicable to this tracker";
    case YEYE_ERR_NOT_BUILT: return "backend not built";
    case YEYE_ERR_FULL:      return "mark queue full";
    case YEYE_ERR_BUSY:      return "another request in progress";
    default:                 return "?";
    }
}

YEYE_API const char* yeye_state_name(int state) {
    switch (state) {
    case YEYE_CLOSED:  return "closed";
    case YEYE_OPENING: return "opening";
    case YEYE_RUNNING: return "running";
    case YEYE_LOST:    return "lost";
    case YEYE_FAILED:  return "failed";
    default:           return "?";
    }
}

YEYE_API const char* yeye_backend_name(int backend) {
    switch (backend) {
    case YEYE_BACKEND_EYELINK:    return "eyelink";
    case YEYE_BACKEND_PUPIL_NEON: return "pupil_neon";
    case YEYE_BACKEND_PUPIL_CORE: return "pupil_core";
    default:                      return "?";
    }
}

/* --- the stream ring and the newest slot ---------------------------------------- */

YEYE_API int yeye_stream_init(yeye_stream* s, void* mem, size_t bytes) {
    uintptr_t a;
    size_t n = 1;
    if (!s) return YEYE_ERR_ARG;
    memset(s, 0, sizeof *s);
    if (!mem) return YEYE_ERR_ARG;
    a = ((uintptr_t)mem + 63u) & ~(uintptr_t)63u;
    if (bytes < (size_t)(a - (uintptr_t)mem)) return YEYE_ERR_ARG;
    bytes -= (size_t)(a - (uintptr_t)mem);
    while (n * 2 * sizeof(yeye_sample) <= bytes && n < ((size_t)1 << 30)) n *= 2;
    if (n < 2 || n * sizeof(yeye_sample) > bytes) return YEYE_ERR_ARG;
    s->rec = (yeye_sample*)a;
    s->mask = (uint32_t)(n - 1);
    return 0;
}

YEYE_API uint32_t yeye_stream_capacity(const yeye_stream* s) { return s && s->rec ? s->mask + 1u : 0u; }
YEYE_API uint32_t yeye_stream_dropped(yeye_stream* s) { return s ? yeye__ld(&s->dropped) : 0u; }

/* The reader: one sample, no wait. 1 kept, 0 refused. */
static int yeye__stream_put(yeye_stream* s, const yeye_sample* x) {
    uint32_t head = s->head;
    if (head - yeye__ld(&s->tail) > s->mask) {
        yeye__st(&s->dropped, s->dropped + 1u);
        return 0;
    }
    s->rec[head & s->mask] = *x;
    yeye__st(&s->head, head + 1u);
    return 1;
}

YEYE_API int yeye_stream_read(yeye_stream* s, yeye_sample* out, int max) {
    uint32_t head, tail;
    int n = 0;
    if (!s || !s->rec || !out || max <= 0) return 0;
    head = yeye__ld(&s->head);
    tail = s->tail;
    while (tail != head && n < max) out[n++] = s->rec[tail++ & s->mask];
    yeye__st(&s->tail, tail);
    return n;
}

/* The newest slot: a sequence lock. The writer (the reader thread) makes the
 * count odd, writes, makes it even; a reader copies between two equal even
 * counts and tries again otherwise, so neither side waits on a lock. */
static void yeye__newest_put(yeye_tracker* e, const yeye_sample* x) {
    uint64_t w[8];
    uint32_t s = e->nseq;
    int i;
    memcpy(w, x, sizeof w);
    yeye__st(&e->nseq, s + 1u);
    yeye__fence_rel();
    for (i = 0; i < 8; i++) yeye__st64r(&e->nw[i], w[i]);
    yeye__st(&e->nseq, s + 2u);
}

YEYE_API bool yeye_newest(yeye_tracker* e, yeye_sample* out) {
    uint64_t w[8];
    if (!e || !out) return false;
    for (;;) {
        uint32_t s1 = yeye__ld(&e->nseq), s2;
        int i;
        if (s1 & 1u) continue;
        for (i = 0; i < 8; i++) w[i] = yeye__ld64r(&e->nw[i]);
        yeye__fence_acq();
        s2 = yeye__ld(&e->nseq);
        if (s1 != s2) continue;
        if (s1 == 0) return false;
        memcpy(out, w, sizeof w);
        return true;
    }
}

/* --- records -------------------------------------------------------------------- */

static void yeye__rec(yeye_tracker* e, uint16_t kind, int64_t t, const yrt_payload* u) {
    yrt_event ev;
    if (!e->d.ring) return;
    memset(&ev, 0, sizeof ev);
    ev.t_ns = t;
    ev.source = (uint16_t)YRT_SRC_EYE;
    ev.kind = kind;
    ev.aux = e->d.device;
    ev.u = *u;
    (void)yrt_ring_push(e->d.ring, &ev);
}

/* TEXT records "<what> <text>", as many as the text needs: 34 characters
 * each, fewer when "<what> " leaves less room in the 40-byte payload
 * (ysp/net.h's rule). `what` is one of this file's short literals. */
static void yeye__text(yeye_tracker* e, int64_t t, const char* what, const char* text) {
    enum { CAP = (int)sizeof(((yrt_payload*)0)->text) };
    size_t n, i, w, room;
    if (!e->d.ring || !text) return;
    n = strlen(text);
    w = strlen(what);
    if (w > CAP - 3) w = CAP - 3;
    room = (size_t)CAP - 2 - w;
    if (room > 34) room = 34;
    i = 0;
    do {
        yrt_payload u;
        size_t k = n - i < room ? n - i : room;
        memset(&u, 0, sizeof u);
        memcpy(u.text, what, w);
        u.text[w] = ' ';
        memcpy(u.text + w + 1, text + i, k);
        yeye__rec(e, (uint16_t)YEYE_REC_TEXT, t, &u);
        i += k;
    } while (i < n);
}

/* --- the backend contract (docs/eye.md) ------------------------------------------ */

#define YEYE__PENDING 1          /* a poll that has no answer yet          */
#define YEYE__FATAL   (-100)     /* connect: the wrong device; no retry    */

#define YEYE__ITEM_SAMPLE 1
#define YEYE__ITEM_EVENT  2
#define YEYE__ITEM_GAP    3

#define YEYE__PROBE_BRACKET 1    /* probe(): a BRACKET pair                */
#define YEYE__PROBE_SDK     2    /* an SDK pair                            */
#define YEYE__PROBE_TIMEOUT 4    /* the time request had no answer         */

#define YEYE__CAL_START  1
#define YEYE__CAL_ACCEPT 2
#define YEYE__CAL_STOP   3
#define YEYE__CAL_KEY    4

/* One sample or event as a backend reads it: times on the device's clock. */
typedef struct yeye__item {
    int         kind;
    int64_t     dev_ns;
    yeye_sample s;               /* SAMPLE: x, y, pupil, q, ppd, flags (valid eyes) */
    uint32_t    tracked;         /* SAMPLE: YEYE_LEFT, YEYE_RIGHT for the eyes the tracker sends */
    uint32_t    control;         /* EVENT: YIN_EYE_*                        */
    int         type;            /* EVENT: YIN_PRESS, YIN_RELEASE           */
    int         eye;
    float       x, y, value;
} yeye__item;

typedef struct yeye__backend {
    const char* name;
    int64_t quantum_ns;          /* the BRACKET reply's resolution (EyeLink: 1 ms) */
    int  (*load)(yeye_tracker* e);
    void (*unload)(yeye_tracker* e);
    int  (*connect)(yeye_tracker* e, yeye_info* info);
    void (*disconnect)(yeye_tracker* e, int recording);
    int  (*alive)(yeye_tracker* e);
    int  (*probe)(yeye_tracker* e, int bracket, int64_t* dev_ns, int64_t* t0, int64_t* t1, int64_t* sdk_dev_ns,
                  int64_t* sdk_t, int64_t* sdk_w);
    int  (*read)(yeye_tracker* e, yeye__item* out, int cap);
    int  (*record)(yeye_tracker* e, int on);
    int  (*record_poll)(yeye_tracker* e);
    int  (*message)(yeye_tracker* e, const char* text, int64_t late_ns, uint32_t* flags, int32_t* sent_ms);
    int  (*command)(yeye_tracker* e, const char* text);
    int  (*command_poll)(yeye_tracker* e, char* reply, size_t cap);
    int  (*file)(yeye_tracker* e, int op, const char* a, const char* b, int64_t* bytes);
    int  (*cal)(yeye_tracker* e, int op, int arg, float x, float y);
    int  (*cal_poll)(yeye_tracker* e, yeye_cal* c);
} yeye__backend;

static const yeye__backend* yeye__be(const yeye_tracker* e) { return (const yeye__backend*)e->be; }

static void yeye__map_point(yeye_tracker* e, int eye, float* x, float* y) {
    if (e->d.map) e->d.map(e->d.map_ctx, eye, x, y);
}

/* --- the loader ---------------------------------------------------------------------- */

static void* yeye__dlopen(const char* p) {
#if defined(_WIN32)
    /* never the current folder, where a data file's neighbor could be
     * planted: a bare name by the safe search, a path with its own folder
     * for its dependencies (as ysp/net.h loads liblsl) */
    if (strchr(p, '\\') || strchr(p, '/')) {
        char full[MAX_PATH];
        DWORD n = GetFullPathNameA(p, (DWORD)sizeof full, full, NULL);
        if (n == 0 || n >= sizeof full) return NULL;
        return (void*)LoadLibraryExA(full, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    }
    return (void*)LoadLibraryExA(p, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
    return dlopen(p, RTLD_NOW | RTLD_LOCAL);
#endif
}

static void yeye__dlclose(void* h) {
#if defined(_WIN32)
    if (h) FreeLibrary((HMODULE)h);
#else
    if (h) dlclose(h);
#endif
}

static void* yeye__dlsym(void* h, const char* name) {
    void* f;
#if defined(_WIN32)
    FARPROC p = GetProcAddress((HMODULE)h, name);
    memcpy(&f, &p, sizeof f);
#else
    f = dlsym(h, name);
#endif
    return f;
}

/* $name into buf, or NULL. */
static const char* yeye__env(const char* name, char* buf, size_t cap) {
#if defined(_WIN32)
    /* not getenv(): MSVC deprecates it */
    DWORD n = GetEnvironmentVariableA(name, buf, (DWORD)cap);
    return n > 0 && n < cap ? buf : NULL;
#else
    const char* v = getenv(name);
    if (!v || !v[0] || strlen(v) >= cap) return NULL;
    memcpy(buf, v, strlen(v) + 1);
    return buf;
#endif
}

/* ======================================================================= *
 *   EYELINK                                                               *
 * ======================================================================= */

/* The library's constants (eyelink.h, eye_data.h). */
#define YEYE__EL_OK_RESULT        0
#define YEYE__EL_NO_REPLY         1000
#define YEYE__EL_ABORT_RESULT     27
#define YEYE__EL_WRONG_LINK       (-202)
#define YEYE__EL_SAMPLE_TYPE      200
#define YEYE__EL_STARTBLINK       3
#define YEYE__EL_ENDBLINK         4
#define YEYE__EL_STARTSACC        5
#define YEYE__EL_ENDSACC          6
#define YEYE__EL_STARTFIX         7
#define YEYE__EL_ENDFIX           8
#define YEYE__EL_LOST_DATA        0x3F
#define YEYE__EL_SAMPLE_LEFT      0x8000u
#define YEYE__EL_SAMPLE_RIGHT     0x4000u
#define YEYE__EL_ADD_OFFSET       0x0002u
#define YEYE__EL_MISSING          (-32768.0f)
#define YEYE__EL_IN_SETUP         2
#define YEYE__EL_IN_RECORD        4
#define YEYE__EL_IN_TARGET        8
#define YEYE__EL_KB_PRESS         10
#define YEYE__EL_RECORD_ALL       15   /* file and link, samples and events */

/* FSAMPLE and FEVENT as eye_data.h lays them out (tests/compile/eyelink_abi.cpp
 * checks every offset against the SDK's header). */
typedef struct yeye__el_fsample {
    uint32_t time;
    int16_t  type;
    uint16_t flags;
    float    px[2], py[2], hx[2], hy[2], pa[2], gx[2], gy[2];
    float    rx, ry;
    uint16_t status, input, buttons;
    int16_t  htype;
    int16_t  hdata[8];
} yeye__el_fsample;

typedef struct yeye__el_fevent {
    uint32_t time;
    int16_t  type;
    uint16_t read;
    int16_t  eye;
    uint32_t sttime, entime;
    float    hstx, hsty, gstx, gsty, sta, henx, heny, genx, geny, ena;
    float    havx, havy, gavx, gavy, ava, avel, pvel, svel, evel;
    float    supd_x, eupd_x, supd_y, eupd_y;
    uint16_t status;
} yeye__el_fevent;

/* Calibration phases */
#define YEYE__ELC_NONE  0
#define YEYE__ELC_SETUP 1   /* asked for the setup menu; the key follows */
#define YEYE__ELC_RUN   2   /* a procedure runs; waiting for its result  */

typedef struct yeye__el {
    yeye_eyelink_fns f;
    void*    handle;
    int      connected, rate_known;
    int64_t  last_full_ms;       /* the newest tracker ms, unwrapped */
    int      have_ms;
    union { yeye__el_fsample s; yeye__el_fevent ev; unsigned char b[512]; double al; } buf;
    int      cal_phase, cal_what, cal_seen, cal_vis;
    int16_t  cal_tx, cal_ty;
    int64_t  cal_deadline, cal_idle_since;
} yeye__el;

typedef char yeye__el_fits[sizeof(yeye__el) <= YEYE_BACKEND_BYTES ? 1 : -1];

static yeye__el* yeye__elb(yeye_tracker* e) { return (yeye__el*)(void*)e->bmem.b; }

/* One EyeLink instance per process: the library keeps one connection. */
static volatile int32_t yeye__el_owner = 0;

typedef struct yeye__elsym { const char* name; size_t off; } yeye__elsym;
#define YEYE__S(f) { #f, offsetof(yeye_eyelink_fns, f) }
static const yeye__elsym yeye__el_syms[] = {
    YEYE__S(open_eyelink_connection), YEYE__S(close_eyelink_connection), YEYE__S(set_eyelink_address),
    YEYE__S(eyelink_is_connected), YEYE__S(eyelink_get_tracker_version), YEYE__S(eyelink_dll_version),
    YEYE__S(eyelink_eye_available), YEYE__S(eyelink_mode_data), YEYE__S(eyelink_get_next_data),
    YEYE__S(eyelink_get_float_data), YEYE__S(eyelink_request_time), YEYE__S(eyelink_read_time),
    YEYE__S(eyelink_tracker_double_usec), YEYE__S(eyelink_reset_data), YEYE__S(eyelink_data_start),
    YEYE__S(eyelink_data_stop), YEYE__S(eyelink_current_mode), YEYE__S(eyelink_abort),
    YEYE__S(eyelink_send_command), YEYE__S(eyelink_command_result), YEYE__S(eyelink_last_message),
    YEYE__S(eyelink_send_message_ex), YEYE__S(open_data_file), YEYE__S(close_data_file),
    YEYE__S(receive_data_file), YEYE__S(eyelink_start_setup), YEYE__S(eyelink_target_check),
    YEYE__S(eyelink_accept_trigger), YEYE__S(eyelink_cal_result), YEYE__S(eyelink_cal_message),
    YEYE__S(eyelink_send_keybutton), YEYE__S(eyelink_driftcorr_start), YEYE__S(eyelink_apply_driftcorr)
};
#undef YEYE__S

static bool yeye__el_table_ok(const yeye_eyelink_fns* f, const char** missing) {
    size_t k;
    for (k = 0; k < sizeof yeye__el_syms / sizeof yeye__el_syms[0]; k++) {
        void* p;
        memcpy(&p, (const unsigned char*)f + yeye__el_syms[k].off, sizeof p);
        if (!p) { *missing = yeye__el_syms[k].name; return false; }
    }
    return true;
}

static int yeye__el_load(yeye_tracker* e) {
#if defined(_WIN32)
  #if defined(_WIN64)
    static const char* const names[] = {
        "eyelink_core64.dll",
        "C:\\Program Files (x86)\\SR Research\\EyeLink\\libs\\x64\\eyelink_core64.dll",
        "C:\\Program Files\\SR Research\\EyeLink\\libs\\x64\\eyelink_core64.dll", NULL };
  #else
    static const char* const names[] = {
        "eyelink_core.dll",
        "C:\\Program Files (x86)\\SR Research\\EyeLink\\libs\\eyelink_core.dll",
        "C:\\Program Files\\SR Research\\EyeLink\\libs\\eyelink_core.dll", NULL };
  #endif
#elif defined(__APPLE__)
    static const char* const names[] = { "/Library/Frameworks/eyelink_core.framework/eyelink_core", NULL };
#else
    static const char* const names[] = { "libeyelink_core.so", "libeyelink_core-2.0.so.0",
                                         "libeyelink_core-1.9.so.58", "libeyelink_core.so.0", NULL };
#endif
    yeye__el* b = yeye__elb(e);
    const char* tried[8];
    const char* missing = NULL;
    char envbuf[YEYE_PATH_MAX];
    const char* env;
    int nt = 0, i;
    size_t k;
    void* h = NULL;
    if (yeye__xchg(&yeye__el_owner, 1) != 0) {
        snprintf(e->err, sizeof e->err, "ysp_eye: another EyeLink instance is open in this process "
                                        "(libeyelink_core keeps one connection)");
        return YEYE_ERR_STATE;
    }
    e->claimed = 1;
    memset(b, 0, sizeof *b);
    if (e->d.eyelink_fns) {
        b->f = *e->d.eyelink_fns;
        if (!yeye__el_table_ok(&b->f, &missing)) {
            snprintf(e->err, sizeof e->err, "ysp_eye: desc.eyelink_fns has no %s", missing);
            return YEYE_ERR_SYMBOL;
        }
        snprintf(e->info.lib_path, sizeof e->info.lib_path, "%s", "(desc.eyelink_fns)");
        return YEYE_OK;
    }
    env = yeye__env("YSP_EYELINK_PATH", envbuf, sizeof envbuf);
    if (e->d.lib_path && e->d.lib_path[0]) tried[nt++] = e->path_buf;
    else {
        if (env) tried[nt++] = env;
        for (i = 0; names[i]; i++) tried[nt++] = names[i];
    }
    for (i = 0; i < nt && !h; i++) {
        h = yeye__dlopen(tried[i]);
        if (h) snprintf(e->info.lib_path, sizeof e->info.lib_path, "%s", tried[i]);
    }
    if (!h) {
        size_t n = 0;
        n += (size_t)snprintf(e->err, sizeof e->err, "ysp_eye: libeyelink_core not found (tried");
        for (i = 0; i < nt && n < sizeof e->err; i++)
            n += (size_t)snprintf(e->err + n, sizeof e->err - n, " %s", tried[i]);
        if (n < sizeof e->err) snprintf(e->err + n, sizeof e->err - n, "); set YSP_EYELINK_PATH");
        return YEYE_ERR_NOLIB;
    }
    for (k = 0; k < sizeof yeye__el_syms / sizeof yeye__el_syms[0]; k++) {
        void* f = yeye__dlsym(h, yeye__el_syms[k].name);
        if (!f) {
            snprintf(e->err, sizeof e->err, "ysp_eye: %.150s has no %s: the EyeLink Developers Kit 2.0 or later "
                                            "is needed (docs/eye.md)", e->info.lib_path, yeye__el_syms[k].name);
            yeye__dlclose(h);
            e->info.lib_path[0] = '\0';
            return YEYE_ERR_SYMBOL;
        }
        /* a function pointer into its slot: memcpy, which no cast warning sees */
        memcpy((unsigned char*)&b->f + yeye__el_syms[k].off, &f, sizeof f);
    }
    b->handle = h;
    return YEYE_OK;
}

static void yeye__el_unload(yeye_tracker* e) {
    yeye__el* b = yeye__elb(e);
    yeye__dlclose(b->handle);
    b->handle = NULL;
    if (e->claimed) { (void)yeye__xchg(&yeye__el_owner, 0); e->claimed = 0; }
}

/* A tracker ms (32 bits, as the link sends it) unwrapped against the
 * newest one: events refer back in time, so a stamp older than the newest
 * stays before it. */
static int64_t yeye__el_ms(yeye__el* b, uint32_t ms) {
    int64_t full;
    if (!b->have_ms) { b->have_ms = 1; b->last_full_ms = (int64_t)ms; return (int64_t)ms; }
    full = b->last_full_ms + (int64_t)(int32_t)(ms - (uint32_t)b->last_full_ms);
    if (full > b->last_full_ms) b->last_full_ms = full;
    return full;
}

/* A command whose answer the caller does not wait for: up to wait_ns. */
static int yeye__el_command_wait(yeye_tracker* e, const char* text, int64_t wait_ns) {
    yeye__el* b = yeye__elb(e);
    char buf[YEYE_TEXT_MAX];
    int64_t end;
    snprintf(buf, sizeof buf, "%.240s", text);
    if (b->f.eyelink_send_command(buf) != 0) return YEYE_ERR_TRACKER;
    end = yeye__after(yeye__now(e), wait_ns);
    for (;;) {
        int r = b->f.eyelink_command_result();
        if (r != YEYE__EL_NO_REPLY) return r == YEYE__EL_OK_RESULT ? YEYE_OK : YEYE_ERR_TRACKER;
        if (yeye__now(e) >= end) return YEYE_ERR_TIMEOUT;
        if (!e->d.now) yeye__nap(200000);
        else if (yeye__now(e) == end - wait_ns) return YEYE_ERR_TIMEOUT;   /* a clock that does not move */
    }
}

static int yeye__el_connect(yeye_tracker* e, yeye_info* info) {
    yeye__el* b = yeye__elb(e);
    char buf[256];
    int16_t rc;
    int k;
    if (!e->d.dummy) {
        snprintf(buf, sizeof buf, "%s", e->d.address ? e->d.address : "100.1.1.1");
        if (b->f.set_eyelink_address(buf) != 0) {
            snprintf(e->err, sizeof e->err, "ysp_eye: libeyelink_core cannot parse the address %.60s", buf);
            return YEYE__FATAL;
        }
    }
    rc = b->f.open_eyelink_connection((int16_t)(e->d.dummy ? 1 : 0));
    if (rc == YEYE__EL_WRONG_LINK) {
        snprintf(e->err, sizeof e->err, "ysp_eye: the tracker's link version does not match libeyelink_core's");
        return YEYE__FATAL;
    }
    if (rc != 0) return YEYE_ERR_TRACKER;
    if (b->f.eyelink_is_connected() == 0) { b->f.close_eyelink_connection(); return YEYE_ERR_TRACKER; }
    b->connected = 1;
    b->have_ms = 0;
    b->rate_known = 0;
    b->cal_phase = YEYE__ELC_NONE;
    memset(buf, 0, sizeof buf);
    k = b->f.eyelink_get_tracker_version(buf);
    info->kind = k;
    snprintf(info->model, sizeof info->model, "%.63s", buf[0] ? buf : (e->d.dummy ? "simulation" : "?"));
    memset(buf, 0, sizeof buf);
    b->f.eyelink_dll_version(buf);
    snprintf(info->lib, sizeof info->lib, "%.63s", buf);
    info->eyes = -1;
    info->rate_hz = 0;
    info->units = YEYE_UNITS_SCREEN_PX;
    info->pupil_unit = YEYE_PUPIL_ARBITRARY;
    info->calibration = true;
    info->dummy = e->d.dummy;
    if (e->d.screen_w > 0 && e->d.screen_h > 0) {
        char m[96];
        snprintf(buf, sizeof buf, "screen_pixel_coords = 0 0 %d %d", e->d.screen_w - 1, e->d.screen_h - 1);
        (void)yeye__el_command_wait(e, buf, YRT_MS(500));
        snprintf(m, sizeof m, "DISPLAY_COORDS 0 0 %d %d", e->d.screen_w - 1, e->d.screen_h - 1);
        (void)b->f.eyelink_send_message_ex(0u, m);
    }
    return YEYE_OK;
}

static void yeye__el_disconnect(yeye_tracker* e, int recording) {
    yeye__el* b = yeye__elb(e);
    if (!b->connected) return;
    if (recording) (void)b->f.eyelink_data_stop();
    if (e->file_open) { (void)b->f.close_data_file(); e->file_open = 0; }
    b->f.close_eyelink_connection();
    b->connected = 0;
}

static int yeye__el_alive(yeye_tracker* e) { return yeye__elb(e)->f.eyelink_is_connected() != 0; }

static int yeye__el_probe(yeye_tracker* e, int bracket, int64_t* dev_ns, int64_t* t0, int64_t* t1,
                          int64_t* sdk_dev_ns, int64_t* sdk_t, int64_t* sdk_w) {
    yeye__el* b = yeye__elb(e);
    int bits = 0;
    uint32_t r = 0;
    int64_t a, c, end;
    double u;
    if (!bracket) goto sdk;
    (void)b->f.eyelink_read_time();   /* a late answer to an earlier request: not this one's */
    a = yeye__now(e);
    (void)b->f.eyelink_request_time();
    end = a + YRT_MS(5);
    for (;;) {
        r = b->f.eyelink_read_time();
        c = yeye__now(e);
        if (r != 0 || c >= end) break;
        if (e->d.now && c == a) break;   /* a test clock that does not move */
    }
    if (r != 0) {
        *dev_ns = yeye__el_ms(b, r) * 1000000;
        *t0 = a;
        *t1 = c;
        bits |= YEYE__PROBE_BRACKET;
    } else {
        bits |= YEYE__PROBE_TIMEOUT;
    }
sdk:
    a = yeye__now(e);
    u = b->f.eyelink_tracker_double_usec();
    c = yeye__now(e);
    if (u > 0.0 && b->have_ms) {
        double ms = floor(u / 1000.0);
        int64_t full = yeye__el_ms(b, (uint32_t)(uint64_t)ms);
        *sdk_dev_ns = full * 1000000 + (int64_t)llround((u - ms * 1000.0) * 1000.0);
        *sdk_t = a + (c - a) / 2;
        *sdk_w = c - a;
        bits |= YEYE__PROBE_SDK;
    }
    return bits;
}

static float yeye__el_val(float v) { return v == YEYE__EL_MISSING || v > 1e7f || v < -1e7f ? NAN : v; }

static int yeye__el_read(yeye_tracker* e, yeye__item* out, int cap) {
    yeye__el* b = yeye__elb(e);
    int n = 0;
    while (n < cap) {
        int t = b->f.eyelink_get_next_data(NULL);
        yeye__item* it = &out[n];
        if (t == 0) break;
        e->st.items++;
        if (t == YEYE__EL_SAMPLE_TYPE) {
            const yeye__el_fsample* s = &b->buf.s;
            int k;
            if (b->f.eyelink_get_float_data(&b->buf) != YEYE__EL_SAMPLE_TYPE) continue;
            memset(it, 0, sizeof *it);
            it->kind = YEYE__ITEM_SAMPLE;
            it->dev_ns = yeye__el_ms(b, s->time) * 1000000 + ((s->flags & YEYE__EL_ADD_OFFSET) ? 500000 : 0);
            for (k = 0; k < 2; k++) {
                uint32_t bit = k == 0 ? YEYE__EL_SAMPLE_LEFT : YEYE__EL_SAMPLE_RIGHT;
                uint16_t mine = (uint16_t)(k == 0 ? YEYE_LEFT : YEYE_RIGHT);
                float x = yeye__el_val(s->gx[k]), y = yeye__el_val(s->gy[k]);
                it->s.x[k] = it->s.y[k] = it->s.pupil[k] = NAN;
                it->s.q[k] = NAN;
                if (!(s->flags & bit)) continue;
                it->tracked |= mine;
                if (x != x || y != y || !(s->pa[k] > 0.0f)) continue;
                it->s.x[k] = x;
                it->s.y[k] = y;
                it->s.pupil[k] = s->pa[k];
                it->s.flags = (uint16_t)(it->s.flags | mine);
            }
            it->s.ppd_x = yeye__el_val(s->rx);
            it->s.ppd_y = yeye__el_val(s->ry);
            if (!b->rate_known) {
                int16_t rate = 0;
                b->rate_known = 1;
                if (b->f.eyelink_mode_data(&rate, NULL, NULL, NULL) == 0 && rate > 0) e->info.rate_hz = rate;
                e->info.eyes = b->f.eyelink_eye_available();
            }
            n++;
        } else if (t == YEYE__EL_LOST_DATA) {
            (void)b->f.eyelink_get_float_data(&b->buf);
            memset(it, 0, sizeof *it);
            it->kind = YEYE__ITEM_GAP;
            it->dev_ns = b->buf.ev.time ? yeye__el_ms(b, b->buf.ev.time) * 1000000 : b->last_full_ms * 1000000;
            n++;
        } else if (t >= YEYE__EL_STARTBLINK && t <= YEYE__EL_ENDFIX) {
            const yeye__el_fevent* v = &b->buf.ev;
            int start;
            if (b->f.eyelink_get_float_data(&b->buf) != t) continue;
            start = t == YEYE__EL_STARTBLINK || t == YEYE__EL_STARTSACC || t == YEYE__EL_STARTFIX;
            memset(it, 0, sizeof *it);
            it->kind = YEYE__ITEM_EVENT;
            it->eye = v->eye == 1 ? (int)YIN_EYE_RIGHT : (int)YIN_EYE_LEFT;
            it->type = start ? YIN_PRESS : YIN_RELEASE;
            it->dev_ns = yeye__el_ms(b, start ? v->sttime : v->entime) * 1000000;
            switch (t) {
            case YEYE__EL_STARTFIX: it->control = YIN_EYE_FIXATION; it->x = v->gstx; it->y = v->gsty; it->value = v->sta; break;
            case YEYE__EL_ENDFIX:   it->control = YIN_EYE_FIXATION; it->x = v->gavx; it->y = v->gavy; it->value = v->ava; break;
            case YEYE__EL_STARTSACC: it->control = YIN_EYE_SACCADE; it->x = v->gstx; it->y = v->gsty; break;
            case YEYE__EL_ENDSACC:  it->control = YIN_EYE_SACCADE; it->x = v->genx; it->y = v->geny; it->value = v->pvel; break;
            default:                it->control = YIN_EYE_BLINK; break;
            }
            it->x = yeye__el_val(it->x);
            it->y = yeye__el_val(it->y);
            it->value = yeye__el_val(it->value);
            if (it->control == YIN_EYE_BLINK) { it->x = it->y = NAN; it->value = 0.0f; }
            if (it->value != it->value) it->value = 0.0f;
            n++;
        }
        /* control items, messages, buttons, fixation updates: counted only */
    }
    return n;
}

static int yeye__el_record(yeye_tracker* e, int on) {
    yeye__el* b = yeye__elb(e);
    if (on) {
        (void)b->f.eyelink_reset_data(1);
        /* lock 1: the tracker's Escape key does not end the recording */
        return b->f.eyelink_data_start((uint16_t)YEYE__EL_RECORD_ALL, 1) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    }
    return b->f.eyelink_data_stop() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_record_poll(yeye_tracker* e) {
    return (yeye__elb(e)->f.eyelink_current_mode() & YEYE__EL_IN_RECORD) ? 1 : 0;
}

static int yeye__el_message(yeye_tracker* e, const char* text, int64_t late_ns, uint32_t* flags, int32_t* sent_ms) {
    yeye__el* b = yeye__elb(e);
    char buf[YEYE_TEXT_MAX + 16];
    int64_t ms = late_ns > 0 ? (late_ns + 500000) / 1000000 : 0;
    uint32_t exectime = 0;
    if (ms > 0x7fffffff) ms = 0x7fffffff;
    *sent_ms = (int32_t)ms;
    if (e->d.msg_offset == YEYE_MSG_EXECTIME) {
        /* the SDK's example: a negative exectime stamps the message earlier */
        exectime = (uint32_t)(0u - (uint32_t)ms);
        snprintf(buf, sizeof buf, "%s", text);
        *flags |= YEYE_MARK_EXECTIME;
    } else if (ms > 0) {
        snprintf(buf, sizeof buf, "%d %s", (int)ms, text);
        *flags |= YEYE_MARK_PREFIX;
    } else {
        snprintf(buf, sizeof buf, "%s", text);
    }
    return b->f.eyelink_send_message_ex(exectime, buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_command(yeye_tracker* e, const char* text) {
    char buf[YEYE_TEXT_MAX];
    snprintf(buf, sizeof buf, "%s", text);
    return yeye__elb(e)->f.eyelink_send_command(buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_command_poll(yeye_tracker* e, char* reply, size_t cap) {
    yeye__el* b = yeye__elb(e);
    char buf[256];
    int r = b->f.eyelink_command_result();
    if (r == YEYE__EL_NO_REPLY) return YEYE__PENDING;
    memset(buf, 0, sizeof buf);
    if (b->f.eyelink_last_message(buf) > 0 && reply && cap) snprintf(reply, cap, "%s", buf);
    return r == YEYE__EL_OK_RESULT ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_file(yeye_tracker* e, int op, const char* a, const char* dest, int64_t* bytes) {
    yeye__el* b = yeye__elb(e);
    char buf[YEYE_PATH_MAX];
    int32_t r;
    snprintf(buf, sizeof buf, "%s", a ? a : "");
    if (op == (int)YEYE_FILE_OPEN) return b->f.open_data_file(buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    if (op == (int)YEYE_FILE_CLOSE) return b->f.close_data_file() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    r = b->f.receive_data_file(buf, dest, 0);
    *bytes = r;
    return r > 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_cal(yeye_tracker* e, int op, int arg, float x, float y) {
    yeye__el* b = yeye__elb(e);
    switch (op) {
    case YEYE__CAL_START:
        b->cal_what = arg;
        b->cal_seen = 0;
        b->cal_vis = 0;
        b->cal_idle_since = 0;
        if (arg == YEYE_CAL_DRIFT) {
            if (b->f.eyelink_driftcorr_start((int16_t)lroundf(x), (int16_t)lroundf(y)) != 0) return YEYE_ERR_TRACKER;
            b->cal_phase = YEYE__ELC_RUN;
        } else if (b->f.eyelink_current_mode() & YEYE__EL_IN_SETUP) {
            if (b->f.eyelink_send_keybutton((uint16_t)(arg == YEYE_CAL_VALIDATE ? 'v' : 'c'), 0, YEYE__EL_KB_PRESS) != 0)
                return YEYE_ERR_TRACKER;
            b->cal_phase = YEYE__ELC_RUN;
        } else {
            if (b->f.eyelink_start_setup() != 0) return YEYE_ERR_TRACKER;
            b->cal_phase = YEYE__ELC_SETUP;
        }
        b->cal_deadline = yeye__now(e) + YRT_S(2);
        return YEYE_OK;
    case YEYE__CAL_ACCEPT:
        return b->f.eyelink_accept_trigger() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    case YEYE__CAL_KEY:
        return b->f.eyelink_send_keybutton((uint16_t)arg, 0, YEYE__EL_KB_PRESS) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    default:   /* STOP: off line ends setup, calibration and drift checks */
        b->cal_phase = YEYE__ELC_NONE;
        return b->f.eyelink_abort() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    }
}

/* The mean and maximum error from a result's text: "ERROR 0.35 avg. 0.81
 * max" (validation), "OFFSET 0.11 deg." (drift check). Locale-free. */
static float yeye__num(const char* s, const char** end) {
    double v = 0.0, f = 0.1;
    int neg = 0, any = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (*s - '0'); s++; any = 1; }
    if (*s == '.') { s++; while (*s >= '0' && *s <= '9') { v += (*s - '0') * f; f *= 0.1; s++; any = 1; } }
    *end = s;
    return any ? (float)(neg ? -v : v) : NAN;
}

static void yeye__cal_errors(const char* m, float* mean, float* max) {
    const char* p = strstr(m, "ERROR");
    const char* q;
    *mean = *max = NAN;
    if (p) {
        float a = yeye__num(p + 5, &q);
        if (strncmp(q, " avg.", 5) == 0) {
            *mean = a;
            a = yeye__num(q + 5, &q);
            if (strncmp(q, " max", 4) == 0) *max = a;
        }
    } else if ((p = strstr(m, "OFFSET")) != NULL) {
        float a = yeye__num(p + 6, &q);
        if (strncmp(q, " deg", 4) == 0) *mean = a;
    }
}

static int yeye__el_cal_poll(yeye_tracker* e, yeye_cal* c) {
    yeye__el* b = yeye__elb(e);
    int mode, r;
    int64_t t = yeye__now(e);
    if (b->cal_phase == YEYE__ELC_NONE) return YEYE_OK;
    mode = b->f.eyelink_current_mode();
    if (b->cal_phase == YEYE__ELC_SETUP) {
        if (mode & YEYE__EL_IN_SETUP) {
            if (b->f.eyelink_send_keybutton((uint16_t)(b->cal_what == YEYE_CAL_VALIDATE ? 'v' : 'c'), 0,
                                            YEYE__EL_KB_PRESS) != 0) {
                c->state = YEYE_CAL_FAILED;
                c->result = -1;
                b->cal_phase = YEYE__ELC_NONE;
                return YEYE_OK;
            }
            b->cal_phase = YEYE__ELC_RUN;
            b->cal_deadline = t + YRT_S(2);
            c->state = YEYE_CAL_SETUP;
        } else if (t >= b->cal_deadline) {
            c->state = YEYE_CAL_FAILED;
            c->result = -1;
            snprintf(c->message, sizeof c->message, "the tracker did not enter its setup mode");
            b->cal_phase = YEYE__ELC_NONE;
        }
        return YEYE_OK;
    }
    /* RUN: a result counts once this procedure showed a target, so the
     * answer of an earlier procedure is not taken for it */
    if (mode & YEYE__EL_IN_TARGET) {
        int16_t tx = 0, ty = 0;
        int vis = b->f.eyelink_target_check(&tx, &ty) != 0;
        b->cal_seen = 1;
        b->cal_idle_since = 0;
        c->state = YEYE_CAL_TARGET;
        if (vis && (!b->cal_vis || tx != b->cal_tx || ty != b->cal_ty)) {
            float x = tx, y = ty;
            yeye__map_point(e, YIN_EYE_BOTH, &x, &y);
            c->x = x;
            c->y = y;
            c->target_seq++;
            b->cal_tx = tx;
            b->cal_ty = ty;
        }
        b->cal_vis = vis;
        c->visible = vis != 0;
    } else {
        c->visible = false;
        b->cal_vis = 0;
        if (!b->cal_seen && t >= b->cal_deadline) {
            c->state = YEYE_CAL_FAILED;
            c->result = -1;
            snprintf(c->message, sizeof c->message, "the tracker showed no target");
            b->cal_phase = YEYE__ELC_NONE;
            return YEYE_OK;
        }
        if (b->cal_seen && !(mode & YEYE__EL_IN_SETUP)) {
            /* the operator left setup on the Host PC */
            if (!b->cal_idle_since) b->cal_idle_since = t;
            else if (t - b->cal_idle_since > YRT_MS(200)) {
                c->state = YEYE_CAL_ABORTED;
                c->result = YEYE__EL_ABORT_RESULT;
                b->cal_phase = YEYE__ELC_NONE;
                return YEYE_OK;
            }
        }
    }
    if (!b->cal_seen) return YEYE_OK;
    r = b->f.eyelink_cal_result();
    if (r == YEYE__EL_NO_REPLY) return YEYE_OK;
    c->result = r;
    c->visible = false;
    memset(c->message, 0, sizeof c->message);
    (void)b->f.eyelink_cal_message(c->message);
    c->message[sizeof c->message - 1] = '\0';
    yeye__cal_errors(c->message, &c->err_mean, &c->err_max);
    c->state = r == YEYE__EL_OK_RESULT ? YEYE_CAL_DONE : r == YEYE__EL_ABORT_RESULT ? YEYE_CAL_ABORTED : YEYE_CAL_FAILED;
    if (r == YEYE__EL_OK_RESULT && b->cal_what == YEYE_CAL_DRIFT) (void)b->f.eyelink_apply_driftcorr();
    b->cal_phase = YEYE__ELC_NONE;
    return YEYE_OK;
}

static const yeye__backend yeye__eyelink = {
    "eyelink", 1000000, yeye__el_load, yeye__el_unload, yeye__el_connect, yeye__el_disconnect, yeye__el_alive,
    yeye__el_probe, yeye__el_read, yeye__el_record, yeye__el_record_poll, yeye__el_message,
    yeye__el_command, yeye__el_command_poll, yeye__el_file, yeye__el_cal, yeye__el_cal_poll
};

/* ======================================================================= *
 *   PUPIL LABS NEON AND CORE: not built in v0.1.0                         *
 * ======================================================================= */

static int yeye__pl_not_built(yeye_tracker* e) {
    snprintf(e->err, sizeof e->err, "ysp_eye: the %s backend is not built in ysp/eye.h v%s",
             yeye_backend_name(e->d.backend), YEYE_VERSION_STRING);
    return YEYE_ERR_NOT_BUILT;
}

static const yeye__backend yeye__pupil_neon = {
    "pupil_neon", 0, yeye__pl_not_built, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
static const yeye__backend yeye__pupil_core = {
    "pupil_core", 0, yeye__pl_not_built, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

static const yeye__backend* yeye__backend_of(int backend) {
    switch (backend) {
    case YEYE_BACKEND_EYELINK:    return &yeye__eyelink;
    case YEYE_BACKEND_PUPIL_NEON: return &yeye__pupil_neon;
    case YEYE_BACKEND_PUPIL_CORE: return &yeye__pupil_core;
    default:                      return NULL;
    }
}

/* ======================================================================= *
 *   THE INSTANCE                                                          *
 * ======================================================================= */

#if defined(YSP_SCREEN_H_INCLUDED)
static void yeye__screen_sink(void* ctx, const yin_event* ev) { (void)ctx; (void)yscr_push_input(ev); }
#endif

static void yeye__set_state(yeye_tracker* e, int s, uint32_t why) {
    yrt_payload u;
    if (e->state == s) return;
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)e->state;
    u.u32[1] = (uint32_t)s;
    u.u32[2] = why;
    u.u32[3] = e->st.opens;
    yeye__rec(e, (uint16_t)YEYE_REC_STATE, yeye__now(e), &u);
    e->state = s;
    e->st.state = s;
}

static void yeye__set_record(yeye_tracker* e, int r, uint32_t why) {
    yrt_payload u;
    if (e->record == r) return;
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)e->record;
    u.u32[1] = (uint32_t)r;
    u.u32[2] = why;
    yeye__rec(e, (uint16_t)YEYE_REC_RECORD, yeye__now(e), &u);
    e->record = r;
    e->st.record = r;
    if (r == YEYE_RECORD_ON) e->record_since = yeye__now(e);
}

static void yeye__fits_open(yeye_tracker* e) {
    yrt_fit_desc fd;
    memset(&fd, 0, sizeof fd);
    fd.mode = YRT_FIT_BRACKET;
    fd.ns_per_tick = 1.0;
    fd.clock_id = e->d.device;
    fd.max_width_ns = e->d.max_width_ns;
    fd.ring = e->d.ring;
    (void)yrt_fit_open(&e->bracket, &fd);
    fd.mode = YRT_FIT_UNBIASED;
    fd.clock_id = 0x10000u + e->d.device;
    fd.max_width_ns = 0;
    (void)yrt_fit_open(&e->sdk, &fd);
    yrt_fit_get(&e->bracket, &e->st.bracket);
    yrt_fit_get(&e->sdk, &e->st.sdk);
}

static void yeye__fits_refresh(yeye_tracker* e) {
    yrt_fit_get(&e->bracket, &e->st.bracket);
    yrt_fit_get(&e->sdk, &e->st.sdk);
}

/* A device time on ysp_rt through the chosen fit, else the other; 0 when
 * neither has a map. flags gets YEYE_SDK_TIME, unc the map's evidence. */
static int64_t yeye__map(yeye_tracker* e, int64_t dev_ns, uint16_t* flags, int64_t* unc) {
    int sdk_first = e->d.clock == YEYE_CLOCK_SDK;
    int k;
    for (k = 0; k < 2; k++) {
        int use_sdk = k == 0 ? sdk_first : !sdk_first;
        const yrt_fit_info* fi = use_sdk ? &e->st.sdk : &e->st.bracket;
        if (!fi->ready) continue;
        if (use_sdk) { *flags = (uint16_t)(*flags | YEYE_SDK_TIME); *unc = fi->spread_ns; }
        else {
            /* a few pairs have not yet covered the reply's quantization: a
             * map from one 1 ms reply is late by up to 1 ms more than its
             * bracket (measured on the fake, docs/eye.md) */
            *unc = fi->width_ns + fi->spread_ns + (fi->points < 8 ? yeye__be(e)->quantum_ns : 0);
        }
        return yrt_fit_map(use_sdk ? &e->sdk : &e->bracket, (uint64_t)dev_ns);
    }
    return 0;
}

/* The device time of a ysp_rt time through a published fit info: 0 when it
 * has no map. */
static int64_t yeye__unmap_info(const yrt_fit_info* fi, int64_t t) {
    if (!fi->ready || fi->ns_per_tick <= 0) return 0;
    return (int64_t)fi->ticks0 + (int64_t)llround((double)(t - fi->t0_ns) / fi->ns_per_tick);
}

static uint16_t yeye__unc_us(int64_t unc_ns) {
    int64_t us = (unc_ns + 999) / 1000;
    return (uint16_t)(us > 65535 ? 65535 : us < 1 ? 1 : us);
}

static void yeye__push(yeye_tracker* e, const yin_event* ev) {
    if (e->d.sink) { e->d.sink(e->d.sink_ctx, ev); e->st.events++; }
    else e->st.no_sink++;
}

static void yeye__event_base(yeye_tracker* e, yin_event* ev, int64_t t, int64_t dev_ns, uint16_t unc) {
    memset(ev, 0, sizeof *ev);
    ev->t = t;
    ev->device = e->d.device;
    ev->kind = (uint8_t)YIN_KIND_EYE;
    ev->flags = (uint8_t)YIN_DEVTICKS;
    ev->unc_us = unc;
    ev->ticks = (uint32_t)(uint64_t)(dev_ns / 1000);
}

/* One item's time: mapped, clamped at the arrival. */
static int64_t yeye__stamp(yeye_tracker* e, int64_t dev_ns, int64_t t_read, uint16_t* flags, uint16_t* unc) {
    int64_t unc_ns = 0;
    int64_t t = yeye__map(e, dev_ns, flags, &unc_ns);
    if (t == 0) {
        *flags = (uint16_t)(*flags | YEYE_HOST_TIME);
        *unc = (uint16_t)YIN_UNC_MAX;
        return t_read;
    }
    *unc = yeye__unc_us(unc_ns);
    if (t > t_read) { t = t_read; e->st.clamped++; }
    return t;
}

static void yeye__emit_sample(yeye_tracker* e, yeye__item* it, int64_t t_read, yeye_sample* last) {
    yeye_sample* s = &it->s;
    uint16_t unc = 0, tf = 0;
    int k;
    s->dev_ns = it->dev_ns;
    s->t = yeye__stamp(e, it->dev_ns, t_read, &tf, &unc);
    s->flags = (uint16_t)(s->flags | tf);
    s->unc_us = unc;
    s->seq = ++e->seq_no;
    for (k = 0; k < 2; k++) {
        uint32_t mine = k == 0 ? YEYE_LEFT : YEYE_RIGHT;
        if ((s->flags & mine) && e->d.map) {
            yeye__map_point(e, k, &s->x[k], &s->y[k]);
            s->flags = (uint16_t)(s->flags | YEYE_MAPPED);
        }
        /* PROXIMITY: a tracked eye's validity changes */
        if (it->tracked & mine) {
            uint32_t now_valid = (s->flags & mine) ? mine : 0u;
            if (!(e->prox_known & mine) || (e->prox & mine) != now_valid) {
                if (e->prox_known & mine) {
                    yin_event ev;
                    yeye__event_base(e, &ev, s->t, s->dev_ns, s->unc_us);
                    ev.type = (uint8_t)YIN_PROXIMITY;
                    ev.control = YIN_EYE_GAZE;
                    ev.code = (uint32_t)k;
                    ev.value = now_valid ? 1.0f : 0.0f;
                    yeye__push(e, &ev);
                }
                e->prox_known |= mine;
                e->prox = (e->prox & ~mine) | now_valid;
            }
        }
        if (e->d.gaze_events && (s->flags & mine)) {
            yin_event ev;
            yeye__event_base(e, &ev, s->t, s->dev_ns, s->unc_us);
            ev.type = (uint8_t)YIN_SAMPLE;
            ev.control = YIN_EYE_GAZE;
            ev.code = (uint32_t)k;
            ev.x = s->x[k];
            ev.y = s->y[k];
            ev.value = s->pupil[k];
            ev.aux = (float)s->seq;
            yeye__push(e, &ev);
        }
    }
    e->st.samples++;
    e->st.latency_ns = t_read - s->t;
    if (!(s->flags & YEYE_HOST_TIME) && e->st.latency_ns > e->st.latency_max_ns) e->st.latency_max_ns = e->st.latency_ns;
    if (e->d.stream && !yeye__stream_put(e->d.stream, s)) e->st.dropped++;
    *last = *s;
}

static void yeye__emit_event(yeye_tracker* e, const yeye__item* it, int64_t t_read) {
    yin_event ev;
    uint16_t unc = 0, tf = 0;
    float x = it->x, y = it->y;
    int64_t t = yeye__stamp(e, it->dev_ns, t_read, &tf, &unc);
    yeye__event_base(e, &ev, t, it->dev_ns, unc);
    ev.type = (uint8_t)it->type;
    ev.control = it->control;
    ev.code = (uint32_t)it->eye;
    if (x == x && y == y) yeye__map_point(e, it->eye, &x, &y);
    ev.x = x;
    ev.y = y;
    ev.value = it->value;
    yeye__push(e, &ev);
}

static void yeye__read_all(yeye_tracker* e, int64_t t_read_unused) {
    const yeye__backend* be = yeye__be(e);
    yeye__item items[64];
    yeye_sample last;
    int have_last = 0, rounds;
    (void)t_read_unused;
    memset(&last, 0, sizeof last);
    /* bounded: a reader that falls behind catches up over several steps */
    for (rounds = 0; rounds < 64; rounds++) {
        int n = be->read(e, items, 64), i;
        int64_t t_read = yeye__now(e);
        if (n <= 0) break;
        e->st.last_rx_ns = t_read;
        for (i = 0; i < n; i++) {
            if (items[i].kind == YEYE__ITEM_SAMPLE) { yeye__emit_sample(e, &items[i], t_read, &last); have_last = 1; }
            else if (items[i].kind == YEYE__ITEM_EVENT) yeye__emit_event(e, &items[i], t_read);
            else {
                yrt_payload u;
                memset(&u, 0, sizeof u);
                u.i64[0] = items[i].dev_ns;
                e->st.link_gaps++;
                yeye__rec(e, (uint16_t)YEYE_REC_DATA_GAP, t_read, &u);
            }
        }
        if (n < 64) break;
    }
    /* the newest slot once per batch: one write of its lines for the
     * frame thread's reads, not one per sample */
    if (have_last) yeye__newest_put(e, &last);
    if (e->st.dropped && e->d.stream) {
        int64_t t = yeye__now(e);
        if (t - e->last_drop_rec >= YRT_S(1)) {
            yrt_payload u;
            memset(&u, 0, sizeof u);
            u.u64[0] = e->st.dropped;
            yeye__rec(e, (uint16_t)YEYE_REC_DROP, t, &u);
            e->last_drop_rec = t;
        }
    }
}

static void yeye__probe(yeye_tracker* e) {
    int64_t dev = 0, t0 = 0, t1 = 0, sdev = 0, sdt = 0, sdw = 0;
    int bracket = yeye__now(e) >= e->next_bracket;
    int bits = yeye__be(e)->probe(e, bracket, &dev, &t0, &t1, &sdev, &sdt, &sdw);
    if (bracket) e->st.probes++;
    if (bits & YEYE__PROBE_BRACKET) (void)yrt_fit_add(&e->bracket, (uint64_t)dev, t1, t1 - t0);
    if (bits & YEYE__PROBE_TIMEOUT) {
        /* a request without a reply spun its 5 ms: the next request waits a
         * second, so a tracker that does not answer costs 0.5 % of a core,
         * not a quarter; the SDK's estimate keeps its pace */
        e->st.probe_timeouts++;
        e->next_bracket = yeye__now(e) + YRT_S(1);
    }
    if (bits & YEYE__PROBE_SDK) (void)yrt_fit_add(&e->sdk, (uint64_t)sdev, sdt, 0);
    yeye__fits_refresh(e);
}

static void yeye__clocks_rec(yeye_tracker* e, int64_t t) {
    yrt_payload u;
    int64_t d = 0;
    if (e->st.bracket.ready && e->st.sdk.ready) {
        /* both maps at one device time: the tracker's time now by BRACKET */
        int64_t dev = yeye__unmap_info(&e->st.bracket, t);
        d = yrt_fit_map(&e->bracket, (uint64_t)dev) - yrt_fit_map(&e->sdk, (uint64_t)dev);
    }
    e->st.bracket_minus_sdk_ns = d;
    memset(&u, 0, sizeof u);
    u.i64[0] = d;
    u.i64[1] = e->st.bracket.width_ns;
    u.i64[2] = e->st.sdk.spread_ns;
    u.i64[3] = e->st.latency_ns;
    u.u32[8] = e->st.bracket.pairs;
    u.u32[9] = (uint32_t)e->st.probe_timeouts;
    yeye__rec(e, (uint16_t)YEYE_REC_CLOCKS, t, &u);
}

/* --- the threads' policy -------------------------------------------------------- */

/* SCHED_OTHER for the calling thread: libeyelink_core's open asks for
 * SCHED_RR 99 and starts a thread of its own, which a SCHED_DEADLINE
 * caller could not (docs/eye.md, "The library's scheduling"). */
static void yeye__thread_normal(void) {
#if !defined(_WIN32)
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    (void)pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
#endif
}

/* Requests: the slot's states and operations */
#define YEYE__REQ_FREE    0
#define YEYE__REQ_QUEUED  1
#define YEYE__REQ_RUNNING 2
#define YEYE__REQ_DONE    3

#define YEYE__OP_COMMAND      1
#define YEYE__OP_RECORD_START 2
#define YEYE__OP_RECORD_STOP  3
#define YEYE__OP_FILE_OPEN    4
#define YEYE__OP_FILE_CLOSE   5
#define YEYE__OP_FILE_RECEIVE 6
#define YEYE__OP_CAL_START    7
#define YEYE__OP_CAL_STOP     8

/* --- the lifecycle ------------------------------------------------------------------ */

static void yeye__publish(yeye_tracker* e) {
    yeye__lock(yeye__mx(e));
    e->snap = e->st;
    e->info_snap = e->info;
    /* a calibration the reader has not taken yet: yeye_cal_start() showed
     * STARTING, and the last procedure's result must not come back over it */
    if (!(e->req.state == YEYE__REQ_QUEUED && e->req.op == YEYE__OP_CAL_START)) e->cal_snap = e->cal;
    yeye__unlock(yeye__mx(e));
}

static void yeye__cal_end_rec(yeye_tracker* e) {
    yrt_payload u;
    int64_t t = yeye__now(e);
    memset(&u, 0, sizeof u);
    u.i32[0] = e->cal.what;
    u.i32[1] = e->cal.result;
    u.f32[2] = e->cal.err_mean;
    u.f32[3] = e->cal.err_max;
    yeye__rec(e, (uint16_t)YEYE_REC_CAL, t, &u);
    if (e->cal.message[0]) yeye__text(e, t, "cal", e->cal.message);
}

static int yeye__cal_active(const yeye_tracker* e) {
    return e->cal.state == YEYE_CAL_STARTING || e->cal.state == YEYE_CAL_SETUP || e->cal.state == YEYE_CAL_TARGET;
}

static void yeye__lose(yeye_tracker* e, uint32_t why) {
    yeye__be(e)->disconnect(e, e->record == YEYE_RECORD_ON || e->record == YEYE_RECORD_STARTING);
    yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_LOST);
    if (yeye__cal_active(e)) {
        e->cal.state = YEYE_CAL_ABORTED;
        e->cal.visible = false;
        e->cal.result = -1;
        yeye__cal_end_rec(e);
    }
    e->lost_at = e->st.last_rx_ns;
    e->next_try = yeye__after(yeye__now(e), e->d.retry_ns);
    yeye__set_state(e, YEYE_LOST, why);
}

static void yeye__try_connect(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    yeye_info info = e->info;
    yrt_payload u;
    int64_t t;
    int rc;
    e->next_try = yeye__after(yeye__now(e), e->d.retry_ns);
    if (e->have_thread) yeye__thread_normal();
    rc = be->connect(e, &info);
    if (rc == YEYE__FATAL) {
        yeye__lock(yeye__mx(e));
        if (!e->err[0]) snprintf(e->err, sizeof e->err, "ysp_eye: the tracker was refused");
        yeye__unlock(yeye__mx(e));
        yeye__text(e, yeye__now(e), "failed", e->err);
        yeye__set_state(e, YEYE_FAILED, YEYE_WHY_WRONG_DEVICE);
        return;
    }
    if (rc < 0) return;
    if (e->have_thread && !e->d.no_elevate) (void)yrt_thread_elevate(NULL);
    e->info = info;
    e->st.opens++;
    /* a new connection: the tracker's clock may have restarted */
    yeye__fits_open(e);
    e->prox = e->prox_known = 0;
    t = yeye__now(e);
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)e->d.backend;
    u.u32[1] = (uint32_t)info.kind;
    u.i32[2] = info.eyes;
    u.u32[3] = (uint32_t)info.rate_hz;
    yeye__rec(e, (uint16_t)YEYE_REC_IDENT, t, &u);
    yeye__text(e, t, "model", info.model);
    yeye__text(e, t, "lib", info.lib);
    yeye__text(e, t, "path", info.lib_path);
    if (e->state == YEYE_LOST) {
        memset(&u, 0, sizeof u);
        u.i64[0] = e->lost_at;
        u.i64[1] = t;
        yeye__rec(e, (uint16_t)YEYE_REC_GAP, t, &u);
    }
    e->st.last_rx_ns = t;
    e->rate_t0 = t;
    e->rate_n0 = e->st.samples;
    e->next_probe = t;
    e->next_bracket = t;
    e->next_mode = t;
    e->next_clock_rec = t + YRT_S(1);
    yeye__set_state(e, YEYE_RUNNING, YEYE_WHY_OPENED);
    if (be->record_poll && be->record_poll(e) == 1) yeye__set_record(e, YEYE_RECORD_ON, YEYE_WHY_TRACKER);
}

/* --- marks ----------------------------------------------------------------------------- */

#define YEYE__Q_MARK   1u
#define YEYE__Q_KEY    2u
#define YEYE__Q_ACCEPT 3u

static int yeye__enqueue(yeye_tracker* e, uint32_t kind, const char* text, size_t n, int64_t t, uint32_t arg) {
    yeye__mark_slot* q;
    uint32_t seq;
    yeye__lock(yeye__qmx(e));
    if (e->q_n >= YEYE_QUEUE) { yeye__unlock(yeye__qmx(e)); return YEYE_ERR_FULL; }
    q = &e->q[(e->q_head + e->q_n) % YEYE_QUEUE];
    seq = kind == YEYE__Q_MARK ? ++e->mark_seq : 0u;
    q->t = t;
    q->kind = kind;
    q->seq = seq;
    q->flags = 0;
    q->n = kind == YEYE__Q_MARK ? (uint32_t)n : arg;
    if (kind == YEYE__Q_MARK) { memcpy(q->text, text, n); q->text[n] = '\0'; }
    e->q_n++;
    yeye__unlock(yeye__qmx(e));
    return kind == YEYE__Q_MARK ? (int)(seq & 0x7fffffffu) : YEYE_OK;
}

YEYE_API int yeye_mark(yeye_tracker* e, const char* text, int64_t t_ns) {
    size_t n;
    if (!e || !e->started) return YEYE_ERR_STATE;
    if (!text || t_ns < 0) return YEYE_ERR_ARG;
    if (!yeye__be(e)->message) return YEYE_ERR_NA;
    n = strlen(text);
    if (n >= YEYE_TEXT_MAX) return YEYE_ERR_ARG;
    return yeye__enqueue(e, YEYE__Q_MARK, text, n, t_ns > 0 ? t_ns : yeye__now(e), 0u);
}

static void yeye__send_mark(yeye_tracker* e, const yeye__mark_slot* m) {
    yrt_payload u;
    int64_t t0, t1, dev;
    uint32_t flags = 0;
    int32_t sent_ms = 0;
    int rc;
    const yrt_fit_info* fi = e->d.clock == YEYE_CLOCK_SDK && e->st.sdk.ready ? &e->st.sdk
                           : e->st.bracket.ready ? &e->st.bracket : &e->st.sdk;
    dev = yeye__unmap_info(fi, m->t);
    if (!fi->ready) flags |= YEYE_MARK_NOMAP;
    t0 = yeye__now(e);
    rc = yeye__be(e)->message ? yeye__be(e)->message(e, m->text, t0 - m->t, &flags, &sent_ms) : YEYE_ERR_NA;
    t1 = yeye__now(e);
    if (rc != YEYE_OK) { flags |= YEYE_MARK_FAILED; e->st.marks_failed++; }
    else e->st.marks++;
    memset(&u, 0, sizeof u);
    u.i64[0] = t0;
    u.i64[1] = t1;
    u.i64[2] = dev;
    u.i64[3] = m->t;
    u.i32[8] = sent_ms;
    u.u16[18] = (uint16_t)flags;
    u.u16[19] = (uint16_t)m->seq;
    yeye__rec(e, (uint16_t)YEYE_REC_MARK, t0, &u);
    yeye__text(e, t0, "mark", m->text);
}

/* Marks whose time has passed, keys and accepts: in order. */
static void yeye__drain_queue(yeye_tracker* e) {
    for (;;) {
        yeye__mark_slot m;
        int64_t t = yeye__now(e);
        yeye__lock(yeye__qmx(e));
        if (e->q_n == 0 || (e->q[e->q_head].kind == YEYE__Q_MARK && e->q[e->q_head].t > t)) {
            yeye__unlock(yeye__qmx(e));
            return;
        }
        m = e->q[e->q_head];
        e->q_head = (e->q_head + 1u) % YEYE_QUEUE;
        e->q_n--;
        yeye__unlock(yeye__qmx(e));
        if (m.kind == YEYE__Q_MARK) yeye__send_mark(e, &m);
        else if (yeye__be(e)->cal) {
            (void)yeye__be(e)->cal(e, m.kind == YEYE__Q_KEY ? YEYE__CAL_KEY : YEYE__CAL_ACCEPT, (int)m.n, 0.0f, 0.0f);
        }
    }
}

/* --- requests ----------------------------------------------------------------------------- */

static void yeye__finish(yeye_tracker* e, int rc) {
    yeye__lock(yeye__mx(e));
    e->req.result = rc;
    e->req.state = e->req.waiter ? YEYE__REQ_DONE : YEYE__REQ_FREE;
    e->st.last_result = rc;
    yeye__unlock(yeye__mx(e));
}

static void yeye__file_rec(yeye_tracker* e, int op, int rc, int64_t bytes, const char* name) {
    yrt_payload u;
    int64_t t = yeye__now(e);
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)op;
    u.i32[1] = rc;
    u.i64[1] = bytes;
    yeye__rec(e, (uint16_t)YEYE_REC_FILE, t, &u);
    if (name && name[0]) yeye__text(e, t, "file", name);
}

static void yeye__command_rec(yeye_tracker* e, int rc) {
    yrt_payload u;
    int64_t t = yeye__now(e);
    memset(&u, 0, sizeof u);
    u.i32[0] = rc;
    yeye__rec(e, (uint16_t)YEYE_REC_COMMAND, t, &u);
    yeye__text(e, t, "cmd", e->req.a);
    if (e->req.reply[0]) yeye__text(e, t, "reply", e->req.reply);
}

/* The request: started when taken, then advanced at each step until it
 * finishes. The lock covers the handover only, never a library call. */
static void yeye__step_request(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    yeye__req* r = &e->req;
    int64_t t = yeye__now(e);
    int state, rc;
    yeye__lock(yeye__mx(e));
    state = r->state;
    if (state == YEYE__REQ_QUEUED) r->state = YEYE__REQ_RUNNING;
    yeye__unlock(yeye__mx(e));
    if (state == YEYE__REQ_QUEUED) {
        r->deadline = yeye__after(t, r->timeout_ns > 0 ? r->timeout_ns : YRT_S(5));
        if (e->state != YEYE_RUNNING) {
            if (r->op == YEYE__OP_RECORD_STOP || r->op == YEYE__OP_CAL_STOP) yeye__finish(e, YEYE_OK);
            else yeye__finish(e, YEYE_ERR_STATE);
            return;
        }
        switch (r->op) {
        case YEYE__OP_COMMAND:
            rc = be->command(e, r->a);
            if (rc != YEYE_OK) { yeye__command_rec(e, rc); yeye__finish(e, rc); }
            return;
        case YEYE__OP_RECORD_START:
            if (!be->record) { yeye__finish(e, YEYE_ERR_NA); return; }
            if (e->record == YEYE_RECORD_ON) { yeye__finish(e, YEYE_OK); return; }
            rc = be->record(e, 1);
            if (rc != YEYE_OK) { yeye__finish(e, rc); return; }
            yeye__set_record(e, YEYE_RECORD_STARTING, YEYE_WHY_CALLER);
            return;
        case YEYE__OP_RECORD_STOP:
            if (!be->record) { yeye__finish(e, YEYE_ERR_NA); return; }
            if (e->record == YEYE_RECORD_OFF) { yeye__finish(e, YEYE_OK); return; }
            rc = be->record(e, 0);
            if (rc != YEYE_OK) { yeye__finish(e, rc); return; }
            yeye__set_record(e, YEYE_RECORD_STOPPING, YEYE_WHY_CALLER);
            return;
        case YEYE__OP_FILE_OPEN:
        case YEYE__OP_FILE_CLOSE:
        case YEYE__OP_FILE_RECEIVE: {
            int op = r->op == YEYE__OP_FILE_OPEN ? (int)YEYE_FILE_OPEN
                   : r->op == YEYE__OP_FILE_CLOSE ? (int)YEYE_FILE_CLOSE : (int)YEYE_FILE_RECEIVE;
            int64_t bytes = 0;
            rc = be->file ? be->file(e, op, r->a, r->b, &bytes) : YEYE_ERR_NA;
            if (rc == YEYE_OK && op == (int)YEYE_FILE_OPEN) e->file_open = 1;
            if (rc == YEYE_OK && op == (int)YEYE_FILE_CLOSE) e->file_open = 0;
            r->value = bytes;
            yeye__file_rec(e, op, rc, bytes, r->a);
            yeye__finish(e, rc);
            return;
        }
        case YEYE__OP_CAL_START:
            memset(&e->cal, 0, sizeof e->cal);
            e->cal.what = r->what;
            e->cal.err_mean = e->cal.err_max = NAN;
            rc = be->cal(e, YEYE__CAL_START, r->what, r->x, r->y);
            e->cal.state = rc == YEYE_OK ? YEYE_CAL_STARTING : YEYE_CAL_FAILED;
            if (rc != YEYE_OK) { e->cal.result = -1; yeye__cal_end_rec(e); }
            yeye__finish(e, rc);
            return;
        case YEYE__OP_CAL_STOP:
            rc = be->cal(e, YEYE__CAL_STOP, 0, 0.0f, 0.0f);
            if (yeye__cal_active(e)) {
                e->cal.state = YEYE_CAL_ABORTED;
                e->cal.visible = false;
                e->cal.result = YEYE__EL_ABORT_RESULT;
                yeye__cal_end_rec(e);
            }
            yeye__finish(e, rc);
            return;
        default:
            yeye__finish(e, YEYE_ERR_ARG);
            return;
        }
    }
    if (state != YEYE__REQ_RUNNING || r->state != YEYE__REQ_RUNNING) return;
    /* a request in progress */
    if (e->state != YEYE_RUNNING) {
        yeye__finish(e, r->op == YEYE__OP_RECORD_STOP ? YEYE_OK : YEYE_ERR_STATE);
        return;
    }
    switch (r->op) {
    case YEYE__OP_COMMAND:
        rc = be->command_poll(e, r->reply, sizeof r->reply);
        if (rc == YEYE__PENDING && t < r->deadline) return;
        if (rc == YEYE__PENDING) rc = YEYE_ERR_TIMEOUT;
        yeye__command_rec(e, rc);
        yeye__finish(e, rc);
        return;
    case YEYE__OP_RECORD_START:
        if (be->record_poll(e) == 1) { yeye__set_record(e, YEYE_RECORD_ON, YEYE_WHY_CALLER); yeye__finish(e, YEYE_OK); }
        else if (t >= r->deadline) { yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_TRACKER); yeye__finish(e, YEYE_ERR_TIMEOUT); }
        return;
    case YEYE__OP_RECORD_STOP:
        if (be->record_poll(e) == 0) { yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_CALLER); yeye__finish(e, YEYE_OK); }
        else if (t >= r->deadline) yeye__finish(e, YEYE_ERR_TIMEOUT);
        return;
    default:
        return;
    }
}

/* The caller's side: queue, and wait up to timeout_ns for the answer. */
static int yeye__request(yeye_tracker* e, int op, const char* a, const char* b, int what, float x, float y,
                         int64_t timeout_ns, char* reply, size_t cap, int64_t* value) {
    int64_t end;
    if (!e) return YEYE_ERR_ARG;
    if (!e->started) {
        snprintf(e->err, sizeof e->err, "ysp_eye: not open");
        return YEYE_ERR_STATE;
    }
    yeye__lock(yeye__mx(e));
    if (e->req.state != YEYE__REQ_FREE) {
        yeye__unlock(yeye__mx(e));
        snprintf(e->err, sizeof e->err, "ysp_eye: another request is in progress");
        return YEYE_ERR_BUSY;
    }
    memset(&e->req, 0, sizeof e->req);
    e->req.op = op;
    snprintf(e->req.a, sizeof e->req.a, "%s", a ? a : "");
    snprintf(e->req.b, sizeof e->req.b, "%s", b ? b : "");
    e->req.what = what;
    e->req.x = x;
    e->req.y = y;
    e->req.timeout_ns = timeout_ns;
    e->req.waiter = timeout_ns > 0;
    e->req.state = YEYE__REQ_QUEUED;
    yeye__unlock(yeye__mx(e));
    if (timeout_ns <= 0) return YEYE_OK;
    end = yeye__after(yeye__now(e), timeout_ns);
    for (;;) {
        int64_t before = yeye__now(e), now;
        if (e->d.manual) (void)yeye_poll(e);
        yeye__lock(yeye__mx(e));
        if (e->req.state == YEYE__REQ_DONE) {
            int rc = e->req.result;
            if (reply && cap) snprintf(reply, cap, "%s", e->req.reply);
            if (value) *value = e->req.value;
            if (rc < 0) snprintf(e->err, sizeof e->err, "ysp_eye: %s%s%.200s", yeye_strerror(rc),
                                 e->req.reply[0] ? ": " : "", e->req.reply);
            e->req.state = YEYE__REQ_FREE;
            yeye__unlock(yeye__mx(e));
            return rc;
        }
        now = yeye__now(e);
        if (now >= end || (e->d.now && now == before)) {
            e->req.waiter = 0;   /* the reader frees the slot when it finishes */
            yeye__unlock(yeye__mx(e));
            snprintf(e->err, sizeof e->err, "ysp_eye: no answer within the wait");
            return YEYE_ERR_TIMEOUT;
        }
        yeye__unlock(yeye__mx(e));
        if (!e->d.manual && !e->d.now) yeye__nap(200000);
    }
}

/* --- the reader ------------------------------------------------------------------------------ */

static void yeye__running(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    int64_t t = yeye__now(e);
    /* the simulation has no tracker clock: no probes */
    if (t >= e->next_probe && !e->info.dummy) {
        yeye__probe(e);
        /* a random 0 to 10 ms, so the probes do not lock to a period of
         * the tracker's or the network's (Psychtoolbox's CedrusResponseBox) */
        e->rng = e->rng * 6364136223846793005ull + 1442695040888963407ull;
        e->next_probe = yeye__now(e) + e->d.probe_ns + (int64_t)((e->rng >> 33) % 10000000u);
    }
    yeye__read_all(e, t);
    t = yeye__now(e);
    if (t >= e->next_mode) {
        e->next_mode = t + YRT_MS(50);
        if (!be->alive(e)) { yeye__lose(e, YEYE_WHY_DISCONNECTED); return; }
        if (e->record == YEYE_RECORD_ON && be->record_poll && be->record_poll(e) == 0)
            yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_TRACKER);
    }
    if (e->record == YEYE_RECORD_ON && e->d.silent_ns > 0 && !e->d.dummy) {
        int64_t since = e->st.last_rx_ns > e->record_since ? e->st.last_rx_ns : e->record_since;
        if (t - since > e->d.silent_ns) { yeye__lose(e, YEYE_WHY_SILENT); return; }
    }
    if (yeye__cal_active(e) && be->cal_poll) {
        int was = e->cal.state;
        (void)be->cal_poll(e, &e->cal);
        if (e->cal.state != was && (e->cal.state == YEYE_CAL_DONE || e->cal.state == YEYE_CAL_FAILED ||
                                    e->cal.state == YEYE_CAL_ABORTED))
            yeye__cal_end_rec(e);
    }
    if (t >= e->next_clock_rec) {
        yeye__clocks_rec(e, t);
        e->next_clock_rec = t + YRT_S(1);
    }
    if (t - e->rate_t0 >= YRT_S(1)) {
        e->st.measured_hz = (double)(e->st.samples - e->rate_n0) * 1e9 / (double)(t - e->rate_t0);
        e->rate_t0 = t;
        e->rate_n0 = e->st.samples;
    }
}

static void yeye__step(yeye_tracker* e) {
    int64_t t0 = yeye__now(e);
    if (e->state == YEYE_OPENING || e->state == YEYE_LOST) {
        if (t0 >= e->next_try) yeye__try_connect(e);
    } else if (e->state == YEYE_RUNNING) {
        yeye__running(e);
    }
    if (e->state == YEYE_RUNNING) yeye__drain_queue(e);
    yeye__step_request(e);
    e->st.busy_ns += yeye__now(e) - t0;
    yeye__publish(e);
}

static bool yeye__stopping(yeye_tracker* e) {
    int s;
    yeye__lock(yeye__mx(e));
    s = e->stop;
    yeye__unlock(yeye__mx(e));
    return s != 0;
}

#if defined(_WIN32)
static DWORD WINAPI yeye__thread(LPVOID arg)
#else
static void* yeye__thread(void* arg)
#endif
{
    yeye_tracker* e = (yeye_tracker*)arg;
    while (!yeye__stopping(e)) {
        yeye__step(e);
        if (e->state == YEYE_OPENING || e->state == YEYE_LOST) {
            int64_t w = e->next_try - yeye__now(e);
            if (w > YRT_MS(20)) w = YRT_MS(20);   /* close stays prompt */
            if (w > 0) yeye__nap(w);
        } else {
            yeye__nap(e->d.poll_ns);
        }
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* --- open, close, the public calls ------------------------------------------------------------- */

static bool yeye__name_ok(const char* s) {
    size_t n = 0;
    const char* dot = strchr(s, '.');
    if (dot && strcmp(dot, ".edf") != 0 && strcmp(dot, ".EDF") != 0) return false;
    for (; *s && s != dot; s++, n++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c == '_' && n > 0)))
            return false;
    }
    return n >= 1 && n <= 8;
}

YEYE_API const char* yeye_error(const yeye_tracker* e) { return e ? e->err : "ysp_eye: NULL tracker"; }

YEYE_API bool yeye_open(yeye_tracker* e, const yeye_desc* desc) {
    const yeye__backend* be;
    int rc;
    if (!e) return false;
    memset(e, 0, sizeof *e);
#define YEYE__FAIL(...) do { snprintf(e->err, sizeof e->err, "ysp_eye: " __VA_ARGS__); return false; } while (0)
    if (!desc) YEYE__FAIL("NULL desc");
    be = yeye__backend_of(desc->backend);
    if (!be) YEYE__FAIL("desc.backend must be YEYE_BACKEND_EYELINK, _PUPIL_NEON or _PUPIL_CORE");
    if (desc->device == 0) YEYE__FAIL("desc.device must be > 0 (0 means unknown in ysp/input.h)");
    if (desc->role && strlen(desc->role) >= sizeof e->role_buf) YEYE__FAIL("desc.role: at most 31 characters");
    if (desc->address && strlen(desc->address) >= sizeof e->addr_buf) YEYE__FAIL("desc.address: at most 63 characters");
    if (desc->lib_path && strlen(desc->lib_path) >= sizeof e->path_buf) YEYE__FAIL("desc.lib_path: at most 259 characters");
    if (desc->clock != YEYE_CLOCK_BRACKET && desc->clock != YEYE_CLOCK_SDK) YEYE__FAIL("desc.clock: YEYE_CLOCK_BRACKET or _SDK");
    if (desc->msg_offset != YEYE_MSG_TEXT && desc->msg_offset != YEYE_MSG_EXECTIME)
        YEYE__FAIL("desc.msg_offset: YEYE_MSG_TEXT or _EXECTIME");
    if (desc->screen_w < 0 || desc->screen_h < 0 || desc->screen_w > 32767 || desc->screen_h > 32767)
        YEYE__FAIL("desc.screen_w, screen_h: 0 to 32767");
    if (desc->port < 0 || desc->port > 65535) YEYE__FAIL("desc.port: 0 to 65535");
    if (desc->stream && !desc->stream->rec) YEYE__FAIL("desc.stream is not initialized (yeye_stream_init)");
    if (desc->probe_ns < 0 || desc->max_width_ns < 0 || desc->retry_ns < 0 || desc->poll_ns < 0)
        YEYE__FAIL("desc.probe_ns, max_width_ns, retry_ns and poll_ns must be >= 0");
    e->d = *desc;
    /* the reader reads them again at every reconnect: the caller's strings
     * need not outlive this call */
    snprintf(e->role_buf, sizeof e->role_buf, "%s", desc->role && desc->role[0] ? desc->role : "eye");
    snprintf(e->addr_buf, sizeof e->addr_buf, "%s", desc->address && desc->address[0] ? desc->address : "100.1.1.1");
    snprintf(e->path_buf, sizeof e->path_buf, "%s", desc->lib_path ? desc->lib_path : "");
    e->d.role = e->role_buf;
    e->d.address = e->addr_buf;
    e->d.lib_path = e->path_buf;
    if (e->d.probe_ns == 0) e->d.probe_ns = YRT_MS(20);
    if (e->d.max_width_ns == 0) e->d.max_width_ns = YRT_MS(2);
    if (e->d.retry_ns == 0) e->d.retry_ns = YRT_S(1);
    if (e->d.silent_ns == 0) e->d.silent_ns = YRT_S(1);
    if (e->d.poll_ns == 0) e->d.poll_ns = YRT_US(500);
#if defined(YSP_SCREEN_H_INCLUDED)
    if (!e->d.sink) e->d.sink = yeye__screen_sink;
#endif
    e->be = be;
    e->info.backend = desc->backend;
    rc = be->load(e);
    if (rc != YEYE_OK) {
        if (be->unload) be->unload(e);
        if (!e->err[0]) snprintf(e->err, sizeof e->err, "ysp_eye: %s", yeye_strerror(rc));
        e->be = NULL;
        return false;
    }
    yeye__lock_init(yeye__mx(e));
    yeye__lock_init(yeye__qmx(e));
    yeye__fits_open(e);
    e->rng = (uint64_t)yeye__now(e) ^ 0x9E3779B97F4A7C15ull;
    e->state = YEYE_CLOSED;
    e->st.latency_ns = 0;
    e->cal.err_mean = e->cal.err_max = NAN;
    {
        int64_t t = yeye__now(e);
        yeye__text(e, t, "role", e->d.role);
        yeye__text(e, t, "backend", be->name);
        if (desc->backend == YEYE_BACKEND_EYELINK) yeye__text(e, t, "address", e->d.dummy ? "(simulation)" : e->d.address);
    }
    yeye__set_state(e, YEYE_OPENING, YEYE_WHY_START);
    e->next_try = yeye__now(e);
    e->started = 1;
    yeye__publish(e);
    if (e->d.manual) return true;
#if defined(_WIN32)
    {
        HANDLE h = CreateThread(NULL, 0, yeye__thread, e, 0, NULL);
        if (h) { memcpy(e->thread_mem.b, &h, sizeof h); e->have_thread = 1; }
    }
#else
    {
        pthread_t th;
        pthread_attr_t a;
        struct sched_param sp;
        int made = 0;
        typedef char yeye__thread_fits[sizeof(pthread_t) <= sizeof e->thread_mem ? 1 : -1];
        (void)sizeof(yeye__thread_fits);
        /* SCHED_OTHER, not the creator's policy: opened by an elevated frame
         * thread, the reader would run SCHED_FIFO before its connect
         * (docs/rt.md, "Inherited policy"). It elevates itself after. */
        memset(&sp, 0, sizeof sp);
        e->have_thread = 1;   /* before the thread reads it */
        if (pthread_attr_init(&a) == 0) {
            if (pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED) == 0 &&
                pthread_attr_setschedpolicy(&a, SCHED_OTHER) == 0 && pthread_attr_setschedparam(&a, &sp) == 0)
                made = pthread_create(&th, &a, yeye__thread, e) == 0;
            pthread_attr_destroy(&a);
        }
        if (made || pthread_create(&th, NULL, yeye__thread, e) == 0) memcpy(e->thread_mem.b, &th, sizeof th);
        else e->have_thread = 0;
    }
#endif
    if (!e->have_thread) {
        yeye__lock_free(yeye__qmx(e));
        yeye__lock_free(yeye__mx(e));
        be->unload(e);
        e->started = 0;
        YEYE__FAIL("the reader thread did not start");
    }
#undef YEYE__FAIL
    return true;
}

YEYE_API void yeye_close(yeye_tracker* e) {
    const yeye__backend* be;
    if (!e || !e->started) return;
    be = yeye__be(e);
    yeye__lock(yeye__mx(e));
    e->stop = 1;
    yeye__unlock(yeye__mx(e));
    if (e->have_thread) {
#if defined(_WIN32)
        HANDLE h;
        memcpy(&h, e->thread_mem.b, sizeof h);
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
#else
        pthread_t th;
        memcpy(&th, e->thread_mem.b, sizeof th);
        pthread_join(th, NULL);
#endif
        e->have_thread = 0;
    }
    if (e->state == YEYE_RUNNING) {
        /* the marks already queued go out before the link closes */
        yeye__drain_queue(e);
        be->disconnect(e, e->record == YEYE_RECORD_ON || e->record == YEYE_RECORD_STARTING);
        yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_STOP);
    }
    yeye__set_state(e, YEYE_CLOSED, YEYE_WHY_STOP);
    yeye__publish(e);
    be->unload(e);
    e->started = 0;
    yeye__lock_free(yeye__qmx(e));
    yeye__lock_free(yeye__mx(e));
}

YEYE_API int yeye_poll(yeye_tracker* e) {
    if (!e || !e->started || !e->d.manual) return e ? e->state : YEYE_CLOSED;
    yeye__step(e);
    return e->state;
}

YEYE_API int yeye_state(yeye_tracker* e) {
    int s;
    if (!e || !e->started) return e ? e->state : YEYE_CLOSED;
    yeye__lock(yeye__mx(e));
    s = e->snap.state;
    yeye__unlock(yeye__mx(e));
    return s;
}

YEYE_API int yeye_wait_running(yeye_tracker* e, int64_t timeout_ns) {
    int64_t end;
    if (!e) return YEYE_ERR_STATE;
    if (!e->started) {
        snprintf(e->err, sizeof e->err, "ysp_eye: yeye_wait_running: not open");
        return YEYE_ERR_STATE;
    }
    end = yeye__after(yeye__now(e), timeout_ns > 0 ? timeout_ns : 0);
    for (;;) {
        int64_t before = yeye__now(e), now;
        int s = e->d.manual ? yeye_poll(e) : yeye_state(e);
        if (s == YEYE_RUNNING) return YEYE_RUNNING;
        if (s == YEYE_FAILED || s == YEYE_CLOSED) {
            yeye__lock(yeye__mx(e));
            if (s != YEYE_FAILED || !e->err[0])
                snprintf(e->err, sizeof e->err, "ysp_eye: %s: the tracker is %s", e->d.role, yeye_state_name(s));
            yeye__unlock(yeye__mx(e));
            return YEYE_ERR_STATE;
        }
        now = yeye__now(e);
        if (now >= end || (e->d.now && now == before)) {
            snprintf(e->err, sizeof e->err, "ysp_eye: %s: not running within the wait (state %s)", e->d.role,
                     yeye_state_name(s));
            return YEYE_ERR_TIMEOUT;
        }
        if (!e->d.now) yeye__nap(end - now < YRT_MS(1) ? end - now : YRT_MS(1));
    }
}

YEYE_API void yeye_stats_get(yeye_tracker* e, yeye_stats* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!e) return;
    if (!e->started) { *out = e->snap; return; }
    yeye__lock(yeye__mx(e));
    *out = e->snap;
    yeye__unlock(yeye__mx(e));
}

YEYE_API void yeye_info_get(yeye_tracker* e, yeye_info* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!e) return;
    if (!e->started) { *out = e->info_snap; return; }
    yeye__lock(yeye__mx(e));
    *out = e->info_snap;
    yeye__unlock(yeye__mx(e));
}

YEYE_API yin_source yeye_source(const yeye_tracker* e) {
    yin_source s;
    memset(&s, 0, sizeof s);
    if (!e) return s;
    s.kind = (uint8_t)YIN_KIND_EYE;
    s.tier = (uint8_t)YIN_TIER_UNKNOWN;
    s.device = e->d.device;
    s.note = e->d.clock == YEYE_CLOCK_SDK
           ? "ysp_eye: the tracker's clock by the vendor library's estimate (SDK), fitted; no loopback"
           : "ysp_eye: the tracker's clock by time requests (BRACKET), fitted; no loopback";
    return s;
}

YEYE_API int64_t yeye_map_time(yeye_tracker* e, int64_t dev_ns) {
    yrt_fit_info b, s;
    const yrt_fit_info* f;
    if (!e || !e->started) return 0;
    yeye__lock(yeye__mx(e));
    b = e->snap.bracket;
    s = e->snap.sdk;
    yeye__unlock(yeye__mx(e));
    f = e->d.clock == YEYE_CLOCK_SDK ? (s.ready ? &s : &b) : (b.ready ? &b : &s);
    if (!f->ready) return 0;
    return f->t0_ns + (int64_t)llround((double)(dev_ns - (int64_t)f->ticks0) * f->ns_per_tick);
}

YEYE_API int yeye_command(yeye_tracker* e, const char* text, char* reply, size_t cap, int64_t timeout_ns) {
    if (reply && cap) reply[0] = '\0';
    if (!e) return YEYE_ERR_ARG;
    if (!text || !text[0] || strlen(text) >= YEYE_TEXT_MAX) {
        snprintf(e->err, sizeof e->err, "ysp_eye: a command is 1 to 240 characters");
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->command) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_COMMAND, text, NULL, 0, 0.0f, 0.0f, timeout_ns, reply, cap, NULL);
}

YEYE_API int yeye_record_start(yeye_tracker* e, int64_t timeout_ns) {
    if (e && e->started && !yeye__be(e)->record) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_RECORD_START, NULL, NULL, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, NULL);
}

YEYE_API int yeye_record_stop(yeye_tracker* e, int64_t timeout_ns) {
    if (e && e->started && !yeye__be(e)->record) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_RECORD_STOP, NULL, NULL, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, NULL);
}

YEYE_API int yeye_record_state(yeye_tracker* e) {
    int s;
    if (!e || !e->started) return YEYE_RECORD_OFF;
    yeye__lock(yeye__mx(e));
    s = e->snap.record;
    yeye__unlock(yeye__mx(e));
    return s;
}

YEYE_API int yeye_file_open(yeye_tracker* e, const char* name, int64_t timeout_ns) {
    if (!e) return YEYE_ERR_ARG;
    if (!name || !yeye__name_ok(name)) {
        snprintf(e->err, sizeof e->err, "ysp_eye: a file name is 1 to 8 letters, digits or underscores (not first), "
                                        "then .edf or nothing");
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->file) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_FILE_OPEN, name, NULL, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, NULL);
}

YEYE_API int yeye_file_close(yeye_tracker* e, int64_t timeout_ns) {
    if (e && yeye__be(e) && !yeye__be(e)->file) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_FILE_CLOSE, NULL, NULL, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, NULL);
}

YEYE_API int64_t yeye_file_receive(yeye_tracker* e, const char* src, const char* dest, int64_t timeout_ns) {
    int64_t bytes = 0;
    int rc;
    if (!e) return YEYE_ERR_ARG;
    if (!src || !dest || !dest[0] || strlen(src) >= YEYE_PATH_MAX || strlen(dest) >= YEYE_PATH_MAX) {
        snprintf(e->err, sizeof e->err, "ysp_eye: yeye_file_receive needs src (\"\": the last file) and dest");
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->file) return YEYE_ERR_NA;
    if (timeout_ns <= 0) {
        snprintf(e->err, sizeof e->err, "ysp_eye: yeye_file_receive waits for the size: give a timeout");
        return YEYE_ERR_ARG;
    }
    rc = yeye__request(e, YEYE__OP_FILE_RECEIVE, src, dest, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, &bytes);
    return rc < 0 ? rc : bytes;
}

YEYE_API int yeye_cal_start(yeye_tracker* e, int what, float x, float y) {
    if (!e) return YEYE_ERR_ARG;
    if (what != YEYE_CAL_CALIBRATE && what != YEYE_CAL_VALIDATE && what != YEYE_CAL_DRIFT) {
        snprintf(e->err, sizeof e->err, "ysp_eye: what: YEYE_CAL_CALIBRATE, _VALIDATE or _DRIFT");
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->cal) return YEYE_ERR_NA;
    if (e->started) {
        /* the snapshot shows STARTING at once, before the reader takes it */
        yeye__lock(yeye__mx(e));
        if (e->req.state == YEYE__REQ_FREE) {
            memset(&e->cal_snap, 0, sizeof e->cal_snap);
            e->cal_snap.state = YEYE_CAL_STARTING;
            e->cal_snap.what = what;
            e->cal_snap.err_mean = e->cal_snap.err_max = NAN;
        }
        yeye__unlock(yeye__mx(e));
    }
    return yeye__request(e, YEYE__OP_CAL_START, NULL, NULL, what, x, y, 0, NULL, 0, NULL);
}

YEYE_API int yeye_cal_stop(yeye_tracker* e) {
    if (e && yeye__be(e) && !yeye__be(e)->cal) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_CAL_STOP, NULL, NULL, 0, 0.0f, 0.0f, 0, NULL, 0, NULL);
}

YEYE_API int yeye_cal_poll(yeye_tracker* e, yeye_cal* out) {
    if (!out) return YEYE_ERR_ARG;
    memset(out, 0, sizeof *out);
    out->err_mean = out->err_max = NAN;
    if (!e) return YEYE_ERR_ARG;
    if (yeye__be(e) && !yeye__be(e)->cal) return YEYE_ERR_NA;
    if (!e->started) return YEYE_ERR_STATE;
    yeye__lock(yeye__mx(e));
    *out = e->cal_snap;
    yeye__unlock(yeye__mx(e));
    return YEYE_OK;
}

YEYE_API int yeye_cal_accept(yeye_tracker* e) {
    if (!e || !e->started) return YEYE_ERR_STATE;
    if (!yeye__be(e)->cal) return YEYE_ERR_NA;
    return yeye__enqueue(e, YEYE__Q_ACCEPT, NULL, 0, 0, 0u);
}

YEYE_API int yeye_cal_key(yeye_tracker* e, int key) {
    if (!e || !e->started) return YEYE_ERR_STATE;
    if (key <= 0 || key > 0xffff) return YEYE_ERR_ARG;
    if (!yeye__be(e)->cal) return YEYE_ERR_NA;
    return yeye__enqueue(e, YEYE__Q_KEY, NULL, 0, 0, (uint32_t)key);
}

#ifdef __cplusplus
}
#endif

#endif /* YSP_EYE_IMPLEMENTATION_GUARD */
#endif /* YSP_EYE_IMPLEMENTATION */

/* ------------------------------------------------------------------------
 * This software is available under the MIT-0 (MIT No Attribution) license.
 *
 * Copyright (c) 2026 ysp contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY.
 * ------------------------------------------------------------------------ */
