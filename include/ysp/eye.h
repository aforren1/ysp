/* ysp/eye.h - v0.12.3 - public domain single-header eye-tracker glue
 *
 *   One API for eye trackers, with backends: SR Research EyeLink, Pupil
 *   Labs Neon, Pupil Labs Core, a mouse emulation and a webcam. A tracker instance connects, says
 *   who it is, and runs a lifecycle that survives a lost link; every
 *   sample leaves it on the ysp_rt clock with the device's own time kept,
 *   into a stream ring in caller memory and a lock-free "newest sample"
 *   slot for gaze-contingent displays; fixations, saccades, blinks and
 *   track loss leave as ysp/input.h events through a sink; messages carry a
 *   ysp_rt time; recording, the tracker's data file and calibration are
 *   driven without a blocking call in the frame loop and without drawing
 *   (the caller draws the targets). Every change is a record in a ysp/rt.h
 *   ring. EyeLink's vendor library is loaded at run time; nothing links
 *   it. The Pupil backends speak the devices' network protocols
 *   themselves (no vendor library, no libzmq). docs/eye.md has the
 *   decisions, the backend contract and the results.
 *
 *   REQUIRES ysp/rt.h and ysp/input.h beside it; this header includes them,
 *   and its implementation implements ysp/rt.h unless the translation unit
 *   already does. Windows, Linux and macOS. C99 is the floor: it builds as
 *   C99, C11 and C++17. On Linux, link -ldl for dlopen (glibc 2.34 and
 *   later have it in libc) and -pthread. On Windows, link ws2_32 for the
 *   Pupil sockets (MSVC: the header asks for it; MinGW: -lws2_32). The
 *   implementation includes winsock2.h before windows.h; a translation
 *   unit that included windows.h without WIN32_LEAN_AND_MEAN before it has
 *   winsock.h, whose declarations clash: put this implementation first.
 *
 *   ---------------------------------------------------------------------
 *   USAGE
 *   ---------------------------------------------------------------------
 *       #define YSP_EYE_IMPLEMENTATION
 *       #include "ysp/eye.h"
 *
 *       static yeye_tracker eye;                        // about 396 KB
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
 *                              (default 100.1.1.1); desc.port must be 0.
 *                              desc.dummy opens the library's own
 *                              simulation (no tracker, no samples); the
 *                              other backends refuse it (v0.9.0).
 *                              One EyeLink instance per process:
 *                              the library keeps one global connection.
 *     YEYE_BACKEND_PUPIL_NEON  Pupil Labs Neon through the Companion app's
 *                              real-time API (as pupil-labs-realtime-api
 *                              1.9): HTTP for status, recording and events,
 *                              RTSP for gaze and eye events (RTP over UDP,
 *                              or over the RTSP connection with
 *                              desc.neon_tcp), Time Echo for the clock.
 *                              desc.address is the phone's IP (required),
 *                              desc.port the API's (8080).
 *     YEYE_BACKEND_PUPIL_CORE  Pupil Labs Core through Pupil Capture's
 *                              network API (Capture 2.0 and later): Pupil
 *                              Remote (ZeroMQ REQ) and the IPC backbone
 *                              (SUB, PUB), spoken as ZMTP 3.0 by this
 *                              header. desc.address is Capture's host
 *                              (127.0.0.1), desc.port Pupil Remote's
 *                              (50020).
 *     YEYE_BACKEND_MOUSE       An emulated tracker: the caller feeds a
 *                              position (yeye_mouse_feed()), and the
 *                              emulation makes samples, events, clock pairs
 *                              and a calibration from it (MOUSE). No
 *                              device, no library; desc.port 0, no
 *                              address (none is logged).
 *     YEYE_BACKEND_WEBCAM      gaze from an ordinary camera, as
 *                              saccade.js: MediaPipe's face detector and
 *                              landmarks, an eye strip, saccade.js's
 *                              eye-embedding model and a ridge map from a
 *                              calibration, on ONNX Runtime (1.16 or
 *                              later), loaded at run time or handed in
 *                              (desc.cam.ort_api_base); the models come
 *                              from tools/vendor_eye_cam.py, as a folder
 *                              or as one bundle file (v0.5.0). The caller
 *                              feeds frames (yeye_cam_feed(), or the SDL3
 *                              glue); a worker thread runs the models.
 *                              desc.cam (a yeye_cam_desc, NULL: defaults);
 *                              desc.device is the role's index, desc.address
 *                              unused and desc.port 0 (no address is
 *                              logged). Gaze in display px in both eye
 *                              slots, q the model's per-frame weight.
 *                              desc.silent_ns: no frame fed for longer
 *                              is a stall, seen at once, not LOST (the
 *                              caller's loop stopped, not a link). A
 *                              camera gone for good: yeye_cam_lost().
 *   No device of either Pupil type and no camera was attached: the Pupil backends ran against
 *   tests/eye's mocks, which the vendors' own clients check (docs/eye.md).
 *   yeye_backend_name() names one. What a backend provides is in docs/eye.md,
 *   "The backend contract".
 *
 *   ---------------------------------------------------------------------
 *   MOUSE (YEYE_BACKEND_MOUSE, v0.2.0)
 *   ---------------------------------------------------------------------
 *   A program written for a tracker runs on it unchanged, with no tracker:
 *   the lifecycle, samples, events, clock fits, marks, recording and the
 *   calibration all work. The gaze comes from the caller:
 *
 *       yeye_mouse_feed(&eye, x, y, t_ns, flags);   // display px, ysp_rt ns
 *
 *   Feed what moves the gaze: ysp/screen.h's mouse events with their times
 *   (examples/eye/mouse_gaze.c), a script, a recorded trace. t_ns 0 is
 *   now; a time after now is taken as now (it would hold back the feeds
 *   after it), and one before the previous feed's as the previous feed's.
 *   YEYE_FEED_BLINK: the eyes are closed (a blink); YEYE_FEED_LOST: they
 *   are out of view (no blink). With either, x and y are ignored and may
 *   be NaN; both last until a feed without them. Feeds wait in a ring of
 *   1024 until the reader's next step takes them (YEYE_ERR_FULL when it is
 *   full); the reader keeps one per sample period until its sample is due
 *   (4096 periods; latency_ns x rate_hz is at most 2000), so no latency
 *   refuses a feed: only more than 1024 feeds between two steps do. Any
 *   thread may feed, one at a time: a feed while another thread's is in
 *   progress tries 64 times, then returns YEYE_ERR_BUSY. It never blocks
 *   and never allocates. A feeder may run across yeye_close() and a later
 *   yeye_open() of the instance: a close waits for a feed in progress, and
 *   a feed never writes into another instance's or backend's state. While
 *   the tracker is not RUNNING (OPENING, LOST) the reader takes no feeds:
 *   1024 wait, later ones are refused, and the newest of those that waited
 *   is the position after the connect.
 *     Samples   rate_hz (1000) on the device clock. Each sample holds the
 *               newest feed at or before its time (sample and hold, no
 *               interpolation: no delay and no invented positions). A feed
 *               that comes after its sample left moves the next sample.
 *               Before the first feed no eye is valid; after the last one
 *               the position holds. At a connect the samples start
 *               latency_ns before it, without an eye (the warm-up), so they
 *               come at once. A reconnect keeps the position and the feeds,
 *               ends the events open at the disconnect at their last
 *               sample, and starts the samples again after the last one
 *               sent. Gaze in YEYE_UNITS_SCREEN_PX, pupil
 *               4.0 (YEYE_PUPIL_MM), ppd_x and ppd_y the knob ppd, q NaN.
 *     Knobs     desc.mouse (a yeye_mouse_desc, copied at open; NULL: the
 *               defaults). Every realism knob is off at 0: noise_px
 *               (Gaussian, per axis and eye), offset_x and offset_y (a gaze
 *               error that a kept calibration removes), dropout (the chance
 *               that a sample has no valid eye), latency_ns (a sample
 *               leaves this long after its time, so feeds stamped up to
 *               that late still reach their own sample), clock_offset_ns and
 *               drift_ppm (the device clock: dev = t + offset + (t - t_open)
 *               x drift), seed (noise and dropout repeat for one seed).
 *     Events    I-VT on the eye without noise or dropout (the feeds plus
 *               the offset, minus the correction): the speed over the last
 *               vel_window_ns (20 ms) of samples, or over the run of valid
 *               samples when it is shorter. At sacc_deg_s (30 deg/s, with
 *               ppd) or more it is a saccade, below it a fixation. An event
 *               starts at its first sample and ends at its last (its
 *               dev_ns). FIXATION RELEASE: the mean position, value 4.0;
 *               SACCADE PRESS: the position before its first sample;
 *               SACCADE RELEASE: the last position, value the peak speed in
 *               deg/s; BLINK from the first to the last BLINK sample. LOST
 *               samples end a fixation or a saccade and make no event; the
 *               core's PROXIMITY events follow the valid eyes (dropout too).
 *               Feeds farther apart than vel_window_ns split a slow drag
 *               into saccades (each step reads as step / window): set the
 *               window to at least the feed interval.
 *     Time      probe() reads the device clock at once: BRACKET pairs as
 *               wide as two clock reads, which the fit takes as a real
 *               tracker's. No SDK pairs: with YEYE_CLOCK_SDK the BRACKET
 *               map serves (TIME).
 *     Calibration  needs desc.screen_w and screen_h (else YEYE_ERR_NA).
 *               CALIBRATE and VALIDATE: nine targets, at 6 %, 50 % and
 *               94 % of the width by 8.5 %, 50 % and 91.5 % of the height;
 *               center, top, bottom, left, right, then the corners. DRIFT:
 *               the one target given. At each accept the target's gaze is
 *               the mean raw gaze (noise and offset in, the correction out)
 *               of the samples in the 100 ms up to the accept: those sent,
 *               and those the latency holds back, from the feeds (where the
 *               eye was at the accept). A target with no valid gaze
 *               there ends FAILED (result -1). The correction model is an
 *               offset: CALIBRATE's is the mean of gaze minus target, its
 *               errors the residuals; VALIDATE's errors are under the
 *               correction in use; DRIFT's offset is its gaze minus target
 *               (err_max NaN). err_mean and err_max in degrees (ppd);
 *               result 1 (poor) at a mean of 1.0 or a maximum of 1.5
 *               degrees, else 0 (this backend's own rule). Keeping a CALIBRATE or DRIFT result sets
 *               its correction for the next samples; discarding it, or a
 *               validation, keeps the old one. Keys from yeye_cal_key() do
 *               nothing.
 *     The rest  Marks carry the device time of t_ns (YEYE_MARK_DEVTIME).
 *               Recording is a state only: samples flow either way, as
 *               with the Pupil devices. Commands succeed and do nothing
 *               (the reply says so), so a program's tracker set-up runs.
 *               The file functions: YEYE_ERR_NA (no file exists).
 *               yeye_source(): tier YIN_TIER_SIM. The backend starts no
 *               thread; the reader's step does its work.
 *
 *   ---------------------------------------------------------------------
 *   LIFECYCLE
 *   ---------------------------------------------------------------------
 *   The states and their numbers are ysp/device.h's:
 *     OPENING  the reader connects (on a helper thread, THREADS). After a
 *              failed try the next one starts retry_ns (1 s) after it
 *              ended, doubling at each failure up to 8 x retry_ns. An
 *              EyeLink try without a tracker takes the library's own
 *              time-out (2.1 to 2.8 s measured, docs/eye.md)
 *     RUNNING  connected and identified (yeye_info())
 *     LOST     the link went down (the library says so), or the tracker
 *              records and sent no sample for silent_ns (1 s); the reader
 *              closes the link and connects again, as OPENING does. Each
 *              connect restarts the clock fits (the tracker's clock may
 *              have restarted); a GAP record gives the last arrival before
 *              the loss and the time it ran again. No sample is invented
 *     FAILED   the library refused the tracker (EyeLink: wrong link
 *              version), or a connect found another unit than desc.serial
 *              (v0.2.0; checked at each connect, before any sample; a unit
 *              that reports no serial counts as another unit). No retry;
 *              yeye_info then names the unit that answered
 *     CLOSED   closed
 *   yeye_wait_running(e, timeout_ns) waits for RUNNING. A loss during a
 *   recording ends the recording (record state OFF, reason LOST); after
 *   the reconnect the caller starts it again.
 *   Why a connect failed (v0.12.0): while the tracker is FAILED,
 *   yeye_error() gives the reason, whatever call came after (a wait
 *   whose deadline passed first, a request that the reader refused with
 *   YEYE_ERR_STATE, a call refused with YEYE_ERR_ARG, whose own message
 *   then does not show). A wait that finds FAILED returns YEYE_ERR_STATE.
 *   yeye_close() of a FAILED tracker leaves the reason in yeye_error(),
 *   whatever call came last. A wait that times out in OPENING or LOST
 *   adds the last failed try's reason when the try gave one ("no memory
 *   for the webcam's models", a webcam worker's error). Only the caller's
 *   calls write yeye_error()'s text:
 *   the reader and the connect helper keep their reasons in their own
 *   buffers, so yeye_state() from another thread does not race it.
 *
 *   ---------------------------------------------------------------------
 *   TIME
 *   ---------------------------------------------------------------------
 *   Every sample and event carries t (ysp_rt ns), dev_ns (the device's own
 *   clock in ns: EyeLink's ms, plus 0.5 ms for the second sample of a
 *   2 kHz pair; Neon's Unix ns from the RTP time and the sender reports;
 *   Core's pupil time, float seconds rounded to ns, negative too) and
 *   unc_us. Two fits of ysp/rt.h (DEVICE CLOCK FIT), both fed every
 *   probe_ns (20 ms, plus a random 0 to 10 ms; every 100 ms left the map
 *   three times later at p99 on the fake, docs/eye.md "Results"):
 *     BRACKET  the tracker's clock read by a round trip (EyeLink:
 *              eyelink_request_time() at t0, eyelink_read_time() answered
 *              at t1; Neon: a Time Echo request at t0, its reply, in whole
 *              ms, read at t1, at most one poll_ns after it came; Core:
 *              Pupil Remote's 't'). BRACKET mode: pairs wider than
 *              max_width_ns refused (EyeLink 2 ms, Neon 20 ms for Wi-Fi,
 *              Core 5 ms; docs/eye.md says why, and a device run sets the
 *              final values); per 200 ms bucket the least late pair is
 *              the upper point and the highest start minus the reply's
 *              quantum (yrt_fit_desc.quantum_ns: 1 ms for EyeLink and
 *              Neon) the lower one; the slope is the middle of the range
 *              that fits between them (ysp/rt.h 0.12.0; docs/rt.md,
 *              "Quantized replies"). clock_id = desc.device
 *     SDK      the vendor library's own estimate of the tracker clock
 *              (EyeLink: eyelink_tracker_double_usec(), the local clock
 *              plus the library's offset), paired with the ysp_rt time
 *              after the read. LATE mode: SR Research says the estimate
 *              "is perturbed by link delays, but will never decrease, but
 *              may jump forwards sometimes or 'freeze' for a few
 *              milliseconds" (eyelink.h): behind the tracker, never ahead,
 *              so the lower envelope, not a mean (which would be late by
 *              the mean lag). clock_id = 0x10000 + desc.device. EyeLink
 *              only
 *   Device times go to the fits offset by 2^62, so Core's negative pupil
 *   time (after 'T -5') crosses zero without a wrap.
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
 *   TTL loopback run must measure). yin_event.ticks (with YIN_DEVTICKS)
 *   is (uint32_t)(dev_ns / 1000): microseconds, C division (toward zero
 *   for Core's negative times), low 32 bits, a wrap every 71.6 minutes.
 *   The fits' CLOCK records (ysp/rt.h, clock_id above) count in ns, offset
 *   by 2^62: their ticks are dev_ns + 2^62. To map an event offline: from
 *   the CLOCK records near the event's t, take the device time (ticks less
 *   2^62) in us; the event's dev_us is the count nearest it whose low 32
 *   bits are yin_event.ticks; dev_us * 1000 + 2^62 goes into the offline
 *   fit. Microseconds, not the fits' ns, so that the 32 bits outlast a
 *   reconnect's gap in the pairs (ns would wrap every 4.3 s). yeye_map_time() maps any dev_ns, from any
 *   thread.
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
 *     YEYE_UNITS_SCENE_PX    Neon: scene-camera pixels, origin at the top
 *                            left, not the display; yeye_info.scene_w and
 *                            scene_h give the camera's size (1600 x 1200).
 *                            The binocular point goes in both slots; the
 *                            17-byte format (two monocular points) puts
 *                            each eye's in its slot. Both eyes are valid
 *                            while the glasses are worn, neither when not
 *                            (PROXIMITY 0 for both). The pupil, in mm,
 *                            comes with the 65-byte formats and longer
 *     YEYE_UNITS_SCENE_NORM  Core: the scene camera, 0 to 1, origin at the
 *                            bottom left. Capture's eye0 camera films the
 *                            right eye: gaze.*.0. fills slot 1, gaze.*.1.
 *                            slot 0, binocular gaze both; q is the gaze's
 *                            confidence; the pupil the newest 3D diameter
 *                            (mm) of that eye within 100 ms, else NaN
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
 *   a write tries again for up to 50 us, then returns false (only a
 *   reader thread preempted inside its 8-store write holds the slot that
 *   long; the frame thread does not spin until it runs). Measured in
 *   docs/eye.md.
 *
 *   ---------------------------------------------------------------------
 *   EVENTS (desc.sink)
 *   ---------------------------------------------------------------------
 *   The tracker's own events as yin_event, kind YIN_KIND_EYE, device
 *   desc.device, code the eye (YIN_EYE_LEFT, _RIGHT; the Pupil trackers'
 *   binocular events YIN_EYE_BOTH):
 *     YIN_EYE_FIXATION  PRESS at its start (x, y the start gaze, value the
 *                       pupil), RELEASE at its end (x, y the mean gaze,
 *                       value the mean pupil)
 *     YIN_EYE_SACCADE   PRESS at its start (x, y the start), RELEASE at its
 *                       end (x, y the end, value the peak velocity, deg/s)
 *     YIN_EYE_BLINK     PRESS at its start, RELEASE at its end
 *     PROXIMITY         (control YIN_EYE_GAZE) value 0 when a tracked eye's
 *                       sample turns invalid, 1 when it is valid again
 *   Neon's fixations and saccades carry no pupil (value 0); a saccade's
 *   value is Neon's peak px/s times its amplitude in degrees over its
 *   amplitude in px. Core sends fixations and blinks, no saccades; they
 *   come from Capture's online detectors, approximate by design, so their
 *   events have YEYE_EV_ONLINE in yin_event.mods. A Core fixation's PRESS
 *   is its id's first update, its RELEASE the latest start plus duration.
 *   Core gives no PROXIMITY: its monocular gaze between binocular gaze is
 *   not a lost eye.
 *   desc.gaze_events: every sample also as a YIN_EYE_GAZE SAMPLE event per
 *   valid eye (x, y, value the pupil, aux 0), for a gaze-contingent signal
 *   graph (the stream ring has the sample's seq).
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
 *                              samples; no prefix when it rounds to 0,
 *                              unless the text starts with a number ("12
 *                              items", "-5"), which goes as "0 12 items",
 *                              so Data Viewer does not take it for a delay
 *     YEYE_MSG_EXECTIME        as eyelink_send_message_ex()'s exectime,
 *                              negative for the past, as the SDK header's
 *                              example shows (unverified on a tracker)
 *   Each sent mark is a YEYE_REC_MARK record with t_ns, the times around
 *   the send and the tracker's time of t_ns through the map, so the
 *   analysis can place it on the tracker's clock from the log alone. At
 *   most YEYE_TEXT_MAX - 1 (240) characters, EyeLink 232: the library
 *   trims a message past 243 (core_expt.h), less the longest prefix,
 *   "2147483647 "; a longer text is YEYE_ERR_ARG.
 *   The Pupil trackers take the event's own device time, so no delay is
 *   sent and MARK has YEYE_MARK_DEVTIME, i64[2] the time sent: Neon an
 *   event (POST /api/event) at the phone's Unix ns; Core an annotation at
 *   pupil time on the backbone (the Annotation_Capture plugin is started
 *   at each connect). Each send holds the reader for one HTTP (Neon) or
 *   one backbone write (Core); Neon's round trip on Wi-Fi is not measured.
 *   yeye_command(e, text, reply, cap, timeout_ns) sends a raw command
 *   ("calibration_type = HV9", "file_sample_data = LEFT,RIGHT,GAZE,AREA")
 *   and waits up to timeout_ns for the tracker's answer: YEYE_OK,
 *   YEYE_ERR_TRACKER (the tracker refused it; reply holds its text),
 *   YEYE_ERR_TIMEOUT. timeout_ns 0 queues it and returns. Core: a Pupil
 *   Remote request ("v", "t", "C"), its reply text; Capture's refusals
 *   ("Unknown command.") give YEYE_ERR_TRACKER. Neon: YEYE_ERR_NA.
 *   A call that works on one backend only has the backend in its name
 *   (yeye_eyelink_read, yeye_pupil_core_notify, yeye_mouse_feed,
 *   yeye_cam_feed); so do desc fields and stats of one backend.
 *   yeye_eyelink_read(e, name, reply, cap, timeout_ns) (v0.7.0) asks
 *   EyeLink for the value of one of its variables ("sample_rate",
 *   "screen_pixel_coords") on the same slot and with the same results and
 *   timeout as yeye_command(); reply holds the value as the tracker writes
 *   it ("0.000000,0.000000,1919.000000,1079.000000"). The tracker's
 *   "Unknown Variable Name" gives YEYE_ERR_TRACKER. A name is 1 to 240
 *   characters with no space, no '=' and no control byte. The answer to an
 *   earlier read that timed out is not taken for the next one
 *   (docs/eye.md, "Reading a variable"). EyeLink's simulation
 *   (desc.dummy), Core, Neon, MOUSE and WEBCAM: YEYE_ERR_NA, after the
 *   argument checks (a bad name is YEYE_ERR_ARG on every backend).
 *   yeye_stats.eyelink_mode has EyeLink's mode bits (YEYE_EL_MODE_*),
 *   read every 50 ms.
 *   yeye_pupil_core_notify(e, subject, payload, n, timeout_ns) (v0.7.0)
 *   sends Pupil Core a notification through Pupil Remote, as Capture's own
 *   plugins send them: topic "notify.<subject>", payload {"subject":
 *   subject} and the pairs of the caller's msgpack map (n bytes, at most
 *   YEYE_PUPIL_CORE_NOTIFY_MAX, 1024; NULL for none). eye.h writes
 *   "subject" from the same text as the topic, so the two cannot disagree;
 *   a payload with its own "subject" or "topic" key, keys that are not
 *   strings, or bytes that are not exactly one map is YEYE_ERR_ARG. A
 *   subject is 1 to 127 letters, digits, '.', '_' or '-'. YEYE_OK when
 *   Capture answers "Message forwarded." (it forwards any notification;
 *   whether a plugin acts on it is not reported). The slot, timeout and
 *   COMMAND record (YEYE_CMD_NOTIFY, TEXT "notify" the subject) of
 *   yeye_command(). EyeLink, Neon and WEBCAM: YEYE_ERR_NA, after the
 *   argument checks (a bad subject or payload is YEYE_ERR_ARG on every
 *   backend); MOUSE logs it and ignores it, as a command.
 *
 *   ---------------------------------------------------------------------
 *   SAVE AND RESTORE (v0.7.0)
 *   ---------------------------------------------------------------------
 *   The tracker keeps its settings after a session. desc.eyelink_restore
 *   names EyeLink variables to put back at the end, one a line:
 *
 *       d.eyelink_restore = "sample_rate\nscreen_pixel_coords";
 *
 *   The first connect reads each one before eye.h sends any command (its
 *   own screen_pixel_coords included), 500 ms at most each, on the connect
 *   helper. yeye_eyelink_saved(e, k, value, cap) gives what it read.
 *   yeye_close() stops a recording (eye.h's, or one the tracker reports:
 *   v0.8.1) and ends a calibration, then sends "<name> = <value>" for each
 *   value it read, in order, before it closes the link. A value that is
 *   empty or only spaces, has a control byte, or makes a command past 240
 *   characters is refused at the save (YEYE_ERR_ARG); a line end at its
 *   end is left out of the command written back, not out of
 *   yeye_eyelink_saved() or the SAVE record (v0.8.1). A reconnect reads nothing again (the tracker then holds
 *   this session's settings). A name the tracker refuses or does not answer is logged and
 *   skipped; the connect goes on. The value goes back as the tracker wrote
 *   it, except that numbers between commas ("0.000000,0.000000,1023.000000,
 *   767.000000") go with spaces; docs/eye.md, "Save and restore", says why.
 *   A link that is down at the close writes nothing
 *   back (a TEXT record "restore"). COMMAND records: u32[1] YEYE_CMD_SAVE
 *   for each read at the connect (TEXT "read", "reply"), YEYE_CMD_RESTORE
 *   for each write at the close (TEXT "cmd", "reply"). EyeLink's simulation
 *   reads nothing (YEYE_ERR_NA each); MOUSE takes the list and saves
 *   nothing (YEYE_ERR_NA each), so an EyeLink program runs on it; the other
 *   backends refuse it at yeye_open(). Which variables a tracker reads and
 *   takes back as a command is the tracker's: not checked on a tracker.
 *
 *   ---------------------------------------------------------------------
 *   CONNECT COMMANDS (v0.7.0)
 *   ---------------------------------------------------------------------
 *   desc.commands holds commands the tracker gets at every connect, a
 *   reconnect too, after eye.h's own and before RUNNING, one a line:
 *
 *       d.commands = "calibration_type = HV9\nfile_sample_data = LEFT,RIGHT,GAZE,AREA";
 *
 *   EyeLink gets them after screen_pixel_coords (and after the restore's
 *   reads); Core as Pupil Remote requests after the connect's
 *   start_plugin. Each has 500 ms on EyeLink; on Core, Pupil Remote's
 *   request time-out, 1 s, and up to 1 s more to open the socket again
 *   after a time-out. All on the connect helper, after the connect's
 *   real-time fix-up (v0.8.1). A yeye_close() during a connect ends the
 *   reads and commands between two of them (v0.8.1): the close waits for
 *   one at most; names not read are YEYE_ERR_STATE, and what was read and
 *   sent is logged and written back. A command the
 *   tracker refuses or does not answer is logged (COMMAND record
 *   YEYE_CMD_CONNECT, TEXT "cmd" and "reply") and counted
 *   (yeye_stats.commands_failed, the last connect's), and the connect goes
 *   on: it is also the reconnect, and a session that cannot come back
 *   after a link loss for one setting loses more than the setting. Up to
 *   YEYE_COMMANDS_MAX (16) of 1 to 240 characters with no control byte;
 *   empty lines are skipped. MOUSE logs them and ignores them; Neon and
 *   WEBCAM refuse them at yeye_open().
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
 *   returns YEYE_ERR_NA: both Pupil trackers record on their own side
 *   (Neon on the phone, Core in Capture's recordings folder), started and
 *   stopped by yeye_record_start() and _stop().
 *
 *   ---------------------------------------------------------------------
 *   CALIBRATION (no drawing here)
 *   ---------------------------------------------------------------------
 *   The frame loop drives it and draws the targets (docs/devices_spec.md
 *   13). Non-blocking, from the frame thread:
 *     yeye_cal_start(e, what, x, y)   YEYE_CAL_CALIBRATE, _VALIDATE, or
 *                                     _DRIFT at the target x, y: the
 *                                     tracker's coordinates (EyeLink: its
 *                                     screen_pixel_coords, display pixels
 *                                     with desc.screen_w), not through
 *                                     desc.map, which has no inverse
 *     yeye_cal_poll(e, &c)            the state (IDLE, STARTING, SETUP,
 *                                     TARGET, RESULT, DONE, FAILED,
 *                                     ABORTED), the target (visible, x, y
 *                                     through desc.map, target_seq
 *                                     counting moves), the result, the
 *                                     tracker's message, and the mean and
 *                                     maximum error in degrees parsed from
 *                                     it (NaN when it has none)
 *     yeye_cal_accept(e)              TARGET: accept the fixation on the
 *                                     target; RESULT: keep the result
 *                                     (EyeLink: Enter at the result
 *                                     screen; a drift check applied), DONE
 *     yeye_cal_key(e, key)            a key to the tracker (EyeLink's
 *                                     setup keys: 'c', 'v', 'a', Enter 13,
 *                                     Escape 27)
 *     yeye_cal_stop(e)                end it, a RESULT discarded (EyeLink:
 *                                     Escape), ABORTED; the tracker goes
 *                                     off line
 *     yeye_cal_shown(e, seq, onset)   v0.6.0: target seq appeared at onset
 *                                     (ysp_rt ns), the flip record's onset
 *                                     of the first frame that drew it.
 *                                     YEYE_ERR_STATE when yeye_cal_poll()
 *                                     does not show that target now; the
 *                                     reader also ignores (TEXT "shown") a
 *                                     call whose target moved on before it
 *                                     took it, a second onset, an onset
 *                                     before the target appeared, or one
 *                                     more than 1 s after the reader's time.
 *                                     Without the call nothing changes
 *   The procedure's end is RESULT, not DONE: EyeLink's tracker then waits
 *   at its result screen, and the old calibration stays in use until
 *   Enter (EyeLink 1000 Plus manual, pp. 52 and 100); a drift check's
 *   offset is applied only on accept. The caller looks at err_mean and
 *   err_max (validation) or result (1: poor) and keeps or discards:
 *       yeye_cal_start(&eye, YEYE_CAL_VALIDATE, 0, 0);
 *       // each frame:
 *       yeye_cal c;
 *       yeye_cal_poll(&eye, &c);
 *       if (c.visible) draw_target(c.x, c.y);
 *       if (c.state == YEYE_CAL_TARGET && fixating) yeye_cal_accept(&eye);
 *       if (c.state == YEYE_CAL_RESULT) {
 *           if (c.err_mean < 0.5f) yeye_cal_accept(&eye);   // DONE
 *           else yeye_cal_stop(&eye);                       // ABORTED
 *       }
 *   yeye_cal_key(e, 13) at RESULT reaches the tracker but leaves the state
 *   RESULT: keep a result with yeye_cal_accept().
 *   EyeLink: built on the library's own low-level calls (eyelink_start_
 *   setup, eyelink_target_check, eyelink_accept_trigger, eyelink_cal_
 *   result, eyelink_driftcorr_start), not on do_tracker_setup(), so no
 *   thread blocks inside the library's setup loop and no graphics hook is
 *   installed. A drift check that succeeds is applied
 *   (eyelink_apply_driftcorr). Core: Capture runs its own calibration
 *   (its targets, on its screen); CALIBRATE and VALIDATE send its
 *   should_start notifications and follow its started, successful,
 *   failed and stopped ones (DONE at once, no RESULT: Capture applies a
 *   calibration that succeeded; FAILED with Capture's reason); no
 *   target to draw, so visible stays false; DRIFT, accept and keys give
 *   YEYE_ERR_NA. A backend without a screen calibration (Neon) returns
 *   YEYE_ERR_NA, and yeye_info.calibration is false.
 *   WEBCAM: CALIBRATE shows saccade.js's 13 targets, VALIDATE its 9 (it
 *   needs a kept calibration), DRIFT (v0.6.0; a kept calibration too) the
 *   one point given, in display px. Each target's capture window starts
 *   desc.cam.settle_ns (1 s) after the reader put it up and lasts
 *   capture_ns (0.5 s); a frame belongs to it by its capture time.
 *   yeye_cal_accept() on a target starts its capture now, if that is
 *   earlier. yeye_cal_shown() starts it settle_ns after the onset in place
 *   of the reader's time (YEYE_TGT_MOVED), while the window has taken no
 *   frame and no accept started it (else YEYE_TGT_KEPT): the display shows
 *   a target one or two frames after the reader puts it up, more when a
 *   frame drops. DRIFT's result: err_mean the error of the mean gaze under
 *   the offset in use (err_max NaN), the new offset in the message;
 *   result -1 (FAILED when kept) without a frame with gaze. Keeping it puts
 *   its offset after the ridge map for the next samples (it replaces the
 *   last one); a kept CALIBRATE clears the offset. EyeLink and MOUSE take
 *   yeye_cal_shown() into the record only (the tracker takes no display
 *   time; the mouse's caller accepts each target); Core and Neon:
 *   YEYE_ERR_NA.
 *   Each target the procedure shows has a YEYE_REC_CAL_TARGET record
 *   (RECORDS) once it ended and its frames are in.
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
 *   probes without a reply), CAL (at RESULT and at the end: i32[0] what,
 *   i32[1] result, f32[2] mean, f32[3] max error, i32[4] the state; TEXT
 *   "cal ..."), COMMAND (i32[0] result, u32[1] YEYE_CMD_* (v0.7.0): COMMAND,
 *   RESTORE and CONNECT with TEXT "cmd", READ and SAVE with TEXT "read",
 *   NOTIFY with TEXT "notify", then "reply"), FILE (u32[0] the operation,
 *   i32[1] the result, i64[1] bytes; TEXT "file"), CAM (the webcam, per frame: u32[0] the frame's number,
 *   u32[1] bits 1 face, 2 strip, 4 detector ran, 8 gaze; u16[4..9] the
 *   YEYE_CAM_* stage times 0 to 5 in 10 us, saturated, and (v0.4.0)
 *   u32[1] >> 16 YEYE_CAM_QUEUE's; f32[5] the face score,
 *   f32[6] the frame's weight, u32[7] frames dropped in all, i64[4] the
 *   capture time); a webcam stall is a TEXT "stall" when seen and a GAP
 *   record when frames come back (i64[0] the last capture time fed
 *   before the gap, i64[1] the first after; v0.4.2: from the feed, not
 *   from the frames processed); TEXT "cpus" gives the worker's CPUs and TEXT
 *   "camera" the reason of yeye_cam_lost(). CAL_TARGET (v0.6.0, kind 41,
 *   every backend that shows targets: EyeLink, MOUSE, WEBCAM): one per
 *   target, written when the target ended (the next target, RESULT, a stop,
 *   a loss, a new procedure, yeye_close) and its frames are in (WEBCAM: a frame
 *   captured after its window came, or the procedure ended): i64[0] the
 *   onset from yeye_cal_shown() (0 without), i64[1] and i64[2] the capture
 *   window's start and end (WEBCAM: the window as it ended; MOUSE: the
 *   100 ms up to the accept; 0 and 0 for none, EyeLink), f32[6] and f32[7]
 *   the target as yeye_cal showed it (through desc.map), u32[8] target_seq,
 *   u16[18] the frames (MOUSE: samples) the window took, saturated at
 *   65535, u16[19] YEYE_TGT_* flags in bits 0 to 11 and the procedure
 *   (YEYE_CAL_*) in bits 12 to 15. The record's time is when it was written;
 *   more than 16 targets waiting for frames write the oldest at once
 *   (YEYE_TGT_PARTIAL). The fits' CLOCK and FIT records go to the same ring
 *   (YRT_SRC_RT).
 *   TEXT (v0.11.0, the layout of ysp/device.h v0.9.0's): "<what> <text>"
 *   with its NUL at u.text[37] at the latest, then u.bytes[YEYE_TEXT_NO]
 *   the text's number (the instance's count of texts since yeye_open(),
 *   mod 256, from 0) and u.bytes[YEYE_TEXT_PIECE] the record's index in
 *   its text, from 0. A record holds 36 minus the what's length
 *   characters of text ("cmd" 33, "reply" 31, "no eye events" 23); a full
 *   record continues the text and a shorter one, empty if need be, ends
 *   it; a text past 256 records is cut to end in its 256th, so the
 *   index never wraps. Every text has a number, "mark" texts too.
 *   yeye_open(), the reader, the connect helper and yeye_close() write
 *   texts, so the records of two texts can interleave and a higher
 *   number can come first: join records by number, not by place. A
 *   number that never comes is a text that a full ring refused whole.
 *
 *   ---------------------------------------------------------------------
 *   THREADS AND MANUAL MODE
 *   ---------------------------------------------------------------------
 *   yeye_open() starts one reader thread with explicit SCHED_OTHER
 *   attributes (POSIX), which elevates itself (yrt_thread_elevate(), unless
 *   desc.no_elevate). Calls into the vendor library run one at a time:
 *   the EyeLink library documents no thread safety, so the frame thread's
 *   calls only queue work. Each connect runs on a short-lived helper
 *   thread, made with explicit SCHED_OTHER attributes, while the reader
 *   (or yeye_poll()) waits for nothing and calls nothing else in the
 *   library: libeyelink_core's open asks for SCHED_RR 99 on its calling
 *   thread, starts a thread of its own that inherits the calling thread's
 *   policy, sets the calling thread to SCHED_OTHER, and without a tracker
 *   blocks 2.1 to 2.8 s (strace and timings, docs/eye.md). On Linux the
 *   helper first takes a seccomp filter that refuses SCHED_FIFO and
 *   SCHED_RR (EPERM), to root too, and that every thread the library
 *   starts from it inherits: under an rtprio grant the library's thread
 *   still runs SCHED_OTHER (a busy inherited real-time thread froze the
 *   PDS-kernel rig, CLAUDE.md). The rest of the process keeps its grant.
 *   Without seccomp (yeye_stats.rt_filter false), a thread the connect
 *   started on SCHED_RR or SCHED_FIFO goes back to SCHED_OTHER as soon as
 *   the open returns (yeye_stats.demoted). Windows: a priority class the
 *   connect changed is put back; macOS: the helper only. The reader polls
 *   the library and sleeps poll_ns (500 us) between polls; a time probe
 *   spins for the reply, at most 5 ms (EyeLink) or max_width_ns (Core);
 *   Neon's Time Echo reply is taken by a later poll, so its probe never
 *   waits; after a request without a reply the next request waits 1 s
 *   (desc.dummy: no probes). Nothing allocates after yeye_open() except
 *   inside the vendor library and the helper's thread: the Pupil backends'
 *   buffers are in the instance (Core's backbone messages up to 192 KB;
 *   larger ones are skipped and counted). desc.manual: no reader thread;
 *   call yeye_poll() from your loop. It never sleeps and never waits for a
 *   connect (longest poll while OPENING 0.1 ms in tests/adapt/eye_test.c),
 *   but a step holds the caller for what the reader would do: a time probe
 *   (up to 5 ms, EyeLink), a mark's send, a file transfer (the whole
 *   copy). desc.now replaces yrt_now_ns() (tests); a wait on a desc.now
 *   that does not move ends after its time on the real clock (v0.4.3),
 *   yrt_real_ns(), also on ysp/rt.h's virtual clock (v0.6.2).
 *   On ysp/rt.h's virtual clock (v0.6.3): the header's threads (the
 *   reader, the connect helper, the webcam's workers) and the naps of its
 *   waits and of a feed's close sleep on the real counter. A sleep does
 *   not wait for the driver to move the clock, and a wait in this header
 *   (yeye_wait_running(), a request's wait) does not move it. Costs
 *   (yeye_stats.busy_ns, the webcam's stage times) read yrt_real_ns().
 *   Times in samples, events, records and files read the clock as before:
 *   desc.now, else yrt_now_ns(). So, on the virtual clock:
 *     desc.manual with desc.now (trial_fixation_check --sim): a run
 *       repeats, as before v0.6.3.
 *     desc.manual without desc.now: the stamps read yrt_now_ns().
 *     threaded: the reader steps on its real poll_ns sleeps and stamps
 *       with the virtual time it reads then, so the stamps depend on when
 *       the OS ran it, and a run does not repeat. Use it to try a script's
 *       flow, not for output that must repeat.
 *   Every mode opens, runs and closes. A retry after a failed connect is
 *   due retry_ns later on the clock, so it waits for the driver to move
 *   the clock. Until v0.6.3 the sleeps waited for the driver, so a
 *   yeye_close() on the driver while one of them slept waited forever.
 *   yeye_close() stops the reader, which stops a recording, closes a file
 *   it opened, and closes the link; a connect in progress delays it by the
 *   library's time-out.
 *   The webcam backend adds two worker threads per instance (v0.4.0; one
 *   with desc.cam.workers 1): the first runs the face models, the eye
 *   strip and the calibration's fit, the second the eye-embedding model,
 *   so one frame's embedding overlaps the next frame's face stages. The
 *   connect helper starts them, and
 *   ONNX Runtime's pool threads, so they run SCHED_OTHER under the filter,
 *   on desc.cam.cpus, else on the process's threads' CPUs without the
 *   opener's (Linux; never outside the process's set; docs/eye.md); the workers
 *   never elevate, and they run with desc.manual too.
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
 *   35 functions it needs are YEYE_EYELINK_SYMBOLS; checked against
 *   libeyelink_core 2.0.0.548, and v0.7.0's two (eyelink_read_request,
 *   eyelink_read_reply) against 1.7, 1.9 and 2.0 (docs/eye.md). desc.eyelink_fns, a filled
 *   yeye_eyelink_fns, replaces the library (tests).
 *   WEBCAM: ONNX Runtime from desc.lib_path, else $YSP_ONNXRUNTIME_PATH,
 *   else the platform's names (docs/eye.md). desc.cam.ort_api_base
 *   (v0.3.0), an OrtApiBase*, replaces the library: a runtime linked into
 *   the program, or a table of one's own (examples/web/ort_web.h forwards
 *   one to onnxruntime-web in a browser). yeye_info.lib_path is then
 *   "(desc.cam.ort_api_base)".
 *
 *   ---------------------------------------------------------------------
 *   GLUE
 *   ---------------------------------------------------------------------
 *   With ysp/screen.h included first: yeye_trigger_channel(e, offset)
 *   gives a trigger channel whose callback marks "TRIG <code>" stamped with
 *   the planned vblank. With SDL3/SDL_camera.h included first:
 *   yeye_sdl_camera_sync() once after SDL_OpenCamera(), then
 *   yeye_sdl_camera_event() per event and yeye_sdl_camera_feed() per
 *   SDL_AcquireCameraFrame() (examples/eye/
 *   webcam.c).
 *
 *   ---------------------------------------------------------------------
 *   CHANGELOG
 *   ---------------------------------------------------------------------
 *   v0.12.3 - The webcam's wait for the last calibration target's frames
 *          looks once more past its end (v0.10.0's rule for the waits).
 *          The reader read the results, then the calibration poll read
 *          the clock and ended the wait 1 s after the last window: a
 *          reader stalled between the two ended it without the frames
 *          that the worker put in the ring in the stall, and the last
 *          target lost its rows. Now a poll past the end that finds
 *          results unread ends the wait at the next step's poll, after
 *          that step's read. The webcam workers' own waits and EyeLink's
 *          command wait on the connect helper already decided from a look
 *          after the clock; the command wait has its first test. No API
 *          or layout change.
 *   v0.12.2 - The Pupil backends' socket wait gives poll() each socket
 *          once. Neon over TCP put its connection in three slots; macOS's
 *          poll() runs on kqueue, which keeps one registration per socket
 *          and gives revents to the last slot only, so the stream read
 *          nothing: SILENT, then LOST, or with silent_ns 0 a reader that
 *          spun in the poll. Since v0.1.0 on macOS; Linux's poll()
 *          gives each slot the result. Test-only seam YEYE__PL_POLL. No
 *          API or layout change.
 *   v0.12.1 - The silence and stall checks read the clock before the look
 *          that decides (v0.10.0's rule for the waits). A reader stalled
 *          between an empty read and its clock read called a sending
 *          tracker silent: Pupil Core's poll (SILENT, then LOST), Neon's
 *          poll (both checks), and the reader's silent_ns check, which now
 *          takes the step's first clock read (LOST comes up to one step
 *          later). The webcam's reader read fed before the clock and
 *          counted a stall while frames came in; now a clock that says
 *          stalled gets a second look at fed, and a feed it sees a clock
 *          read after it. yeye_newest() looked at a write in progress and
 *          gave up after a clock read that came after the write ended.
 *          The Pupil socket calls (send, ZMTP READY, HTTP, RTSP) past
 *          their deadline make one more send or read that does not wait,
 *          and ZMTP READY reads the bytes in hand before the clock.
 *          Test-only seams (YEYE__PL_REAL, YEYE__PL_NOW,
 *          YEYE__NEWEST_STALL, YEYE__NEWEST_COPY). No API or layout
 *          change.
 *   v0.12.0 - A FAILED tracker's reason is what a wait reports, and only
 *          the caller's calls write yeye_error(). The connect helper wrote
 *          its reason (a wrong link version, the webcam's models) into the
 *          caller's buffer, and the reader published FAILED at the end of
 *          a later step. A yeye_wait_running() that looked between the
 *          two (OPENING) and was late wrote its TIMEOUT message over the
 *          reason; the next wait found FAILED with a message there and
 *          kept it: "not running within the wait (state opening)" for a
 *          wrong link version (ysp/device.h 0.9.2 and ysp/net.h 0.4.2 had
 *          the same race, found in CI). Also a data race: the helper wrote
 *          the buffer without the lock while the caller wrote it
 *          (ThreadSanitizer, tests/adapt/eye_test.c), and a request's
 *          message after FAILED stayed in place of the reason. Now the
 *          helper writes conn_err, the reader keeps the reason in why
 *          under the lock, and a wait's look and message are one hold of
 *          the lock: FAILED gives YEYE_ERR_STATE, also when the deadline
 *          passed first. While FAILED, yeye_error() gives the reason (it
 *          takes the lock), and yeye_close() copies it into the caller's
 *          text; a later call's own message does not show. A TIMEOUT
 *          message adds the last failed try's reason, a webcam worker's
 *          error too. yeye_tracker grows 512 bytes to 396,520 (GCC 12,
 *          x86-64): a minor version.
 *   v0.11.0 - TEXT NUMBERS. Each TEXT record's last two bytes are the
 *          text's number and the record's index in it (YEYE_TEXT_NO,
 *          YEYE_TEXT_PIECE), the layout of ysp/device.h v0.9.0's TEXT, so
 *          a reader sees a record that a full ring refused and a text lost
 *          whole (a skipped number). A record holds 36 minus the what's
 *          length characters of text (v0.10.0: 38 minus, at most 34), and
 *          a full record continues the text: one whose length is a
 *          multiple of that gets an empty last record (v0.10.0 wrote
 *          none, and a lost last record read as a whole text). A text
 *          past 256 records is cut to end in its 256th. The number
 *          is a fetch-add on yeye_tracker.text_no, in a padding hole:
 *          yeye_tracker stays 396,008 bytes (GCC 12, x86-64).
 *   v0.10.0 - EyeLink's time probe reads the reply once more after its 5 ms
 *           spin. A reader preempted between a read that found no reply and
 *           its clock read passed the spin's end while the reply came, and
 *           the probe counted a timeout: no BRACKET request for a second.
 *           test_eye beside 8 busy threads on 4 CPUs, the fake answering
 *           every request in 0.45 ms: such timeouts in 5 of 8 test_run
 *           calls, up to 5 in one (6 s at 1 kHz); with the read, none in
 *           16. The late pair is at least 5 ms wide: the fit refuses it
 *           under the 2 ms default max_width_ns and takes it, honestly
 *           bracketed, under a desc.max_width_ns of 5 ms or more. 20
 *           EyeLink replies in a row wider than desc.max_width_ns pause the
 *           requests for 1 s, as a timeout does; yeye_stats.probe_backoffs
 *           counts the pauses (in padding: yeye_stats stays 336 bytes on
 *           x86-64), and one "probe" TEXT record a connection gives the
 *           limit, the narrowest reply and the remedy, a larger
 *           desc.max_width_ns. The fake, i5-14500, Linux, load average
 *           under 1.3, 10 s each, no pause against 20: replies in 4 ms,
 *           14.6 % of a core and 342 requests, then 5.8 % and 123; reads
 *           stalled 6 ms, the reader's steps 19.4 % of the time, then 7.6
 *           %; usable pairs a second with 50, 80 and 90 % of replies in 4
 *           ms, 16.9, 6.0 and 3.2, then 17.4, 6.3 and 1.9 (a pause after 5:
 *           10.0, 1.9 and 0.6). Neon's Time Echo takes a reply that came
 *           between its socket read and its deadline check, not a timeout.
 *           A request, yeye_wait_running() and the connect's command wait
 *           read their clocks before they look for the answer: a caller
 *           stalled between the look and the clock read reported TIMEOUT
 *           for an answer that came (a request read the clock in the lock,
 *           so the stall also held the reader off). No other API change.
 *   v0.9.0 - yeye_open() refuses a desc field that the backend does not
 *          read (as ysp/parallel.h v0.5.0 does). desc.dummy on any backend
 *          but EyeLink: Neon and Core connected to the real device, so a
 *          caller who asked for a simulation got a real connect; the
 *          message names tests/eye's mock for each. A nonzero desc.port on
 *          EyeLink, the mouse or the webcam, which read none. A desc that
 *          opened before can now fail. The mouse and the webcam log no
 *          "address" TEXT record (the mouse logged "(emulation)", the
 *          webcam EyeLink's default 100.1.1.1, which it never used), and
 *          their address (yeye_tracker.addr_buf, the bindings' address)
 *          is "". No layout change.
 *   v0.8.1 - Texts for a tracker (a command, a read's name, Core's
 *          notification topic, a restore's "name = value") are joined
 *          with memcpy and refused when they do not fit, not cut with
 *          snprintf; replies and saved values for the caller are cut
 *          the same way. GCC 15 and 16 (CI) failed the build with
 *          -Werror=format-truncation in yeye__restore() and
 *          yeye__el_var(). Not a behavior bug: the callers already
 *          refused what would not fit (the save refuses a "name = value"
 *          past 240 characters), which the compiler could not see. The
 *          save and the close now use one check (yeye__restore_cmd()).
 *          From the review of v0.7.0: the connect's reads and commands
 *          (desc.eyelink_restore, EyeLink's screen_pixel_coords,
 *          desc.commands) run after the real-time fix-up, not before
 *          (16 x 500 ms each could leave the library's thread at
 *          SCHED_RR 99, or Windows' priority class changed); a
 *          yeye_close() during a connect ends them between two steps,
 *          logs the SAVE and CONNECT records, and writes back what was
 *          read; a reconnect the close ended no longer also logs "link
 *          down: not written"; the restore stops a recording the tracker
 *          reports, not only eye.h's; a saved value that is empty, only
 *          spaces, or has a control byte is YEYE_ERR_ARG (a line end at
 *          its end is left out of the command written back only).
 *          yeye__join() with no room returns -1 without a write. Docs: Core's connect commands take up to 2 s each, not
 *          500 ms; argument checks come before YEYE_ERR_NA. No layout
 *          change.
 *   v0.8.0 - The calls, fields and limits of v0.7.0 that work on one
 *          backend have the backend in their name, as yeye_mouse_feed()
 *          and yeye_cam_feed() do: yeye_eyelink_read(),
 *          yeye_eyelink_saved(), yeye_pupil_core_notify(),
 *          yeye_desc.eyelink_restore, yeye_stats.eyelink_mode,
 *          YEYE_EYELINK_RESTORE_MAX, YEYE_EYELINK_VAR_NAME_MAX,
 *          YEYE_EYELINK_VALUE_MAX, YEYE_PUPIL_CORE_SUBJECT_MAX and
 *          YEYE_PUPIL_CORE_NOTIFY_MAX. The v0.7.0 names are gone (no
 *          alias; v0.7.0 had no release). The open's error messages name
 *          desc.eyelink_restore. No layout or behavior change; the record
 *          values (YEYE_CMD_*) and texts are unchanged.
 *   v0.7.0 - yeye_read(e, name, reply, cap, timeout_ns): an EyeLink
 *          variable's value (eyelink_read_request(), eyelink_read_reply()),
 *          on the request slot as yeye_command(); a COMMAND record each,
 *          u32[1] YEYE_CMD_READ with TEXT "read". yeye_eyelink_fns grew the
 *          two functions, which the loader now needs (35). The reply
 *          buffer is 1024 bytes: the library has no size and writes at
 *          most 200 (disassembled). A read before the request takes a
 *          reply that came late. yeye_stats.tracker_mode: EyeLink's
 *          eyelink_current_mode() every 50 ms (YEYE_EL_MODE_*), -1 elsewhere.
 *          yeye_stats grew 8 bytes.
 *          desc.restore and yeye_saved() (SAVE AND RESTORE): up to 16
 *          EyeLink variables read at the first connect, before any
 *          command, and written back at yeye_close() after the recording
 *          stopped; COMMAND records SAVE and RESTORE.
 *          desc.commands: up to 16 commands sent at each connect after
 *          eye.h's own (EyeLink, Core; MOUSE logs them); a refusal is
 *          logged (COMMAND record CONNECT) and counted
 *          (yeye_stats.commands_failed), and the connect goes on. Both
 *          fields are one string, a line each: yeye_desc grew 16 bytes.
 *          yeye_notify(e, subject, payload, n, timeout_ns): a Pupil Core
 *          notification through Pupil Remote, topic "notify.<subject>",
 *          the subject merged into the caller's msgpack map (at most 1024
 *          bytes); COMMAND record NOTIFY.
 *          The instance is about 396 KB (384,512 to 396,008 bytes, gcc 12
 *          x86-64: the saved values, the connect commands and the request
 *          slot's notification payload).
 *   v0.6.5 - The BRACKET fit gets the backend's reply quantum
 *          (yrt_fit_desc.quantum_ns: 1 ms for EyeLink and Pupil Neon), so
 *          ysp/rt.h 0.12.0 fits the slope from the range between the
 *          bracket ends and starts instead of the hull edge, which with
 *          whole-ms replies could be tens of ppm off and run early past
 *          the newest point. Needs ysp/rt.h 0.12.0. The instance is about
 *          385 KB (two fits, 16 KB more each). docs/rt.md, "Quantized
 *          replies", has the numbers.
 *   v0.6.4 - The internal sleep (yeye__nap) calls ysp/rt.h 0.11.0's
 *          yrt_real_sleep_until(), not rt.h's internal wait, which only
 *          the same translation unit could reach. The same wait on either
 *          clock; needs ysp/rt.h 0.11.0. No API or struct change.
 *   v0.6.3 - The header's threads sleep on the real counter. On ysp/rt.h's
 *          virtual clock the reader, the connect helper and the webcam's
 *          workers slept until the driver moved the clock, so a
 *          yeye_close() on the driver while one slept waited forever
 *          (threaded, and manual without desc.now: 3 of 3 runs on the
 *          fake EyeLink), and a wait without desc.now moved the clock in
 *          its naps and ran its time out at once. Every internal sleep
 *          (yeye__nap) is now rt.h's OS wait on the real counter, which
 *          is the call it made on the real clock; every wait also gives up
 *          after its time on yrt_real_ns() without desc.now, as does
 *          EyeLink's time probe, which spun forever on the virtual clock.
 *          Costs read yrt_real_ns(): yeye_stats.busy_ns and the webcam's
 *          stage times, its fit time and the workers' pacing (0 on the
 *          virtual clock before). A frame fed without a capture time
 *          takes desc.now, else yrt_now_ns(), as before. Threaded mode on
 *          the virtual clock runs but does not repeat (THREADS). Manual
 *          mode with desc.now is unchanged: trial_fixation_check --sim
 *          writes the same bytes. No API or struct change.
 *   v0.6.2 - Waits end on ysp/rt.h's virtual clock. With desc.now set,
 *          yeye_wait_running(), a request's wait (yeye_command() and the
 *          other calls with a timeout) and EyeLink's command wait and time
 *          probe gave up after their time on yrt_now_ns(), which on the
 *          virtual clock stands still while its driver waits there: on a
 *          tracker that did not connect or answer they spun forever. They
 *          now read yrt_real_ns(), as do yeye_newest()'s 50 us and the
 *          Pupil backends' socket deadlines (a send to a full buffer
 *          retried forever). The real clock: the same counter, no change.
 *          No API change.
 *   v0.6.1 - A request that returns shows its state at once. The reader
 *          let a waiting caller return, then published the state at the end
 *          of its step, so a yeye_record_state() right after a
 *          yeye_record_start() that returned YEYE_OK could give
 *          YEYE_RECORD_STARTING (CI, Linux), and yeye_stats_get() the
 *          last_result and record from before the request. The reader now
 *          publishes in the lock that ends the request. No API change.
 *   v0.6.0 - yeye_cal_shown(e, target_seq, onset_ns): the caller gives the
 *          flip onset of the first frame that drew a target. The webcam
 *          starts that target's capture settle_ns after the onset, not
 *          after the reader's step that put it up (one to two frames
 *          earlier, more after a dropped frame), while its window has taken
 *          no frame; EyeLink and MOUSE record it; Core and Neon:
 *          YEYE_ERR_NA. Without the call nothing changes.
 *          YEYE_REC_CAL_TARGET (41): one record per target shown (the
 *          onset, the capture window, the position, target_seq, the frames
 *          taken, YEYE_TGT_* flags and the procedure), so the ring shows
 *          every target, not only the result. The webcam's drift check
 *          (YEYE_CAL_DRIFT; YEYE_ERR_NA before): one target at the given
 *          point, an offset after the ridge map when kept, cleared by a
 *          kept calibration. The backend table gains cal_shown and
 *          cal_target; yeye_tracker grows (a minor bump).
 *          docs/eye_targets_design.md, section 3.
 *   v0.5.1 - The SDL3 camera glue includes SDL3/SDL_timer.h for
 *          SDL_GetTicksNS(). SDL_events.h brings SDL_camera.h, which turns
 *          the glue on, but not SDL_timer.h, so a file that included only
 *          SDL_events.h failed to compile (an implicit declaration).
 *   v0.5.0 - The webcam backend reads the models from one bundle file:
 *          desc.cam.model_dir (or $YSP_EYE_CAM_MODELS) may name a ZIP
 *          archive of stored members whose manifest.json gives each
 *          file's bytes and SHA-256 and the three models' roles
 *          (tools/vendor_eye_cam.py --bundle; docs/eye.md, "The model
 *          bundle"). Every file the manifest names is hashed and compared
 *          before a model reaches the runtime; a mismatch fails the
 *          connect with the file's name. A folder works as before. No
 *          struct changes. yeye_info.model names the float16-storage
 *          embedding (float16 weights, float32 compute;
 *          tools/eye_cam_fp16.py --storage), the vendor script's new
 *          default: "eye-embedding@1.0.0+fp16w". Its embeddings differ from
 *          the published file's by 0.0013 at most on 815 strips, gaze by
 *          0.1 px median (docs/eye_cam_models.md). The converted face
 *          models keep MediaPipe's float16 weights (bit-exact outputs,
 *          half the bytes); that is the vendor script's change, not the
 *          header's.
 *   v0.4.3 - With desc.now set, yeye_wait_running() and a request's wait
 *          (yeye_command() and the other calls with a timeout) give up on
 *          a clock that does not move after their time on the real clock,
 *          not at two equal reads, as v0.3.1 did for EyeLink's commands
 *          and probes. Windows' clock steps 100 ns: the open's wait in
 *          test_eye's cal race failed at once on MinGW and MSVC, and the
 *          race's first start, taken before RUNNING, showed IDLE. A
 *          calibration started before RUNNING now ends FAILED (result -1,
 *          a CAL record), not IDLE.
 *   v0.4.2 - The webcam backend takes a stall's GAP record from the feed:
 *          a gap longer than desc.silent_ns between two capture times
 *          fed. Before, the reader took it from the results' capture
 *          times, so a worker starved of CPU (frames dropped while the
 *          feed ran) or results the reader lost wrote GAP records and
 *          counted stalls: one test_eye_cam api run beside 60 busy
 *          threads wrote 14 GAP records for 4 gaps in its feed (4 "stall"
 *          texts). Two gaps between two reader steps count 2 (the newest
 *          has the record).
 *   v0.4.1 - The webcam backend names the float16 eye embedding that
 *          examples/web serves to WebGPU (tools/eye_cam_fp16.py, from the
 *          published file): yeye_info.model "eye-embedding@1.0.0+fp16".
 *          The TEXT records keep each model's full SHA-256.
 *   v0.4.0 -The webcam backend runs two workers: the face stages (the
 *          detector, the landmarks, the strip) on one, the eye embedding
 *          on the other, handed over one frame at a time, so a frame's
 *          embedding overlaps the next frame's face stages. Gaze samples
 *          stay in capture order. The face worker takes a new frame when
 *          its strip would be ready as the embedder frees (their running
 *          means), so a frame waits little between them. Offline on an
 *          i5-14500: 51.3 against 35.9 frames a second at 2 threads a
 *          model, 28.1 against 21.7 at 1 (docs/eye.md). yeye_cam_desc.workers:
 *          1 runs every stage on one worker as before. A seventh stage in
 *          yeye_cam_stats, YEYE_CAM_QUEUE (the strip's wait for the
 *          embedder; YEYE_CAM_STAGES 7, YEYE_CAM_TOTAL keeps its index).
 *          yeye_cam_desc and yeye_cam_stats grow (a minor bump). The stage
 *          histograms reach 562.2 ms (1 ms buckets past 51.2 ms; 102.4 ms
 *          before, which put a browser's 88 ms embedding's p99 below its
 *          mean); p50 and p99 never exceed max_ms.
 *   v0.3.1 - EyeLink with desc.now: a command's wait and a BRACKET probe
 *          give up on a clock that does not move after their time on the
 *          real clock, not at two equal reads. Windows' clock steps 100 ns,
 *          so two quick reads of a moving clock could match: the connect
 *          failed its commands and probes (test_eye's cal race on Windows).
 *   v0.3.0 - yeye_cam_desc.ort_api_base: an OrtApiBase* to use in place of
 *          loading ONNX Runtime (a runtime linked in, or a forwarding
 *          table such as examples/web/ort_web.h for onnxruntime-web).
 *          NULL loads the runtime as before. A base without GetApi is
 *          refused at the connect, as is a runtime older than 1.16.
 *          yeye_cam_desc grows (a minor bump).
 *          The runtime's environment and sessions are released when the
 *          table was taken, not when a library was loaded. Includes
 *          v0.2.1, made on main beside this change.
 *   v0.2.1 - Two casts in the Neon event decoder: MSVC's C++ build (/W4
 *          /WX) refused an enum stored in a uint8_t (C4244). No change in
 *          behavior.
 *   v0.2.0 - yeye_info.serial: the unit's serial where the device reports
 *          one (Neon's module serial; EyeLink's SDK and Pupil Remote have
 *          none, so ""), and a TEXT record "serial" at each connect that
 *          has one. desc.serial: the unit to accept (Neon only; EyeLink
 *          and Core refuse one at open), checked after every connect,
 *          reconnects too, before any sample; another unit, or a serial
 *          longer than 63 characters (dropped, not cut), is FAILED, and
 *          yeye_info then names that unit. yeye_info and yeye_desc grow (a minor bump). ysp/rigfile.h
 *          v0.7.0 fills desc.serial from a Neon key.
 *          YEYE_BACKEND_MOUSE (MOUSE): an emulated tracker fed by the
 *          caller (yeye_mouse_feed(), YEYE_FEED_BLINK, YEYE_FEED_LOST),
 *          with knobs in desc.mouse (yeye_mouse_desc; a new field of
 *          yeye_desc): rate, eyes, noise, offset, dropout, latency, a
 *          device clock with offset and drift, the I-VT detector's
 *          threshold and window, a seed. Its calibration has nine targets
 *          and an offset correction; its source is tier SIM. yeye_tracker
 *          gains feed_claim and feed_gate after bmem: a feeder checks them
 *          before it touches the backend's state, and a close waits for a
 *          feed in progress.
 *          The webcam backend (YEYE_BACKEND_WEBCAM, 5): saccade.js's
 *          pipeline natively (MediaPipe's FaceLandmarker in VIDEO mode,
 *          crop.ts's eye strip bit-exact, the eye-embedding model, the
 *          frames-mode ridge) on ONNX Runtime loaded at run time;
 *          yeye_desc.cam, yeye_cam_feed(), yeye_cam_stats_get(), the SDL3
 *          camera glue, YEYE_REC_CAM, 13-point calibration and 9-point
 *          validation through the yeye_cal API. yeye_desc grew a field.
 *          Review fixes: a stalled feed is a GAP, not LOST (no reload, the
 *          recording and a calibration kept); the worker and the runtime's
 *          pools off a pinned opener's CPU (Linux); the ridge fit on the
 *          worker, max_rows at most 8192; onnxruntime.dll only from the
 *          program's folder (Windows); the feed gate (feed_claim,
 *          feed_gate after bmem, the mouse backend's rules) against a feed
 *          racing a close; a NaN detector box, a NaN embedding row and a
 *          NaN weight handled; the library closed on a failed load; the
 *          three models' hashes and the worker's CPUs in TEXT records; the
 *          filter's rate from the first frame pair (the reset value -1).
 *          Re-check fixes: the CPUs of the process's threads, never
 *          outside the process's set, or desc.cam.cpus (yeye_cam_desc grew
 *          a field); a stall seen while it lasts (stalled_since, a "stall"
 *          TEXT record); yeye_cam_lost() and the glue's
 *          yeye_sdl_camera_event() for a camera that is gone, the glue
 *          feeds no zombie frames (yeye_sdl_camera_sync() takes the
 *          camera); feed gate 3 for WEBCAM, set by the core after the
 *          locks, the locks freed after the unload; a NULL handle is
 *          YEYE_ERR_STATE; Windows paths UTF-8 through the W functions.
 *   v0.1.0 - first version: the backend dispatch, the EyeLink backend
 *          (run-time loading, kept loaded; lifecycle with reconnect, each
 *          connect on a helper thread under a seccomp filter that refuses
 *          real-time, every failed open closed, retries timed from a try's
 *          end with a back-off; BRACKET and LATE SDK clock fits, samples
 *          into a stream ring and a sequence-locked newest slot, events
 *          through a sink, marks with a ysp_rt time, raw commands,
 *          recording, the EDF file, a non-blocking calibration whose
 *          result the caller keeps or discards), the
 *          Pupil Labs Neon backend (HTTP, RTSP over UDP or TCP, RTP and
 *          RTCP, Time Echo) and the Pupil Labs Core backend (ZMTP 3.0,
 *          Pupil Remote, the backbone, annotations, Capture's
 *          calibration), per-backend BRACKET width limits, device times
 *          biased for the fits, YEYE_EV_ONLINE, yeye_info.scene_w and
 *          scene_h.
 *          Pupil review fixes: a Pupil Remote reply longer than its
 *          buffer refused (was a stack over-read); device times bounded
 *          to +-2^62 ns; an SDP without an rtpmap refused; a new SSRC
 *          drops the old sender report; Content-Length: 0 on body-less
 *          POSTs and one kept-alive HTTP connection; UDP warm-up,
 *          server_port and receiver reports as aiortsp; a failed
 *          eye-event stream leaves gaze running; a close during a connect
 *          waits for one step only; WSAStartup paired on failed opens.
 *
 *   STATUS: v0.6.4, 2026-12-16: test_virtual_clock and the eye tests
 *   pass; trial_fixation_check --sim: the same CSV bytes.
 *   STATUS: v0.6.3, 2026-12-15: test_virtual_clock in tests/adapt/
 *   eye_test.c, threaded and manual without desc.now on the virtual clock,
 *   and test_eye_cam unit's faked runtime there: with v0.6.2 each part hung
 *   until its 20 s watchdog; after, each ends in bounded real time and the
 *   costs are above 0. trial_fixation_check --sim: the same CSV bytes.
 *   STATUS: v0.6.2, 2026-12-15: test_virtual_clock in tests/adapt/
 *   eye_test.c and unit_virtual_send in eye_pupil_test.c, each under a
 *   20 s real-time watchdog: before the fix both hung, after it each wait
 *   ends after its time on the real clock.
 *   STATUS: v0.6.1, 2026-12-15: test_publish_race in tests/adapt/eye_test.c
 *   (the reader's clock 1 ms a read; record start and stop, commands and
 *   file requests): 56 of 56 reads stale before the fix, 0 after.
 *   STATUS: v0.6.0, 2026-12-15: yeye_cal_shown() and the CAL_TARGET
 *   records against tests/adapt/eye_mouse_test.c (the whole core on a test
 *   clock) and eye_test.c (the fake libeyelink_core); the webcam's windows
 *   from the onset and its drift check against tests/adapt/eye_cam_test.c
 *   (unit, the reader on a fake clock; api with ONNX Runtime 1.32.0 and the
 *   face clip). No camera, no tracker.
 *   STATUS: v0.5.1, 2026-12-15: tests/compile/eye_sdl_camera.c with
 *   SDL3/SDL_events.h alone (it failed before the include).
 *   STATUS: v0.5.0, 2026-12-14: the bundle reader against
 *   tests/adapt/eye_cam_test.c (unit: archives and manifests made in the
 *   test, every cut and every single-byte flip, a faked runtime through
 *   the public API; ort: the vendor script's bundle against its folder,
 *   ONNX Runtime 1.32.0) and tests/fuzz/eye_cam_fuzz.c (target 6). No
 *   camera.
 *   STATUS: v0.4.3, 2026-12-14: test_eye with desc.now stepping 100 ns
 *   passes on Linux (it failed as on Windows before); Windows is CI's.
 *   STATUS: v0.4.2, 2026-12-14: the feed's gaps against
 *   tests/adapt/eye_cam_test.c (unit; api with ONNX Runtime 1.32.0, alone
 *   and beside 20 to 80 busy threads and up to 3 other runs). No camera.
 *   STATUS: v0.4.1, 2026-12-14: the float16 embedding's name against
 *   tests/adapt/eye_cam_test.c (unit; ort with ONNX Runtime 1.32.0 and
 *   the copy tools/vendor_eye_cam.py --test-data writes) and in headless
 *   Chrome 159 on WebGPU (docs/web.md). No camera.
 *   STATUS: v0.4.0, 2026-12-14: the two webcam workers against
 *   tests/adapt/eye_cam_test.c (unit and api, ONNX Runtime 1.32.0) and in
 *   headless Chrome 159 and Firefox 128 through examples/web/ort_web.h
 *   (docs/web.md). No camera.
 *   STATUS: v0.3.1, 2026-12-14: as v0.3.0; test_eye's cal race (a
 *   desc.now) passes on Linux; Windows is CI's.
 *   v0.3.0, 2026-12-14: desc.cam.ort_api_base against a faked
 *   table (tests/adapt/eye_cam_test.c unit) and ONNX Runtime 1.32.0 handed
 *   in by dlsym (api), and in headless Firefox 128 through
 *   examples/web/ort_web.h and onnxruntime-web 1.31.1 on a clip of a face
 *   (docs/web.md). No camera.
 *   STATUS: v0.2.1, 2026-12-14: as v0.2.0 (casts only).
 *   STATUS: v0.2.0, 2026-12-14: yeye_info.serial against tests/eye's
 *   Neon mock (MOCK-MODULE-1) and Capture mock (""), and the fake
 *   libeyelink_core (""); desc.serial against the Neon mock (another unit
 *   at the first connect and after a reconnect, a 70-character serial).
 *   No device.
 *   STATUS: v0.2.0, 2026-12-14. The webcam backend: tests/adapt/
 *   eye_cam_test.c against Node's crop.ts, MediaPipe 0.10.21 and Python's
 *   ONNX Runtime on stills; no camera was attached (docs/eye.md).
 *   STATUS: v0.1.0 and the v0.2.0 mouse emulation, 2026-12-13. Linux desktop (i5-14500, gcc 12, Debian 12):
 *   tests/adapt/eye_test.c against a fake libeyelink_core (a shared
 *   library the test builds, and in-process), tests/adapt/eye_sdk_test.c
 *   against the installed libeyelink_core 2.0 in its simulation mode. On
 *   the fake at 2 kHz: the reader 2.2 % of a core (500 us poll),
 *   yeye_newest() 6 to 8 ns, the BRACKET map 5 to 33 us late on average
 *   after 10 s (p99 41 to 44 us). The Pupil backends against tests/eye's
 *   mocks on loopback (every gaze value equal to what the mock sent,
 *   Neon times within one RTP tick, Core's to the ns; LOST 22 to 33 ms
 *   after a mock dies, 0.52 to 0.53 s after it freezes with silent_ns
 *   500 ms). No tracker was attached: docs/eye.md has the numbers and what
 *   they leave open. MOUSE: tests/adapt/eye_mouse_test.c (samples, events,
 *   the clock fit under drift, calibration, marks, close, threads) and
 *   tests/fuzz/eye_mouse_fuzz.c.
 *
 *   ---------------------------------------------------------------------
 *   LICENSE: public domain / MIT-0, see end of file.
 */
#ifndef YSP_EYE_H_INCLUDED
#define YSP_EYE_H_INCLUDED

#define YEYE_VERSION_MAJOR 0
#define YEYE_VERSION_MINOR 12
#define YEYE_VERSION_PATCH 3
#define YEYE_VERSION_STRING "0.12.3"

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
                                 /* -8: unused (a draft's "not built")          */
#define YEYE_ERR_FULL      -9    /* the mark queue is full                      */
#define YEYE_ERR_BUSY     -10    /* another request is in progress              */

/* Backends */
#define YEYE_BACKEND_EYELINK    1
#define YEYE_BACKEND_PUPIL_NEON 2
#define YEYE_BACKEND_PUPIL_CORE 3
#define YEYE_BACKEND_MOUSE      4   /* emulation: a fed position (MOUSE)   */
#define YEYE_BACKEND_WEBCAM     5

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
#define YEYE_REC_CAM      40u
#define YEYE_REC_CAL_TARGET 41u  /* v0.6.0: one per calibration target    */

/* A TEXT record's text number and index in its text (v0.11.0): bytes of
 * u.bytes after the string's NUL, as ysp/device.h's YDEV_TEXT_NO and
 * YDEV_TEXT_PIECE. */
#define YEYE_TEXT_NO     38
#define YEYE_TEXT_PIECE  39

/* YEYE_REC_COMMAND's u32[1] (v0.7.0): what the request was */
#define YEYE_CMD_COMMAND  0u   /* yeye_command(): TEXT "cmd" the text      */
#define YEYE_CMD_READ     1u   /* yeye_eyelink_read(): TEXT "read" the
                                * name                                   */
#define YEYE_CMD_SAVE     2u   /* desc.eyelink_restore read at the first
                                * connect: TEXT "read" the name          */
#define YEYE_CMD_RESTORE  3u   /* a saved value written back at the close:
                                * TEXT "cmd" the command                 */
#define YEYE_CMD_NOTIFY   4u   /* yeye_pupil_core_notify() (Pupil Core): TEXT
                                * "notify" the subject                   */
#define YEYE_CMD_CONNECT  5u   /* desc.commands at a connect: TEXT "cmd"
                                * the command                            */

/* yeye_stats.eyelink_mode (v0.7.0): EyeLink's eyelink_current_mode() bits,
 * named as SR Research's eyelink.h names them (IN_IDLE_MODE ...) */
#define YEYE_EL_MODE_IDLE       0x0001
#define YEYE_EL_MODE_SETUP      0x0002
#define YEYE_EL_MODE_RECORD     0x0004
#define YEYE_EL_MODE_TARGET     0x0008
#define YEYE_EL_MODE_DRIFTCORR  0x0010
#define YEYE_EL_MODE_IMAGE      0x0020
#define YEYE_EL_MODE_USER_MENU  0x0040
#define YEYE_EL_MODE_PLAYBACK   0x0100
#define YEYE_EL_MODE_DISCONNECT 0x4000

/* YEYE_REC_MARK flags (u16[18]) */
#define YEYE_MARK_FAILED   0x0008u   /* the library refused the send          */
#define YEYE_MARK_EXECTIME 0x0040u   /* the delay went as the exectime        */
#define YEYE_MARK_PREFIX   0x0080u   /* the delay went as a "<ms> " prefix    */
#define YEYE_MARK_NOMAP    0x0100u   /* no map gave the tracker's time of t_ns */
#define YEYE_MARK_DEVTIME  0x0200u   /* Pupil: the device time went with it   */

/* YEYE_REC_CAL_TARGET flags (u16[19] bits 0 to 11; bits 12 to 15 hold
 * the procedure, YEYE_CAL_*) */
#define YEYE_TGT_SHOWN    0x0001u   /* yeye_cal_shown() gave the onset (i64[0]) */
#define YEYE_TGT_MOVED    0x0002u   /* the onset moved the capture window    */
#define YEYE_TGT_KEPT     0x0004u   /* the onset came after the window took a
                                     * frame or an accept: the window stayed */
#define YEYE_TGT_ACCEPTED 0x0008u   /* yeye_cal_accept() on this target      */
#define YEYE_TGT_CUT      0x0010u   /* a stop, a loss, a new procedure or the
                                     * close ended the target                */
#define YEYE_TGT_PARTIAL  0x0020u   /* written before all its frames came    */

/* yin_event.mods of an eye event */
#define YEYE_EV_ONLINE     0x0001u   /* the tracker's online detector (Core's
                                      * fixations and blinks): times and
                                      * extent are its streaming estimate, not
                                      * what its offline analysis finds      */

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
#define YEYE_CAL_DONE      4   /* the caller accepted the result (EyeLink),
                                * or the tracker applied it (Core)          */
#define YEYE_CAL_FAILED    5   /* result: the tracker's code                  */
#define YEYE_CAL_ABORTED   6   /* stopped, or the result discarded            */
#define YEYE_CAL_RESULT    7   /* the procedure ended: result, errors and
                                * message are in; yeye_cal_accept() keeps it,
                                * yeye_cal_stop() discards it                */

/* YEYE_REC_FILE operations */
#define YEYE_FILE_OPEN    1u
#define YEYE_FILE_CLOSE   2u
#define YEYE_FILE_RECEIVE 3u

/* yeye_mouse_feed() flags */
#define YEYE_FEED_BLINK   0x0001u   /* the eyes are closed: no gaze, a blink   */
#define YEYE_FEED_LOST    0x0002u   /* the eyes are out of view: no gaze, no
                                     * blink                                   */

/* Text limits, with the NUL */
#define YEYE_TEXT_MAX   241
#define YEYE_ROLE_MAX   32
#define YEYE_ADDR_MAX   64
#define YEYE_PATH_MAX   260
/* desc.eyelink_restore (v0.7.0): names, and each name's and value's size
 * with the NUL. A value is at most 199 characters: libeyelink_core's reply buffer
 * holds 200 bytes (docs/eye.md, "Reading a variable") */
#define YEYE_EYELINK_RESTORE_MAX   16
#define YEYE_EYELINK_VAR_NAME_MAX  64
#define YEYE_EYELINK_VALUE_MAX     200
/* yeye_pupil_core_notify() (v0.7.0): a subject's size with the NUL, and
 * the most bytes of the caller's msgpack map. Not Capture's limits:
 * docs/eye.md, "Notifications (Pupil Core)" */
#define YEYE_PUPIL_CORE_SUBJECT_MAX   128
#define YEYE_PUPIL_CORE_NOTIFY_MAX    1024
/* desc.commands (v0.7.0): commands of 1 to YEYE_TEXT_MAX - 1 characters */
#define YEYE_COMMANDS_MAX  16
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
    float    ppd_x, ppd_y;/* EyeLink, MOUSE: px per degree at the gaze; NaN */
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
    /* v0.7.0: yeye_eyelink_read() */
    int16_t  (YEYE_ELCALL *eyelink_read_request)(char* text);
    int16_t  (YEYE_ELCALL *eyelink_read_reply)(char* buf);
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
    "eyelink_cal_message eyelink_send_keybutton eyelink_driftcorr_start eyelink_apply_driftcorr " \
    "eyelink_read_request eyelink_read_reply"

/* YEYE_BACKEND_MOUSE's knobs (MOUSE). Zero-initialize: every realism knob
 * is off at 0. Copied at yeye_open(). */
typedef struct yeye_mouse_desc {
    int      rate_hz;         /* samples per second: 0 = 1000; 1 to 2000      */
    uint32_t eyes;            /* YEYE_LEFT, YEYE_RIGHT or both: 0 = both      */
    float    ppd;             /* display pixels per degree: 0 = 36            */
    float    noise_px;        /* Gaussian noise, SD per axis and eye, px      */
    float    offset_x, offset_y; /* a gaze error, px, that a kept calibration
                               * removes                                     */
    float    dropout;         /* the chance of a sample with no valid eye,
                               * 0 to 1                                      */
    int64_t  latency_ns;      /* a sample leaves this long after its time:
                               * 0 to 1 s                                    */
    int64_t  clock_offset_ns; /* the device clock minus ysp_rt at the open,
                               * within +-2^61                               */
    double   drift_ppm;       /* the device clock's rate error: -1000 to 1000 */
    float    sacc_deg_s;      /* the detector's velocity threshold: 0 = 30    */
    int64_t  vel_window_ns;   /* its velocity window: 0 = 20 ms; to 100 ms    */
    uint64_t seed;            /* noise and dropout: 0 = a fixed seed          */
} yeye_mouse_desc;

typedef struct yeye_desc {
    int            backend;          /* YEYE_BACKEND_*: required                */
    const char*    address;          /* EyeLink: the Host PC's IP, NULL =
                                      * "100.1.1.1"; Neon: the phone's IP
                                      * (required); Core: Pupil Capture's host,
                                      * NULL = "127.0.0.1"; copied,
                                      * < YEYE_ADDR_MAX characters             */
    int            port;             /* Neon: 0 = 8080; Core: Pupil Remote's
                                      * port, 0 = 50020; the others: 0, else
                                      * the open fails (v0.9.0)               */
    const char*    role;             /* logged; copied, < YEYE_ROLE_MAX; NULL =
                                      * "eye"                                   */
    uint32_t       device;           /* the role's index: events' device and
                                      * records' aux, > 0                       */
    const char*    lib_path;         /* the vendor library; NULL: LOADING      */
    bool           dummy;            /* EyeLink: the library's simulation; the
                                      * others: false, else the open fails    */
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
    int64_t        max_width_ns;     /* BRACKET pairs wider are refused: 0 = the
                                      * backend's (EyeLink 2 ms, Neon 20 ms,
                                      * Core 5 ms: TIME)                        */
    int64_t        retry_ns;         /* connect again after: 0 = 1 s            */
    int64_t        silent_ns;        /* recording with no sample: LOST after;
                                      * 0 = 1 s, < 0 = never (desc.dummy: never) */
    int64_t        poll_ns;          /* the reader's sleep between polls: 0 = 500 us */
    bool           manual;           /* no thread: call yeye_poll()             */
    bool           no_elevate;
    bool           neon_tcp;         /* Neon: RTP over the RTSP connection (TCP
                                      * interleaved), not UDP                   */
    int64_t      (*now)(void* ctx);  /* the clock; NULL = yrt_now_ns()          */
    void*          now_ctx;
    const yeye_eyelink_fns* eyelink_fns; /* a filled table instead of loading   */
    const char*    serial;           /* v0.2.0: the unit to accept; NULL or "" =
                                      * any. Neon only (its module serial);
                                      * checked after every connect, before a
                                      * sample: another unit is FAILED. Copied,
                                      * < 64 characters                         */
    const yeye_mouse_desc* mouse;    /* MOUSE: the knobs; NULL = defaults      */
    const struct yeye_cam_desc* cam; /* YEYE_BACKEND_WEBCAM: NULL = the defaults */
    /* v0.7.0 (SAVE AND RESTORE): EyeLink variables read at the first
     * connect, before any command, and written back at yeye_close(). One
     * name a line ('\n'; empty lines skipped), up to
     * YEYE_EYELINK_RESTORE_MAX of 1 to 63 letters, digits and underscores; copied. NULL: none. EyeLink
     * and MOUSE (which saves nothing) only */
    const char*    eyelink_restore;
    /* v0.7.0: commands sent at each connect, after eye.h's own and before
     * RUNNING (EyeLink: after screen_pixel_coords; Core: Pupil Remote
     * requests). One a line ('\n'; empty lines skipped), up to
     * YEYE_COMMANDS_MAX of 1 to 240 characters, no other control byte;
     * copied. NULL: none. A refused one is logged and counted
     * (yeye_stats.commands_failed); the connect goes on. EyeLink, Core and
     * MOUSE (which logs and ignores them) only */
    const char*    commands;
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
    int      scene_w, scene_h;  /* SCENE_PX: the scene camera's size in px
                                 * (Neon 1600 x 1200); else 0               */
    char     serial[64];       /* the unit's serial as the device reports
                                * it: Neon's module serial (GET /api/status,
                                * Hardware); "" for EyeLink and Pupil Core,
                                * which report none (v0.2.0)                */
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
    uint32_t     open_fails;       /* connects that failed                     */
    uint32_t     demoted;          /* real-time threads a connect started, set
                                    * back to SCHED_OTHER (THREADS)            */
    bool         rt_filter;        /* Linux: the last connect ran under the
                                    * filter that refuses real-time (THREADS) */
    uint64_t     samples, events, items, link_gaps, dropped, clamped, no_sink;
    uint64_t     marks, marks_failed, probes, probe_timeouts;
    int64_t      last_rx_ns;       /* ysp_rt time of the last arrival          */
    int64_t      latency_ns;       /* the newest sample: arrival minus t       */
    int64_t      latency_max_ns;   /* the largest since open                   */
    int64_t      busy_ns;          /* time the reader spent in its steps, on
                                    * yrt_real_ns() (v0.6.3)                  */
    int64_t      bracket_minus_sdk_ns; /* the newest CLOCKS record's i64[0]    */
    double       measured_hz;      /* samples in the last whole second         */
    int          last_result;      /* the last request's result (YEYE_OK or <0) */
    uint32_t     probe_backoffs;   /* v0.10.0: EyeLink's 1 s pauses in its time
                                    * requests after 20 replies in a row wider
                                    * than desc.max_width_ns (in padding:
                                    * sizeof unchanged on 64-bit targets)    */
    yrt_fit_info bracket, sdk;
    int          eyelink_mode;     /* v0.7.0: EyeLink's eyelink_current_mode()
                                    * (YEYE_EL_MODE_* bits) at the reader's
                                    * check every 50 ms while RUNNING; -1 when
                                    * not RUNNING and for other backends     */
    int          commands_failed;  /* v0.7.0: desc.commands the last connect
                                    * sent that the tracker refused or did not
                                    * answer in 500 ms                       */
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
    /* yeye_pupil_core_notify()'s payload, the subject merged in: the
     * caller's map and at most 139 bytes more (a map header of 3, "subject" 8, the subject
     * 129) */
    uint32_t blob_n;
    uint8_t  blob[YEYE_PUPIL_CORE_NOTIFY_MAX + 160];
} yeye__req;

/* A calibration target until its YEYE_REC_CAL_TARGET record is written
 * (v0.6.0) */
typedef struct yeye__tgt {
    int64_t  t_on;                   /* the reader's time when it appeared    */
    int64_t  onset, w0, w1;          /* yeye_cal_shown()'s; the window        */
    float    x, y;
    uint32_t seq, frames, flags;
    int      what;
} yeye__tgt;

/* Targets that ended and wait for their last frames (the webcam's
 * pipeline): more than this, and the oldest is written as it is */
#define YEYE__TGT_PEND 16

typedef union yeye__mem64 { unsigned char b[64]; void* p; int64_t i; double f; } yeye__mem64;

/* The instance. About 396 KB: static storage. Treat as opaque. */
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
    /* the connect helper (THREADS): one attempt at a time */
    int              conn_busy, conn_rc, conn_fails, conn_demoted, conn_filtered;
    volatile uint32_t conn_done;
    yeye_info        conn_info;
    yeye__mem64      conn_mem;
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
    /* the targets' records (v0.6.0): the reader's */
    yeye__tgt        tgt;            /* the target yeye_cal shows; seq stays
                                      * after it ended                        */
    int              tgt_on;
    uint32_t         tgt_ph, tgt_pn;
    yeye__tgt        tgt_pend[YEYE__TGT_PEND];
    int              file_open;
    volatile uint32_t text_no;       /* the next TEXT's number (v0.11.0): a
                                      * fetch-add, as the reader, the connect
                                      * helper, the open and the close write
                                      * texts; in a hole before q            */
    /* marks, keys and accepts from any thread */
    yeye__mark_slot  q[YEYE_QUEUE];
    uint32_t         q_head, q_n;
    /* one request at a time (commands, recording, files, calibration) */
    yeye__req        req;
    yeye__mem64      thread_mem, lock_mem, qlock_mem;
    char             role_buf[YEYE_ROLE_MAX];
    char             addr_buf[YEYE_ADDR_MAX];
    char             path_buf[YEYE_PATH_MAX];
    char             serial_buf[64];
    /* desc.eyelink_restore (v0.7.0): the names, and what the first connect read
     * (written by the connect helper before its done flag; read by others
     * once rs_saved is set, under the lock; never written after) */
    char             rs_name[YEYE_EYELINK_RESTORE_MAX][YEYE_EYELINK_VAR_NAME_MAX];
    char             rs_val[YEYE_EYELINK_RESTORE_MAX][YEYE_EYELINK_VALUE_MAX];
    int              rs_rc[YEYE_EYELINK_RESTORE_MAX];
    int              rs_n, rs_saved, conn_saved;
    /* desc.commands (v0.7.0): the copies, and each one's answer at the last
     * connect (written by the connect helper, read by the reader after the
     * helper's done flag; cc_ran: how many to log) */
    char             cc_text[YEYE_COMMANDS_MAX][YEYE_TEXT_MAX];
    char             cc_reply[YEYE_COMMANDS_MAX][128];
    int              cc_rc[YEYE_COMMANDS_MAX];
    int              cc_n, cc_ran;
    /* The caller's calls write err, no other thread (v0.12.0). The
     * connect helper writes its reason into conn_err, which the reader
     * takes after the join, as conn_rc. The reader keeps the last failed
     * try's reason in why, under the lock, and never writes it once FAILED
     * is published (FAILED ends the tries; the open's memset clears it):
     * yeye_error() hands out why for a FAILED tracker, and yeye_close()
     * copies it into err */
    char             err[256];
    char             conn_err[256];
    char             why[256];
    union { unsigned char b[YEYE_BACKEND_BYTES]; int64_t i; double f; void* p; } bmem;
    /* yeye_mouse_feed()'s and yeye_cam_feed()'s, outside bmem: a feeder on
     * another thread must know whose state bmem holds before it touches it
     * (docs/eye.md, "The feed gate") */
    volatile int32_t  feed_claim;
    volatile uint32_t feed_gate;     /* 0 closed, 1 open as MOUSE, 2 open as a
                                      * backend without a feed, 3 open as
                                      * WEBCAM */
} yeye_tracker;

/* --- functions -------------------------------------------------------------- */

YEYE_API const char* yeye_version(void);
YEYE_API const char* yeye_strerror(int code);
YEYE_API const char* yeye_state_name(int state);
YEYE_API const char* yeye_backend_name(int backend);

/* e: zeroed before its first open (static storage, calloc) or closed; a
 * feeder may run across a close and the next open (yeye_mouse_feed(),
 * yeye_cam_feed()). */
YEYE_API bool yeye_open(yeye_tracker* e, const yeye_desc* desc);
/* Stops the reader (a recording, a file it opened, the link); waits for a
 * connect in progress, and, without a limit, for a yeye_mouse_feed() or
 * yeye_cam_feed() in progress (a copy; a desc.now that blocks on the
 * closing thread deadlocks it). The vendor library stays loaded
 * (docs/eye.md). Safe on a zeroed handle, after a failed open, and twice. */
YEYE_API void yeye_close(yeye_tracker* e);
/* Manual mode: one step of the reader, no sleep, no wait for a connect
 * (THREADS says what a step may hold). The state. */
YEYE_API int  yeye_poll(yeye_tracker* e);
/* Wait at most timeout_ns (0 or less: look once; INT64_MAX: without end)
 * for RUNNING: YEYE_RUNNING, YEYE_ERR_TIMEOUT, or YEYE_ERR_STATE when the
 * tracker ends FAILED or CLOSED. In manual mode it calls yeye_poll(). From
 * the thread that opened e. FAILED: the connect's reason in yeye_error()
 * (LIFECYCLE). */
YEYE_API int  yeye_wait_running(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_state(yeye_tracker* e);
YEYE_API void yeye_stats_get(yeye_tracker* e, yeye_stats* out);
YEYE_API void yeye_info_get(yeye_tracker* e, yeye_info* out);
YEYE_API yin_source yeye_source(const yeye_tracker* e);
/* The last message of a call on e, or, while e is FAILED, why the connect
 * failed (LIFECYCLE). Only calls write the message, never the reader or a
 * helper thread (v0.12.0), so read it on the thread that made the calls.
 * It takes the instance's lock. */
YEYE_API const char* yeye_error(const yeye_tracker* e);

/* The newest sample, any thread, no lock. false before the first, and when
 * a write held the slot for 50 us. */
YEYE_API bool yeye_newest(yeye_tracker* e, yeye_sample* out);
/* The ysp_rt time of a device time, from the published fits (the chosen
 * one, else the other); 0 without a map. Any thread. */
YEYE_API int64_t yeye_map_time(yeye_tracker* e, int64_t dev_ns);

/* MESSAGES AND COMMANDS. yeye_mark: any thread; returns the mark's number
 * (>= 1) or YEYE_ERR_ARG, _STATE (closed), _FULL; never writes yeye_error(). */
YEYE_API int  yeye_mark(yeye_tracker* e, const char* text, int64_t t_ns);
YEYE_API int  yeye_command(yeye_tracker* e, const char* text, char* reply, size_t cap, int64_t timeout_ns);
/* v0.7.0: the tracker's value of a variable, as text in reply (EyeLink:
 * eyelink_read_request(), "sample_rate"). The request slot and the
 * timeout of yeye_command(). YEYE_ERR_NA on every backend but EyeLink, and
 * on EyeLink's simulation (desc.dummy). */
YEYE_API int  yeye_eyelink_read(yeye_tracker* e, const char* name, char* reply, size_t cap, int64_t timeout_ns);
/* v0.7.0: what the first connect read for desc.eyelink_restore[k]: YEYE_OK
 * with the value in value; the read's error (YEYE_ERR_TRACKER with the tracker's
 * text, _TIMEOUT, _NA, or _ARG: too long to write back), which skips the
 * name at the close; YEYE_ERR_STATE before the first connect read them;
 * YEYE_ERR_ARG for k out of range. Any thread. */
YEYE_API int  yeye_eyelink_saved(yeye_tracker* e, int k, char* value, size_t cap);
/* v0.7.0, Pupil Core: a notification through Pupil Remote, topic
 * "notify.<subject>", payload {"subject": subject} and the pairs of the
 * caller's msgpack map (payload, n bytes; NULL for none). YEYE_OK when
 * Capture forwarded it; the request slot and the timeout of
 * yeye_command(). YEYE_ERR_ARG for a subject or payload refused (the
 * reason in yeye_error()); YEYE_ERR_NA on EyeLink, Neon and the webcam;
 * the mouse emulation logs it and ignores it. */
YEYE_API int  yeye_pupil_core_notify(yeye_tracker* e, const char* subject, const void* payload, size_t n, int64_t timeout_ns);

/* RECORDING AND THE TRACKER'S FILE. timeout_ns 0: queue and return. */
YEYE_API int  yeye_record_start(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_record_stop(yeye_tracker* e, int64_t timeout_ns);
YEYE_API int  yeye_record_state(yeye_tracker* e);
YEYE_API int  yeye_file_open(yeye_tracker* e, const char* name, int64_t timeout_ns);
YEYE_API int  yeye_file_close(yeye_tracker* e, int64_t timeout_ns);
/* The file's size in bytes (> 0), or < 0. */
YEYE_API int64_t yeye_file_receive(yeye_tracker* e, const char* src, const char* dest, int64_t timeout_ns);

/* CALIBRATION: non-blocking, the frame thread. yeye_cal_accept: a target's
 * fixation (TARGET), or the result kept (RESULT); yeye_cal_stop: the end, a
 * RESULT discarded. */
YEYE_API int  yeye_cal_start(yeye_tracker* e, int what, float x, float y);
YEYE_API int  yeye_cal_poll(yeye_tracker* e, yeye_cal* out);
YEYE_API int  yeye_cal_accept(yeye_tracker* e);
YEYE_API int  yeye_cal_key(yeye_tracker* e, int key);
YEYE_API int  yeye_cal_stop(yeye_tracker* e);
/* v0.6.0: the onset of the first frame that drew target target_seq (its
 * flip record's onset, ysp_rt ns). Queues and returns, as yeye_cal_accept;
 * any thread. YEYE_ERR_STATE when yeye_cal_poll() would not show that
 * target now; YEYE_ERR_NA on a backend whose targets the caller does not
 * draw (Core, Neon). CALIBRATION says what each backend does with it. */
YEYE_API int  yeye_cal_shown(yeye_tracker* e, uint32_t target_seq, int64_t onset_ns);

/* MOUSE: the position (x, y in display pixels) at the ysp_rt time t_ns (0:
 * now), with YEYE_FEED_* flags. Any thread, one at a time; never blocks.
 * YEYE_OK, YEYE_ERR_FULL (1024 feeds since the reader's last step), _BUSY
 * (another thread feeds), _ARG, _NA (another backend), _STATE (closed). */
YEYE_API int  yeye_mouse_feed(yeye_tracker* e, float x, float y, int64_t t_ns, uint32_t flags);

/* THE WEBCAM BACKEND (YEYE_BACKEND_WEBCAM; docs/eye.md, "The webcam
 * backend"). The caller feeds camera frames; a worker thread estimates gaze
 * from each with saccade.js's pipeline on ONNX Runtime, loaded at run time. */

/* yeye_frame.format: the bytes of a pixel, in memory order */
#define YEYE_PIX_RGB24  1
#define YEYE_PIX_BGR24  2
#define YEYE_PIX_RGBA32 3   /* R, G, B, A */
#define YEYE_PIX_BGRA32 4   /* B, G, R, A (SDL's XRGB8888 and ARGB8888 on little-endian) */

/* yeye_cam_stats.stage[] */
#define YEYE_CAM_WAIT      0   /* the feed to the worker's start            */
#define YEYE_CAM_DETECTOR  1   /* the face detector (frames without a track) */
#define YEYE_CAM_LANDMARKS 2   /* the face landmark model                    */
#define YEYE_CAM_STRIP     3   /* the eye strip                              */
#define YEYE_CAM_EMBEDDING 4   /* the eye-embedding model                    */
#define YEYE_CAM_TOTAL     5   /* the worker's start to its result (with two
                                * workers, the face worker's start to the
                                * embedder's result)                         */
#define YEYE_CAM_QUEUE     6   /* v0.4.0: the strip's wait for the embedder
                                * (two workers; no samples with one)         */
#define YEYE_CAM_STAGES    7

/* desc.cam. Every field 0 takes its default. Copied at yeye_open(). */
typedef struct yeye_cam_desc {
    const char* model_dir;     /* a folder with face_detector.onnx,
                                * face_landmarks.onnx, eye_embedding.onnx,
                                * or (v0.5.0) a bundle file of them
                                * (tools/vendor_eye_cam.py --bundle);
                                * NULL: $YSP_EYE_CAM_MODELS              */
    int         max_w, max_h;  /* the largest frame fed: 0 = 1280 x 720 */
    int         threads;       /* ONNX Runtime's intra-op threads per model: 0 = 2
                                * (1 is 46 ms a frame on an i5-14500
                                * P-core: docs/eye.md)                   */
    int64_t     settle_ns;     /* per calibration target: 0 = 1 s before the capture */
    int64_t     capture_ns;    /*   and 0 = 0.5 s of capture               */
    float       ppd;           /* display pixels per degree: err_mean and
                                * err_max in degrees; 0: NaN (pixels in
                                * the message)                            */
    float       lambda;        /* the ridge: 0 = 3                         */
    int         max_rows;      /* calibration frames kept: 0 = 2048, at most
                                * 8192 (the fit's time grows with it)    */
    bool        image_mode;    /* MediaPipe's IMAGE mode: the detector on
                                * every frame, no smoothing                */
    uint64_t    cpus[16];      /* Linux: the CPUs of the worker and the
                                * runtime's pools, CPU c at bit c % 64 of
                                * cpus[c / 64]; all 0: the CPUs of the
                                * process's threads without the opener's
                                * (docs/eye.md, "CPU affinity"). Ignored
                                * elsewhere                                */
    const void* ort_api_base;  /* v0.3.0: an OrtApiBase* (what OrtGetApiBase()
                                * returns) to use in place of loading the
                                * runtime: ONNX Runtime linked statically, or
                                * a table of one's own (examples/web/ forwards
                                * it to onnxruntime-web). desc.lib_path and
                                * $YSP_ONNXRUNTIME_PATH are then not read.
                                * Must stay valid until yeye_close().
                                * NULL: load the runtime                   */
    int         workers;       /* v0.4.0: 0 = 2 (the face stages and the
                                * embedding on their own threads, one
                                * frame's embedding beside the next frame's
                                * face stages); 1: one thread runs all     */
} yeye_cam_desc;

/* One camera frame. pixels: rows of w pixels, pitch bytes apart. t_ns: the
 * capture time on the ysp_rt clock (0: the call's time). */
typedef struct yeye_frame {
    const void* pixels;
    int         w, h, pitch, format;
    int64_t     t_ns;
} yeye_frame;

typedef struct yeye_cam_stage {
    uint64_t n;
    double   mean_ms, p50_ms, p99_ms, max_ms;   /* p50 and p99: upper bounds,
                                                 * to 0.1 ms below 51.2 ms and
                                                 * to 1 ms below 562.2 ms (v0.4.0;
                                                 * before, 102.4 ms at most);
                                                 * never above max_ms */
} yeye_cam_stage;

typedef struct yeye_cam_stats {
    uint64_t       fed;          /* frames yeye_cam_feed() took              */
    uint64_t       refused;      /* frames it refused as too large, of an
                                  * unknown format or NULL (a feed while
                                  * closed returns YEYE_ERR_STATE, uncounted) */
    uint64_t       dropped;      /* frames replaced before the worker took them */
    uint64_t       processed;    /* frames the worker finished               */
    uint64_t       faces;        /* ... with a face and a strip              */
    uint64_t       lost;         /* results the reader had no room for       */
    uint64_t       stalls;       /* gaps between frames fed longer than
                                  * desc.silent_ns, counted when seen: a
                                  * "stall" TEXT record then, a GAP record
                                  * when frames come back                    */
    int64_t        stalled_since; /* 0, or the time (ysp_rt) of the last frame
                                  * fed before the stall in progress         */
    uint32_t       rows;         /* calibration frames of the current procedure */
    bool           calibrated;   /* a map is in use                          */
    int64_t        latency_ns;   /* the newest result: its reading minus the capture */
    yeye_cam_stage stage[YEYE_CAM_STAGES];
} yeye_cam_stats;

/* Any thread, one at a time (a second waits up to about 5 ms, then
 * YEYE_ERR_BUSY), and across yeye_close() and a reopen (the feed gate,
 * docs/eye.md): copies the frame (the caller keeps its buffer) and returns.
 * YEYE_OK, YEYE_ERR_ARG (format, size, NULL frame), YEYE_ERR_NA (another
 * backend is open), YEYE_ERR_STATE (closed, or e NULL). */
YEYE_API int  yeye_cam_feed(yeye_tracker* e, const yeye_frame* f);
/* Any thread, as yeye_cam_feed(): YEYE_OK, YEYE_ERR_ARG (out NULL),
 * YEYE_ERR_NA (another backend), YEYE_ERR_STATE (closed, or e NULL),
 * YEYE_ERR_BUSY. */
YEYE_API int  yeye_cam_stats_get(yeye_tracker* e, yeye_cam_stats* out);
/* The camera is gone for good (unplugged, access revoked; the SDL glue's
 * yeye_sdl_camera_event() calls it): any thread, as yeye_cam_feed(). The
 * state goes LOST at once and FAILED at the next connect try (desc.retry_ns),
 * with why in yeye_error() and a "camera" TEXT record; the models are not
 * loaded again, and feeds return YEYE_ERR_STATE. A new yeye_open() clears
 * it. why: copied, at most 127 bytes. */
YEYE_API int  yeye_cam_lost(yeye_tracker* e, const char* why);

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
    /* no planned vblank: 0, "now" */
    (void)yeye_mark((yeye_tracker*)ctx, text, info->deadline_ns > 0 ? info->deadline_ns : 0);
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

/* Outside the include guard: including this header again after SDL3's
 * SDL_camera.h adds the glue for the webcam backend (docs/eye.md). */
#if defined(SDL_camera_h_) && defined(YSP_EYE_H_INCLUDED) && !defined(YEYE__SDL_CAMERA_GLUE)
#define YEYE__SDL_CAMERA_GLUE
#include <SDL3/SDL_timer.h>   /* SDL_GetTicksNS(); SDL_camera.h does not bring it */
/* SDL's frame times on the ysp_rt clock, and the camera's ID. */
typedef struct yeye_sdl_camera {
    int64_t      offset_ns, width_ns;
    SDL_CameraID id;
    int          gone;     /* removed or denied: its frames are SDL's zombie ones */
} yeye_sdl_camera;
/* Once, after SDL_OpenCamera() and before the first frame: the offset of
 * SDL's tick from ysp_rt, the narrowest of 32 bracketed reads. SDL stamps
 * each frame with its tick at the first frame plus the device's time since
 * that frame (SDL_camera.c), so one offset serves the whole open. */
static inline void yeye_sdl_camera_sync(yeye_sdl_camera* c, SDL_Camera* cam) {
    int i;
    c->width_ns = INT64_MAX;
    c->offset_ns = 0;
    c->id = cam ? SDL_GetCameraID(cam) : 0;
    c->gone = 0;
    for (i = 0; i < 32; i++) {
        int64_t t0 = yrt_now_ns(), s = (int64_t)SDL_GetTicksNS(), t1 = yrt_now_ns();
        if (t1 - t0 < c->width_ns) { c->width_ns = t1 - t0; c->offset_ns = t0 + (t1 - t0) / 2 - s; }
    }
}
/* One frame from SDL_AcquireCameraFrame() and its timestamp; the caller
 * releases it after. YEYE_ERR_ARG for a format other than RGB24, BGR24 and
 * the 32-bit RGBA, RGBX, BGRA and BGRX (SDL_OpenCamera() converts to one
 * the spec names: docs/eye.md). */
static inline int yeye_sdl_camera_feed(yeye_tracker* e, const yeye_sdl_camera* c, const SDL_Surface* s,
                                       Uint64 timestamp_ns) {
    yeye_frame f;
    /* after a removal SDL hands out black frames at the requested rate,
     * stamped with SDL_GetTicksNS(): not the camera's */
    if (c->gone) return YEYE_ERR_STATE;
    if (!s) return YEYE_ERR_ARG;
    switch (s->format) {
    case SDL_PIXELFORMAT_RGB24:  f.format = YEYE_PIX_RGB24; break;
    case SDL_PIXELFORMAT_BGR24:  f.format = YEYE_PIX_BGR24; break;
    case SDL_PIXELFORMAT_RGBA32:
    case SDL_PIXELFORMAT_RGBX32: f.format = YEYE_PIX_RGBA32; break;
    case SDL_PIXELFORMAT_BGRA32:
    case SDL_PIXELFORMAT_BGRX32: f.format = YEYE_PIX_BGRA32; break;
    default:                     return YEYE_ERR_ARG;
    }
    f.pixels = s->pixels;
    f.w = s->w;
    f.h = s->h;
    f.pitch = s->pitch;
    f.t_ns = timestamp_ns ? (int64_t)timestamp_ns + c->offset_ns : 0;
    return yeye_cam_feed(e, &f);
}
#if defined(SDL_events_h_)
/* Every event of the caller's loop: true when ev ends this camera
 * (SDL_EVENT_CAMERA_DEVICE_REMOVED or _DENIED for its ID). Then the feeds
 * stop and yeye_cam_lost() ends the session: LOST, then FAILED. */
static inline bool yeye_sdl_camera_event(yeye_tracker* e, yeye_sdl_camera* c, const SDL_Event* ev) {
    const char* why;
    if (!ev || c->gone || c->id == 0) return false;
    if (ev->type == SDL_EVENT_CAMERA_DEVICE_REMOVED) why = "SDL: the camera was removed";
    else if (ev->type == SDL_EVENT_CAMERA_DEVICE_DENIED) why = "SDL: access to the camera was denied";
    else return false;
    if (ev->cdevice.which != c->id) return false;
    c->gone = 1;
    (void)yeye_cam_lost(e, why);
    return true;
}
#endif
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
#if YRT_VERSION_MAJOR == 0 && YRT_VERSION_MINOR < 12
    #error "ysp/eye.h needs ysp/rt.h 0.12.0 or later (yrt_fit_desc.quantum_ns)"
#endif

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    /* the Pupil backends' sockets: winsock2.h before windows.h */
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #if defined(_MSC_VER)
        #include <intrin.h>
        #pragma comment(lib, "ws2_32.lib")
    #endif
    typedef SOCKET yeye__pl_fd;
    #define YEYE__PL_BADFD INVALID_SOCKET
#else
    #include <pthread.h>
    #include <sched.h>
    #include <dlfcn.h>
    #include <sys/types.h>
    #include <sys/socket.h>
    #include <sys/resource.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <arpa/inet.h>
    #include <netdb.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <errno.h>
    #include <poll.h>
    #if defined(__linux__)
        #include <sys/syscall.h>
        #include <sys/prctl.h>
        #if defined(__has_include)
            #if __has_include(<linux/seccomp.h>) && __has_include(<linux/filter.h>) && __has_include(<linux/audit.h>)
                #include <linux/seccomp.h>
                #include <linux/filter.h>
                #include <linux/audit.h>
                #define YEYE__HAVE_SECCOMP 1
            #endif
        #endif
    #endif
    typedef int yeye__pl_fd;
    #define YEYE__PL_BADFD (-1)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* --- atomics, locks, threads ------------------------------------------------- */

#if defined(_MSC_VER) && !defined(__clang__)
static uint32_t yeye__ld(volatile uint32_t* p) { return (uint32_t)_InterlockedOr((volatile long*)p, 0); }
static void     yeye__st(volatile uint32_t* p, uint32_t v) { (void)_InterlockedExchange((volatile long*)p, (long)v); }
static int32_t  yeye__xchg(volatile int32_t* p, int32_t v) { return (int32_t)_InterlockedExchange((volatile long*)p, (long)v); }
static uint32_t yeye__add(volatile uint32_t* p, uint32_t v) { return (uint32_t)_InterlockedExchangeAdd((volatile long*)p, (long)v); }
static uint64_t yeye__ld64r(volatile uint64_t* p) { return *p; }
static void     yeye__st64r(volatile uint64_t* p, uint64_t v) { *p = v; }
static void     yeye__fence_acq(void) { MemoryBarrier(); }
static void     yeye__fence_rel(void) { MemoryBarrier(); }
#else
static uint32_t yeye__ld(volatile uint32_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void     yeye__st(volatile uint32_t* p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static int32_t  yeye__xchg(volatile int32_t* p, int32_t v) { return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL); }
static uint32_t yeye__add(volatile uint32_t* p, uint32_t v) { return __atomic_fetch_add(p, v, __ATOMIC_RELAXED); }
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
/* Priority inheritance where POSIX has it: yeye_mark() takes the queue's
 * lock from an elevated frame thread, and the reader may hold it at a
 * lower priority (docs/eye.md, "Decisions"). */
static void yeye__lock_init(yeye__mutex* m) {
#if defined(_POSIX_THREAD_PRIO_INHERIT) && _POSIX_THREAD_PRIO_INHERIT > 0
    pthread_mutexattr_t a;
    if (pthread_mutexattr_init(&a) == 0) {
        int ok = pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT) == 0 && pthread_mutex_init(m, &a) == 0;
        pthread_mutexattr_destroy(&a);
        if (ok) return;
    }
#endif
    pthread_mutex_init(m, NULL);
}
static void yeye__lock_free(yeye__mutex* m) { pthread_mutex_destroy(m); }
static void yeye__lock(yeye__mutex* m)      { pthread_mutex_lock(m); }
static void yeye__unlock(yeye__mutex* m)    { pthread_mutex_unlock(m); }
#endif
/* The locks live in the instance (no allocation). */
typedef char yeye__lock_fits[sizeof(yeye__mutex) <= 64 ? 1 : -1];
typedef char yeye__sample_is_64[sizeof(yeye_sample) == 64 ? 1 : -1];

static yeye__mutex* yeye__mx(yeye_tracker* e)  { return (yeye__mutex*)(void*)e->lock_mem.b; }

/* The reader's: the last failed try's reason, which a wait and
 * yeye_error() read under the lock (v0.12.0). Never after FAILED is
 * published */
static void yeye__why(yeye_tracker* e, const char* why) {
    yeye__lock(yeye__mx(e));
    snprintf(e->why, sizeof e->why, "%s", why);
    yeye__unlock(yeye__mx(e));
}
static yeye__mutex* yeye__qmx(yeye_tracker* e) { return (yeye__mutex*)(void*)e->qlock_mem.b; }

static int64_t yeye__now(const yeye_tracker* e) { return e->d.now ? e->d.now(e->d.now_ctx) : yrt_now_ns(); }

/* t + d for a d >= 0, saturated at INT64_MAX ("forever"). */
static int64_t yeye__after(int64_t t, int64_t d) { return d > 0 && t > INT64_MAX - d ? INT64_MAX : t + d; }

/* A sleep with no spin: yrt_sleep_ns() spins its last 200 us, which at a
 * 500 us poll kept 40 % of a core busy (docs/eye.md, "Results"). On the
 * real counter, never ysp/rt.h's virtual clock (v0.6.3): there a sleep
 * off the driver waits for the driver to move the clock, so a yeye_close()
 * on the driver joined a reader that never woke, and a sleep on the driver
 * jumped the clock, so a wait's naps ran its time out at once. On the real
 * clock this is the wait yrt_sleep_until() makes. Saturated, as
 * desc.poll_ns has no upper bound. */
static void yeye__nap(int64_t ns) { (void)yrt_real_sleep_until(yeye__after(yrt_real_ns(), ns), 0); }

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
    case YEYE_BACKEND_MOUSE:      return "mouse";
    case YEYE_BACKEND_WEBCAM:     return "webcam";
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

/* How long yeye_newest() tries: a write is 8 stores (nanoseconds), so an
 * interrupt inside one costs microseconds, and only a reader thread
 * preempted inside one holds the slot longer; the frame thread must not
 * spin until it runs again. */
#define YEYE__NEWEST_NS 50000
/* Test-only seams, not API: tests/adapt/eye_test.c stalls the reader of
 * the newest slot just before its clock read, and writes the slot during
 * its copy. */
#ifndef YEYE__NEWEST_STALL
#define YEYE__NEWEST_STALL() ((void)0)
#endif
#ifndef YEYE__NEWEST_COPY
#define YEYE__NEWEST_COPY() ((void)0)
#endif

YEYE_API bool yeye_newest(yeye_tracker* e, yeye_sample* out) {
    uint64_t w[8];
    int64_t t0 = 0;
    uint32_t tries;
    if (!e || !out) return false;
    for (tries = 1;; tries++) {
        uint32_t s1, s2;
        int i, late = 0;
        /* the clock only on the slow path, every 64 tries; the real
         * counter, as the virtual clock stands still while this spins.
         * Before the look, which decides: a caller stalled between a look
         * at a write in progress and a clock read after it gave up on a
         * write that ended in the stall (v0.12.1) */
        if ((tries & 63u) == 0) {
            int64_t t;
            YEYE__NEWEST_STALL();
            t = yrt_real_ns();
            if (t0 == 0) t0 = t;
            else late = t - t0 > YEYE__NEWEST_NS;
        }
        s1 = yeye__ld(&e->nseq);
        if (s1 & 1u) { if (late) return false; continue; }
        for (i = 0; i < 8; i++) w[i] = yeye__ld64r(&e->nw[i]);
        YEYE__NEWEST_COPY();
        yeye__fence_acq();
        s2 = yeye__ld(&e->nseq);
        if (s1 != s2) { if (late) return false; continue; }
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

/* A text for a tracker (a command, a read's name, a topic): a, b and c
 * joined, or -1 and out empty when they do not fit cap. Cut short, it
 * would be another command, so the callers refuse it (v0.8.1). memcpy,
 * not snprintf: GCC 15 and 16 warn (-Wformat-truncation) where they
 * cannot see the callers' length checks. */
static int yeye__join(char* out, size_t cap, const char* a, const char* b, const char* c) {
    size_t na = strlen(a), nb = strlen(b), nc = strlen(c);
    if (cap == 0) return -1;
    if (na + nb + nc >= cap) {
        out[0] = '\0';
        return -1;
    }
    memcpy(out, a, na);
    memcpy(out + na, b, nb);
    memcpy(out + na + nb, c, nc + 1);
    return (int)(na + nb + nc);
}

/* A text for the caller or the log (a reply, a saved value), cut to cap
 * as documented. Not snprintf, for the same warning. */
static void yeye__cut(char* out, size_t cap, const char* s) {
    size_t n;
    if (!out || !cap) return;
    n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

/* TEXT records "<what> <text>", as many as the text needs (v0.11.0: as
 * ysp/device.h v0.9.0 writes them), 36 minus the what's length characters
 * of text in each. The last two bytes number the text and the record in
 * it: a full ring refuses records, and without the numbers a reader cannot
 * tell a text with a refused record from a whole one. A full record
 * continues the text and a shorter one ends it, so a text whose length is
 * a multiple of the room gets an empty last record: without it, a lost
 * last record would look like a whole text. The number is a fetch-add:
 * the open, the reader, the connect helper and the close write texts, and
 * a plain increment could give two texts one number. TEXT records come at
 * a connect, a command, a mark or a loss, beside a library call, never
 * per sample. `what` is one of this file's short literals. */
static void yeye__text(yeye_tracker* e, int64_t t, const char* what, const char* text) {
    enum { CAP = (int)sizeof(((yrt_payload*)0)->text) };
    size_t n, i = 0, w, room, k;
    unsigned piece = 0;
    unsigned char no;
    if (!e->d.ring || !text) return;
    n = strlen(text);
    w = strlen(what);
    if (w > CAP - 5) w = CAP - 5;
    room = (size_t)CAP - 4 - w;   /* the string's NUL at [37] at the latest */
    /* the index is a byte: a text past 256 records is cut so that its
     * 256th is short and ends it (the longest text here takes 9) */
    if (n > 256u * room - 1u) n = 256u * room - 1u;
    no = (unsigned char)yeye__add(&e->text_no, 1u);
    do {
        yrt_payload u;
        k = n - i < room ? n - i : room;
        memset(&u, 0, sizeof u);
        memcpy(u.text, what, w);
        u.text[w] = ' ';
        memcpy(u.text + w + 1, text + i, k);
        u.bytes[YEYE_TEXT_NO] = no;
        u.bytes[YEYE_TEXT_PIECE] = (unsigned char)piece++;
        yeye__rec(e, (uint16_t)YEYE_REC_TEXT, t, &u);
        i += k;
    } while (k == room);    /* a full record continues: the text ends at a shorter one */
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
#define YEYE__PROBE_BACKOFF 8    /* answers, none usable: back off as a
                                  * timeout does, not counted as one       */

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
    uint16_t    evflags;         /* EVENT: yin_event.mods (YEYE_EV_ONLINE)  */
} yeye__item;

typedef struct yeye__backend {
    const char* name;
    int64_t quantum_ns;          /* the BRACKET reply's resolution (EyeLink: 1 ms) */
    int64_t width_ns;            /* desc.max_width_ns's default for this link */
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
    /* t_ns: the mark's host time; *dev: the core's device time for it, which a
     * backend that sends its own (YEYE_MARK_DEVTIME) replaces */
    int  (*message)(yeye_tracker* e, const char* text, int64_t t_ns, int64_t late_ns, int64_t* dev,
                    uint32_t* flags, int32_t* sent_ms);
    int  (*command)(yeye_tracker* e, const char* text);
    int  (*command_poll)(yeye_tracker* e, char* reply, size_t cap);
    int  (*file)(yeye_tracker* e, int op, const char* a, const char* b, int64_t* bytes);
    int  (*cal)(yeye_tracker* e, int op, int arg, float x, float y);
    int  (*cal_poll)(yeye_tracker* e, yeye_cal* c);
    /* v0.6.0. cal_shown: the current target seq appeared at onset; the
     * YEYE_TGT_* bits it adds (MOVED, KEPT), 0 for a record only. NULL:
     * yeye_cal_shown() is YEYE_ERR_NA. cal_target: the capture window and
     * the frames of target seq, which ended; YEYE__PENDING while frames
     * may still come. NULL: no window */
    uint32_t (*cal_shown)(yeye_tracker* e, uint32_t seq, int64_t onset);
    int  (*cal_target)(yeye_tracker* e, uint32_t seq, int64_t* w0, int64_t* w1, uint32_t* frames);
    /* v0.7.0. var starts a read of a variable, var_poll takes its answer
     * (YEYE__PENDING until it came); NULL: yeye_eyelink_read() is
     * YEYE_ERR_NA. mode: the tracker's mode bits for
     * yeye_stats.eyelink_mode; NULL: -1 */
    int  (*var)(yeye_tracker* e, const char* name);
    int  (*var_poll)(yeye_tracker* e, char* reply, size_t cap);
    int  (*mode)(yeye_tracker* e);
    /* v0.7.0. notify sends a notification (payload: a msgpack map that
     * holds the subject); command_poll takes its answer. NULL:
     * yeye_pupil_core_notify() is YEYE_ERR_NA */
    int  (*notify)(yeye_tracker* e, const char* subject, const uint8_t* payload, size_t n);
    /* v0.8.1. setup: the backend's own commands after a connect, after the
     * real-time fix-up and desc.eyelink_restore's reads; NULL: none */
    void (*setup)(yeye_tracker* e);
} yeye__backend;

static const yeye__backend* yeye__be(const yeye_tracker* e) { return (const yeye__backend*)e->be; }

/* A request's answer within wait_ns, on the connect helper or at the close,
 * where no reader steps: the backend's own start and poll, waited for here
 * (EyeLink's screen_pixel_coords at each connect too). */
static int yeye__wait_poll(yeye_tracker* e, int read, char* reply, size_t cap, int64_t wait_ns) {
    const yeye__backend* be = yeye__be(e);
    int64_t end = yeye__after(yeye__now(e), wait_ns), real_end = yeye__after(yrt_real_ns(), wait_ns);
    for (;;) {
        /* the clocks before the poll: a caller stalled between the poll
         * and a clock read after it gave up on an answer that came in the
         * stall (v0.10.0) */
        int late = yeye__now(e) >= end || yrt_real_ns() >= real_end;
        int rc = read ? be->var_poll(e, reply, cap) : be->command_poll(e, reply, cap);
        if (rc != YEYE__PENDING) return rc;
        /* a desc.now that does not move: the real clock ends the wait. Not
         * two equal reads: Windows' clock steps 100 ns, so a moving clock
         * read twice in a row can match. yrt_real_ns(), not yrt_now_ns():
         * on ysp/rt.h's virtual clock that stands still too while its
         * driver waits here (v0.6.2), also without desc.now, as the nap
         * no longer moves it (v0.6.3) */
        if (late) return YEYE_ERR_TIMEOUT;
        if (!e->d.now) yeye__nap(200000);
    }
}

static int yeye__var_wait(yeye_tracker* e, const char* name, char* reply, size_t cap, int64_t wait_ns) {
    const yeye__backend* be = yeye__be(e);
    int rc;
    if (reply && cap) reply[0] = '\0';
    if (!be->var) return YEYE_ERR_NA;
    rc = be->var(e, name);
    return rc != YEYE_OK ? rc : yeye__wait_poll(e, 1, reply, cap, wait_ns);
}

static int yeye__cmd_wait(yeye_tracker* e, const char* text, char* reply, size_t cap, int64_t wait_ns) {
    const yeye__backend* be = yeye__be(e);
    int rc;
    if (reply && cap) reply[0] = '\0';
    if (!be->command) return YEYE_ERR_NA;
    rc = be->command(e, text);
    return rc != YEYE_OK ? rc : yeye__wait_poll(e, 0, reply, cap, wait_ns);
}

/* A value of numbers between commas ("0.000000,0.000000,1023.000000,
 * 767.000000", screen_pixel_coords as a read answers it) goes back with
 * spaces: the form of the SDK's and PsychoPy's numeric commands. A list of
 * words keeps its commas, as the SDK's "link_sample_data = LEFT,RIGHT,..."
 * (docs/eye.md, "Save and restore"). */
static void yeye__restore_value(char* v) {
    size_t i, n = strlen(v);
    int numbers = n > 0, commas = 0;
    for (i = 0; i < n && numbers; i++) {
        char c = v[i];
        if (c == ',') {
            commas++;
            numbers = i > 0 && i + 1 < n && v[i + 1] != ',';
        } else {
            numbers = (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E';
        }
    }
    if (numbers && commas)
        for (i = 0; v[i]; i++)
            if (v[i] == ',') v[i] = ' ';
}

/* The command that writes a saved value back, "name = value", in text
 * (YEYE_TEXT_MAX bytes); -1 when the value does not fit rs_val or the
 * command does not fit one command (240 characters, the limit of
 * yeye_command(); the library trims past 243). A value cut to fit would
 * set the tracker to another value. A line end at the value's end is
 * left out of the command (a command is one line); a value that is empty
 * or only spaces, or one with a control byte in it, is -1 too (v0.8.1):
 * "name = " is not the setting that was read, and desc.commands refuses
 * control bytes for the same reason. */
static int yeye__restore_cmd(const char* name, const char* value, char* text) {
    char val[YEYE_EYELINK_VALUE_MAX];
    size_t i, n = strlen(value);
    text[0] = '\0';
    if (n >= sizeof val) return -1;
    while (n > 0 && (value[n - 1] == '\n' || value[n - 1] == '\r')) n--;
    for (i = 0; i < n && value[i] == ' '; i++) {}
    if (i == n) return -1;   /* empty or blank */
    for (i = 0; i < n; i++)
        if ((unsigned char)value[i] < 0x20 || (unsigned char)value[i] == 0x7f) return -1;
    memcpy(val, value, n);
    val[n] = '\0';
    yeye__restore_value(val);
    return yeye__join(text, YEYE_TEXT_MAX, name, " = ", val);
}

/* yeye_close() has begun: the reader ends, and so do the connect's
 * setup steps (yeye__conn_setup) */
static bool yeye__stopping(yeye_tracker* e) {
    int s;
    yeye__lock(yeye__mx(e));
    s = e->stop;
    yeye__unlock(yeye__mx(e));
    return s != 0;
}

/* desc.eyelink_restore at the first connect, on the connect helper:
 * yeye__conn_setup() calls it for every backend, before the backend's own
 * commands (EyeLink's screen_pixel_coords). Once per connect, and only until a connect succeeded
 * with it (rs_saved): a reconnect would read the values this session set.
 * A name that cannot be read is kept with its error and skipped at the
 * close; the connect goes on. */
static void yeye__save(yeye_tracker* e) {
    int k;
    if (e->rs_saved || e->conn_saved || e->rs_n == 0) return;
    e->conn_saved = 1;
    for (k = 0; k < e->rs_n; k++) {
        char r[256], text[YEYE_TEXT_MAX];
        int rc;
        if (yeye__stopping(e)) {
            /* the close came: not read, so not written back */
            e->rs_val[k][0] = '\0';
            e->rs_rc[k] = YEYE_ERR_STATE;
            continue;
        }
        rc = yeye__var_wait(e, e->rs_name[k], r, sizeof r, YRT_MS(500));
        /* refused here, not at the close: yeye_eyelink_saved() and the SAVE
         * record then say that it will not go back */
        if (rc == YEYE_OK && yeye__restore_cmd(e->rs_name[k], r, text) < 0) rc = YEYE_ERR_ARG;
        yeye__cut(e->rs_val[k], sizeof e->rs_val[k], r);
        e->rs_rc[k] = rc;
    }
}

/* The next line of desc.eyelink_restore or desc.commands from s + *at,
 * empty lines skipped: its start in *start and its length; 0 at the end. One string
 * of lines, not an array of pointers, so that a desc can point into a
 * struct that moves (ysp/rigfile.h's role). */
static size_t yeye__line(const char* s, size_t* at, const char** start) {
    size_t i = *at, n = 0;
    while (s[i] == '\n') i++;
    while (s[i + n] && s[i + n] != '\n') n++;
    *start = s + i;
    *at = i + n;
    return n;
}

static void yeye__map_point(yeye_tracker* e, int eye, float* x, float* y) {
    if (e->d.map) e->d.map(e->d.map_ctx, eye, x, y);
}

/* --- the loader ---------------------------------------------------------------------- */

#if defined(_WIN32)
/* A UTF-8 path as UTF-16 for the W functions (the A ones take the ANSI code
 * page), malloc'd; NULL when it is not UTF-8. */
static wchar_t* yeye__wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    wchar_t* w;
    if (n <= 0) return NULL;
    w = (wchar_t*)malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) != n) {
        free(w);
        w = NULL;
    }
    return w;
}
#endif

/* p: UTF-8 on Windows. */
static void* yeye__dlopen(const char* p) {
#if defined(_WIN32)
    /* never the current folder, where a data file's neighbor could be
     * planted: a bare name by the safe search, a path with its own folder
     * for its dependencies (as ysp/net.h loads liblsl) */
    wchar_t* w = yeye__wide(p);
    void* h = NULL;
    if (!w) return NULL;
    if (wcschr(w, L'\\') || wcschr(w, L'/')) {
        DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
        wchar_t* full = n ? (wchar_t*)malloc((size_t)n * sizeof *full) : NULL;
        if (full && GetFullPathNameW(w, n, full, NULL) < n)
            h = (void*)LoadLibraryExW(full, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
        free(full);
    } else {
        h = (void*)LoadLibraryExW(w, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    free(w);
    return h;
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
/* The variable as UTF-8 (Windows: read as UTF-16), or NULL. */
static const char* yeye__env(const char* name, char* buf, size_t cap) {
#if defined(_WIN32)
    /* not getenv(): MSVC deprecates it, and it gives the ANSI code page */
    wchar_t wname[64];
    wchar_t* w;
    DWORD n;
    int k;
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 64) <= 0) return NULL;
    n = GetEnvironmentVariableW(wname, NULL, 0);
    if (n == 0 || !(w = (wchar_t*)malloc((size_t)n * sizeof *w))) return NULL;
    k = GetEnvironmentVariableW(wname, w, n) < n ? WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, (int)cap, NULL, NULL) : 0;
    free(w);
    return k > 1 ? buf : NULL;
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

/* The library's constants (eyelink.h, eye_data.h, core_expt.h). */
#define YEYE__EL_TEXT_MAX         243  /* the library trims a message past this */
/* A mark's text for EyeLink: 243 less the longest delay prefix, "2147483647 " */
#define YEYE__EL_MARK_MAX         232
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
#define YEYE__EL_REPLY_BUF        1024 /* eyelink_read_reply()'s buffer      */
#define YEYE__EL_WIDE_MAX         20   /* time replies in a row wider than
                                        * max_width_ns before a back-off   */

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
#define YEYE__ELC_RESULT 3  /* the result is in; the caller's accept or
                             * discard is next                            */
#define YEYE__EL_KEY_ENTER 13
#define YEYE__EL_KEY_ESC   27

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
    /* eyelink_read_reply() takes no size: libeyelink_core 1.7, 1.9 and 2.0
     * (Linux) strcpy a reply of at most 199 characters from a 200-byte
     * buffer (docs/eye.md, "Reading a variable"); five times that here, for
     * a library not disassembled */
    char     var_buf[YEYE__EL_REPLY_BUF];
    int      wide_run, wide_logged;   /* time replies too wide in a row; logged */
    int64_t  wide_min;                /* the narrowest of them, ns            */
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
    YEYE__S(eyelink_send_keybutton), YEYE__S(eyelink_driftcorr_start), YEYE__S(eyelink_apply_driftcorr),
    YEYE__S(eyelink_read_request), YEYE__S(eyelink_read_reply)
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

/* The library stays loaded. Its open starts a thread of its own, a failed
 * open too; close_eyelink_connection() ends it (and waited for it, 1 to
 * 122 ms, with 2.0.0.548), but a dlclose() under a thread or handler the
 * library left running ends the process (SIGSEGV, before failed opens were
 * closed: docs/eye.md, "The library's behavior"). Unloading saves nothing a
 * session needs; a later open finds it loaded. */
static void yeye__el_unload(yeye_tracker* e) {
    yeye__el* b = yeye__elb(e);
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

static int yeye__el_connect(yeye_tracker* e, yeye_info* info) {
    yeye__el* b = yeye__elb(e);
    char buf[256];
    int16_t rc;
    int k;
    if (!e->d.dummy) {
        snprintf(buf, sizeof buf, "%s", e->d.address ? e->d.address : "100.1.1.1");
        if (b->f.set_eyelink_address(buf) != 0) {
            snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: libeyelink_core cannot parse the address %.60s", buf);
            return YEYE__FATAL;
        }
    }
    rc = b->f.open_eyelink_connection((int16_t)(e->d.dummy ? 1 : 0));
    /* a failed open leaves the library's thread running: close it, every
     * time (2 threads to 1 measured with libeyelink_core 2.0.0.548) */
    if (rc != 0 || b->f.eyelink_is_connected() == 0) b->f.close_eyelink_connection();
    if (rc == YEYE__EL_WRONG_LINK) {
        snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: the tracker's link version does not match libeyelink_core's");
        return YEYE__FATAL;
    }
    if (rc != 0) return YEYE_ERR_TRACKER;
    if (b->f.eyelink_is_connected() == 0) return YEYE_ERR_TRACKER;
    b->connected = 1;
    b->have_ms = 0;
    b->rate_known = 0;
    b->wide_run = b->wide_logged = 0;
    b->cal_phase = YEYE__ELC_NONE;
    memset(buf, 0, sizeof buf);
    k = b->f.eyelink_get_tracker_version(buf);
    info->kind = k;
    snprintf(info->model, sizeof info->model, "%.63s", buf[0] ? buf : (e->d.dummy ? "simulation" : "?"));
    /* libeyelink_core has no call for a serial or a host ID (core_expt.h,
     * eyelink.h of the 2.0 kit) */
    info->serial[0] = '\0';
    memset(buf, 0, sizeof buf);
    b->f.eyelink_dll_version(buf);
    snprintf(info->lib, sizeof info->lib, "%.63s", buf);
    info->eyes = -1;
    info->rate_hz = 0;
    info->units = YEYE_UNITS_SCREEN_PX;
    info->pupil_unit = YEYE_PUPIL_ARBITRARY;
    info->calibration = true;
    info->dummy = e->d.dummy;
    return YEYE_OK;
}

/* After the connect's real-time fix-up and the restore's reads
 * (yeye__conn_setup) */
static void yeye__el_setup(yeye_tracker* e) {
    yeye__el* b = yeye__elb(e);
    if (e->d.screen_w > 0 && e->d.screen_h > 0) {
        char buf[64], m[96];
        snprintf(buf, sizeof buf, "screen_pixel_coords = 0 0 %d %d", e->d.screen_w - 1, e->d.screen_h - 1);
        (void)yeye__cmd_wait(e, buf, NULL, 0, YRT_MS(500));
        snprintf(m, sizeof m, "DISPLAY_COORDS 0 0 %d %d", e->d.screen_w - 1, e->d.screen_h - 1);
        (void)b->f.eyelink_send_message_ex(0u, m);
    }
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
    int64_t a, c, end, real_end;
    double u;
    if (!bracket) goto sdk;
    (void)b->f.eyelink_read_time();   /* a late answer to an earlier request: not this one's */
    a = yeye__now(e);
    (void)b->f.eyelink_request_time();
    end = a + YRT_MS(5);
    real_end = yrt_real_ns() + YRT_MS(5);
    for (;;) {
        r = b->f.eyelink_read_time();
        c = yeye__now(e);
        /* a desc.now that does not move; the real counter, as the virtual
         * clock does not move here either, with desc.now or without: a
         * reader spinning here never saw its stop (v0.6.3) */
        if (r != 0 || c >= end || yrt_real_ns() >= real_end) break;
    }
    /* a reader preempted between the read and the clock passed the end
     * while the reply came: one more read, so that an answering tracker is
     * not taken for a silent one (a second without BRACKET probes). The
     * pair is at least 5 ms wide: refused under the 2 ms default of
     * max_width_ns, taken, honestly bracketed, under a desc.max_width_ns
     * of 5 ms or more (v0.10.0) */
    if (r == 0) {
        r = b->f.eyelink_read_time();
        c = yeye__now(e);
    }
    if (r != 0) {
        *dev_ns = yeye__el_ms(b, r) * 1000000;
        *t0 = a;
        *t1 = c;
        bits |= YEYE__PROBE_BRACKET;
        /* no pair the fit takes in YEYE__EL_WIDE_MAX probes: a tracker
         * that answers after max_width_ns, or a reader preempted in every
         * spin, would spin up to 5 ms each probe_ns for nothing (14.6 % of
         * a core with replies in 4 ms) on a reader that may run
         * SCHED_FIFO. So the second's back-off of a timeout. Not after 5:
         * on a link with some narrow replies, runs of 5 wide ones are
         * common, and the back-offs cost most of the narrow pairs
         * (docs/eye.md, "Unanswered time requests") (v0.10.0) */
        if (c - a > e->d.max_width_ns) {
            if (b->wide_run == 0 || c - a < b->wide_min) b->wide_min = c - a;
            if (++b->wide_run >= YEYE__EL_WIDE_MAX) {
                b->wide_run = 0;
                bits |= YEYE__PROBE_BACKOFF;
                if (!b->wide_logged) {
                    char msg[200];
                    b->wide_logged = 1;
                    snprintf(msg, sizeof msg, "time replies wider than desc.max_width_ns (%.2f ms) %d in a row, "
                             "the narrowest %.2f ms: the next request in 1 s. A larger desc.max_width_ns takes "
                             "them (logged once a connection)", (double)e->d.max_width_ns / 1e6,
                             YEYE__EL_WIDE_MAX, (double)b->wide_min / 1e6);
                    yeye__text(e, c, "probe", msg);
                }
            }
        } else {
            b->wide_run = 0;
        }
    } else {
        b->wide_run = 0;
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
        /* the read's end: the estimate lags the tracker (LATE fit, TIME), so
         * the pair's host time may be late, never early */
        *sdk_t = c;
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

static int yeye__el_message(yeye_tracker* e, const char* text, int64_t t_ns, int64_t late_ns, int64_t* dev,
                            uint32_t* flags, int32_t* sent_ms) {
    yeye__el* b = yeye__elb(e);
    char buf[YEYE_TEXT_MAX + 16];
    uint32_t exectime = 0;
    int64_t ms = late_ns > 0 ? (late_ns + 500000) / 1000000 : 0;
    (void)t_ns; (void)dev;
    if (ms > 0x7fffffff) ms = 0x7fffffff;
    *sent_ms = (int32_t)ms;
    if (e->d.msg_offset == YEYE_MSG_EXECTIME) {
        /* the SDK's example: a negative exectime stamps the message earlier */
        exectime = (uint32_t)(0u - (uint32_t)ms);
        snprintf(buf, sizeof buf, "%s", text);
        *flags |= YEYE_MARK_EXECTIME;
    } else if (ms > 0 || (text[0] >= '0' && text[0] <= '9') ||
               ((text[0] == '-' || text[0] == '+') && text[1] >= '0' && text[1] <= '9')) {
        /* a text that starts with a number gets "0 " too: Data Viewer would
         * take its number for the delay */
        snprintf(buf, sizeof buf, "%d %s", (int)ms, text);
        *flags |= YEYE_MARK_PREFIX;
    } else {
        snprintf(buf, sizeof buf, "%s", text);
    }
    return b->f.eyelink_send_message_ex(exectime, buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_command(yeye_tracker* e, const char* text) {
    char buf[YEYE_TEXT_MAX];
    if (yeye__join(buf, sizeof buf, text, "", "") < 0) return YEYE_ERR_ARG;
    return yeye__elb(e)->f.eyelink_send_command(buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

static int yeye__el_command_poll(yeye_tracker* e, char* reply, size_t cap) {
    yeye__el* b = yeye__elb(e);
    char buf[256];
    int r = b->f.eyelink_command_result();
    if (r == YEYE__EL_NO_REPLY) return YEYE__PENDING;
    memset(buf, 0, sizeof buf);
    if (b->f.eyelink_last_message(buf) > 0) yeye__cut(reply, cap, buf);
    return r == YEYE__EL_OK_RESULT ? YEYE_OK : YEYE_ERR_TRACKER;
}

/* A read of a variable. The library sends the request with a serial
 * number and takes only the reply that carries it, and the request resets
 * its reply to NO_REPLY (disassembled: libeyelink_core 1.7, 1.9 and 2.0 on
 * Linux), so the answer to an earlier read that timed out is not taken
 * for this one. The read_reply() before the request takes a reply that
 * came already, for a library that keeps one until it is read. The
 * library's simulation never answers a read (2.0's read_reply returns
 * NO_REPLY while dummy_connected): NA, not a wait for nothing. */
static int yeye__el_var(yeye_tracker* e, const char* name) {
    yeye__el* b = yeye__elb(e);
    char buf[YEYE_TEXT_MAX];
    if (e->d.dummy) return YEYE_ERR_NA;
    if (yeye__join(buf, sizeof buf, name, "", "") < 0) return YEYE_ERR_ARG;
    memset(b->var_buf, 0, sizeof b->var_buf);
    (void)b->f.eyelink_read_reply(b->var_buf);
    return b->f.eyelink_read_request(buf) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
}

/* The tracker answers a name it does not know with this text as a reply
 * (PsychoPy's SR Research plugin compares the reply with it; not seen on a
 * tracker here) */
static int yeye__el_unknown_var(const char* r) {
    while (*r == ' ') r++;
    return strncmp(r, "Unknown Variable Name", 21) == 0;
}

static int yeye__el_var_poll(yeye_tracker* e, char* reply, size_t cap) {
    yeye__el* b = yeye__elb(e);
    memset(b->var_buf, 0, sizeof b->var_buf);
    if (b->f.eyelink_read_reply(b->var_buf) != YEYE__EL_OK_RESULT) return YEYE__PENDING;
    b->var_buf[sizeof b->var_buf - 1] = '\0';
    yeye__cut(reply, cap, b->var_buf);
    return yeye__el_unknown_var(b->var_buf) ? YEYE_ERR_TRACKER : YEYE_OK;
}

static int yeye__el_mode(yeye_tracker* e) { return yeye__elb(e)->f.eyelink_current_mode(); }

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
        if (b->cal_phase == YEYE__ELC_RESULT) {
            /* keep the result: Enter at the result screen (EyeLink 1000 Plus
             * manual, p. 52), or a drift check applied */
            b->cal_phase = YEYE__ELC_NONE;
            if (b->cal_what == YEYE_CAL_DRIFT) return b->f.eyelink_apply_driftcorr() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
            return b->f.eyelink_send_keybutton((uint16_t)YEYE__EL_KEY_ENTER, 0, YEYE__EL_KB_PRESS) == 0 ? YEYE_OK
                                                                                                   : YEYE_ERR_TRACKER;
        }
        return b->f.eyelink_accept_trigger() == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    case YEYE__CAL_KEY:
        return b->f.eyelink_send_keybutton((uint16_t)arg, 0, YEYE__EL_KB_PRESS) == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    default:   /* STOP: off line ends setup, calibration and drift checks */
        /* at the result screen, Escape discards the result first (a drift
         * check's result is only applied on accept) */
        if (b->cal_phase == YEYE__ELC_RESULT && b->cal_what != YEYE_CAL_DRIFT)
            (void)b->f.eyelink_send_keybutton((uint16_t)YEYE__EL_KEY_ESC, 0, YEYE__EL_KB_PRESS);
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
    if (b->cal_phase == YEYE__ELC_NONE || b->cal_phase == YEYE__ELC_RESULT) return YEYE_OK;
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
    /* the end of the procedure, not an acceptance: the tracker waits at its
     * result screen for Enter or Escape (EyeLink 1000 Plus manual, pp. 52
     * and 100), and a drift check's result is applied only when asked. 0
     * OK and 1 poor go to the caller's decision */
    if (r == YEYE__EL_OK_RESULT || r == 1) {
        c->state = YEYE_CAL_RESULT;
        b->cal_phase = YEYE__ELC_RESULT;
        return YEYE_OK;
    }
    c->state = r == YEYE__EL_ABORT_RESULT ? YEYE_CAL_ABORTED : YEYE_CAL_FAILED;
    b->cal_phase = YEYE__ELC_NONE;
    return YEYE_OK;
}

/* The tracker takes no display time, and whether a message sent during
 * setup reaches the EDF is not known: the onset goes to the record only. */
static uint32_t yeye__el_cal_shown(yeye_tracker* e, uint32_t seq, int64_t onset) {
    (void)e; (void)seq; (void)onset;
    return 0u;
}

static const yeye__backend yeye__eyelink = {
    "eyelink", 1000000, YRT_MS(2), yeye__el_load, yeye__el_unload, yeye__el_connect, yeye__el_disconnect, yeye__el_alive,
    yeye__el_probe, yeye__el_read, yeye__el_record, yeye__el_record_poll, yeye__el_message,
    yeye__el_command, yeye__el_command_poll, yeye__el_file, yeye__el_cal, yeye__el_cal_poll, yeye__el_cal_shown, NULL,
    yeye__el_var, yeye__el_var_poll, yeye__el_mode, NULL, yeye__el_setup
};

/* ======================================================================= *
 *   PUPIL LABS NEON AND CORE: the wire formats (no I/O, no allocation;   *
 *   every length checked; tests/fuzz/eye_fuzz.c feeds them)              *
 * ======================================================================= */
#if defined(__GNUC__)
#define YEYE__PL_FN static __attribute__((unused))
#else
#define YEYE__PL_FN static
#endif

/* Results. 0 or more is success (a count or a length). */
#define YEYE__PL_E_SHORT   (-1)  /* need more bytes                           */
#define YEYE__PL_E_BAD     (-2)  /* malformed                                 */
#define YEYE__PL_E_BIG     (-3)  /* larger than a fixed limit                 */
#define YEYE__PL_E_IO      (-4)  /* socket error                              */
#define YEYE__PL_E_TIMEOUT (-5)  /* no answer in time                         */
#define YEYE__PL_E_CLOSED  (-6)  /* the peer closed the connection            */
#define YEYE__PL_E_PROTO   (-7)  /* the peer answered, but not as expected    */
#define YEYE__PL_E_SILENT  (-8)  /* connected, but no data for silence_ns     */
#define YEYE__PL_E_NOTREADY (-9) /* the device is up, the stream is not (Neon:
                                  * glasses not connected)                     */
#define YEYE__PL_E_ARG     (-10)
#define YEYE__PL_E_CANCEL  (-11) /* the caller's cancel hook said stop        */

/* A connect's steps each wait up to their timeout; between steps the
 * caller's hook can end it early (a close during the connect). */
#define YEYE__PL_STOP(c, u) ((c) && (c)(u))

YEYE__PL_FN const char* yeye__pl_strerror(int rc) {
    switch (rc) {
    case YEYE__PL_E_SHORT: return "truncated";
    case YEYE__PL_E_BAD: return "malformed";
    case YEYE__PL_E_BIG: return "too large";
    case YEYE__PL_E_IO: return "socket error";
    case YEYE__PL_E_TIMEOUT: return "timeout";
    case YEYE__PL_E_CLOSED: return "connection closed";
    case YEYE__PL_E_PROTO: return "unexpected answer";
    case YEYE__PL_E_SILENT: return "no data";
    case YEYE__PL_E_NOTREADY: return "stream not available";
    case YEYE__PL_E_ARG: return "bad argument";
    case YEYE__PL_E_CANCEL: return "cancelled";
    default: return rc >= 0 ? "ok" : "unknown error";
    }
}

/* ======================================================================
 * The common sample
 * ====================================================================== */

/* What a sample is. Neon sends closed fixations, saccades and blinks (start
 * and end) and onsets; Core sends fixation updates (folded into an onset and
 * a closed fixation by yeye__pl_fixtrack) and blink onsets and offsets. */
enum {
    YEYE__PL_K_NONE = 0,
    YEYE__PL_K_GAZE = 1,
    YEYE__PL_K_PUPIL = 2,         /* Core pupil.* (one eye's detector)     */
    YEYE__PL_K_FIXATION = 3,      /* closed: t_ns start, end_ns end         */
    YEYE__PL_K_SACCADE = 4,       /* closed                                 */
    YEYE__PL_K_FIX_ONSET = 5,
    YEYE__PL_K_SAC_ONSET = 6,
    YEYE__PL_K_BLINK = 7,         /* closed (Neon)                          */
    YEYE__PL_K_BLINK_ONSET = 8,   /* Core                                   */
    YEYE__PL_K_BLINK_OFFSET = 9,  /* Core                                   */
    YEYE__PL_K_ANNOTATION = 10,   /* Core annotation seen on the backbone   */
    YEYE__PL_K_FIX_UPDATE = 11,   /* Core raw fixation message (internal)   */
    YEYE__PL_K_KEEPALIVE = 12,    /* Neon eye-event keepalive (internal)    */
    YEYE__PL_K_NOTE = 13          /* Core notification: text the subject,
                                   * text2 a "reason" when there is one     */
};

/* Eye codes follow ysp/input.h (YIN_EYE_LEFT 0, _RIGHT 1, _BOTH 2). Core's
 * eye0 camera films the right eye and eye1 the left. */
#define YEYE__PL_EYE_LEFT  0u
#define YEYE__PL_EYE_RIGHT 1u
#define YEYE__PL_EYE_BOTH  2u

#define YEYE__PL_F_XY       0x0001u  /* x, y hold a gaze point           */
#define YEYE__PL_F_WORN     0x0002u  /* Neon: the glasses are worn        */
#define YEYE__PL_F_PUPIL_MM 0x0004u  /* pupil_mm[] holds diameters        */
#define YEYE__PL_F_MONO     0x0008u  /* Neon: mono[] per-eye gaze         */
#define YEYE__PL_F_EYESTATE 0x0010u  /* Neon: eyeball[], optical[]        */
#define YEYE__PL_F_EYELID   0x0020u  /* Neon: eyelid[]                    */
#define YEYE__PL_F_GAZE3D   0x0040u  /* Core: gaze3d[]                    */
#define YEYE__PL_F_PUPIL_PX 0x0080u  /* Core: pupil_px                    */
#define YEYE__PL_F_CONF     0x0100u  /* conf is the device's confidence   */
#define YEYE__PL_F_EV       0x0200u  /* ev[] holds Neon event values      */
#define YEYE__PL_F_NOBINO   0x0400u  /* Neon: per-eye points only; x, y is
                                      * their mean                        */

/* One sample or event. t_ns is on the DEVICE clock: Neon Unix-epoch ns of
 * the phone; Core "pupil time" in ns (seconds as sent in t_s). */
typedef struct yeye__pl_sample {
    int64_t     t_ns;
    int64_t     end_ns;       /* closed events: the end; else 0              */
    double      t_s;          /* Core: the float seconds as sent; Neon: 0    */
    double      dur_s;        /* Core annotation duration; fixation length   */
    uint8_t     kind;         /* YEYE__PL_K_*                                */
    uint8_t     eye;          /* YEYE__PL_EYE_*                              */
    uint16_t    flags;        /* YEYE__PL_F_*                                */
    uint32_t    seq;          /* Neon: extended RTP sequence; Core: fixation id */
    float       x, y;         /* Neon: scene-camera px, origin top left;
                               * Core gaze: normalized scene coordinates,
                               * origin bottom left; Core pupil: normalized
                               * eye-image coordinates                        */
    float       conf;         /* Core confidence 0..1                         */
    float       pupil_mm[2];  /* [left, right]; Core pupil.*.3d fills the one
                               * eye it measured, the other stays 0           */
    float       pupil_px;     /* Core: 2D ellipse major axis, eye-image px    */
    float       mono[4];      /* Neon: left x y, right x y (scene px)         */
    float       eyeball[6];   /* Neon: left xyz, right xyz (mm, scene camera) */
    float       optical[6];   /* Neon: left xyz, right xyz (unit vectors)     */
    float       eyelid[6];    /* Neon: top, bottom angle (rad), aperture (mm),
                               * left then right                              */
    float       gaze3d[3];    /* Core: gaze_point_3d (mm, scene camera)       */
    float       ev[10];       /* Neon fixation/saccade: start x y, end x y,
                               * mean x y, amplitude px, amplitude deg, mean
                               * and max velocity (px/s). Core fixation:
                               * ev[7] dispersion (deg)                       */
    const char* text;         /* Core annotation label, blink type: points
                               * into the receive buffer, valid until the
                               * next poll                                   */
    uint32_t    text_len;
    const char* text2;
    uint32_t    text2_len;
} yeye__pl_sample;

/* ======================================================================
 * Byte helpers
 * ====================================================================== */

static uint16_t yeye__pl_be16(const uint8_t* p) { return (uint16_t)(((unsigned)p[0] << 8) | p[1]); }
static uint32_t yeye__pl_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t yeye__pl_be64(const uint8_t* p) {
    return ((uint64_t)yeye__pl_be32(p) << 32) | (uint64_t)yeye__pl_be32(p + 4);
}
static float yeye__pl_bef32(const uint8_t* p) {
    uint32_t u = yeye__pl_be32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static double yeye__pl_bef64(const uint8_t* p) {
    uint64_t u = yeye__pl_be64(p);
    double d;
    memcpy(&d, &u, 8);
    return d;
}
static void yeye__pl_put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void yeye__pl_put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static void yeye__pl_put64(uint8_t* p, uint64_t v) {
    yeye__pl_put32(p, (uint32_t)(v >> 32));
    yeye__pl_put32(p + 4, (uint32_t)v);
}

static int yeye__pl_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* Case-insensitive compare of p[0..n) with the NUL-terminated s. */
static int yeye__pl_ieq(const char* p, size_t n, const char* s) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (!s[i] || yeye__pl_lower((unsigned char)p[i]) != yeye__pl_lower((unsigned char)s[i])) return 0;
    }
    return s[n] == 0;
}
static int yeye__pl_eq(const char* p, size_t n, const char* s) {
    size_t k = strlen(s);
    return k == n && memcmp(p, s, n) == 0;
}

/* Every device time and end a Pupil decoder passes on is inside
 * +-YEYE__PL_T_MAX (146 years), so the difference of any two, and a time
 * plus the core's 2^62 tick bias, fits an int64: hostile payloads cannot
 * make signed overflow downstream. */
#define YEYE__PL_T_MAX ((int64_t)1 << 62)
static int yeye__pl_t_ok(int64_t t) { return t > -YEYE__PL_T_MAX && t < YEYE__PL_T_MAX; }

/* Device seconds to ns, rounded. 0 and false for NaN, infinity and times
 * outside +-YEYE__PL_T_MAX. */
static int yeye__pl_s_to_ns(double s, int64_t* ns) {
    double x = s * 1e9;
    *ns = 0;
    if (!(x > -4.6e18 && x < 4.6e18)) return 0;  /* also refuses NaN; 4.6e18 < 2^62 */
    *ns = x >= 0 ? (int64_t)(x + 0.5) : -(int64_t)(-x + 0.5);
    return 1;
}

/* Copy p[0..n) into out as a C string, truncated to cap - 1. */
static void yeye__pl_copy(char* out, size_t cap, const char* p, size_t n) {
    if (!cap) return;
    if (n > cap - 1) n = cap - 1;
    if (n) memcpy(out, p, n);
    out[n] = 0;
}

/* ======================================================================
 * msgpack reader (what Pupil's payloads need)
 *
 * Non-recursive: skipping counts the items still owed, and each item costs
 * at least one byte, so a hostile count cannot loop past the input's end.
 * ====================================================================== */

enum {
    YEYE__PL_MP_NIL = 1, YEYE__PL_MP_BOOL, YEYE__PL_MP_INT, YEYE__PL_MP_FLOAT,
    YEYE__PL_MP_STR, YEYE__PL_MP_BIN, YEYE__PL_MP_ARRAY, YEYE__PL_MP_MAP, YEYE__PL_MP_EXT
};

typedef struct yeye__pl_mp {
    const uint8_t* p;
    size_t         n, i;
} yeye__pl_mp;

typedef struct yeye__pl_mpv {
    int            type;
    uint32_t       len;   /* STR, BIN, EXT bytes; ARRAY items; MAP pairs   */
    int64_t        i;     /* INT (uint64 above INT64_MAX: clamped; d exact)  */
    double         d;     /* FLOAT; INT as a double; BOOL 0 or 1             */
    const uint8_t* s;     /* STR, BIN, EXT bytes                             */
    int            ext;   /* EXT type                                        */
} yeye__pl_mpv;

YEYE__PL_FN void yeye__pl_mp_init(yeye__pl_mp* r, const uint8_t* p, size_t n) {
    r->p = p;
    r->n = n;
    r->i = 0;
}

static int yeye__pl_mp_need(const yeye__pl_mp* r, size_t k) { return r->n - r->i >= k; }

/* One item's header; strings, bins and exts are consumed whole. */
YEYE__PL_FN int yeye__pl_mp_read(yeye__pl_mp* r, yeye__pl_mpv* v) {
    const uint8_t* p;
    unsigned b;
    size_t lenb = 0, body = 0;
    memset(v, 0, sizeof *v);
    if (!yeye__pl_mp_need(r, 1)) return YEYE__PL_E_SHORT;
    p = r->p + r->i;
    b = p[0];
    r->i++;
    if (b <= 0x7f) { v->type = YEYE__PL_MP_INT; v->i = (int64_t)b; v->d = (double)b; return 0; }
    if (b >= 0xe0) { v->type = YEYE__PL_MP_INT; v->i = (int64_t)(int8_t)b; v->d = (double)v->i; return 0; }
    if ((b & 0xf0) == 0x80) { v->type = YEYE__PL_MP_MAP; v->len = b & 0x0f; return 0; }
    if ((b & 0xf0) == 0x90) { v->type = YEYE__PL_MP_ARRAY; v->len = b & 0x0f; return 0; }
    if ((b & 0xe0) == 0xa0) { v->type = YEYE__PL_MP_STR; body = b & 0x1f; goto bytes; }
    p++;
    switch (b) {
    case 0xc0: v->type = YEYE__PL_MP_NIL; return 0;
    case 0xc2: case 0xc3: v->type = YEYE__PL_MP_BOOL; v->i = b == 0xc3; v->d = (double)v->i; return 0;
    case 0xc4: v->type = YEYE__PL_MP_BIN; lenb = 1; break;
    case 0xc5: v->type = YEYE__PL_MP_BIN; lenb = 2; break;
    case 0xc6: v->type = YEYE__PL_MP_BIN; lenb = 4; break;
    case 0xd9: v->type = YEYE__PL_MP_STR; lenb = 1; break;
    case 0xda: v->type = YEYE__PL_MP_STR; lenb = 2; break;
    case 0xdb: v->type = YEYE__PL_MP_STR; lenb = 4; break;
    case 0xc7: case 0xc8: case 0xc9:
        v->type = YEYE__PL_MP_EXT;
        lenb = b == 0xc7 ? 1u : b == 0xc8 ? 2u : 4u;
        if (!yeye__pl_mp_need(r, lenb + 1)) return YEYE__PL_E_SHORT;
        body = lenb == 1 ? p[0] : lenb == 2 ? yeye__pl_be16(p) : yeye__pl_be32(p);
        v->ext = (int)(int8_t)p[lenb];
        r->i += lenb + 1;
        goto bytes_have_len;
    case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8:
        v->type = YEYE__PL_MP_EXT;
        if (!yeye__pl_mp_need(r, 1)) return YEYE__PL_E_SHORT;
        v->ext = (int)(int8_t)p[0];
        body = (size_t)1 << (b - 0xd4);
        r->i += 1;
        goto bytes_have_len;
    case 0xca:
        if (!yeye__pl_mp_need(r, 4)) return YEYE__PL_E_SHORT;
        v->type = YEYE__PL_MP_FLOAT; v->d = (double)yeye__pl_bef32(p); r->i += 4; return 0;
    case 0xcb:
        if (!yeye__pl_mp_need(r, 8)) return YEYE__PL_E_SHORT;
        v->type = YEYE__PL_MP_FLOAT; v->d = yeye__pl_bef64(p); r->i += 8; return 0;
    case 0xcc: case 0xcd: case 0xce: case 0xcf: {
        size_t k = (size_t)1 << (b - 0xcc);
        uint64_t u = 0;
        size_t j;
        if (!yeye__pl_mp_need(r, k)) return YEYE__PL_E_SHORT;
        for (j = 0; j < k; j++) u = (u << 8) | p[j];
        r->i += k;
        v->type = YEYE__PL_MP_INT;
        v->i = u > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)u;
        v->d = (double)u;
        return 0;
    }
    case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        size_t k = (size_t)1 << (b - 0xd0);
        uint64_t u = 0;
        size_t j;
        if (!yeye__pl_mp_need(r, k)) return YEYE__PL_E_SHORT;
        for (j = 0; j < k; j++) u = (u << 8) | p[j];
        r->i += k;
        if (k < 8 && (u >> (8 * k - 1)) & 1u) u |= ~(uint64_t)0 << (8 * k);  /* sign-extend */
        v->type = YEYE__PL_MP_INT;
        memcpy(&v->i, &u, 8);
        v->d = (double)v->i;
        return 0;
    }
    case 0xdc: case 0xdd: case 0xde: case 0xdf: {
        size_t k = (b == 0xdc || b == 0xde) ? 2u : 4u;
        if (!yeye__pl_mp_need(r, k)) return YEYE__PL_E_SHORT;
        v->type = (b <= 0xdd) ? YEYE__PL_MP_ARRAY : YEYE__PL_MP_MAP;
        v->len = k == 2 ? yeye__pl_be16(p) : yeye__pl_be32(p);
        r->i += k;
        return 0;
    }
    default:
        return YEYE__PL_E_BAD;  /* 0xc1 is never used */
    }
    if (!yeye__pl_mp_need(r, lenb)) return YEYE__PL_E_SHORT;
    body = lenb == 1 ? p[0] : lenb == 2 ? yeye__pl_be16(p) : yeye__pl_be32(p);
    r->i += lenb;
bytes:
bytes_have_len:
    if (!yeye__pl_mp_need(r, body)) return YEYE__PL_E_SHORT;
    v->s = r->p + r->i;
    v->len = (uint32_t)body;
    r->i += body;
    return 0;
}

/* Skip one complete value. */
YEYE__PL_FN int yeye__pl_mp_skip(yeye__pl_mp* r) {
    uint64_t owed = 1;
    yeye__pl_mpv v;
    while (owed) {
        int rc = yeye__pl_mp_read(r, &v);
        if (rc < 0) return rc;
        owed--;
        if (v.type == YEYE__PL_MP_ARRAY) owed += v.len;
        else if (v.type == YEYE__PL_MP_MAP) owed += 2u * (uint64_t)v.len;
        if (owed > r->n - r->i) return YEYE__PL_E_SHORT;
    }
    return 0;
}

/* Read a number (int or float). */
YEYE__PL_FN int yeye__pl_mp_num(yeye__pl_mp* r, double* d) {
    yeye__pl_mpv v;
    size_t at = r->i;
    int rc = yeye__pl_mp_read(r, &v);
    if (rc < 0) return rc;
    if (v.type == YEYE__PL_MP_INT || v.type == YEYE__PL_MP_FLOAT) { *d = v.d; return 0; }
    r->i = at;
    rc = yeye__pl_mp_skip(r);
    return rc < 0 ? rc : YEYE__PL_E_BAD;
}

/* Read an array of numbers into out[0..max); extra items are skipped.
 * Returns the count read (at most max). */
YEYE__PL_FN int yeye__pl_mp_vec(yeye__pl_mp* r, double* out, int max) {
    yeye__pl_mpv v;
    uint32_t k;
    int got = 0;
    size_t at = r->i;
    int rc = yeye__pl_mp_read(r, &v);
    if (rc < 0) return rc;
    if (v.type != YEYE__PL_MP_ARRAY) {
        r->i = at;
        rc = yeye__pl_mp_skip(r);
        return rc < 0 ? rc : YEYE__PL_E_BAD;
    }
    for (k = 0; k < v.len; k++) {
        double d = 0;
        if (got < max) {
            rc = yeye__pl_mp_num(r, &d);
            if (rc == YEYE__PL_E_BAD) continue;  /* a nil in a vector: keep going */
            if (rc < 0) return rc;
            out[got++] = d;
        } else {
            rc = yeye__pl_mp_skip(r);
            if (rc < 0) return rc;
        }
    }
    return got;
}

/* ----------------------------------------------------------------------
 * msgpack writer: the maps an annotation and a notification need
 * ---------------------------------------------------------------------- */

typedef struct yeye__pl_mpw {
    uint8_t* p;
    size_t   cap, n;
    int      err;
} yeye__pl_mpw;

static void yeye__pl_mpw_raw(yeye__pl_mpw* w, const void* s, size_t k) {
    if (w->err || w->cap - w->n < k) { w->err = 1; return; }
    if (k) memcpy(w->p + w->n, s, k);
    w->n += k;
}
static void yeye__pl_mpw_map(yeye__pl_mpw* w, unsigned pairs) {
    uint8_t h[3];
    if (pairs > 65535u) { w->err = 1; return; }
    if (pairs < 16u) { h[0] = (uint8_t)(0x80u | pairs); yeye__pl_mpw_raw(w, h, 1); return; }
    h[0] = 0xde;
    yeye__pl_put16(h + 1, (uint16_t)pairs);
    yeye__pl_mpw_raw(w, h, 3);
}
static void yeye__pl_mpw_str(yeye__pl_mpw* w, const char* s, size_t k) {
    uint8_t h[5];
    if (k < 32) { h[0] = (uint8_t)(0xa0u | k); yeye__pl_mpw_raw(w, h, 1); }
    else if (k < 256) { h[0] = 0xd9; h[1] = (uint8_t)k; yeye__pl_mpw_raw(w, h, 2); }
    else if (k < 65536) { h[0] = 0xda; yeye__pl_put16(h + 1, (uint16_t)k); yeye__pl_mpw_raw(w, h, 3); }
    else { h[0] = 0xdb; yeye__pl_put32(h + 1, (uint32_t)k); yeye__pl_mpw_raw(w, h, 5); }
    yeye__pl_mpw_raw(w, s, k);
}
static void yeye__pl_mpw_cstr(yeye__pl_mpw* w, const char* s) { yeye__pl_mpw_str(w, s, strlen(s)); }
static void yeye__pl_mpw_f64(yeye__pl_mpw* w, double d) {
    uint8_t h[9];
    uint64_t u;
    memcpy(&u, &d, 8);
    h[0] = 0xcb;
    yeye__pl_put64(h + 1, u);
    yeye__pl_mpw_raw(w, h, 9);
}
static void yeye__pl_mpw_i64(yeye__pl_mpw* w, int64_t i) {
    uint8_t h[9];
    if (i >= 0 && i < 128) { h[0] = (uint8_t)i; yeye__pl_mpw_raw(w, h, 1); return; }
    h[0] = 0xd3;
    yeye__pl_put64(h + 1, (uint64_t)i);
    yeye__pl_mpw_raw(w, h, 9);
}

/* An annotation as pupil-helpers' remote_annotations.py builds it: topic
 * "annotation", label, timestamp (pupil time, s), duration (s); code >= 0
 * adds an integer "ysp_code" key, which Capture records as a custom field.
 * Returns the payload length. */
YEYE__PL_FN int yeye__pl_core_annotation(uint8_t* out, size_t cap, const char* label, double t_s,
                                          double dur_s, int64_t code) {
    yeye__pl_mpw w;
    w.p = out; w.cap = cap; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, code >= 0 ? 5u : 4u);
    yeye__pl_mpw_cstr(&w, "topic");
    yeye__pl_mpw_cstr(&w, "annotation");
    yeye__pl_mpw_cstr(&w, "label");
    yeye__pl_mpw_cstr(&w, label ? label : "");
    yeye__pl_mpw_cstr(&w, "timestamp");
    yeye__pl_mpw_f64(&w, t_s);
    yeye__pl_mpw_cstr(&w, "duration");
    yeye__pl_mpw_f64(&w, dur_s);
    if (code >= 0) {
        yeye__pl_mpw_cstr(&w, "ysp_code");
        yeye__pl_mpw_i64(&w, code);
    }
    return w.err ? YEYE__PL_E_BIG : (int)w.n;
}

/* {"subject": "start_plugin", "name": <plugin>, "args": {}}: topic
 * "notify.start_plugin" through Pupil Remote. Annotation_Capture must run
 * for Capture to record annotations. */
YEYE__PL_FN int yeye__pl_core_start_plugin(uint8_t* out, size_t cap, const char* plugin) {
    yeye__pl_mpw w;
    w.p = out; w.cap = cap; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 3);
    yeye__pl_mpw_cstr(&w, "subject");
    yeye__pl_mpw_cstr(&w, "start_plugin");
    yeye__pl_mpw_cstr(&w, "name");
    yeye__pl_mpw_cstr(&w, plugin);
    yeye__pl_mpw_cstr(&w, "args");
    yeye__pl_mpw_map(&w, 0);
    return w.err ? YEYE__PL_E_BIG : (int)w.n;
}

/* A notification's payload, {"subject": subject}, as pupil_remote.py
 * forwards it with the topic "notify.<subject>". */
YEYE__PL_FN int yeye__pl_core_notify(uint8_t* out, size_t cap, const char* subject) {
    yeye__pl_mpw w;
    w.p = out; w.cap = cap; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, 1);
    yeye__pl_mpw_cstr(&w, "subject");
    yeye__pl_mpw_cstr(&w, subject);
    return w.err ? YEYE__PL_E_BIG : (int)w.n;
}

/* yeye_pupil_core_notify()'s payload: {"subject": subject} and the pairs of the
 * caller's map. Pupil Remote forwards the bytes as they come, and Capture's
 * plugins read notification["subject"], so eye.h writes it, from the same
 * text as the topic. The caller's payload is one complete msgpack map, with
 * string keys and no "subject" or "topic" (Msg_Dispatcher.notify sets
 * both: a second one would disagree with the topic), or NULL. Returns the
 * length, or < 0 with the reason in err. */
YEYE__PL_FN int yeye__pl_core_notify_merge(uint8_t* out, size_t cap, const char* subject, const uint8_t* payload,
                                            size_t n, char* err, size_t en) {
    yeye__pl_mp r;
    yeye__pl_mpv v;
    yeye__pl_mpw w;
    uint32_t pairs = 0, k;
    size_t body = 0;
    int rc;
    if (payload && n) {
        yeye__pl_mp_init(&r, payload, n);
        if (yeye__pl_mp_read(&r, &v) < 0 || v.type != YEYE__PL_MP_MAP) {
            snprintf(err, en, "the payload is not a msgpack map");
            return YEYE__PL_E_BAD;
        }
        pairs = v.len;
        body = r.i;
        for (k = 0; k < pairs; k++) {
            if (yeye__pl_mp_read(&r, &v) < 0) {
                snprintf(err, en, "the payload's map ends early");
                return YEYE__PL_E_BAD;
            }
            if (v.type != YEYE__PL_MP_STR) {
                snprintf(err, en, "the payload's key %u is not a string", (unsigned)k);
                return YEYE__PL_E_BAD;
            }
            if ((v.len == 7 && memcmp(v.s, "subject", 7) == 0) || (v.len == 5 && memcmp(v.s, "topic", 5) == 0)) {
                snprintf(err, en, "the payload has a \"%.*s\" key; eye.h writes it", (int)v.len, (const char*)v.s);
                return YEYE__PL_E_BAD;
            }
            rc = yeye__pl_mp_skip(&r);
            if (rc < 0) {
                snprintf(err, en, "the payload's map ends early");
                return YEYE__PL_E_BAD;
            }
        }
        if (r.i != n) {
            snprintf(err, en, "%u bytes after the payload's map", (unsigned)(n - r.i));
            return YEYE__PL_E_BAD;
        }
    }
    w.p = out; w.cap = cap; w.n = 0; w.err = 0;
    yeye__pl_mpw_map(&w, pairs + 1u);
    yeye__pl_mpw_cstr(&w, "subject");
    yeye__pl_mpw_cstr(&w, subject);
    if (pairs) yeye__pl_mpw_raw(&w, payload + body, n - body);
    if (w.err) {
        snprintf(err, en, "the payload is too large");
        return YEYE__PL_E_BIG;
    }
    return (int)w.n;
}

/* ======================================================================
 * Pupil Core payloads
 * ====================================================================== */

/* "gaze.3d.01." -> BOTH, "gaze.2d.0." -> RIGHT (eye0), "pupil.1.3d" ->
 * LEFT (eye1). */
static unsigned yeye__pl_core_eye_digits(const char* d, size_t n) {
    if (n >= 2 && d[0] == '0' && d[1] == '1') return YEYE__PL_EYE_BOTH;
    if (n >= 1 && d[0] == '0') return YEYE__PL_EYE_RIGHT;
    if (n >= 1 && d[0] == '1') return YEYE__PL_EYE_LEFT;
    return YEYE__PL_EYE_BOTH;
}

static int yeye__pl_prefix(const char* p, size_t n, const char* pre) {
    size_t k = strlen(pre);
    return n >= k && memcmp(p, pre, k) == 0;
}

/* Decode one Core message (topic frame, msgpack payload frame). Returns 1
 * and fills s for gaze.*, pupil.*, fixations, blinks and annotation; 0 for
 * a topic this layer does not use; < 0 for a malformed payload (also a
 * known topic without a "timestamp"). s->text points into p. */
YEYE__PL_FN int yeye__pl_core_decode(const char* topic, size_t tn, const uint8_t* p, size_t n,
                                      yeye__pl_sample* s) {
    yeye__pl_mp r;
    yeye__pl_mpv v;
    uint32_t k, pairs;
    int rc, have_t = 0, have_id = 0;
    double id = 0;
    memset(s, 0, sizeof *s);
    if (yeye__pl_prefix(topic, tn, "gaze")) {
        s->kind = YEYE__PL_K_GAZE;
        s->eye = YEYE__PL_EYE_BOTH;
        if (tn >= 8 && topic[4] == '.' && topic[7] == '.') s->eye = (uint8_t)yeye__pl_core_eye_digits(topic + 8, tn - 8);
    } else if (yeye__pl_prefix(topic, tn, "pupil.")) {
        s->kind = YEYE__PL_K_PUPIL;
        s->eye = (uint8_t)yeye__pl_core_eye_digits(topic + 6, tn - 6);
    } else if (yeye__pl_eq(topic, tn, "fixations")) {
        s->kind = YEYE__PL_K_FIX_UPDATE;
        s->eye = YEYE__PL_EYE_BOTH;
    } else if (yeye__pl_eq(topic, tn, "blinks")) {
        s->kind = YEYE__PL_K_BLINK_ONSET;
        s->eye = YEYE__PL_EYE_BOTH;
    } else if (yeye__pl_prefix(topic, tn, "annotation")) {
        s->kind = YEYE__PL_K_ANNOTATION;
        s->eye = YEYE__PL_EYE_BOTH;
    } else if (yeye__pl_prefix(topic, tn, "notify.")) {
        s->kind = YEYE__PL_K_NOTE;
        s->eye = YEYE__PL_EYE_BOTH;
        s->text = topic + 7;
        s->text_len = (uint32_t)(tn - 7);
    } else {
        return 0;
    }
    yeye__pl_mp_init(&r, p, n);
    rc = yeye__pl_mp_read(&r, &v);
    if (rc < 0) return rc;
    if (v.type != YEYE__PL_MP_MAP) return YEYE__PL_E_BAD;
    pairs = v.len;
    for (k = 0; k < pairs; k++) {
        const char* key;
        size_t kl;
        double d = 0, vec[3] = { 0, 0, 0 };
        rc = yeye__pl_mp_read(&r, &v);
        if (rc < 0) return rc;
        if (v.type != YEYE__PL_MP_STR) {
            /* a non-string key (msgpack allows it): skip its value */
            if (v.type == YEYE__PL_MP_ARRAY || v.type == YEYE__PL_MP_MAP) return YEYE__PL_E_BAD;
            rc = yeye__pl_mp_skip(&r);
            if (rc < 0) return rc;
            continue;
        }
        key = (const char*)v.s;
        kl = v.len;
        if (yeye__pl_eq(key, kl, "timestamp")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc < 0) return rc;
            s->t_s = d;
            if (!yeye__pl_s_to_ns(d, &s->t_ns)) return YEYE__PL_E_BAD;
            have_t = 1;
        } else if (yeye__pl_eq(key, kl, "confidence")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            s->conf = (float)d;
            s->flags |= YEYE__PL_F_CONF;
        } else if (yeye__pl_eq(key, kl, "norm_pos") && s->kind != YEYE__PL_K_ANNOTATION) {
            rc = yeye__pl_mp_vec(&r, vec, 2);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            if (rc == 2) { s->x = (float)vec[0]; s->y = (float)vec[1]; s->flags |= YEYE__PL_F_XY; }
        } else if (yeye__pl_eq(key, kl, "gaze_point_3d")) {
            rc = yeye__pl_mp_vec(&r, vec, 3);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            if (rc == 3) {
                s->gaze3d[0] = (float)vec[0]; s->gaze3d[1] = (float)vec[1]; s->gaze3d[2] = (float)vec[2];
                s->flags |= YEYE__PL_F_GAZE3D;
            }
        } else if (s->kind == YEYE__PL_K_PUPIL && yeye__pl_eq(key, kl, "diameter")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            s->pupil_px = (float)d;
            s->flags |= YEYE__PL_F_PUPIL_PX;
        } else if (s->kind == YEYE__PL_K_PUPIL && yeye__pl_eq(key, kl, "diameter_3d")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            s->pupil_mm[0] = s->pupil_mm[1] = (float)d;  /* one eye; fixed below */
            s->flags |= YEYE__PL_F_PUPIL_MM;
        } else if (yeye__pl_eq(key, kl, "id") && s->kind != YEYE__PL_K_ANNOTATION) {
            rc = yeye__pl_mp_num(&r, &id);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            have_id = 1;
        } else if (yeye__pl_eq(key, kl, "duration")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            /* fixations: ms (fixation_detector.py); annotations: s */
            s->dur_s = s->kind == YEYE__PL_K_FIX_UPDATE ? d / 1000.0 : d;
        } else if (yeye__pl_eq(key, kl, "dispersion")) {
            rc = yeye__pl_mp_num(&r, &d);
            if (rc == YEYE__PL_E_BAD) continue;
            if (rc < 0) return rc;
            s->ev[7] = (float)d;
        } else if ((s->kind == YEYE__PL_K_BLINK_ONSET && yeye__pl_eq(key, kl, "type")) ||
                   (s->kind == YEYE__PL_K_ANNOTATION && yeye__pl_eq(key, kl, "label"))) {
            rc = yeye__pl_mp_read(&r, &v);
            if (rc < 0) return rc;
            if (v.type == YEYE__PL_MP_ARRAY || v.type == YEYE__PL_MP_MAP) return YEYE__PL_E_BAD;
            if (v.type == YEYE__PL_MP_STR) { s->text = (const char*)v.s; s->text_len = v.len; }
        } else if (s->kind == YEYE__PL_K_NOTE && yeye__pl_eq(key, kl, "reason")) {
            rc = yeye__pl_mp_read(&r, &v);
            if (rc < 0) return rc;
            if (v.type == YEYE__PL_MP_ARRAY || v.type == YEYE__PL_MP_MAP) return YEYE__PL_E_BAD;
            if (v.type == YEYE__PL_MP_STR) { s->text2 = (const char*)v.s; s->text2_len = v.len; }
        } else {
            rc = yeye__pl_mp_skip(&r);
            if (rc < 0) return rc;
        }
    }
    if (!have_t && s->kind != YEYE__PL_K_NOTE) return YEYE__PL_E_BAD;
    if (s->kind == YEYE__PL_K_PUPIL) {
        unsigned e = s->eye;
        if (have_id) e = id == 0.0 ? YEYE__PL_EYE_RIGHT : id == 1.0 ? YEYE__PL_EYE_LEFT : e;
        s->eye = (uint8_t)e;
        if (s->flags & YEYE__PL_F_PUPIL_MM) {
            float mm = s->pupil_mm[0];
            s->pupil_mm[0] = e == YEYE__PL_EYE_LEFT ? mm : 0.0f;
            s->pupil_mm[1] = e == YEYE__PL_EYE_RIGHT ? mm : 0.0f;
        }
    }
    if (s->kind == YEYE__PL_K_FIX_UPDATE) {
        if (!have_id || !(id >= 0 && id < 4294967296.0)) return YEYE__PL_E_BAD;
        s->seq = (uint32_t)id;
        {
            int64_t dn = 0;
            if (!yeye__pl_s_to_ns(s->dur_s, &dn) || dn < 0) return YEYE__PL_E_BAD;
            s->end_ns = s->t_ns + dn;  /* both inside +-2^62: no overflow */
            if (!yeye__pl_t_ok(s->end_ns)) return YEYE__PL_E_BAD;
        }
    }
    if (s->kind == YEYE__PL_K_BLINK_ONSET && s->text && yeye__pl_eq(s->text, s->text_len, "offset"))
        s->kind = YEYE__PL_K_BLINK_OFFSET;
    return 1;
}

/* Core's online fixation detector publishes one fixation many times: every
 * world frame while the gaze stays inside the dispersion, with the same id,
 * a start that slides with its window (base_data[0]) and a duration near
 * min_duration (fixation_detector.py). The fixation's extent is the first
 * message's start to the latest start plus duration. The tracker turns the
 * stream into an onset (first message of an id) and a closed fixation (when
 * another id arrives, or when yeye__pl_fixtrack_tick sees time pass). */
typedef struct yeye__pl_fixtrack {
    int     open;
    uint32_t id;
    int64_t start_ns, end_ns;
    double  start_s;
    float   x, y, conf, disp;
} yeye__pl_fixtrack;

static void yeye__pl_fixtrack_close(yeye__pl_fixtrack* f, yeye__pl_sample* o) {
    memset(o, 0, sizeof *o);
    o->kind = YEYE__PL_K_FIXATION;
    o->eye = YEYE__PL_EYE_BOTH;
    o->t_ns = f->start_ns;
    o->t_s = f->start_s;
    o->end_ns = f->end_ns;
    o->dur_s = (double)(f->end_ns - f->start_ns) / 1e9;
    o->seq = f->id;
    o->x = f->x; o->y = f->y; o->conf = f->conf; o->ev[7] = f->disp;
    o->flags = YEYE__PL_F_XY | YEYE__PL_F_CONF;
    f->open = 0;
}

/* Feed a FIX_UPDATE; writes 0, 1 or 2 samples to out[] (a closed fixation
 * first, then an onset) and returns the count. */
YEYE__PL_FN int yeye__pl_fixtrack_feed(yeye__pl_fixtrack* f, const yeye__pl_sample* in, yeye__pl_sample out[2]) {
    int n = 0;
    if (in->kind != YEYE__PL_K_FIX_UPDATE) return 0;
    if (f->open && in->seq == f->id) {
        if (in->end_ns > f->end_ns) f->end_ns = in->end_ns;
        f->x = in->x; f->y = in->y; f->conf = in->conf; f->disp = in->ev[7];
        return 0;
    }
    if (f->open) yeye__pl_fixtrack_close(f, &out[n++]);
    f->open = 1;
    f->id = in->seq;
    f->start_ns = in->t_ns;
    f->start_s = in->t_s;
    f->end_ns = in->end_ns;
    f->x = in->x; f->y = in->y; f->conf = in->conf; f->disp = in->ev[7];
    out[n] = *in;
    out[n].kind = YEYE__PL_K_FIX_ONSET;
    out[n].end_ns = 0;
    out[n].text = NULL;
    out[n].text_len = 0;
    return n + 1;
}

/* Gaze at device time dev_ns arrived: if the open fixation's end is more
 * than margin_ns behind, the detector stopped updating it, so it ended. */
YEYE__PL_FN int yeye__pl_fixtrack_tick(yeye__pl_fixtrack* f, int64_t dev_ns, int64_t margin_ns, yeye__pl_sample* out) {
    if (!f->open || dev_ns - f->end_ns <= margin_ns) return 0;
    yeye__pl_fixtrack_close(f, out);
    return 1;
}

/* Pupil Remote's 't' reply is Python's repr() of a float: "1234.5678",
 * "-0.25", "1e-05", "1.5e+20", "inf", "nan". Parsed without strtod, whose
 * decimal point follows the C locale. ns is exact from the decimal digits
 * (rounded half away from zero); d is correctly rounded for up to 15
 * significant digits and |exponent| <= 22 (Python's repr of pupil time),
 * else within an ulp or two. Returns 0, or E_BAD (also for |ns| >= 2^62). */
YEYE__PL_FN int yeye__pl_parse_seconds(const char* p, size_t n, double* d, int64_t* ns) {
    static const double p10[23] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                                    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    size_t i = 0;
    int neg = 0, sig = 0, e10 = 0, esign = 1, eval = 0, any = 0;
    uint64_t mant = 0;
    double x;
    int64_t q;
    int k;
    *d = 0;
    *ns = 0;
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == 0)) n--;
    while (i < n && p[i] == ' ') i++;
    if (i < n && (p[i] == '-' || p[i] == '+')) { neg = p[i] == '-'; i++; }
    /* up to 19 significant digits (they fit a uint64); leading zeros of the
     * integer part are not significant, those of the fraction shift e10 */
    for (; i < n && p[i] >= '0' && p[i] <= '9'; i++) {
        any = 1;
        if (mant == 0 && p[i] == '0') continue;
        if (sig < 19) { mant = mant * 10u + (uint64_t)(p[i] - '0'); sig++; }
        else e10++;
    }
    if (i < n && p[i] == '.') {
        i++;
        for (; i < n && p[i] >= '0' && p[i] <= '9'; i++) {
            any = 1;
            if (mant == 0 && p[i] == '0') { e10--; continue; }
            if (sig < 19) { mant = mant * 10u + (uint64_t)(p[i] - '0'); sig++; e10--; }
        }
    }
    if (!any) return YEYE__PL_E_BAD;
    if (i < n && (p[i] == 'e' || p[i] == 'E')) {
        int ed = 0;
        i++;
        if (i < n && (p[i] == '-' || p[i] == '+')) { esign = p[i] == '-' ? -1 : 1; i++; }
        for (; i < n && p[i] >= '0' && p[i] <= '9'; i++) {
            if (eval < 10000) eval = eval * 10 + (p[i] - '0');
            ed++;
        }
        if (!ed) return YEYE__PL_E_BAD;
        e10 += esign * eval;
    }
    if (i != n) return YEYE__PL_E_BAD;
    /* the double */
    x = (double)mant;
    if (mant == 0) x = 0;
    else if (e10 >= 0) {
        for (k = e10; k > 22; k -= 22) x *= 1e22;
        x *= p10[k];
    } else {
        for (k = -e10; k > 22; k -= 22) x /= 1e22;
        x /= p10[k];
    }
    *d = neg ? -x : x;
    /* exact ns: mant * 10^(e10 + 9) */
    k = e10 + 9;
    if (mant == 0) q = 0;
    else if (k >= 0) {
        uint64_t m = mant;
        for (; k > 0; k--) {
            if (m > (uint64_t)INT64_MAX / 10u) return YEYE__PL_E_BAD;
            m *= 10u;
        }
        if (m > (uint64_t)INT64_MAX) return YEYE__PL_E_BAD;
        q = (int64_t)m;
    } else if (k < -19) {
        q = 0;  /* below 1e-10 ns of anything a uint64 mantissa can hold */
    } else {
        uint64_t div = 1, m, rem;
        for (; k < 0; k++) div *= 10u;
        m = mant / div;
        rem = mant % div;
        if (rem >= div - rem) m++;  /* half away from zero */
        q = (int64_t)m;
    }
    if (q >= YEYE__PL_T_MAX) return YEYE__PL_E_BAD;
    *ns = neg ? -q : q;
    return 0;
}

/* ======================================================================
 * ZMTP 3.x framing (RFC 23 and 37), NULL mechanism
 *
 * The client says version 3.0, so a libzmq 4.x peer (ZMTP 3.1) talks 3.0
 * back: subscriptions travel as messages that start with 0x01, not as 3.1's
 * SUBSCRIBE command, and libzmq sends no heartbeat unless asked.
 * ====================================================================== */

#define YEYE__PL_ZMTP_PARTS 8
#define YEYE__PL_ZMTP_CMD   512

#define YEYE__PL_Z_NEED     0   /* every byte consumed; feed more           */
#define YEYE__PL_Z_GREETING 1   /* the peer's greeting arrived and is valid  */
#define YEYE__PL_Z_COMMAND  2   /* z->cmd holds a command                    */
#define YEYE__PL_Z_MESSAGE  3   /* z->buf holds a message (or z->dropped)    */

typedef struct yeye__pl_zmtp_rx {
    uint8_t* buf;                          /* caller's message buffer        */
    size_t   cap;
    size_t   used;
    uint32_t off[YEYE__PL_ZMTP_PARTS];
    uint32_t len[YEYE__PL_ZMTP_PARTS];
    uint32_t nparts;
    uint32_t dropped;                      /* messages too big for buf, or
                                            * with too many parts            */
    int      drop;                         /* the current message overflowed */
    int      truncated;                    /* MESSAGE: this one was dropped  */
    uint64_t left;                         /* body bytes of this frame owed  */
    uint8_t  stage;                        /* 0 greeting, 1 head, 2 body     */
    uint8_t  flags;                        /* the current frame's flags      */
    uint8_t  hn, gn, done;
    uint8_t  peer_major, peer_minor;
    uint8_t  hdr[9];
    uint8_t  greet[64];
    uint8_t  cmd[YEYE__PL_ZMTP_CMD];
    size_t   cmd_n;
} yeye__pl_zmtp_rx;

YEYE__PL_FN void yeye__pl_zmtp_rx_init(yeye__pl_zmtp_rx* z, uint8_t* buf, size_t cap) {
    memset(z, 0, sizeof *z);
    z->buf = buf;
    z->cap = cap;
}

/* Our greeting: signature, version 3.0, "NULL", as-server 0. */
YEYE__PL_FN void yeye__pl_zmtp_greeting(uint8_t out[64]) {
    memset(out, 0, 64);
    out[0] = 0xff;
    out[9] = 0x7f;
    out[10] = 3;
    out[11] = 0;
    memcpy(out + 12, "NULL", 4);
}

/* A frame head for a body of n bytes. Returns its length (2 or 9). */
YEYE__PL_FN int yeye__pl_zmtp_head(uint8_t out[9], int flags, uint64_t n) {
    if (n > 255) {
        out[0] = (uint8_t)(flags | 0x02);
        yeye__pl_put64(out + 1, n);
        return 9;
    }
    out[0] = (uint8_t)flags;
    out[1] = (uint8_t)n;
    return 2;
}

/* A whole frame into out. Returns its length or E_BIG. */
YEYE__PL_FN int yeye__pl_zmtp_frame(uint8_t* out, size_t cap, int flags, const void* body, size_t n) {
    uint8_t h[9];
    int hl = yeye__pl_zmtp_head(h, flags, n);
    if (cap < (size_t)hl + n || n > 0x7fffffffu) return YEYE__PL_E_BIG;
    memcpy(out, h, (size_t)hl);
    if (n) memcpy(out + hl, body, n);
    return hl + (int)n;
}

/* READY with Socket-Type: a command frame. Returns its length or E_BIG. */
YEYE__PL_FN int yeye__pl_zmtp_ready(uint8_t* out, size_t cap, const char* socket_type) {
    uint8_t b[64];
    size_t n = 0, tl = strlen(socket_type);
    if (tl > 16) return YEYE__PL_E_ARG;
    b[n++] = 5; memcpy(b + n, "READY", 5); n += 5;
    b[n++] = 11; memcpy(b + n, "Socket-Type", 11); n += 11;
    yeye__pl_put32(b + n, (uint32_t)tl); n += 4;
    memcpy(b + n, socket_type, tl); n += tl;
    return yeye__pl_zmtp_frame(out, cap, 0x04, b, n);
}

/* The name of a command in cmd[0..n): returns its length and sets *body to
 * the bytes after it, or E_BAD. */
YEYE__PL_FN int yeye__pl_zmtp_cmd_name(const uint8_t* cmd, size_t n, const char** name, const uint8_t** body,
                                        size_t* body_n) {
    if (n < 1 || (size_t)cmd[0] + 1 > n || cmd[0] == 0) return YEYE__PL_E_BAD;
    *name = (const char*)cmd + 1;
    *body = cmd + 1 + cmd[0];
    *body_n = n - 1 - cmd[0];
    return cmd[0];
}

/* A metadata property of a READY body (name-len, name, value-len32,
 * value)*. Returns the value's length and sets *val, or E_BAD when absent
 * or malformed. Property names compare case-insensitively (RFC 37). */
YEYE__PL_FN int yeye__pl_zmtp_prop(const uint8_t* b, size_t n, const char* prop, const uint8_t** val) {
    size_t i = 0;
    while (i < n) {
        size_t nl = b[i], vl;
        if (nl == 0 || n - i - 1 < nl + 4) return YEYE__PL_E_BAD;
        vl = yeye__pl_be32(b + i + 1 + nl);
        if (vl > n - i - 1 - nl - 4) return YEYE__PL_E_BAD;
        if (yeye__pl_ieq((const char*)b + i + 1, nl, prop)) {
            *val = b + i + 1 + nl + 4;
            return (int)vl;
        }
        i += 1 + nl + 4 + vl;
    }
    return YEYE__PL_E_BAD;
}

/* Feed bytes. Returns a YEYE__PL_Z_* event with *used set to the bytes
 * consumed (feed the rest again), or E_BAD / E_BIG (the connection must
 * close). After a MESSAGE, buf, off[], len[] and nparts describe it until
 * the next feed starts another. */
YEYE__PL_FN int yeye__pl_zmtp_rx_feed(yeye__pl_zmtp_rx* z, const uint8_t* p, size_t n, size_t* used) {
    size_t i = 0;
    *used = 0;
    if (z->done) {  /* the last call handed out a message: start a new one */
        z->done = 0;
        z->used = 0;
        z->nparts = 0;
        z->drop = 0;
        z->truncated = 0;
    }
    while (i < n) {
        if (z->stage == 0) {
            size_t k = 64u - z->gn;
            if (k > n - i) k = n - i;
            memcpy(z->greet + z->gn, p + i, k);
            z->gn = (uint8_t)(z->gn + k);
            i += k;
            /* refuse early: a peer that is not ZMTP shows it in byte 0 */
            if (z->greet[0] != 0xff) return YEYE__PL_E_BAD;
            if (z->gn < 64) continue;
            if (!(z->greet[9] & 1) || z->greet[10] < 3) return YEYE__PL_E_BAD;
            if (memcmp(z->greet + 12, "NULL\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 20) != 0) return YEYE__PL_E_BAD;
            z->peer_major = z->greet[10];
            z->peer_minor = z->greet[11];
            z->stage = 1;
            *used = i;
            return YEYE__PL_Z_GREETING;
        }
        if (z->stage == 1) {
            size_t need;
            z->hdr[z->hn++] = p[i++];
            if (z->hn == 1) {
                if (z->hdr[0] & 0xf8) return YEYE__PL_E_BAD;  /* reserved bits */
                if ((z->hdr[0] & 0x04) && (z->hdr[0] & 0x01)) return YEYE__PL_E_BAD;  /* command with MORE */
            }
            need = (z->hdr[0] & 0x02) ? 9u : 2u;
            if (z->hn < need) continue;
            z->flags = z->hdr[0];
            z->left = need == 9 ? yeye__pl_be64(z->hdr + 1) : z->hdr[1];
            z->hn = 0;
            if (z->left > ((uint64_t)1 << 62)) return YEYE__PL_E_BAD;
            if (z->flags & 0x04) {
                if (z->left > YEYE__PL_ZMTP_CMD) return YEYE__PL_E_BIG;
                z->cmd_n = 0;
            } else if (!z->drop) {
                if (z->nparts >= YEYE__PL_ZMTP_PARTS || z->left > (uint64_t)(z->cap - z->used)) {
                    z->drop = 1;
                } else {
                    z->off[z->nparts] = (uint32_t)z->used;
                    z->len[z->nparts] = (uint32_t)z->left;
                    z->nparts++;
                }
            }
            z->stage = 2;
            if (z->left) continue;
        }
        if (z->stage == 2) {
            size_t k = (size_t)((uint64_t)(n - i) < z->left ? (uint64_t)(n - i) : z->left);
            if (k) {
                if (z->flags & 0x04) memcpy(z->cmd + z->cmd_n, p + i, k), z->cmd_n += k;
                else if (!z->drop) memcpy(z->buf + z->used, p + i, k), z->used += k;
                i += k;
                z->left -= k;
            }
            if (z->left) continue;
            z->stage = 1;
            if (z->flags & 0x04) { *used = i; return YEYE__PL_Z_COMMAND; }
            if (!(z->flags & 0x01)) {
                z->done = 1;
                if (z->drop) { z->dropped++; z->truncated = 1; z->nparts = 0; }
                *used = i;
                return YEYE__PL_Z_MESSAGE;
            }
        }
    }
    *used = i;
    return YEYE__PL_Z_NEED;
}

/* ======================================================================
 * HTTP/1.1 and RTSP/1.0 heads, chunked bodies
 * ====================================================================== */

#define YEYE__PL_HEAD_MAX 16384  /* a longer head is refused */

typedef struct yeye__pl_span { const char* p; size_t n; } yeye__pl_span;

typedef struct yeye__pl_http {
    int           status;
    int           rtsp;            /* "RTSP/1.0" status line, else HTTP     */
    int           request;         /* the server sent a request (RTSP)      */
    int64_t       content_length;  /* -1 when absent                        */
    int           chunked, close;
    int           cseq;            /* -1 when absent                        */
    yeye__pl_span session, transport, public_, content_base, content_type;
} yeye__pl_http;

static int yeye__pl_sp(char c) { return c == ' ' || c == '\t'; }

/* Parse a head in p[0..n). Returns its length through the blank line, or
 * E_SHORT (no blank line yet), E_BIG, E_BAD. Spans point into p. */
YEYE__PL_FN int yeye__pl_http_head(const char* p, size_t n, yeye__pl_http* h) {
    size_t end = 0, i, line;
    int first = 1;
    memset(h, 0, sizeof *h);
    h->content_length = -1;
    h->cseq = -1;
    for (i = 0; i < n && i < YEYE__PL_HEAD_MAX; i++) {
        if (p[i] != '\n') continue;
        if (i + 1 < n && p[i + 1] == '\n') { end = i + 2; break; }  /* an LF-only peer */
        if (i + 2 < n && p[i + 1] == '\r' && p[i + 2] == '\n') { end = i + 3; break; }
    }
    if (!end) return n >= YEYE__PL_HEAD_MAX ? YEYE__PL_E_BIG : YEYE__PL_E_SHORT;
    if (end > YEYE__PL_HEAD_MAX) return YEYE__PL_E_BIG;
    for (line = 0; line < end;) {
        size_t e = line, ln, c;
        while (e < end && p[e] != '\n') e++;
        ln = e;
        if (ln > line && p[ln - 1] == '\r') ln--;
        if (first) {
            const char* s = p + line;
            size_t k = ln - line, j;
            first = 0;
            if (k >= 9 && (memcmp(s, "HTTP/1.", 7) == 0 || memcmp(s, "RTSP/1.0", 8) == 0)) {
                h->rtsp = s[0] == 'R';
                j = 8;  /* both "HTTP/1.x" and "RTSP/1.0" */
                if (s[j] != ' ') return YEYE__PL_E_BAD;
                j++;
                if (j + 3 > k) return YEYE__PL_E_BAD;
                if (s[j] < '1' || s[j] > '9' || s[j + 1] < '0' || s[j + 1] > '9' || s[j + 2] < '0' || s[j + 2] > '9')
                    return YEYE__PL_E_BAD;
                h->status = (s[j] - '0') * 100 + (s[j + 1] - '0') * 10 + (s[j + 2] - '0');
                if (j + 3 < k && s[j + 3] != ' ') return YEYE__PL_E_BAD;
            } else if (k >= 8 && memcmp(s + k - 8, "RTSP/1.0", 8) == 0) {
                h->rtsp = 1;
                h->request = 1;  /* a request from the server: skipped */
            } else {
                return YEYE__PL_E_BAD;
            }
        } else if (ln > line && !yeye__pl_sp(p[line])) {
            const char* name = p + line;
            size_t nl, vs, ve;
            for (c = line; c < ln && p[c] != ':'; c++) {}
            if (c == ln) { line = e + 1; continue; }  /* no colon: lenient */
            nl = c - line;
            while (nl && yeye__pl_sp(name[nl - 1])) nl--;
            vs = c + 1;
            while (vs < ln && yeye__pl_sp(p[vs])) vs++;
            ve = ln;
            while (ve > vs && yeye__pl_sp(p[ve - 1])) ve--;
            if (yeye__pl_ieq(name, nl, "content-length")) {
                int64_t v = 0;
                size_t j;
                if (vs == ve) return YEYE__PL_E_BAD;
                for (j = vs; j < ve; j++) {
                    if (p[j] < '0' || p[j] > '9' || v > 100000000000LL) return YEYE__PL_E_BAD;
                    v = v * 10 + (p[j] - '0');
                }
                if (h->content_length >= 0 && h->content_length != v) return YEYE__PL_E_BAD;
                h->content_length = v;
            } else if (yeye__pl_ieq(name, nl, "transfer-encoding")) {
                size_t j;
                for (j = vs; j + 7 <= ve; j++)
                    if (yeye__pl_ieq(p + j, 7, "chunked")) h->chunked = 1;
            } else if (yeye__pl_ieq(name, nl, "connection")) {
                if (yeye__pl_ieq(p + vs, ve - vs, "close")) h->close = 1;
            } else if (yeye__pl_ieq(name, nl, "cseq")) {
                int v = 0;
                size_t j;
                for (j = vs; j < ve && p[j] >= '0' && p[j] <= '9' && v < 100000000; j++) v = v * 10 + (p[j] - '0');
                if (j > vs) h->cseq = v;
            } else if (yeye__pl_ieq(name, nl, "session")) {
                h->session.p = p + vs; h->session.n = ve - vs;
            } else if (yeye__pl_ieq(name, nl, "transport")) {
                h->transport.p = p + vs; h->transport.n = ve - vs;
            } else if (yeye__pl_ieq(name, nl, "public")) {
                h->public_.p = p + vs; h->public_.n = ve - vs;
            } else if (yeye__pl_ieq(name, nl, "content-base")) {
                h->content_base.p = p + vs; h->content_base.n = ve - vs;
            } else if (yeye__pl_ieq(name, nl, "content-type")) {
                h->content_type.p = p + vs; h->content_type.n = ve - vs;
            }
        }
        line = e + 1;
    }
    return (int)end;
}

/* Walk a chunked body in buf[0..n). copy 0: only check that it is complete;
 * copy 1: also move the data to the front of buf. Returns the input bytes
 * the body took (through the last chunk and its trailers), or E_SHORT,
 * E_BAD. */
static int yeye__pl_chunks(char* buf, size_t n, size_t* out_n, int copy) {
    size_t i = 0, o = 0;
    *out_n = 0;
    for (;;) {
        uint64_t sz = 0;
        size_t digits = 0;
        while (i < n) {
            char c = buf[i];
            int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (v < 0) break;
            if (sz > 0x0fffffffu) return YEYE__PL_E_BAD;
            sz = sz * 16u + (uint64_t)v;
            digits++;
            i++;
        }
        if (i >= n) return YEYE__PL_E_SHORT;
        if (!digits) return YEYE__PL_E_BAD;
        while (i < n && buf[i] != '\n') i++;  /* chunk extensions */
        if (i >= n) return YEYE__PL_E_SHORT;
        i++;
        if (sz == 0) {
            /* trailers up to a blank line */
            for (;;) {
                size_t s = i;
                while (i < n && buf[i] != '\n') i++;
                if (i >= n) return YEYE__PL_E_SHORT;
                i++;
                if (i - s <= 2) break;
            }
            *out_n = o;
            return (int)i;
        }
        if ((uint64_t)(n - i) < sz + 1) return YEYE__PL_E_SHORT;
        if (copy) memmove(buf + o, buf + i, (size_t)sz);
        o += (size_t)sz;
        i += (size_t)sz;
        if (buf[i] == '\r') i++;
        if (i >= n) return YEYE__PL_E_SHORT;
        if (buf[i] != '\n') return YEYE__PL_E_BAD;
        i++;
    }
}

/* Decode a chunked body in place, once it is complete; an incomplete body
 * (E_SHORT) is left as it was, so more bytes can be appended. */
YEYE__PL_FN int yeye__pl_http_dechunk(char* buf, size_t n, size_t* out_n) {
    int rc = yeye__pl_chunks(buf, n, out_n, 0);
    if (rc < 0) return rc;
    return yeye__pl_chunks(buf, n, out_n, 1);
}

/* One unit of an RTSP connection's byte stream: an interleaved packet
 * ('$', channel, 16-bit length) or a message (head and Content-Length body).
 * Returns the unit's total length and sets *kind (1 interleaved, 2 message)
 * and, for interleaved, *chan; or E_SHORT, E_BAD, E_BIG. */
YEYE__PL_FN int yeye__pl_rtsp_unit(const char* p, size_t n, int* kind, int* chan, yeye__pl_http* h) {
    int hl;
    *kind = 0;
    *chan = -1;
    if (n < 1) return YEYE__PL_E_SHORT;
    if (p[0] == '$') {
        size_t len;
        if (n < 4) return YEYE__PL_E_SHORT;
        len = yeye__pl_be16((const uint8_t*)p + 2);
        if (n < 4 + len) return YEYE__PL_E_SHORT;
        *kind = 1;
        *chan = (unsigned char)p[1];
        return (int)(4 + len);
    }
    hl = yeye__pl_http_head(p, n, h);
    if (hl < 0) return hl;
    if (h->content_length > (int64_t)(YEYE__PL_HEAD_MAX * 4)) return YEYE__PL_E_BIG;
    if (h->content_length > 0 && (int64_t)(n - (size_t)hl) < h->content_length) return YEYE__PL_E_SHORT;
    *kind = 2;
    return hl + (int)(h->content_length > 0 ? h->content_length : 0);
}

/* The Session header's id ("12345678;timeout=60") and its timeout in s
 * (60 when absent, as aiortsp). Returns the id length or E_BAD. */
YEYE__PL_FN int yeye__pl_rtsp_session(yeye__pl_span s, char* id, size_t cap, int* timeout_s) {
    size_t i = 0, k;
    *timeout_s = 60;
    while (i < s.n && s.p[i] != ';') i++;
    k = i;
    while (k && yeye__pl_sp(s.p[k - 1])) k--;
    if (!k || k >= cap) return YEYE__PL_E_BAD;
    yeye__pl_copy(id, cap, s.p, k);
    while (i < s.n) {
        size_t j;
        i++;
        while (i < s.n && yeye__pl_sp(s.p[i])) i++;
        if (s.n - i >= 8 && memcmp(s.p + i, "timeout=", 8) == 0) {
            int v = 0;
            for (j = i + 8; j < s.n && s.p[j] >= '0' && s.p[j] <= '9' && v < 100000; j++) v = v * 10 + (s.p[j] - '0');
            if (j > i + 8 && v > 0) *timeout_s = v;
        }
        while (i < s.n && s.p[i] != ';') i++;
    }
    return (int)k;
}

/* "a-b" after key= in a Transport header ("interleaved=0-1",
 * "server_port=5000-5001"). Returns 1 with *a, *b, else 0. */
YEYE__PL_FN int yeye__pl_rtsp_pair(yeye__pl_span t, const char* key, int* a, int* b) {
    size_t kl = strlen(key), i;
    for (i = 0; i + kl < t.n; i++) {
        if ((i == 0 || t.p[i - 1] == ';') && memcmp(t.p + i, key, kl) == 0 && t.p[i + kl] == '=') {
            size_t j = i + kl + 1;
            int x = 0, y = 0, dx = 0, dy = 0;
            for (; j < t.n && t.p[j] >= '0' && t.p[j] <= '9' && x < 1000000; j++, dx++) x = x * 10 + (t.p[j] - '0');
            if (!dx) return 0;
            if (j < t.n && t.p[j] == '-') {
                for (j++; j < t.n && t.p[j] >= '0' && t.p[j] <= '9' && y < 1000000; j++, dy++) y = y * 10 + (t.p[j] - '0');
            }
            *a = x;
            *b = dy ? y : x + 1;
            return 1;
        }
    }
    return 0;
}

/* ======================================================================
 * SDP: the first video, audio or application media, as the official
 * client's get_primary_media() with no media type picks it
 * ====================================================================== */

typedef struct yeye__pl_sdp {
    uint32_t clock_rate;   /* the primary media's rtpmap clock */
    int      pt;           /* its payload type                 */
    char     control[256]; /* session-level a=control          */
    char     encoding[64];
} yeye__pl_sdp;

/* Returns 0, or E_BAD when there is no primary media or it has no usable
 * rtpmap. */
YEYE__PL_FN int yeye__pl_sdp_parse(const char* p, size_t n, yeye__pl_sdp* s) {
    size_t i = 0;
    /* 0 session level, 1 in the primary media (the official client's
     * get_primary_media: the first video, audio or application one), 2 in
     * any other media. Attributes land in a dict per level, as aiortsp's
     * SDP: the last a=control and the last valid rtpmap of a level win. */
    int media = 0, have_primary = 0;
    memset(s, 0, sizeof *s);
    s->pt = -1;
    while (i < n) {
        size_t e = i, ln;
        const char* l = p + i;
        while (e < n && p[e] != '\n') e++;
        ln = e - i;
        if (ln && l[ln - 1] == '\r') ln--;
        if (ln >= 2 && l[1] == '=') {
            if (l[0] == 'm') {
                int av = yeye__pl_prefix(l + 2, ln - 2, "video ") || yeye__pl_prefix(l + 2, ln - 2, "audio ") ||
                         yeye__pl_prefix(l + 2, ln - 2, "application ");
                /* aiortsp keeps an m-line of another type out of the session
                 * too; one it cannot parse changes nothing */
                if (av && !have_primary) { media = 1; have_primary = 1; }
                else if (av || yeye__pl_prefix(l + 2, ln - 2, "text ") || yeye__pl_prefix(l + 2, ln - 2, "message ")) media = 2;
            } else if (l[0] == 'a' && media == 0 && yeye__pl_prefix(l + 2, ln - 2, "control:")) {
                yeye__pl_copy(s->control, sizeof s->control, l + 10, ln - 10);
            } else if (l[0] == 'a' && media == 1 && yeye__pl_prefix(l + 2, ln - 2, "rtpmap:")) {
                /* rtpmap:<pt> <encoding>/<clock>, as aiortsp's regex */
                size_t j = 9, es;
                int pt = 0, d = 0;
                uint32_t clk = 0;
                char enc[sizeof s->encoding];
                while (j < ln && l[j] == ' ') j++;
                for (; j < ln && l[j] >= '0' && l[j] <= '9' && pt < 1000; j++, d++) pt = pt * 10 + (l[j] - '0');
                if (!d) goto next;
                while (j < ln && l[j] == ' ') j++;
                es = j;
                while (j < ln && l[j] != ' ') j++;
                {   /* the encoding ends at the last '/' before the clock */
                    size_t k = j, sl = 0;
                    for (k = es; k < j; k++) if (l[k] == '/') sl = k;
                    if (!sl || sl == es) goto next;
                    yeye__pl_copy(enc, sizeof enc, l + es, sl - es);
                    d = 0;
                    for (k = sl + 1; k < j && l[k] >= '0' && l[k] <= '9' && clk < 100000000u; k++, d++) clk = clk * 10u + (uint32_t)(l[k] - '0');
                    if (!d || k != j) goto next;
                    for (k = j; k < ln; k++) if (l[k] != ' ') goto next;  /* the regex's " *$" */
                }
                s->pt = pt;
                s->clock_rate = clk;
                memcpy(s->encoding, enc, sizeof enc);
            }
        }
    next:
        i = e + 1;
    }
    /* no clock, no time: the official client raises KeyError (no rtpmap)
     * or ZeroDivisionError (a zero clock) */
    return have_primary && s->pt >= 0 && s->clock_rate > 0 ? 0 : YEYE__PL_E_BAD;
}

/* aiortsp's mix_url_control(): the SETUP URL from the base and a control. */
YEYE__PL_FN int yeye__pl_rtsp_mix_url(const char* base, const char* ctrl, char* out, size_t cap) {
    size_t bl = strlen(base), cl = ctrl ? strlen(ctrl) : 0;
    if (!cl || (cl == 1 && ctrl[0] == '*')) {
        if (bl >= cap) return YEYE__PL_E_BIG;
        memcpy(out, base, bl + 1);
        return (int)bl;
    }
    if (yeye__pl_prefix(ctrl, cl, "rtsp://") || yeye__pl_prefix(ctrl, cl, "rtsps://")) {
        if (cl >= cap) return YEYE__PL_E_BIG;
        memcpy(out, ctrl, cl + 1);
        return (int)cl;
    }
    {
        int slash = ctrl[0] != '/' && (bl == 0 || base[bl - 1] != '/');
        size_t t = bl + (size_t)slash + cl;
        if (t >= cap) return YEYE__PL_E_BIG;
        memcpy(out, base, bl);
        if (slash) out[bl] = '/';
        memcpy(out + bl + (size_t)slash, ctrl, cl + 1);
        return (int)t;
    }
}

/* ======================================================================
 * RTP and RTCP (RFC 3550)
 * ====================================================================== */

typedef struct yeye__pl_rtp {
    uint16_t       seq;
    uint8_t        pt, marker;
    uint32_t       ts, ssrc;
    const uint8_t* payload;
    size_t         payload_n;
} yeye__pl_rtp;

YEYE__PL_FN int yeye__pl_rtp_parse(const uint8_t* p, size_t n, yeye__pl_rtp* r) {
    size_t h, end = n;
    memset(r, 0, sizeof *r);
    if (n < 12) return YEYE__PL_E_SHORT;
    if ((p[0] >> 6) != 2) return YEYE__PL_E_BAD;
    h = 12u + 4u * (p[0] & 0x0fu);
    if (n < h) return YEYE__PL_E_SHORT;
    if (p[0] & 0x10) {  /* header extension */
        size_t xl;
        if (n < h + 4) return YEYE__PL_E_SHORT;
        xl = 4u * yeye__pl_be16(p + h + 2);
        h += 4 + xl;
        if (n < h) return YEYE__PL_E_SHORT;
    }
    if (p[0] & 0x20) {  /* padding: the last byte counts it */
        size_t pad = p[n - 1];
        if (pad == 0 || pad > n - h) return YEYE__PL_E_BAD;
        end = n - pad;
    }
    r->marker = (uint8_t)(p[1] >> 7);
    r->pt = (uint8_t)(p[1] & 0x7f);
    r->seq = yeye__pl_be16(p + 2);
    r->ts = yeye__pl_be32(p + 4);
    r->ssrc = yeye__pl_be32(p + 8);
    r->payload = p + h;
    r->payload_n = end - h;
    return 0;
}

typedef struct yeye__pl_sr {
    uint32_t ssrc;
    uint32_t ntp_sec, ntp_frac;
    uint32_t rtp_ts;
    int64_t  unix_ns;   /* the NTP time as Unix-epoch ns */
} yeye__pl_sr;

/* NTP (seconds since 1900, 32.32 fixed point) to Unix ns. Seconds with the
 * top bit clear are taken as era 1 (after 2036-02-07), as RFC 4330. */
YEYE__PL_FN int64_t yeye__pl_ntp_unix_ns(uint32_t sec, uint32_t frac) {
    int64_t s = (int64_t)sec;
    if (!(sec & 0x80000000u)) s += (int64_t)1 << 32;
    s -= 2208988800LL;
    return s * 1000000000LL + (int64_t)(((uint64_t)frac * 1000000000ULL + 0x80000000ULL) >> 32);
}

/* Find the first sender report in a compound RTCP packet. Returns 1 with
 * *sr, 0 when the packet has none, or E_BAD / E_SHORT. */
YEYE__PL_FN int yeye__pl_rtcp_sr(const uint8_t* p, size_t n, yeye__pl_sr* sr) {
    size_t i = 0;
    memset(sr, 0, sizeof *sr);
    if (n < 4) return YEYE__PL_E_SHORT;
    while (i < n) {
        size_t len;
        if (n - i < 4) return YEYE__PL_E_SHORT;
        if ((p[i] >> 6) != 2) return YEYE__PL_E_BAD;
        len = 4u * ((size_t)yeye__pl_be16(p + i + 2) + 1u);
        if (len > n - i) return YEYE__PL_E_SHORT;
        if (p[i + 1] == 200) {
            if (len < 28) return YEYE__PL_E_BAD;
            sr->ssrc = yeye__pl_be32(p + i + 4);
            sr->ntp_sec = yeye__pl_be32(p + i + 8);
            sr->ntp_frac = yeye__pl_be32(p + i + 12);
            sr->rtp_ts = yeye__pl_be32(p + i + 16);
            sr->unix_ns = yeye__pl_ntp_unix_ns(sr->ntp_sec, sr->ntp_frac);  /* < 2^61.9 */
            return 1;
        }
        i += len;
    }
    return 0;
}

/* RTP time to Unix ns from the newest sender report, as the official
 * client's absolute_timestamp_from_packet(): a signed 32-bit tick
 * difference (so +-half a wrap around the report), divided by the clock
 * rate. Exact integer arithmetic; the official client's float seconds lose
 * up to about 240 ns at today's epoch. */
YEYE__PL_FN int64_t yeye__pl_rtp_unix_ns(const yeye__pl_sr* sr, uint32_t clock_rate, uint32_t ts) {
    int64_t d = (int64_t)(int32_t)(ts - sr->rtp_ts);
    int64_t q, r;
    if (!clock_rate) return sr->unix_ns;
    q = d / (int64_t)clock_rate;
    r = d % (int64_t)clock_rate;
    return sr->unix_ns + q * 1000000000LL + (r * 1000000000LL) / (int64_t)clock_rate;
}

/* ======================================================================
 * Neon payloads (realtime-python-api streaming/gaze.py, eye_events.py)
 * ====================================================================== */

/* Gaze by payload length, big-endian float32 and a worn byte (255 worn):
 *   9   x y worn
 *   17  left x y, worn, right x y        (dual monocular)
 *   25  x y worn, left x y, right x y    (binocular and dual monocular)
 *   65  x y worn, then per eye (left, right): pupil diameter, eyeball
 *       center xyz, optical axis xyz     (eye state)
 *   89  65 plus per eye: eyelid top angle, bottom angle, aperture
 *   105 89 plus left x y, right x y
 * t_ns is the RTP-derived Unix time. Returns 1, or E_BAD (unknown length:
 * the official client raises KeyError and stops the stream). */
YEYE__PL_FN int yeye__pl_neon_gaze(const uint8_t* p, size_t n, int64_t t_ns, yeye__pl_sample* s) {
    int e, k;
    memset(s, 0, sizeof *s);
    s->kind = YEYE__PL_K_GAZE;
    s->eye = YEYE__PL_EYE_BOTH;
    s->t_ns = t_ns;
    if (n != 9 && n != 17 && n != 25 && n != 65 && n != 89 && n != 105) return YEYE__PL_E_BAD;
    if (n == 17) {
        s->mono[0] = yeye__pl_bef32(p); s->mono[1] = yeye__pl_bef32(p + 4);
        s->mono[2] = yeye__pl_bef32(p + 9); s->mono[3] = yeye__pl_bef32(p + 13);
        /* no binocular point in this format: the mean of the two */
        s->x = 0.5f * (s->mono[0] + s->mono[2]);
        s->y = 0.5f * (s->mono[1] + s->mono[3]);
        s->flags = YEYE__PL_F_XY | YEYE__PL_F_MONO | YEYE__PL_F_NOBINO;
        if (p[8] == 255) s->flags |= YEYE__PL_F_WORN;
        return 1;
    }
    s->x = yeye__pl_bef32(p);
    s->y = yeye__pl_bef32(p + 4);
    s->flags = YEYE__PL_F_XY;
    if (p[8] == 255) s->flags |= YEYE__PL_F_WORN;
    if (n == 25) {
        for (k = 0; k < 4; k++) s->mono[k] = yeye__pl_bef32(p + 9 + 4 * k);
        s->flags |= YEYE__PL_F_MONO;
        return 1;
    }
    if (n >= 65) {
        for (e = 0; e < 2; e++) {
            const uint8_t* q = p + 9 + 28 * e;
            s->pupil_mm[e] = yeye__pl_bef32(q);
            for (k = 0; k < 3; k++) {
                s->eyeball[3 * e + k] = yeye__pl_bef32(q + 4 + 4 * k);
                s->optical[3 * e + k] = yeye__pl_bef32(q + 16 + 4 * k);
            }
        }
        s->flags |= YEYE__PL_F_PUPIL_MM | YEYE__PL_F_EYESTATE;
    }
    if (n >= 89) {
        for (k = 0; k < 6; k++) s->eyelid[k] = yeye__pl_bef32(p + 65 + 4 * k);
        s->flags |= YEYE__PL_F_EYELID;
    }
    if (n == 105) {
        for (k = 0; k < 4; k++) s->mono[k] = yeye__pl_bef32(p + 89 + 4 * k);
        s->flags |= YEYE__PL_F_MONO;
    }
    return 1;
}

/* Eye events, big-endian, by the int32 type that leads them:
 *   0 saccade, 1 fixation: type, start ns, end ns (int64), then float32
 *     start x y, end x y, mean x y, amplitude px, amplitude deg, mean
 *     velocity, max velocity                                  (60 bytes)
 *   2 saccade onset, 3 fixation onset: type, start ns          (12 bytes)
 *   4 blink: type, start ns, end ns                            (20 bytes)
 *   5 keepalive (any length; the official client skips it)
 * The times are in the payload (Unix ns); yeye__pl_neon_rtp keeps the
 * packet's RTP time in t_s. Returns 1, or E_BAD for an unknown type, a
 * wrong length, a time outside +-2^62 or an end before its start. */
YEYE__PL_FN int yeye__pl_neon_eye_event(const uint8_t* p, size_t n, yeye__pl_sample* s) {
    int32_t type;
    int k;
    memset(s, 0, sizeof *s);
    s->eye = YEYE__PL_EYE_BOTH;
    if (n < 4) return YEYE__PL_E_BAD;
    type = (int32_t)yeye__pl_be32(p);
    switch (type) {
    case 0: case 1:
        if (n != 60) return YEYE__PL_E_BAD;
        s->kind = (uint8_t)(type == 0 ? YEYE__PL_K_SACCADE : YEYE__PL_K_FIXATION);
        s->t_ns = (int64_t)yeye__pl_be64(p + 4);
        s->end_ns = (int64_t)yeye__pl_be64(p + 12);
        if (!yeye__pl_t_ok(s->t_ns) || !yeye__pl_t_ok(s->end_ns) || s->end_ns < s->t_ns) return YEYE__PL_E_BAD;
        for (k = 0; k < 10; k++) s->ev[k] = yeye__pl_bef32(p + 20 + 4 * k);
        s->x = s->ev[4];
        s->y = s->ev[5];
        s->flags = YEYE__PL_F_XY | YEYE__PL_F_EV;
        return 1;
    case 2: case 3:
        if (n != 12) return YEYE__PL_E_BAD;
        s->kind = (uint8_t)(type == 2 ? YEYE__PL_K_SAC_ONSET : YEYE__PL_K_FIX_ONSET);
        s->t_ns = (int64_t)yeye__pl_be64(p + 4);
        return yeye__pl_t_ok(s->t_ns) ? 1 : YEYE__PL_E_BAD;
    case 4:
        if (n != 20) return YEYE__PL_E_BAD;
        s->kind = YEYE__PL_K_BLINK;
        s->t_ns = (int64_t)yeye__pl_be64(p + 4);
        s->end_ns = (int64_t)yeye__pl_be64(p + 12);
        if (!yeye__pl_t_ok(s->t_ns) || !yeye__pl_t_ok(s->end_ns) || s->end_ns < s->t_ns) return YEYE__PL_E_BAD;
        return 1;
    case 5:
        s->kind = YEYE__PL_K_KEEPALIVE;
        return 1;
    default:
        return YEYE__PL_E_BAD;
    }
}

/* Time Echo (time_echo.py): the client sends a uint64 (the official client
 * sends its time in ms; the phone only echoes it), the phone answers the
 * same uint64 and its own Unix time in ms, all big-endian. */
YEYE__PL_FN void yeye__pl_te_request(uint8_t out[8], uint64_t token) { yeye__pl_put64(out, token); }

/* Returns 0 with *phone_ms, E_SHORT (fewer than 16 bytes), or E_PROTO (the
 * echo is another request's: a late answer to a query that timed out). */
YEYE__PL_FN int yeye__pl_te_reply(const uint8_t* p, size_t n, uint64_t token, uint64_t* phone_ms) {
    *phone_ms = 0;
    if (n < 16) return YEYE__PL_E_SHORT;
    if (yeye__pl_be64(p) != token) return YEYE__PL_E_PROTO;
    *phone_ms = yeye__pl_be64(p + 8);
    return 0;
}

/* ======================================================================
 * A small JSON reader for Neon's REST answers
 *
 * Values are spans; nothing is copied until asked. Skipping is iterative
 * with a depth limit, so nesting costs no stack.
 * ====================================================================== */

#define YEYE__PL_JS_DEPTH 32

static size_t yeye__pl_js_ws(const char* p, size_t n, size_t i) {
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) i++;
    return i;
}

/* Skip a string starting at p[i] == '"'. Returns the index after it. */
static int yeye__pl_js_str_end(const char* p, size_t n, size_t i, size_t* out) {
    i++;
    while (i < n) {
        unsigned char c = (unsigned char)p[i];
        if (c == '"') { *out = i + 1; return 0; }
        if (c == '\\') { if (i + 1 >= n) return YEYE__PL_E_BAD; i += 2; continue; }
        if (c < 0x20) return YEYE__PL_E_BAD;
        i++;
    }
    return YEYE__PL_E_BAD;
}

/* Skip one value at p[i]. Returns 0 with *out the index after it. */
YEYE__PL_FN int yeye__pl_js_skip(const char* p, size_t n, size_t i, size_t* out) {
    int depth = 0;
    i = yeye__pl_js_ws(p, n, i);
    for (;;) {
        char c;
        if (i >= n) return YEYE__PL_E_BAD;
        c = p[i];
        if (c == '"') {
            if (yeye__pl_js_str_end(p, n, i, &i) < 0) return YEYE__PL_E_BAD;
        } else if (c == '{' || c == '[') {
            if (++depth > YEYE__PL_JS_DEPTH) return YEYE__PL_E_BIG;
            i++;
            i = yeye__pl_js_ws(p, n, i);
            if (i < n && (p[i] == '}' || p[i] == ']')) { depth--; i++; }
            else continue;
        } else if (c == '}' || c == ']') {
            return YEYE__PL_E_BAD;
        } else {
            size_t s = i;
            while (i < n && p[i] != ',' && p[i] != '}' && p[i] != ']' && p[i] != ' ' && p[i] != '\t' &&
                   p[i] != '\r' && p[i] != '\n' && p[i] != ':' && p[i] != '"' && p[i] != '{' && p[i] != '[')
                i++;
            if (i == s) return YEYE__PL_E_BAD;
        }
        /* after a value: close containers, or a separator */
        for (;;) {
            i = yeye__pl_js_ws(p, n, i);
            if (depth == 0) { *out = i; return 0; }
            if (i >= n) return YEYE__PL_E_BAD;
            if (p[i] == ',') {
                i = yeye__pl_js_ws(p, n, i + 1);
                break;
            }
            if (p[i] == ':') {
                i = yeye__pl_js_ws(p, n, i + 1);
                break;
            }
            if (p[i] == '}' || p[i] == ']') { depth--; i++; continue; }
            return YEYE__PL_E_BAD;
        }
    }
}

/* Find key in the object starting at p[i] ('{'). Returns 0 with the value's
 * span [*vs, *ve), 1 when absent, or < 0. Keys compare raw (no escapes). */
YEYE__PL_FN int yeye__pl_js_get(const char* p, size_t n, size_t i, const char* key, size_t* vs, size_t* ve) {
    size_t kl = strlen(key);
    i = yeye__pl_js_ws(p, n, i);
    if (i >= n || p[i] != '{') return YEYE__PL_E_BAD;
    i = yeye__pl_js_ws(p, n, i + 1);
    if (i < n && p[i] == '}') return 1;
    for (;;) {
        size_t ks, ke, e;
        if (i >= n || p[i] != '"') return YEYE__PL_E_BAD;
        ks = i + 1;
        if (yeye__pl_js_str_end(p, n, i, &e) < 0) return YEYE__PL_E_BAD;
        ke = e - 1;
        i = yeye__pl_js_ws(p, n, e);
        if (i >= n || p[i] != ':') return YEYE__PL_E_BAD;
        i = yeye__pl_js_ws(p, n, i + 1);
        if (yeye__pl_js_skip(p, n, i, &e) < 0) return YEYE__PL_E_BAD;
        if (ke - ks == kl && memcmp(p + ks, key, kl) == 0) {
            size_t t = e;
            while (t > i && (p[t - 1] == ' ' || p[t - 1] == '\t' || p[t - 1] == '\r' || p[t - 1] == '\n')) t--;
            *vs = i;
            *ve = t;
            return 0;
        }
        i = e;
        if (i < n && p[i] == ',') { i = yeye__pl_js_ws(p, n, i + 1); continue; }
        if (i < n && p[i] == '}') return 1;
        return YEYE__PL_E_BAD;
    }
}

/* The i-th element's span of the array at p[i] ('['): iterate with *at = 0
 * first; returns 0 with [*vs, *ve) and advances *at, 1 at the end. */
YEYE__PL_FN int yeye__pl_js_next(const char* p, size_t n, size_t arr, size_t* at, size_t* vs, size_t* ve) {
    size_t i = *at, e;
    if (i == 0) {
        i = yeye__pl_js_ws(p, n, arr);
        if (i >= n || p[i] != '[') return YEYE__PL_E_BAD;
        i = yeye__pl_js_ws(p, n, i + 1);
        if (i < n && p[i] == ']') { *at = i; return 1; }
    } else {
        i = yeye__pl_js_ws(p, n, i);
        if (i >= n) return YEYE__PL_E_BAD;
        if (p[i] == ']') return 1;
        if (p[i] != ',') return YEYE__PL_E_BAD;
        i = yeye__pl_js_ws(p, n, i + 1);
    }
    if (yeye__pl_js_skip(p, n, i, &e) < 0) return YEYE__PL_E_BAD;
    *vs = i;
    *ve = e;
    while (*ve > i && (p[*ve - 1] == ' ' || p[*ve - 1] == '\n' || p[*ve - 1] == '\r' || p[*ve - 1] == '\t')) (*ve)--;
    *at = e;
    return 0;
}

/* A string value into out (escapes decoded; \u outside ASCII becomes '?').
 * Returns its length, or E_BAD when the value is not a string. */
YEYE__PL_FN int yeye__pl_js_string(const char* p, size_t vs, size_t ve, char* out, size_t cap) {
    size_t i, o = 0;
    if (ve - vs < 2 || p[vs] != '"' || p[ve - 1] != '"' || !cap) return YEYE__PL_E_BAD;
    for (i = vs + 1; i + 1 < ve; i++) {
        char c = p[i];
        if (c == '\\' && i + 2 < ve) {
            char e = p[++i];
            c = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
            if (e == 'u') {
                unsigned u = 0;
                int k;
                if (i + 4 >= ve) return YEYE__PL_E_BAD;
                for (k = 1; k <= 4; k++) {
                    char h = p[i + (size_t)k];
                    int v = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                    if (v < 0) return YEYE__PL_E_BAD;
                    u = u * 16u + (unsigned)v;
                }
                i += 4;
                c = (u >= 0x20 && u < 0x7f) ? (char)u : '?';
            }
        }
        if (o + 1 < cap) out[o++] = c;
    }
    out[o] = 0;
    return (int)o;
}

/* An integer value (an int64 ns timestamp, a port). Returns 0 or E_BAD. */
YEYE__PL_FN int yeye__pl_js_int(const char* p, size_t vs, size_t ve, int64_t* v) {
    size_t i = vs;
    int neg = 0;
    uint64_t u = 0;
    *v = 0;
    if (i < ve && p[i] == '-') { neg = 1; i++; }
    if (i >= ve) return YEYE__PL_E_BAD;
    for (; i < ve; i++) {
        if (p[i] == '.' || p[i] == 'e' || p[i] == 'E') break;  /* 8080.0: the integer part */
        if (p[i] < '0' || p[i] > '9' || u > 922337203685477580ULL) return YEYE__PL_E_BAD;
        u = u * 10u + (uint64_t)(p[i] - '0');
    }
    if (u > (uint64_t)INT64_MAX) return YEYE__PL_E_BAD;
    *v = neg ? -(int64_t)u : (int64_t)u;
    return 0;
}

YEYE__PL_FN int yeye__pl_js_bool(const char* p, size_t vs, size_t ve) {
    return ve - vs == 4 && memcmp(p + vs, "true", 4) == 0;
}

/* One Neon sensor from the status ("Sensor" model). */
typedef struct yeye__pl_neon_sensor {
    int  present, connected;
    int  port;
    char ip[64];
    char params[192];
    char protocol[16];
} yeye__pl_neon_sensor;

/* What a backend needs from GET /api/status. */
typedef struct yeye__pl_neon_status {
    int                  have_phone;
    char                 device_id[64];
    char                 device_name[64];
    char                 phone_ip[64];
    int                  time_echo_port;   /* 0: the app has no Time Echo     */
    int                  battery_level;
    char                 hardware_version[16];
    char                 module_serial[64];
    int                  serial_long;      /* module_serial did not fit: ""   */
    yeye__pl_neon_sensor gaze, eye_events; /* conn_type DIRECT               */
    int                  recording;        /* a Recording component exists   */
    char                 recording_id[64];
    char                 recording_action[32];
} yeye__pl_neon_status;

static void yeye__pl_js_copy_str(const char* p, size_t n, size_t obj, const char* key, char* out, size_t cap) {
    size_t vs, ve;
    if (yeye__pl_js_get(p, n, obj, key, &vs, &ve) == 0 && yeye__pl_js_string(p, vs, ve, out, cap) >= 0) return;
    if (cap) out[0] = 0;
}
static int64_t yeye__pl_js_get_int(const char* p, size_t n, size_t obj, const char* key, int64_t dflt) {
    size_t vs, ve;
    int64_t v;
    if (yeye__pl_js_get(p, n, obj, key, &vs, &ve) == 0 && yeye__pl_js_int(p, vs, ve, &v) == 0) return v;
    return dflt;
}

/* Parse the status body ({"message": ..., "result": [components]}).
 * Returns 0 (have_phone says whether the Phone component came, which the
 * official client requires), or < 0 when the JSON is malformed. */
YEYE__PL_FN int yeye__pl_neon_status_parse(const char* p, size_t n, yeye__pl_neon_status* st) {
    size_t vs, ve, at = 0, es, ee;
    int rc;
    memset(st, 0, sizeof *st);
    rc = yeye__pl_js_get(p, n, 0, "result", &vs, &ve);
    if (rc != 0) return rc < 0 ? rc : YEYE__PL_E_BAD;
    {
        size_t i = yeye__pl_js_ws(p, n, vs);
        if (i >= n || p[i] != '[') return YEYE__PL_E_BAD;
    }
    while ((rc = yeye__pl_js_next(p, n, vs, &at, &es, &ee)) == 0) {
        char model[32];
        size_t ds, de;
        if (es >= ee || p[es] != '{') continue;
        yeye__pl_js_copy_str(p, n, es, "model", model, sizeof model);
        if (yeye__pl_js_get(p, n, es, "data", &ds, &de) != 0 || p[ds] != '{') continue;
        if (strcmp(model, "Phone") == 0) {
            st->have_phone = 1;
            yeye__pl_js_copy_str(p, n, ds, "device_id", st->device_id, sizeof st->device_id);
            yeye__pl_js_copy_str(p, n, ds, "device_name", st->device_name, sizeof st->device_name);
            yeye__pl_js_copy_str(p, n, ds, "ip", st->phone_ip, sizeof st->phone_ip);
            st->time_echo_port = (int)yeye__pl_js_get_int(p, n, ds, "time_echo_port", 0);
            st->battery_level = (int)yeye__pl_js_get_int(p, n, ds, "battery_level", -1);
            if (st->time_echo_port < 0 || st->time_echo_port > 65535) st->time_echo_port = 0;
        } else if (strcmp(model, "Hardware") == 0) {
            yeye__pl_js_copy_str(p, n, ds, "version", st->hardware_version, sizeof st->hardware_version);
            {   /* a serial that does not fit is dropped, not cut: a prefix
                 * would match desc.serial for another unit */
                char ms[160];
                size_t ms_s, ms_e;
                int len = -1;
                if (yeye__pl_js_get(p, n, ds, "module_serial", &ms_s, &ms_e) == 0) len = yeye__pl_js_string(p, ms_s, ms_e, ms, sizeof ms);
                st->serial_long = len >= (int)sizeof st->module_serial;
                if (len >= 0 && !st->serial_long) memcpy(st->module_serial, ms, (size_t)len + 1);
                else st->module_serial[0] = 0;
            }
        } else if (strcmp(model, "Sensor") == 0) {
            char name[32], conn[16];
            yeye__pl_neon_sensor* s = NULL;
            size_t cs, ce;
            yeye__pl_js_copy_str(p, n, ds, "sensor", name, sizeof name);
            yeye__pl_js_copy_str(p, n, ds, "conn_type", conn, sizeof conn);
            if (strcmp(conn, "DIRECT") != 0) continue;
            if (strcmp(name, "gaze") == 0) s = &st->gaze;
            else if (strcmp(name, "eye_events") == 0) s = &st->eye_events;
            if (!s) continue;
            s->present = 1;
            s->connected = yeye__pl_js_get(p, n, ds, "connected", &cs, &ce) == 0 && yeye__pl_js_bool(p, cs, ce);
            s->port = (int)yeye__pl_js_get_int(p, n, ds, "port", 0);
            if (s->port < 0 || s->port > 65535) s->port = 0;
            yeye__pl_js_copy_str(p, n, ds, "ip", s->ip, sizeof s->ip);
            yeye__pl_js_copy_str(p, n, ds, "params", s->params, sizeof s->params);
            yeye__pl_js_copy_str(p, n, ds, "protocol", s->protocol, sizeof s->protocol);
            if (!s->protocol[0]) yeye__pl_copy(s->protocol, sizeof s->protocol, "rtsp", 4);
        } else if (strcmp(model, "Recording") == 0) {
            st->recording = 1;
            yeye__pl_js_copy_str(p, n, ds, "id", st->recording_id, sizeof st->recording_id);
            yeye__pl_js_copy_str(p, n, ds, "action", st->recording_action, sizeof st->recording_action);
        }
    }
    return rc < 0 ? rc : 0;
}

/* JSON string body for POST /api/event: {"name": ..., "timestamp": ns};
 * unix_ns 0 leaves the time to the phone (its receipt). Returns the length
 * or E_BIG. */
YEYE__PL_FN int yeye__pl_neon_event_json(char* out, size_t cap, const char* name, int64_t unix_ns) {
    size_t o = 0, i;
    char num[24];
    int nl = 0;
    const char* pre = "{\"name\": \"";
#define YEYE__PL_PUT(c) do { if (o + 1 >= cap) return YEYE__PL_E_BIG; out[o++] = (char)(c); } while (0)
    for (i = 0; pre[i]; i++) YEYE__PL_PUT(pre[i]);
    for (i = 0; name && name[i]; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == '"' || c == '\\') { YEYE__PL_PUT('\\'); YEYE__PL_PUT(c); }
        else if (c < 0x20) {
            static const char hx[] = "0123456789abcdef";
            YEYE__PL_PUT('\\'); YEYE__PL_PUT('u'); YEYE__PL_PUT('0'); YEYE__PL_PUT('0');
            YEYE__PL_PUT(hx[c >> 4]); YEYE__PL_PUT(hx[c & 15]);
        } else YEYE__PL_PUT(c);
    }
    YEYE__PL_PUT('"');
    if (unix_ns > 0) {
        const char* ts = ", \"timestamp\": ";
        uint64_t u = (uint64_t)unix_ns;
        for (i = 0; ts[i]; i++) YEYE__PL_PUT(ts[i]);
        do { num[nl++] = (char)('0' + (int)(u % 10u)); u /= 10u; } while (u);
        while (nl) YEYE__PL_PUT(num[--nl]);
    }
    YEYE__PL_PUT('}');
#undef YEYE__PL_PUT
    out[o] = 0;
    return (int)o;
}

/* ======================================================================
 * PUPIL LABS: sockets (Winsock and BSD)
 * ====================================================================== */
static void yeye__pl_net_up(void) {
#if defined(_WIN32)
    WSADATA w;
    (void)WSAStartup(MAKEWORD(2, 2), &w);
#endif
}
static void yeye__pl_net_down(void) {
#if defined(_WIN32)
    WSACleanup();
#endif
}

static void yeye__pl_fd_close(yeye__pl_fd* fd) {
    if (*fd == YEYE__PL_BADFD) return;
#if defined(_WIN32)
    closesocket(*fd);
#else
    close(*fd);
#endif
    *fd = YEYE__PL_BADFD;
}

static int yeye__pl_nonblock(yeye__pl_fd fd) {
#if defined(_WIN32)
    u_long on = 1;
    return ioctlsocket(fd, FIONBIO, &on) == 0 ? 0 : YEYE__PL_E_IO;
#else
    int f = fcntl(fd, F_GETFL, 0);
    return (f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) == 0) ? 0 : YEYE__PL_E_IO;
#endif
}

static int yeye__pl_would_block(void) {
#if defined(_WIN32)
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR;
#endif
}

/* Test-only seams, not API: tests/adapt/eye_pupil_test.c defines these to
 * stall the network code at its clock reads, between a look and the
 * decision that a deadline or a silence ends. YEYE__PL_REAL() is the
 * socket waits' clock, YEYE__PL_NOW() the polls' arrival times. */
#ifndef YEYE__PL_REAL
#define YEYE__PL_REAL() (yrt_real_ns())
#endif
#ifndef YEYE__PL_NOW
#define YEYE__PL_NOW() (yrt_now_ns())
#endif

#if defined(_WIN32)
typedef WSAPOLLFD yeye__pl_pollfd;
#define YEYE__PL_POLL_OS(pf, n, ms) WSAPoll((pf), (ULONG)(n), (ms))
#else
typedef struct pollfd yeye__pl_pollfd;
#define YEYE__PL_POLL_OS(pf, n, ms) poll((pf), (nfds_t)(n), (ms))
#endif
/* Test-only seam, not API: eye_pupil_test.c puts macOS's poll() rules
 * here on every platform (v0.12.2). */
#ifndef YEYE__PL_POLL
#define YEYE__PL_POLL(pf, n, ms) YEYE__PL_POLL_OS(pf, n, ms)
#endif

/* Wait until fds[i] is readable (events 1) or writable (2). Returns the
 * number ready with ready[i] set, 0 on timeout, or E_IO. The socket calls'
 * deadlines read yrt_real_ns(), the clock these OS waits run on: on
 * ysp/rt.h's virtual clock yrt_now_ns() stands still while the driver
 * waits on a socket, and a send to a full buffer retried forever (v0.6.2).
 * A socket named twice in fds gets one entry, and each of its slots the
 * same result: macOS's poll() runs on kqueue, which keeps one registration
 * per socket and reports only the last entry, so Neon over TCP, its
 * connection in three slots, read none of its packets (v0.12.2). */
static int yeye__pl_wait(const yeye__pl_fd* fds, int n, int events, int64_t timeout_ns, int* ready) {
    int ms = timeout_ns <= 0 ? 0 : (int)((timeout_ns + 999999) / 1000000);
    int i, j, k = 0, rc;
    unsigned char at[8];
    yeye__pl_pollfd pf[8];
    short ev = (short)((events & 1 ? POLLIN : 0) | (events & 2 ? POLLOUT : 0));
    if (n > 8) return YEYE__PL_E_ARG;
    if (timeout_ns > (int64_t)2000000000 * 1000000) ms = 2000000000;
    for (i = 0; i < n; i++) {
        for (j = 0; j < k && pf[j].fd != fds[i]; j++) {}
        if (j == k) {
            pf[k].fd = fds[i];
            pf[k].events = ev;
            pf[k++].revents = 0;
        }
        at[i] = (unsigned char)j;
        ready[i] = 0;
    }
#if defined(_WIN32)
    rc = YEYE__PL_POLL(pf, k, ms);
#else
    do rc = YEYE__PL_POLL(pf, k, ms); while (rc < 0 && errno == EINTR);
#endif
    if (rc < 0) return YEYE__PL_E_IO;
    for (rc = 0, i = 0; i < n; i++) {
        ready[i] = pf[at[i]].revents != 0;
        rc += ready[i];
    }
    return rc;
}

static int yeye__pl_wait1(yeye__pl_fd fd, int events, int64_t timeout_ns) {
    int r = 0;
    return yeye__pl_wait(&fd, 1, events, timeout_ns, &r);
}

/* Read what is there: n > 0, E_TIMEOUT, E_CLOSED, E_IO. */
static int yeye__pl_recv(yeye__pl_fd fd, void* buf, size_t cap, int64_t timeout_ns) {
    int rc = yeye__pl_wait1(fd, 1, timeout_ns);
    long got;
    if (rc < 0) return rc;
    if (rc == 0) return YEYE__PL_E_TIMEOUT;
    if (cap > 0x10000000u) cap = 0x10000000u;
#if defined(_WIN32)
    got = (long)recv(fd, (char*)buf, (int)cap, 0);
#else
    do got = (long)recv(fd, buf, cap, 0); while (got < 0 && errno == EINTR);
#endif
    if (got > 0) return (int)got;
    if (got == 0) return YEYE__PL_E_CLOSED;
    if (yeye__pl_would_block()) return YEYE__PL_E_TIMEOUT;
#if defined(_WIN32)
    return WSAGetLastError() == WSAECONNRESET ? YEYE__PL_E_CLOSED : YEYE__PL_E_IO;
#else
    return errno == ECONNRESET ? YEYE__PL_E_CLOSED : YEYE__PL_E_IO;
#endif
}

static int yeye__pl_send_all(yeye__pl_fd fd, const void* buf, size_t n, int64_t timeout_ns) {
    const char* p = (const char*)buf;
    int64_t end = YEYE__PL_REAL() + timeout_ns;
    int late = 0;
    while (n) {
        long k;
#if defined(_WIN32)
        k = (long)send(fd, p, (int)(n > 0x10000000u ? 0x10000000u : n), 0);
#elif defined(MSG_NOSIGNAL)
        k = (long)send(fd, p, n, MSG_NOSIGNAL);
#else
        k = (long)send(fd, p, n, 0);
#endif
        if (k > 0) { p += k; n -= (size_t)k; continue; }
        if (k < 0 && yeye__pl_would_block()) {
            int64_t left = end - YEYE__PL_REAL();
            int rc;
            /* past the end: one more send decides. A sender stalled
             * between a full buffer and this clock read gave up on a
             * buffer that drained in the stall (v0.12.1) */
            if (left <= 0) {
                if (late) return YEYE__PL_E_TIMEOUT;
                late = 1;
                continue;
            }
            rc = yeye__pl_wait1(fd, 2, left);
            if (rc < 0) return rc;
            continue;
        }
#if defined(_WIN32)
        return WSAGetLastError() == WSAECONNRESET ? YEYE__PL_E_CLOSED : YEYE__PL_E_IO;
#else
        return (errno == EPIPE || errno == ECONNRESET) ? YEYE__PL_E_CLOSED : YEYE__PL_E_IO;
#endif
    }
    return 0;
}

/* TCP connect with a timeout. Nagle is off: every request here is small,
 * and a Nagle delay would widen each BRACKET pair. */
static int yeye__pl_connect(const char* host, int port, int64_t timeout_ns, yeye__pl_fd* out, int* family) {
    struct addrinfo hints, *res = NULL, *ai;
    char ps[16];
    int rc = YEYE__PL_E_IO;
    *out = YEYE__PL_BADFD;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return YEYE__PL_E_IO;
    for (ai = res; ai; ai = ai->ai_next) {
        yeye__pl_fd fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        int one = 1, w;
        if (fd == YEYE__PL_BADFD) continue;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
#if defined(SO_NOSIGPIPE)
        (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, (const char*)&one, sizeof one);
#endif
        if (yeye__pl_nonblock(fd) < 0) { yeye__pl_fd_close(&fd); continue; }
        if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) != 0 && !yeye__pl_would_block()) {
            yeye__pl_fd_close(&fd);
            rc = YEYE__PL_E_CLOSED;  /* refused */
            continue;
        }
#if defined(_WIN32)
        {   /* WSAPoll misses failed connects on older Windows: select */
            fd_set wf, ef;
            struct timeval tv;
            FD_ZERO(&wf); FD_ZERO(&ef);
            FD_SET(fd, &wf); FD_SET(fd, &ef);
            tv.tv_sec = (long)(timeout_ns / 1000000000);
            tv.tv_usec = (long)((timeout_ns % 1000000000) / 1000);
            w = select(0, NULL, &wf, &ef, &tv);
            if (w > 0 && FD_ISSET(fd, &ef)) w = -1;
        }
#else
        w = yeye__pl_wait1(fd, 2, timeout_ns);
#endif
        if (w > 0) {
            int err = 0;
#if defined(_WIN32)
            int el = (int)sizeof err;
#else
            socklen_t el = (socklen_t)sizeof err;
#endif
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char*)&err, &el) == 0 && err == 0) {
                *out = fd;
                if (family) *family = ai->ai_family;
                rc = 0;
                break;
            }
            rc = YEYE__PL_E_CLOSED;
        } else {
            rc = w == 0 ? YEYE__PL_E_TIMEOUT : YEYE__PL_E_CLOSED;
        }
        yeye__pl_fd_close(&fd);
    }
    freeaddrinfo(res);
    return rc;
}

/* ----------------------------------------------------------------------
 * Pupil Core over native ZMTP
 * ---------------------------------------------------------------------- */

#ifndef YEYE__PL_CORE_MSG_MAX
#define YEYE__PL_CORE_MSG_MAX (192u * 1024u)  /* a blink carries its pupil
                                              * history in base_data; bigger
                                              * messages are counted and
                                              * dropped                     */
#endif

typedef struct yeye__pl_zconn {
    yeye__pl_fd      fd;
    yeye__pl_zmtp_rx rx;
    uint8_t          in[8192];
    size_t           in_n, in_i;
} yeye__pl_zconn;

static void yeye__pl_zconn_init(yeye__pl_zconn* c, uint8_t* buf, size_t cap) {
    c->fd = YEYE__PL_BADFD;
    yeye__pl_zmtp_rx_init(&c->rx, buf, cap);
    c->in_n = c->in_i = 0;
}

/* The next MESSAGE (or GREETING when want_greeting), handling commands:
 * READY is checked against peer_type, PING answered, ERROR fails. Returns
 * the event, or E_TIMEOUT, E_CLOSED, E_IO, E_BAD, E_PROTO. */
static int yeye__pl_zconn_next(yeye__pl_zconn* c, int64_t timeout_ns, const char* peer_type, int* ready_seen) {
    int64_t end = yrt_real_ns() + timeout_ns;
    for (;;) {
        if (c->in_i < c->in_n) {
            size_t used = 0;
            int ev = yeye__pl_zmtp_rx_feed(&c->rx, c->in + c->in_i, c->in_n - c->in_i, &used);
            c->in_i += used;
            if (ev < 0) return ev;
            if (ev == YEYE__PL_Z_MESSAGE) return ev;
            if (ev == YEYE__PL_Z_GREETING) continue;
            if (ev == YEYE__PL_Z_COMMAND) {
                const char* name = NULL;
                const uint8_t* body = NULL;
                size_t bn = 0;
                int nl = yeye__pl_zmtp_cmd_name(c->rx.cmd, c->rx.cmd_n, &name, &body, &bn);
                if (nl < 0) return YEYE__PL_E_BAD;
                if (yeye__pl_eq(name, (size_t)nl, "READY")) {
                    const uint8_t* v = NULL;
                    int vl = yeye__pl_zmtp_prop(body, bn, "Socket-Type", &v);
                    if (vl < 0) return YEYE__PL_E_PROTO;
                    if (peer_type) {
                        /* peer_type is a '|' list: "XPUB|PUB" */
                        const char* t = peer_type;
                        int ok = 0;
                        while (*t) {
                            const char* e = strchr(t, '|');
                            size_t tl = e ? (size_t)(e - t) : strlen(t);
                            if ((size_t)vl == tl && memcmp(v, t, tl) == 0) ok = 1;
                            t += tl + (e ? 1 : 0);
                        }
                        if (!ok) return YEYE__PL_E_PROTO;
                    }
                    if (ready_seen) *ready_seen = 1;
                } else if (yeye__pl_eq(name, (size_t)nl, "PING")) {
                    /* PONG with the ping's context (after its 2-byte TTL) */
                    uint8_t pong[64], b[48];
                    size_t ctx = bn > 2 ? bn - 2 : 0;
                    int k;
                    if (ctx > 16) ctx = 16;
                    b[0] = 4; memcpy(b + 1, "PONG", 4);
                    if (ctx) memcpy(b + 5, body + 2, ctx);
                    k = yeye__pl_zmtp_frame(pong, sizeof pong, 0x04, b, 5 + ctx);
                    if (k > 0) (void)yeye__pl_send_all(c->fd, pong, (size_t)k, YRT_MS(100));
                } else if (yeye__pl_eq(name, (size_t)nl, "ERROR")) {
                    return YEYE__PL_E_PROTO;
                }
                continue;
            }
            continue;  /* NEED */
        }
        {
            int64_t left = end - yrt_real_ns();
            int got;
            if (left < 0) left = 0;
            got = yeye__pl_recv(c->fd, c->in, sizeof c->in, left);
            if (got < 0) return got;
            c->in_n = (size_t)got;
            c->in_i = 0;
        }
    }
}

/* Connect and handshake: greeting and READY both ways. */
static int yeye__pl_zconn_open(yeye__pl_zconn* c, const char* host, int port, const char* type,
                               const char* peer_type, int64_t timeout_ns) {
    uint8_t out[128];
    int k, rc, ready = 0, late = 0;
    int64_t end = YEYE__PL_REAL() + timeout_ns;
    rc = yeye__pl_connect(host, port, timeout_ns, &c->fd, NULL);
    if (rc < 0) return rc;
    yeye__pl_zmtp_greeting(out);
    k = yeye__pl_zmtp_ready(out + 64, sizeof out - 64, type);
    if (k < 0) return k;
    rc = yeye__pl_send_all(c->fd, out, 64u + (size_t)k, timeout_ns);
    if (rc < 0) return rc;
    /* READY arrives as a command; zconn_next returns only on a message, so
     * read until READY was seen, without waiting for data */
    while (!ready) {
        size_t used = 0;
        int ev;
        if (c->in_i >= c->in_n) {
            /* bytes in hand first; past the end, one more read decides
             * (v0.12.1: the clock came before the bytes in hand, and a
             * reader stalled after a read gave up on a READY it had) */
            int64_t left = end - YEYE__PL_REAL();
            int got;
            if (left <= 0) {
                if (late) return YEYE__PL_E_TIMEOUT;
                late = 1;
                left = 0;
            }
            got = yeye__pl_recv(c->fd, c->in, sizeof c->in, left);
            if (got < 0) return got;
            c->in_n = (size_t)got;
            c->in_i = 0;
        }
        ev = yeye__pl_zmtp_rx_feed(&c->rx, c->in + c->in_i, c->in_n - c->in_i, &used);
        c->in_i += used;
        if (ev < 0) return ev;
        if (ev == YEYE__PL_Z_COMMAND) {
            const char* name = NULL;
            const uint8_t* body = NULL;
            size_t bn = 0;
            const uint8_t* v = NULL;
            int nl = yeye__pl_zmtp_cmd_name(c->rx.cmd, c->rx.cmd_n, &name, &body, &bn), vl;
            if (nl < 0) return YEYE__PL_E_BAD;
            if (yeye__pl_eq(name, (size_t)nl, "ERROR")) return YEYE__PL_E_PROTO;
            if (!yeye__pl_eq(name, (size_t)nl, "READY")) return YEYE__PL_E_PROTO;
            vl = yeye__pl_zmtp_prop(body, bn, "Socket-Type", &v);
            if (vl < 0) return YEYE__PL_E_PROTO;
            {
                const char* t = peer_type;
                int ok = 0;
                while (*t) {
                    const char* e = strchr(t, '|');
                    size_t tl = e ? (size_t)(e - t) : strlen(t);
                    if ((size_t)vl == tl && memcmp(v, t, tl) == 0) ok = 1;
                    t += tl + (e ? 1 : 0);
                }
                if (!ok) return YEYE__PL_E_PROTO;
            }
            ready = 1;
        } else if (ev == YEYE__PL_Z_MESSAGE) {
            return YEYE__PL_E_PROTO;  /* data before READY */
        }
    }
    return 0;
}

/* Send a message of nparts frames. */
static int yeye__pl_zconn_send(yeye__pl_zconn* c, const void* const* parts, const size_t* lens, int nparts,
                               int64_t timeout_ns) {
    uint8_t h[9];
    int i, rc;
    for (i = 0; i < nparts; i++) {
        int hl = yeye__pl_zmtp_head(h, i + 1 < nparts ? 0x01 : 0x00, lens[i]);
        rc = yeye__pl_send_all(c->fd, h, (size_t)hl, timeout_ns);
        if (rc < 0) return rc;
        if (lens[i]) {
            rc = yeye__pl_send_all(c->fd, parts[i], lens[i], timeout_ns);
            if (rc < 0) return rc;
        }
    }
    return 0;
}

typedef struct yeye__pl_core {
    yeye__pl_zconn    req, sub, pub;
    char              host[256];
    int               port, sub_port, pub_port;
    char              version[64];     /* Pupil Remote 'v'                    */
    int               broken;          /* REQ timed out: the socket's state is
                                        * lost (lazy pirate: reopen)          */
    int               net;             /* net_up ran: close owes net_down     */
    int             (*cancel)(void*);  /* open: checked between steps         */
    void*             cancel_u;
    int64_t           silence_ns;      /* poll: E_SILENT after this; 0 = off   */
    int64_t           last_rx_ns;
    int64_t           fix_margin_ns;   /* yeye__pl_fixtrack_tick margin        */
    yeye__pl_fixtrack fix;
    yeye__pl_sample   pend[4];
    int               pend_n, pend_i;
    uint32_t          bad, dropped;    /* malformed and oversized messages     */
    uint8_t           req_buf[4096];
    uint8_t           pub_buf[1024];
    uint8_t           sub_buf[YEYE__PL_CORE_MSG_MAX];
} yeye__pl_core;

/* A REP reply in rx: [empty delimiter][reply], copied into reply as a C
 * string. Returns its length; E_BIG when it needs cap bytes or more (no
 * caller parses a cut reply); E_BAD for another shape. */
YEYE__PL_FN int yeye__pl_core_reply(const yeye__pl_zmtp_rx* rx, char* reply, size_t cap) {
    if (rx->truncated || rx->nparts < 2 || rx->len[0] != 0) return YEYE__PL_E_BAD;
    if (reply && cap) {
        if (rx->len[1] >= cap) { reply[0] = 0; return YEYE__PL_E_BIG; }
        yeye__pl_copy(reply, cap, (const char*)rx->buf + rx->off[1], rx->len[1]);
    }
    return (int)rx->len[1];
}

/* One Pupil Remote request (cmd, or a multipart notification with
 * payload). The reply is copied into reply. t0 and t1 bracket the round
 * trip (send to reply read). Returns the reply length or < 0; E_TIMEOUT
 * marks the REQ socket broken, E_PROTO also means a reply of cap bytes or
 * more. */
YEYE__PL_FN int yeye__pl_core_request(yeye__pl_core* c, const char* cmd, const uint8_t* payload, size_t payload_n,
                                       char* reply, size_t cap, int64_t timeout_ns, int64_t* t0, int64_t* t1) {
    const void* parts[3];
    size_t lens[3];
    int np = 0, rc;
    if (c->req.fd == YEYE__PL_BADFD || c->broken) return YEYE__PL_E_CLOSED;
    parts[np] = ""; lens[np++] = 0;  /* REQ's empty delimiter */
    parts[np] = cmd; lens[np++] = strlen(cmd);
    if (payload) { parts[np] = payload; lens[np++] = payload_n; }
    if (t0) *t0 = yrt_now_ns();
    rc = yeye__pl_zconn_send(&c->req, parts, lens, np, timeout_ns);
    if (rc < 0) { c->broken = 1; return rc; }
    for (;;) {
        rc = yeye__pl_zconn_next(&c->req, timeout_ns, "REP", NULL);
        if (t1) *t1 = yrt_now_ns();
        if (rc < 0) { c->broken = 1; return rc; }
        if (c->req.rx.truncated) continue;
        break;
    }
    rc = yeye__pl_core_reply(&c->req.rx, reply, cap);
    if (rc == YEYE__PL_E_BAD) c->broken = 1;
    /* too long: the REQ cycle completed, so the socket stays usable */
    return rc < 0 ? YEYE__PL_E_PROTO : rc;
}

/* BRACKET pair from 't': host t0 before the send, pupil time, host t1
 * after the reply. */
YEYE__PL_FN int yeye__pl_core_time(yeye__pl_core* c, int64_t timeout_ns, int64_t* t0, int64_t* dev_ns, double* dev_s,
                                    int64_t* t1) {
    char r[64];
    int rc = yeye__pl_core_request(c, "t", NULL, 0, r, sizeof r, timeout_ns, t0, t1);
    if (rc < 0) return rc;
    return yeye__pl_parse_seconds(r, (size_t)rc, dev_s, dev_ns) < 0 ? YEYE__PL_E_PROTO : 0;
}

YEYE__PL_FN void yeye__pl_core_close(yeye__pl_core* c) {
    yeye__pl_fd_close(&c->req.fd);
    yeye__pl_fd_close(&c->sub.fd);
    yeye__pl_fd_close(&c->pub.fd);
    if (c->net) { c->net = 0; yeye__pl_net_down(); }
}

static int yeye__pl_atoi(const char* s, int* v) {
    int x = 0, d = 0;
    for (; *s >= '0' && *s <= '9' && x < 100000; s++, d++) x = x * 10 + (*s - '0');
    if (!d || *s) return -1;
    *v = x;
    return 0;
}

/* Open: REQ to host:port (Pupil Remote, 50020 by default), 'v' (identify),
 * SUB_PORT and PUB_PORT, then SUB (with the '\n'-free topic prefixes in
 * topics, NULL-terminated) and PUB. Zero c before the first open; set
 * c->cancel to make a close during the open prompt. */
YEYE__PL_FN int yeye__pl_core_open(yeye__pl_core* c, const char* host, int port, const char* const* topics,
                                    int64_t timeout_ns) {
    char r[64];
    int rc, i;
    if (!host || !*host || strlen(host) >= sizeof c->host) return YEYE__PL_E_ARG;
    yeye__pl_net_up();
    c->net = 1;
    yeye__pl_zconn_init(&c->req, c->req_buf, sizeof c->req_buf);
    yeye__pl_zconn_init(&c->sub, c->sub_buf, sizeof c->sub_buf);
    yeye__pl_zconn_init(&c->pub, c->pub_buf, sizeof c->pub_buf);
    c->broken = 0;
    c->pend_n = c->pend_i = 0;
    memset(&c->fix, 0, sizeof c->fix);
    if (!c->fix_margin_ns) c->fix_margin_ns = YRT_MS(250);
    memcpy(c->host, host, strlen(host) + 1);
    c->port = port ? port : 50020;
#define YEYE__PL_CORE_STEP if (YEYE__PL_STOP(c->cancel, c->cancel_u)) { rc = YEYE__PL_E_CANCEL; goto fail; }
    rc = yeye__pl_zconn_open(&c->req, host, c->port, "REQ", "REP", timeout_ns);
    if (rc < 0) goto fail;
    YEYE__PL_CORE_STEP
    rc = yeye__pl_core_request(c, "v", NULL, 0, c->version, sizeof c->version, timeout_ns, NULL, NULL);
    if (rc < 0) goto fail;
    YEYE__PL_CORE_STEP
    rc = yeye__pl_core_request(c, "SUB_PORT", NULL, 0, r, sizeof r, timeout_ns, NULL, NULL);
    if (rc < 0) goto fail;
    if (yeye__pl_atoi(r, &c->sub_port) < 0) { rc = YEYE__PL_E_PROTO; goto fail; }
    YEYE__PL_CORE_STEP
    rc = yeye__pl_core_request(c, "PUB_PORT", NULL, 0, r, sizeof r, timeout_ns, NULL, NULL);
    if (rc < 0) goto fail;
    if (yeye__pl_atoi(r, &c->pub_port) < 0) { rc = YEYE__PL_E_PROTO; goto fail; }
    YEYE__PL_CORE_STEP
    rc = yeye__pl_zconn_open(&c->sub, host, c->sub_port, "SUB", "XPUB|PUB", timeout_ns);
    if (rc < 0) goto fail;
    for (i = 0; topics && topics[i]; i++) {
        uint8_t m[128];
        size_t tl = strlen(topics[i]);
        const void* part = m;
        if (tl + 1 > sizeof m) { rc = YEYE__PL_E_ARG; goto fail; }
        m[0] = 1;  /* subscribe */
        memcpy(m + 1, topics[i], tl);
        tl += 1;
        rc = yeye__pl_zconn_send(&c->sub, &part, &tl, 1, timeout_ns);
        if (rc < 0) goto fail;
    }
    YEYE__PL_CORE_STEP
    rc = yeye__pl_zconn_open(&c->pub, host, c->pub_port, "PUB", "XSUB|SUB", timeout_ns);
    if (rc < 0) goto fail;
#undef YEYE__PL_CORE_STEP
    c->last_rx_ns = yrt_now_ns();
    return 0;
fail:
    yeye__pl_core_close(c);
    return rc;
}

/* A new REQ socket after a request without a reply: REQ allows no second
 * request until the first is answered (the "lazy pirate" pattern). */
static int yeye__pl_core_req_reopen(yeye__pl_core* c, int64_t timeout_ns) {
    int rc;
    yeye__pl_fd_close(&c->req.fd);
    yeye__pl_zconn_init(&c->req, c->req_buf, sizeof c->req_buf);
    rc = yeye__pl_zconn_open(&c->req, c->host, c->port, "REQ", "REP", timeout_ns);
    if (rc < 0) { yeye__pl_fd_close(&c->req.fd); c->broken = 1; return rc; }
    c->broken = 0;
    return 0;
}

/* Start or stop Capture's recording ('R [name]', 'r'). */
YEYE__PL_FN int yeye__pl_core_record(yeye__pl_core* c, int on, const char* name, int64_t timeout_ns) {
    char cmd[160], r[64];
    int rc;
    if (on && name && *name) snprintf(cmd, sizeof cmd, "R %s", name);
    else snprintf(cmd, sizeof cmd, "%s", on ? "R" : "r");
    rc = yeye__pl_core_request(c, cmd, NULL, 0, r, sizeof r, timeout_ns, NULL, NULL);
    if (rc < 0) return rc;
    return strcmp(r, "OK") == 0 ? 0 : YEYE__PL_E_PROTO;
}

/* Start Annotation_Capture so Capture records what yeye__pl_core_annotate
 * sends. */
YEYE__PL_FN int yeye__pl_core_enable_annotations(yeye__pl_core* c, int64_t timeout_ns) {
    uint8_t m[128];
    char r[64];
    int k = yeye__pl_core_start_plugin(m, sizeof m, "Annotation_Capture");
    int rc;
    if (k < 0) return k;
    rc = yeye__pl_core_request(c, "notify.start_plugin", m, (size_t)k, r, sizeof r, timeout_ns, NULL, NULL);
    if (rc < 0) return rc;
    return strcmp(r, "Message forwarded.") == 0 ? 0 : YEYE__PL_E_PROTO;
}

/* An annotation at pupil time t_s through the PUB port (the IPC backbone's
 * XSUB). Subscription messages the backbone sends to our PUB are drained
 * and ignored: the backbone filters by subscription itself. */
YEYE__PL_FN int yeye__pl_core_annotate(yeye__pl_core* c, const char* label, double t_s, double dur_s, int64_t code,
                                        int64_t timeout_ns) {
    uint8_t m[512];
    const void* parts[2];
    size_t lens[2];
    int k;
    if (c->pub.fd == YEYE__PL_BADFD) return YEYE__PL_E_CLOSED;
    while (yeye__pl_wait1(c->pub.fd, 1, 0) > 0) {
        int got = yeye__pl_recv(c->pub.fd, c->pub.in, sizeof c->pub.in, 0);
        if (got == YEYE__PL_E_CLOSED || got == YEYE__PL_E_IO) return got;
        if (got <= 0) break;
    }
    k = yeye__pl_core_annotation(m, sizeof m, label, t_s, dur_s, code);
    if (k < 0) return k;
    parts[0] = "annotation"; lens[0] = 10;
    parts[1] = m; lens[1] = (size_t)k;
    return yeye__pl_zconn_send(&c->pub, parts, lens, 2, timeout_ns);
}

/* One sample: 1 with *s (and *t_read, the host time the message's bytes
 * were in hand), 0 on timeout, or < 0: E_CLOSED (LOST), E_SILENT, E_BAD
 * (the stream is out of sync: reopen). */
YEYE__PL_FN int yeye__pl_core_poll(yeye__pl_core* c, int64_t timeout_ns, yeye__pl_sample* s, int64_t* t_read) {
    int64_t end = yrt_real_ns() + timeout_ns;
    for (;;) {
        int rc;
        int64_t left;
        if (c->pend_i < c->pend_n) {
            *s = c->pend[c->pend_i++];
            if (t_read) *t_read = c->last_rx_ns;
            return 1;
        }
        c->pend_i = c->pend_n = 0;
        if (c->sub.fd == YEYE__PL_BADFD) return YEYE__PL_E_CLOSED;
        left = end - yrt_real_ns();
        if (left < 0) left = 0;
        rc = yeye__pl_zconn_next(&c->sub, left, "XPUB|PUB", NULL);
        if (rc == YEYE__PL_E_TIMEOUT) {
            if (c->silence_ns <= 0 || YEYE__PL_NOW() - c->last_rx_ns <= c->silence_ns) return 0;
            /* SILENT from a look after the clock read: a reader stalled
             * between an empty read and its clock read called a sending
             * Capture silent (v0.12.1) */
            rc = yeye__pl_zconn_next(&c->sub, 0, "XPUB|PUB", NULL);
            if (rc == YEYE__PL_E_TIMEOUT) return YEYE__PL_E_SILENT;
        }
        if (rc < 0) return rc;
        c->last_rx_ns = YEYE__PL_NOW();
        if (c->sub.rx.truncated) { c->dropped++; continue; }
        if (c->sub.rx.nparts < 2) { c->bad++; continue; }
        {
            yeye__pl_zmtp_rx* z = &c->sub.rx;
            yeye__pl_sample d;
            int k = yeye__pl_core_decode((const char*)z->buf + z->off[0], z->len[0], z->buf + z->off[1], z->len[1], &d);
            if (k < 0) { c->bad++; continue; }
            if (k == 0) continue;
            if (d.kind == YEYE__PL_K_FIX_UPDATE) {
                c->pend_n = yeye__pl_fixtrack_feed(&c->fix, &d, c->pend);
                continue;
            }
            if (d.kind == YEYE__PL_K_GAZE && yeye__pl_fixtrack_tick(&c->fix, d.t_ns, c->fix_margin_ns, &c->pend[0]))
                c->pend_n = 1;
            c->pend[c->pend_n++] = d;
        }
    }
}

/* ----------------------------------------------------------------------
 * Neon: HTTP, RTSP with RTP/RTCP, Time Echo
 * ---------------------------------------------------------------------- */

#ifndef YEYE__PL_HTTP_MAX
#define YEYE__PL_HTTP_MAX 65536u
#endif

#ifndef YEYE__PL_HTTP_IDLE_NS
#define YEYE__PL_HTTP_IDLE_NS 15000000000LL  /* aiohttp's keepalive_timeout */
#endif

/* One HTTP/1.1 exchange. keep NULL: a new connection ("Connection:
 * close"). Else *keep is a kept-alive connection, as the official client's
 * aiohttp session keeps one: reused when it is idle less than
 * YEYE__PL_HTTP_IDLE_NS and the server has not closed it, so a mark costs
 * one round trip, not a TCP handshake as well. *keep_at holds its last use.
 * A request is never sent twice: a reply the server closed on is lost, not
 * retried, so an event cannot be duplicated. body may be NULL. The
 * response body lands in buf (NUL-terminated), *status holds the code.
 * Returns the body length or < 0. */
YEYE__PL_FN int yeye__pl_http_call(const char* host, int port, yeye__pl_fd* keep, int64_t* keep_at, const char* method,
                                    const char* path, const char* body, char* buf, size_t cap, int* status,
                                    int64_t timeout_ns) {
    yeye__pl_fd own = YEYE__PL_BADFD, *fd = keep ? keep : &own;
    char req[1024];
    size_t bl = body ? strlen(body) : 0, n = 0, body_n = 0;
    int k, rc, hl = -1, done = 0, until_close = 0, late = 0;
    yeye__pl_http h;
    int64_t end = YEYE__PL_REAL() + timeout_ns;
    const char* conn = keep ? "" : "Connection: close\r\n";
    memset(&h, 0, sizeof h);
    *status = 0;
    if (cap < 2) return YEYE__PL_E_ARG;
    /* a body-less POST carries Content-Length: 0 too, as aiohttp sends it;
     * some servers wait for a length on any POST */
    if (body || strcmp(method, "POST") == 0)
        k = snprintf(req, sizeof req,
                     "%s %s HTTP/1.1\r\nHost: %s:%d\r\nAccept: application/json\r\n%s"
                     "%sContent-Length: %u\r\n\r\n",
                     method, path, host, port, conn, body ? "Content-Type: application/json\r\n" : "",
                     (unsigned)bl);
    else
        k = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s:%d\r\nAccept: application/json\r\n%s\r\n",
                     method, path, host, port, conn);
    if (k < 0 || (size_t)k >= sizeof req) return YEYE__PL_E_BIG;
    if (*fd != YEYE__PL_BADFD) {
        /* readable while idle: the server closed it (or sent junk) */
        if ((keep_at && yrt_now_ns() - *keep_at > YEYE__PL_HTTP_IDLE_NS) || yeye__pl_wait1(*fd, 1, 0) != 0)
            yeye__pl_fd_close(fd);
    }
    if (*fd == YEYE__PL_BADFD) {
        rc = yeye__pl_connect(host, port, timeout_ns, fd, NULL);
        if (rc < 0) return rc;
    }
    rc = yeye__pl_send_all(*fd, req, (size_t)k, timeout_ns);
    if (rc == 0 && bl) rc = yeye__pl_send_all(*fd, body, bl, timeout_ns);
    while (rc == 0 && !done) {
        int64_t left = end - YEYE__PL_REAL();
        int got;
        /* past the end, one more read decides (v0.12.1) */
        if (left <= 0) {
            if (late) { rc = YEYE__PL_E_TIMEOUT; break; }
            late = 1;
            left = 0;
        }
        if (n + 1 >= cap) { rc = YEYE__PL_E_BIG; break; }
        got = yeye__pl_recv(*fd, buf + n, cap - 1 - n, left);
        if (got == YEYE__PL_E_CLOSED && hl >= 0 && h.content_length < 0 && !h.chunked) {
            body_n = n - (size_t)hl;  /* a body that ends with the connection */
            until_close = 1;
            break;
        }
        if (got < 0) { rc = got; break; }
        n += (size_t)got;
        if (hl < 0) {
            hl = yeye__pl_http_head(buf, n, &h);
            if (hl == YEYE__PL_E_SHORT) { hl = -1; continue; }
            if (hl < 0) { rc = hl; break; }
        }
        if (h.chunked) {
            int cr = yeye__pl_http_dechunk(buf + hl, n - (size_t)hl, &body_n);
            if (cr == YEYE__PL_E_SHORT) continue;
            if (cr < 0) rc = cr;
            done = 1;
        } else if (h.content_length >= 0 && (int64_t)(n - (size_t)hl) >= h.content_length) {
            body_n = (size_t)h.content_length;
            done = 1;
        }
    }
    /* bytes past the response would be read as the next one's start */
    if (rc < 0 || !keep || until_close || h.close || (hl >= 0 && n != (size_t)hl + body_n && !h.chunked))
        yeye__pl_fd_close(fd);
    else if (keep_at)
        *keep_at = yrt_now_ns();
    if (rc < 0) return rc;
    *status = h.status;
    memmove(buf, buf + hl, body_n);
    buf[body_n] = 0;
    return (int)body_n;
}

/* One RTSP stream: its control connection and, for UDP, two sockets. */
typedef struct yeye__pl_rtsp {
    yeye__pl_fd ctl, rtp, rtcp;
    int         tcp;              /* interleaved over ctl                 */
    int         cseq;
    int         timeout_s;        /* the Session's timeout                */
    int         get_parameter;    /* Public lists GET_PARAMETER           */
    char        url[320];         /* the request URL                      */
    char        setup_url[384];
    char        session[96];
    yeye__pl_sdp sdp;
    yeye__pl_sr sr;
    int         have_sr;
    uint32_t    ssrc;
    int         have_seq;
    uint16_t    last_seq;
    uint32_t    ext_seq;          /* sequence with wraps counted          */
    uint32_t    packets, lost, no_sr, bad, late;
    int64_t     keepalive_at;     /* host ns of the next keepalive        */
    int64_t     last_rx_ns;
    /* receiver reports, as aiortsp sends them: the server may take their
     * absence for a dead client */
    int64_t     sr_rx_ns;         /* host ns the newest report arrived    */
    int64_t     rr_at;            /* host ns of the next one; 0: none yet */
    uint32_t    rr_ssrc, rr_n, rr_lost0, rr_packets0;
    /* UDP: the server's RTP and RTCP ports from SETUP's server_port, and
     * its address from the control connection (aiortsp's
     * connection.host); 0 when SETUP named none */
    int         server_rtp, server_rtcp;
    struct sockaddr_storage peer;
    int         peer_len;
    char        in[8192];         /* ctl bytes not yet framed             */
    size_t      in_n;
} yeye__pl_rtsp;

static void yeye__pl_rtsp_init(yeye__pl_rtsp* r) {
    memset(r, 0, sizeof *r);
    r->ctl = r->rtp = r->rtcp = YEYE__PL_BADFD;
}

static void yeye__pl_rtsp_close(yeye__pl_rtsp* r) {
    if (r->ctl != YEYE__PL_BADFD && r->session[0]) {
        char m[640];
        int k = snprintf(m, sizeof m, "TEARDOWN %s RTSP/1.0\r\nCSeq: %d\r\nSession: %s\r\n\r\n", r->url, ++r->cseq,
                         r->session);
        if (k > 0 && (size_t)k < sizeof m) (void)yeye__pl_send_all(r->ctl, m, (size_t)k, YRT_MS(200));
    }
    yeye__pl_fd_close(&r->ctl);
    yeye__pl_fd_close(&r->rtp);
    yeye__pl_fd_close(&r->rtcp);
}

/* Send a request and read until its response (interleaved data before it
 * is dropped). The response head and body stay in r->in; *h points into
 * it; *hl and *total give the head length and the unit length. */
static int yeye__pl_rtsp_ask(yeye__pl_rtsp* r, const char* method, const char* url, const char* extra,
                             yeye__pl_http* h, int* hl, int* total, int64_t timeout_ns) {
    char m[1024];
    int k, rc, cseq = ++r->cseq, late = 0;
    int64_t end = YEYE__PL_REAL() + timeout_ns;
    k = snprintf(m, sizeof m, "%s %s RTSP/1.0\r\nCSeq: %d\r\nUser-Agent: ysp\r\n%s%s%s%s\r\n", method, url, cseq,
                 r->session[0] ? "Session: " : "", r->session, r->session[0] ? "\r\n" : "", extra ? extra : "");
    if (k < 0 || (size_t)k >= sizeof m) return YEYE__PL_E_BIG;
    rc = yeye__pl_send_all(r->ctl, m, (size_t)k, timeout_ns);
    if (rc < 0) return rc;
    for (;;) {
        int kind = 0, chan = -1, u;
        u = yeye__pl_rtsp_unit(r->in, r->in_n, &kind, &chan, h);
        if (u > 0 && kind == 2 && !h->request && h->cseq == cseq) {
            *hl = yeye__pl_http_head(r->in, r->in_n, h);
            *total = u;
            return h->status;
        }
        if (u > 0) {  /* something else: drop it */
            memmove(r->in, r->in + u, r->in_n - (size_t)u);
            r->in_n -= (size_t)u;
            continue;
        }
        if (u != YEYE__PL_E_SHORT) return u;
        if (r->in_n >= sizeof r->in) return YEYE__PL_E_BIG;
        {
            int64_t left = end - YEYE__PL_REAL();
            int got;
            /* past the end, one more read decides (v0.12.1) */
            if (left <= 0) {
                if (late) return YEYE__PL_E_TIMEOUT;
                late = 1;
                left = 0;
            }
            got = yeye__pl_recv(r->ctl, r->in + r->in_n, sizeof r->in - r->in_n, left);
            if (got < 0) return got;
            r->in_n += (size_t)got;
        }
    }
}

static void yeye__pl_rtsp_consume(yeye__pl_rtsp* r, int total) {
    memmove(r->in, r->in + total, r->in_n - (size_t)total);
    r->in_n -= (size_t)total;
}

static yeye__pl_fd yeye__pl_udp_bind(int family, int port, int* bound) {
    yeye__pl_fd fd = socket(family, SOCK_DGRAM, 0);
    struct sockaddr_in a4;
    struct sockaddr_in6 a6;
    struct sockaddr* sa;
    int sl;
#if defined(_WIN32)
    int gl;
#else
    socklen_t gl;
#endif
    if (fd == YEYE__PL_BADFD) return fd;
    memset(&a4, 0, sizeof a4);
    memset(&a6, 0, sizeof a6);
    if (family == AF_INET6) {
        a6.sin6_family = AF_INET6;
        a6.sin6_port = htons((unsigned short)port);
        sa = (struct sockaddr*)&a6;
        sl = (int)sizeof a6;
    } else {
        a4.sin_family = AF_INET;
        a4.sin_port = htons((unsigned short)port);
        sa = (struct sockaddr*)&a4;
        sl = (int)sizeof a4;
    }
    gl = sl;
    if (bind(fd, sa, sl) != 0 || getsockname(fd, sa, &gl) != 0) {
        yeye__pl_fd_close(&fd);
        return fd;
    }
    *bound = family == AF_INET6 ? ntohs(a6.sin6_port) : ntohs(a4.sin_port);
    return fd;
}

/* Bind an even port and the odd one above it (RTP, RTCP), as aiortsp. */
static int yeye__pl_udp_pair(int family, yeye__pl_fd* rtp, yeye__pl_fd* rtcp, int* port) {
    int tries;
    for (tries = 0; tries < 20; tries++) {
        int pa = 0, pb = 0, rcvbuf = 1 << 20;
        yeye__pl_fd a = yeye__pl_udp_bind(family, 0, &pa), b;
        if (a == YEYE__PL_BADFD) return YEYE__PL_E_IO;
        if (pa & 1) { yeye__pl_fd_close(&a); continue; }
        b = yeye__pl_udp_bind(family, pa + 1, &pb);
        if (b == YEYE__PL_BADFD) { yeye__pl_fd_close(&a); continue; }
        (void)setsockopt(a, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof rcvbuf);
        (void)yeye__pl_nonblock(a);
        (void)yeye__pl_nonblock(b);
        *rtp = a;
        *rtcp = b;
        *port = pa;
        return 0;
    }
    return YEYE__PL_E_IO;
}

/* One datagram to the server's port on the control connection's address. */
static void yeye__pl_rtsp_sendto(yeye__pl_rtsp* r, yeye__pl_fd fd, int port, const void* p, size_t n) {
    struct sockaddr_storage a = r->peer;
    if (fd == YEYE__PL_BADFD || port <= 0 || port > 65535 || !r->peer_len) return;
    if (a.ss_family == AF_INET6) ((struct sockaddr_in6*)(void*)&a)->sin6_port = htons((unsigned short)port);
    else ((struct sockaddr_in*)(void*)&a)->sin_port = htons((unsigned short)port);
#if defined(_WIN32)
    (void)sendto(fd, (const char*)p, (int)n, 0, (const struct sockaddr*)&a, r->peer_len);
#else
    (void)sendto(fd, p, n, 0, (const struct sockaddr*)&a, (socklen_t)r->peer_len);
#endif
}

/* An RTCP receiver report with one block about the stream's source and an
 * SDES CNAME, as RFC 3550 and aiortsp (which leaves jitter at its own
 * estimate; this sends 0). Returns the length. */
YEYE__PL_FN int yeye__pl_rtcp_rr(uint8_t* out, size_t cap, uint32_t me, uint32_t src, uint8_t fraction,
                                  uint32_t lost, uint32_t ext_seq, uint32_t lsr, uint32_t dlsr) {
    static const char cname[] = "ysp";
    size_t sd = 4 + 4 + 2 + (sizeof cname - 1), pad;
    pad = 4 - sd % 4;  /* the item list ends with at least one zero byte */
    if (cap < 32 + sd + pad) return YEYE__PL_E_BIG;
    memset(out, 0, 32 + sd + pad);
    out[0] = 0x81;     /* V=2, one report block */
    out[1] = 201;
    out[3] = 7;        /* 8 words, minus one */
    yeye__pl_put32(out + 4, me);
    yeye__pl_put32(out + 8, src);
    yeye__pl_put32(out + 12, ((uint32_t)fraction << 24) | (lost > 0x7FFFFFu ? 0x7FFFFFu : lost));
    yeye__pl_put32(out + 16, ext_seq);
    /* out + 20: jitter 0 */
    yeye__pl_put32(out + 24, lsr);
    yeye__pl_put32(out + 28, dlsr);
    out[32] = 0x81;    /* one chunk */
    out[33] = 202;
    out[35] = (uint8_t)((sd + pad) / 4 - 1);
    yeye__pl_put32(out + 36, me);
    out[40] = 1;       /* CNAME */
    out[41] = (uint8_t)(sizeof cname - 1);
    memcpy(out + 42, cname, sizeof cname - 1);
    return (int)(32 + sd + pad);
}

/* Send a receiver report when one is due: about 2 s after the first sender
 * report, then every 4 s (aiortsp: 1 to 3 s, then 2 to 6 s, at random). */
static void yeye__pl_rtsp_rr(yeye__pl_rtsp* r, int64_t now, uint8_t* pkt, size_t cap) {
    uint32_t dl, dp, lsr, dlsr;
    uint8_t fraction = 0;
    int64_t since;
    int k;
    if (!r->have_sr || !r->have_seq || !r->rr_at || now < r->rr_at) return;
    r->rr_at = now + YRT_S(4);
    dl = r->lost - r->rr_lost0;
    dp = r->packets - r->rr_packets0;
    if (dl && dl + dp) fraction = (uint8_t)(((uint64_t)dl * 256u) / ((uint64_t)dl + dp) > 255u ? 255u
                                                : ((uint64_t)dl * 256u) / ((uint64_t)dl + dp));
    r->rr_lost0 = r->lost;
    r->rr_packets0 = r->packets;
    lsr = (r->sr.ntp_sec << 16) | (r->sr.ntp_frac >> 16);
    since = now - r->sr_rx_ns;
    dlsr = since <= 0 ? 0u : since >= (int64_t)65535 * 1000000000 ? 0xFFFFFFFFu
                                                                   : (uint32_t)(since * 65536 / 1000000000);
    k = yeye__pl_rtcp_rr(pkt + 4, cap - 4, r->rr_ssrc, r->ssrc, fraction, r->lost, r->ext_seq, lsr, dlsr);
    if (k < 0) return;
    if (r->tcp) {
        pkt[0] = '$';
        pkt[1] = 1;
        pkt[2] = (uint8_t)(k >> 8);
        pkt[3] = (uint8_t)k;
        (void)yeye__pl_send_all(r->ctl, pkt, (size_t)k + 4, YRT_MS(5));
    } else {
        yeye__pl_rtsp_sendto(r, r->rtcp, r->server_rtcp, pkt + 4, (size_t)k);
    }
    r->rr_n++;
}

/* OPTIONS, DESCRIBE, SETUP, PLAY on url ("rtsp://ip:port/?params"), as the
 * official client's RTSPMediaSession. tcp: interleaved=0-1 over the control
 * connection; else UDP client ports, as the official client (aiortsp maps
 * the "rtsp" scheme to UDP). */
static int yeye__pl_rtsp_open(yeye__pl_rtsp* r, const char* host, int port, const char* params, int tcp,
                              int64_t timeout_ns, int (*cancel)(void*), void* cu) {
    yeye__pl_http h;
    int hl = 0, total = 0, st, rc, family = AF_INET, cport = 0;
    char extra[160], base[320];
    yeye__pl_rtsp_init(r);
    r->tcp = tcp;
    if (snprintf(r->url, sizeof r->url, "rtsp://%s:%d/?%s", host, port, params ? params : "") >= (int)sizeof r->url)
        return YEYE__PL_E_ARG;
    rc = yeye__pl_connect(host, port, timeout_ns, &r->ctl, &family);
    if (rc < 0) return rc;
    {
#if defined(_WIN32)
        int pl = (int)sizeof r->peer;
#else
        socklen_t pl = (socklen_t)sizeof r->peer;
#endif
        if (getpeername(r->ctl, (struct sockaddr*)&r->peer, &pl) == 0) r->peer_len = (int)pl;
    }
    if (YEYE__PL_STOP(cancel, cu)) return YEYE__PL_E_CANCEL;
    st = yeye__pl_rtsp_ask(r, "OPTIONS", r->url, NULL, &h, &hl, &total, timeout_ns);
    if (st < 0) return st;
    if (st != 200) return YEYE__PL_E_PROTO;
    {
        size_t i;
        for (i = 0; i + 13 <= h.public_.n; i++)
            if (yeye__pl_ieq(h.public_.p + i, 13, "GET_PARAMETER")) r->get_parameter = 1;
    }
    yeye__pl_rtsp_consume(r, total);
    if (YEYE__PL_STOP(cancel, cu)) return YEYE__PL_E_CANCEL;
    st = yeye__pl_rtsp_ask(r, "DESCRIBE", r->url, "Accept: application/sdp\r\n", &h, &hl, &total, timeout_ns);
    if (st < 0) return st;
    if (st != 200) return YEYE__PL_E_PROTO;
    if (yeye__pl_sdp_parse(r->in + hl, (size_t)(total - hl), &r->sdp) < 0) return YEYE__PL_E_PROTO;
    if (h.content_base.n && h.content_base.n < sizeof base) yeye__pl_copy(base, sizeof base, h.content_base.p, h.content_base.n);
    else yeye__pl_copy(base, sizeof base, r->url, strlen(r->url));
    yeye__pl_rtsp_consume(r, total);
    /* with no media type the official client SETUPs the session-level URL:
     * get_media(None) matches no media, so no media control is mixed in */
    if (yeye__pl_rtsp_mix_url(base, r->sdp.control, r->setup_url, sizeof r->setup_url) < 0) return YEYE__PL_E_BIG;
    if (tcp) {
        snprintf(extra, sizeof extra, "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n");
    } else {
        rc = yeye__pl_udp_pair(family, &r->rtp, &r->rtcp, &cport);
        if (rc < 0) return rc;
        snprintf(extra, sizeof extra, "Transport: RTP/AVP;unicast;client_port=%d-%d\r\n", cport, cport + 1);
    }
    if (YEYE__PL_STOP(cancel, cu)) return YEYE__PL_E_CANCEL;
    st = yeye__pl_rtsp_ask(r, "SETUP", r->setup_url, extra, &h, &hl, &total, timeout_ns);
    if (st < 0) return st;
    if (st != 200) return YEYE__PL_E_PROTO;
    if (!h.session.n || yeye__pl_rtsp_session(h.session, r->session, sizeof r->session, &r->timeout_s) < 0)
        return YEYE__PL_E_PROTO;
    if (tcp) {
        int a = 0, b = 0;
        if (h.transport.n && yeye__pl_rtsp_pair(h.transport, "interleaved", &a, &b) && (a != 0 || b != 1))
            return YEYE__PL_E_PROTO;  /* aiortsp asserts the echo too */
    } else if (h.transport.n && !yeye__pl_rtsp_pair(h.transport, "server_port", &r->server_rtp, &r->server_rtcp)) {
        r->server_rtp = r->server_rtcp = 0;
    }
    yeye__pl_rtsp_consume(r, total);
    if (!tcp) {
        /* aiortsp's warmup before PLAY: 5 datagrams of 200 random bytes to
         * each server port, so a NAT or a firewall between lets the
         * stream in */
        uint8_t junk[200];
        uint32_t x = (uint32_t)yrt_now_ns() | 1u;
        int i, j;
        for (i = 0; i < 5; i++) {
            for (j = 0; j < 200; j++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; junk[j] = (uint8_t)x; }
            yeye__pl_rtsp_sendto(r, r->rtp, r->server_rtp, junk, sizeof junk);
            yeye__pl_rtsp_sendto(r, r->rtcp, r->server_rtcp, junk, sizeof junk);
        }
    }
    if (YEYE__PL_STOP(cancel, cu)) return YEYE__PL_E_CANCEL;
    st = yeye__pl_rtsp_ask(r, "PLAY", r->url, "Scale: 1\r\nRange: npt=now-\r\n", &h, &hl, &total, timeout_ns);
    if (st < 0) return st;
    if (st != 200) return YEYE__PL_E_PROTO;
    yeye__pl_rtsp_consume(r, total);
    r->rr_ssrc = (uint32_t)yrt_now_ns() ^ (uint32_t)((uintptr_t)r >> 4) ^ 0x79737000u;
    r->last_rx_ns = yrt_now_ns();
    r->keepalive_at = r->last_rx_ns + (int64_t)r->timeout_s * 900000000LL;  /* 0.9 x, as aiortsp */
    return 0;
}

typedef struct yeye__pl_neon {
    char                 host[256];
    int                  port;
    int                  tcp;          /* RTP interleaved over RTSP's TCP   */
    int                  net;          /* net_up ran: close owes net_down   */
    yeye__pl_neon_status st;
    yeye__pl_rtsp        gaze, events;
    int                  have_events;
    int                  events_rc;    /* why the eye-event stream is not
                                        * there (0: it is, or not offered) */
    yeye__pl_fd          te;           /* Time Echo                          */
    yeye__pl_fd          http_fd;      /* the kept-alive HTTP connection     */
    int64_t              http_at;
    uint64_t             te_token;
    int64_t              silence_ns;   /* poll: E_SILENT; 0 = off            */
    int                (*cancel)(void*); /* open: checked between steps     */
    void*                cancel_u;
    char                 http[YEYE__PL_HTTP_MAX];
    uint8_t              pkt[2048];
} yeye__pl_neon;

YEYE__PL_FN void yeye__pl_neon_close(yeye__pl_neon* n) {
    yeye__pl_rtsp_close(&n->gaze);
    yeye__pl_rtsp_close(&n->events);
    yeye__pl_fd_close(&n->te);
    yeye__pl_fd_close(&n->http_fd);
    if (n->net) { n->net = 0; yeye__pl_net_down(); }
}

/* GET /api/status into n->st. */
YEYE__PL_FN int yeye__pl_neon_get_status(yeye__pl_neon* n, int64_t timeout_ns) {
    int status = 0;
    int k = yeye__pl_http_call(n->host, n->port, &n->http_fd, &n->http_at, "GET", "/api/status", NULL, n->http,
                               sizeof n->http, &status, timeout_ns);
    if (k < 0) return k;
    if (status != 200) return YEYE__PL_E_PROTO;
    if (yeye__pl_neon_status_parse(n->http, (size_t)k, &n->st) < 0 || !n->st.have_phone) return YEYE__PL_E_PROTO;
    return 0;
}

/* Open: status (identify), Time Echo, the gaze stream and, if the phone
 * offers it, the eye-event stream. port 0 is 8080. Zero n before the first
 * open; set n->cancel to make a close during the open prompt. E_NOTREADY:
 * the phone answers but its gaze sensor is not connected (glasses
 * unplugged): retry. An eye-event stream that fails to open is left out
 * (n->events_rc says why): gaze is what an experiment cannot do without. */
YEYE__PL_FN int yeye__pl_neon_open(yeye__pl_neon* n, const char* host, int port, int tcp, int events,
                                    int64_t timeout_ns) {
    int rc;
    const char* ip;
    if (!host || !*host || strlen(host) >= sizeof n->host) return YEYE__PL_E_ARG;
    yeye__pl_net_up();
    n->net = 1;
    yeye__pl_rtsp_init(&n->gaze);
    yeye__pl_rtsp_init(&n->events);
    n->te = YEYE__PL_BADFD;
    n->http_fd = YEYE__PL_BADFD;
    n->have_events = 0;
    n->events_rc = 0;
    memcpy(n->host, host, strlen(host) + 1);
    n->port = port ? port : 8080;
    n->tcp = tcp;
    rc = yeye__pl_neon_get_status(n, timeout_ns);
    if (rc < 0) goto fail;
    if (!n->st.gaze.present || !n->st.gaze.connected || !n->st.gaze.port) { rc = YEYE__PL_E_NOTREADY; goto fail; }
    if (YEYE__PL_STOP(n->cancel, n->cancel_u)) { rc = YEYE__PL_E_CANCEL; goto fail; }
    if (n->st.time_echo_port) {
        rc = yeye__pl_connect(host, n->st.time_echo_port, timeout_ns, &n->te, NULL);
        if (rc < 0) goto fail;
    }
    /* the sensor's ip is the phone's own; a caller behind NAT or a test on
     * localhost reaches it through host */
    ip = host;
    rc = yeye__pl_rtsp_open(&n->gaze, ip, n->st.gaze.port, n->st.gaze.params, tcp, timeout_ns, n->cancel, n->cancel_u);
    if (rc < 0) goto fail;
    if (events && n->st.eye_events.present && n->st.eye_events.connected && n->st.eye_events.port) {
        rc = yeye__pl_rtsp_open(&n->events, ip, n->st.eye_events.port, n->st.eye_events.params, tcp, timeout_ns,
                                n->cancel, n->cancel_u);
        if (rc == YEYE__PL_E_CANCEL) goto fail;
        if (rc < 0) {
            yeye__pl_rtsp_close(&n->events);
            n->events_rc = rc;
        } else {
            n->have_events = 1;
        }
    }
    return 0;
fail:
    yeye__pl_neon_close(n);
    return rc;
}

/* One RTP packet of a stream into a sample. Returns 1, 0 (no sample:
 * before the first sender report, a keepalive, another SSRC) or < 0. */
static int yeye__pl_neon_rtp(yeye__pl_rtsp* r, int is_events, const uint8_t* p, size_t len, yeye__pl_sample* s) {
    yeye__pl_rtp rp;
    int rc = yeye__pl_rtp_parse(p, len, &rp);
    int64_t t;
    if (rc < 0) { r->bad++; return 0; }
    r->packets++;
    if (r->have_seq && rp.ssrc != r->ssrc) {
        /* the sender restarted: its old report maps the new clock wrong
         * (the official client keeps it; it has no SSRC check) */
        r->have_seq = 0;
        r->have_sr = 0;
    }
    if (r->have_seq) {
        uint16_t gap = (uint16_t)(rp.seq - r->last_seq);
        if (gap == 0 || gap > 0x8000u) {
            /* a duplicate or a late packet; many in a row is a jump */
            if (++r->late < 16) return 0;
            gap = 1;
        }
        r->late = 0;
        r->lost += (uint32_t)(gap - 1u);
        r->ext_seq += gap;
    } else {
        r->ssrc = rp.ssrc;
        r->late = 0;
        r->ext_seq = rp.seq;
        r->have_seq = 1;
    }
    r->last_seq = rp.seq;
    if (!r->have_sr) { r->no_sr++; return 0; }  /* the official client waits too */
    t = yeye__pl_rtp_unix_ns(&r->sr, r->sdp.clock_rate, rp.ts);
    if (is_events) {
        rc = yeye__pl_neon_eye_event(rp.payload, rp.payload_n, s);
        if (rc < 0) { r->bad++; return 0; }
        if (s->kind == YEYE__PL_K_KEEPALIVE) return 0;
        if (s->kind == YEYE__PL_K_FIX_ONSET || s->kind == YEYE__PL_K_SAC_ONSET) s->end_ns = 0;
        s->t_s = (double)t / 1e9;  /* the RTP time, kept for checks */
    } else {
        rc = yeye__pl_neon_gaze(rp.payload, rp.payload_n, t, s);
        if (rc < 0) { r->bad++; return 0; }
    }
    s->seq = r->ext_seq;
    return 1;
}

static void yeye__pl_neon_rtcp(yeye__pl_rtsp* r, const uint8_t* p, size_t len, int64_t now) {
    yeye__pl_sr sr;
    if (yeye__pl_rtcp_sr(p, len, &sr) == 1) {
        r->sr = sr;
        r->have_sr = 1;
        r->sr_rx_ns = now;
        if (!r->rr_at) r->rr_at = now + YRT_S(2);
    }
}

/* Units already buffered on the control connection: 1 with a sample, 0
 * when none is complete, E_BAD when the stream lost its framing. */
static int yeye__pl_neon_frames(yeye__pl_rtsp* r, int is_events, int64_t now, yeye__pl_sample* s) {
    for (;;) {
        int kind = 0, chan = -1, u, got = 0;
        yeye__pl_http h;
        u = yeye__pl_rtsp_unit(r->in, r->in_n, &kind, &chan, &h);
        if (u == YEYE__PL_E_SHORT) return 0;
        if (u < 0) return YEYE__PL_E_BAD;  /* out of sync: reopen */
        if (kind == 1 && chan == 0) {
            r->last_rx_ns = now;
            got = yeye__pl_neon_rtp(r, is_events, (const uint8_t*)r->in + 4, (size_t)u - 4, s);
        } else if (kind == 1 && chan == 1) {
            yeye__pl_neon_rtcp(r, (const uint8_t*)r->in + 4, (size_t)u - 4, now);
        }  /* a keepalive answer, or a request from the server: dropped */
        yeye__pl_rtsp_consume(r, u);
        if (got) return 1;
    }
}

/* One stream without blocking. ready[0..3): the control connection, RTP
 * and RTCP sockets are readable. Returns 1 with a sample, 0 when nothing
 * complete is there, < 0 when the control connection closed. */
static int yeye__pl_neon_drain(yeye__pl_neon* n, yeye__pl_rtsp* r, int is_events, const int* ready, yeye__pl_sample* s) {
    int64_t now = YEYE__PL_NOW();
    int rc;
    if (now >= r->keepalive_at) {
        char m[512];
        int k = snprintf(m, sizeof m, "%s %s RTSP/1.0\r\nCSeq: %d\r\nUser-Agent: ysp\r\nSession: %s\r\n\r\n",
                         r->get_parameter ? "GET_PARAMETER" : "OPTIONS", r->url, ++r->cseq, r->session);
        if (k > 0 && (size_t)k < sizeof m) {
            rc = yeye__pl_send_all(r->ctl, m, (size_t)k, YRT_MS(200));
            if (rc == YEYE__PL_E_CLOSED || rc == YEYE__PL_E_IO) return YEYE__PL_E_CLOSED;
        }
        r->keepalive_at = now + (int64_t)r->timeout_s * 900000000LL;
    }
    yeye__pl_rtsp_rr(r, now, n->pkt, sizeof n->pkt);
    rc = yeye__pl_neon_frames(r, is_events, now, s);
    if (rc) return rc;
    if (ready[0]) {
        int got;
        if (r->in_n >= sizeof r->in) return YEYE__PL_E_BIG;
        got = yeye__pl_recv(r->ctl, r->in + r->in_n, sizeof r->in - r->in_n, 0);
        if (got == YEYE__PL_E_CLOSED || got == YEYE__PL_E_IO) return YEYE__PL_E_CLOSED;
        if (got > 0) {
            r->in_n += (size_t)got;
            rc = yeye__pl_neon_frames(r, is_events, now, s);
            if (rc) return rc;
        }
    }
    if (!r->tcp && ready[2]) {
        int got = yeye__pl_recv(r->rtcp, n->pkt, sizeof n->pkt, 0);
        if (got > 0) yeye__pl_neon_rtcp(r, n->pkt, (size_t)got, now);
    }
    if (!r->tcp && ready[1]) {
        int got;
        while ((got = yeye__pl_recv(r->rtp, n->pkt, sizeof n->pkt, 0)) > 0) {
            r->last_rx_ns = now;
            if (yeye__pl_neon_rtp(r, is_events, n->pkt, (size_t)got, s)) return 1;
        }
    }
    return 0;
}

/* One sample from gaze or eye events: 1 with *s and *t_read (host time the
 * bytes were in hand), 0 on timeout, or < 0: E_CLOSED (LOST), E_SILENT
 * (no gaze for silence_ns), E_BAD. */
YEYE__PL_FN int yeye__pl_neon_poll(yeye__pl_neon* n, int64_t timeout_ns, yeye__pl_sample* s, int64_t* t_read) {
    static const int none[6] = { 0, 0, 0, 0, 0, 0 };
    int64_t end = yrt_real_ns() + timeout_ns, quiet_rx = 0;
    int quiet = 0;   /* the clock said silent: the next look decides */
    for (;;) {
        yeye__pl_fd fds[6];
        int ready[6], nf = 0, w, rc;
        int64_t left;
        /* buffered bytes first */
        rc = yeye__pl_neon_drain(n, &n->gaze, 0, none, s);
        if (rc) { if (t_read) *t_read = yrt_now_ns(); return rc; }
        if (n->have_events) {
            rc = yeye__pl_neon_drain(n, &n->events, 1, none, s);
            if (rc) { if (t_read) *t_read = yrt_now_ns(); return rc; }
        }
        fds[nf++] = n->gaze.ctl;
        fds[nf++] = n->gaze.tcp ? n->gaze.ctl : n->gaze.rtp;
        fds[nf++] = n->gaze.tcp ? n->gaze.ctl : n->gaze.rtcp;
        if (n->have_events) {
            fds[nf++] = n->events.ctl;
            fds[nf++] = n->events.tcp ? n->events.ctl : n->events.rtp;
            fds[nf++] = n->events.tcp ? n->events.ctl : n->events.rtcp;
        }
        left = end - yrt_real_ns();
        if (left < 0 || quiet) left = 0;
        w = yeye__pl_wait(fds, nf, 1, left, ready);
        if (w < 0) return w;
        if (w > 0) {
            if (n->gaze.tcp) ready[1] = ready[2] = 0;
            rc = yeye__pl_neon_drain(n, &n->gaze, 0, ready, s);
            if (rc) { if (t_read) *t_read = yrt_now_ns(); return rc; }
            if (n->have_events) {
                if (n->events.tcp) ready[4] = ready[5] = 0;
                rc = yeye__pl_neon_drain(n, &n->events, 1, ready + 3, s);
                if (rc) { if (t_read) *t_read = yrt_now_ns(); return rc; }
            }
        }
        /* SILENT from a look after the clock read: no gaze came in the
         * look since. A reader stalled between a look and its clock read
         * called a sending phone silent (v0.12.1). The clock is read only
         * when a look brought no sample, as before */
        if (quiet && n->gaze.last_rx_ns == quiet_rx) return YEYE__PL_E_SILENT;
        quiet = 0;
        if (n->silence_ns > 0 && YEYE__PL_NOW() - n->gaze.last_rx_ns > n->silence_ns) {
            quiet = 1;
            quiet_rx = n->gaze.last_rx_ns;
            continue;
        }
        if (w == 0 && yrt_real_ns() >= end) return 0;
    }
}

/* POST path with an optional JSON body; the "result" object's key copied
 * into out when asked. Returns 0 or < 0 (E_PROTO for a non-200 answer). */
static int yeye__pl_neon_post(yeye__pl_neon* n, const char* path, const char* body, const char* key, char* out,
                              size_t cap, int64_t* iout, int64_t timeout_ns) {
    int status = 0;
    int k = yeye__pl_http_call(n->host, n->port, &n->http_fd, &n->http_at, "POST", path, body, n->http, sizeof n->http,
                               &status, timeout_ns);
    size_t vs, ve;
    if (k < 0) return k;
    if (status != 200) return YEYE__PL_E_PROTO;
    if (key && yeye__pl_js_get(n->http, (size_t)k, 0, "result", &vs, &ve) == 0 && n->http[vs] == '{') {
        size_t ks, ke;
        if (yeye__pl_js_get(n->http, (size_t)k, vs, key, &ks, &ke) == 0) {
            if (out) (void)yeye__pl_js_string(n->http, ks, ke, out, cap);
            if (iout) (void)yeye__pl_js_int(n->http, ks, ke, iout);
        }
    }
    return 0;
}

/* Start a recording (the id into id_out) or stop and save it. */
YEYE__PL_FN int yeye__pl_neon_record(yeye__pl_neon* n, int on, char* id_out, size_t cap, int64_t timeout_ns) {
    if (on) return yeye__pl_neon_post(n, "/api/recording:start", NULL, "id", id_out, cap, NULL, timeout_ns);
    return yeye__pl_neon_post(n, "/api/recording:stop_and_save", NULL, NULL, NULL, 0, NULL, timeout_ns);
}

/* An event with a phone Unix time (0: the phone's receipt time). The
 * phone's stamp comes back in *t_out when given. */
YEYE__PL_FN int yeye__pl_neon_event(yeye__pl_neon* n, const char* name, int64_t unix_ns, int64_t* t_out,
                                     int64_t timeout_ns) {
    char body[512];
    int k = yeye__pl_neon_event_json(body, sizeof body, name, unix_ns);
    if (k < 0) return k;
    return yeye__pl_neon_post(n, "/api/event", body, "timestamp", NULL, 0, t_out, timeout_ns);
}

/* ======================================================================= *
 *   PUPIL LABS NEON AND CORE: the backends on the wire formats above      *
 * ======================================================================= */

#define YEYE__PL_OPEN_NS YRT_S(2)   /* each step of a connect              */
#define YEYE__PL_REQ_NS  YRT_S(1)   /* a Pupil Remote request, an HTTP call */
#define YEYE__PL_PUPIL_NS YRT_MS(100) /* Core: a pupil diameter older than this
                                       * next to a gaze sample is not its own */

typedef struct yeye__plb {
    union { yeye__pl_neon n; yeye__pl_core c; } u;
    int        up;              /* connected                              */
    int        down;            /* the link failed: alive() says 0        */
    int        last_conn_rc;    /* the last failed connect's reason, logged once */
    int        recording;
    /* Neon's Time Echo request in flight; read() takes the reply, so a
     * probe never holds the reader for a Wi-Fi round trip */
    int        te_wait, te_have;
    uint64_t   te_tok;
    int64_t    te_t0, te_t1, te_dev;
    uint8_t    te_in[16];
    size_t     te_got;
    /* the newest BRACKET pair: a mark's device time before the fit maps */
    int        have_pair;
    int64_t    pair_dev, pair_t;
    /* Core: the newest 3D pupil diameter per slot (0 left, 1 right) */
    float      pmm[2];
    int64_t    pmm_t[2];
    /* Core: a command's answer, a calibration's progress */
    int        cmd_rc;
    char       cmd_reply[256];
    int        cal_phase, cal_what, cal_state, cal_result;
    int64_t    cal_deadline;
    char       cal_msg[128];
    /* items a device sample made beyond what read() had room for */
    yeye__item pend[2];
    int        pend_n;
    uint32_t   range_n;         /* samples dropped: a time outside +-2^62 */
} yeye__plb;

static int64_t yeye__unmap_info(const yrt_fit_info* fi, int64_t t);
static bool yeye__stopping(yeye_tracker* e);

/* The transports' cancel hook: yeye_close() during a connect. */
static int yeye__plb_cancel(void* u) { return yeye__stopping((yeye_tracker*)u) ? 1 : 0; }

typedef char yeye__pl_fits[sizeof(yeye__plb) <= YEYE_BACKEND_BYTES ? 1 : -1];

static yeye__plb* yeye__plb_of(yeye_tracker* e) { return (yeye__plb*)(void*)e->bmem.b; }
static int yeye__pl_neon_of(const yeye_tracker* e) { return e->d.backend == YEYE_BACKEND_PUPIL_NEON; }

static int yeye__plb_load(yeye_tracker* e) {
    memset(yeye__plb_of(e), 0, sizeof(yeye__plb));
    e->info.lib_path[0] = '\0';
    return YEYE_OK;
}

static void yeye__plb_close_link(yeye_tracker* e) {
    yeye__plb* b = yeye__plb_of(e);
    if (!b->up) return;
    if (yeye__pl_neon_of(e)) yeye__pl_neon_close(&b->u.n);
    else yeye__pl_core_close(&b->u.c);
    b->up = 0;
}

static void yeye__plb_unload(yeye_tracker* e) { yeye__plb_close_link(e); }

/* The device time of a ysp_rt time: the BRACKET map, else the newest pair
 * at slope 1. 0 when there is neither. */
static int yeye__plb_dev_of(yeye_tracker* e, int64_t t, int64_t* dev) {
    yeye__plb* b = yeye__plb_of(e);
    if (e->st.bracket.ready) { *dev = yeye__unmap_info(&e->st.bracket, t); return 1; }
    if (b->have_pair) { *dev = b->pair_dev + (t - b->pair_t); return 1; }
    return 0;
}

static const char* const yeye__pl_core_topics[] = {
    "gaze.", "pupil.", "fixations", "blinks", "notify.recording.", "notify.calibration.", "notify.validation.", NULL
};

static int yeye__plb_connect(yeye_tracker* e, yeye_info* info) {
    yeye__plb* b = yeye__plb_of(e);
    int64_t silence = e->d.silent_ns > 0 ? e->d.silent_ns : 0;
    int rc;
    yeye__plb_close_link(e);
    b->down = 0;
    b->recording = 0;
    b->te_wait = b->te_have = 0;
    b->te_got = 0;
    b->have_pair = 0;
    b->pend_n = 0;
    b->cal_phase = 0;
    b->pmm[0] = b->pmm[1] = NAN;
    if (yeye__pl_neon_of(e)) {
        yeye__pl_neon* n = &b->u.n;
        memset(n, 0, sizeof *n);
        n->silence_ns = silence;
        n->cancel = yeye__plb_cancel;
        n->cancel_u = e;
        rc = yeye__pl_neon_open(n, e->d.address, e->d.port, e->d.neon_tcp ? 1 : 0, 1, YEYE__PL_OPEN_NS);
        if (rc == 0 && n->events_rc < 0) yeye__text(e, yeye__now(e), "no eye events", yeye__pl_strerror(n->events_rc));
    } else {
        yeye__pl_core* c = &b->u.c;
        memset(c, 0, sizeof *c);
        c->silence_ns = silence;
        c->cancel = yeye__plb_cancel;
        c->cancel_u = e;
        rc = yeye__pl_core_open(c, e->d.address, e->d.port, yeye__pl_core_topics, YEYE__PL_OPEN_NS);
        if (rc == 0 && yeye__plb_cancel(e)) {
            yeye__pl_core_close(c);
            rc = YEYE__PL_E_CANCEL;
        }
        /* Capture records annotations only while Annotation_Capture runs */
        if (rc == 0 && yeye__pl_core_enable_annotations(c, YEYE__PL_REQ_NS) < 0) {
            yeye__pl_core_close(c);
            rc = YEYE__PL_E_PROTO;
        }
    }
    if (rc == YEYE__PL_E_CANCEL) return YEYE_ERR_TRACKER;   /* closing: nothing to report */
    if (rc < 0) {
        if (rc != b->last_conn_rc) yeye__text(e, yeye__now(e), "connect", yeye__pl_strerror(rc));
        b->last_conn_rc = rc;
        return rc == YEYE__PL_E_NOTREADY ? YEYE_ERR_STATE : YEYE_ERR_TRACKER;
    }
    b->last_conn_rc = 0;
    b->up = 1;
    info->kind = 0;
    info->eyes = (int)YIN_EYE_BOTH;
    info->rate_hz = 0;
    info->pupil_unit = YEYE_PUPIL_MM;
    info->dummy = false;
    info->lib_path[0] = '\0';
    if (yeye__pl_neon_of(e)) {
        const yeye__pl_neon_status* st = &b->u.n.st;
        snprintf(info->model, sizeof info->model, "Neon %.24s %.24s", st->module_serial[0] ? st->module_serial : "?",
                 st->device_name);
        snprintf(info->serial, sizeof info->serial, "%s", st->module_serial);
        if (st->serial_long) yeye__text(e, yeye__now(e), "serial", "the module serial is longer than 63 characters: not kept");
        snprintf(info->lib, sizeof info->lib, "ysp (HTTP, RTSP over %s, Time Echo%s)", e->d.neon_tcp ? "TCP" : "UDP",
                 b->u.n.events_rc < 0 ? "; no eye events" : "");
        info->units = YEYE_UNITS_SCENE_PX;
        info->scene_w = 1600;
        info->scene_h = 1200;
        info->calibration = false;
        b->recording = st->recording && strcmp(st->recording_action, "START") == 0;
    } else {
        snprintf(info->model, sizeof info->model, "Pupil Capture %.40s", b->u.c.version);
        info->serial[0] = '\0';   /* Pupil Remote reports no unit */
        snprintf(info->lib, sizeof info->lib, "ysp (ZMTP 3.0)");
        info->units = YEYE_UNITS_SCENE_NORM;
        info->scene_w = info->scene_h = 0;
        info->calibration = true;
    }
    return YEYE_OK;
}

static void yeye__plb_disconnect(yeye_tracker* e, int recording) {
    yeye__plb* b = yeye__plb_of(e);
    if (!b->up) return;
    if (recording && !b->down) {
        if (yeye__pl_neon_of(e)) (void)yeye__pl_neon_record(&b->u.n, 0, NULL, 0, YEYE__PL_REQ_NS);
        else (void)yeye__pl_core_record(&b->u.c, 0, NULL, YEYE__PL_REQ_NS);
    }
    yeye__plb_close_link(e);
}

static int yeye__plb_alive(yeye_tracker* e) {
    yeye__plb* b = yeye__plb_of(e);
    return b->up && !b->down;
}

/* The link failed: the reader sees it at its next alive(). */
static void yeye__plb_fail(yeye_tracker* e, int rc) {
    yeye__plb* b = yeye__plb_of(e);
    if (b->down) return;
    b->down = 1;
    yeye__text(e, yeye__now(e), "lost", yeye__pl_strerror(rc));
}

/* Neon: take Time Echo bytes that are there, without waiting. The reply's
 * t1 is when it was read, so the bracket is wider by up to one poll_ns
 * than the round trip; the fit keeps the least late pairs. */
static void yeye__plb_te_take(yeye_tracker* e) {
    yeye__plb* b = yeye__plb_of(e);
    yeye__pl_neon* n = &b->u.n;
    if (b->down || n->te == YEYE__PL_BADFD) return;
    for (;;) {
        int k = yeye__pl_recv(n->te, b->te_in + b->te_got, 16 - b->te_got, 0);
        uint64_t ms = 0;
        if (k == YEYE__PL_E_TIMEOUT) return;
        if (k < 0) { yeye__plb_fail(e, k); return; }
        b->te_got += (size_t)k;
        if (b->te_got < 16) continue;
        b->te_got = 0;
        /* a reply to a request given up on carries an older token */
        if (!b->te_wait || yeye__pl_te_reply(b->te_in, 16, b->te_tok, &ms) != 0) continue;
        if (ms >= (uint64_t)YEYE__PL_T_MAX / 1000000u) { b->te_wait = 0; continue; }
        b->te_t1 = yeye__now(e);
        b->te_dev = (int64_t)ms * 1000000;
        b->te_wait = 0;
        b->te_have = 1;
    }
}

static int yeye__plb_probe(yeye_tracker* e, int bracket, int64_t* dev_ns, int64_t* t0, int64_t* t1,
                          int64_t* sdk_dev_ns, int64_t* sdk_t, int64_t* sdk_w) {
    yeye__plb* b = yeye__plb_of(e);
    int bits = 0;
    (void)sdk_dev_ns; (void)sdk_t; (void)sdk_w;   /* no vendor estimate */
    if (!bracket || b->down) return 0;
    if (yeye__pl_neon_of(e)) {
        yeye__pl_neon* n = &b->u.n;
        uint8_t q[8];
        int rc;
        if (n->te == YEYE__PL_BADFD) return 0;
        yeye__plb_te_take(e);
        if (!b->te_have && b->te_wait) {
            if (yeye__now(e) - b->te_t0 <= e->d.max_width_ns) return 0;
            /* the clock was read after the take: a reply that came between
             * the two is not a timeout (v0.10.0) */
            yeye__plb_te_take(e);
            if (!b->te_have) {
                b->te_wait = 0;
                return YEYE__PROBE_TIMEOUT;
            }
        }
        if (b->te_have) {
            *dev_ns = b->te_dev;
            *t0 = b->te_t0;
            *t1 = b->te_t1;
            b->te_have = 0;
            bits |= YEYE__PROBE_BRACKET;
        }
        yeye__pl_te_request(q, ++b->te_tok);
        b->te_t0 = yeye__now(e);
        rc = yeye__pl_send_all(n->te, q, 8, YRT_MS(5));
        if (rc < 0) yeye__plb_fail(e, rc);
        else b->te_wait = 1;
    } else {
        double s = 0.0;
        int rc = yeye__pl_core_time(&b->u.c, e->d.max_width_ns, t0, dev_ns, &s, t1);
        if (rc == 0) bits |= YEYE__PROBE_BRACKET;
        else if (rc == YEYE__PL_E_TIMEOUT) {
            /* REQ allows no second request before the reply: a new socket */
            if (yeye__pl_core_req_reopen(&b->u.c, YEYE__PL_REQ_NS) < 0) yeye__plb_fail(e, YEYE__PL_E_TIMEOUT);
            return YEYE__PROBE_TIMEOUT;
        } else {
            yeye__plb_fail(e, rc);
            return 0;
        }
    }
    if (bits & YEYE__PROBE_BRACKET) {
        /* the device read its clock somewhere in [t0, t1]: the midpoint
         * halves the worst error of one wide pair (the fit anchors at t1,
         * but of its least late pairs, so the offset is small there) */
        b->have_pair = 1;
        b->pair_dev = *dev_ns;
        b->pair_t = *t0 + (*t1 - *t0) / 2;
    }
    return bits;
}

static void yeye__plb_item_event(yeye__item* it, uint32_t control, int type, int64_t dev_ns, float x, float y,
                                float value, uint16_t evflags) {
    memset(it, 0, sizeof *it);
    it->kind = YEYE__ITEM_EVENT;
    it->control = control;
    it->type = type;
    it->eye = (int)YIN_EYE_BOTH;
    it->dev_ns = dev_ns;
    it->x = x;
    it->y = y;
    it->value = value;
    it->evflags = evflags;
}

static void yeye__plb_item_sample(yeye__item* it, int64_t dev_ns) {
    int k;
    memset(it, 0, sizeof *it);
    it->kind = YEYE__ITEM_SAMPLE;
    it->dev_ns = dev_ns;
    for (k = 0; k < 2; k++) it->s.x[k] = it->s.y[k] = it->s.pupil[k] = it->s.q[k] = NAN;
    it->s.ppd_x = it->s.ppd_y = NAN;
}

/* Core notifications the backend acts on: recording, calibration. */
static void yeye__plb_core_note(yeye_tracker* e, const yeye__pl_sample* s) {
    yeye__plb* b = yeye__plb_of(e);
    const char* t = s->text;
    size_t n = s->text_len;
    if (yeye__pl_eq(t, n, "recording.started")) b->recording = 1;
    else if (yeye__pl_eq(t, n, "recording.stopped")) b->recording = 0;
    if (!b->cal_phase) return;
    if (b->cal_what == YEYE_CAL_CALIBRATE) {
        /* the gazer announces its fit after the choreography stopped */
        if (yeye__pl_eq(t, n, "calibration.started")) b->cal_state = YEYE_CAL_SETUP;
        else if (yeye__pl_eq(t, n, "calibration.successful")) {
            b->cal_state = YEYE_CAL_DONE;
            b->cal_result = 0;
            snprintf(b->cal_msg, sizeof b->cal_msg, "calibration.successful");
        } else if (yeye__pl_eq(t, n, "calibration.failed")) {
            b->cal_state = YEYE_CAL_FAILED;
            b->cal_result = -1;
            yeye__pl_copy(b->cal_msg, sizeof b->cal_msg, s->text2 ? s->text2 : "calibration.failed",
                          s->text2 ? s->text2_len : 18u);
        }
    } else {
        /* Capture announces no validation result; its accuracy goes to
         * Capture's log */
        if (yeye__pl_eq(t, n, "validation.started")) b->cal_state = YEYE_CAL_SETUP;
        else if (yeye__pl_eq(t, n, "validation.stopped")) {
            b->cal_state = YEYE_CAL_DONE;
            b->cal_result = 0;
            snprintf(b->cal_msg, sizeof b->cal_msg, "validation.stopped");
        } else if (yeye__pl_eq(t, n, "validation.failed")) {
            b->cal_state = YEYE_CAL_FAILED;
            b->cal_result = -1;
            snprintf(b->cal_msg, sizeof b->cal_msg, "validation.failed");
        }
    }
}

/* One decoded datum into 0, 1 or 2 items. */
static int yeye__plb_items(yeye_tracker* e, const yeye__pl_sample* s, yeye__item* out) {
    yeye__plb* b = yeye__plb_of(e);
    int k;
    if (yeye__pl_neon_of(e)) {
        switch (s->kind) {
        case YEYE__PL_K_GAZE:
            yeye__plb_item_sample(out, s->t_ns);
            out->tracked = YEYE_LEFT | YEYE_RIGHT;
            if (!(s->flags & YEYE__PL_F_WORN)) return 1;   /* PROXIMITY 0 for both */
            for (k = 0; k < 2; k++) {
                /* one binocular point in both slots, unless the format has
                 * only the two monocular ones */
                out->s.x[k] = (s->flags & YEYE__PL_F_NOBINO) ? s->mono[2 * k] : s->x;
                out->s.y[k] = (s->flags & YEYE__PL_F_NOBINO) ? s->mono[2 * k + 1] : s->y;
                if (s->flags & YEYE__PL_F_PUPIL_MM) out->s.pupil[k] = s->pupil_mm[k];
            }
            out->s.flags = YEYE_LEFT | YEYE_RIGHT;
            return 1;
        case YEYE__PL_K_FIX_ONSET:
            yeye__plb_item_event(out, YIN_EYE_FIXATION, YIN_PRESS, s->t_ns, NAN, NAN, 0.0f, 0);
            return 1;
        case YEYE__PL_K_SAC_ONSET:
            yeye__plb_item_event(out, YIN_EYE_SACCADE, YIN_PRESS, s->t_ns, NAN, NAN, 0.0f, 0);
            return 1;
        case YEYE__PL_K_FIXATION:
            yeye__plb_item_event(out, YIN_EYE_FIXATION, YIN_RELEASE, s->end_ns, s->ev[4], s->ev[5], 0.0f, 0);
            return 1;
        case YEYE__PL_K_SACCADE: {
            /* the peak velocity in deg/s: Neon's px/s scaled by the
             * saccade's own degrees per pixel */
            float v = s->ev[6] > 0.0f && s->ev[7] == s->ev[7] ? s->ev[9] * s->ev[7] / s->ev[6] : 0.0f;
            if (v != v) v = 0.0f;
            yeye__plb_item_event(out, YIN_EYE_SACCADE, YIN_RELEASE, s->end_ns, s->ev[2], s->ev[3], v, 0);
            return 1;
        }
        case YEYE__PL_K_BLINK:
            yeye__plb_item_event(&out[0], YIN_EYE_BLINK, YIN_PRESS, s->t_ns, NAN, NAN, 0.0f, 0);
            yeye__plb_item_event(&out[1], YIN_EYE_BLINK, YIN_RELEASE, s->end_ns, NAN, NAN, 0.0f, 0);
            return 2;
        default:
            return 0;
        }
    }
    switch (s->kind) {
    case YEYE__PL_K_GAZE: {
        /* eye0 films the right eye: gaze.*.0. is the right slot */
        int lo = s->eye == YEYE__PL_EYE_RIGHT ? 1 : 0, hi = s->eye == YEYE__PL_EYE_LEFT ? 0 : 1;
        yeye__plb_item_sample(out, s->t_ns);
        for (k = lo; k <= hi; k++) {
            int64_t age = s->t_ns - b->pmm_t[k];
            uint16_t mine = (uint16_t)(k == 0 ? YEYE_LEFT : YEYE_RIGHT);
            if (!(s->flags & YEYE__PL_F_XY)) continue;
            out->s.x[k] = s->x;
            out->s.y[k] = s->y;
            out->s.q[k] = (s->flags & YEYE__PL_F_CONF) ? s->conf : NAN;
            if (age < 0) age = -age;
            if (age <= YEYE__PL_PUPIL_NS) out->s.pupil[k] = b->pmm[k];
            out->s.flags = (uint16_t)(out->s.flags | mine);
            /* only the eyes this datum covers: Capture's monocular gaze
             * between binocular ones is not a lost eye */
            out->tracked |= mine;
        }
        return 1;
    }
    case YEYE__PL_K_PUPIL:
        if (s->flags & YEYE__PL_F_PUPIL_MM) {
            k = s->eye == YEYE__PL_EYE_LEFT ? 0 : 1;
            b->pmm[k] = s->pupil_mm[k];
            b->pmm_t[k] = s->t_ns;
        }
        return 0;
    case YEYE__PL_K_FIX_ONSET:
        yeye__plb_item_event(out, YIN_EYE_FIXATION, YIN_PRESS, s->t_ns, s->x, s->y, 0.0f, YEYE_EV_ONLINE);
        return 1;
    case YEYE__PL_K_FIXATION:
        yeye__plb_item_event(out, YIN_EYE_FIXATION, YIN_RELEASE, s->end_ns, s->x, s->y, 0.0f, YEYE_EV_ONLINE);
        return 1;
    case YEYE__PL_K_BLINK_ONSET:
        yeye__plb_item_event(out, YIN_EYE_BLINK, YIN_PRESS, s->t_ns, NAN, NAN, 0.0f, YEYE_EV_ONLINE);
        return 1;
    case YEYE__PL_K_BLINK_OFFSET:
        yeye__plb_item_event(out, YIN_EYE_BLINK, YIN_RELEASE, s->t_ns, NAN, NAN, 0.0f, YEYE_EV_ONLINE);
        return 1;
    case YEYE__PL_K_NOTE:
        yeye__plb_core_note(e, s);
        return 0;
    default:
        return 0;
    }
}

/* A decoded datum into items, unless a time is outside +-2^62: the
 * decoders bound their own times, but an RTP time is a report's time plus
 * up to 2^31 ticks, so it can pass 2^62. */
static int yeye__plb_take(yeye_tracker* e, const yeye__pl_sample* s, yeye__item* out) {
    yeye__plb* b = yeye__plb_of(e);
    if (!yeye__pl_t_ok(s->t_ns) || !yeye__pl_t_ok(s->end_ns)) {
        if (!b->range_n++) yeye__text(e, yeye__now(e), "dropped", "device time out of range");
        return 0;
    }
    return yeye__plb_items(e, s, out);
}

static int yeye__plb_read(yeye_tracker* e, yeye__item* out, int cap) {
    yeye__plb* b = yeye__plb_of(e);
    int n = 0;
    while (b->pend_n > 0 && n < cap) {
        out[n++] = b->pend[0];
        b->pend[0] = b->pend[1];
        b->pend_n--;
    }
    if (b->down || !b->up) return n;
    if (yeye__pl_neon_of(e)) yeye__plb_te_take(e);
    while (n < cap && !b->down) {
        yeye__pl_sample s;
        yeye__item tmp[2];
        int64_t tr = 0;
        int rc = yeye__pl_neon_of(e) ? yeye__pl_neon_poll(&b->u.n, 0, &s, &tr) : yeye__pl_core_poll(&b->u.c, 0, &s, &tr);
        int k, m;
        if (rc == 0) break;
        if (rc < 0) { yeye__plb_fail(e, rc); break; }
        e->st.items++;
        m = yeye__plb_take(e, &s, tmp);
        for (k = 0; k < m; k++) {
            if (n < cap) out[n++] = tmp[k];
            else b->pend[b->pend_n++] = tmp[k];
        }
    }
    return n;
}

static int yeye__plb_record(yeye_tracker* e, int on) {
    yeye__plb* b = yeye__plb_of(e);
    int rc;
    if (b->down) return YEYE_ERR_STATE;
    if (yeye__pl_neon_of(e)) {
        char id[64];
        id[0] = '\0';
        rc = yeye__pl_neon_record(&b->u.n, on, id, sizeof id, YEYE__PL_REQ_NS);
        if (rc == 0 && id[0]) yeye__text(e, yeye__now(e), "recording", id);
    } else {
        rc = yeye__pl_core_record(&b->u.c, on, NULL, YEYE__PL_REQ_NS);
        if (rc == YEYE__PL_E_TIMEOUT && yeye__pl_core_req_reopen(&b->u.c, YEYE__PL_REQ_NS) < 0)
            yeye__plb_fail(e, rc);
    }
    if (rc < 0) return rc == YEYE__PL_E_TIMEOUT ? YEYE_ERR_TIMEOUT : YEYE_ERR_TRACKER;
    b->recording = on;
    return YEYE_OK;
}

static int yeye__plb_record_poll(yeye_tracker* e) { return yeye__plb_of(e)->recording ? 1 : 0; }

/* The device time travels with the mark, so no delay is sent: Neon's event
 * carries the phone's Unix ns, Core's annotation its pupil time. */
static int yeye__plb_message(yeye_tracker* e, const char* text, int64_t t_ns, int64_t late_ns, int64_t* dev_io,
                             uint32_t* flags, int32_t* sent_ms) {
    yeye__plb* b = yeye__plb_of(e);
    int64_t dev = 0;
    int have = yeye__plb_dev_of(e, t_ns, &dev), rc;
    (void)late_ns;
    *sent_ms = 0;
    if (b->down) return YEYE_ERR_STATE;
    if (yeye__pl_neon_of(e)) {
        int64_t t_out = 0;
        rc = yeye__pl_neon_event(&b->u.n, text, have ? dev : 0, &t_out, YEYE__PL_REQ_NS);
    } else {
        if (!have) return YEYE_ERR_STATE;
        rc = yeye__pl_core_annotate(&b->u.c, text, (double)dev / 1e9, 0.0, -1, YEYE__PL_REQ_NS);
    }
    if (rc < 0) return YEYE_ERR_TRACKER;
    if (have) { *flags |= YEYE_MARK_DEVTIME; *dev_io = dev; }
    return YEYE_OK;
}

/* Core: a Pupil Remote command, answered within the call. */
static int yeye__plb_command(yeye_tracker* e, const char* text) {
    yeye__plb* b = yeye__plb_of(e);
    int rc;
    b->cmd_reply[0] = '\0';
    rc = yeye__pl_core_request(&b->u.c, text, NULL, 0, b->cmd_reply, sizeof b->cmd_reply, YEYE__PL_REQ_NS, NULL, NULL);
    if (rc == YEYE__PL_E_TIMEOUT) {
        if (yeye__pl_core_req_reopen(&b->u.c, YEYE__PL_REQ_NS) < 0) yeye__plb_fail(e, rc);
        b->cmd_rc = YEYE_ERR_TIMEOUT;
    } else if (rc < 0) {
        b->cmd_rc = YEYE_ERR_TRACKER;
    } else {
        /* pupil_remote.py's refusals */
        b->cmd_rc = strcmp(b->cmd_reply, "Unknown command.") == 0 || strstr(b->cmd_reply, "cannot be converted") ? YEYE_ERR_TRACKER
                                                                                                                 : YEYE_OK;
    }
    return YEYE_OK;
}

/* Core: a notification, topic "notify.<subject>" as Msg_Dispatcher.notify
 * makes it; answered within the call. Capture forwards any multipart
 * request and answers "Message forwarded." (pupil_remote_controller.py). */
static int yeye__plb_notify(yeye_tracker* e, const char* subject, const uint8_t* payload, size_t n) {
    yeye__plb* b = yeye__plb_of(e);
    char topic[8 + YEYE_PUPIL_CORE_SUBJECT_MAX];
    int rc;
    if (yeye__join(topic, sizeof topic, "notify.", subject, "") < 0) return YEYE_ERR_ARG;
    b->cmd_reply[0] = '\0';
    rc = yeye__pl_core_request(&b->u.c, topic, payload, n, b->cmd_reply, sizeof b->cmd_reply, YEYE__PL_REQ_NS, NULL,
                               NULL);
    if (rc == YEYE__PL_E_TIMEOUT) {
        if (yeye__pl_core_req_reopen(&b->u.c, YEYE__PL_REQ_NS) < 0) yeye__plb_fail(e, rc);
        b->cmd_rc = YEYE_ERR_TIMEOUT;
    } else {
        b->cmd_rc = rc >= 0 && strcmp(b->cmd_reply, "Message forwarded.") == 0 ? YEYE_OK : YEYE_ERR_TRACKER;
    }
    return YEYE_OK;
}

static int yeye__plb_command_poll(yeye_tracker* e, char* reply, size_t cap) {
    yeye__plb* b = yeye__plb_of(e);
    yeye__cut(reply, cap, b->cmd_reply);
    return b->cmd_rc;
}

/* Core: Capture runs its own calibration (its own targets, on its own
 * screen); this starts and stops it and reports the result. */
static int yeye__plb_cal(yeye_tracker* e, int op, int arg, float x, float y) {
    yeye__plb* b = yeye__plb_of(e);
    uint8_t m[96];
    char subject[48], topic[64], r[64];
    int k, rc;
    (void)x; (void)y;
    if (op == YEYE__CAL_ACCEPT || op == YEYE__CAL_KEY) return YEYE_ERR_NA;
    if (op == YEYE__CAL_START && arg == YEYE_CAL_DRIFT) return YEYE_ERR_NA;
    if (op == YEYE__CAL_START) b->cal_what = arg;
    snprintf(subject, sizeof subject, "%s.%s", b->cal_what == YEYE_CAL_VALIDATE ? "validation" : "calibration",
             op == YEYE__CAL_START ? "should_start" : "should_stop");
    snprintf(topic, sizeof topic, "notify.%s", subject);
    k = yeye__pl_core_notify(m, sizeof m, subject);
    if (k < 0) return YEYE_ERR_ARG;
    rc = yeye__pl_core_request(&b->u.c, topic, m, (size_t)k, r, sizeof r, YEYE__PL_REQ_NS, NULL, NULL);
    if (rc == YEYE__PL_E_TIMEOUT && yeye__pl_core_req_reopen(&b->u.c, YEYE__PL_REQ_NS) < 0) yeye__plb_fail(e, rc);
    if (op != YEYE__CAL_START) { b->cal_phase = 0; return rc < 0 ? YEYE_ERR_TRACKER : YEYE_OK; }
    if (rc < 0) return YEYE_ERR_TRACKER;
    b->cal_phase = 1;
    b->cal_state = YEYE_CAL_STARTING;
    b->cal_result = 0;
    b->cal_msg[0] = '\0';
    b->cal_deadline = yeye__now(e) + YRT_S(3);
    return YEYE_OK;
}

static int yeye__plb_cal_poll(yeye_tracker* e, yeye_cal* c) {
    yeye__plb* b = yeye__plb_of(e);
    if (!b->cal_phase) return YEYE_OK;
    c->visible = false;
    if (b->cal_state == YEYE_CAL_STARTING && yeye__now(e) >= b->cal_deadline) {
        b->cal_state = YEYE_CAL_FAILED;
        b->cal_result = -1;
        snprintf(b->cal_msg, sizeof b->cal_msg, "Capture did not start the procedure (is a choreography plugin on?)");
    }
    c->state = b->cal_state;
    if (b->cal_state == YEYE_CAL_DONE || b->cal_state == YEYE_CAL_FAILED) {
        c->result = b->cal_result;
        snprintf(c->message, sizeof c->message, "%s", b->cal_msg);
        c->err_mean = c->err_max = NAN;
        b->cal_phase = 0;
    }
    return YEYE_OK;
}

static const yeye__backend yeye__pupil_neon = {
    "pupil_neon", 1000000, YRT_MS(20), yeye__plb_load, yeye__plb_unload, yeye__plb_connect, yeye__plb_disconnect,
    yeye__plb_alive, yeye__plb_probe, yeye__plb_read, yeye__plb_record, yeye__plb_record_poll, yeye__plb_message,
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
static const yeye__backend yeye__pupil_core = {
    "pupil_core", 0, YRT_MS(5), yeye__plb_load, yeye__plb_unload, yeye__plb_connect, yeye__plb_disconnect,
    yeye__plb_alive, yeye__plb_probe, yeye__plb_read, yeye__plb_record, yeye__plb_record_poll, yeye__plb_message,
    yeye__plb_command, yeye__plb_command_poll, NULL, yeye__plb_cal, yeye__plb_cal_poll, NULL, NULL, NULL, NULL, NULL,
    yeye__plb_notify, NULL
};

/* ======================================================================= *
 *   MOUSE: an emulated tracker driven by a fed position (docs/eye.md)     *
 * ======================================================================= */

#define YEYE__MB_FEEDS   1024u           /* feeds between two reader steps   */
#define YEYE__MB_PEND    4096u           /* sample periods waiting for their time */
#define YEYE__MB_HIST    256u            /* the detector's window, samples   */
#define YEYE__MB_RAW     256u            /* samples a target's gaze comes from */
#define YEYE__MB_CAL_NS  YRT_MS(100)     /* a target's gaze: the last 100 ms  */
#define YEYE__MB_PUPIL   4.0f            /* mm, every valid sample           */
#define YEYE__MB_NONE  0                 /* detector states                  */
#define YEYE__MB_FIX   1
#define YEYE__MB_SACC  2
#define YEYE__MB_BLINK 3
#define YEYE__MBC_NONE   0               /* calibration phases               */
#define YEYE__MBC_RUN    1
#define YEYE__MBC_END    2
#define YEYE__MBC_RESULT 3

typedef struct yeye__mb_feed { int64_t t; float x, y; uint32_t flags, pad_; } yeye__mb_feed;
/* a feed the reader took, keyed by the first sample it shows in */
typedef struct yeye__mb_pend { uint64_t k; float x, y; uint32_t flags, pad_; } yeye__mb_pend;

typedef struct yeye__mb {
    /* the shared ring: feeders put at the head one at a time, under
     * e->feed_claim; the reader, or the connect helper while the reader
     * waits, takes from the tail */
    volatile uint32_t head;
    uint32_t          pad0_;
    int64_t           last_t;           /* the newest feed's time, under the claim */
    unsigned char     pad1_[48];
    volatile uint32_t tail;
    unsigned char     pad2_[60];
    volatile uint32_t refused;          /* feeds a full ring refused        */
    unsigned char     pad3_[60];
    yeye__mb_feed     ring[YEYE__MB_FEEDS];
    /* the reader's from here on. Feeds taken but not yet due: one per
     * sample period, so a latency's worth of feeds at any rate fits */
    yeye__mb_pend     pend[YEYE__MB_PEND];
    uint32_t          ph, pn;           /* the oldest; the count            */
    yeye_mouse_desc   k;                /* the knobs, defaults filled       */
    int               ev_eye;           /* YIN_EYE_* of the events          */
    int               nwin;             /* the velocity window, samples     */
    float             thr_px_s;         /* the saccade threshold, px/s      */
    int64_t           t_open;           /* the device clock's reference     */
    /* the generator */
    int               up, recording, closing, sent;
    int64_t           t_up;             /* the connect: samples before it see no eye */
    int64_t           dev_first;        /* sample k is at dev_first + k / rate */
    uint64_t          k_next;
    int64_t           dev_sent;         /* the newest sample's device time  */
    yeye__mb_pend     held;             /* the newest feed at or before a sample */
    int               have_held;
    uint64_t          rng, crng;        /* the samples' noise; a target measurement's */
    uint32_t          refused_logged;
    int64_t           next_refused_rec;
    /* the detector: on the noise-free position */
    int               ds;
    uint32_t          run_n, hi;        /* valid samples in this run; history index */
    float             hx[YEYE__MB_HIST], hy[YEYE__MB_HIST];
    int64_t           last_dev, blink_last;
    float             last_x, last_y, peak;
    double            sum_x, sum_y;
    uint32_t          sum_n;
    /* the raw gaze of the newest samples sent, for the calibration */
    int64_t           rh[YEYE__MB_RAW]; /* host times                       */
    float             rx[YEYE__MB_RAW], ry[YEYE__MB_RAW];
    uint8_t           rok[YEYE__MB_RAW];
    uint32_t          rn;
    /* the calibration */
    int               cal_phase, cal_what, cal_n, cal_idx, cal_shown;
    float             tx[9], ty[9], mx[9], my[9];
    int               mok[9];      /* the samples a target's gaze took   */
    int64_t           mt[9];       /* each target's accept: its window's end */
    float             corr_x, corr_y, new_x, new_y;
} yeye__mb;

typedef char yeye__mb_fits[sizeof(yeye__mb) <= YEYE_BACKEND_BYTES ? 1 : -1];

static yeye__mb* yeye__mb_of(yeye_tracker* e) { return (yeye__mb*)(void*)e->bmem.b; }

/* The device clock: ysp_rt plus the offset, running drift_ppm fast. */
static int64_t yeye__mb_dev(const yeye__mb* b, int64_t t) {
    return t + b->k.clock_offset_ns + (int64_t)llround((double)(t - b->t_open) * b->k.drift_ppm * 1e-6);
}
static int64_t yeye__mb_host(const yeye__mb* b, int64_t dev) {
    double u = (double)(dev - b->k.clock_offset_ns - b->t_open) / (1.0 + b->k.drift_ppm * 1e-6);
    return b->t_open + (int64_t)llround(u);
}
static int64_t yeye__mb_devk(const yeye__mb* b, uint64_t k) {
    return b->dev_first + (int64_t)((k * 1000000000ull) / (uint64_t)b->k.rate_hz);
}
static int64_t yeye__mb_hostk(const yeye__mb* b, uint64_t k) { return yeye__mb_host(b, yeye__mb_devk(b, k)); }

/* The first sample at or after host time t, and not one already sent. */
static uint64_t yeye__mb_kof(const yeye__mb* b, int64_t t) {
    double u = (double)(yeye__mb_dev(b, t) - b->dev_first) * b->k.rate_hz * 1e-9;
    uint64_t k = u <= (double)b->k_next ? b->k_next : (uint64_t)ceil(u);
    /* the estimate is off by the clocks' rounding: a step either way */
    while (k > b->k_next && yeye__mb_hostk(b, k - 1u) >= t) k--;
    while (yeye__mb_hostk(b, k) < t) k++;
    return k;
}

static uint64_t yeye__mb_next(uint64_t* s) {   /* splitmix64 */
    uint64_t z = (*s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static double yeye__mb_unit(uint64_t* s) { return (double)(yeye__mb_next(s) >> 11) * (1.0 / 9007199254740992.0); }
/* Two independent normal deviates (Box-Muller). */
static void yeye__mb_gauss(uint64_t* s, float* g0, float* g1) {
    double u = 1.0 - yeye__mb_unit(s), v = yeye__mb_unit(s), r = sqrt(-2.0 * log(u));
    *g0 = (float)(r * cos(6.283185307179586 * v));
    *g1 = (float)(r * sin(6.283185307179586 * v));
}

static int yeye__mb_load(yeye_tracker* e) {
    yeye__mb* b = yeye__mb_of(e);
    yeye_mouse_desc k;
    memset(b, 0, sizeof *b);
    if (e->d.mouse) k = *e->d.mouse;
    else memset(&k, 0, sizeof k);
#define YEYE__MB_BAD(...) do { snprintf(e->err, sizeof e->err, "ysp_eye: desc.mouse: " __VA_ARGS__); return YEYE_ERR_ARG; } while (0)
    if (k.rate_hz == 0) k.rate_hz = 1000;
    if (k.rate_hz < 1 || k.rate_hz > 2000) YEYE__MB_BAD("rate_hz: 1 to 2000 (0: 1000)");
    if (k.eyes == 0) k.eyes = YEYE_LEFT | YEYE_RIGHT;
    if (k.eyes & ~(uint32_t)(YEYE_LEFT | YEYE_RIGHT)) YEYE__MB_BAD("eyes: YEYE_LEFT, YEYE_RIGHT or both (0)");
    if (k.ppd == 0.0f) k.ppd = 36.0f;
    if (!(k.ppd > 0.0f && k.ppd <= 10000.0f)) YEYE__MB_BAD("ppd: above 0, at most 10000 (0: 36)");
    if (!(k.noise_px >= 0.0f && k.noise_px <= 10000.0f)) YEYE__MB_BAD("noise_px: 0 to 10000");
    if (!(k.offset_x >= -1e5f && k.offset_x <= 1e5f && k.offset_y >= -1e5f && k.offset_y <= 1e5f))
        YEYE__MB_BAD("offset_x, offset_y: -1e5 to 1e5 px");
    if (!(k.dropout >= 0.0f && k.dropout <= 1.0f)) YEYE__MB_BAD("dropout: 0 to 1");
    /* 1 s at 2 kHz: 2000 sample periods wait, half of YEYE__MB_PEND */
    if (k.latency_ns < 0 || k.latency_ns > YRT_S(1)) YEYE__MB_BAD("latency_ns: 0 to 1 s");
    if (k.clock_offset_ns < -((int64_t)1 << 61) || k.clock_offset_ns > ((int64_t)1 << 61))
        YEYE__MB_BAD("clock_offset_ns: within +-2^61");
    if (!(k.drift_ppm >= -1000.0 && k.drift_ppm <= 1000.0)) YEYE__MB_BAD("drift_ppm: -1000 to 1000");
    if (k.sacc_deg_s == 0.0f) k.sacc_deg_s = 30.0f;
    if (!(k.sacc_deg_s > 0.0f && k.sacc_deg_s <= 100000.0f)) YEYE__MB_BAD("sacc_deg_s: above 0 (0: 30)");
    if (k.vel_window_ns == 0) k.vel_window_ns = YRT_MS(20);
    if (k.vel_window_ns < 0 || k.vel_window_ns > YRT_MS(100)) YEYE__MB_BAD("vel_window_ns: up to 100 ms (0: 20 ms)");
#undef YEYE__MB_BAD
    b->k = k;
    e->d.mouse = &b->k;   /* the caller's struct need not outlive the open */
    b->ev_eye = k.eyes == (YEYE_LEFT | YEYE_RIGHT) ? (int)YIN_EYE_BOTH : k.eyes == YEYE_LEFT ? (int)YIN_EYE_LEFT
                                                                                             : (int)YIN_EYE_RIGHT;
    b->nwin = (int)((k.vel_window_ns * k.rate_hz + 500000000) / 1000000000);
    if (b->nwin < 1) b->nwin = 1;
    if (b->nwin > (int)YEYE__MB_HIST - 1) b->nwin = (int)YEYE__MB_HIST - 1;
    b->thr_px_s = k.sacc_deg_s * k.ppd;
    b->t_open = yeye__now(e);
    b->rng = k.seed ? k.seed : 0x5EED5EED5EED5EEDull;
    /* its own stream: a measurement leaves the samples' noise as the seed made it */
    b->crng = b->rng ^ 0xC2B2AE3D27D4EB4Full;
    e->info.lib_path[0] = '\0';
    return YEYE_OK;
}

static void yeye__mb_unload(yeye_tracker* e) {
    int i;
    yeye__mb_of(e)->up = 0;
    /* a feed that saw the gate open holds the claim until it is done with
     * bmem: once the claim is had here, no feed can touch bmem again */
    yeye__st(&e->feed_gate, 0u);
    for (i = 0; yeye__xchg(&e->feed_claim, 1) != 0; i++)
        if (i >= 64) yeye__nap(YRT_US(50));
    (void)yeye__xchg(&e->feed_claim, 0);
}

/* The connect helper's: the feed ring's consumer while the reader waits. */
static int yeye__mb_connect(yeye_tracker* e, yeye_info* info) {
    yeye__mb* b = yeye__mb_of(e);
    int64_t now = yeye__now(e);
    uint32_t head = yeye__ld(&b->head), tail = b->tail;
    b->up = 1;
    b->recording = 0;
    /* the first samples are due at once: a recording started at the
     * connect sees samples, not silence, through the latency */
    b->t_up = now;
    b->dev_first = yeye__mb_dev(b, now - b->k.latency_ns);
    /* a reconnect soon after the last sample: one period after it */
    if (b->sent && b->dev_first < b->dev_sent + 1000000000 / b->k.rate_hz)
        b->dev_first = b->dev_sent + 1000000000 / b->k.rate_hz;
    b->k_next = 0;
    /* the old grid's feeds: the newest is the position from now on */
    if (b->pn > 0) {
        b->held = b->pend[(b->ph + b->pn - 1u) % YEYE__MB_PEND];
        b->have_held = 1;
        b->ph += b->pn;
        b->pn = 0;
    }
    while (tail != head) {
        const yeye__mb_feed* f = &b->ring[tail % YEYE__MB_FEEDS];
        b->held.x = f->x;
        b->held.y = f->y;
        b->held.flags = f->flags;
        b->have_held = 1;
        tail++;
    }
    yeye__st(&b->tail, tail);
    b->closing = 1;
    b->rn = 0;
    b->cal_phase = YEYE__MBC_NONE;
    info->kind = 0;
    info->eyes = b->ev_eye;
    info->rate_hz = b->k.rate_hz;
    info->units = YEYE_UNITS_SCREEN_PX;
    info->pupil_unit = YEYE_PUPIL_MM;
    info->calibration = e->d.screen_w > 0 && e->d.screen_h > 0;
    info->dummy = false;
    info->scene_w = info->scene_h = 0;
    info->lib_path[0] = '\0';
    snprintf(info->model, sizeof info->model, "mouse emulation, %d Hz", b->k.rate_hz);
    snprintf(info->lib, sizeof info->lib, "ysp");
    return YEYE_OK;
}

static void yeye__mb_disconnect(yeye_tracker* e, int recording) {
    yeye__mb* b = yeye__mb_of(e);
    (void)recording;
    b->up = 0;
    b->recording = 0;
}

static int yeye__mb_alive(yeye_tracker* e) { return yeye__mb_of(e)->up; }

/* The device's clock read at once: a bracket as wide as two clock reads. */
static int yeye__mb_probe(yeye_tracker* e, int bracket, int64_t* dev_ns, int64_t* t0, int64_t* t1,
                          int64_t* sdk_dev_ns, int64_t* sdk_t, int64_t* sdk_w) {
    yeye__mb* b = yeye__mb_of(e);
    (void)sdk_dev_ns; (void)sdk_t; (void)sdk_w;
    if (!bracket) return 0;
    *t0 = yeye__now(e);
    *t1 = yeye__now(e);
    *dev_ns = yeye__mb_dev(b, *t1);
    return YEYE__PROBE_BRACKET;
}

static void yeye__mb_event(yeye__mb* b, yeye__item* it, uint32_t control, int type, int64_t dev, float x, float y,
                           float value) {
    memset(it, 0, sizeof *it);
    it->kind = YEYE__ITEM_EVENT;
    it->control = control;
    it->type = type;
    it->eye = b->ev_eye;
    it->dev_ns = dev;
    it->x = x;
    it->y = y;
    it->value = value;
}

/* The detector (I-VT) for sample dev, at the eye's noise-free position
 * (x, y) when valid. Ends and starts events in out; their count (at most
 * 2). An event starts at its first sample and ends at its last. */
static int yeye__mb_detect(yeye__mb* b, int64_t dev, int valid, int blink, float x, float y, yeye__item* out) {
    int n = 0;
    if (!valid) {
        if (b->ds == YEYE__MB_FIX)
            yeye__mb_event(b, &out[n++], YIN_EYE_FIXATION, YIN_RELEASE, b->last_dev, (float)(b->sum_x / b->sum_n),
                           (float)(b->sum_y / b->sum_n), YEYE__MB_PUPIL);
        else if (b->ds == YEYE__MB_SACC)
            yeye__mb_event(b, &out[n++], YIN_EYE_SACCADE, YIN_RELEASE, b->last_dev, b->last_x, b->last_y,
                           b->peak / b->k.ppd);
        if (blink) {
            if (b->ds != YEYE__MB_BLINK) yeye__mb_event(b, &out[n++], YIN_EYE_BLINK, YIN_PRESS, dev, NAN, NAN, 0.0f);
            b->ds = YEYE__MB_BLINK;
            b->blink_last = dev;
        } else {
            if (b->ds == YEYE__MB_BLINK)
                yeye__mb_event(b, &out[n++], YIN_EYE_BLINK, YIN_RELEASE, b->blink_last, NAN, NAN, 0.0f);
            b->ds = YEYE__MB_NONE;
        }
        b->run_n = 0;
        return n;
    }
    if (b->ds == YEYE__MB_BLINK) {
        yeye__mb_event(b, &out[n++], YIN_EYE_BLINK, YIN_RELEASE, b->blink_last, NAN, NAN, 0.0f);
        b->ds = YEYE__MB_NONE;
    }
    b->hi = (b->hi + 1u) % YEYE__MB_HIST;
    b->hx[b->hi] = x;
    b->hy[b->hi] = y;
    b->run_n++;
    {
        /* the velocity over the window, or over the run when it is shorter */
        uint32_t j = b->run_n - 1u < (uint32_t)b->nwin ? b->run_n - 1u : (uint32_t)b->nwin;
        float v = 0.0f;
        if (j > 0) {
            uint32_t o = (b->hi + YEYE__MB_HIST - j) % YEYE__MB_HIST;
            float dx = x - b->hx[o], dy = y - b->hy[o];
            v = (float)(sqrt((double)dx * dx + (double)dy * dy) * b->k.rate_hz / j);
        }
        if (v >= b->thr_px_s) {
            if (b->ds == YEYE__MB_FIX)
                yeye__mb_event(b, &out[n++], YIN_EYE_FIXATION, YIN_RELEASE, b->last_dev, (float)(b->sum_x / b->sum_n),
                               (float)(b->sum_y / b->sum_n), YEYE__MB_PUPIL);
            if (b->ds != YEYE__MB_SACC) {
                /* it starts where the eye was before its first sample */
                float sx = b->run_n > 1 ? b->last_x : x, sy = b->run_n > 1 ? b->last_y : y;
                yeye__mb_event(b, &out[n++], YIN_EYE_SACCADE, YIN_PRESS, dev, sx, sy, 0.0f);
                b->ds = YEYE__MB_SACC;
                b->peak = v;
            } else if (v > b->peak) {
                b->peak = v;
            }
        } else {
            if (b->ds == YEYE__MB_SACC)
                yeye__mb_event(b, &out[n++], YIN_EYE_SACCADE, YIN_RELEASE, b->last_dev, b->last_x, b->last_y,
                               b->peak / b->k.ppd);
            if (b->ds != YEYE__MB_FIX) {
                yeye__mb_event(b, &out[n++], YIN_EYE_FIXATION, YIN_PRESS, dev, x, y, YEYE__MB_PUPIL);
                b->ds = YEYE__MB_FIX;
                b->sum_x = b->sum_y = 0.0;
                b->sum_n = 0;
            }
            b->sum_x += x;
            b->sum_y += y;
            b->sum_n++;
        }
    }
    b->last_dev = dev;
    b->last_x = x;
    b->last_y = y;
    return n;
}

/* Takes the shared ring's feeds into the pending ones. Feeds in one sample
 * period collapse to the newest, as the hold rule would show them: the
 * pending feeds span the latency in sample periods, not in feeds. Stops
 * when they span YEYE__MB_PEND periods; the rest wait in the ring. */
static void yeye__mb_drain(yeye__mb* b) {
    uint32_t head = yeye__ld(&b->head), tail = b->tail;
    while (tail != head) {
        const yeye__mb_feed* f = &b->ring[tail % YEYE__MB_FEEDS];
        uint64_t k = yeye__mb_kof(b, f->t);
        yeye__mb_pend* p;
        if (b->pn > 0 && b->pend[(b->ph + b->pn - 1u) % YEYE__MB_PEND].k == k)
            p = &b->pend[(b->ph + b->pn - 1u) % YEYE__MB_PEND];
        else if (b->pn < YEYE__MB_PEND)
            p = &b->pend[(b->ph + b->pn++) % YEYE__MB_PEND];
        else
            break;
        p->k = k;
        p->x = f->x;
        p->y = f->y;
        p->flags = f->flags;
        tail++;
    }
    yeye__st(&b->tail, tail);
}

/* Every sample whose time is latency_ns past, each from the newest feed at
 * or before its time (held, not interpolated), with its events. */
static int yeye__mb_read(yeye_tracker* e, yeye__item* out, int cap) {
    yeye__mb* b = yeye__mb_of(e);
    int64_t now = yeye__now(e), due = now - b->k.latency_ns;
    uint32_t refused;
    int n = 0;
    if (!b->up) return 0;
    if (b->closing) {
        /* a reconnect: events open at the disconnect end at their last sample */
        if (cap < 2) return 0;
        n = yeye__mb_detect(b, 0, 0, 0, 0.0f, 0.0f, out);
        b->closing = 0;
    }
    while (n + 3 <= cap) {
        int64_t dev = yeye__mb_devk(b, b->k_next), h = yeye__mb_host(b, dev);
        yeye__item* it;
        int seen, valid, blink, k;
        float px, py, rsx = 0.0f, rsy = 0.0f;
        int rk = 0;
        yeye__mb_drain(b);
        if (h > due) break;
        while (b->pn > 0 && b->pend[b->ph % YEYE__MB_PEND].k <= b->k_next) {
            b->held = b->pend[b->ph % YEYE__MB_PEND];
            b->have_held = 1;
            b->ph++;
            b->pn--;
        }
        seen = b->have_held && h >= b->t_up && !(b->held.flags & (YEYE_FEED_BLINK | YEYE_FEED_LOST));
        blink = b->have_held && h >= b->t_up && (b->held.flags & YEYE_FEED_BLINK) && !(b->held.flags & YEYE_FEED_LOST);
        valid = seen;
        px = b->held.x + b->k.offset_x;   /* before the calibration's correction */
        py = b->held.y + b->k.offset_y;
        it = &out[n++];
        memset(it, 0, sizeof *it);
        it->kind = YEYE__ITEM_SAMPLE;
        it->dev_ns = dev;
        it->tracked = b->k.eyes;
        it->s.ppd_x = it->s.ppd_y = b->k.ppd;
        it->s.q[0] = it->s.q[1] = NAN;
        if (valid && b->k.dropout > 0.0f && yeye__mb_unit(&b->rng) < (double)b->k.dropout) valid = 0;
        for (k = 0; k < 2; k++) {
            uint16_t mine = (uint16_t)(k == 0 ? YEYE_LEFT : YEYE_RIGHT);
            it->s.x[k] = it->s.y[k] = it->s.pupil[k] = NAN;
            if (valid && (b->k.eyes & mine)) {
                float gx = 0.0f, gy = 0.0f;
                if (b->k.noise_px > 0.0f) yeye__mb_gauss(&b->rng, &gx, &gy);
                gx = px + gx * b->k.noise_px;
                gy = py + gy * b->k.noise_px;
                rsx += gx;
                rsy += gy;
                rk++;
                it->s.x[k] = gx - b->corr_x;
                it->s.y[k] = gy - b->corr_y;
                it->s.pupil[k] = YEYE__MB_PUPIL;
                it->s.flags = (uint16_t)(it->s.flags | mine);
            }
        }
        /* the raw gaze, for a target's measurement */
        {
            uint32_t r = b->rn++ % YEYE__MB_RAW;
            b->rh[r] = h;
            b->rok[r] = (uint8_t)(rk > 0);
            b->rx[r] = rk ? rsx / (float)rk : 0.0f;
            b->ry[r] = rk ? rsy / (float)rk : 0.0f;
        }
        /* the detector sees the eye, not the noise or the dropout */
        n += yeye__mb_detect(b, dev, seen, blink, px - b->corr_x, py - b->corr_y, &out[n]);
        b->dev_sent = dev;
        b->sent = 1;
        b->k_next++;
        e->st.items++;
    }
    refused = yeye__ld(&b->refused);
    if (refused != b->refused_logged && now >= b->next_refused_rec) {
        char m[64];
        snprintf(m, sizeof m, "%u feeds refused: the ring was full", (unsigned)refused);
        yeye__text(e, now, "feed", m);
        b->refused_logged = refused;
        b->next_refused_rec = now + YRT_S(1);
    }
    return n;
}

static int yeye__mb_record(yeye_tracker* e, int on) {
    yeye__mb_of(e)->recording = on;
    return YEYE_OK;
}

static int yeye__mb_record_poll(yeye_tracker* e) { return yeye__mb_of(e)->recording ? 1 : 0; }

/* The device's own time of the mark goes in the MARK record. */
static int yeye__mb_message(yeye_tracker* e, const char* text, int64_t t_ns, int64_t late_ns, int64_t* dev,
                            uint32_t* flags, int32_t* sent_ms) {
    (void)text; (void)late_ns;
    *dev = yeye__mb_dev(yeye__mb_of(e), t_ns);
    *flags |= YEYE_MARK_DEVTIME;
    *sent_ms = 0;
    return YEYE_OK;
}

/* A program written for a tracker that takes commands runs: logged, not
 * acted on. */
static int yeye__mb_command(yeye_tracker* e, const char* text) {
    (void)e; (void)text;
    return YEYE_OK;
}

static int yeye__mb_notify(yeye_tracker* e, const char* subject, const uint8_t* payload, size_t n) {
    (void)e; (void)subject; (void)payload; (void)n;
    return YEYE_OK;
}

static int yeye__mb_command_poll(yeye_tracker* e, char* reply, size_t cap) {
    (void)e;
    yeye__cut(reply, cap, "ignored by the mouse emulation");
    return YEYE_OK;
}

/* The mean raw gaze of the samples in the 100 ms up to now: those sent,
 * then those latency_ns has not yet let out, from the feeds as their
 * samples will show them (offset, noise and dropout; the noise from its
 * own stream). A late sample says where the eye was, and the eye was on
 * the target at the accept. 0 when none is valid. */
static int yeye__mb_measure(yeye__mb* b, int64_t a, float* x, float* y) {
    int64_t from = a - YEYE__MB_CAL_NS;
    uint32_t i, n = b->rn < YEYE__MB_RAW ? b->rn : YEYE__MB_RAW, m = 0, j = 0;
    double sx = 0.0, sy = 0.0;
    for (i = 0; i < n; i++) {
        uint32_t r = (b->rn - 1u - i) % YEYE__MB_RAW;
        if (b->rh[r] < from) break;
        if (!b->rok[r]) continue;
        sx += b->rx[r];
        sy += b->ry[r];
        m++;
    }
    if (b->up) {
        yeye__mb_pend hold = b->held;
        int have = b->have_held;
        uint64_t k;
        yeye__mb_drain(b);
        for (k = yeye__mb_kof(b, from);; k++) {
            int64_t h = yeye__mb_hostk(b, k);
            float rsx = 0.0f, rsy = 0.0f;
            int rk = 0, q;
            if (h > a) break;
            while (j < b->pn && b->pend[(b->ph + j) % YEYE__MB_PEND].k <= k) {
                hold = b->pend[(b->ph + j) % YEYE__MB_PEND];
                have = 1;
                j++;
            }
            if (!have || h < b->t_up || (hold.flags & (YEYE_FEED_BLINK | YEYE_FEED_LOST))) continue;
            if (b->k.dropout > 0.0f && yeye__mb_unit(&b->crng) < (double)b->k.dropout) continue;
            for (q = 0; q < 2; q++) {
                float g0 = 0.0f, g1 = 0.0f;
                if (!(b->k.eyes & (q ? YEYE_RIGHT : YEYE_LEFT))) continue;
                if (b->k.noise_px > 0.0f) yeye__mb_gauss(&b->crng, &g0, &g1);
                rsx += hold.x + b->k.offset_x + g0 * b->k.noise_px;
                rsy += hold.y + b->k.offset_y + g1 * b->k.noise_px;
                rk++;
            }
            sx += rsx / (float)rk;
            sy += rsy / (float)rk;
            m++;
        }
    }
    if (m == 0) return 0;
    *x = (float)(sx / m);
    *y = (float)(sy / m);
    return (int)m;
}

static int yeye__mb_cal(yeye_tracker* e, int op, int arg, float x, float y) {
    yeye__mb* b = yeye__mb_of(e);
    switch (op) {
    case YEYE__CAL_START:
        if (arg == YEYE_CAL_DRIFT) {
            if (!(x >= -1e7f && x <= 1e7f && y >= -1e7f && y <= 1e7f)) return YEYE_ERR_ARG;
            b->cal_n = 1;
            b->tx[0] = x;
            b->ty[0] = y;
        } else {
            /* nine targets on the middle 88 % by 83 % of the display:
             * the center, top, bottom, left, right, then the corners */
            static const signed char gx[9] = { 0, 0, 0, -1, 1, -1, 1, -1, 1 }, gy[9] = { 0, -1, 1, 0, 0, -1, -1, 1, 1 };
            int i;
            float w = (float)e->d.screen_w, h = (float)e->d.screen_h;
            if (e->d.screen_w <= 0 || e->d.screen_h <= 0) return YEYE_ERR_NA;
            b->cal_n = 9;
            for (i = 0; i < 9; i++) {
                b->tx[i] = (float)lroundf(w * (0.5f + 0.44f * gx[i]));
                b->ty[i] = (float)lroundf(h * (0.5f + 0.415f * gy[i]));
            }
        }
        b->cal_what = arg;
        b->cal_idx = 0;
        b->cal_shown = -1;
        b->cal_phase = YEYE__MBC_RUN;
        return YEYE_OK;
    case YEYE__CAL_ACCEPT:
        if (b->cal_phase == YEYE__MBC_RUN) {
            b->mt[b->cal_idx] = yeye__now(e);
            b->mok[b->cal_idx] = yeye__mb_measure(b, b->mt[b->cal_idx], &b->mx[b->cal_idx], &b->my[b->cal_idx]);
            if (++b->cal_idx >= b->cal_n) b->cal_phase = YEYE__MBC_END;
            return YEYE_OK;
        }
        if (b->cal_phase == YEYE__MBC_RESULT) {
            /* the result kept: a calibration's or a drift check's correction
             * from now on; a validation changes nothing */
            if (b->cal_what != YEYE_CAL_VALIDATE) {
                b->corr_x = b->new_x;
                b->corr_y = b->new_y;
            }
            b->cal_phase = YEYE__MBC_NONE;
            return YEYE_OK;
        }
        return YEYE_ERR_STATE;
    case YEYE__CAL_KEY:
        return YEYE_ERR_NA;
    default:   /* STOP: nothing applied */
        b->cal_phase = YEYE__MBC_NONE;
        return YEYE_OK;
    }
}

static int yeye__mb_cal_poll(yeye_tracker* e, yeye_cal* c) {
    yeye__mb* b = yeye__mb_of(e);
    double se = 0.0, emax = 0.0;
    int i;
    if (b->cal_phase == YEYE__MBC_RUN) {
        c->state = YEYE_CAL_TARGET;
        c->visible = true;
        if (b->cal_shown != b->cal_idx) {
            float x = b->tx[b->cal_idx], y = b->ty[b->cal_idx];
            yeye__map_point(e, YIN_EYE_BOTH, &x, &y);
            c->x = x;
            c->y = y;
            c->target_seq++;
            b->cal_shown = b->cal_idx;
        }
        return YEYE_OK;
    }
    if (b->cal_phase != YEYE__MBC_END) return YEYE_OK;
    c->visible = false;
    for (i = 0; i < b->cal_n; i++) {
        if (!b->mok[i]) {
            c->state = YEYE_CAL_FAILED;
            c->result = -1;
            snprintf(c->message, sizeof c->message, "mouse: no valid gaze at target %d (%.0f, %.0f)", i + 1, b->tx[i],
                     b->ty[i]);
            b->cal_phase = YEYE__MBC_NONE;
            return YEYE_OK;
        }
    }
    /* a calibration's correction is the mean of raw minus target, and its
     * errors what remains; a validation's or a drift check's errors are
     * under the correction in use */
    b->new_x = b->new_y = 0.0f;
    if (b->cal_what == YEYE_CAL_CALIBRATE) {
        double ox = 0.0, oy = 0.0;
        for (i = 0; i < b->cal_n; i++) { ox += b->mx[i] - b->tx[i]; oy += b->my[i] - b->ty[i]; }
        b->new_x = (float)(ox / b->cal_n);
        b->new_y = (float)(oy / b->cal_n);
    } else if (b->cal_what == YEYE_CAL_DRIFT) {
        b->new_x = b->mx[0] - b->tx[0];
        b->new_y = b->my[0] - b->ty[0];
    }
    for (i = 0; i < b->cal_n; i++) {
        float cx = b->cal_what == YEYE_CAL_CALIBRATE ? b->new_x : b->corr_x;
        float cy = b->cal_what == YEYE_CAL_CALIBRATE ? b->new_y : b->corr_y;
        double dx = b->mx[i] - cx - b->tx[i], dy = b->my[i] - cy - b->ty[i], d = sqrt(dx * dx + dy * dy) / b->k.ppd;
        se += d;
        if (d > emax) emax = d;
    }
    c->err_mean = (float)(se / b->cal_n);
    c->err_max = b->cal_what == YEYE_CAL_DRIFT ? NAN : (float)emax;
    /* poor: this backend's own rule, 1 degree mean or 1.5 maximum */
    c->result = c->err_mean >= 1.0f || (b->cal_what != YEYE_CAL_DRIFT && c->err_max >= 1.5f) ? 1 : 0;
    if (b->cal_what == YEYE_CAL_DRIFT)
        snprintf(c->message, sizeof c->message, "mouse: drift check OFFSET %.2f deg. %.1f,%.1f pix.", c->err_mean,
                 b->new_x - b->corr_x, b->new_y - b->corr_y);
    else
        snprintf(c->message, sizeof c->message, "mouse: %s HV9 ERROR %.2f avg. %.2f max OFFSET %.1f,%.1f pix.",
                 b->cal_what == YEYE_CAL_CALIBRATE ? "calibration" : "validation", c->err_mean, c->err_max,
                 b->cal_what == YEYE_CAL_CALIBRATE ? b->new_x : b->corr_x,
                 b->cal_what == YEYE_CAL_CALIBRATE ? b->new_y : b->corr_y);
    c->state = YEYE_CAL_RESULT;
    b->cal_phase = YEYE__MBC_RESULT;
    return YEYE_OK;
}

/* The caller accepts each target, so the onset moves nothing: the record
 * only. */
static uint32_t yeye__mb_cal_shown(yeye_tracker* e, uint32_t seq, int64_t onset) {
    (void)e; (void)seq; (void)onset;
    return 0u;
}

/* A target's window: the 100 ms up to its accept; a target never accepted
 * (stopped) has none. Target seq is index seq - 1: the procedure counts
 * from 1, one per index. */
static int yeye__mb_cal_target(yeye_tracker* e, uint32_t seq, int64_t* w0, int64_t* w1, uint32_t* frames) {
    yeye__mb* b = yeye__mb_of(e);
    int k = (int)seq - 1;
    if (k < 0 || k >= b->cal_idx || k >= 9) return YEYE_OK;
    *w0 = b->mt[k] - YEYE__MB_CAL_NS;
    *w1 = b->mt[k];
    *frames = (uint32_t)b->mok[k];
    return YEYE_OK;
}

YEYE_API int yeye_mouse_feed(yeye_tracker* e, float x, float y, int64_t t_ns, uint32_t flags) {
    yeye__mb* b;
    uint32_t head, gate;
    int64_t now, t;
    int i, rc = YEYE_OK;
    if (!e) return YEYE_ERR_STATE;
    /* the claim is held for a few stores: a second feeder tries briefly,
     * then gives up rather than wait for a preempted one */
    for (i = 0; yeye__xchg(&e->feed_claim, 1) != 0; i++)
        if (i >= 64) return YEYE_ERR_BUSY;
    /* nothing of the instance is read before this: under the claim, a
     * close waits for this feed, and the core sets 1 only for an open
     * MOUSE instance */
    gate = yeye__ld(&e->feed_gate);
    if (gate != 1u) rc = gate == 0u ? YEYE_ERR_STATE : YEYE_ERR_NA;
    else if (t_ns < 0 || (flags & ~(uint32_t)(YEYE_FEED_BLINK | YEYE_FEED_LOST))) rc = YEYE_ERR_ARG;
    /* a position only matters when the eyes are seen */
    else if (!(flags & (YEYE_FEED_BLINK | YEYE_FEED_LOST)) && !(x >= -1e7f && x <= 1e7f && y >= -1e7f && y <= 1e7f))
        rc = YEYE_ERR_ARG;
    if (rc != YEYE_OK) {
        (void)yeye__xchg(&e->feed_claim, 0);
        return rc;
    }
    if (!(x >= -1e7f && x <= 1e7f)) x = 0.0f;
    if (!(y >= -1e7f && y <= 1e7f)) y = 0.0f;
    b = yeye__mb_of(e);
    head = b->head;
    if (head - yeye__ld(&b->tail) >= YEYE__MB_FEEDS) {
        yeye__st(&b->refused, b->refused + 1u);
        (void)yeye__xchg(&e->feed_claim, 0);
        return YEYE_ERR_FULL;
    }
    /* a time ahead of now would hold back every feed after it; one before
     * the previous feed's would reorder the ring */
    now = yeye__now(e);
    t = t_ns > 0 && t_ns < now ? t_ns : now;
    if (t < b->last_t) t = b->last_t;
    b->last_t = t;
    b->ring[head % YEYE__MB_FEEDS].t = t;
    b->ring[head % YEYE__MB_FEEDS].x = x;
    b->ring[head % YEYE__MB_FEEDS].y = y;
    b->ring[head % YEYE__MB_FEEDS].flags = flags;
    yeye__st(&b->head, head + 1u);
    (void)yeye__xchg(&e->feed_claim, 0);
    return YEYE_OK;
}

static const yeye__backend yeye__mouse = {
    "mouse", 0, YRT_MS(1), yeye__mb_load, yeye__mb_unload, yeye__mb_connect, yeye__mb_disconnect, yeye__mb_alive,
    yeye__mb_probe, yeye__mb_read, yeye__mb_record, yeye__mb_record_poll, yeye__mb_message, yeye__mb_command,
    yeye__mb_command_poll, NULL, yeye__mb_cal, yeye__mb_cal_poll, yeye__mb_cal_shown, yeye__mb_cal_target, NULL, NULL,
    NULL, yeye__mb_notify, NULL
};

/* ======================================================================= *
 *   WEBCAM: saccade.js's pipeline, natively (docs/eye.md, "The webcam     *
 *   backend"). This part: the eye strip and the ridge, pure C.            *
 * ======================================================================= */

#if defined(__GNUC__)
#define YEYE__CAM_FN static __attribute__((unused))
#else
#define YEYE__CAM_FN static
#endif

/* The strip and CLAHE are bit-exact with OpenCV only when each float
 * operation rounds to float on its own: a fused multiply-add (GCC's default
 * -ffp-contract=fast in GNU modes on an FMA target, clang's on) moves an
 * output level now and then. MSVC's /fp:precise does not fuse. */
#if defined(__clang__)
#define YEYE__CAM_NOFMA
#define YEYE__CAM_NOFMA_BODY _Pragma("clang fp contract(off)")
#elif defined(__GNUC__)
#define YEYE__CAM_NOFMA __attribute__((optimize("fp-contract=off")))
#define YEYE__CAM_NOFMA_BODY
#else
#define YEYE__CAM_NOFMA
#define YEYE__CAM_NOFMA_BODY
#endif

#define YEYE__CAM_EW    144                  /* the model's strip       */
#define YEYE__CAM_EH    36
#define YEYE__CAM_STRIP (YEYE__CAM_EW * YEYE__CAM_EH)
#define YEYE__CAM_NLM   478                  /* MediaPipe's landmarks   */
#define YEYE__CAM_CLAHE_MAXW 160             /* CLAHE's scratch bounds  */
#define YEYE__CAM_CLAHE_MAXH 48

typedef struct yeye__cam_box { int left, top, right, bottom; } yeye__cam_box;

/* --- frames: the formats yeye_cam_feed takes ------------------------------------- */

/* A frame as the strip and the warps read it: bytes per pixel and where in a
 * pixel red, green and blue are. */
typedef struct yeye__cam_img {
    const uint8_t* p;
    int w, h, pitch, bpp, r, g, b;
} yeye__cam_img;

#define YEYE__CAM_PI 3.14159265358979323846

/* OpenCV's cvRound: to the nearest, half to even (crop.ts's cvRound). */
static int yeye__cam_round(double v) {
    double f = floor(v), d = v - f;
    if (d > 0.5) return (int)f + 1;
    if (d < 0.5) return (int)f;
    return fmod(f, 2.0) == 0.0 ? (int)f : (int)f + 1;
}

static uint8_t yeye__cam_sat8(double v) {
    int r = yeye__cam_round(v);
    return (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
}

/* A landmark coordinate times the frame size as crop.ts's Math.trunc does:
 * double arithmetic, toward zero. 0 when the value is not finite or far out
 * of any frame (a crop then fails). */
static int yeye__cam_trunc(double v, int* out) {
    if (!(v > -1e8 && v < 1e8)) return 0;
    *out = (int)v;
    return 1;
}

/* crop.ts's cropBBox on landmarks normalized to the frame (x, y pairs, 478
 * of them). 1 with the box clamped to the frame, 0 when it is empty. */
YEYE__CAM_FN int yeye__cam_bbox(const float* lm, int W, int H, yeye__cam_box* b) {
    const double pad = 0.01;
    int l, r, t, bo;
    double top = lm[2 * 27 + 1] < lm[2 * 257 + 1] ? lm[2 * 27 + 1] : lm[2 * 257 + 1];
    double bot = lm[2 * 23 + 1] > lm[2 * 253 + 1] ? lm[2 * 23 + 1] : lm[2 * 253 + 1];
    if (!yeye__cam_trunc(((double)lm[2 * 226] - pad) * W, &l) || !yeye__cam_trunc(((double)lm[2 * 446] + pad) * W, &r) ||
        !yeye__cam_trunc((top - pad) * H, &t) || !yeye__cam_trunc((bot + pad) * H, &bo))
        return 0;
    if (r - l <= 0 || bo - t <= 0) return 0;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > W) r = W;
    if (bo > H) bo = H;
    if (r - l <= 0 || bo - t <= 0) return 0;
    b->left = l; b->top = t; b->right = r; b->bottom = bo;
    return 1;
}

/* BT.601 gray of one RGB pixel, OpenCV's fixed point (cvtColor's coefficients
 * 0.299, 0.587, 0.114 in 15 bits). */
static uint8_t yeye__cam_gray(unsigned r, unsigned g, unsigned b) {
    return (uint8_t)((r * 9798u + g * 19235u + b * 3735u + 16384u) >> 15);
}

/* The box of a frame as gray, row after row. */
YEYE__CAM_FN void yeye__cam_gray_box(const yeye__cam_img* im, const yeye__cam_box* b, uint8_t* out) {
    int x, y, cw = b->right - b->left, bpp = im->bpp;
    for (y = b->top; y < b->bottom; y++) {
        const uint8_t* p = im->p + (size_t)y * (size_t)im->pitch + (size_t)b->left * (size_t)bpp;
        for (x = 0; x < cw; x++, p += bpp) *out++ = yeye__cam_gray(p[im->r], p[im->g], p[im->b]);
    }
}

/* OpenCV's INTER_LINEAR coefficients (crop.ts's computeLinearCoeffs): the
 * source position in double, kept as float, weights in 11 bits. */
YEYE__CAM_NOFMA static void yeye__cam_lin_coeffs(int ssize, int dsize, int* ofs, int* alpha, int clamp_edge) {
    YEYE__CAM_NOFMA_BODY
    double scale = (double)ssize / (double)dsize;
    int d;
    for (d = 0; d < dsize; d++) {
        float f = (float)(((double)d + 0.5) * scale - 0.5);
        int s = (int)floorf(f);
        int a0, a1;
        f = f - (float)s;
        if (clamp_edge) {
            if (s < 0) { s = 0; f = 0.0f; }
            if (s >= ssize - 1) { s = ssize - 1; f = 0.0f; }
        }
        ofs[d] = s;
        a0 = yeye__cam_round((double)((1.0f - f) * 2048.0f));
        a1 = yeye__cam_round((double)(f * 2048.0f));
        alpha[2 * d] = a0 < -32768 ? -32768 : a0 > 32767 ? 32767 : a0;
        alpha[2 * d + 1] = a1 < -32768 ? -32768 : a1 > 32767 ? 32767 : a1;
    }
}

static void yeye__cam_hrow(const uint8_t* src, int sw, int srow, const int* xofs, const int* xalpha, int32_t* dst) {
    const uint8_t* s = src + (size_t)srow * (size_t)sw;
    int d;
    for (d = 0; d < YEYE__CAM_EW; d++) {
        int sx = xofs[d];
        dst[d] = sx + 1 < sw ? (int32_t)s[sx] * xalpha[2 * d] + (int32_t)s[sx + 1] * xalpha[2 * d + 1] : (int32_t)s[sx] * 2048;
    }
}

/* OpenCV's cv::resize INTER_LINEAR of 8-bit gray to 144 x 36, bit-exact
 * (crop.ts's resizeBilinearCv; OpenCV's fixed-point path). sw, sh >= 1. */
YEYE__CAM_FN void yeye__cam_resize(const uint8_t* src, int sw, int sh, uint8_t* out) {
    int xofs[YEYE__CAM_EW], xalpha[2 * YEYE__CAM_EW], yofs[YEYE__CAM_EH], yalpha[2 * YEYE__CAM_EH];
    int32_t rows[2][YEYE__CAM_EW];
    int32_t *row0 = rows[0], *row1 = rows[1];
    int c0 = -1, c1 = -1, dy, x;
    yeye__cam_lin_coeffs(sw, YEYE__CAM_EW, xofs, xalpha, 1);
    yeye__cam_lin_coeffs(sh, YEYE__CAM_EH, yofs, yalpha, 0);
    for (dy = 0; dy < YEYE__CAM_EH; dy++) {
        int raw = yofs[dy];
        int sy0 = raw < 0 ? 0 : raw > sh - 1 ? sh - 1 : raw;
        int sy1 = raw + 1 < 0 ? 0 : raw + 1 > sh - 1 ? sh - 1 : raw + 1;
        int b0 = yalpha[2 * dy], b1 = yalpha[2 * dy + 1];
        uint8_t* o = out + dy * YEYE__CAM_EW;
        /* the rows already made are used again, as OpenCV does */
        if (c1 == sy0 && c0 != sy0) {
            int32_t* t = row0; int tc = c0;
            row0 = row1; row1 = t; c0 = c1; c1 = tc;
        }
        if (c0 != sy0) { yeye__cam_hrow(src, sw, sy0, xofs, xalpha, row0); c0 = sy0; }
        if (c1 != sy1) { yeye__cam_hrow(src, sw, sy1, xofs, xalpha, row1); c1 = sy1; }
        for (x = 0; x < YEYE__CAM_EW; x++)
            o[x] = (uint8_t)((((b0 * (row0[x] >> 4)) >> 16) + ((b1 * (row1[x] >> 4)) >> 16) + 2) >> 2);
    }
}

static int yeye__cam_reflect101(int i, int n) {
    int p = 2 * n - 2;
    if (n == 1) return 0;
    i = ((i % p) + p) % p;
    return i < n ? i : p - i;
}

typedef struct yeye__cam_clahe_mem {
    uint8_t lut[64 * 256];
    uint8_t padded[(YEYE__CAM_CLAHE_MAXW + 8) * (YEYE__CAM_CLAHE_MAXH + 8)];
    int     ind1[YEYE__CAM_CLAHE_MAXW], ind2[YEYE__CAM_CLAHE_MAXW];
    float   xa[YEYE__CAM_CLAHE_MAXW], xa1[YEYE__CAM_CLAHE_MAXW];
} yeye__cam_clahe_mem;

/* OpenCV's CLAHE with clip 2 and 8 x 8 tiles, bit for bit (crop.ts's clahe,
 * which says why each step is as it is: an image that does not divide into
 * 8 x 8 tiles is padded by 8 - w % 8 and 8 - h % 8, by 8 where one of them
 * divides, BORDER_REFLECT_101). w <= 160, h <= 48. 0, or -1 for a size out
 * of those bounds. */
YEYE__CAM_NOFMA YEYE__CAM_FN int yeye__cam_clahe(const uint8_t* src, int w, int h, uint8_t* out, yeye__cam_clahe_mem* m) {
    YEYE__CAM_NOFMA_BODY
    enum { TX = 8, TY = 8 };
    int padded = (w % TX) != 0 || (h % TY) != 0;
    int pw = padded ? w + (TX - w % TX) : w, ph = padded ? h + (TY - h % TY) : h;
    int tw = pw / TX, th = ph / TY, tile_total = tw * th, clip_limit, x, y, tx, ty, i;
    float lut_scale, inv_tw, inv_th;
    const uint8_t* lsrc;
    int lw;
    if (w < 1 || h < 1 || w > YEYE__CAM_CLAHE_MAXW || h > YEYE__CAM_CLAHE_MAXH) return -1;
    lut_scale = (float)(255.0 / tile_total); /* crop.ts rounds the double quotient */
    clip_limit = (int)(2.0 * tile_total / 256.0);
    if (clip_limit < 1) clip_limit = 1;
    inv_tw = (float)(1.0 / tw);
    for (x = 0; x < w; x++) {
        float txf = (float)x * inv_tw - 0.5f;
        int t1 = (int)floorf(txf), t2 = t1 + 1;
        m->xa[x] = txf - (float)t1;
        m->xa1[x] = 1.0f - m->xa[x];
        if (t1 < 0) t1 = 0;
        if (t2 > TX - 1) t2 = TX - 1;
        m->ind1[x] = t1 * 256;
        m->ind2[x] = t2 * 256;
    }
    if (padded) {
        for (y = 0; y < ph; y++) {
            int sy = y < h ? y : yeye__cam_reflect101(y, h);
            for (x = 0; x < pw; x++) m->padded[y * pw + x] = src[sy * w + (x < w ? x : yeye__cam_reflect101(x, w))];
        }
        lsrc = m->padded;
        lw = pw;
    } else {
        lsrc = src;
        lw = w;
    }
    for (ty = 0; ty < TY; ty++) {
        for (tx = 0; tx < TX; tx++) {
            int hist[256], clipped = 0, batch, residual, sum = 0;
            uint8_t* lut = m->lut + (ty * TX + tx) * 256;
            memset(hist, 0, sizeof hist);
            for (y = 0; y < th; y++) {
                const uint8_t* p = lsrc + (ty * th + y) * lw + tx * tw;
                for (x = 0; x < tw; x++) hist[p[x]]++;
            }
            for (i = 0; i < 256; i++)
                if (hist[i] > clip_limit) { clipped += hist[i] - clip_limit; hist[i] = clip_limit; }
            batch = clipped / 256;
            residual = clipped - batch * 256;
            for (i = 0; i < 256; i++) hist[i] += batch;
            if (residual != 0) {
                int step = 256 / residual;
                if (step < 1) step = 1;
                for (i = 0; i < 256 && residual > 0; i += step, residual--) hist[i]++;
            }
            for (i = 0; i < 256; i++) {
                sum += hist[i];
                lut[i] = yeye__cam_sat8((double)((float)sum * lut_scale));
            }
        }
    }
    inv_th = (float)(1.0 / th);
    for (y = 0; y < h; y++) {
        float tyf = (float)y * inv_th - 0.5f;
        int t1 = (int)floorf(tyf), t2 = t1 + 1;
        float ya = tyf - (float)t1, ya1 = 1.0f - ya;
        const uint8_t *p1, *p2;
        if (t1 < 0) t1 = 0;
        if (t2 > TY - 1) t2 = TY - 1;
        p1 = m->lut + t1 * TX * 256;
        p2 = m->lut + t2 * TX * 256;
        for (x = 0; x < w; x++) {
            int v = src[y * w + x];
            int i1 = m->ind1[x] + v, i2 = m->ind2[x] + v;
            float r1 = (float)p1[i1] * m->xa1[x] + (float)p1[i2] * m->xa[x];
            float r2 = (float)p2[i1] * m->xa1[x] + (float)p2[i2] * m->xa[x];
            out[y * w + x] = yeye__cam_sat8((double)(r1 * ya1 + r2 * ya));
        }
    }
    return 0;
}

/* The whole strip (crop.ts's extractEyeCrop) from a frame and its landmarks
 * (x, y pairs): 1 with out[144 * 36] and the box, 0 when the box is empty.
 * gray: scratch of at least w * h bytes. mean and sd: the raw box's gray
 * level and its spread (crop.ts's brightness and contrast). */
YEYE__CAM_FN int yeye__cam_strip(const yeye__cam_img* im, const float* lm, uint8_t* gray, yeye__cam_clahe_mem* m,
                                 uint8_t* out, yeye__cam_box* box, float* mean, float* sd) {
    uint8_t resized[YEYE__CAM_STRIP];
    int cw, ch, i, n;
    double s = 0.0, s2 = 0.0, mu;
    if (!yeye__cam_bbox(lm, im->w, im->h, box)) return 0;
    cw = box->right - box->left;
    ch = box->bottom - box->top;
    yeye__cam_gray_box(im, box, gray);
    n = cw * ch;
    for (i = 0; i < n; i++) { s += gray[i]; s2 += (double)gray[i] * gray[i]; }
    mu = s / n;
    if (mean) *mean = (float)mu;
    if (sd) *sd = (float)sqrt(s2 / n - mu * mu > 0.0 ? s2 / n - mu * mu : 0.0);
    yeye__cam_resize(gray, cw, ch, resized);
    (void)yeye__cam_clahe(resized, YEYE__CAM_EW, YEYE__CAM_EH, out, m);
    return 1;
}

/* --- the ridge (saccade.js ridge.ts, grids.ts) --------------------------------- */

#define YEYE__CAM_RIDGE_EPS 1e-7
#define YEYE__CAM_CENTER    0.5

/* The rows' weights for the per-frame fit (grids.ts fitRidge, "frames"):
 * a point whose frames' weights sum to 1e-6 or less weighs its frames 1;
 * then every weight is divided by their mean, so lambda means the same with
 * or without weights. w_raw NULL: every row 1. point[] numbers the rows'
 * targets, from 0, below npoints. */
YEYE__CAM_FN void yeye__cam_row_weights(const float* w_raw, const int* point, int n, int npoints, double* psum,
                                        double* w) {
    int i;
    double mean = 0.0;
    for (i = 0; i < npoints; i++) psum[i] = 0.0;
    if (w_raw) for (i = 0; i < n; i++) psum[point[i]] += w_raw[i];
    for (i = 0; i < n; i++) w[i] = w_raw && psum[point[i]] > 1e-6 ? (double)w_raw[i] : 1.0;
    for (i = 0; i < n; i++) mean += w[i];
    mean /= n > 0 ? n : 1;
    if (mean > 0.0) for (i = 0; i < n; i++) w[i] /= mean;
}

/* ridge.ts's solveRidge: the weighted ridge from n embeddings (n x d floats,
 * row after row) to the targets (tx, ty, viewport fractions) centered on
 * `center`, by Cholesky in double. kernel[2 d], x and y interleaved, as
 * floats (ridge.ts returns a Float32Array). scratch: d * d + 5 d doubles.
 * 0, or -1 when the system is not positive definite (lambda <= 0 with too
 * few rows) or a value is not finite. */
YEYE__CAM_FN int yeye__cam_ridge(const float* e, const float* tx, const float* ty, const double* w, int n, int d,
                                 double lambda, double center, double* scratch, float* kernel) {
    double *a = scratch, *b = a + (size_t)d * d, *yv = b + 2 * d, *xw = yv + 2 * d;
    int r, i, j, k;
    for (i = 0; i < d * d; i++) a[i] = 0.0;
    for (i = 0; i < 2 * d; i++) b[i] = 0.0;
    for (r = 0; r < n; r++) {
        const float* er = e + (size_t)r * d;
        double s = sqrt(w[r] + YEYE__CAM_RIDGE_EPS);
        double yx = ((double)tx[r] - center) * s, yy = ((double)ty[r] - center) * s;
        for (i = 0; i < d; i++) xw[i] = (double)er[i] * s;
        for (i = 0; i < d; i++) {
            double v = xw[i];
            if (v != 0.0) {
                double* ro = a + (size_t)i * d;
                for (j = i; j < d; j++) ro[j] += v * xw[j];
            }
            b[2 * i] += v * yx;
            b[2 * i + 1] += v * yy;
        }
    }
    for (i = 0; i < d; i++) {
        a[(size_t)i * d + i] += lambda;
        for (j = 0; j < i; j++) a[(size_t)i * d + j] = a[(size_t)j * d + i];
    }
    for (i = 0; i < d; i++) {
        for (j = 0; j <= i; j++) {
            double sum = a[(size_t)i * d + j];
            for (k = 0; k < j; k++) sum -= a[(size_t)i * d + k] * a[(size_t)j * d + k];
            if (i == j) {
                if (!(sum > 0.0)) return -1;
                a[(size_t)i * d + j] = sqrt(sum);
            } else {
                a[(size_t)i * d + j] = sum / a[(size_t)j * d + j];
            }
        }
    }
    for (i = 0; i < d; i++) {
        double s0 = b[2 * i], s1 = b[2 * i + 1], l = a[(size_t)i * d + i];
        for (k = 0; k < i; k++) { s0 -= a[(size_t)i * d + k] * yv[2 * k]; s1 -= a[(size_t)i * d + k] * yv[2 * k + 1]; }
        yv[2 * i] = s0 / l;
        yv[2 * i + 1] = s1 / l;
    }
    for (i = d - 1; i >= 0; i--) {
        double s0 = yv[2 * i], s1 = yv[2 * i + 1], l = a[(size_t)i * d + i];
        for (k = i + 1; k < d; k++) { s0 -= a[(size_t)k * d + i] * b[2 * k]; s1 -= a[(size_t)k * d + i] * b[2 * k + 1]; }
        /* b holds the solution from the back: its entries above i are done */
        b[2 * i] = s0 / l;
        b[2 * i + 1] = s1 / l;
    }
    for (i = 0; i < 2 * d; i++) {
        if (!(b[i] == b[i]) || b[i] > 1e30 || b[i] < -1e30) return -1;
        kernel[i] = (float)b[i];
    }
    return 0;
}

/* ridge.ts's predict: the gaze, viewport fractions. */
YEYE__CAM_FN void yeye__cam_predict(const float* e, const float* kernel, int d, double center, double* x, double* y) {
    double sx = 0.0, sy = 0.0;
    int i;
    for (i = 0; i < d; i++) { sx += (double)e[i] * kernel[2 * i]; sy += (double)e[i] * kernel[2 * i + 1]; }
    *x = sx + center;
    *y = sy + center;
}

/* --- SHA-256 (FIPS 180-4): which model files a session ran -------------------------- */

typedef struct yeye__sha256 { uint32_t h[8]; uint64_t n; uint8_t buf[64]; } yeye__sha256;

static const uint32_t yeye__sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define YEYE__ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void yeye__sha256_block(yeye__sha256* s, const uint8_t* p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = YEYE__ROR(w[i - 15], 7) ^ YEYE__ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = YEYE__ROR(w[i - 2], 17) ^ YEYE__ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t t1 = h + (YEYE__ROR(e, 6) ^ YEYE__ROR(e, 11) ^ YEYE__ROR(e, 25)) + ((e & f) ^ (~e & g)) + yeye__sha_k[i] + w[i];
        uint32_t t2 = (YEYE__ROR(a, 2) ^ YEYE__ROR(a, 13) ^ YEYE__ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

YEYE__CAM_FN void yeye__sha256_of(const void* data, size_t n, uint8_t out[32]) {
    static const uint32_t h0[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    yeye__sha256 s;
    const uint8_t* p = (const uint8_t*)data;
    size_t i, r;
    uint64_t bits = (uint64_t)n * 8u;
    memcpy(s.h, h0, sizeof h0);
    for (i = 0; i + 64 <= n; i += 64) yeye__sha256_block(&s, p + i);
    r = n - i;
    memset(s.buf, 0, 64);
    memcpy(s.buf, p + i, r);
    s.buf[r] = 0x80;
    if (r >= 56) { yeye__sha256_block(&s, s.buf); memset(s.buf, 0, 64); }
    for (i = 0; i < 8; i++) s.buf[56 + i] = (uint8_t)(bits >> (56 - 8 * i));
    yeye__sha256_block(&s, s.buf);
    for (i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s.h[i] >> 24); out[4 * i + 1] = (uint8_t)(s.h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s.h[i] >> 8); out[4 * i + 3] = (uint8_t)s.h[i];
    }
}

/* --- ONNX Runtime, loaded at run time (its C API, onnxruntime_c_api.h) ----------------- */

/* The OrtApi table's slots this header calls, by index: OrtApi is a struct of
 * function pointers that only grows at its end, so an index holds across
 * releases. tests/compile/onnxruntime_abi.cpp checks each against the vendored
 * onnxruntime_c_api.h. API version 16 (ONNX Runtime 1.16) has them all. */
enum {
    YEYE__ORT_GET_ERROR_MESSAGE = 2,
    YEYE__ORT_CREATE_ENV = 3,
    YEYE__ORT_CREATE_SESSION_FROM_ARRAY = 8,
    YEYE__ORT_RUN = 9,
    YEYE__ORT_CREATE_SESSION_OPTIONS = 10,
    YEYE__ORT_SET_SESSION_EXECUTION_MODE = 13,
    YEYE__ORT_SET_SESSION_LOG_SEVERITY_LEVEL = 22,
    YEYE__ORT_SET_SESSION_GRAPH_OPTIMIZATION_LEVEL = 23,
    YEYE__ORT_SET_INTRA_OP_NUM_THREADS = 24,
    YEYE__ORT_SET_INTER_OP_NUM_THREADS = 25,
    YEYE__ORT_SESSION_GET_INPUT_COUNT = 30,
    YEYE__ORT_SESSION_GET_OUTPUT_COUNT = 31,
    YEYE__ORT_CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE = 49,
    YEYE__ORT_CREATE_CPU_MEMORY_INFO = 69,
    YEYE__ORT_RELEASE_ENV = 92,
    YEYE__ORT_RELEASE_STATUS = 93,
    YEYE__ORT_RELEASE_MEMORY_INFO = 94,
    YEYE__ORT_RELEASE_SESSION = 95,
    YEYE__ORT_RELEASE_VALUE = 96,
    YEYE__ORT_RELEASE_SESSION_OPTIONS = 100,
    YEYE__ORT_ADD_SESSION_CONFIG_ENTRY = 130,
    YEYE__ORT_NFN = 131,
    YEYE__ORT_API_VERSION = 16
};

#if defined(_WIN32)
#define YEYE__ORTCALL __stdcall
#else
#define YEYE__ORTCALL
#endif

typedef void (*yeye__ort_fn)(void);
typedef void* yeye__ort_st;  /* OrtStatus*: NULL is success */
typedef const char* (YEYE__ORTCALL* yeye__ort_errmsg_t)(const void*);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_create_env_t)(int, const char*, void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_session_array_t)(const void*, const void*, size_t, const void*, void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_run_t)(void*, const void*, const char* const*, const void* const*, size_t,
                                                     const char* const*, size_t, void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_out_t)(void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_opt_int_t)(void*, int);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_count_t)(const void*, size_t*);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_tensor_t)(const void*, void*, size_t, const int64_t*, size_t, int, void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_meminfo_t)(int, int, void**);
typedef yeye__ort_st (YEYE__ORTCALL* yeye__ort_config_t)(void*, const char*, const char*);
typedef void (YEYE__ORTCALL* yeye__ort_release_t)(void*);
typedef struct yeye__ort_base {
    const void* (YEYE__ORTCALL* get_api)(uint32_t version);
    const char* (YEYE__ORTCALL* get_version)(void);
} yeye__ort_base;
typedef const yeye__ort_base* (YEYE__ORTCALL* yeye__ort_get_base_t)(void);

#define YEYE__ORT(o, T, i) ((T)(o)->fn[YEYE__ORT_##i])

typedef struct yeye__ort {
    void* lib;                 /* the loaded library; NULL for a given table */
    int   have;                /* fn holds a table                            */
    yeye__ort_fn fn[YEYE__ORT_NFN];
    void* env;
    void* mem;
    char version[32];
} yeye__ort;

/* 1 when st is success; else the message into err, and st released. */
static int yeye__ort_ok(yeye__ort* o, yeye__ort_st st, const char* what, char* err, size_t n) {
    if (!st) return 1;
    snprintf(err, n, "ysp_eye: ONNX Runtime: %.48s: %.170s", what, YEYE__ORT(o, yeye__ort_errmsg_t, GET_ERROR_MESSAGE)(st));
    YEYE__ORT(o, yeye__ort_release_t, RELEASE_STATUS)(st);
    return 0;
}

/* The environment and the memory info, on the thread that will create the
 * sessions (the connect helper). */
YEYE__CAM_FN int yeye__ort_env_open(yeye__ort* o, char* err, size_t n) {
    if (!yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_create_env_t, CREATE_ENV)(3 /* ERROR */, "ysp_eye", &o->env),
                      "CreateEnv", err, n))
        return YEYE_ERR_SYMBOL;
    if (!yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_meminfo_t, CREATE_CPU_MEMORY_INFO)(0 /* device */, 0, &o->mem),
                      "CreateCpuMemoryInfo", err, n))
        return YEYE_ERR_SYMBOL;
    return YEYE_OK;
}

/* The library stays loaded: ORT's own threads and statics outlive a
 * session's release, and a dlclose under them is not safe. */
YEYE__CAM_FN void yeye__ort_env_close(yeye__ort* o) {
    if (!o->have) return;
    if (o->mem) YEYE__ORT(o, yeye__ort_release_t, RELEASE_MEMORY_INFO)(o->mem);
    if (o->env) YEYE__ORT(o, yeye__ort_release_t, RELEASE_ENV)(o->env);
    o->mem = o->env = NULL;
}

/* The table from an OrtApiBase: YEYE_ERR_SYMBOL for a runtime older than
 * 1.16 (GetApi(16) gives NULL) and for no base. o->lib is the caller's. */
YEYE__CAM_FN int yeye__ort_take_base(yeye__ort* o, const yeye__ort_base* base, char* err, size_t n) {
    const void* api;
    if (!base || !base->get_api) {
        snprintf(err, n, "ysp_eye: ONNX Runtime: no OrtApiBase, or one without GetApi");
        return YEYE_ERR_SYMBOL;
    }
    api = base->get_api(YEYE__ORT_API_VERSION);
    if (!api) {
        snprintf(err, n, "ysp_eye: ONNX Runtime %.20s is older than 1.16 (API version 16), which the webcam backend needs",
                 base->get_version ? base->get_version() : "?");
        return YEYE_ERR_SYMBOL;
    }
    snprintf(o->version, sizeof o->version, "%s", base->get_version ? base->get_version() : "?");
    /* the table as an array of slots: every member is a function pointer */
    memcpy(o->fn, api, sizeof o->fn);
    o->have = 1;
    return YEYE_OK;
}

/* The same from OrtGetApiBase itself. */
YEYE__CAM_FN int yeye__ort_take(yeye__ort* o, yeye__ort_get_base_t get_base, char* err, size_t n) {
    return yeye__ort_take_base(o, get_base(), err, n);
}

/* Loads the library (path, else $YSP_ONNXRUNTIME_PATH, else the platform's
 * names) and its table. lib_out gets the path that loaded. Windows: the
 * name only in the program's own folder, by its full path. System32 has
 * Windows ML's onnxruntime.dll, another build of another version, which
 * the safe search finds for a bare name. Any version from 1.16 on: the
 * OrtApi table only grows and keeps its slots, GetApi(16) refuses an older
 * library, and the models' operators are older than 1.16 (only 1.32.0 ran:
 * docs/eye.md). Paths are UTF-8 on Windows (the W functions; a path over
 * MAX_PATH loads only in a long-path-aware program). given: the caller's
 * OrtApiBase (desc.cam.ort_api_base), which replaces all of that. */
YEYE__CAM_FN int yeye__ort_load(yeye__ort* o, const void* given, const char* path, char* lib_out, size_t lib_n, char* err,
                                size_t n) {
    static const char* const names[] = {
#if defined(_WIN32)
        NULL,   /* the program's folder, below */
#elif defined(__APPLE__)
        "libonnxruntime.dylib",
#else
        "libonnxruntime.so.1", "libonnxruntime.so",
#endif
        NULL
    };
    const char* tried[6];
    char envbuf[YEYE_PATH_MAX];
    const char* env = yeye__env("YSP_ONNXRUNTIME_PATH", envbuf, sizeof envbuf);
    int nt = 0, i, rc;
    void* sym;
    yeye__ort_get_base_t get_base;
#if defined(_WIN32)
    char* appdir = NULL;
#endif
    memset(o, 0, sizeof *o);
    if (given) {
        /* no library to load or keep: a static runtime or the caller's shim */
        if (lib_out) snprintf(lib_out, lib_n, "%s", "(desc.cam.ort_api_base)");
        rc = yeye__ort_take_base(o, (const yeye__ort_base*)given, err, n);
        if (rc != YEYE_OK) memset(o, 0, sizeof *o);
        return rc;
    }
    if (path && path[0]) tried[nt++] = path;
    else {
        if (env) tried[nt++] = env;
        for (i = 0; names[i]; i++) tried[nt++] = names[i];
#if defined(_WIN32)
        {
            /* the program's folder as UTF-8, however long its path */
            DWORD cap = MAX_PATH, k = 0;
            wchar_t* w = NULL;
            for (;;) {
                wchar_t* g = (wchar_t*)realloc(w, (size_t)cap * sizeof *w);
                if (!g) { k = 0; break; }
                w = g;
                k = GetModuleFileNameW(NULL, w, cap);
                if (k == 0 || k < cap) break;
                if (cap >= 32768) { k = 0; break; }
                cap *= 2;
            }
            if (k > 0) {
                wchar_t* slash = wcsrchr(w, L'\\');
                int m;
                if (slash) {
                    slash[1] = L'\0';
                    m = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
                    if (m > 0 && (appdir = (char*)malloc((size_t)m + 16)) != NULL &&
                        WideCharToMultiByte(CP_UTF8, 0, w, -1, appdir, m, NULL, NULL) == m) {
                        memcpy(appdir + m - 1, "onnxruntime.dll", 16);
                        tried[nt++] = appdir;
                    }
                }
            }
            free(w);
        }
#endif
    }
    for (i = 0; i < nt && !o->lib; i++) {
        o->lib = yeye__dlopen(tried[i]);
        if (o->lib && lib_out) snprintf(lib_out, lib_n, "%s", tried[i]);
    }
    if (!o->lib) {
        size_t k = (size_t)snprintf(err, n, "ysp_eye: ONNX Runtime not found (tried");
        for (i = 0; i < nt && k < n; i++) k += (size_t)snprintf(err + k, n - k, " %s", tried[i]);
        if (k < n) snprintf(err + k, n - k, "); set YSP_ONNXRUNTIME_PATH or run tools/vendor_eye_cam.py");
    }
#if defined(_WIN32)
    free(appdir);
#endif
    if (!o->lib) return YEYE_ERR_NOLIB;
    sym = yeye__dlsym(o->lib, "OrtGetApiBase");
    if (!sym) {
        snprintf(err, n, "ysp_eye: %.200s has no OrtGetApiBase: not ONNX Runtime", lib_out ? lib_out : "the library");
        yeye__dlclose(o->lib);
        memset(o, 0, sizeof *o);
        return YEYE_ERR_SYMBOL;
    }
    memcpy(&get_base, &sym, sizeof get_base);
    rc = yeye__ort_take(o, get_base, err, n);
    if (rc != YEYE_OK) {
        yeye__dlclose(o->lib);
        memset(o, 0, sizeof *o);
    }
    return rc;
}

/* path: UTF-8 on Windows, as every path of desc. */
static FILE* yeye__fopen_rb(const char* path) {
#if defined(_WIN32)
    wchar_t* w = yeye__wide(path);
    FILE* f = NULL;
#if defined(_MSC_VER)
    if (w && _wfopen_s(&f, w, L"rb") != 0) f = NULL;   /* fopen() is C4996 under /W4 */
#else
    if (w) f = _wfopen(w, L"rb");
#endif
    free(w);
    return f;
#else
    return fopen(path, "rb");
#endif
}

/* A whole file in one allocation of at most max bytes, or NULL. */
static uint8_t* yeye__slurp(const char* path, long max, size_t* len) {
    FILE* f = yeye__fopen_rb(path);
    long k;
    uint8_t* bytes = NULL;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (k = ftell(f)) <= 0 || k > max || fseek(f, 0, SEEK_SET) != 0 ||
        !(bytes = (uint8_t*)malloc((size_t)k)) || fread(bytes, 1, (size_t)k, f) != (size_t)k) {
        fclose(f);
        free(bytes);
        return NULL;
    }
    fclose(f);
    *len = (size_t)k;
    return bytes;
}

/* A session from a model's bytes, with `threads` intra-op threads that do
 * not spin (ORT's default spins its workers between runs; 30 runs a second
 * would keep a core busy for nothing). The runtime copies what it keeps, so
 * the caller frees the bytes after. what_file names the model in messages. */
YEYE__CAM_FN int yeye__ort_session_mem(yeye__ort* o, const void* bytes, size_t len, const char* what_file, int threads,
                                       void** session, char* err, size_t n) {
    void* opt = NULL;
    int ok;
    *session = NULL;
    ok = yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_out_t, CREATE_SESSION_OPTIONS)(&opt), "CreateSessionOptions", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_opt_int_t, SET_INTRA_OP_NUM_THREADS)(opt, threads), "threads", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_opt_int_t, SET_INTER_OP_NUM_THREADS)(opt, 1), "threads", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_opt_int_t, SET_SESSION_EXECUTION_MODE)(opt, 0), "mode", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_opt_int_t, SET_SESSION_GRAPH_OPTIMIZATION_LEVEL)(opt, 99), "level", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_opt_int_t, SET_SESSION_LOG_SEVERITY_LEVEL)(opt, 3), "log", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_config_t, ADD_SESSION_CONFIG_ENTRY)(opt, "session.intra_op.allow_spinning", "0"),
                      "spinning", err, n) &&
         yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_config_t, ADD_SESSION_CONFIG_ENTRY)(opt, "session.inter_op.allow_spinning", "0"),
                      "spinning", err, n);
    if (ok) {
        char what[300];
        snprintf(what, sizeof what, "loading %.200s", what_file);
        ok = yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_session_array_t, CREATE_SESSION_FROM_ARRAY)(o->env, bytes, len, opt, session),
                          what, err, n);
    }
    if (opt) YEYE__ORT(o, yeye__ort_release_t, RELEASE_SESSION_OPTIONS)(opt);
    return ok ? YEYE_OK : YEYE_ERR_SYMBOL;
}

/* A session from a model file (yeye__ort_session_mem). sha gets the
 * file's SHA-256. */
YEYE__CAM_FN int yeye__ort_session(yeye__ort* o, const char* file, int threads, void** session, uint8_t sha[32], char* err,
                                   size_t n) {
    size_t len = 0;
    uint8_t* bytes = yeye__slurp(file, 64L << 20, &len);
    int rc;
    *session = NULL;
    if (!bytes) {
        snprintf(err, n, "ysp_eye: cannot read the model %.200s", file);
        return YEYE_ERR_NOLIB;
    }
    yeye__sha256_of(bytes, len, sha);
    rc = yeye__ort_session_mem(o, bytes, len, file, threads, session, err, n);
    free(bytes);
    return rc;
}

/* --- the model bundle (v0.5.0; docs/eye.md, "The model bundle") ------------------------
 * One file in place of the model folder: a ZIP archive whose members are
 * stored (ZIP's method 0, so no inflater here), with a manifest.json that
 * names each file with its bytes and SHA-256. The archive and the manifest
 * are untrusted input (a copied or damaged file): every offset and length
 * is checked against the bytes read, and each file the manifest names is
 * hashed and compared before a model reaches the runtime.
 * tests/fuzz/eye_cam_fuzz.c feeds this. */

#define YEYE__CAM_BUNDLE_MAX    (256L << 20)   /* the bundle file        */
#define YEYE__CAM_MANIFEST_MAX  65536          /* manifest.json          */
#define YEYE__CAM_BUNDLE_FILES  32             /* entries of its "files" */
#define YEYE__CAM_BUNDLE_FORMAT "ysp-eye-cam-models 1"

static uint32_t yeye__zle16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t yeye__zle32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* A member's data in a ZIP archive held whole in memory. Returns 0 with
 * [*off, *off + *len), 1 when no member has the name, or -1 when the
 * archive is malformed or the member is compressed, encrypted or ZIP64.
 * The data must lie before the central directory and inside the local
 * header's bounds. The first member of a name counts. */
YEYE__CAM_FN int yeye__zip_find(const uint8_t* p, size_t n, const char* name, size_t* off, size_t* len) {
    size_t eocd, cd, cd_end, i, nl = strlen(name);
    uint32_t count, k;
    if (n < 22) return -1;
    /* the end record is last but for its comment (at most 65535 bytes) */
    for (eocd = n - 22;; eocd--) {
        if (yeye__zle32(p + eocd) == 0x06054b50u && eocd + 22 + yeye__zle16(p + eocd + 20) == n) break;
        if (eocd == 0 || n - 22 - eocd >= 65535) return -1;
    }
    count = yeye__zle16(p + eocd + 10);
    if (yeye__zle16(p + eocd + 4) != 0 || yeye__zle16(p + eocd + 6) != 0 || yeye__zle16(p + eocd + 8) != count) return -1;
    cd = yeye__zle32(p + eocd + 16);
    if (cd > eocd || yeye__zle32(p + eocd + 12) > eocd - cd) return -1;
    cd_end = cd + yeye__zle32(p + eocd + 12);
    for (i = cd, k = 0; k < count; k++) {
        uint32_t fnl, xl, cl;
        if (cd_end - i < 46 || yeye__zle32(p + i) != 0x02014b50u) return -1;
        fnl = yeye__zle16(p + i + 28);
        xl = yeye__zle16(p + i + 30);
        cl = yeye__zle16(p + i + 32);
        if (cd_end - i - 46 < (size_t)fnl + xl + cl) return -1;
        if (fnl == nl && memcmp(p + i + 46, name, nl) == 0) {
            uint32_t flags = yeye__zle16(p + i + 8), method = yeye__zle16(p + i + 10);
            uint32_t csz = yeye__zle32(p + i + 20), usz = yeye__zle32(p + i + 24);
            size_t lh = yeye__zle32(p + i + 42), d;
            if ((flags & 1u) || method != 0 || csz != usz) return -1;
            if (lh > cd || cd - lh < 30 || yeye__zle32(p + lh) != 0x04034b50u) return -1;
            if (yeye__zle16(p + lh + 26) != nl || cd - lh - 30 < nl || memcmp(p + lh + 30, name, nl) != 0) return -1;
            d = lh + 30 + nl + yeye__zle16(p + lh + 28);
            if (d > cd || cd - d < csz) return -1;
            *off = d;
            *len = csz;
            return 0;
        }
        i += 46 + (size_t)fnl + xl + cl;
    }
    return 1;
}

/* 64 hex digits and nothing after them, as 32 bytes. */
static int yeye__hex32(const char* s, uint8_t out[32]) {
    int i;
    for (i = 0; i < 64; i++) {
        char c = s[i];
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) return 0;
        if (i & 1) out[i / 2] = (uint8_t)(out[i / 2] | v);
        else out[i / 2] = (uint8_t)(v << 4);
    }
    return s[64] == '\0';
}

/* A string member of a manifest object into out; 0 when it is absent, not
 * a string, empty, or longer than out holds (a name cut short could match
 * another member). */
static int yeye__cam_js_str(const char* js, size_t n, size_t obj, const char* key, char* out, size_t cap) {
    size_t vs, ve;
    if (yeye__pl_js_get(js, n, obj, key, &vs, &ve) != 0 || ve - vs >= cap + 2) return 0;
    return yeye__pl_js_string(js, vs, ve, out, cap) > 0;
}

/* Checks a bundle held in memory: its manifest's format, and for each file
 * the manifest names, the member's presence, bytes and SHA-256. Gives the
 * three models' spans and hashes in the order detector, landmarks,
 * embedding (the roles "face_detector", "face_landmarks", "eye_embedding",
 * each named once; a file of another role or none is checked, not used).
 * 0, or -1 with why in err. */
YEYE__CAM_FN int yeye__cam_bundle(const uint8_t* p, size_t n, size_t off[3], size_t len[3], uint8_t sha[3][32], char* err,
                                  size_t en) {
    static const char* const roles[3] = { "face_detector", "face_landmarks", "eye_embedding" };
    size_t mo = 0, ml = 0, vs, ve, at = 0, es, ee;
    const char* js;
    char s[64];
    int rc, files = 0, have[3] = { 0, 0, 0 }, i;
    rc = yeye__zip_find(p, n, "manifest.json", &mo, &ml);
    if (rc != 0) {
        snprintf(err, en, "%s", rc < 0 ? "not a ZIP archive of stored members" : "no manifest.json");
        return -1;
    }
    if (ml > YEYE__CAM_MANIFEST_MAX) { snprintf(err, en, "manifest.json is over 64 KB"); return -1; }
    js = (const char*)p + mo;
    if (!yeye__cam_js_str(js, ml, 0, "format", s, sizeof s) || strcmp(s, YEYE__CAM_BUNDLE_FORMAT) != 0) {
        snprintf(err, en, "manifest.json: the format is not \"" YEYE__CAM_BUNDLE_FORMAT "\"");
        return -1;
    }
    rc = yeye__pl_js_get(js, ml, 0, "files", &vs, &ve);
    if (rc != 0) {
        snprintf(err, en, "manifest.json: %s", rc < 0 ? "malformed JSON" : "no files");
        return -1;
    }
    while ((rc = yeye__pl_js_next(js, ml, vs, &at, &es, &ee)) == 0) {
        char name[128], hex[66], role[32];
        size_t bs, be, fo = 0, fl = 0;
        int64_t bytes;
        uint8_t want[32], got[32];
        int r = -1;
        if (++files > YEYE__CAM_BUNDLE_FILES) { snprintf(err, en, "manifest.json: over 32 files"); return -1; }
        if (js[es] != '{' || !yeye__cam_js_str(js, ml, es, "name", name, sizeof name)) {
            snprintf(err, en, "manifest.json: file %d has no name of 1 to 127 characters", files);
            return -1;
        }
        if (!yeye__cam_js_str(js, ml, es, "sha256", hex, sizeof hex) || !yeye__hex32(hex, want)) {
            snprintf(err, en, "manifest.json: %.48s has no sha256 of 64 hex digits", name);
            return -1;
        }
        if (yeye__pl_js_get(js, ml, es, "bytes", &bs, &be) != 0 || yeye__pl_js_int(js, bs, be, &bytes) != 0 || bytes < 0) {
            snprintf(err, en, "manifest.json: %.48s has no bytes", name);
            return -1;
        }
        if (yeye__cam_js_str(js, ml, es, "role", role, sizeof role))
            for (i = 0; i < 3; i++) if (strcmp(role, roles[i]) == 0) r = i;
        if (yeye__zip_find(p, n, name, &fo, &fl) != 0) {
            snprintf(err, en, "%.48s: not a stored member of the archive", name);
            return -1;
        }
        if ((uint64_t)fl != (uint64_t)bytes) {
            snprintf(err, en, "%.48s: %llu bytes, the manifest says %lld", name, (unsigned long long)fl, (long long)bytes);
            return -1;
        }
        yeye__sha256_of(p + fo, fl, got);
        if (memcmp(got, want, 32) != 0) {
            snprintf(err, en, "%.48s: its SHA-256 is not the manifest's", name);
            return -1;
        }
        if (r >= 0) {
            if (have[r]) { snprintf(err, en, "manifest.json: two files of role %s", roles[r]); return -1; }
            have[r] = 1;
            off[r] = fo;
            len[r] = fl;
            memcpy(sha[r], got, 32);
        }
    }
    if (rc < 0) { snprintf(err, en, "manifest.json: malformed JSON"); return -1; }
    for (i = 0; i < 3; i++)
        if (!have[i]) { snprintf(err, en, "manifest.json: no file of role %s", roles[i]); return -1; }
    return 0;
}

/* path names a bundle when the file starts as a ZIP archive does. Returns 1
 * for a folder (or anything else: the model files then name the error), 0
 * with the bundle's bytes, or -1 when it cannot be read whole. */
static int yeye__cam_bundle_read(const char* path, uint8_t** bytes, size_t* len) {
    FILE* f = yeye__fopen_rb(path);
    uint8_t sig[4];
    int zip;
    *bytes = NULL;
    *len = 0;
    if (!f) return 1;
    /* a folder opens on POSIX and gives no bytes */
    zip = fread(sig, 1, 4, f) == 4 && yeye__zle32(sig) == 0x04034b50u;
    fclose(f);
    if (!zip) return 1;
    *bytes = yeye__slurp(path, YEYE__CAM_BUNDLE_MAX, len);
    return *bytes ? 0 : -1;
}

/* A float tensor over memory the caller keeps. */
static int yeye__ort_tensor(yeye__ort* o, float* data, const int64_t* shape, int rank, void** value, char* err, size_t n) {
    size_t count = 1;
    int i;
    for (i = 0; i < rank; i++) count *= (size_t)shape[i];
    return yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_tensor_t, CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE)(
                               o->mem, data, count * sizeof(float), shape, (size_t)rank, 1 /* FLOAT */, value),
                        "CreateTensorWithDataAsOrtValue", err, n);
}

/* --- the face: MediaPipe FaceLandmarker's pipeline (docs/eye.md) ----------------------- */

#define YEYE__CAM_DET_N   896
#define YEYE__CAM_DET_SZ  128
#define YEYE__CAM_LM_SZ   256

/* MediaPipe's NormalizedRect: center, size as fractions of the frame, rotation
 * in radians. */
typedef struct yeye__cam_rect { float cx, cy, w, h, rot; } yeye__cam_rect;

typedef struct yeye__cam_net {
    yeye__ort ort;
    void *s_det, *s_lm, *s_emb;
    void *v_det_in, *v_det_box, *v_det_score, *v_lm_in, *v_lm_out, *v_lm_pres, *v_lm_tongue, *v_emb_in, *v_emb_out, *v_emb_w;
    uint8_t sha[3][32];
    float anchors[2 * YEYE__CAM_DET_N];
    float det_in[3 * YEYE__CAM_DET_SZ * YEYE__CAM_DET_SZ];
    float det_box[16 * YEYE__CAM_DET_N];
    float det_score[YEYE__CAM_DET_N];
    float lm_in[3 * YEYE__CAM_LM_SZ * YEYE__CAM_LM_SZ];
    float lm_out[3 * YEYE__CAM_NLM];
    float lm_pres, lm_tongue;
    float emb_in[YEYE__CAM_STRIP];
    float emb[128];
    float emb_w;
    /* the detector's candidates, for the suppression */
    float cand[YEYE__CAM_DET_N][17];
    int   order[YEYE__CAM_DET_N];
} yeye__cam_net;

/* BlazeFace short range's SSD anchors (MediaPipe's SsdAnchorsCalculator with
 * the face detector graph's options: strides 8, 16, 16, 16, fixed size,
 * 2 anchors per cell per layer): 16 x 16 cells of 2, then 8 x 8 cells of 6.
 * With a fixed size only the centers matter. */
YEYE__CAM_FN void yeye__cam_anchors(float* a) {
    int x, y, k, n = 0;
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++)
            for (k = 0; k < 2; k++) { a[2 * n] = (x + 0.5f) / 16.0f; a[2 * n + 1] = (y + 0.5f) / 16.0f; n++; }
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++)
            for (k = 0; k < 6; k++) { a[2 * n] = (x + 0.5f) / 8.0f; a[2 * n + 1] = (y + 0.5f) / 8.0f; n++; }
}

static int yeye__cam_px(const yeye__cam_img* im, int x, int y, int replicate, int c) {
    if (x < 0 || y < 0 || x >= im->w || y >= im->h) {
        if (!replicate) return 0;
        x = x < 0 ? 0 : x >= im->w ? im->w - 1 : x;
        y = y < 0 ? 0 : y >= im->h ? im->h - 1 : y;
    }
    return im->p[(size_t)y * (size_t)im->pitch + (size_t)x * (size_t)im->bpp + (size_t)c];
}

/* MediaPipe's ImageToTensor on the CPU: cv::warpPerspective of the rotated
 * rectangle (pixels) onto out x out, INTER_LINEAR, then scale and offset to
 * floats, planes R, G, B (the ONNX models take NCHW). OpenCV's remap puts
 * each source position on a 1/32 pixel grid and weighs the 4 neighbors in
 * 15-bit fixed point to an 8-bit value; this does the same, so the float
 * inputs differ from MediaPipe's only where its matrix inversion rounds a
 * position across a grid line. */
YEYE__CAM_FN void yeye__cam_warp(const yeye__cam_img* im, double cx, double cy, double rw, double rh, double rot, int out,
                                 int replicate, float scale, float offset, float* dst) {
    double c = cos(rot), s = sin(rot);
    int u, v, k, plane = out * out;
    const int ch[3] = { im->r, im->g, im->b };
    for (v = 0; v < out; v++) {
        double dy = ((double)v / out - 0.5) * rh;
        for (u = 0; u < out; u++) {
            double dx = ((double)u / out - 0.5) * rw;
            double sx = cx + c * dx - s * dy, sy = cy + s * dx + c * dy;
            long X, Y;
            int ix, iy, fx, fy, w00, w01, w10, w11;
            if (!(sx > -1e6 && sx < 1e6 && sy > -1e6 && sy < 1e6)) sx = sy = -1e6;
            X = lrint(sx * 32.0);
            Y = lrint(sy * 32.0);
            ix = (int)(X >> 5); iy = (int)(Y >> 5);
            fx = (int)(X & 31); fy = (int)(Y & 31);
            w00 = (32 - fx) * (32 - fy); w01 = fx * (32 - fy); w10 = (32 - fx) * fy; w11 = fx * fy;
            for (k = 0; k < 3; k++) {
                int sum = w00 * yeye__cam_px(im, ix, iy, replicate, ch[k]) + w01 * yeye__cam_px(im, ix + 1, iy, replicate, ch[k]) +
                          w10 * yeye__cam_px(im, ix, iy + 1, replicate, ch[k]) + w11 * yeye__cam_px(im, ix + 1, iy + 1, replicate, ch[k]);
                dst[k * plane + v * out + u] = (float)((sum + 512) >> 10) * scale + offset;
            }
        }
    }
}

static float yeye__cam_norm_rad(float a) {
    return a - 2.0f * (float)YEYE__CAM_PI * floorf((a + (float)YEYE__CAM_PI) / (2.0f * (float)YEYE__CAM_PI));
}

static float yeye__cam_iou(const float* a, const float* b) {
    /* boxes as xmin, ymin, xmax, ymax */
    float ix0 = a[0] > b[0] ? a[0] : b[0], iy0 = a[1] > b[1] ? a[1] : b[1];
    float ix1 = a[2] < b[2] ? a[2] : b[2], iy1 = a[3] < b[3] ? a[3] : b[3];
    float inter, uni;
    if (ix1 <= ix0 || iy1 <= iy0) return 0.0f;
    inter = (ix1 - ix0) * (iy1 - iy0);
    uni = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter;
    return uni > 0.0f ? inter / uni : 0.0f;
}

/* The face detector's outputs to the best face's rectangle for the landmark
 * model (TensorsToDetections, weighted non-max suppression, the letterbox's
 * projection, DetectionsToRects with the eyes' rotation, RectTransformation
 * by 1.5). 1 with the rectangle and the score, 0 when no box scores 0.5. */
YEYE__CAM_FN int yeye__cam_decode(yeye__cam_net* nt, int W, int H, yeye__cam_rect* r, float* score) {
    float S = (float)(W > H ? W : H);
    int i, j, nc = 0, best = -1;
    float acc[16], tot, top;
    for (i = 0; i < YEYE__CAM_DET_N; i++) {
        float lg = nt->det_score[i], sc;
        const float* raw = nt->det_box + 16 * i;
        float ax = nt->anchors[2 * i], ay = nt->anchors[2 * i + 1], xc, yc, bw, bh;
        float* c;
        if (!(lg == lg)) continue;
        lg = lg < -100.0f ? -100.0f : lg > 100.0f ? 100.0f : lg;
        sc = 1.0f / (1.0f + expf(-lg));
        if (sc < 0.5f) continue;
        c = nt->cand[nc];
        xc = raw[0] / 128.0f + ax; yc = raw[1] / 128.0f + ay;
        bw = raw[2] / 128.0f; bh = raw[3] / 128.0f;
        c[0] = xc - bw / 2; c[1] = yc - bh / 2; c[2] = xc + bw / 2; c[3] = yc + bh / 2;
        for (j = 0; j < 6; j++) { c[4 + 2 * j] = raw[4 + 2 * j] / 128.0f + ax; c[5 + 2 * j] = raw[5 + 2 * j] / 128.0f + ay; }
        c[16] = sc;
        nt->order[nc] = nc;
        nc++;
    }
    if (nc == 0) return 0;
    /* the first cluster of the weighted suppression: the best box and every
     * box overlapping it by IoU > 0.3, averaged by score; MediaPipe keeps
     * one face (num_faces 1), the cluster of the highest score */
    for (i = 1; i < nc; i++) {
        int k = nt->order[i];
        for (j = i; j > 0 && nt->cand[nt->order[j - 1]][16] < nt->cand[k][16]; j--) nt->order[j] = nt->order[j - 1];
        nt->order[j] = k;
    }
    best = nt->order[0];
    top = nt->cand[best][16];
    memset(acc, 0, sizeof acc);
    tot = 0.0f;
    for (i = 0; i < nc; i++) {
        const float* c = nt->cand[nt->order[i]];
        if (yeye__cam_iou(c, nt->cand[best]) > 0.3f) {
            for (j = 0; j < 16; j++) acc[j] += c[j] * c[16];
            tot += c[16];
        }
    }
    /* a best box of no area overlaps nothing, itself too: tot 0 makes the
     * box NaN, which the check at the end refuses */
    for (j = 0; j < 16; j++) acc[j] /= tot;
    /* the letterbox's inverse: tensor fractions to frame fractions */
    for (j = 0; j < 16; j += 2) {
        acc[j] = ((acc[j] - 0.5f) * S + 0.5f * (float)W) / (float)W;
        acc[j + 1] = ((acc[j + 1] - 0.5f) * S + 0.5f * (float)H) / (float)H;
    }
    r->cx = (acc[0] + acc[2]) / 2;
    r->cy = (acc[1] + acc[3]) / 2;
    r->w = (acc[2] - acc[0]) * 1.5f;
    r->h = (acc[3] - acc[1]) * 1.5f;
    /* keypoints 0 and 1 are the eyes */
    r->rot = yeye__cam_norm_rad(0.0f - atan2f(-(acc[7] - acc[5]) * (float)H, (acc[6] - acc[4]) * (float)W));
    if (!(r->w > 0.0f && r->w < 1e6f && r->h > 0.0f && r->h < 1e6f && r->cx > -1e6f && r->cx < 1e6f && r->cy > -1e6f &&
          r->cy < 1e6f && r->rot == r->rot))
        return 0;
    *score = top;
    return 1;
}

/* The next frame's rectangle from this frame's landmarks (frame fractions,
 * x y z): their box, the rotation from landmark 33 to 263, square on the
 * long side in pixels, then 1.5 times. */
YEYE__CAM_FN void yeye__cam_lm_rect(const float* lm, int W, int H, yeye__cam_rect* r) {
    float x0 = lm[0], x1 = lm[0], y0 = lm[1], y1 = lm[1], lw, lh, ls;
    int i;
    for (i = 1; i < YEYE__CAM_NLM; i++) {
        float x = lm[3 * i], y = lm[3 * i + 1];
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    r->cx = x0 + (x1 - x0) / 2;
    r->cy = y0 + (y1 - y0) / 2;
    r->rot = yeye__cam_norm_rad(0.0f - atan2f(-(lm[3 * 263 + 1] - lm[3 * 33 + 1]) * (float)H,
                                              (lm[3 * 263] - lm[3 * 33]) * (float)W));
    lw = (x1 - x0) * (float)W;
    lh = (y1 - y0) * (float)H;
    ls = lw > lh ? lw : lh;
    r->w = ls / (float)W * 1.5f;
    r->h = ls / (float)H * 1.5f;
}

/* The landmark model's 478 x 3 outputs (256-pixel units of the warped
 * input) to frame fractions (LandmarkProjection: rotate about the rectangle's
 * center in its own fractions, then scale by its size). */
YEYE__CAM_FN void yeye__cam_project(const float* raw, const yeye__cam_rect* r, float* lm) {
    float c = cosf(r->rot), s = sinf(r->rot);
    int i;
    for (i = 0; i < YEYE__CAM_NLM; i++) {
        float x = raw[3 * i] / 256.0f - 0.5f, y = raw[3 * i + 1] / 256.0f - 0.5f;
        lm[3 * i] = (c * x - s * y) * r->w + r->cx;
        lm[3 * i + 1] = (s * x + c * y) * r->h + r->cy;
        lm[3 * i + 2] = raw[3 * i + 2] / 256.0f * r->w;
    }
}

/* --- MediaPipe's landmark smoothing (OneEuroFilter, stream mode) ----------------------- */

typedef struct yeye__cam_lp { float raw, stored; int init; } yeye__cam_lp;
typedef struct yeye__cam_euro { yeye__cam_lp x, dx; } yeye__cam_euro;

typedef struct yeye__cam_smooth {
    yeye__cam_euro f[3 * YEYE__CAM_NLM];
    int64_t last_ns;   /* -1: no frame since the reset */
    double  freq;
    int     on, w, h;
} yeye__cam_smooth;

static float yeye__cam_lp_apply(yeye__cam_lp* l, float v, float alpha) {
    float r = l->init ? (float)(alpha * v + (1.0 - alpha) * l->stored) : v;
    l->init = 1;
    l->raw = v;
    l->stored = r;
    return r;
}

static double yeye__cam_alpha(double freq, double cutoff) {
    double te = 1.0 / freq, tau = 1.0 / (2.0 * YEYE__CAM_PI * cutoff);
    return 1.0 / (1.0 + tau / te);
}

YEYE__CAM_FN void yeye__cam_smooth_reset(yeye__cam_smooth* s) {
    memset(s->f, 0, sizeof s->f);
    s->last_ns = -1;
    s->freq = 30.0;
    s->on = 0;
}

/* LandmarksSmoothingCalculator with the face landmarker's options
 * (min_cutoff 0.05, beta 80, derivate_cutoff 1), on pixels (x W, y H, z W),
 * values scaled by the landmarks' size; lm in place. MediaPipe resets it when
 * a frame has no face and when the frame size changes. */
YEYE__CAM_FN void yeye__cam_smooth_apply(yeye__cam_smooth* s, float* lm, int W, int H, int64_t t_ns) {
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, scale, vs;
    int i, k;
    if (s->on && (W != s->w || H != s->h)) yeye__cam_smooth_reset(s);
    s->on = 1;
    s->w = W;
    s->h = H;
    for (i = 0; i < YEYE__CAM_NLM; i++) {
        float x = lm[3 * i] * (float)W, y = lm[3 * i + 1] * (float)H;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    scale = ((x1 - x0) + (y1 - y0)) / 2.0f;
    if (scale < 1e-6f) return;
    vs = 1.0f / scale;
    /* every filter sees the same times, so one clock serves them all */
    if (s->last_ns >= t_ns) return;
    if (s->last_ns >= 0) s->freq = 1.0 / ((double)(t_ns - s->last_ns) * 1e-9);
    s->last_ns = t_ns;
    for (i = 0; i < YEYE__CAM_NLM; i++) {
        for (k = 0; k < 3; k++) {
            yeye__cam_euro* f = &s->f[3 * i + k];
            float v = lm[3 * i + k] * (float)(k == 1 ? H : W);
            double dv = f->x.init ? ((double)v - f->x.raw) * vs * s->freq : 0.0;
            double edv = yeye__cam_lp_apply(&f->dx, (float)dv, (float)yeye__cam_alpha(s->freq, 1.0));
            double cutoff = 0.05 + 80.0 * fabs(edv);
            v = yeye__cam_lp_apply(&f->x, v, (float)yeye__cam_alpha(s->freq, cutoff));
            lm[3 * i + k] = v / (float)(k == 1 ? H : W);
        }
    }
}

/* --- the per-frame pipeline -------------------------------------------------------- */

typedef struct yeye__cam_track {
    yeye__cam_rect   rect;
    int              have_rect;
    yeye__cam_smooth sm;
} yeye__cam_track;

enum { YEYE__CAM_T_DET, YEYE__CAM_T_LM, YEYE__CAM_T_STRIP, YEYE__CAM_T_EMB, YEYE__CAM_T_N };

typedef struct yeye__cam_out {
    float   lm[3 * YEYE__CAM_NLM];   /* smoothed (stream) or raw (image), frame fractions */
    float   presence, det_score;
    int     face, strip_ok, detected;
    yeye__cam_box box;
    float   mean, sd;
    uint8_t strip[YEYE__CAM_STRIP];
    float   emb[128];
    float   cal_weight;
    int64_t t_stage[YEYE__CAM_T_N];  /* ns; -1 when the stage did not run */
} yeye__cam_out;

/* Creates the three sessions and their tensors; models: the folder, or a
 * bundle file (v0.5.0). */
YEYE__CAM_FN int yeye__cam_net_open(yeye__cam_net* nt, const char* models, int threads, char* err, size_t n) {
    static const char* const files[3] = { "face_detector.onnx", "face_landmarks.onnx", "eye_embedding.onnx" };
    static const int64_t s_det_in[4] = { 1, 3, 128, 128 }, s_det_box[3] = { 1, 896, 16 }, s_det_sc[3] = { 1, 896, 1 };
    static const int64_t s_lm_in[4] = { 1, 3, 256, 256 }, s_lm_out[4] = { 1, 1, 1, 1434 }, s_lm_p[4] = { 1, 1, 1, 1 };
    static const int64_t s_lm_t[2] = { 1, 1 }, s_emb_in[4] = { 1, 36, 144, 1 }, s_emb[2] = { 1, 128 }, s_emb_w[2] = { 1, 1 };
    void** ses[3];
    char path[YEYE_PATH_MAX + 64];
    int i, rc;
    yeye__ort* o = &nt->ort;
    uint8_t* bundle = NULL;
    size_t blen = 0, off[3], len[3];
    ses[0] = &nt->s_det; ses[1] = &nt->s_lm; ses[2] = &nt->s_emb;
    yeye__cam_anchors(nt->anchors);
    rc = yeye__cam_bundle_read(models, &bundle, &blen);
    if (rc < 0) {
        snprintf(err, n, "ysp_eye: cannot read the model bundle %.200s (at most 256 MB)", models);
        return YEYE_ERR_NOLIB;
    }
    if (bundle) {
        char why[128];
        if (yeye__cam_bundle(bundle, blen, off, len, nt->sha, why, sizeof why) != 0) {
            snprintf(err, n, "ysp_eye: the model bundle %.100s: %s", models, why);
            free(bundle);
            return YEYE_ERR_NOLIB;
        }
    }
    for (i = 0; i < 3; i++) {
        if (bundle) {
            rc = yeye__ort_session_mem(o, bundle + off[i], len[i], files[i], threads, ses[i], err, n);
        } else {
            snprintf(path, sizeof path, "%s/%s", models, files[i]);
            rc = yeye__ort_session(o, path, threads, ses[i], nt->sha[i], err, n);
        }
        if (rc != YEYE_OK) { free(bundle); return rc; }
    }
    free(bundle);
    if (!yeye__ort_tensor(o, nt->det_in, s_det_in, 4, &nt->v_det_in, err, n) ||
        !yeye__ort_tensor(o, nt->det_box, s_det_box, 3, &nt->v_det_box, err, n) ||
        !yeye__ort_tensor(o, nt->det_score, s_det_sc, 3, &nt->v_det_score, err, n) ||
        !yeye__ort_tensor(o, nt->lm_in, s_lm_in, 4, &nt->v_lm_in, err, n) ||
        !yeye__ort_tensor(o, nt->lm_out, s_lm_out, 4, &nt->v_lm_out, err, n) ||
        !yeye__ort_tensor(o, &nt->lm_pres, s_lm_p, 4, &nt->v_lm_pres, err, n) ||
        !yeye__ort_tensor(o, &nt->lm_tongue, s_lm_t, 2, &nt->v_lm_tongue, err, n) ||
        !yeye__ort_tensor(o, nt->emb_in, s_emb_in, 4, &nt->v_emb_in, err, n) ||
        !yeye__ort_tensor(o, nt->emb, s_emb, 2, &nt->v_emb_out, err, n) ||
        !yeye__ort_tensor(o, &nt->emb_w, s_emb_w, 2, &nt->v_emb_w, err, n))
        return YEYE_ERR_SYMBOL;
    return YEYE_OK;
}

YEYE__CAM_FN void yeye__cam_net_close(yeye__cam_net* nt) {
    yeye__ort* o = &nt->ort;
    void* v[10];
    int i;
    if (!o->have) return;
    v[0] = nt->v_det_in; v[1] = nt->v_det_box; v[2] = nt->v_det_score; v[3] = nt->v_lm_in; v[4] = nt->v_lm_out;
    v[5] = nt->v_lm_pres; v[6] = nt->v_lm_tongue; v[7] = nt->v_emb_in; v[8] = nt->v_emb_out; v[9] = nt->v_emb_w;
    for (i = 0; i < 10; i++) if (v[i]) YEYE__ORT(o, yeye__ort_release_t, RELEASE_VALUE)(v[i]);
    if (nt->s_det) YEYE__ORT(o, yeye__ort_release_t, RELEASE_SESSION)(nt->s_det);
    if (nt->s_lm) YEYE__ORT(o, yeye__ort_release_t, RELEASE_SESSION)(nt->s_lm);
    if (nt->s_emb) YEYE__ORT(o, yeye__ort_release_t, RELEASE_SESSION)(nt->s_emb);
    nt->v_det_in = nt->v_det_box = nt->v_det_score = nt->v_lm_in = nt->v_lm_out = NULL;
    nt->v_lm_pres = nt->v_lm_tongue = nt->v_emb_in = nt->v_emb_out = nt->v_emb_w = NULL;
    nt->s_det = nt->s_lm = nt->s_emb = NULL;
}

static int yeye__cam_run(yeye__cam_net* nt, void* s, const char* in_name, void* in, int nout, const char* const* out_names,
                         void** outs, char* err, size_t n) {
    yeye__ort* o = &nt->ort;
    const void* ins[1];
    ins[0] = in;
    return yeye__ort_ok(o, YEYE__ORT(o, yeye__ort_run_t, RUN)(s, NULL, &in_name, ins, 1, out_names, (size_t)nout, outs), "Run",
                        err, n);
}

YEYE__CAM_FN int yeye__cam_detect(yeye__cam_net* nt, const yeye__cam_img* im, yeye__cam_rect* r, float* score, char* err,
                                  size_t n) {
    static const char* const outs[2] = { "regressors", "classificators" };
    void* ov[2];
    double S = im->w > im->h ? im->w : im->h;
    ov[0] = nt->v_det_box; ov[1] = nt->v_det_score;
    /* letterboxed: the long side fills 128, zeros pad the short one */
    yeye__cam_warp(im, im->w / 2.0, im->h / 2.0, S, S, 0.0, YEYE__CAM_DET_SZ, 0, 2.0f / 255.0f, -1.0f, nt->det_in);
    if (!yeye__cam_run(nt, nt->s_det, "input", nt->v_det_in, 2, outs, ov, err, n)) return -1;
    return yeye__cam_decode(nt, im->w, im->h, r, score);
}

YEYE__CAM_FN int yeye__cam_landmarks(yeye__cam_net* nt, const yeye__cam_img* im, const yeye__cam_rect* r, float* lm,
                                     float* presence, char* err, size_t n) {
    static const char* const outs[3] = { "Identity", "Identity_1", "Identity_2" };
    void* ov[3];
    float p;
    ov[0] = nt->v_lm_out; ov[1] = nt->v_lm_pres; ov[2] = nt->v_lm_tongue;
    yeye__cam_warp(im, r->cx * (double)im->w, r->cy * (double)im->h, r->w * (double)im->w, r->h * (double)im->h, r->rot,
                   YEYE__CAM_LM_SZ, 1, 1.0f / 255.0f, 0.0f, nt->lm_in);
    if (!yeye__cam_run(nt, nt->s_lm, "input", nt->v_lm_in, 3, outs, ov, err, n)) return -1;
    p = nt->lm_pres;
    p = p < -100.0f ? -100.0f : p > 100.0f ? 100.0f : p;
    *presence = (p == p) ? 1.0f / (1.0f + expf(-p)) : 0.0f;
    yeye__cam_project(nt->lm_out, r, lm);
    return *presence >= 0.5f;
}

YEYE__CAM_FN int yeye__cam_embed(yeye__cam_net* nt, const uint8_t* strip, float* emb, float* w, char* err, size_t n) {
    static const char* const outs[2] = { "embedding", "cal_weight" };
    void* ov[2];
    int i;
    ov[0] = nt->v_emb_out; ov[1] = nt->v_emb_w;
    for (i = 0; i < YEYE__CAM_STRIP; i++) nt->emb_in[i] = (float)strip[i];
    if (!yeye__cam_run(nt, nt->s_emb, "eye_image", nt->v_emb_in, 2, outs, ov, err, n)) return -1;
    memcpy(emb, nt->emb, sizeof nt->emb);
    *w = nt->emb_w;
    return 0;
}

/* One frame through the face stages: the detector when no face is tracked,
 * the landmarks, the strip (out->strip_ok). stream: track from the last
 * frame's landmarks and smooth (MediaPipe's VIDEO and LIVE_STREAM modes);
 * else detect on every frame with no smoothing (IMAGE mode). gray: W * H
 * bytes of scratch. 0, or -1 with err when ORT fails. */
YEYE__CAM_FN int yeye__cam_front(yeye__cam_net* nt, yeye__cam_track* tr, const yeye__cam_img* im, int64_t t_ns, int stream,
                                 uint8_t* gray, yeye__cam_clahe_mem* cm, yeye__cam_out* out, char* err, size_t n) {
    /* the stage times are costs: the real counter, as ysp/rt.h's virtual
     * clock stands still between the driver's waits and read 0 (v0.6.3) */
    int64_t t0 = yrt_real_ns(), t1;
    float raw[3 * YEYE__CAM_NLM];
    int k, rc;
    for (k = 0; k < YEYE__CAM_T_N; k++) out->t_stage[k] = -1;
    out->face = out->strip_ok = out->detected = 0;
    out->presence = out->det_score = 0.0f;
    if (!stream || !tr->have_rect) {
        rc = yeye__cam_detect(nt, im, &tr->rect, &out->det_score, err, n);
        t1 = yrt_real_ns();
        out->t_stage[YEYE__CAM_T_DET] = t1 - t0;
        t0 = t1;
        if (rc < 0) return -1;
        out->detected = 1;
        tr->have_rect = rc;
        if (!rc) { if (stream) yeye__cam_smooth_reset(&tr->sm); return 0; }
    }
    rc = yeye__cam_landmarks(nt, im, &tr->rect, raw, &out->presence, err, n);
    t1 = yrt_real_ns();
    out->t_stage[YEYE__CAM_T_LM] = t1 - t0;
    t0 = t1;
    if (rc < 0) return -1;
    if (!rc) {
        tr->have_rect = 0;
        if (stream) yeye__cam_smooth_reset(&tr->sm);
        return 0;
    }
    out->face = 1;
    yeye__cam_lm_rect(raw, im->w, im->h, &tr->rect);
    memcpy(out->lm, raw, sizeof raw);
    if (stream) yeye__cam_smooth_apply(&tr->sm, out->lm, im->w, im->h, t_ns);
    {
        float lm2[2 * YEYE__CAM_NLM];
        for (k = 0; k < YEYE__CAM_NLM; k++) { lm2[2 * k] = out->lm[3 * k]; lm2[2 * k + 1] = out->lm[3 * k + 1]; }
        out->strip_ok = yeye__cam_strip(im, lm2, gray, cm, out->strip, &out->box, &out->mean, &out->sd);
    }
    out->t_stage[YEYE__CAM_T_STRIP] = yrt_real_ns() - t0;
    return 0;
}

/* One frame through the whole pipeline: the face stages, then the embedding
 * when there is a strip. 0, or -1 with err when ORT fails. */
YEYE__CAM_FN int yeye__cam_frame(yeye__cam_net* nt, yeye__cam_track* tr, const yeye__cam_img* im, int64_t t_ns, int stream,
                                 uint8_t* gray, yeye__cam_clahe_mem* cm, yeye__cam_out* out, char* err, size_t n) {
    int64_t t0;
    if (yeye__cam_front(nt, tr, im, t_ns, stream, gray, cm, out, err, n) < 0) return -1;
    if (!out->strip_ok) return 0;
    t0 = yrt_real_ns();
    if (yeye__cam_embed(nt, out->strip, out->emb, &out->cal_weight, err, n) < 0) return -1;
    out->t_stage[YEYE__CAM_T_EMB] = yrt_real_ns() - t0;
    return 0;
}

/* --- the backend (YEYE_BACKEND_WEBCAM) --------------------------------------------- */

#define YEYE__CAM_RING    32     /* results from the worker to the reader    */
/* the stage histograms (v0.4.0): 512 buckets of 0.1 ms to 51.2 ms, then 511
 * of 1 ms to 562.2 ms, then one for the rest. 4 KB a stage, as the one
 * range of 0.1 ms buckets to 102.4 ms before, which a browser's 88 ms
 * embedding overran: its p99 read 102.4 ms, below the mean */
#define YEYE__CAM_HIST    1024
#define YEYE__CAM_HIST_FINE 512
#define YEYE__CAM_PTS     13     /* the largest grid                         */
#define YEYE__CAM_FRESH   4      /* the mailbox's middle slot is new         */
#define YEYE__CAM_MAX_ROWS 8192  /* the fit: 8192 x 128 x 128 / 2 multiply-adds */

/* saccade.js's grids (grids.ts): defaultGrid13 and validationGrid9, as
 * fractions of the display */
static const float yeye__cam_grid13[2 * 13] = {
    0.05f, 0.05f, 0.5f, 0.05f, 0.95f, 0.05f, 0.05f, 0.5f, 0.5f, 0.5f, 0.95f, 0.5f, 0.05f, 0.95f, 0.5f, 0.95f,
    0.95f, 0.95f, 0.275f, 0.275f, 0.725f, 0.275f, 0.275f, 0.725f, 0.725f, 0.725f
};
static const float yeye__cam_grid9[2 * 9] = {
    0.15f, 0.15f, 0.5f, 0.15f, 0.85f, 0.15f, 0.15f, 0.5f, 0.5f, 0.5f, 0.85f, 0.5f, 0.15f, 0.85f, 0.5f, 0.85f, 0.85f, 0.85f
};

typedef struct yeye__cam_slot {
    uint8_t* px;
    int      w, h, pitch, format;
    int64_t  t_ns, fed_ns;
} yeye__cam_slot;

typedef struct yeye__cam_res {
    int64_t  t_ns, fed_ns, taken_ns, done_ns, queue_ns;   /* queue_ns: -1 with one worker or no strip */
    int64_t  t_stage[YEYE__CAM_T_N];
    uint32_t seq;
    int      face, strip_ok, detected;
    float    presence, cal_weight;
    float    emb[128];
} yeye__cam_res;

/* A frame from the face worker to the embedder (two workers, v0.4.0). */
typedef struct yeye__cam_job {
    int64_t  t_ns, fed_ns, taken_ns, ready_ns;
    int64_t  t_stage[YEYE__CAM_T_N];
    int      face, strip_ok, detected;
    float    presence;
    uint8_t  strip[YEYE__CAM_STRIP];
} yeye__cam_job;

typedef struct yeye__cam_hist {
    uint32_t b[YEYE__CAM_HIST];
    uint64_t n;
    double   sum_ms;
    int64_t  max_ns;
} yeye__cam_hist;

typedef struct yeye__cam_proc {
    int      what, phase, n, idx;   /* phase: 0 none, 1 targets, 2 the last frames,
                                     * 4 the fit on the worker, 3 RESULT */
    const float* grid;              /* CALIBRATE, VALIDATE; NULL for DRIFT    */
    float    tx[YEYE__CAM_PTS], ty[YEYE__CAM_PTS];   /* the targets, display px */
    int64_t  cap0[YEYE__CAM_PTS];   /* each target's capture start            */
    uint8_t  acc[YEYE__CAM_PTS];    /* yeye_cal_accept() started its capture  */
    float    new_dx, new_dy;        /* DRIFT: the offset it found              */
    int64_t  wait_until, last_t;
    uint32_t seq;
    int      late;                  /* phase 2: past wait_until, results unread */
    int      rows;
    int      pt_rows[YEYE__CAM_PTS];
    double   vsx[YEYE__CAM_PTS], vsy[YEYE__CAM_PTS];
    uint32_t fit_ticket;            /* phase 4: the worker's fit asked for     */
    int      result;
    float    err_mean, err_max;
    char     msg[256];
} yeye__cam_proc;

/* The fit, on the worker: the reader fills the inputs and raises fit_req;
 * the worker answers in fit_done (release and acquire order the rest). */
typedef struct yeye__cam_fit {
    int          rows, n;
    const float* grid;
    float        lambda;
    int          screen_w, screen_h;
    int          rc;                /* the worker's: 0, or -1 when the fit failed */
    int64_t      ns;                /* its time                                */
    double       sx[YEYE__CAM_PTS], sy[YEYE__CAM_PTS];   /* the fit's own frames' gaze sums */
} yeye__cam_fit;

typedef struct yeye__camb_t {
    yeye_cam_desc  cd;
    char           model_dir[YEYE_PATH_MAX];
    yeye__ort      ort;            /* the library and its table (load)          */
    yeye__cam_net* net;            /* the sessions (each connect)               */
    /* one allocation at load: the frames, the gray scratch, the calibration */
    unsigned char* mem;
    uint8_t*       gray;
    float*         row_e;          /* max_rows x 128                            */
    float*         row_w;
    float*         row_tx;
    float*         row_ty;
    int*           row_pt;
    double*        row_wd;
    double*        scratch;        /* 128 x 128 + 5 x 128                        */
    /* the mailbox: a triple buffer; the feeder owns back, the worker front */
    yeye__cam_slot slot[3];
    int            back, front;
    unsigned char  pad0_[64];
    volatile int32_t mid;
    volatile uint32_t fed, refused, dropped;
    volatile uint32_t gone;        /* yeye_cam_lost(): the camera will not come back */
    char           gone_why[128];  /* written under the claim before gone      */
    /* a gap in the feed (v0.4.2): the feeder's, under the claim; the
     * reader copies gap_w between two equal even gap_seq */
    int64_t        feed_last_t;    /* the newest capture time fed               */
    volatile uint32_t gap_seq;
    volatile uint64_t gap_w[2];    /* the gap's last capture before, first after */
    unsigned char  pad1_[64];
    /* the worker */
    yeye__mem64    th;
    int            started;
    volatile uint32_t stop, running, failed;
    char           werr[256];
    uint32_t       wseq;
    yeye__cam_track tr;
    yeye__cam_clahe_mem cm;
    yeye__cam_out  out;
    /* the embedder (two workers): the face worker fills job and raises
     * job_full; the embedder copies it to bjob and lowers it. The times for
     * the face worker's start: microseconds of yrt_real_ns() since t_base,
     * compared as int32 differences (the real counter: pacing, v0.6.3) */
    unsigned char  pad4_[64];
    volatile uint32_t job_full;
    volatile uint32_t emb_free_us;    /* when the embedder is expected free  */
    volatile uint32_t front_avg_us;   /* the face stages' running mean       */
    volatile uint32_t bfailed;
    unsigned char  pad5_[48];
    int64_t        t_base;
    uint32_t       emb_avg_us;        /* the embedder's own                  */
    int            two, started2;
    yeye__mem64    th2;
    char           berr[256];
    float          bemb[128];
    yeye__cam_job  job, bjob;
    /* the results: the worker writes head, the reader tail */
    unsigned char  pad2_[64];
    volatile uint32_t r_head;
    unsigned char  pad3_[60];
    volatile uint32_t r_tail, r_lost;
    yeye__cam_res  ring[YEYE__CAM_RING];
    volatile uint32_t fit_req, fit_done;
    yeye__cam_fit  fit;
    /* the reader's */
    float          kernel[256], kernel_new[256];
    float          off_x, off_y;   /* a kept drift check's offset, after the map */
    int            have_kernel, have_new, recording, told;
    yeye__cam_proc proc;
    yeye__cam_hist hist[YEYE_CAM_STAGES];
    uint64_t       processed, faces, stalls;
    int64_t        latency_ns;
    int64_t        stall_ns;       /* desc.silent_ns: a gap this long is a stall */
    uint32_t       gap_seen;       /* gap_seq when the reader took the last gap */
    uint32_t       seen_fed;       /* fed as the reader last saw it, and when   */
    int64_t        seen_fed_t;
    int64_t        stalled_since;  /* 0, or seen_fed_t when the stall was seen   */
    int            gap_counted, told_gone;
    yeye_cam_stats snap;           /* under yeye__mx(e)                        */
} yeye__camb_t;

typedef char yeye__cam_fits[sizeof(yeye__camb_t) <= YEYE_BACKEND_BYTES ? 1 : -1];

static yeye__camb_t* yeye__camb(yeye_tracker* e) { return (yeye__camb_t*)(void*)e->bmem.b; }

/* bytes per pixel and the offsets of R, G, B; 0 for an unknown format */
static int yeye__cam_fmt(int format, int* r, int* g, int* b) {
    switch (format) {
    case YEYE_PIX_RGB24:  *r = 0; *g = 1; *b = 2; return 3;
    case YEYE_PIX_BGR24:  *r = 2; *g = 1; *b = 0; return 3;
    case YEYE_PIX_RGBA32: *r = 0; *g = 1; *b = 2; return 4;
    case YEYE_PIX_BGRA32: *r = 2; *g = 1; *b = 0; return 4;
    default:              *r = *g = *b = 0; return 0;
    }
}

/* 0 when the frame can be fed to an instance taking at most max_w x max_h. */
YEYE__CAM_FN int yeye__cam_frame_check(const yeye_frame* f, int max_w, int max_h) {
    int r, g, b, bpp;
    if (!f || !f->pixels || f->w < 1 || f->h < 1 || f->w > max_w || f->h > max_h) return YEYE_ERR_ARG;
    bpp = yeye__cam_fmt(f->format, &r, &g, &b);
    if (!bpp || f->pitch < f->w * bpp) return YEYE_ERR_ARG;
    return YEYE_OK;
}

static void yeye__cam_hist_add(yeye__cam_hist* h, int64_t ns) {
    int64_t k = ns / 100000;
    if (ns < 0) return;
    if (k >= YEYE__CAM_HIST_FINE) k = YEYE__CAM_HIST_FINE + (ns - YEYE__CAM_HIST_FINE * 100000) / 1000000;
    h->b[k >= YEYE__CAM_HIST ? YEYE__CAM_HIST - 1 : k]++;
    h->n++;
    h->sum_ms += (double)ns / 1e6;
    if (ns > h->max_ns) h->max_ns = ns;
}

static double yeye__cam_hist_q(const yeye__cam_hist* h, double q) {
    uint64_t want = (uint64_t)ceil(q * (double)h->n), seen = 0;
    int k;
    if (h->n == 0) return NAN;
    if (want < 1) want = 1;
    for (k = 0; k < YEYE__CAM_HIST - 1; k++) {
        double top;
        seen += h->b[k];
        if (seen < want) continue;
        /* the bucket's top, an upper bound; never above the largest time */
        top = k < YEYE__CAM_HIST_FINE ? (k + 1) * 0.1 : YEYE__CAM_HIST_FINE * 0.1 + (k + 1 - YEYE__CAM_HIST_FINE);
        return top < (double)h->max_ns / 1e6 ? top : (double)h->max_ns / 1e6;
    }
    /* the last bucket has no top: the largest time bounds it */
    return (double)h->max_ns / 1e6;
}

/* --- the worker --- */

static void yeye__cam_fit_run(yeye_tracker* e);

/* The newest result into the reader's ring; the one writer is the worker
 * (one worker) or the embedder (two). */
static void yeye__cam_put(yeye_tracker* e, const yeye__cam_job* j, int strip_ok, const float* emb, float w,
                          int64_t emb_ns, int64_t queue_ns) {
    yeye__camb_t* b = yeye__camb(e);
    uint32_t head = b->r_head;
    yeye__cam_res* r;
    if (head - yeye__ld(&b->r_tail) >= YEYE__CAM_RING) { yeye__st(&b->r_lost, b->r_lost + 1u); return; }
    r = &b->ring[head % YEYE__CAM_RING];
    r->t_ns = j->t_ns;
    r->fed_ns = j->fed_ns;
    r->taken_ns = j->taken_ns;
    r->done_ns = yrt_real_ns();
    r->queue_ns = queue_ns;
    memcpy(r->t_stage, j->t_stage, sizeof r->t_stage);
    r->t_stage[YEYE__CAM_T_EMB] = emb_ns;
    r->seq = ++b->wseq;
    r->face = j->face;
    r->strip_ok = strip_ok;
    r->detected = j->detected;
    r->presence = j->presence;
    r->cal_weight = strip_ok ? w : NAN;
    if (strip_ok) memcpy(r->emb, emb, sizeof r->emb);
    yeye__st(&b->r_head, head + 1u);
}

static uint32_t yeye__cam_us(const yeye__camb_t* b) { return (uint32_t)((yrt_real_ns() - b->t_base) / 1000); }

/* a running mean with weight 1/8; the first value sets it */
static uint32_t yeye__cam_avg(uint32_t avg, int64_t ns) {
    int64_t us = ns / 1000;
    if (us < 0) us = 0;
    if (us > 10000000) us = 10000000;
    return avg ? (uint32_t)((7 * (int64_t)avg + us) / 8) : (uint32_t)(us ? us : 1);
}

/* The worker: the face stages and the fit; with one worker the embedding
 * too. With two, it takes a new frame only when the embedder has taken the
 * last one and its strip would be ready about when the embedder frees: a
 * frame taken earlier would only wait in job, and get older. */
static void yeye__cam_work(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    while (!yeye__ld(&b->stop) && !yeye__ld(&b->bfailed)) {
        int32_t m = (int32_t)yeye__ld((volatile uint32_t*)(void*)&b->mid);
        yeye__cam_slot* s;
        yeye__cam_img im;
        yeye__cam_job* j = &b->job;
        int64_t taken;
        int rc;
        yeye__cam_fit_run(e);
        if (!(m & YEYE__CAM_FRESH) ||
            (b->two && (yeye__ld(&b->job_full) ||
                        (int32_t)(yeye__ld(&b->emb_free_us) - yeye__cam_us(b)) > (int32_t)yeye__ld(&b->front_avg_us)))) {
            /* an OS sleep: a frame waits at most this long, and an idle
             * worker costs nothing */
            yeye__nap(YRT_US(500));
            continue;
        }
        b->front = yeye__xchg(&b->mid, b->front) & 3;
        s = &b->slot[b->front];
        /* taken_ns, ready_ns, done_ns and fed_ns time the stages (a cost
         * and the pacing): the real counter, v0.6.3 */
        taken = yrt_real_ns();
        im.p = s->px;
        im.w = s->w;
        im.h = s->h;
        im.pitch = s->pitch;
        im.bpp = yeye__cam_fmt(s->format, &im.r, &im.g, &im.b);
        if (!b->two) {
            rc = yeye__cam_frame(b->net, &b->tr, &im, s->t_ns, !b->cd.image_mode, b->gray, &b->cm, &b->out, b->werr,
                                 sizeof b->werr);
            if (rc < 0) { yeye__st(&b->failed, 1u); break; }
            j->t_ns = s->t_ns;
            j->fed_ns = s->fed_ns;
            j->taken_ns = taken;
            memcpy(j->t_stage, b->out.t_stage, sizeof j->t_stage);
            j->face = b->out.face;
            j->detected = b->out.detected;
            j->presence = b->out.presence;
            yeye__cam_put(e, j, b->out.strip_ok, b->out.emb, b->out.cal_weight, b->out.t_stage[YEYE__CAM_T_EMB], -1);
            continue;
        }
        rc = yeye__cam_front(b->net, &b->tr, &im, s->t_ns, !b->cd.image_mode, b->gray, &b->cm, &b->out, b->werr,
                             sizeof b->werr);
        if (rc < 0) { yeye__st(&b->failed, 1u); break; }
        /* job is the worker's: the embedder lowered job_full after its copy */
        j->t_ns = s->t_ns;
        j->fed_ns = s->fed_ns;
        j->taken_ns = taken;
        memcpy(j->t_stage, b->out.t_stage, sizeof j->t_stage);
        j->face = b->out.face;
        j->strip_ok = b->out.strip_ok;
        j->detected = b->out.detected;
        j->presence = b->out.presence;
        if (b->out.strip_ok) memcpy(j->strip, b->out.strip, sizeof j->strip);
        j->ready_ns = yrt_real_ns();
        if (b->out.strip_ok)
            yeye__st(&b->front_avg_us, yeye__cam_avg(yeye__ld(&b->front_avg_us), j->ready_ns - taken));
        yeye__st(&b->job_full, 1u);
    }
    yeye__st(&b->running, 0u);
}

/* The embedder (two workers): each frame the worker hands over, in order,
 * through the embedding model to the reader's ring. */
static void yeye__cam_embedder(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    while (!yeye__ld(&b->stop) && !yeye__ld(&b->failed)) {
        yeye__cam_job* j = &b->bjob;
        int64_t t0, emb_ns = -1, queue_ns;
        float w = NAN;
        if (!yeye__ld(&b->job_full)) {
            yeye__nap(YRT_US(500));
            continue;
        }
        memcpy(j, &b->job, sizeof *j);
        yeye__st(&b->job_full, 0u);
        queue_ns = j->strip_ok ? yrt_real_ns() - j->ready_ns : -1;
        t0 = yrt_real_ns();
        if (j->strip_ok) {
            yeye__st(&b->emb_free_us, yeye__cam_us(b) + b->emb_avg_us);
            if (yeye__cam_embed(b->net, j->strip, b->bemb, &w, b->berr, sizeof b->berr) < 0) {
                yeye__st(&b->bfailed, 1u);
                break;
            }
            emb_ns = yrt_real_ns() - t0;
            b->emb_avg_us = yeye__cam_avg(b->emb_avg_us, emb_ns);
            yeye__st(&b->emb_free_us, yeye__cam_us(b));
        }
        yeye__cam_put(e, j, j->strip_ok, b->bemb, w, emb_ns, queue_ns);
    }
    yeye__st(&b->running, 0u);
}

#if defined(_WIN32)
static DWORD WINAPI yeye__cam_thread(LPVOID arg) { yeye__cam_work((yeye_tracker*)arg); return 0; }
static DWORD WINAPI yeye__cam_thread2(LPVOID arg) { yeye__cam_embedder((yeye_tracker*)arg); return 0; }
#else
static void* yeye__cam_thread(void* arg) { yeye__cam_work((yeye_tracker*)arg); return NULL; }
static void* yeye__cam_thread2(void* arg) { yeye__cam_embedder((yeye_tracker*)arg); return NULL; }
#endif

/* One thread, SCHED_OTHER by explicit attributes (and the connect helper's
 * no-real-time filter and CPUs, which a thread inherits); 0 when it did
 * not start. */
#if defined(_WIN32)
static int yeye__cam_spawn(yeye__mem64* th, LPTHREAD_START_ROUTINE fn, yeye_tracker* e) {
    HANDLE h = CreateThread(NULL, 0, fn, e, 0, NULL);
    if (!h) return 0;
    memcpy(th->b, &h, sizeof h);
    return 1;
}
static void yeye__cam_reap(yeye__mem64* th) {
    HANDLE h;
    memcpy(&h, th->b, sizeof h);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
#else
static int yeye__cam_spawn(yeye__mem64* th, void* (*fn)(void*), yeye_tracker* e) {
    pthread_t t;
    pthread_attr_t a;
    struct sched_param sp;
    int made = 0;
    memset(&sp, 0, sizeof sp);
    if (pthread_attr_init(&a) != 0) return 0;
    if (pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED) == 0 &&
        pthread_attr_setschedpolicy(&a, SCHED_OTHER) == 0 && pthread_attr_setschedparam(&a, &sp) == 0)
        made = pthread_create(&t, &a, fn, e) == 0;
    pthread_attr_destroy(&a);
    if (made) memcpy(th->b, &t, sizeof t);
    return made;
}
static void yeye__cam_reap(yeye__mem64* th) {
    pthread_t t;
    memcpy(&t, th->b, sizeof t);
    pthread_join(t, NULL);
}
#endif

/* The workers, from the connect helper: the face worker, then (two
 * workers) the embedder. */
static int yeye__cam_start(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__st(&b->stop, 0u);
    yeye__st(&b->failed, 0u);
    yeye__st(&b->bfailed, 0u);
    yeye__st(&b->job_full, 0u);
    yeye__st(&b->front_avg_us, 0u);
    b->emb_avg_us = 0;
    b->t_base = yrt_real_ns();
    yeye__st(&b->emb_free_us, 0u);
    b->two = b->cd.workers != 1;
    yeye__st(&b->running, 1u);
    if (!yeye__cam_spawn(&b->th, yeye__cam_thread, e)) { yeye__st(&b->running, 0u); return 0; }
    b->started = 1;
    if (b->two) {
        if (!yeye__cam_spawn(&b->th2, yeye__cam_thread2, e)) {
            yeye__st(&b->stop, 1u);
            yeye__cam_reap(&b->th);
            b->started = 0;
            yeye__st(&b->running, 0u);
            return 0;
        }
        b->started2 = 1;
    }
    return 1;
}

static void yeye__cam_join(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    if (!b->started) return;
    yeye__st(&b->stop, 1u);
    yeye__cam_reap(&b->th);
    if (b->started2) yeye__cam_reap(&b->th2);
    b->started = b->started2 = 0;
}

/* --- the entries --- */

static int yeye__cam_load(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    char envbuf[YEYE_PATH_MAX];
    const char* dir;
    size_t frame, total, off = 0, gray, rows;
    int rc, i;
    memset(b, 0, sizeof *b);
    if (e->d.screen_w <= 0 || e->d.screen_h <= 0) {
        snprintf(e->err, sizeof e->err, "ysp_eye: the webcam needs desc.screen_w and screen_h (its gaze is display pixels)");
        return YEYE_ERR_ARG;
    }
    if (e->d.cam) b->cd = *e->d.cam;
    dir = b->cd.model_dir && b->cd.model_dir[0] ? b->cd.model_dir : yeye__env("YSP_EYE_CAM_MODELS", envbuf, sizeof envbuf);
    if (!dir || !dir[0]) {
        snprintf(e->err, sizeof e->err, "ysp_eye: no model folder: set desc.cam->model_dir or YSP_EYE_CAM_MODELS "
                                        "(tools/vendor_eye_cam.py --write)");
        return YEYE_ERR_ARG;
    }
    snprintf(b->model_dir, sizeof b->model_dir, "%s", dir);
    b->cd.model_dir = b->model_dir;
    if (b->cd.max_w == 0) b->cd.max_w = 1280;
    if (b->cd.max_h == 0) b->cd.max_h = 720;
    if (b->cd.threads == 0) b->cd.threads = 2;
    if (b->cd.settle_ns == 0) b->cd.settle_ns = YRT_S(1);
    if (b->cd.capture_ns == 0) b->cd.capture_ns = YRT_MS(500);
    if (b->cd.lambda == 0.0f) b->cd.lambda = 3.0f;
    if (b->cd.max_rows == 0) b->cd.max_rows = 2048;
    if (b->cd.max_w < 16 || b->cd.max_h < 16 || b->cd.max_w > 8192 || b->cd.max_h > 8192 || b->cd.threads < 1 ||
        b->cd.threads > 64 || b->cd.settle_ns < 0 || b->cd.capture_ns <= 0 || !(b->cd.lambda > 0.0f && b->cd.lambda < 1e9f) ||
        b->cd.max_rows < 16 || b->cd.max_rows > YEYE__CAM_MAX_ROWS || !(b->cd.ppd >= 0.0f && b->cd.ppd < 1e6f) ||
        b->cd.workers < 0 || b->cd.workers > 2) {
        snprintf(e->err, sizeof e->err, "ysp_eye: desc.cam: max_w and max_h 16 to 8192, threads 1 to 64, settle_ns >= 0, "
                                        "capture_ns > 0, lambda > 0, max_rows 16 to 8192, ppd >= 0, workers 0 to 2");
        return YEYE_ERR_ARG;
    }
    rc = yeye__ort_load(&b->ort, b->cd.ort_api_base, e->d.lib_path, e->info.lib_path, sizeof e->info.lib_path, e->err,
                        sizeof e->err);
    if (rc != YEYE_OK) return rc;
    snprintf(e->info.lib, sizeof e->info.lib, "onnxruntime %s", b->ort.version);
    /* one allocation for the instance's life: 64-byte aligned pieces */
    frame = ((size_t)b->cd.max_w * (size_t)b->cd.max_h * 4u + 63u) & ~(size_t)63u;
    gray = ((size_t)b->cd.max_w * (size_t)b->cd.max_h + 63u) & ~(size_t)63u;
    rows = (size_t)b->cd.max_rows;
    total = 3 * frame + gray + rows * (128 + 4) * sizeof(float) + rows * sizeof(int) + rows * sizeof(double) +
            (128 * 128 + 5 * 128) * sizeof(double) + 8 * 64;
    b->mem = (unsigned char*)malloc(total);
    if (!b->mem) {
        snprintf(e->err, sizeof e->err, "ysp_eye: no memory for the webcam's %zu bytes", total);
        return YEYE_ERR_STATE;
    }
#define YEYE__CAM_TAKE(T, ptr, n)                                                          \
    do {                                                                                    \
        off = (off + 63u) & ~(size_t)63u;                                                   \
        ptr = (T*)(void*)(b->mem + off);                                                    \
        off += (size_t)(n) * sizeof(T);                                                     \
    } while (0)
    for (i = 0; i < 3; i++) YEYE__CAM_TAKE(uint8_t, b->slot[i].px, frame);
    YEYE__CAM_TAKE(uint8_t, b->gray, gray);
    YEYE__CAM_TAKE(float, b->row_e, rows * 128);
    YEYE__CAM_TAKE(float, b->row_w, rows);
    YEYE__CAM_TAKE(float, b->row_tx, rows);
    YEYE__CAM_TAKE(float, b->row_ty, rows);
    YEYE__CAM_TAKE(int, b->row_pt, rows);
    YEYE__CAM_TAKE(double, b->row_wd, rows);
    YEYE__CAM_TAKE(double, b->scratch, 128 * 128 + 5 * 128);
#undef YEYE__CAM_TAKE
    b->back = 0;
    b->mid = 1;
    b->front = 2;
    /* frames stop when the caller's loop or camera does, not the link: a
     * stall is a GAP record and the session goes on (no LOST, no reload of
     * the models, the recording and a calibration kept) */
    b->stall_ns = e->d.silent_ns;
    e->d.silent_ns = -1;
    return YEYE_OK;
}

static void yeye__cam_unload(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    int i;
    /* a feed that saw the gate open holds the claim until it is done with
     * bmem: once the claim is had here, no feed can touch bmem again */
    yeye__st(&e->feed_gate, 0u);
    for (i = 0; yeye__xchg(&e->feed_claim, 1) != 0; i++)
        if (i >= 64) yeye__nap(YRT_US(50));
    (void)yeye__xchg(&e->feed_claim, 0);
    free(b->mem);
    b->mem = NULL;
    /* the runtime stays loaded (yeye__ort_env_close says why) */
    memset(&b->ort, 0, sizeof b->ort);
}

static void yeye__cam_hex(const uint8_t* d, int n, char* out) {
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) { out[2 * i] = hx[d[i] >> 4]; out[2 * i + 1] = hx[d[i] & 15]; }
    out[2 * n] = '\0';
}

/* yeye_info.model from the embedding's SHA-256: a name for the files we
 * know (the published one; the float16 copy tools/eye_cam_fp16.py writes
 * from it for examples/web; from v0.5.0 its float16-storage copy, the
 * rigs' default from tools/vendor_eye_cam.py), else "sha256:" and 12 hex
 * digits. */
YEYE__CAM_FN void yeye__cam_model_name(const uint8_t sha[32], char* out, size_t n) {
    static const uint8_t emb_100[32] = { 0x5a, 0x1a, 0x11, 0x1e, 0x37, 0xf9, 0x7b, 0xd5, 0x0f, 0xcf, 0xfc,
                                         0xcb, 0xf6, 0x49, 0x8b, 0xf3, 0x77, 0x70, 0x0d, 0x27, 0xcd, 0x4e,
                                         0x3e, 0xa5, 0xbc, 0x5d, 0x23, 0x75, 0x41, 0xa3, 0xc7, 0x3a };
    static const uint8_t emb_100_fp16[32] = { 0x53, 0x34, 0x1c, 0x53, 0x2f, 0x61, 0x73, 0x7b, 0xbd, 0xd3, 0x31,
                                              0xa3, 0xec, 0x4e, 0x84, 0xb0, 0xd5, 0xa5, 0xdf, 0xd7, 0x81, 0xa9,
                                              0x1a, 0x80, 0x9a, 0x89, 0x3e, 0x66, 0xa4, 0x3b, 0x7b, 0x63 };
    static const uint8_t emb_100_fp16w[32] = { 0x46, 0x32, 0x8f, 0x2b, 0xc9, 0x53, 0xe8, 0x70, 0xd7, 0x17, 0x59,
                                               0x18, 0x76, 0xa4, 0x57, 0x76, 0xfc, 0x4c, 0x55, 0x2c, 0xee, 0x4c,
                                               0xf0, 0xc1, 0x00, 0x83, 0xf2, 0x18, 0xa7, 0xe6, 0x51, 0x8c };
    char hex[13];
    if (memcmp(sha, emb_100, 32) == 0) snprintf(out, n, "eye-embedding@1.0.0");
    else if (memcmp(sha, emb_100_fp16, 32) == 0) snprintf(out, n, "eye-embedding@1.0.0+fp16");
    else if (memcmp(sha, emb_100_fp16w, 32) == 0) snprintf(out, n, "eye-embedding@1.0.0+fp16w");
    else {
        yeye__cam_hex(sha, 6, hex);
        snprintf(out, n, "sha256:%s", hex);
    }
}

#if defined(__linux__)
/* A CPU list as the kernel writes it ("0-3,8\n") into m, read one byte at
 * a time: no buffer to cut a number at its end. CPUs past words x bits are
 * left out. 0 when the file cannot be read or is not a list. */
static int yeye__cam_cpulist(const char* path, unsigned long* m, int words) {
    const long bits = 8 * (long)sizeof(unsigned long), cap = (long)words * bits;
    FILE* f = fopen(path, "r");
    long a = -1, v = -1, c;
    int ch, ok = 1;
    if (!f) return 0;
    for (;;) {
        ch = fgetc(f);
        if (ch >= '0' && ch <= '9') {
            v = (v < 0 ? 0 : v) * 10 + (ch - '0');
            if (v > 1L << 20) { ok = 0; break; }
        } else if (ch == '-' && v >= 0 && a < 0) {
            a = v;
            v = -1;
        } else if (ch == ',' || ch == '\n' || ch == EOF) {
            if (v >= 0) {
                long lo = a >= 0 ? a : v;
                for (c = lo; c <= v && c < cap; c++) m[c / bits] |= 1ul << (c % bits);
            } else if (a >= 0) {
                ok = 0;
            }
            a = v = -1;
            if (ch != ',') break;
        } else {
            ok = 0;
            break;
        }
    }
    fclose(f);
    return ok;
}

static int yeye__tids(int32_t* out, int cap);

/* The connect helper's CPUs before it makes the worker and the runtime's
 * pools, which inherit them (Linux only: Windows gives a new thread the
 * process's mask; macOS pins nothing). The helper has the opener's mask.
 * want (desc.cam.cpus), when it has a CPU, is taken as it is: -1 when the
 * kernel refuses it. Else the CPUs of the process's threads, without the
 * opener's and the isolated ones: never a CPU the process was not given (a
 * taskset at launch, a cgroup), only ones some thread of it may run on.
 * None left: the mask stays. Writes what it chose into txt. */
static int yeye__cam_affinity(const uint64_t* want, char* txt, size_t n) {
    enum { W = 1024 / (8 * sizeof(unsigned long)) };
    const int bits = 8 * (int)sizeof(unsigned long);
    unsigned long self[W], f[W], iso[W], t[W];
    int32_t tids[1024];
    int i, k, nself = 0, nf = 0, nt, have_want = 0, iso_ok;
    const char* note;
    memset(self, 0, sizeof self);
    memset(f, 0, sizeof f);
    memset(iso, 0, sizeof iso);
    for (i = 0; i < 1024; i++)
        if (want[i / 64] >> (i % 64) & 1u) { f[i / bits] |= 1ul << (i % bits); have_want = 1; }
    if (have_want) {
        if (syscall(SYS_sched_setaffinity, 0, sizeof f, f) < 0) {
            snprintf(txt, n, "desc.cam.cpus: the kernel refused it (none of its CPUs allowed)");
            return -1;
        }
        memset(f, 0, sizeof f);
        if (syscall(SYS_sched_getaffinity, 0, sizeof f, f) > 0)
            for (i = 0; i < W; i++) for (t[0] = f[i]; t[0]; t[0] &= t[0] - 1) nf++;
        snprintf(txt, n, "%d CPUs, desc.cam.cpus as the kernel allows it", nf);
        return 0;
    }
    snprintf(txt, n, "inherited");
    if (syscall(SYS_sched_getaffinity, 0, sizeof self, self) < 0) return 0;
    for (i = 0; i < W; i++) for (t[0] = self[i]; t[0]; t[0] &= t[0] - 1) nself++;
    /* the union of the threads' masks; more threads than tids holds only
     * leaves CPUs out */
    nt = yeye__tids(tids, 1024);
    for (k = 0; k < nt; k++) {
        memset(t, 0, sizeof t);
        if (syscall(SYS_sched_getaffinity, (long)tids[k], sizeof t, t) < 0) continue;
        for (i = 0; i < W; i++) f[i] |= t[i];
    }
    iso_ok = yeye__cam_cpulist("/sys/devices/system/cpu/isolated", iso, W);
    note = iso_ok ? "; cgroup-v2 isolated partitions not checked" : "; isolated CPUs unreadable";
    for (i = 0; i < W; i++) {
        f[i] &= ~(self[i] | iso[i]);
        for (t[0] = f[i]; t[0]; t[0] &= t[0] - 1) nf++;
    }
    if (nf == 0) {
        snprintf(txt, n, "inherited: no CPU of the process's threads besides the opener's %d%s", nself, note);
        return 0;
    }
    if (syscall(SYS_sched_setaffinity, 0, sizeof f, f) < 0) {
        snprintf(txt, n, "inherited: the kernel refused %d CPUs", nf);
        return 0;
    }
    snprintf(txt, n, "%d CPUs: the process's threads', without the opener's %d%s", nf, nself, note);
    return 0;
}
#endif

static int yeye__cam_connect(yeye_tracker* e, yeye_info* info) {
    static const char* const names[3] = { "face_detector.onnx", "face_landmarks.onnx", "eye_embedding.onnx" };
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_net* nt = (yeye__cam_net*)calloc(1, sizeof *nt);
    int64_t t;
    int rc, i;
    char aff[160];
    if (yeye__ld(&b->gone)) {
        /* yeye_cam_lost(): nothing to reload the models for */
        snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: the camera is gone: %.200s", b->gone_why);
        free(nt);
        return YEYE__FATAL;
    }
    if (!nt) { snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: no memory for the webcam's models"); return YEYE_ERR_STATE; }
#if defined(__linux__)
    /* before the runtime makes its pools: they and the worker inherit it */
    if (yeye__cam_affinity(b->cd.cpus, aff, sizeof aff) != 0) {
        snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: %s", aff);
        free(nt);
        return YEYE__FATAL;
    }
#else
    snprintf(aff, sizeof aff, "%s", "the process's (desc.cam.cpus is Linux only)");
#endif
    nt->ort = b->ort;
    rc = yeye__ort_env_open(&nt->ort, e->conn_err, sizeof e->conn_err);
    if (rc == YEYE_OK) rc = yeye__cam_net_open(nt, b->model_dir, b->cd.threads, e->conn_err, sizeof e->conn_err);
    if (rc != YEYE_OK) {
        yeye__cam_net_close(nt);
        yeye__ort_env_close(&nt->ort);
        free(nt);
        /* a missing or broken model does not mend itself: FAILED */
        return YEYE__FATAL;
    }
    t = yeye__now(e);
    for (i = 0; i < 3; i++) {
        char line[128];
        char hex[65];
        yeye__cam_hex(nt->sha[i], 32, hex);
        snprintf(line, sizeof line, "%s sha256:%s", names[i], hex);
        yeye__text(e, t, "model", line);
    }
    yeye__text(e, t, "cpus", aff);
    b->net = nt;
    memset(&b->tr, 0, sizeof b->tr);
    yeye__cam_smooth_reset(&b->tr.sm);
    b->r_head = b->r_tail = 0;
    b->told = 0;
    b->seen_fed = yeye__ld(&b->fed);
    b->seen_fed_t = yeye__now(e);
    b->stalled_since = 0;
    b->gap_counted = 0;
    /* a gap that ended while not connected is not this connection's stall
     * (one being written, odd, is) */
    b->gap_seen = yeye__ld(&b->gap_seq) & ~1u;
    if (!yeye__cam_start(e)) {
        snprintf(e->conn_err, sizeof e->conn_err, "ysp_eye: the webcam's worker thread did not start");
        b->net = NULL;
        yeye__cam_net_close(nt);
        yeye__ort_env_close(&nt->ort);
        free(nt);
        return YEYE_ERR_STATE;
    }
    info->kind = 0;
    info->eyes = YIN_EYE_BOTH;
    info->rate_hz = 0;
    info->units = YEYE_UNITS_SCREEN_PX;
    info->pupil_unit = YEYE_PUPIL_ARBITRARY;
    info->calibration = b->have_kernel != 0;
    info->dummy = false;
    yeye__cam_model_name(nt->sha[2], info->model, sizeof info->model);
    snprintf(info->lib, sizeof info->lib, "onnxruntime %s", nt->ort.version);
    return YEYE_OK;
}

static void yeye__cam_disconnect(yeye_tracker* e, int recording) {
    yeye__camb_t* b = yeye__camb(e);
    (void)recording;
    yeye__cam_join(e);
    /* the worker is stopped: a fit it did not answer will not come, and the
     * core has ended the procedure */
    yeye__st(&b->fit_done, b->fit_req);
    b->proc.phase = 0;
    b->have_new = 0;
    if (b->net) {
        yeye__cam_net_close(b->net);
        yeye__ort_env_close(&b->net->ort);
        free(b->net);
        b->net = NULL;
    }
    b->recording = 0;
}

static int yeye__cam_alive(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    /* one load, so the record and why name the same last words */
    uint32_t wfailed = yeye__ld(&b->failed);
    if ((wfailed || yeye__ld(&b->bfailed)) && !b->told) {
        /* the worker's (or the embedder's) last words, once */
        const char* last = wfailed ? b->werr : b->berr;
        b->told = 1;
        yeye__text(e, yeye__now(e), "error", last);
        /* a TIMEOUT in LOST names it, until a try gives its own */
        yeye__why(e, last);
    }
    if (yeye__ld(&b->gone)) {
        if (!b->told_gone) {
            b->told_gone = 1;
            yeye__text(e, yeye__now(e), "camera", b->gone_why);
        }
        return 0;
    }
    return yeye__ld(&b->running) && !yeye__ld(&b->failed) && !yeye__ld(&b->bfailed);
}

/* The device clock is ysp_rt: the feed's times are already on it. */
static int yeye__cam_probe(yeye_tracker* e, int bracket, int64_t* dev_ns, int64_t* t0, int64_t* t1, int64_t* sdk_dev_ns,
                           int64_t* sdk_t, int64_t* sdk_w) {
    (void)sdk_dev_ns; (void)sdk_t; (void)sdk_w;
    if (!bracket) return 0;
    *dev_ns = *t0 = *t1 = yeye__now(e);
    return YEYE__PROBE_BRACKET;
}

static int yeye__cam_record(yeye_tracker* e, int on) { yeye__camb(e)->recording = on; return YEYE_OK; }
static int yeye__cam_record_poll(yeye_tracker* e) { return yeye__camb(e)->recording; }

/* Which target's capture a frame's time falls in, or -1. */
static int yeye__cam_point_of(const yeye__camb_t* b, int64_t t) {
    const yeye__cam_proc* p = &b->proc;
    int k, last;
    if (p->phase != 1 && p->phase != 2) return -1;
    last = p->idx < p->n ? p->idx : p->n - 1;
    for (k = 0; k <= last; k++)
        if (t >= p->cap0[k] && t < p->cap0[k] + b->cd.capture_ns) return k;
    return -1;
}

static int yeye__cam_read(yeye_tracker* e, yeye__item* out, int cap) {
    yeye__camb_t* b = yeye__camb(e);
    /* the clock after the looks at the results (a result's latency is not
     * negative) and at fed (a moved fed's time is not older than the
     * look that saw it) */
    uint32_t head = yeye__ld(&b->r_head), fed = yeye__ld(&b->fed);
    int64_t now = yeye__now(e);
    float nan = NAN;
    int n = 0, changed = 0, fed_moved = fed != b->seen_fed, tries;
    /* a stall from a look at fed after the clock read, and a feed it sees
     * timed by a clock read after it: a reader stalled between its look
     * and its clock read counted a stall while the caller fed frames
     * (v0.12.1). Only when the clock says stalled, so no read on the fast
     * path */
    if (!fed_moved && !b->stalled_since && b->stall_ns > 0 && now - b->seen_fed_t > b->stall_ns) {
        fed = yeye__ld(&b->fed);
        if (fed != b->seen_fed) {
            fed_moved = 1;
            now = yeye__now(e);
        }
    }
    /* a stall is seen while it lasts, from the feeds (a camera that is gone
     * sends no next frame to end it) */
    if (fed_moved) {
        b->seen_fed = fed;
        b->seen_fed_t = now;
        if (b->stalled_since) { b->stalled_since = 0; changed = 1; }
    } else if (!b->stalled_since && b->stall_ns > 0 && now - b->seen_fed_t > b->stall_ns) {
        char line[96];
        b->stalled_since = b->seen_fed_t;
        b->stalls++;
        b->gap_counted = 1;
        changed = 1;
        snprintf(line, sizeof line, "no frame fed for %.1f s", (double)(now - b->seen_fed_t) / 1e9);
        yeye__text(e, now, "stall", line);
    }
    /* a stall that ended: the feeder's gap, by capture time. Not a hole in
     * the results: a worker starved of CPU, or results this thread lost,
     * leave holes while frames are fed, and before v0.4.2 counted as
     * stalls. The feed that ends a gap writes it before it counts itself
     * in fed, so a moved fed shows its gap here */
    for (tries = 0; tries < 4; tries++) {
        uint32_t s1 = yeye__ld(&b->gap_seq), ng;
        yrt_payload g;
        if (s1 == b->gap_seen) break;
        if ((s1 & 1u) != 0u) continue;   /* the feeder is inside its write */
        memset(&g, 0, sizeof g);
        g.i64[0] = (int64_t)yeye__ld64r(&b->gap_w[0]);
        g.i64[1] = (int64_t)yeye__ld64r(&b->gap_w[1]);
        yeye__fence_acq();
        if (yeye__ld(&b->gap_seq) != s1) continue;
        /* more than one gap since the last step (this thread held off for
         * seconds): each counts, the newest has the record */
        ng = (s1 - b->gap_seen) / 2u;
        b->gap_seen = s1;
        yeye__rec(e, (uint16_t)YEYE_REC_GAP, now, &g);
        /* one seen while it lasted was counted then */
        b->stalls += ng - (b->gap_counted ? 1u : 0u);
        b->gap_counted = 0;
        changed = 1;
        break;
    }
    /* frames came back with no gap by capture time (the caller's camera
     * queued them): the stall seen stays counted, the next gap is new. Not
     * while a gap waits (a read that met the feeder's write): it is this
     * stall's */
    if (fed_moved && yeye__ld(&b->gap_seq) == b->gap_seen) b->gap_counted = 0;
    while (b->r_tail != head && n < cap) {
        const yeye__cam_res* r = &b->ring[b->r_tail % YEYE__CAM_RING];
        yeye__item* it = &out[n++];
        yeye_sample* s = &it->s;
        int k, valid = 0, emb_ok;
        double gx = 0.0, gy = 0.0;
        memset(it, 0, sizeof *it);
        it->kind = YEYE__ITEM_SAMPLE;
        it->dev_ns = r->t_ns;
        s->x[0] = s->x[1] = s->y[0] = s->y[1] = nan;
        s->pupil[0] = s->pupil[1] = nan;
        s->q[0] = s->q[1] = r->cal_weight;
        s->ppd_x = s->ppd_y = b->cd.ppd > 0.0f ? b->cd.ppd : nan;
        for (k = 0, emb_ok = r->strip_ok; emb_ok && k < 128; k++) emb_ok = r->emb[k] > -1e30f && r->emb[k] < 1e30f;
        if (emb_ok && b->have_kernel) {
            yeye__cam_predict(r->emb, b->kernel, 128, YEYE__CAM_CENTER, &gx, &gy);
            gx *= e->d.screen_w;
            gy *= e->d.screen_h;
            if (gx > -1e7 && gx < 1e7 && gy > -1e7 && gy < 1e7) {
                s->x[0] = s->x[1] = (float)(gx + b->off_x);
                s->y[0] = s->y[1] = (float)(gy + b->off_y);
                s->flags = (uint16_t)(YEYE_LEFT | YEYE_RIGHT);
                valid = 1;
            }
        }
        it->tracked = b->have_kernel ? (uint32_t)(YEYE_LEFT | YEYE_RIGHT) : 0u;
        /* the calibration's frames, placed by their capture time */
        if (r->t_ns > b->proc.last_t) b->proc.last_t = r->t_ns;
        if (emb_ok && (k = yeye__cam_point_of(b, r->t_ns)) >= 0) {
            yeye__cam_proc* p = &b->proc;
            if (p->what == YEYE_CAL_CALIBRATE && p->rows < b->cd.max_rows) {
                memcpy(b->row_e + (size_t)p->rows * 128, r->emb, sizeof r->emb);
                /* a weight the model did not give counts nothing: 0, not a
                 * reset of the target's weights (row_weights) */
                b->row_w[p->rows] = r->cal_weight >= 0.0f && r->cal_weight <= 1e6f ? r->cal_weight : 0.0f;
                b->row_pt[p->rows] = k;
                p->rows++;
                p->pt_rows[k]++;
            } else if (p->what == YEYE_CAL_VALIDATE && valid) {
                p->vsx[k] += s->x[0];
                p->vsy[k] += s->y[0];
                p->pt_rows[k]++;
                p->rows++;
            } else if (p->what == YEYE_CAL_DRIFT && valid) {
                /* the map's own gaze: the offset it finds replaces the
                 * one in use, not adds to it */
                p->vsx[k] += gx;
                p->vsy[k] += gy;
                p->pt_rows[k]++;
                p->rows++;
            }
        }
        /* the frame's record and its stage times */
        {
            yrt_payload u;
            int64_t st[YEYE_CAM_STAGES];
            st[YEYE_CAM_WAIT] = r->taken_ns - r->fed_ns;
            st[YEYE_CAM_DETECTOR] = r->t_stage[YEYE__CAM_T_DET];
            st[YEYE_CAM_LANDMARKS] = r->t_stage[YEYE__CAM_T_LM];
            st[YEYE_CAM_STRIP] = r->t_stage[YEYE__CAM_T_STRIP];
            st[YEYE_CAM_EMBEDDING] = r->t_stage[YEYE__CAM_T_EMB];
            st[YEYE_CAM_TOTAL] = r->done_ns - r->taken_ns;
            st[YEYE_CAM_QUEUE] = r->queue_ns;
            memset(&u, 0, sizeof u);
            u.u32[0] = r->seq;
            u.u32[1] = (uint32_t)(r->face ? 1u : 0u) | (r->strip_ok ? 2u : 0u) | (r->detected ? 4u : 0u) |
                       (valid ? 8u : 0u);
            for (k = 0; k < YEYE_CAM_STAGES; k++) {
                int64_t us10 = st[k] < 0 ? 0 : (st[k] + 5000) / 10000;
                uint16_t v = (uint16_t)(us10 > 65535 ? 65535 : us10);
                /* the queue's time goes in the high half of u32[1], by
                 * value so that it reads the same on any byte order: the
                 * payload has no other room */
                if (k == YEYE_CAM_QUEUE)
                    u.u32[1] |= (uint32_t)v << 16;
                else
                    u.u16[4 + k] = v;
                yeye__cam_hist_add(&b->hist[k], st[k]);
            }
            u.f32[5] = r->presence;
            u.f32[6] = r->cal_weight;
            u.u32[7] = yeye__ld(&b->dropped);
            u.i64[4] = r->t_ns;
            yeye__rec(e, (uint16_t)YEYE_REC_CAM, now, &u);
        }
        b->processed++;
        if (r->strip_ok) b->faces++;
        b->latency_ns = now - r->t_ns;
        yeye__st(&b->r_tail, b->r_tail + 1u);
    }
    if (n > 0 || changed) {
        yeye_cam_stats* o = &b->snap;
        int k;
        yeye__lock(yeye__mx(e));
        o->stalled_since = b->stalled_since;
        o->processed = b->processed;
        o->faces = b->faces;
        o->lost = yeye__ld(&b->r_lost);
        o->stalls = b->stalls;
        o->rows = (uint32_t)b->proc.rows;
        o->calibrated = b->have_kernel != 0;
        o->latency_ns = b->latency_ns;
        for (k = 0; k < YEYE_CAM_STAGES; k++) {
            const yeye__cam_hist* h = &b->hist[k];
            o->stage[k].n = h->n;
            o->stage[k].mean_ms = h->n ? h->sum_ms / (double)h->n : NAN;
            o->stage[k].p50_ms = yeye__cam_hist_q(h, 0.5);
            o->stage[k].p99_ms = yeye__cam_hist_q(h, 0.99);
            o->stage[k].max_ms = h->n ? (double)h->max_ns / 1e6 : NAN;
        }
        yeye__unlock(yeye__mx(e));
    }
    return n;
}

static float yeye__cam_deg(const yeye__camb_t* b, double px) {
    return b->cd.ppd > 0.0f ? (float)(px / b->cd.ppd) : NAN;
}

/* The procedure's result from each target's mean gaze (sums sx, sy over
 * pt_rows frames): its distance from the target, saccade.js's scorePoint. */
static void yeye__cam_score(yeye_tracker* e, const double* sx, const double* sy) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    double sum = 0.0, mx = 0.0;
    int k, with = 0;
    for (k = 0; k < p->n; k++) {
        double dx, dy, d;
        if (!p->pt_rows[k]) continue;
        with++;
        dx = sx[k] / p->pt_rows[k] - p->tx[k];
        dy = sy[k] / p->pt_rows[k] - p->ty[k];
        d = sqrt(dx * dx + dy * dy);
        sum += d;
        if (d > mx) mx = d;
    }
    if (with == 0) {
        p->result = -1;
        snprintf(p->msg, sizeof p->msg, "no frame with a face on any target");
    } else {
        p->result = with == p->n ? 0 : 1;
        p->err_mean = yeye__cam_deg(b, sum / with);
        p->err_max = yeye__cam_deg(b, mx);
        snprintf(p->msg, sizeof p->msg, "%s: %d of %d targets, %d frames; the mean gaze's error %.1f px mean, %.1f px max",
                 p->what == YEYE_CAL_CALIBRATE ? "fit (its own frames)" : "validation", with, p->n, p->rows, sum / with, mx);
    }
    p->phase = 3;
}

/* A drift check's result: the error under the offset in use, and the
 * offset that puts the map's mean gaze on the target. One offset after the
 * map, as EyeLink's drift correction and the mouse backend's. */
static void yeye__cam_drift(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    double mx, my, dx, dy, d;
    if (!p->pt_rows[0]) {
        p->result = -1;
        snprintf(p->msg, sizeof p->msg, "drift check: no frame with gaze on the target");
        p->phase = 3;
        return;
    }
    mx = p->vsx[0] / p->pt_rows[0];
    my = p->vsy[0] / p->pt_rows[0];
    p->new_dx = (float)(p->tx[0] - mx);
    p->new_dy = (float)(p->ty[0] - my);
    dx = mx + b->off_x - p->tx[0];
    dy = my + b->off_y - p->ty[0];
    d = sqrt(dx * dx + dy * dy);
    p->result = 0;
    p->err_mean = yeye__cam_deg(b, d);
    snprintf(p->msg, sizeof p->msg, "drift check: %d frames; the mean gaze's error %.1f px; the new offset %.1f, %.1f px",
             p->pt_rows[0], d, (double)p->new_dx, (double)p->new_dy);
    p->phase = 3;
}

/* The end of the targets (the reader's). A validation scores at once; a
 * calibration with enough targets hands its fit to the worker (phase 4):
 * up to 8192 x 8192 multiply-adds that must not run on the elevated reader. */
static void yeye__cam_finish(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    int k, with = 0;
    for (k = 0; k < p->n; k++) with += p->pt_rows[k] > 0;
    p->err_mean = p->err_max = NAN;
    if (p->what == YEYE_CAL_DRIFT) {
        yeye__cam_drift(e);
        return;
    }
    if (p->what != YEYE_CAL_CALIBRATE) {
        yeye__cam_score(e, p->vsx, p->vsy);
        return;
    }
    if (with < (p->n + 1) / 2 || p->rows < 2) {
        p->result = -1;
        snprintf(p->msg, sizeof p->msg, "too few frames with a face: %d of %d targets, %d frames", with, p->n, p->rows);
        p->phase = 3;
        return;
    }
    b->fit.rows = p->rows;
    b->fit.n = p->n;
    b->fit.grid = p->grid;
    b->fit.lambda = b->cd.lambda;
    b->fit.screen_w = e->d.screen_w;
    b->fit.screen_h = e->d.screen_h;
    p->fit_ticket = b->fit_req + 1u;
    p->phase = 4;
    yeye__st(&b->fit_req, p->fit_ticket);
}

/* The worker's, between frames: the ridge fit the reader asked for, and
 * its own frames' gaze per target. The rows are not written while a fit is
 * asked for (a new procedure waits for it: yeye__cam_cal). */
static void yeye__cam_fit_run(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_fit* f = &b->fit;
    uint32_t req = yeye__ld(&b->fit_req);
    int64_t t0;
    int i, k;
    if (req == b->fit_done) return;
    t0 = yrt_real_ns();   /* a cost (v0.6.3) */
    for (k = 0; k < YEYE__CAM_PTS; k++) f->sx[k] = f->sy[k] = 0.0;
    for (i = 0; i < f->rows; i++) {
        b->row_tx[i] = f->grid[2 * b->row_pt[i]];
        b->row_ty[i] = f->grid[2 * b->row_pt[i] + 1];
    }
    yeye__cam_row_weights(b->row_w, b->row_pt, f->rows, f->n, f->sx, b->row_wd);
    f->rc = yeye__cam_ridge(b->row_e, b->row_tx, b->row_ty, b->row_wd, f->rows, 128, f->lambda, YEYE__CAM_CENTER,
                            b->scratch, b->kernel_new);
    for (k = 0; k < YEYE__CAM_PTS; k++) f->sx[k] = f->sy[k] = 0.0;
    if (f->rc == 0) {
        for (i = 0; i < f->rows; i++) {
            double gx, gy;
            yeye__cam_predict(b->row_e + (size_t)i * 128, b->kernel_new, 128, YEYE__CAM_CENTER, &gx, &gy);
            f->sx[b->row_pt[i]] += gx * f->screen_w;
            f->sy[b->row_pt[i]] += gy * f->screen_h;
        }
    }
    f->ns = yrt_real_ns() - t0;
    yeye__st(&b->fit_done, req);
}

/* Phase 4 (the reader's): the worker's answer, once it is in. */
static void yeye__cam_fit_take(yeye_tracker* e) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    if (p->phase != 4 || yeye__ld(&b->fit_done) != p->fit_ticket) return;
    if (b->fit.rc != 0) {
        p->result = -1;
        snprintf(p->msg, sizeof p->msg, "the fit failed (%d frames)", p->rows);
        p->phase = 3;
        return;
    }
    b->have_new = 1;
    yeye__cam_score(e, b->fit.sx, b->fit.sy);
    {
        size_t m = strlen(p->msg);
        snprintf(p->msg + m, sizeof p->msg - m, "; the fit %.1f ms", (double)b->fit.ns / 1e6);
    }
}

static int yeye__cam_cal(yeye_tracker* e, int op, int arg, float x, float y) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    int64_t now = yeye__now(e);
    int k;
    switch (op) {
    case YEYE__CAL_START:
        if (arg != YEYE_CAL_CALIBRATE && arg != YEYE_CAL_VALIDATE && arg != YEYE_CAL_DRIFT) return YEYE_ERR_ARG;
        if (arg != YEYE_CAL_CALIBRATE && !b->have_kernel) return YEYE_ERR_STATE;
        if (arg == YEYE_CAL_DRIFT && !(x >= -1e7f && x <= 1e7f && y >= -1e7f && y <= 1e7f)) return YEYE_ERR_ARG;
        /* the worker still reads the last procedure's rows */
        if (yeye__ld(&b->fit_done) != b->fit_req) return YEYE_ERR_BUSY;
        memset(p, 0, sizeof *p);
        p->what = arg;
        if (arg == YEYE_CAL_DRIFT) {
            /* the given point, in display px (the tracker's coordinates) */
            p->n = 1;
            p->tx[0] = x;
            p->ty[0] = y;
        } else {
            p->grid = arg == YEYE_CAL_CALIBRATE ? yeye__cam_grid13 : yeye__cam_grid9;
            p->n = arg == YEYE_CAL_CALIBRATE ? 13 : 9;
            for (k = 0; k < p->n; k++) {
                p->tx[k] = p->grid[2 * k] * (float)e->d.screen_w;
                p->ty[k] = p->grid[2 * k + 1] * (float)e->d.screen_h;
            }
        }
        p->cap0[0] = now + b->cd.settle_ns;
        p->seq = 1;
        p->phase = 1;
        b->have_new = 0;
        return YEYE_OK;
    case YEYE__CAL_ACCEPT:
        /* on a target: its capture starts now; at RESULT: the map in use */
        if (p->phase == 1) {
            if (now < p->cap0[p->idx]) p->cap0[p->idx] = now;
            p->acc[p->idx] = 1;
            return YEYE_OK;
        }
        if (p->phase == 3) {
            p->phase = 0;
            if (p->result < 0) return YEYE_ERR_TRACKER;
            if (p->what == YEYE_CAL_CALIBRATE && b->have_new) {
                memcpy(b->kernel, b->kernel_new, sizeof b->kernel);
                /* the old map's drift offset does not belong to the new map */
                b->off_x = b->off_y = 0.0f;
                b->have_kernel = 1;
                b->have_new = 0;
                e->info.calibration = true;
            } else if (p->what == YEYE_CAL_DRIFT) {
                b->off_x = p->new_dx;
                b->off_y = p->new_dy;
            }
            return YEYE_OK;
        }
        return YEYE_ERR_STATE;
    case YEYE__CAL_STOP:
        p->phase = 0;
        b->have_new = 0;
        return YEYE_OK;
    default:
        return YEYE_ERR_NA;
    }
}

static int yeye__cam_cal_poll(yeye_tracker* e, yeye_cal* c) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    int64_t now = yeye__now(e);
    if (p->phase == 1 && now >= p->cap0[p->idx] + b->cd.capture_ns) {
        if (++p->idx == p->n) {
            /* the last target's frames are still in the pipeline: wait for
             * one captured after its window, or a second */
            p->phase = 2;
            p->wait_until = now + YRT_S(1);
        } else {
            p->cap0[p->idx] = now + b->cd.settle_ns;
            p->seq++;
        }
    }
    if (p->phase == 2) {
        if (p->last_t >= p->cap0[p->n - 1] + b->cd.capture_ns) {
            yeye__cam_finish(e);
        } else if (now >= p->wait_until) {
            /* past the end, one more look: results in the ring came before
             * the clock read, and the next step's read takes them first. A
             * reader stalled between its read and this clock read ended
             * the wait without the last target's frames (v0.12.3) */
            if (!p->late && yeye__ld(&b->r_head) != b->r_tail) p->late = 1;
            else yeye__cam_finish(e);
        }
    }
    yeye__cam_fit_take(e);
    if (p->phase == 1 || p->phase == 2 || p->phase == 4) {
        c->state = YEYE_CAL_TARGET;
        c->visible = p->phase == 1;
        if (p->phase == 1) {
            float tx = p->tx[p->idx], ty = p->ty[p->idx];
            yeye__map_point(e, 0, &tx, &ty);
            c->x = tx;
            c->y = ty;
        }
        c->target_seq = p->seq;
    } else if (p->phase == 3) {
        /* one statement: eye-44's anchor is EyeLink's line */
        c->state = YEYE_CAL_RESULT, c->visible = false;
        c->result = p->result;
        c->err_mean = p->err_mean;
        c->err_max = p->err_max;
        snprintf(c->message, sizeof c->message, "%s", p->msg);
    }
    return YEYE_OK;
}

/* The target appeared at onset: its capture starts settle_ns after that,
 * not after the reader's step that put it up, which the display showed one
 * or two frames later. Only while its window has taken no frame and no
 * accept started it: a frame counted cannot be taken back. */
static uint32_t yeye__cam_cal_shown(yeye_tracker* e, uint32_t seq, int64_t onset) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    if (p->phase != 1 || seq != p->seq || p->pt_rows[p->idx] > 0 || p->acc[p->idx]) return YEYE_TGT_KEPT;
    p->cap0[p->idx] = yeye__after(onset, b->cd.settle_ns);
    return YEYE_TGT_MOVED;
}

/* Target seq (index seq - 1) and its window. Its last frames are in once a
 * frame captured after the window came, or the procedure has ended. */
static int yeye__cam_cal_target(yeye_tracker* e, uint32_t seq, int64_t* w0, int64_t* w1, uint32_t* frames) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__cam_proc* p = &b->proc;
    int k = (int)seq - 1;
    if (k < 0 || k >= p->n || k > p->idx) return YEYE_OK;
    *w0 = p->cap0[k];
    *w1 = yeye__after(p->cap0[k], b->cd.capture_ns);
    *frames = (uint32_t)p->pt_rows[k];
    return (p->phase == 1 || p->phase == 2) && p->last_t < *w1 ? YEYE__PENDING : YEYE_OK;
}

static const yeye__backend yeye__webcam = {
    "webcam", 0, YRT_MS(1), yeye__cam_load, yeye__cam_unload, yeye__cam_connect, yeye__cam_disconnect,
    yeye__cam_alive, yeye__cam_probe, yeye__cam_read, yeye__cam_record, yeye__cam_record_poll, NULL,
    NULL, NULL, NULL, yeye__cam_cal, yeye__cam_cal_poll, yeye__cam_cal_shown, yeye__cam_cal_target, NULL, NULL, NULL,
    NULL, NULL
};

/* --- the feed --- */

/* The feed gate (docs/eye.md): 0 with the claim held and bmem the
 * webcam's; else the claim is given back and the result returned. */
static int yeye__cam_claim(yeye_tracker* e) {
    uint32_t gate;
    int i;
    /* a feed holds the claim for its copy (up to a few ms for a large
     * frame): a second caller waits about as long, then gives up */
    for (i = 0; yeye__xchg(&e->feed_claim, 1) != 0; i++) {
        if (i >= 64 + 100) return YEYE_ERR_BUSY;
        if (i >= 64) yeye__nap(YRT_US(50));
    }
    /* nothing of the instance is read before this: under the claim, a
     * close waits for this call, and the core sets 3 only for an open
     * WEBCAM instance */
    gate = yeye__ld(&e->feed_gate);
    if (gate == 3u) return YEYE_OK;
    (void)yeye__xchg(&e->feed_claim, 0);
    return gate == 0u ? YEYE_ERR_STATE : YEYE_ERR_NA;
}

/* The feeder's, under the claim: a gap in the capture times fed longer
 * than desc.silent_ns goes to the reader (yeye__cam_read writes the GAP).
 * Taken here, not from the results' times: frames the worker dropped or the
 * reader lost leave holes there while the feed runs on. */
YEYE__CAM_FN void yeye__cam_feed_gap(yeye__camb_t* b, int64_t t) {
    if (b->feed_last_t > 0 && b->stall_ns > 0 && t - b->feed_last_t > b->stall_ns) {
        uint32_t s = b->gap_seq;
        yeye__st(&b->gap_seq, s + 1u);
        yeye__fence_rel();
        yeye__st64r(&b->gap_w[0], (uint64_t)b->feed_last_t);
        yeye__st64r(&b->gap_w[1], (uint64_t)t);
        yeye__st(&b->gap_seq, s + 2u);
    }
    if (t > b->feed_last_t) b->feed_last_t = t;
}

YEYE_API int yeye_cam_feed(yeye_tracker* e, const yeye_frame* f) {
    yeye__camb_t* b;
    yeye__cam_slot* s;
    int r, g, bl, bpp, y, rc;
    size_t row;
    if (!e) return YEYE_ERR_STATE;
    if ((rc = yeye__cam_claim(e)) != YEYE_OK) return rc;
    b = yeye__camb(e);
    if (yeye__ld(&b->gone)) {
        (void)yeye__xchg(&e->feed_claim, 0);
        return YEYE_ERR_STATE;
    }
    rc = yeye__cam_frame_check(f, b->cd.max_w, b->cd.max_h);
    if (rc != YEYE_OK) {
        yeye__st(&b->refused, b->refused + 1u);
        (void)yeye__xchg(&e->feed_claim, 0);
        return rc;
    }
    bpp = yeye__cam_fmt(f->format, &r, &g, &bl);
    s = &b->slot[b->back];
    row = (size_t)f->w * (size_t)bpp;
    for (y = 0; y < f->h; y++) memcpy(s->px + (size_t)y * row, (const uint8_t*)f->pixels + (size_t)y * (size_t)f->pitch, row);
    s->w = f->w;
    s->h = f->h;
    s->pitch = (int)row;
    s->format = f->format;
    /* fed_ns times the wait for the worker (YEYE_CAM_WAIT, a cost): the
     * real counter; a frame without a capture time takes the caller's
     * clock, as samples do (v0.6.3) */
    s->fed_ns = yrt_real_ns();
    s->t_ns = f->t_ns > 0 ? f->t_ns : yeye__now(e);
    /* before fed counts this frame: the reader that sees fed move sees the gap */
    yeye__cam_feed_gap(b, s->t_ns);
    rc = yeye__xchg(&b->mid, b->back | YEYE__CAM_FRESH);
    b->back = rc & 3;
    /* the worker had not taken the frame it replaced */
    if (rc & YEYE__CAM_FRESH) yeye__st(&b->dropped, b->dropped + 1u);
    yeye__st(&b->fed, b->fed + 1u);
    (void)yeye__xchg(&e->feed_claim, 0);
    return YEYE_OK;
}

YEYE_API int yeye_cam_stats_get(yeye_tracker* e, yeye_cam_stats* out) {
    yeye__camb_t* b;
    int rc;
    if (!e) return YEYE_ERR_STATE;
    if (!out) return YEYE_ERR_ARG;
    if ((rc = yeye__cam_claim(e)) != YEYE_OK) return rc;
    b = yeye__camb(e);
    yeye__lock(yeye__mx(e));
    *out = b->snap;
    yeye__unlock(yeye__mx(e));
    out->fed = yeye__ld(&b->fed);
    out->refused = yeye__ld(&b->refused);
    out->dropped = yeye__ld(&b->dropped);
    (void)yeye__xchg(&e->feed_claim, 0);
    return YEYE_OK;
}

YEYE_API int yeye_cam_lost(yeye_tracker* e, const char* why) {
    yeye__camb_t* b;
    int rc;
    if (!e) return YEYE_ERR_STATE;
    if ((rc = yeye__cam_claim(e)) != YEYE_OK) return rc;
    b = yeye__camb(e);
    if (!yeye__ld(&b->gone)) {
        snprintf(b->gone_why, sizeof b->gone_why, "%s", why && why[0] ? why : "yeye_cam_lost()");
        yeye__st(&b->gone, 1u);
    }
    (void)yeye__xchg(&e->feed_claim, 0);
    return YEYE_OK;
}

static const yeye__backend* yeye__backend_of(int backend) {
    switch (backend) {
    case YEYE_BACKEND_EYELINK:    return &yeye__eyelink;
    case YEYE_BACKEND_PUPIL_NEON: return &yeye__pupil_neon;
    case YEYE_BACKEND_PUPIL_CORE: return &yeye__pupil_core;
    case YEYE_BACKEND_MOUSE:      return &yeye__mouse;
    case YEYE_BACKEND_WEBCAM:     return &yeye__webcam;
    default:                      return NULL;
    }
}

/* The feed gate's value while open (docs/eye.md, "The feed gate"): each
 * backend with a feed function has its own, the rest share 2. The core
 * sets it once the instance is whole (after its locks), never the load. */
static uint32_t yeye__gate_of(int backend) {
    switch (backend) {
    case YEYE_BACKEND_MOUSE:      return 1u;
    case YEYE_BACKEND_WEBCAM:     return 3u;
    default:                      return 2u;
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
    /* a reply in whole ms: the slope's range needs it (ysp/rt.h v0.12.0) */
    fd.quantum_ns = e->be ? yeye__be(e)->quantum_ns : 0;
    (void)yrt_fit_open(&e->bracket, &fd);
    /* the SDK's estimate "will never decrease, but may jump forwards
     * sometimes or 'freeze' for a few milliseconds", perturbed by link
     * delays (eyelink.h, TRACKER TIME ESTIMATION): behind the tracker, never
     * ahead, so its pairs are late ones and the lower envelope fits them */
    fd.mode = YRT_FIT_LATE;
    fd.clock_id = 0x10000u + e->d.device;
    fd.max_width_ns = 0;
    fd.quantum_ns = 0;
    (void)yrt_fit_open(&e->sdk, &fd);
    yrt_fit_get(&e->bracket, &e->st.bracket);
    yrt_fit_get(&e->sdk, &e->st.sdk);
}

static void yeye__fits_refresh(yeye_tracker* e) {
    yrt_fit_get(&e->bracket, &e->st.bracket);
    yrt_fit_get(&e->sdk, &e->st.sdk);
}

/* A device time as fit ticks, offset by 2^62: Core's pupil time can be
 * negative (after 'T -5'), and a plain cast would hand the fit a wrapped
 * count, or one that falls by 2^64 where the time crosses zero. Any device
 * time within 146 years of 0 stays in range (Unix ns are 1.8e18). */
#define YEYE__TICK_BIAS ((uint64_t)1 << 62)
static uint64_t yeye__ticks(int64_t dev_ns) { return (uint64_t)dev_ns + YEYE__TICK_BIAS; }
static int64_t yeye__dev_of_ticks(uint64_t ticks) { return (int64_t)(ticks - YEYE__TICK_BIAS); }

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
        return yrt_fit_map(use_sdk ? &e->sdk : &e->bracket, yeye__ticks(dev_ns));
    }
    return 0;
}

/* The device time of a ysp_rt time through a published fit info: 0 when it
 * has no map. */
static int64_t yeye__unmap_info(const yrt_fit_info* fi, int64_t t) {
    if (!fi->ready || fi->ns_per_tick <= 0) return 0;
    return yeye__dev_of_ticks(fi->ticks0) + (int64_t)llround((double)(t - fi->t0_ns) / fi->ns_per_tick);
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
    ev.mods = it->evflags;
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
    if (bits & YEYE__PROBE_BRACKET) (void)yrt_fit_add(&e->bracket, yeye__ticks(dev), t1, t1 - t0);
    if (bits & (YEYE__PROBE_TIMEOUT | YEYE__PROBE_BACKOFF)) {
        /* a request without a reply (after the spin and one more read), or
         * answers too wide for the fit, in a row (BACKOFF): the next
         * request waits a second, so such a tracker costs 0.5 % of a core,
         * not a quarter; the SDK's estimate keeps its pace */
        if (bits & YEYE__PROBE_TIMEOUT) e->st.probe_timeouts++;
        else e->st.probe_backoffs++;
        e->next_bracket = yeye__now(e) + YRT_S(1);
    }
    if (bits & YEYE__PROBE_SDK) (void)yrt_fit_add(&e->sdk, yeye__ticks(sdev), sdt, 0);
    yeye__fits_refresh(e);
}

static void yeye__clocks_rec(yeye_tracker* e, int64_t t) {
    yrt_payload u;
    int64_t d = 0;
    if (e->st.bracket.ready && e->st.sdk.ready) {
        /* both maps at one device time: the tracker's time now by BRACKET */
        int64_t dev = yeye__unmap_info(&e->st.bracket, t);
        d = yrt_fit_map(&e->bracket, yeye__ticks(dev)) - yrt_fit_map(&e->sdk, yeye__ticks(dev));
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

/* --- the connect helper -------------------------------------------------------- */

/* Each connect runs on a short-lived thread of its own, made with explicit
 * SCHED_OTHER attributes, in manual mode too. libeyelink_core's open asks
 * for SCHED_RR 99 on its calling thread, starts a thread that inherits that
 * thread's policy, and then sets the calling thread to SCHED_OTHER (strace,
 * docs/eye.md); without a tracker it blocks 2.1 to 2.8 s. On a helper the
 * library touches neither the reader's policy nor a manual caller's, and
 * yeye_poll() does not wait for it. */
#if defined(__linux__)
#ifndef SCHED_RESET_ON_FORK
#define SCHED_RESET_ON_FORK 0x40000000
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#define YEYE__TIDS 1024

/* The guard: a seccomp filter on the helper thread, which every thread the
 * library starts from it inherits, makes sched_setscheduler() to SCHED_FIFO
 * or SCHED_RR (and any sched_setattr()) fail with EPERM, for root too. Per
 * thread: the rest of the process keeps its rtprio grant. SCHED_RESET_ON_FORK
 * would have been simpler, but the PDS scheduler of the Linux rigs ignores
 * it (a reset-on-fork thread got SCHED_RR 1 there), and an RLIMIT_RTPRIO of 0
 * around the open, the first guard, held the whole process's limit at 0 for
 * most of an OPENING without a tracker. */
#if defined(YEYE__HAVE_SECCOMP) && defined(__NR_sched_setscheduler) && defined(SECCOMP_MODE_FILTER) && \
    defined(PR_SET_NO_NEW_PRIVS)
  #if defined(__x86_64__)
    #define YEYE__AUDIT_ARCH AUDIT_ARCH_X86_64
  #elif defined(__i386__)
    #define YEYE__AUDIT_ARCH AUDIT_ARCH_I386
  #elif defined(__aarch64__)
    #define YEYE__AUDIT_ARCH AUDIT_ARCH_AARCH64
  #elif defined(__arm__) && defined(AUDIT_ARCH_ARM)
    #define YEYE__AUDIT_ARCH AUDIT_ARCH_ARM
  #elif defined(__riscv) && defined(__riscv_xlen) && __riscv_xlen == 64 && defined(AUDIT_ARCH_RISCV64)
    #define YEYE__AUDIT_ARCH AUDIT_ARCH_RISCV64
  #endif
#endif
#if defined(YEYE__AUDIT_ARCH)
  #if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    #define YEYE__ARG1_LO (offsetof(struct seccomp_data, args) + 12)
  #else
    #define YEYE__ARG1_LO (offsetof(struct seccomp_data, args) + 8)
  #endif
  #if defined(__NR_sched_setattr)
    #define YEYE__NR_SETATTR __NR_sched_setattr
  #else
    #define YEYE__NR_SETATTR 0xfffffffful
  #endif
/* 1 when the calling thread has the filter. */
static int yeye__no_rt_filter(void) {
    struct sock_filter f[11];
    struct sock_fprog prog;
    int k = 0;
    /* another architecture's call numbers (a compat call): let it through */
    f[k].code = (uint16_t)(BPF_LD | BPF_W | BPF_ABS); f[k].jt = 0; f[k].jf = 0;
    f[k++].k = (uint32_t)offsetof(struct seccomp_data, arch);
    f[k].code = (uint16_t)(BPF_JMP | BPF_JEQ | BPF_K); f[k].jt = 0; f[k].jf = 7; f[k++].k = (uint32_t)YEYE__AUDIT_ARCH;
    f[k].code = (uint16_t)(BPF_LD | BPF_W | BPF_ABS); f[k].jt = 0; f[k].jf = 0;
    f[k++].k = (uint32_t)offsetof(struct seccomp_data, nr);
    f[k].code = (uint16_t)(BPF_JMP | BPF_JEQ | BPF_K); f[k].jt = 6; f[k].jf = 0; f[k++].k = (uint32_t)YEYE__NR_SETATTR;
    f[k].code = (uint16_t)(BPF_JMP | BPF_JEQ | BPF_K); f[k].jt = 0; f[k].jf = 4;
    f[k++].k = (uint32_t)__NR_sched_setscheduler;
    /* the policy, without the reset-on-fork flag */
    f[k].code = (uint16_t)(BPF_LD | BPF_W | BPF_ABS); f[k].jt = 0; f[k].jf = 0; f[k++].k = (uint32_t)YEYE__ARG1_LO;
    f[k].code = (uint16_t)(BPF_ALU | BPF_AND | BPF_K); f[k].jt = 0; f[k].jf = 0; f[k++].k = ~(uint32_t)SCHED_RESET_ON_FORK;
    f[k].code = (uint16_t)(BPF_JMP | BPF_JEQ | BPF_K); f[k].jt = 2; f[k].jf = 0; f[k++].k = (uint32_t)SCHED_FIFO;
    f[k].code = (uint16_t)(BPF_JMP | BPF_JEQ | BPF_K); f[k].jt = 1; f[k].jf = 0; f[k++].k = (uint32_t)SCHED_RR;
    f[k].code = (uint16_t)(BPF_RET | BPF_K); f[k].jt = 0; f[k].jf = 0; f[k++].k = (uint32_t)SECCOMP_RET_ALLOW;
    f[k].code = (uint16_t)(BPF_RET | BPF_K); f[k].jt = 0; f[k].jf = 0;
    f[k++].k = (uint32_t)(SECCOMP_RET_ERRNO | ((uint32_t)EPERM & SECCOMP_RET_DATA));
    prog.len = (unsigned short)k;
    prog.filter = f;
    /* no_new_privs: what an unprivileged filter needs; it is this thread's,
     * and only touches an execve() */
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return 0;
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) == 0;
}
#else
static int yeye__no_rt_filter(void) { return 0; }
#endif

/* The process's thread ids, at most cap, read with getdents64 so nothing
 * allocates (opendir() would); -1 when /proc cannot be read. */
static int yeye__tids(int32_t* out, int cap) {
    union { char c[4096]; uint64_t al; } buf;
    int n = 0;
    int fd = open("/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    for (;;) {
        long k = syscall(SYS_getdents64, fd, buf.c, sizeof buf.c), i;
        if (k <= 0) break;
        /* struct linux_dirent64: d_ino 8, d_off 8, d_reclen 2, d_type 1, d_name */
        for (i = 0; i + 19 < k;) {
            unsigned short reclen;
            const char* name = buf.c + i + 19;
            int32_t id = 0;
            memcpy(&reclen, buf.c + i + 16, sizeof reclen);
            if (reclen == 0) break;
            if (*name >= '0' && *name <= '9') {
                while (*name >= '0' && *name <= '9') id = id * 10 + (*name++ - '0');
                if (n < cap) out[n++] = id;
            }
            i += reclen;
        }
    }
    (void)close(fd);
    return n;
}

/* Threads not in before that run SCHED_RR or SCHED_FIFO go to SCHED_OTHER:
 * what a connect started real-time. The count. */
static int yeye__demote_new(const int32_t* before, int nb) {
    int32_t now[YEYE__TIDS];
    int n = yeye__tids(now, YEYE__TIDS), i, j, k = 0;
    if (nb < 0 || n < 0) return 0;
    for (i = 0; i < n; i++) {
        int pol;
        for (j = 0; j < nb && before[j] != now[i]; j++) {}
        if (j < nb) continue;
        pol = sched_getscheduler((pid_t)now[i]);
        if (pol < 0) continue;
        pol &= ~SCHED_RESET_ON_FORK;
        if (pol == SCHED_FIFO || pol == SCHED_RR) {
            struct sched_param sp;
            memset(&sp, 0, sizeof sp);
            if (sched_setscheduler((pid_t)now[i], SCHED_OTHER, &sp) == 0) k++;
        }
    }
    return k;
}
#endif

/* After a connect that opened the link, and after the real-time fix-up
 * (v0.8.1: the reads and commands take up to 16 x 500 ms each, and a
 * library thread left at SCHED_RR 99 or a changed priority class must not
 * wait for them): desc.eyelink_restore's reads, the backend's own
 * commands (EyeLink's screen_pixel_coords), then desc.commands, after
 * every command of eye.h. A refused command does not fail the connect:
 * the connect is also the reconnect, and a session that cannot come back
 * after a link loss for one setting loses more than the setting. The
 * reader logs each answer and counts the failures. A yeye_close()
 * meanwhile ends it between steps: the close waits for one step at most,
 * not for all of them. */
static void yeye__conn_setup(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    int k;
    /* before any command of ours: the tracker's own values */
    yeye__save(e);
    if (be->setup && !yeye__stopping(e)) be->setup(e);
    for (k = 0; k < e->cc_n && !yeye__stopping(e); k++)
        e->cc_rc[k] = yeye__cmd_wait(e, e->cc_text[k], e->cc_reply[k], sizeof e->cc_reply[k], YRT_MS(500));
    e->cc_ran = k;
}

static void yeye__conn_body(yeye_tracker* e) {
#if defined(__linux__)
    int32_t before[YEYE__TIDS];
    int nb;
    /* the library's SCHED_RR 99 request on this thread fails, so the thread
     * it starts inherits SCHED_OTHER */
    e->conn_filtered = yeye__no_rt_filter();
    nb = yeye__tids(before, YEYE__TIDS);
    e->conn_rc = yeye__be(e)->connect(e, &e->conn_info);
    /* without the filter (a kernel without seccomp) an rtprio 99 grant or
     * root lets the request through and the library's thread inherits
     * SCHED_RR 99: set back as soon as the open returns */
    e->conn_demoted = yeye__demote_new(before, nb);
#elif defined(_WIN32)
    HANDLE p = GetCurrentProcess();
    DWORD cls = GetPriorityClass(p);
    e->conn_rc = yeye__be(e)->connect(e, &e->conn_info);
    e->conn_demoted = 0;
    /* the library's realtime mode is a priority class, the whole process's:
     * one the connect changed goes back (docs/eye.md, "The library's
     * behavior"; unmeasured on Windows) */
    if (cls != 0 && GetPriorityClass(p) != cls && SetPriorityClass(p, cls)) e->conn_demoted = 1;
#else
    e->conn_rc = yeye__be(e)->connect(e, &e->conn_info);
    e->conn_demoted = 0;
#endif
    if (e->conn_rc == YEYE_OK) yeye__conn_setup(e);
    yeye__st(&e->conn_done, 1u);
}

#if defined(_WIN32)
static DWORD WINAPI yeye__conn_thread(LPVOID arg) { yeye__conn_body((yeye_tracker*)arg); return 0; }
#else
static void* yeye__conn_thread(void* arg) { yeye__conn_body((yeye_tracker*)arg); return NULL; }
#endif

/* 1 when the helper runs. */
static int yeye__conn_start(yeye_tracker* e) {
#if defined(_WIN32)
    /* a new Windows thread starts at THREAD_PRIORITY_NORMAL, whatever its
     * creator's */
    HANDLE h = CreateThread(NULL, 0, yeye__conn_thread, e, 0, NULL);
    if (!h) return 0;
    memcpy(e->conn_mem.b, &h, sizeof h);
    return 1;
#else
    pthread_t th;
    pthread_attr_t a;
    struct sched_param sp;
    int made = 0;
    typedef char yeye__conn_fits[sizeof(pthread_t) <= sizeof e->conn_mem ? 1 : -1];
    (void)sizeof(yeye__conn_fits);
    memset(&sp, 0, sizeof sp);
    if (pthread_attr_init(&a) != 0) return 0;
    /* never the creator's policy: an elevated reader would hand the library
     * SCHED_FIFO (no fallback to an inheriting thread) */
    if (pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED) == 0 &&
        pthread_attr_setschedpolicy(&a, SCHED_OTHER) == 0 && pthread_attr_setschedparam(&a, &sp) == 0)
        made = pthread_create(&th, &a, yeye__conn_thread, e) == 0;
    pthread_attr_destroy(&a);
    if (made) memcpy(e->conn_mem.b, &th, sizeof th);
    return made;
#endif
}

static void yeye__conn_join(yeye_tracker* e) {
#if defined(_WIN32)
    HANDLE h;
    memcpy(&h, e->conn_mem.b, sizeof h);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
#else
    pthread_t th;
    memcpy(&th, e->conn_mem.b, sizeof th);
    pthread_join(th, NULL);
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
#define YEYE__OP_READ         9   /* v0.7.0 */
#define YEYE__OP_NOTIFY      10   /* v0.7.0 */

/* --- the lifecycle ------------------------------------------------------------------ */

/* The lock held */
static void yeye__publish_locked(yeye_tracker* e) {
    e->snap = e->st;
    e->info_snap = e->info;
    /* a calibration the reader has not taken yet: yeye_cal_start() showed
     * STARTING, and the last procedure's result must not come back over it */
    if (!(e->req.state == YEYE__REQ_QUEUED && e->req.op == YEYE__OP_CAL_START)) e->cal_snap = e->cal;
}

static void yeye__publish(yeye_tracker* e) {
    yeye__lock(yeye__mx(e));
    yeye__publish_locked(e);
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
    u.i32[4] = e->cal.state;
    yeye__rec(e, (uint16_t)YEYE_REC_CAL, t, &u);
    if (e->cal.message[0]) yeye__text(e, t, "cal", e->cal.message);
}

static int yeye__cal_active(const yeye_tracker* e) {
    return e->cal.state == YEYE_CAL_STARTING || e->cal.state == YEYE_CAL_SETUP || e->cal.state == YEYE_CAL_TARGET ||
           e->cal.state == YEYE_CAL_RESULT;
}

/* --- the targets' records (v0.6.0) --- */

/* g's record, with the backend's window and frames; 0 while those frames
 * may still come, unless forced (then PARTIAL). */
static int yeye__tgt_write(yeye_tracker* e, yeye__tgt* g, int force) {
    const yeye__backend* be = yeye__be(e);
    yrt_payload u;
    int rc = be->cal_target ? be->cal_target(e, g->seq, &g->w0, &g->w1, &g->frames) : YEYE_OK;
    if (rc == YEYE__PENDING) {
        if (!force) return 0;
        g->flags |= YEYE_TGT_PARTIAL;
    }
    memset(&u, 0, sizeof u);
    u.i64[0] = g->onset;
    u.i64[1] = g->w0;
    u.i64[2] = g->w1;
    u.f32[6] = g->x;
    u.f32[7] = g->y;
    u.u32[8] = g->seq;
    u.u16[18] = (uint16_t)(g->frames > 65535u ? 65535u : g->frames);
    u.u16[19] = (uint16_t)((g->flags & 0x0fffu) | ((uint32_t)g->what & 0xfu) << 12);
    yeye__rec(e, (uint16_t)YEYE_REC_CAL_TARGET, yeye__now(e), &u);
    return 1;
}

/* The targets that ended, in order, while their frames are in (force: all). */
static void yeye__tgt_flush(yeye_tracker* e, int force) {
    while (e->tgt_pn > 0 && yeye__tgt_write(e, &e->tgt_pend[e->tgt_ph], force)) {
        e->tgt_ph = (e->tgt_ph + 1u) % YEYE__TGT_PEND;
        e->tgt_pn--;
    }
}

/* The current target ended; cut: YEYE_TGT_CUT when the procedure did not
 * move on from it by itself. */
static void yeye__tgt_end(yeye_tracker* e, uint32_t cut) {
    if (!e->tgt_on) return;
    e->tgt_on = 0;
    e->tgt.flags |= cut;
    if (e->tgt_pn == YEYE__TGT_PEND) {
        (void)yeye__tgt_write(e, &e->tgt_pend[e->tgt_ph], 1);
        e->tgt_ph = (e->tgt_ph + 1u) % YEYE__TGT_PEND;
        e->tgt_pn--;
    }
    e->tgt_pend[(e->tgt_ph + e->tgt_pn) % YEYE__TGT_PEND] = e->tgt;
    e->tgt_pn++;
}

/* After each cal_poll: a target that yeye_cal no longer shows ended, a new
 * one began. A seq seen before does not begin again. */
static void yeye__tgt_track(yeye_tracker* e) {
    int on = e->cal.state == YEYE_CAL_TARGET && e->cal.visible && e->cal.target_seq != 0;
    if (e->tgt_on && (!on || e->cal.target_seq != e->tgt.seq)) yeye__tgt_end(e, 0u);
    if (on && !e->tgt_on && e->cal.target_seq != e->tgt.seq) {
        memset(&e->tgt, 0, sizeof e->tgt);
        e->tgt.t_on = yeye__now(e);
        e->tgt.seq = e->cal.target_seq;
        e->tgt.x = e->cal.x;
        e->tgt.y = e->cal.y;
        e->tgt.what = e->cal.what;
        e->tgt_on = 1;
    }
    yeye__tgt_flush(e, !yeye__cal_active(e));
}

/* The procedure ends without the backend's word (a stop, a loss, a new
 * start, the close): every target is written now, before its state goes. */
static void yeye__tgt_cut(yeye_tracker* e) {
    yeye__tgt_end(e, YEYE_TGT_CUT);
    yeye__tgt_flush(e, 1);
}

/* yeye_cal_shown()'s onset, taken by the reader. Refused with a TEXT
 * record "shown": another target than the one shown (the caller's call
 * crossed the reader's move), a second onset, an onset before the target
 * appeared (no flip could show it then), or more than 1 s after the
 * reader's time (a time on another clock; not a flip record's). */
static void yeye__tgt_shown(yeye_tracker* e, uint32_t seq, int64_t onset) {
    int64_t now = yeye__now(e);
    const char* why = NULL;
    if (!e->tgt_on || seq != e->tgt.seq) why = "not the target shown";
    else if (e->tgt.flags & YEYE_TGT_SHOWN) why = "a second onset";
    else if (onset < e->tgt.t_on) why = "before the target appeared";
    else if (onset > now + YRT_S(1)) why = "more than 1 s ahead";
    if (why) {
        char line[96];
        snprintf(line, sizeof line, "target %u: %s", (unsigned)seq, why);
        yeye__text(e, now, "shown", line);
        return;
    }
    e->tgt.onset = onset;
    e->tgt.flags |= YEYE_TGT_SHOWN | yeye__be(e)->cal_shown(e, seq, onset);
}

static void yeye__lose(yeye_tracker* e, uint32_t why) {
    yeye__be(e)->disconnect(e, e->record == YEYE_RECORD_ON || e->record == YEYE_RECORD_STARTING);
    yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_LOST);
    yeye__tgt_cut(e);
    if (yeye__cal_active(e)) {
        e->cal.state = YEYE_CAL_ABORTED;
        e->cal.visible = false;
        e->cal.result = -1;
        yeye__cal_end_rec(e);
    }
    e->lost_at = e->st.last_rx_ns;
    e->next_try = yeye__after(yeye__now(e), e->d.retry_ns);
    e->st.eyelink_mode = -1;
    yeye__set_state(e, YEYE_LOST, why);
}

/* The next try after a failed one: retry_ns from the try's end, not its
 * start (an open without a tracker outlasts retry_ns), doubled at each
 * failure up to 8 x retry_ns. */
static int64_t yeye__retry_at(yeye_tracker* e) {
    int sh = e->conn_fails < 1 ? 0 : e->conn_fails > 4 ? 3 : e->conn_fails - 1;
    int64_t d = e->d.retry_ns;
    d = d > (INT64_MAX >> sh) ? INT64_MAX : d << sh;
    return yeye__after(yeye__now(e), d);
}

/* The connect's setup in the log: a SAVE record for each name read (the
 * first connect only), a CONNECT record for each desc.commands sent. From
 * yeye__connected(), and from yeye_close() for a connect the reader never
 * took (v0.8.1: its reads and commands went unlogged). */
static void yeye__conn_records(yeye_tracker* e, int64_t t) {
    yrt_payload u;
    int k;
    if (e->conn_saved && !e->rs_saved) {
        yeye__lock(yeye__mx(e));
        e->rs_saved = 1;
        yeye__unlock(yeye__mx(e));
        for (k = 0; k < e->rs_n; k++) {
            memset(&u, 0, sizeof u);
            u.i32[0] = e->rs_rc[k];
            u.u32[1] = YEYE_CMD_SAVE;
            yeye__rec(e, (uint16_t)YEYE_REC_COMMAND, t, &u);
            yeye__text(e, t, "read", e->rs_name[k]);
            if (e->rs_val[k][0]) yeye__text(e, t, "reply", e->rs_val[k]);
        }
    }
    if (e->cc_ran) {
        int failed = 0;
        for (k = 0; k < e->cc_ran; k++) {
            memset(&u, 0, sizeof u);
            u.i32[0] = e->cc_rc[k];
            u.u32[1] = YEYE_CMD_CONNECT;
            yeye__rec(e, (uint16_t)YEYE_REC_COMMAND, t, &u);
            yeye__text(e, t, "cmd", e->cc_text[k]);
            if (e->cc_reply[k][0]) yeye__text(e, t, "reply", e->cc_reply[k]);
            if (e->cc_rc[k] != YEYE_OK) failed++;
        }
        e->st.commands_failed = failed;
        e->cc_ran = 0;
    }
}

static void yeye__connected(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    yeye_info info = e->conn_info;
    yrt_payload u;
    int64_t t;
    int rc = e->conn_rc;
    e->st.rt_filter = e->conn_filtered != 0;
    if (e->conn_demoted > 0) {
        e->st.demoted += (uint32_t)e->conn_demoted;
#if defined(_WIN32)
        yeye__text(e, yeye__now(e), "sched", "the connect changed the process's priority class: put back");
#else
        yeye__text(e, yeye__now(e), "sched", "a real-time thread the connect started: set to SCHED_OTHER");
#endif
    }
    if (rc == YEYE__FATAL) {
        /* this try's reason, never an earlier text: v0.11.0 kept whatever
         * the caller's buffer held, a wait's TIMEOUT message too */
        yeye__why(e, e->conn_err[0] ? e->conn_err : "ysp_eye: the tracker was refused");
        yeye__text(e, yeye__now(e), "failed", e->why);
        yeye__set_state(e, YEYE_FAILED, YEYE_WHY_WRONG_DEVICE);
        return;
    }
    if (rc < 0) {
        yeye__why(e, e->conn_err);
        e->conn_fails++;
        e->st.open_fails++;
        e->next_try = yeye__retry_at(e);
        return;
    }
    /* desc.serial at every connect, a reconnect too, before RUNNING: no
     * sample of another unit reaches the sink, the stream or the ring. A
     * phone at the same address is not the expected one by trying again,
     * so FAILED, as a wrong EyeLink link version (and ysp/dpx.h's wrong
     * device) */
    if (e->serial_buf[0] && strcmp(info.serial, e->serial_buf) != 0) {
        be->disconnect(e, 0);
        yeye__lock(yeye__mx(e));
        snprintf(e->why, sizeof e->why, "ysp_eye: the tracker at %.63s is unit %.63s; desc.serial names %.63s", e->d.address,
                 info.serial[0] ? info.serial : "(no serial of 1 to 63 characters)", e->serial_buf);
        yeye__unlock(yeye__mx(e));
        /* yeye_info_get() names the unit the error names, not the last
         * good one; published with the state */
        e->info = info;
        yeye__text(e, yeye__now(e), "failed", e->why);
        yeye__set_state(e, YEYE_FAILED, YEYE_WHY_WRONG_DEVICE);
        return;
    }
    e->conn_fails = 0;
    /* a reason from before this connect would explain a later LOST */
    if (e->why[0]) yeye__why(e, "");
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
    if (info.serial[0]) yeye__text(e, t, "serial", info.serial);
    yeye__text(e, t, "lib", info.lib);
    yeye__text(e, t, "path", info.lib_path);
    if (e->state == YEYE_LOST) {
        memset(&u, 0, sizeof u);
        u.i64[0] = e->lost_at;
        u.i64[1] = t;
        yeye__rec(e, (uint16_t)YEYE_REC_GAP, t, &u);
    }
    yeye__conn_records(e, t);
    e->st.last_rx_ns = t;
    e->rate_t0 = t;
    e->rate_n0 = e->st.samples;
    e->next_probe = t;
    e->next_bracket = t;
    e->next_mode = t;
    e->next_clock_rec = t + YRT_S(1);
    e->st.eyelink_mode = be->mode ? be->mode(e) : -1;
    yeye__set_state(e, YEYE_RUNNING, YEYE_WHY_OPENED);
    if (be->record_poll && be->record_poll(e) == 1) yeye__set_record(e, YEYE_RECORD_ON, YEYE_WHY_TRACKER);
}

/* OPENING and LOST: start a try when it is due, take its answer when the
 * helper has one. Never waits. */
static void yeye__try_connect(yeye_tracker* e) {
    if (e->conn_busy) {
        if (!yeye__ld(&e->conn_done)) return;
        yeye__conn_join(e);
        e->conn_busy = 0;
        yeye__connected(e);
        return;
    }
    if (yeye__now(e) < e->next_try) return;
    e->conn_info = e->info;
    e->conn_rc = YEYE_ERR_TRACKER;
    e->conn_demoted = 0;
    e->conn_saved = 0;
    e->conn_err[0] = '\0';
    yeye__st(&e->conn_done, 0u);
    if (yeye__conn_start(e)) { e->conn_busy = 1; return; }
    yeye__why(e, "ysp_eye: the connect thread did not start");
    e->conn_fails++;
    e->st.open_fails++;
    e->next_try = yeye__retry_at(e);
}

/* --- marks ----------------------------------------------------------------------------- */

#define YEYE__Q_MARK   1u
#define YEYE__Q_KEY    2u
#define YEYE__Q_ACCEPT 3u
#define YEYE__Q_SHOWN  4u   /* t: the onset; n: the target's seq */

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
    if (n >= YEYE_TEXT_MAX || (e->d.backend == YEYE_BACKEND_EYELINK && n > YEYE__EL_MARK_MAX)) return YEYE_ERR_ARG;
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
    rc = yeye__be(e)->message ? yeye__be(e)->message(e, m->text, m->t, t0 - m->t, &dev, &flags, &sent_ms) : YEYE_ERR_NA;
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
        else if (m.kind == YEYE__Q_SHOWN) yeye__tgt_shown(e, m.n, m.t);
        else if (yeye__be(e)->cal) {
            int result = m.kind == YEYE__Q_ACCEPT && e->cal.state == YEYE_CAL_RESULT;
            int rc;
            if (m.kind == YEYE__Q_ACCEPT && e->tgt_on && e->cal.state == YEYE_CAL_TARGET) e->tgt.flags |= YEYE_TGT_ACCEPTED;
            rc =yeye__be(e)->cal(e, m.kind == YEYE__Q_KEY ? YEYE__CAL_KEY : YEYE__CAL_ACCEPT, (int)m.n, 0.0f, 0.0f);
            if (result) {
                /* the caller kept the result */
                e->cal.state = rc == YEYE_OK ? YEYE_CAL_DONE : YEYE_CAL_FAILED;
                yeye__cal_end_rec(e);
            }
        }
    }
}

/* --- requests ----------------------------------------------------------------------------- */

static void yeye__finish(yeye_tracker* e, int rc) {
    yeye__lock(yeye__mx(e));
    e->req.result = rc;
    e->req.state = e->req.waiter ? YEYE__REQ_DONE : YEYE__REQ_FREE;
    e->st.last_result = rc;
    /* in the lock that lets the caller return: published later, a
     * yeye_record_state() or yeye_stats_get() right after the return read
     * the state from before the request (STARTING after a start that
     * returned YEYE_OK; v0.6.1) */
    yeye__publish_locked(e);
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
    int op = e->req.op;
    memset(&u, 0, sizeof u);
    u.i32[0] = rc;
    u.u32[1] = op == YEYE__OP_READ ? YEYE_CMD_READ : op == YEYE__OP_NOTIFY ? YEYE_CMD_NOTIFY : YEYE_CMD_COMMAND;
    yeye__rec(e, (uint16_t)YEYE_REC_COMMAND, t, &u);
    yeye__text(e, t, op == YEYE__OP_READ ? "read" : op == YEYE__OP_NOTIFY ? "notify" : "cmd", e->req.a);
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
            if (r->op == YEYE__OP_CAL_START) {
                /* the snapshot showed STARTING: the last procedure's end, or
                 * IDLE, put back over it would hide that this start ended */
                memset(&e->cal, 0, sizeof e->cal);
                e->cal.what = r->what;
                e->cal.err_mean = e->cal.err_max = NAN;
                e->cal.state = YEYE_CAL_FAILED;
                e->cal.result = -1;
                yeye__cal_end_rec(e);
            }
            if (r->op == YEYE__OP_RECORD_STOP || r->op == YEYE__OP_CAL_STOP) yeye__finish(e, YEYE_OK);
            else yeye__finish(e, YEYE_ERR_STATE);
            return;
        }
        switch (r->op) {
        case YEYE__OP_COMMAND:
            rc = be->command(e, r->a);
            if (rc != YEYE_OK) { yeye__command_rec(e, rc); yeye__finish(e, rc); }
            return;
        case YEYE__OP_READ:
            rc = be->var(e, r->a);
            if (rc != YEYE_OK) { yeye__command_rec(e, rc); yeye__finish(e, rc); }
            return;
        case YEYE__OP_NOTIFY:
            rc = be->notify(e, r->a, r->blob, r->blob_n);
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
            /* the last procedure's targets, before the backend clears them */
            yeye__tgt_cut(e);
            e->tgt.seq = 0;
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
            yeye__tgt_cut(e);
            if (yeye__cal_active(e)) {
                /* a result discarded keeps its code and errors */
                if (e->cal.state != YEYE_CAL_RESULT) e->cal.result = YEYE__EL_ABORT_RESULT;
                e->cal.state = YEYE_CAL_ABORTED;
                e->cal.visible = false;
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
    case YEYE__OP_READ:
    case YEYE__OP_NOTIFY:
        rc = r->op == YEYE__OP_READ ? be->var_poll(e, r->reply, sizeof r->reply)
                                    : be->command_poll(e, r->reply, sizeof r->reply);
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

/* The caller's side: queue, and wait up to timeout_ns for the answer.
 * blob: yeye_pupil_core_notify()'s payload, else NULL. */
static int yeye__request_blob(yeye_tracker* e, int op, const char* a, const char* b, int what, float x, float y,
                              int64_t timeout_ns, char* reply, size_t cap, int64_t* value, const uint8_t* blob,
                              size_t blob_n) {
    int64_t end, real_end;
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
    if (blob && blob_n <= sizeof e->req.blob) {
        memcpy(e->req.blob, blob, blob_n);
        e->req.blob_n = (uint32_t)blob_n;
    }
    e->req.timeout_ns = timeout_ns;
    e->req.waiter = timeout_ns > 0;
    e->req.state = YEYE__REQ_QUEUED;
    if (op == YEYE__OP_CAL_START) {
        /* the snapshot shows STARTING at once, in the same lock as the
         * request: a publish between two lock sections would put the last
         * procedure's result back over it */
        memset(&e->cal_snap, 0, sizeof e->cal_snap);
        e->cal_snap.state = YEYE_CAL_STARTING;
        e->cal_snap.what = what;
        e->cal_snap.err_mean = e->cal_snap.err_max = NAN;
    }
    yeye__unlock(yeye__mx(e));
    if (timeout_ns <= 0) return YEYE_OK;
    end = yeye__after(yeye__now(e), timeout_ns);
    real_end = yeye__after(yrt_real_ns(), timeout_ns);
    for (;;) {
        /* the clocks before the look at the slot, outside the lock: read
         * after it, in the lock, a caller stalled there held the reader off
         * the slot and reported a request the tracker did as a TIMEOUT
         * (v0.10.0) */
        int64_t now = yeye__now(e);
        int late = now >= end || yrt_real_ns() >= real_end;
        if (e->d.manual) (void)yeye_poll(e);
        yeye__lock(yeye__mx(e));
        if (e->req.state == YEYE__REQ_DONE) {
            int rc = e->req.result;
            yeye__cut(reply, cap, e->req.reply);
            if (value) *value = e->req.value;
            if (rc < 0) snprintf(e->err, sizeof e->err, "ysp_eye: %s%s%.200s", yeye_strerror(rc),
                                 e->req.reply[0] ? ": " : "", e->req.reply);
            e->req.state = YEYE__REQ_FREE;
            yeye__unlock(yeye__mx(e));
            return rc;
        }
        /* a desc.now that does not move: the real clock ends the wait. Not
         * two equal reads: Windows' clock steps 100 ns. The real counter:
         * ysp/rt.h's virtual clock stands still while its driver spins or
         * naps here, with desc.now or without (v0.6.3) */
        if (late) {
            e->req.waiter = 0;   /* the reader frees the slot when it finishes */
            yeye__unlock(yeye__mx(e));
            snprintf(e->err, sizeof e->err, "ysp_eye: no answer within the wait");
            return YEYE_ERR_TIMEOUT;
        }
        yeye__unlock(yeye__mx(e));
        if (!e->d.manual && !e->d.now) yeye__nap(200000);
    }
}

static int yeye__request(yeye_tracker* e, int op, const char* a, const char* b, int what, float x, float y,
                         int64_t timeout_ns, char* reply, size_t cap, int64_t* value) {
    return yeye__request_blob(e, op, a, b, what, x, y, timeout_ns, reply, cap, value, NULL, 0);
}

/* --- the reader ------------------------------------------------------------------------------ */

static void yeye__running(yeye_tracker* e) {
    const yeye__backend* be = yeye__be(e);
    int64_t t = yeye__now(e), t_look = t;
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
        e->st.eyelink_mode = be->mode ? be->mode(e) : -1;
        if (e->record == YEYE_RECORD_ON && be->record_poll && be->record_poll(e) == 0)
            yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_TRACKER);
    }
    /* silent for silent_ns before the clock read that came before the
     * read: a reader stalled after an empty read took the clock after the
     * stall and made a sending tracker LOST (v0.12.1). A sample the read
     * took has a later last_rx_ns. LOST comes up to one step later */
    if (e->record == YEYE_RECORD_ON && e->d.silent_ns > 0 && !e->d.dummy) {
        int64_t since = e->st.last_rx_ns > e->record_since ? e->st.last_rx_ns : e->record_since;
        if (t_look - since > e->d.silent_ns) { yeye__lose(e, YEYE_WHY_SILENT); return; }
    }
    if (yeye__cal_active(e) && be->cal_poll) {
        int was = e->cal.state;
        (void)be->cal_poll(e, &e->cal);
        yeye__tgt_track(e);
        if (e->cal.state != was && (e->cal.state == YEYE_CAL_DONE || e->cal.state == YEYE_CAL_FAILED ||
                                    e->cal.state == YEYE_CAL_ABORTED || e->cal.state == YEYE_CAL_RESULT))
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
    /* a cost: the real counter, as a desc.now or the virtual clock stands
     * still within a step and read 0 (v0.6.3) */
    int64_t t0 = yrt_real_ns();
    if (e->state == YEYE_OPENING || e->state == YEYE_LOST) {
        yeye__try_connect(e);
    } else if (e->state == YEYE_RUNNING) {
        yeye__running(e);
    }
    if (e->state == YEYE_RUNNING) yeye__drain_queue(e);
    yeye__step_request(e);
    e->st.busy_ns += yrt_real_ns() - t0;
    yeye__publish(e);
}

#if defined(_WIN32)
static DWORD WINAPI yeye__thread(LPVOID arg)
#else
static void* yeye__thread(void* arg)
#endif
{
    yeye_tracker* e = (yeye_tracker*)arg;
    /* the library never runs on this thread (the connect helper), so it may
     * elevate before the first connect */
    if (!e->d.no_elevate) (void)yrt_thread_elevate(NULL);
    while (!yeye__stopping(e)) {
        yeye__step(e);
        if (e->state == YEYE_OPENING || e->state == YEYE_LOST) {
            /* a try in progress: look for its answer every ms */
            int64_t w = e->conn_busy ? YRT_MS(1) : e->next_try - yeye__now(e);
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

YEYE_API const char* yeye_error(const yeye_tracker* e) {
    yeye_tracker* m = (yeye_tracker*)(uintptr_t)e;   /* the lock only */
    const char* r;
    if (!e) return "ysp_eye: NULL tracker";
    if (!e->started) return e->err;
    /* why, not a copy into err: no thread but the caller's writes err, so
     * a state read on another thread cannot race the caller's reads. why
     * stays as it is once FAILED is published (v0.12.0) */
    yeye__lock(yeye__mx(m));
    r = e->snap.state == YEYE_FAILED && e->why[0] ? e->why : e->err;
    yeye__unlock(yeye__mx(m));
    return r;
}

/* The backends that connect to an address. */
static bool yeye__has_address(int backend) {
    return backend == YEYE_BACKEND_EYELINK || backend == YEYE_BACKEND_PUPIL_NEON || backend == YEYE_BACKEND_PUPIL_CORE;
}

YEYE_API bool yeye_open(yeye_tracker* e, const yeye_desc* desc) {
    const yeye__backend* be;
    int rc;
    if (!e) return false;
    /* A feeder may run across a close and this open, so the claim is not
     * touched: a feeder that holds it reads only the gate, which stays 0
     * until the open below has finished, and a feeder that then sees its value holds
     * the claim alone. The claim's 0 comes from a zeroed or closed handle. */
    yeye__st(&e->feed_gate, 0u);
    memset(e, 0, offsetof(yeye_tracker, feed_claim));
#define YEYE__FAIL(...) do { snprintf(e->err, sizeof e->err, "ysp_eye: " __VA_ARGS__); return false; } while (0)
    if (!desc) YEYE__FAIL("NULL desc");
    be = yeye__backend_of(desc->backend);
    if (!be) YEYE__FAIL("desc.backend must be YEYE_BACKEND_EYELINK, _PUPIL_NEON, _PUPIL_CORE, _MOUSE or _WEBCAM");
    if (desc->device == 0) YEYE__FAIL("desc.device must be > 0 (0 means unknown in ysp/input.h)");
    if (desc->role && strlen(desc->role) >= sizeof e->role_buf) YEYE__FAIL("desc.role: at most 31 characters");
    if (desc->address && strlen(desc->address) >= sizeof e->addr_buf) YEYE__FAIL("desc.address: at most 63 characters");
    if (desc->lib_path && strlen(desc->lib_path) >= sizeof e->path_buf) YEYE__FAIL("desc.lib_path: at most 259 characters");
    if (desc->serial && strlen(desc->serial) >= sizeof e->serial_buf) YEYE__FAIL("desc.serial: at most 63 characters");
    /* a serial that the backend never reports could never match: refused
     * here, not as a FAILED after the first connect */
    if (desc->serial && desc->serial[0] && desc->backend != YEYE_BACKEND_PUPIL_NEON)
        YEYE__FAIL("desc.serial: %s reports no serial (EyeLink's SDK and Pupil Remote have none); leave it NULL",
                   be->name);
    if (desc->clock != YEYE_CLOCK_BRACKET && desc->clock != YEYE_CLOCK_SDK) YEYE__FAIL("desc.clock: YEYE_CLOCK_BRACKET or _SDK");
    if (desc->msg_offset != YEYE_MSG_TEXT && desc->msg_offset != YEYE_MSG_EXECTIME)
        YEYE__FAIL("desc.msg_offset: YEYE_MSG_TEXT or _EXECTIME");
    if (desc->screen_w < 0 || desc->screen_h < 0 || desc->screen_w > 32767 || desc->screen_h > 32767)
        YEYE__FAIL("desc.screen_w, screen_h: 0 to 32767");
    if (desc->port < 0 || desc->port > 65535) YEYE__FAIL("desc.port: 0 to 65535");
    /* v0.9.0: a field the backend does not read is refused, not dropped.
     * dummy on Neon or Core connected to the real device the caller meant
     * to keep out of the test; a port elsewhere named a service that is
     * not there. */
    if (desc->dummy && desc->backend != YEYE_BACKEND_EYELINK)
        YEYE__FAIL("desc.dummy: EyeLink's simulation; %s has none, and the open would %s. %s", be->name,
                   desc->backend == YEYE_BACKEND_MOUSE ? "run the emulation anyway" : "reach a real device",
                   desc->backend == YEYE_BACKEND_PUPIL_NEON   ? "Without a phone, give the address and port of tests/eye/mock_neon.py"
                   : desc->backend == YEYE_BACKEND_PUPIL_CORE ? "Without Capture, give the address and port of tests/eye/mock_pupil_core.py"
                   : desc->backend == YEYE_BACKEND_MOUSE      ? "Leave dummy false"
                                                              : "Without a camera, feed recorded frames (yeye_cam_feed)");
    if (desc->port && desc->backend != YEYE_BACKEND_PUPIL_NEON && desc->backend != YEYE_BACKEND_PUPIL_CORE)
        YEYE__FAIL("desc.port %d: %s takes no port (Neon and Core only); leave it 0", desc->port, be->name);
    if (desc->stream && !desc->stream->rec) YEYE__FAIL("desc.stream is not initialized (yeye_stream_init)");
    if (desc->probe_ns < 0 || desc->max_width_ns < 0 || desc->retry_ns < 0 || desc->poll_ns < 0)
        YEYE__FAIL("desc.probe_ns, max_width_ns, retry_ns and poll_ns must be >= 0");
    {
        size_t at = 0, n, i;
        const char* s = NULL;
        int k = 0, ok;
        while (desc->eyelink_restore && (n = yeye__line(desc->eyelink_restore, &at, &s)) > 0) {
            if (k == YEYE_EYELINK_RESTORE_MAX) YEYE__FAIL("desc.eyelink_restore: at most %d names", YEYE_EYELINK_RESTORE_MAX);
            ok = n < YEYE_EYELINK_VAR_NAME_MAX;
            for (i = 0; ok && i < n; i++)
                ok = (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') ||
                     s[i] == '_';
            if (!ok) YEYE__FAIL("desc.eyelink_restore[%d]: a variable's name, 1 to 63 letters, digits and underscores", k);
            memcpy(e->rs_name[k], s, n);
            e->rs_name[k++][n] = '\0';
        }
        e->rs_n = k;
        k = 0;
        at = 0;
        while (desc->commands && (n = yeye__line(desc->commands, &at, &s)) > 0) {
            if (k == YEYE_COMMANDS_MAX) YEYE__FAIL("desc.commands: at most %d commands", YEYE_COMMANDS_MAX);
            ok = n < YEYE_TEXT_MAX;
            /* a control byte: what a tracker makes of it is not known, and the
             * TEXT record would not read back as one line */
            for (i = 0; ok && i < n; i++) ok = (unsigned char)s[i] >= 0x20 && (unsigned char)s[i] != 0x7f;
            if (!ok) YEYE__FAIL("desc.commands[%d]: 1 to %d characters, no control bytes", k, YEYE_TEXT_MAX - 1);
            memcpy(e->cc_text[k], s, n);
            e->cc_text[k++][n] = '\0';
        }
        e->cc_n = k;
    }
    /* the backends that read a variable, and the emulation that stands in
     * for one (it saves nothing): a restore list elsewhere is a mistake */
    if (e->rs_n > 0 && desc->backend != YEYE_BACKEND_EYELINK && desc->backend != YEYE_BACKEND_MOUSE)
        YEYE__FAIL("desc.eyelink_restore: %s reads no variables (EyeLink only)", be->name);
    if (e->cc_n > 0 && !be->command) YEYE__FAIL("desc.commands: %s takes no commands", be->name);
    e->d = *desc;
    e->d.eyelink_restore = NULL;   /* the copies in rs_name: the caller's need not outlive this call */
    e->d.commands = NULL;  /* and in cc_text */
    /* the reader reads them again at every reconnect: the caller's strings
     * need not outlive this call */
    snprintf(e->role_buf, sizeof e->role_buf, "%s", desc->role && desc->role[0] ? desc->role : "eye");
    if (desc->backend == YEYE_BACKEND_PUPIL_NEON && !(desc->address && desc->address[0]))
        YEYE__FAIL("desc.address: the phone's IP address, as the Neon Companion app shows it");
    /* the mouse and the webcam have no address: "", not EyeLink's default,
     * which the log and yeye_info's readers took for a tracker's */
    snprintf(e->addr_buf, sizeof e->addr_buf, "%s",
             !yeye__has_address(desc->backend)          ? ""
             : desc->address && desc->address[0]        ? desc->address
             : desc->backend == YEYE_BACKEND_PUPIL_CORE ? "127.0.0.1" : "100.1.1.1");
    snprintf(e->path_buf, sizeof e->path_buf, "%s", desc->lib_path ? desc->lib_path : "");
    snprintf(e->serial_buf, sizeof e->serial_buf, "%s", desc->serial ? desc->serial : "");
    e->d.role = e->role_buf;
    e->d.address = e->addr_buf;
    e->d.lib_path = e->path_buf;
    e->d.serial = e->serial_buf;
    if (e->d.probe_ns == 0) e->d.probe_ns = YRT_MS(20);
    if (e->d.max_width_ns == 0) e->d.max_width_ns = be->width_ns;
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
    e->st.eyelink_mode = -1;
    e->cal.err_mean = e->cal.err_max = NAN;
    {
        int64_t t = yeye__now(e);
        yeye__text(e, t, "role", e->d.role);
        yeye__text(e, t, "backend", be->name);
        if (yeye__has_address(desc->backend))
            yeye__text(e, t, "address", desc->backend == YEYE_BACKEND_EYELINK && e->d.dummy ? "(simulation)" : e->d.address);
        if (e->serial_buf[0]) yeye__text(e, t, "unit", e->serial_buf);
    }
    yeye__set_state(e, YEYE_OPENING, YEYE_WHY_START);
    e->next_try = yeye__now(e);
    e->started = 1;
    yeye__st(&e->feed_gate, yeye__gate_of(desc->backend));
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
        be->unload(e);   /* it waits for a feed in progress, before the locks go */
        yeye__st(&e->feed_gate, 0u);
        yeye__lock_free(yeye__qmx(e));
        yeye__lock_free(yeye__mx(e));
        e->started = 0;
        YEYE__FAIL("the reader thread did not start");
    }
#undef YEYE__FAIL
    return true;
}

/* desc.eyelink_restore at the close, with the link up and the reader ended: the
 * recording stopped and a procedure ended first (the tracker refuses a
 * sample_rate while it records), then each value that was read goes back
 * as "name = value", in the order of desc.eyelink_restore. A refusal is
 * logged and the others still go. */
static void yeye__restore(yeye_tracker* e, int recording) {
    const yeye__backend* be = yeye__be(e);
    int k;
    /* the tracker's own word too: a recording the Host PC's operator
     * started, or one the reader never took (a close during a connect) */
    if (!recording && be->record_poll && be->record_poll(e) == 1) recording = 1;
    if (recording && be->record) {
        int64_t end = yeye__after(yeye__now(e), YRT_MS(500)), real_end = yeye__after(yrt_real_ns(), YRT_MS(500));
        if (be->record(e, 0) == YEYE_OK)
            while (be->record_poll(e) != 0 && yeye__now(e) < end && yrt_real_ns() < real_end)
                if (!e->d.now) yeye__nap(200000);
    }
    if (yeye__cal_active(e) && be->cal) (void)be->cal(e, YEYE__CAL_STOP, 0, 0.0f, 0.0f);
    for (k = 0; k < e->rs_n; k++) {
        char text[YEYE_TEXT_MAX], reply[256];
        yrt_payload u;
        int64_t t;
        int rc;
        if (e->rs_rc[k] != YEYE_OK) continue;
        /* the save refused what does not fit (YEYE_ERR_ARG); never a
         * command cut short */
        if (yeye__restore_cmd(e->rs_name[k], e->rs_val[k], text) < 0) continue;
        rc = yeye__cmd_wait(e, text, reply, sizeof reply, YRT_MS(500));
        t = yeye__now(e);
        memset(&u, 0, sizeof u);
        u.i32[0] = rc;
        u.u32[1] = YEYE_CMD_RESTORE;
        yeye__rec(e, (uint16_t)YEYE_REC_COMMAND, t, &u);
        yeye__text(e, t, "cmd", text);
        if (reply[0]) yeye__text(e, t, "reply", reply);
    }
}

YEYE_API void yeye_close(yeye_tracker* e) {
    const yeye__backend* be;
    int restored = 0;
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
    if (e->conn_busy) {
        /* a try in progress ends first: the library's time-out without a
         * tracker; a link it made closes again */
        yeye__conn_join(e);
        e->conn_busy = 0;
        if (e->conn_rc == YEYE_OK) {
            /* a connect the reader never took: it may have read and set
             * values all the same, so they are logged and written back */
            yeye__conn_records(e, yeye__now(e));
            if (e->rs_saved) { yeye__restore(e, 0); restored = 1; }
            be->disconnect(e, 0);
        }
    }
    if (e->state == YEYE_RUNNING) {
        int rec = e->record == YEYE_RECORD_ON || e->record == YEYE_RECORD_STARTING;
        /* the marks already queued go out before the link closes; a
         * procedure's targets are written while the ring is still ours */
        yeye__drain_queue(e);
        yeye__tgt_cut(e);
        if (e->rs_saved) { yeye__restore(e, rec); rec = 0; }
        be->disconnect(e, rec);
        yeye__set_record(e, YEYE_RECORD_OFF, YEYE_WHY_STOP);
    } else if (e->rs_saved && !restored) {
        yeye__text(e, yeye__now(e), "restore", "link down: not written");
    }
    /* yeye_error() gives why only while open; a program that saw FAILED
     * in yeye_state(), closed and then logged the error gets the reason,
     * as before v0.12.0. The reader has ended, so why needs no lock */
    if (e->state == YEYE_FAILED && e->why[0]) snprintf(e->err, sizeof e->err, "%s", e->why);
    e->st.eyelink_mode = -1;
    yeye__set_state(e, YEYE_CLOSED, YEYE_WHY_STOP);
    yeye__publish(e);
    be->unload(e);
    yeye__st(&e->feed_gate, 0u);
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
    int64_t end, real_end;
    if (!e) return YEYE_ERR_STATE;
    if (!e->started) {
        snprintf(e->err, sizeof e->err, "ysp_eye: yeye_wait_running: not open");
        return YEYE_ERR_STATE;
    }
    end = yeye__after(yeye__now(e), timeout_ns > 0 ? timeout_ns : 0);
    real_end = yeye__after(yrt_real_ns(), timeout_ns > 0 ? timeout_ns : 0);
    for (;;) {
        /* the clocks before the state, as in yeye__request() (v0.10.0) */
        int64_t now = yeye__now(e);
        int late = now >= end || yrt_real_ns() >= real_end;
        int s, rc = 0;
        if (e->d.manual) (void)yeye_poll(e);
        /* the look and the message in one hold of the lock, so the state
         * the wait returns is the state its message names; the reason is
         * the reader's why, which no message of the caller's overwrites
         * (v0.12.0: a wait that looked before FAILED and wrote after it put
         * its TIMEOUT message over the reason, and the next wait kept it) */
        yeye__lock(yeye__mx(e));
        s = e->snap.state;
        if (s == YEYE_RUNNING) {
            rc = YEYE_RUNNING;
        } else if (s == YEYE_FAILED) {
            /* the reason: yeye_error() gives why */
            rc = YEYE_ERR_STATE;
        } else if (s == YEYE_CLOSED) {
            snprintf(e->err, sizeof e->err, "ysp_eye: %s: the tracker is %s", e->d.role, yeye_state_name(s));
            rc = YEYE_ERR_STATE;
        } else if (late) {
            /* as in yeye__request(): the real counter ends a wait on a
             * desc.now that does not move, also on the virtual clock, where
             * the nap below does not move yrt_now_ns() either (v0.6.3).
             * The last failed try's reason, if it gave one */
            const char* why = strncmp(e->why, "ysp_eye: ", 9) == 0 ? e->why + 9 : e->why;
            snprintf(e->err, sizeof e->err, "ysp_eye: %s: not running within the wait (state %s)%s%.180s", e->d.role,
                     yeye_state_name(s), why[0] ? ": " : "", why);
            rc = YEYE_ERR_TIMEOUT;
        }
        yeye__unlock(yeye__mx(e));
        if (rc) return rc;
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
    if (e->d.backend == YEYE_BACKEND_MOUSE) {
        /* the gaze is made here from a fed position: no eye was measured */
        s.tier = (uint8_t)YIN_TIER_SIM;
        s.note = "ysp_eye: mouse emulation; synthetic gaze from a fed position";
        return s;
    }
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
    return f->t0_ns + (int64_t)llround((double)(dev_ns - yeye__dev_of_ticks(f->ticks0)) * f->ns_per_tick);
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

YEYE_API int yeye_eyelink_read(yeye_tracker* e, const char* name, char* reply, size_t cap, int64_t timeout_ns) {
    size_t k, n;
    if (reply && cap) reply[0] = '\0';
    if (!e) return YEYE_ERR_ARG;
    n = name ? strlen(name) : 0;
    /* a name is one word: a space or a control byte would make the request
     * another one (a "name = value" is a command) */
    for (k = 0; k < n; k++)
        if ((unsigned char)name[k] <= ' ' || name[k] == '=' || (unsigned char)name[k] == 0x7f) n = 0;
    if (n == 0 || n >= YEYE_TEXT_MAX) {
        snprintf(e->err, sizeof e->err, "ysp_eye: a variable's name is 1 to 240 characters, no spaces, no '=', "
                                        "no control bytes");
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->var) return YEYE_ERR_NA;
    return yeye__request(e, YEYE__OP_READ, name, NULL, 0, 0.0f, 0.0f, timeout_ns, reply, cap, NULL);
}

YEYE_API int yeye_pupil_core_notify(yeye_tracker* e, const char* subject, const void* payload, size_t n, int64_t timeout_ns) {
    uint8_t m[YEYE_PUPIL_CORE_NOTIFY_MAX + 160];
    char why[96];
    size_t k, len;
    int mn;
    if (!e) return YEYE_ERR_ARG;
    len = subject ? strlen(subject) : 0;
    /* the subject is the topic's tail, which subscribers match by prefix:
     * Capture's own subjects use letters, digits, '.' and '_' */
    for (k = 0; k < len; k++) {
        char c = subject[k];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '-'))
            len = 0;
    }
    if (len == 0 || len >= YEYE_PUPIL_CORE_SUBJECT_MAX) {
        snprintf(e->err, sizeof e->err, "ysp_eye: a subject is 1 to %d letters, digits, '.', '_' or '-'",
                 YEYE_PUPIL_CORE_SUBJECT_MAX - 1);
        return YEYE_ERR_ARG;
    }
    if (n > YEYE_PUPIL_CORE_NOTIFY_MAX || (n && !payload)) {
        snprintf(e->err, sizeof e->err, "ysp_eye: a notification's payload is 0 to %d bytes", YEYE_PUPIL_CORE_NOTIFY_MAX);
        return YEYE_ERR_ARG;
    }
    mn = yeye__pl_core_notify_merge(m, sizeof m, subject, (const uint8_t*)payload, n, why, sizeof why);
    if (mn < 0) {
        snprintf(e->err, sizeof e->err, "ysp_eye: %s", why);
        return YEYE_ERR_ARG;
    }
    if (yeye__be(e) && !yeye__be(e)->notify) return YEYE_ERR_NA;
    return yeye__request_blob(e, YEYE__OP_NOTIFY, subject, NULL, 0, 0.0f, 0.0f, timeout_ns, NULL, 0, NULL, m,
                              (size_t)mn);
}

YEYE_API int yeye_eyelink_saved(yeye_tracker* e, int k, char* value, size_t cap) {
    int rc;
    if (value && cap) value[0] = '\0';
    if (!e || !e->started) return YEYE_ERR_STATE;
    if (k < 0 || k >= e->rs_n) return YEYE_ERR_ARG;
    yeye__lock(yeye__mx(e));
    if (!e->rs_saved) rc = YEYE_ERR_STATE;
    else {
        rc = e->rs_rc[k];
        yeye__cut(value, cap, e->rs_val[k]);
    }
    yeye__unlock(yeye__mx(e));
    return rc;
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

/* Checked against what yeye_cal_poll() shows now, so a caller that polled
 * before the reader moved on hears it at once; the reader checks again
 * when it takes the call (yeye__tgt_shown). Writes no yeye_error(): any
 * thread may call it. */
YEYE_API int yeye_cal_shown(yeye_tracker* e, uint32_t target_seq, int64_t onset_ns) {
    int shown;
    if (!e || !e->started) return YEYE_ERR_STATE;
    if (!yeye__be(e)->cal_shown) return YEYE_ERR_NA;
    if (target_seq == 0 || onset_ns <= 0) return YEYE_ERR_ARG;
    yeye__lock(yeye__mx(e));
    shown = e->cal_snap.state == YEYE_CAL_TARGET && e->cal_snap.visible && e->cal_snap.target_seq == target_seq;
    yeye__unlock(yeye__mx(e));
    if (!shown) return YEYE_ERR_STATE;
    return yeye__enqueue(e, YEYE__Q_SHOWN, NULL, 0, onset_ns, target_seq);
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
