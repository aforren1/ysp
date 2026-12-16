/* ysp/dpx.h - v0.2.1 - public domain single-header VPixx device glue
 *
 *   The device side of VPixx hardware (DATAPixx 1, 2 and 3, VIEWPixx,
 *   PROPixx and its controller, the TRACKPixx host device) on the ysp_rt
 *   clock: the device's nanosecond clock mapped by a BRACKET fit, the
 *   digital input log (RESPONSEPixx buttons, TTL inputs) as ysp/input.h
 *   events from a reader thread, digital outputs set or pulsed by the
 *   device's own schedule, at once or at the next vertical sync, Pixel
 *   Mode and pixel sync, the PROPixx sequencer program and orientation,
 *   the video modes (M16, C48, L48) and their CLUT. Pure functions give
 *   the sub-frame layout of each sequencer program (the quadrants and
 *   color channels of QUAD4X and QUAD12X, their onsets from a measured
 *   frame period) and reference encoders for M16 and C48.
 *   VPixx's libdpx is loaded at run time; nothing links it, and no VPixx
 *   header is included. docs/dpx.md has the decisions and the results;
 *   docs/devices_spec.md (section 10) is the plan.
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
 *       #define YSP_DPX_IMPLEMENTATION
 *       #include "ysp/dpx.h"
 *
 *       static ydpx_lib lib;
 *       if (!ydpx_lib_open(&lib, NULL)) die(ydpx_lib_error(&lib));
 *
 *       static ydpx_dev dpx;                            // ~61 KB
 *       ydpx_desc d = { 0 };
 *       d.lib = &lib;
 *       d.role = "vpixx";
 *       d.key = "dpx:";                                 // any device
 *       d.device = 5;                                   // the role's index
 *       d.sink = to_bridge;                             // yscr_push_input()
 *       d.ring = &log_ring;
 *       if (!ydpx_open(&dpx, &d)) die(ydpx_error(&dpx));
 *       ydpx_ident id;
 *       ydpx_identity(&dpx, &id);                       // model, firmware, serial
 *       int rc = ydpx_out_pulse(&dpx, 12, YRT_MS(1));   // 1 ms on DOUT 15:0
 *       if (rc < 0) fprintf(stderr, "pulse: %s\n", ydpx_strerror(rc));
 *       ...
 *       ydpx_close(&dpx);
 *       ydpx_lib_close(&lib);
 *
 *   ---------------------------------------------------------------------
 *   THE LIBRARY (ydpx_lib)
 *   ---------------------------------------------------------------------
 *   ydpx_lib_open(lib, path) opens libdpx and finds the functions this
 *   header uses (declared from libdpx.h; the struct names them without
 *   "DPx"). path NULL tries $YSP_DPX_PATH, then libdpx.dll (Windows),
 *   libdpx.so and the VPixx Software Tools install path (Linux),
 *   libdpx.dylib (macOS). path YDPX_LIB_SELF ("@self") takes the functions
 *   from the program itself (a program that links libdpx). Returns true,
 *   or false with the reason in ydpx_lib_error(lib): where it looked, or
 *   the name of a required function that is missing. Optional functions
 *   (YDPX_FEAT_*: Pixel Mode, pixel sync, video, PROPixx, the serial) may
 *   be missing; a call that needs one returns YDPX_ERR_SYMBOL and names
 *   it. lib->missing has the YDPX_FEAT_* bits of what is missing.
 *   Tested with the libdpx.so of VPixx Software Tools of 2024-10-23
 *   (vpixx-device-server release_9.1); libdpx has no version function, so
 *   the minimum is that build's symbol set: the 37 required functions in
 *   the struct, all present in it, as are the 33 optional ones. A caller may fill the table itself (a
 *   test's fake), leave handle NULL and call ydpx_lib_init(lib).
 *   libdpx keeps one global state (the selected device, the register
 *   cache, the last error), so the table holds the one lock every libdpx
 *   call of this header takes, and one instance per library at a time.
 *   ydpx_lib_close() after the instance closed; safe on a zeroed table,
 *   after a failed open, and twice. ydpx_lib_sym(lib, name) finds any
 *   other libdpx function (TPx* for a TRACKPixx backend).
 *
 *   How libdpx reaches the device (docs/dpx.md, "The transport"): on
 *   Linux each register call is a request over TCP to VPixx's device
 *   server (127.0.0.1:9827), which owns the USB device. No server: open
 *   fails with "no VPixx device server". A raw request to the server
 *   took 8.8 us at p50 and 11 us at p99 (5000 trips, no device, the
 *   socket as libdpx sets it; i5-14500, Debian 12, kernel 6.11, idle);
 *   the USB transfer behind it (one 125 us microframe for a write, 250 us
 *   for a write and read back, libdpx.h) is not measured.
 *   DPxSelectDevice() is local (a table look-up), but an absent device
 *   prints "ERROR: Invalid device ..." to stderr and sets libdpx's error,
 *   so this header calls DPxDetectDevice() before each select.
 *
 *   ---------------------------------------------------------------------
 *   OPEN, MATCH KEYS AND THE LIFECYCLE
 *   ---------------------------------------------------------------------
 *   Key: "dpx:" (or NULL) takes the system libdpx finds; "dpx:<serial>"
 *   takes it when its I/O device's serial (DPxGetSerialNumber) is that
 *   one. ydpx_open() calls DPxOpen() and returns false with the reason
 *   when no device answers: no server, no device, the wrong serial, the
 *   RAM too small for desc's buffers. Identification picks the I/O device
 *   (the first of DATAPixx3, DATAPixx2, DATAPixx, VIEWPixx, PROPixx
 *   controller, by DPxDetectDevice) and notes a PROPixx (the sequencer)
 *   and a TRACKPixx. ydpx_identity() gives the model, part number,
 *   firmware revisions, RAM and serial; a YDPX_REC_IDENT record and TEXT
 *   records "model ...", "serial ..." log them.
 *   The states and their numbers are ysp/device.h's:
 *     RUNNING  open and polled
 *     LOST     libdpx reported an error (DPxGetError() < 0), DPxIsReady()
 *              went 0, or the device clock stood still for stall_ns
 *              (100 ms): DPxClose(), then DPxOpen() every retry_ns (1 s)
 *     FAILED   a device came back with another serial than the key's
 *     CLOSED   closed
 *   On reconnect the fit starts again (a power cycle resets the device
 *   clock), the DIN log, the DOUT table and the stored configuration
 *   (Pixel Mode, pixel sync, DIN drive, video mode, sequencer, orientation)
 *   are written again in one batch, and a GAP record gives the last good
 *   poll and the time it ran again.
 *
 *   ---------------------------------------------------------------------
 *   TIME
 *   ---------------------------------------------------------------------
 *   One fit of ysp/rt.h (DEVICE CLOCK FIT), BRACKET, 1 ns ticks, clock_id
 *   desc.device: every poll is a pair, the ysp_rt time after
 *   DPxUpdateRegCache() with the device's DPxGetNanoTime() from the
 *   register read back, the width the round trip. The fit keeps the
 *   tightest pair of each 200 ms bucket and refuses pairs wider than
 *   1.3 ms. PsychDataPixx's syncClocks (docs/dpx.md, "Clock") also brackets
 *   a register write, but in bursts of up to 0.5 s with a marker read, and
 *   fits after the session; here the pairs cost nothing extra (the poll
 *   reads the registers anyway) and the map is online, with CLOCK records
 *   for an offline refit. Every event: t (ysp_rt ns, the map of the
 *   device's timetag, never later than the read), ticks the timetag's low
 *   32 bits with YIN_DEVTICKS, unc_us the fit's widest bracket plus its
 *   spread (65535 before the fit has a map). ydpx_map() maps any device
 *   time from any thread. ydpx_source() is tier UNKNOWN: no loopback has
 *   checked a VPixx source (docs/dpx.md says what one must measure).
 *
 *   ---------------------------------------------------------------------
 *   INPUTS
 *   ---------------------------------------------------------------------
 *   The DIN log: DPxEnableDinLogTimetags() and DPxEnableDinLogEvents()
 *   make the device write each transition of DIN 15:0 to its RAM ring
 *   (din_base, din_bytes) as 10 bytes, a uint64 ns timetag and a uint16
 *   datum, both little-endian (ydpx_din_record()). Each poll reads the
 *   write address from the register cache and the new records with one
 *   DPxReadRam(). Each changed bit in box_bits | sync_bits is one event on
 *   desc.sink: kind YIN_KIND_BOX for box_bits, YIN_KIND_SYNC for sync_bits;
 *   control the bit + 1; type PRESS when the bit is active (1, or 0 for a
 *   bit in active_low), else RELEASE; value 1 or 0; x the datum. Defaults:
 *   box_bits 0x1F and active_low 0x1F, a RESPONSEPixx (red, yellow, green,
 *   blue, white on DIN 0 to 4, pressed is 0, ResponsePixx.m);
 *   desc.din_custom takes the three masks as given. desc.debounce turns
 *   on the device's 30 ms debounce. With ysp/screen.h included before the
 *   implementation, a NULL sink is yscr_push_input(). Sinks run on the
 *   reader thread outside every lock: quick and thread-safe.
 *   ydpx_din_drive(dev, dir, value) drives DIN pins set in dir (the
 *   RESPONSEPixx lights are DIN 16 to 20, dir 0x1F0000).
 *   Analog input (the ADC) is not built (docs/dpx.md, "Not built").
 *
 *   ---------------------------------------------------------------------
 *   OUTPUTS (any thread)
 *   ---------------------------------------------------------------------
 *     ydpx_out_set(dev, value, mask)     DOUT bits in mask (24) to value,
 *                                        one register write, at once
 *     ydpx_out_pulse(dev, code, width)   DOUT 15:0 to code for width ns,
 *                                        then 0: the DOUT schedule times
 *                                        both edges on the device (100 ns
 *                                        to 4.29 s; code < 65536)
 *     ydpx_out_vsync(dev, code, width, deadline)
 *                                        the same, set (width 0, 24 bits)
 *                                        or pulse, written at the leading
 *                                        edge of the next vertical sync
 *   Each latches the device clock as it takes effect (DPxSetMarker); the
 *   next poll reads the marker and writes a YDPX_REC_MARK record with the
 *   device time and its ysp_rt map, so every output has a device time.
 *   One marker register: an output before the poll read the last one's
 *   marker takes it over (counted in marks_lost). A pulse uses a table of
 *   codes 0 to 255 written to RAM at dout_base at open; a code from 256
 *   costs one DPxWriteRam() more. The schedule drives DOUT 15:0 only, all
 *   16 bits (libdpx.h), and ends a pulse at 0: a ydpx_out_set() of bits
 *   15:0 while a pulse runs is undone at the pulse's end. Keep levels on
 *   DOUT 23:16 when pulses share the port. A vsync output returns after its write; the
 *   device holds the write until the sync, and the next round trip waits
 *   for it (up to one frame). Each call on an open instance, failed or
 *   not, is one YDPX_REC_OUT record in ysp/device.h's OUT layout: i64[0]
 *   before, i64[1] after, i64[2] the width, i64[3] the deadline (vsync),
 *   u32[8] the code, u16[18] flags, u16[19] the output's number. Calls
 *   return YDPX_OK or a YDPX_ERR_* and never write ydpx_error(): several
 *   threads may call them. A failed call's record has flag FAILED; one
 *   refused before it reached libdpx (ARG, or STATE when not RUNNING)
 *   wrote nothing, and its i64[1] equals i64[0]. ydpx_stats counts the
 *   calls (outs, outs_failed; flips, flips_failed for flag FLIP) and keeps
 *   the last failure's code (out_err) and number (out_err_seq): a trigger
 *   channel's callback returns nothing, so this is where its failures
 *   show. A closed instance counts and records nothing.
 *
 *   ---------------------------------------------------------------------
 *   CONFIGURATION (the thread that opened)
 *   ---------------------------------------------------------------------
 *   Each call writes, reads back, refuses a value the device did not take
 *   (YDPX_ERR_READBACK; the value is then not stored, and the device keeps
 *   what it read back until the next call or reconnect writes the stored
 *   configuration), stores a value it took for a reconnect and writes a
 *   YDPX_REC_CONFIG record (u32[0] YDPX_CFG_*, u32[1] the value asked,
 *   u32[2] the value read back, i32[3] the result):
 *     ydpx_pixel_mode(dev, YDPX_PIXEL_OFF, _RGB, _GB or _B)
 *     ydpx_psync(dev, line, YDPX_PSYNC_SINGLE_LINE | YDPX_PSYNC_BLANK_LINE)
 *     ydpx_din_drive(dev, dir, value)
 *     ydpx_vid_mode(dev, YDPX_VID_C24, _L48, _M16, _C48, ...)
 *     ydpx_vid_clut(dev, clut[768])      R0 G0 B0 R1 ..., at the next blank;
 *                                        no read back: stored when libdpx
 *                                        reports no error
 *     ydpx_seq_set(dev, YDPX_SEQ_QUAD4X, ...)   the PROPixx sequencer
 *     ydpx_ppx_orient(dev, YDPX_ORIENT_REAR | YDPX_ORIENT_CEILING)
 *   and read: ydpx_seq_get(), ydpx_video() (the device's measured frame
 *   period, size, mode, program, orientation). ydpx_cap(ident, YDPX_FEAT_*)
 *   says whether VPixx documents a feature for the model and firmware:
 *   YES, NO (with the reason), or TRY (undocumented: the read back
 *   decides). The table and the libdpx function behind each feature are
 *   in docs/dpx.md, "Capabilities".
 *
 *   ---------------------------------------------------------------------
 *   SUB-FRAMES AND ENCODINGS (pure; any thread)
 *   ---------------------------------------------------------------------
 *   ydpx_subframes_get(prog, w, h, period_ns, orient, &sf) gives what the
 *   PROPixx shows of one input frame: n sub-frames, each a source
 *   rectangle of the input, the channel shown (all three, or one shown as
 *   grey), its onset and length in ns from the frame's start. QUAD4X: Q1
 *   top left, Q2 top right, Q3 bottom left, Q4 bottom right, w/2 x h/2,
 *   shown in that order, each full screen. QUAD12X: the red channel of Q1
 *   to Q4, then green, then blue, each grey. Onsets are k * period / n
 *   from the period you give (ydpx_video(): the device's measurement),
 *   never a nominal rate. latency_ns (one period) is an upper bound: VPixx
 *   says the PROPixx waits for a complete frame, which arrives about
 *   h / vtotal of a period after its first line (ydpx_video()). The
 *   sources and what is not verified are in
 *   docs/dpx.md, "Sub-frames". ydpx_m16_encode/_decode and
 *   ydpx_c48_encode/_decode are the reference CPU encodings of the video
 *   modes M16 (red the high byte, green the low byte, blue the overlay
 *   index) and C48 (two pixels per color: the high bytes, then the low).
 *
 *   ---------------------------------------------------------------------
 *   RECORDS (desc.ring)
 *   ---------------------------------------------------------------------
 *   Source YRT_SRC_DEVICE, aux = desc.device (the role's index, so the
 *   records sit with ysp/device.h's). Kinds 1, 2, 3 and 5 have the layouts
 *   of YDEV_REC_STATE, _GAP, _TEXT and _OUT; 64 and up are this header's:
 *   IDENT (u32[0] model, [1] part, [2] firmware, [3] RAM bytes, [4] the
 *   PROPixx firmware or 0, [5] YDPX_HAS_*), CONFIG, MARK (i64[0] the
 *   device ns of the latch, i64[1] its ysp_rt map or 0, i64[2] the
 *   output's i64[0], u32[6] the code, u16[14] flags, u16[15] the output's
 *   number).
 *   The fit's CLOCK and FIT records go to the same ring (YRT_SRC_RT).
 *
 *   ---------------------------------------------------------------------
 *   THREADS AND MANUAL MODE
 *   ---------------------------------------------------------------------
 *   ydpx_open() starts one reader thread with explicit SCHED_OTHER
 *   attributes (not its creator's policy); it elevates itself with
 *   yrt_thread_elevate() unless desc.no_elevate. It polls every poll_ns
 *   (1 ms): one DPxUpdateRegCache(), plus one DPxReadRam() when the log
 *   has new records. Nothing allocates after the open. desc.manual: no
 *   thread; call ydpx_poll() from your loop. desc.now replaces
 *   yrt_now_ns() (tests). ydpx_with(dev, devsel, fn, ctx) runs fn with
 *   the libdpx lock held and that device selected: the hook for a
 *   TRACKPixx backend (docs/dpx.md, "TRACKPixx").
 *
 *   ---------------------------------------------------------------------
 *   GLUE
 *   ---------------------------------------------------------------------
 *   With ysp/screen.h included first: ydpx_trigger_channel(dev, offset)
 *   gives a trigger channel whose callback calls ydpx_out_vsync() with
 *   desc.trigger_width_ns; give an offset of about minus half a frame so
 *   the write lands before the vblank it is for. The open refuses a
 *   trigger_width_ns the schedule cannot give; a failed trigger output
 *   shows in the stats and the log (OUTPUTS). ydpx_screen_sink is a
 *   sink that calls yscr_push_input(). With ysp/device.h included first:
 *   ydpx_role(roles, name) gives a role's index in a ydev_roles table, as
 *   ysp/net.h's ynet_role().
 *
 *   ---------------------------------------------------------------------
 *   CHANGELOG
 *   ---------------------------------------------------------------------
 *   v0.2.1 - Documentation only: the instance is about 61 KB with ysp/rt.h
 *          0.12.0, whose yrt_fit keeps the BRACKET lower bounds (16 KB
 *          more). No code change.
 *   v0.2.0 - A failed trigger output is no longer lost: ydpx_trigger_fn()
 *          drops ydpx_out_flip()'s result, and a call refused before it
 *          reached libdpx (not RUNNING, a bad code or width) left no
 *          record and no count. Every output call on an open instance is
 *          now one OUT record (FAILED when it failed) and counted in
 *          outs and outs_failed. New ydpx_stats fields flips,
 *          flips_failed (the trigger channel's calls), out_err and
 *          out_err_seq (the last failure's code and number); the stats
 *          and the instance change layout. ydpx_open() refuses a
 *          desc.trigger_width_ns outside 0 and 100 ns to 4.29 s, which
 *          failed every flip.
 *   v0.1.3 - libdpx is loaded with RTLD_DEEPBIND on glibc (not under
 *          AddressSanitizer or ThreadSanitizer, which refuse it). libdpx
 *          exports its own copies of 39 libusb functions but not
 *          libusb_init; in a host that already has the system libusb-1.0
 *          in its global scope (Octave 7.3 loads it), its calls bound to
 *          the host's copy, and DPxOpen ended the process in
 *          libusb_get_device_list.
 *   v0.1.2 - Pixel Mode calls only the variants the device has:
 *          libdpx's DPx*DoutPixelModeB select a DATAPixx3 themselves
 *          and fail with -1012 without one, so off, every mode and its
 *          read back failed on a VIEWPixx, DATAPixx, DATAPixx2 or PROPixx
 *          controller. ydpx_cap(YDPX_FEAT_PIXEL_B) is NO off the
 *          DATAPixx3 (was TRY); RGB and GB are not called where
 *          ydpx_cap() gives NO.
 *   v0.1.1 - ydpx_m16_encode() writes four pixels as three words: GCC 12
 *          -O3 vectorized the byte loop through the stack, 13.9 ms a
 *          1920 x 1080 frame on an i5-14500 E-core, now 0.87 ms; the
 *          output is the same. ydpx_subframes_get() refuses a period
 *          over INT64_MAX / 13, where k * period overflowed.
 *   v0.1.0 - first version: the run-time loader, the instance with its
 *          lifecycle and reader thread, the BRACKET clock fit, the DIN log
 *          as events, DOUT set, pulse and vsync outputs with marker
 *          times, Pixel Mode, pixel sync, video modes and CLUT, the
 *          PROPixx sequencer and orientation, the capability table, the
 *          sub-frame layouts and the M16 and C48 encoders; the
 *          ysp/screen.h trigger channel and sink, the ysp/device.h role.
 *
 *   STATUS: v0.2.0, 2026-12-14: tests/adapt/dpx_test.c checks a trigger
 *   channel's failures (LOST, a code too wide for a pulse, a libdpx
 *   error) in the stats and the records, against the fake libdpx.
 *   v0.1.3, 2026-12-14: the real libdpx with the system
 *   libusb-1.0 loaded first (RTLD_GLOBAL), as in Octave 7.3: a segfault
 *   in libusb_get_device_list before, "no VPixx device" after (3 of 3);
 *   tests/adapt/dpx_test.c checks the binding with a host library that
 *   defines a symbol of the fake libdpx.
 *   v0.1.2, 2026-12-13. Built with gcc 12.2 on Debian 12 (C99,
 *   C11, C++17, -Werror). tests/adapt/dpx_test.c runs every path against
 *   a fake libdpx (tests/adapt/dpx_fake.h): a device clock with offset,
 *   drift and round-trip jitter, the DIN log, the DOUT schedule, Pixel
 *   Mode, pixel sync, video and sequencer registers, unplug and replug,
 *   and the loader against the fake built as a shared library, with and
 *   without a required function; and against the real libdpx with no
 *   device attached (the open fails with the reason). No VPixx device was
 *   attached: docs/dpx.md has the numbers and what that leaves open.
 *
 *   ---------------------------------------------------------------------
 *   LICENSE: public domain / MIT-0, see end of file.
 */
#ifndef YSP_DPX_H_INCLUDED
#define YSP_DPX_H_INCLUDED

#define YDPX_VERSION_MAJOR 0
#define YDPX_VERSION_MINOR 2
#define YDPX_VERSION_PATCH 1
#define YDPX_VERSION_STRING "0.2.1"

#include "ysp/rt.h"
#include "ysp/input.h"

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef YDPX_API
#define YDPX_API extern
#endif

/* Results: 0 or a negative YDPX_ERR_*. */
#define YDPX_OK               0
#define YDPX_ERR_ARG         -1   /* a bad argument or desc                     */
#define YDPX_ERR_NOLIB       -2   /* libdpx was not found                       */
#define YDPX_ERR_SYMBOL      -3   /* libdpx lacks a function the call needs     */
#define YDPX_ERR_STATE       -4   /* not running                                */
#define YDPX_ERR_DPX         -5   /* libdpx reported an error                   */
#define YDPX_ERR_UNSUPPORTED -6   /* the model or its firmware lacks it         */
#define YDPX_ERR_READBACK    -7   /* the device did not take the value          */

#define YDPX_LIB_SELF "@self"     /* ydpx_lib_open(): the program's own symbols */
#define YDPX_KEY_MAX  80
#define YDPX_ROLE_MAX 32

/* Lifecycle; the numbers are ysp/device.h's. */
#define YDPX_CLOSED  0
#define YDPX_OPENING 1
#define YDPX_RUNNING 2
#define YDPX_LOST    3
#define YDPX_FAILED  4

#define YDPX_WHY_START        1u
#define YDPX_WHY_IDENTIFIED   2u
#define YDPX_WHY_DISCONNECTED 3u
#define YDPX_WHY_SILENT       4u
#define YDPX_WHY_WRONG_DEVICE 5u
#define YDPX_WHY_STOP         6u

/* Record kinds: 1 to 5 in ysp/device.h's layouts, 64 up this header's. */
#define YDPX_REC_STATE    1u
#define YDPX_REC_GAP      2u
#define YDPX_REC_TEXT     3u
#define YDPX_REC_OUT      5u
#define YDPX_REC_IDENT   64u
#define YDPX_REC_CONFIG  65u
#define YDPX_REC_MARK    66u

/* OUT and MARK flags; the low ones are ysp/device.h's YDEV_OUT_*. */
#define YDPX_OUT_DEVICE_TIMED 0x0001u
#define YDPX_OUT_FAILED       0x0008u
#define YDPX_OUT_FLIP         0x0020u   /* from a trigger channel            */
#define YDPX_OUT_REPLACED     0x0080u   /* started inside the last pulse     */
#define YDPX_OUT_PULSE        0x0100u
#define YDPX_OUT_VSYNC        0x0400u   /* written at the next vertical sync */

/* Models: the libdpx device class (DPX_DEVSEL_* / 10). */
#define YDPX_MODEL_NONE       0
#define YDPX_MODEL_DATAPIXX   1
#define YDPX_MODEL_DATAPIXX2  2
#define YDPX_MODEL_DATAPIXX3  3
#define YDPX_MODEL_VIEWPIXX   4
#define YDPX_MODEL_PROPIXX_CTRL 5
#define YDPX_MODEL_PROPIXX    6
#define YDPX_MODEL_TRACKPIXX  7
#define YDPX_MODEL_IOHUB      8
#define YDPX_DEVSEL(model)    ((model) * 10)   /* libdpx's DPX_DEVSEL_*     */

#define YDPX_HAS_PROPIXX   0x1u
#define YDPX_HAS_TRACKPIXX 0x2u

/* Optional feature groups (lib->missing, ydpx_cap()). */
#define YDPX_FEAT_PIXEL    0x01u   /* DPx{Enable,Disable,Is}DoutPixelMode    */
#define YDPX_FEAT_PIXEL_GB 0x02u   /* ...PixelModeGB                          */
#define YDPX_FEAT_PIXEL_B  0x04u   /* ...PixelModeB                           */
#define YDPX_FEAT_PSYNC    0x08u   /* DPx*VidPsync*                           */
#define YDPX_FEAT_VIDEO    0x10u   /* DPxSet/GetVidMode, SetVidClut, timing   */
#define YDPX_FEAT_SEQ      0x20u   /* DPxSet/GetPPxDlpSeqPgrm, orientation    */
#define YDPX_FEAT_SERIAL   0x40u   /* DPxGetSerialNumber                      */
#define YDPX_FEAT_DIN_LOG  0x80u   /* ydpx_cap() only: the core has it        */
#define YDPX_FEAT_DOUT_SCHED 0x100u /* ydpx_cap() only                         */

#define YDPX_CAP_NO   0
#define YDPX_CAP_YES  1
#define YDPX_CAP_TRY  2

/* Pixel Mode: which video channels of the top-left pixel drive DOUT. */
#define YDPX_PIXEL_OFF 0
#define YDPX_PIXEL_RGB 1
#define YDPX_PIXEL_GB  2
#define YDPX_PIXEL_B   3

#define YDPX_PSYNC_SINGLE_LINE 0x1u   /* recognized on the raster line only  */
#define YDPX_PSYNC_BLANK_LINE  0x2u   /* the line is shown black             */

/* Video modes: libdpx's DPXREG_VID_CTRL_MODE_*. */
#define YDPX_VID_C24  0x00   /* 24-bit color, straight through              */
#define YDPX_VID_L48  0x01   /* red indexes a 256-entry 16-bit CLUT          */
#define YDPX_VID_M16  0x02   /* 16-bit grey: red high byte, green low byte  */
#define YDPX_VID_C48  0x03   /* 48-bit color: pixel pairs, half the width   */
#define YDPX_VID_L48D 0x05
#define YDPX_VID_M16D 0x06
#define YDPX_VID_C36D 0x07
#define YDPX_VID_RB24 0x08
#define YDPX_VID_RB3D 0x09
#define YDPX_VID_M16G 0x10   /* DATAPixx3                                    */

/* PROPixx sequencer programs: libdpx's PPXREG_VID_SEQ_CSR_PGRM_*. */
#define YDPX_SEQ_RGB         0x00
#define YDPX_SEQ_RB3D        0x10
#define YDPX_SEQ_QUAD4X      0x20   /* 4 quadrants: 480 Hz from 120 Hz       */
#define YDPX_SEQ_RGB240      0x30
#define YDPX_SEQ_RGB180      0x40
#define YDPX_SEQ_QUAD12X     0x50   /* 12 grey sub-frames: 1440 Hz           */
#define YDPX_SEQ_RGB_CAL_HBD 0x60
#define YDPX_SEQ_GREY3X      0x90
#define YDPX_SEQ_GREY720     0xA0
#define YDPX_SEQ_RGB2        0xB0
#define YDPX_SEQ_CUSTOM      0xF0

#define YDPX_ORIENT_REAR    0x1u    /* DPxEnablePPxRearProjection            */
#define YDPX_ORIENT_CEILING 0x2u    /* DPxEnablePPxCeilingMount              */

#define YDPX_CFG_PIXEL  1u
#define YDPX_CFG_PSYNC  2u
#define YDPX_CFG_DRIVE  3u
#define YDPX_CFG_VID    4u
#define YDPX_CFG_CLUT   5u
#define YDPX_CFG_SEQ    6u
#define YDPX_CFG_ORIENT 7u

/* --- the library ------------------------------------------------------------- */

/* libdpx's functions, named without "DPx". A test may fill this struct
 * with its own functions and call ydpx_lib_init(). */
typedef struct ydpx_lib {
    /* required */
    int      (*Open)(void);
    void     (*Close)(void);
    int      (*IsReady)(void);
    int      (*GetError)(void);
    void     (*ClearError)(void);
    int      (*IsConnectedToServer)(void);
    int      (*SelectDevice)(int devsel);
    int      (*DetectDevice)(int devsel);
    void     (*UpdateRegCache)(void);
    void     (*WriteRegCache)(void);
    void     (*WriteRegCacheAfterVideoSync)(void);
    void     (*GetNanoTime)(unsigned* hi, unsigned* lo);
    void     (*SetMarker)(void);
    void     (*GetNanoMarker)(unsigned* hi, unsigned* lo);
    void     (*ReadRam)(unsigned address, unsigned length, void* buffer);
    void     (*WriteRam)(unsigned address, unsigned length, const void* buffer);
    unsigned (*GetRamSize)(void);
    int      (*GetPartNumber)(void);
    unsigned (*GetFirmwareRev)(void);
    void     (*EnableDinLogTimetags)(void);
    void     (*EnableDinLogEvents)(void);
    void     (*DisableDinLogEvents)(void);
    void     (*SetDinBuff)(unsigned addr, unsigned size);
    unsigned (*GetDinBuffWriteAddr)(void);
    int      (*GetDinValue)(void);
    void     (*SetDinDataDir)(int mask);
    int      (*GetDinDataDir)(void);
    void     (*SetDinDataOut)(int data);
    int      (*GetDinDataOut)(void);
    void     (*EnableDinDebounce)(void);
    void     (*DisableDinDebounce)(void);
    void     (*SetDoutValue)(int value, int mask);
    int      (*GetDoutValue)(void);
    void     (*SetDoutBuff)(unsigned addr, unsigned size);
    void     (*SetDoutSched)(unsigned onset, unsigned rate, int units, unsigned count);
    void     (*StartDoutSched)(void);
    void     (*StopDoutSched)(void);
    /* optional, by YDPX_FEAT_* group */
    void     (*EnableDoutPixelMode)(void);
    void     (*DisableDoutPixelMode)(void);
    int      (*IsDoutPixelMode)(void);
    void     (*EnableDoutPixelModeGB)(void);
    void     (*DisableDoutPixelModeGB)(void);
    int      (*IsDoutPixelModeGB)(void);
    void     (*EnableDoutPixelModeB)(void);
    void     (*DisableDoutPixelModeB)(void);
    int      (*IsDoutPixelModeB)(void);
    void     (*SetVidPsyncRasterLine)(int line);
    int      (*GetVidPsyncRasterLine)(void);
    void     (*EnableVidPsyncSingleLine)(void);
    void     (*DisableVidPsyncSingleLine)(void);
    int      (*IsVidPsyncSingleLine)(void);
    void     (*EnableVidPsyncBlankLine)(void);
    void     (*DisableVidPsyncBlankLine)(void);
    int      (*IsVidPsyncBlankLine)(void);
    void     (*SetVidMode)(int mode);
    int      (*GetVidMode)(void);
    void     (*SetVidClut)(uint16_t* clut);
    unsigned (*GetVidVPeriod)(void);
    int      (*GetVidHActive)(void);
    int      (*GetVidVActive)(void);
    int      (*GetVidVTotal)(void);
    void     (*SetPPxDlpSeqPgrm)(int program);
    int      (*GetPPxDlpSeqPgrm)(void);
    void     (*EnablePPxRearProjection)(void);
    void     (*DisablePPxRearProjection)(void);
    int      (*IsPPxRearProjection)(void);
    void     (*EnablePPxCeilingMount)(void);
    void     (*DisablePPxCeilingMount)(void);
    int      (*IsPPxCeilingMount)(void);
    const char* (*GetSerialNumber)(void);   /* exported, not in libdpx.h  */

    void*       handle;            /* the loaded library; NULL when filled   */
    unsigned    missing;           /* YDPX_FEAT_* groups with a function missing */
    const char* missing_name[8];   /* the first missing function of each group */
    void*       owner;             /* the open instance                       */
    int         ready;             /* ydpx_lib_init() ran                     */
    union { unsigned char b[64]; void* p; int64_t i; double f; } lock_mem;
    char        path[260];
    char        error[300];        /* read it with ydpx_lib_error()           */
} ydpx_lib;

YDPX_API const char* ydpx_version(void);
YDPX_API bool        ydpx_lib_open(ydpx_lib* lib, const char* path);
/* A filled table: checks the required functions, notes the missing
 * optional ones and makes the lock. true, or false with the reason. */
YDPX_API bool        ydpx_lib_init(ydpx_lib* lib);
YDPX_API void        ydpx_lib_close(ydpx_lib* lib);
YDPX_API const char* ydpx_lib_error(const ydpx_lib* lib);
/* Any exported function of the loaded libdpx, or NULL. Call it only
 * inside ydpx_with() while an instance is open: libdpx is not reentrant. */
YDPX_API void*       ydpx_lib_sym(const ydpx_lib* lib, const char* name);
YDPX_API const char* ydpx_strerror(int code);
YDPX_API const char* ydpx_state_name(int state);

/* --- identity and capabilities ------------------------------------------------- */

typedef struct ydpx_ident {
    int      model;            /* YDPX_MODEL_* of the I/O device            */
    int      devsel;           /* its libdpx devsel                         */
    int      part;             /* DPxGetPartNumber()                        */
    unsigned firmware;         /* DPxGetFirmwareRev()                       */
    unsigned ram_bytes;        /* DPxGetRamSize()                           */
    unsigned ppx_firmware;     /* the PROPixx's revision; 0 = no PROPixx    */
    unsigned has;              /* YDPX_HAS_*                                */
    char     serial[64];       /* printable characters only; "" = unknown  */
} ydpx_ident;

YDPX_API const char* ydpx_model_name(int model);
/* Whether VPixx documents feat (YDPX_FEAT_*) for the model and firmware:
 * YDPX_CAP_YES, _NO or _TRY; why, when not NULL, says on what. */
YDPX_API int ydpx_cap(const ydpx_ident* id, unsigned feat, const char** why);
/* The PROPixx firmware revision a program needs (libdpx.h), 0 when the
 * value is not a program this header knows. */
YDPX_API unsigned    ydpx_seq_min_rev(int prog);
YDPX_API const char* ydpx_seq_name(int prog);
YDPX_API const char* ydpx_vid_mode_name(int mode);

/* --- sub-frames and encodings (pure) --------------------------------------------- */

#define YDPX_MAX_SUBFRAMES 12

#define YDPX_CH_RGB 0      /* all three channels, in color                 */
#define YDPX_CH_R   1      /* the red channel, shown as grey               */
#define YDPX_CH_G   2
#define YDPX_CH_B   3

#define YDPX_VIEW_BOTH  0
#define YDPX_VIEW_LEFT  1
#define YDPX_VIEW_RIGHT 2

/* ydpx_subframes flags */
#define YDPX_SF_EQUAL_SLOTS 0x01u  /* onsets k * period / n from the documented
                                    * rate (n x the input rate)              */
#define YDPX_SF_DOC_120HZ   0x02u  /* times VPixx gives for a 120 Hz input
                                    * only; onsets -1 for another period    */
#define YDPX_SF_FLIP_X      0x04u  /* the projected image is mirrored left to
                                    * right (YDPX_ORIENT_REAR, and CEILING per
                                    * libdpx.h)                              */
#define YDPX_SF_FLIP_Y      0x08u  /* upside down (YDPX_ORIENT_CEILING)       */
#define YDPX_SF_PARTIAL     0x10u  /* lit for part of the frame only          */

typedef struct ydpx_subframe {
    int     x, y, w, h;   /* the source rectangle in the input frame, pixels,
                           * origin top left                               */
    int     channel;      /* YDPX_CH_*                                     */
    int     view;         /* YDPX_VIEW_*                                   */
    int64_t onset_ns;     /* from the start of the input frame's display;
                           * -1 = not known for this period                */
    int64_t dur_ns;       /* how long the slot lasts; -1 = not known       */
} ydpx_subframe;

typedef struct ydpx_subframes {
    int           prog;
    int           n;              /* sub-frames per input frame             */
    int           in_w, in_h;     /* the input frame                        */
    int64_t       period_ns;      /* the input frame period given           */
    int64_t       latency_ns;     /* an upper bound: one period. VPixx says
                                   * the PROPixx shows a frame once it has
                                   * all of it; its last active line arrives
                                   * about h / vtotal periods after the
                                   * frame's first line (ydpx_video()), so
                                   * the true delay is likely shorter, by
                                   * the blanking. Not measured           */
    unsigned      flags;          /* YDPX_SF_*                              */
    ydpx_subframe s[YDPX_MAX_SUBFRAMES];
} ydpx_subframes;

/* The layout of one input frame of w x h at period_ns (> 0; the measured
 * period) under prog with orient (YDPX_ORIENT_*). YDPX_OK;
 * YDPX_ERR_UNSUPPORTED for GREY3X, GREY720 and CUSTOM (VPixx does not
 * document their layout) and an unknown prog; YDPX_ERR_ARG for odd w or h
 * of a quadrant program, a size or period <= 0, a period over
 * INT64_MAX / 13 (about 22 years; k * period would overflow), or NULL
 * out. */
YDPX_API int ydpx_subframes_get(int prog, int w, int h, int64_t period_ns, unsigned orient,
                                ydpx_subframes* out);

/* M16: red = v >> 8, green = v & 0xFF, blue = the overlay index (0 =
 * none, NULL = all 0). rgb holds 3 * n bytes. */
YDPX_API void ydpx_m16_encode(const uint16_t* v, size_t n, const uint8_t* overlay, uint8_t* rgb);
YDPX_API void ydpx_m16_decode(const uint8_t* rgb, size_t n, uint16_t* v, uint8_t* overlay);
/* C48: one 16-bit RGB color (3 values) becomes two pixels, the even one
 * the high bytes, the odd one the low bytes. rgb16 holds 3 * n values,
 * out 6 * n bytes (2n pixels). */
YDPX_API void ydpx_c48_encode(const uint16_t* rgb16, size_t n, uint8_t* out);
YDPX_API void ydpx_c48_decode(const uint8_t* in, size_t n, uint16_t* rgb16);
/* A 0..1 value as 16 bits: floor(x * 65535 + 0.5), clamped (PTB Color++). */
YDPX_API uint16_t ydpx_u16_from_unit(double x);
/* One DIN log record (10 bytes): the timetag and the datum. */
YDPX_API void ydpx_din_record(const unsigned char* p, uint64_t* ns, uint16_t* datum);

/* --- the instance -------------------------------------------------------------- */

typedef void (*ydpx_sink)(void* ctx, const yin_event* e);

typedef struct ydpx_desc {
    ydpx_lib*   lib;              /* open (ydpx_lib_open)                    */
    const char* role;             /* copied, < YDPX_ROLE_MAX characters      */
    const char* key;              /* MATCH KEYS; NULL = "dpx:"; copied       */
    uint32_t    device;           /* the role's index, > 0                   */
    ydpx_sink   sink;             /* events; NULL = yscr_push_input() when
                                   * ysp/screen.h came first, else none     */
    void*       sink_ctx;
    yrt_ring*   ring;             /* records; NULL = none                    */
    uint32_t    box_bits;         /* DIN bits that are buttons (0 to 15)     */
    uint32_t    sync_bits;        /* DIN bits that are TTL inputs            */
    uint32_t    active_low;       /* bits active at 0                        */
    bool        din_custom;       /* take the three masks as given; else
                                   * box 0x1F, active low 0x1F (RESPONSEPixx) */
    bool        debounce;         /* the device's 30 ms DIN debounce         */
    bool        no_din;           /* leave the DIN log off                   */
    int64_t     poll_ns;          /* 0 = 1 ms                                */
    int64_t     retry_ns;         /* 0 = 1 s                                 */
    int64_t     stall_ns;         /* device clock still this long = LOST;
                                   * 0 = 100 ms                              */
    uint32_t    din_base;         /* the DIN log ring; 0 = 0x800000          */
    uint32_t    din_bytes;        /* even, a multiple of 10; 0 = 640000      */
    uint32_t    dout_base;        /* the pulse table, 1028 bytes; 0 = 0xA00000 */
    int64_t     trigger_width_ns; /* the trigger channel's pulse: 0 = a set,
                                   * else 100 ns to 4.29 s                   */
    bool        manual;           /* no thread: call ydpx_poll()             */
    bool        no_elevate;
    int64_t   (*now)(void* ctx);  /* the clock; NULL = yrt_now_ns()          */
    void*       now_ctx;
} ydpx_desc;

/* Round trips by kind (ydpx_stats.rt, .rt_ns). */
#define YDPX_RT_UPDATE 0   /* DPxUpdateRegCache, and calls that contain one  */
#define YDPX_RT_WRITE  1   /* DPxWriteRegCache                               */
#define YDPX_RT_VSYNC  2   /* DPxWriteRegCacheAfterVideoSync                 */
#define YDPX_RT_READ   3   /* DPxReadRam                                     */
#define YDPX_RT_RAM    4   /* DPxWriteRam                                    */
#define YDPX_RT_OTHER  5   /* DPxOpen, DPxSetVidClut                         */
#define YDPX_RT_KINDS  6
#define YDPX_HIST_BINS 128 /* ydpx_stats.update_hist: 10 us bins           */

typedef struct ydpx_stats {
    int          state;
    uint32_t     opens;
    uint64_t     polls, din_records, events, clamped;
    uint64_t     din_torn;              /* polls that saw the DIN write
                                         * address inside a record          */
    uint64_t     outs, outs_failed, marks, marks_lost;
    uint64_t     flips, flips_failed;   /* the outputs of trigger channels
                                         * (flag FLIP), in outs too         */
    int32_t      out_err;               /* the last failed output's
                                         * YDPX_ERR_*; 0 = none failed      */
    uint32_t     out_err_seq;           /* its number (OUT record u16[19])  */
    uint64_t     rt[YDPX_RT_KINDS];     /* round trips                     */
    int64_t      rt_ns[YDPX_RT_KINDS];  /* time in them, ns                */
    int64_t      rt_max_ns[YDPX_RT_KINDS];
    /* DPxUpdateRegCache() round trips by length: bin k holds 10k to
     * 10k + 10 us; the last bin, 1.27 ms and longer. For quantiles. */
    uint32_t     update_hist[YDPX_HIST_BINS];
    int64_t      poll_max_ns;           /* the longest poll                */
    int64_t      reader_cpu_ns;         /* the reader thread's CPU time, as of
                                         * its last 256th poll (0 manual)   */
    int64_t      last_poll_ns;          /* ysp_rt time of the last poll     */
    uint64_t     last_device_ns;        /* the device clock at that poll    */
    yrt_fit_info fit;
} ydpx_stats;

typedef struct ydpx_video_info {
    int64_t  period_ns;        /* DPxGetVidVPeriod(): the device's measure  */
    int      w, h;             /* DPxGetVidHActive(), DPxGetVidVActive()    */
    int      vtotal;           /* DPxGetVidVTotal(): lines a frame, with the
                                * blanking; h / vtotal * period_ns is when
                                * the last active line has arrived         */
    int      mode;             /* YDPX_VID_*                                */
    int      seq;              /* YDPX_SEQ_*; -1 = no PROPixx               */
    unsigned orient;           /* YDPX_ORIENT_*                             */
} ydpx_video_info;

#define YDPX__DIN_CHUNK 4000       /* 400 records a read                     */

/* Internal: the stored configuration of an instance. */
typedef struct ydpx__cfg_t {
    unsigned    set;               /* YDPX_CFG_* bits (1u << cfg)            */
    int         pixel, psync_line, vid, seq;
    unsigned    psync_flags, orient;
    uint32_t    dir, out;
} ydpx__cfg_t;

typedef struct ydpx_dev {
    ydpx_desc   d;
    ydpx_ident  id;
    yrt_fit     fit;
    ydpx_stats  st;
    int         state, stop, started, have_thread;
    int64_t     next_try, lost_at, stall_since, last_good;
    uint64_t    last_dev_ns;
    uint32_t    din_rd;            /* the next record's RAM address          */
    uint32_t    din_state;         /* the last datum                         */
    uint32_t    din_mask;          /* box_bits | sync_bits                   */
    /* under the state lock: a refused output takes its number without
     * waiting for the libdpx lock, which a reconnect holds */
    uint16_t    out_seq;
    /* under the libdpx lock */
    uint32_t    io_devsel;
    int         sel_failed;        /* a select since the last cfg_enter     */
    int         mark_pending;
    uint16_t    mark_seq, mark_flags;
    uint32_t    mark_code;
    int64_t     mark_t0, pulse_end;
    /* the stored configuration, written again after a reconnect: values
     * the device took (read back, or no libdpx error for the CLUT) */
    ydpx__cfg_t cfg;
    uint16_t    cfg_clut[768];
    int64_t     trigger_offset_ns; /* ydpx_trigger_channel()'s              */
    unsigned char din_buf[YDPX__DIN_CHUNK];
    union { unsigned char b[64]; void* p; int64_t i; double f; } thread_mem, state_mem;
    char        key_buf[YDPX_KEY_MAX];
    char        role_buf[YDPX_ROLE_MAX];
    char        err[200];
} ydpx_dev;

YDPX_API bool ydpx_open(ydpx_dev* dev, const ydpx_desc* desc);
YDPX_API void ydpx_close(ydpx_dev* dev);
/* Manual mode: one poll. The state. */
YDPX_API int  ydpx_poll(ydpx_dev* dev);
YDPX_API int  ydpx_state(ydpx_dev* dev);
YDPX_API void ydpx_stats_get(ydpx_dev* dev, ydpx_stats* out);
/* May wait for a round trip in progress (up to a frame after a vsync
 * output), or a reconnect's DPxOpen() and setup. */
YDPX_API void ydpx_identity(ydpx_dev* dev, ydpx_ident* out);
/* The ysp_rt time of a device time (ns since its power-up); 0 before the
 * fit has a map. Any thread. */
YDPX_API int64_t ydpx_map(ydpx_dev* dev, uint64_t device_ns);
YDPX_API yin_source ydpx_source(const ydpx_dev* dev, int kind);
YDPX_API const char* ydpx_error(const ydpx_dev* dev);

/* OUTPUTS: any thread; YDPX_OK or a YDPX_ERR_*. */
YDPX_API int ydpx_out_set(ydpx_dev* dev, uint32_t value, uint32_t mask);
YDPX_API int ydpx_out_pulse(ydpx_dev* dev, uint32_t code, int64_t width_ns);
/* width 0: set all 24 bits to code; > 0: a pulse on 15:0. deadline_ns is
 * the vblank it is for (logged; 0 = none). */
YDPX_API int ydpx_out_vsync(ydpx_dev* dev, uint32_t code, int64_t width_ns, int64_t deadline_ns);
/* The same with flag FLIP (a trigger channel's). */
YDPX_API int ydpx_out_flip(ydpx_dev* dev, uint32_t code, int64_t width_ns, int64_t deadline_ns);

/* CONFIGURATION: the thread that opened; YDPX_OK or a YDPX_ERR_* with the
 * reason in ydpx_error(). */
YDPX_API int ydpx_pixel_mode(ydpx_dev* dev, int mode);
YDPX_API int ydpx_psync(ydpx_dev* dev, int line, unsigned flags);
YDPX_API int ydpx_din_drive(ydpx_dev* dev, uint32_t dir, uint32_t value);
YDPX_API int ydpx_vid_mode(ydpx_dev* dev, int mode);
YDPX_API int ydpx_vid_clut(ydpx_dev* dev, const uint16_t* clut768);
YDPX_API int ydpx_seq_set(ydpx_dev* dev, int prog);
/* The program (>= 0) or a YDPX_ERR_*. */
YDPX_API int ydpx_seq_get(ydpx_dev* dev);
YDPX_API int ydpx_ppx_orient(ydpx_dev* dev, unsigned orient);
YDPX_API int ydpx_video(ydpx_dev* dev, ydpx_video_info* out);

/* fn(ctx, lib) with the libdpx lock held and devsel selected (a
 * YDPX_DEVSEL()); YDPX_ERR_STATE when not running, YDPX_ERR_UNSUPPORTED
 * when libdpx has no such device. fn must not call this header. */
YDPX_API int ydpx_with(ydpx_dev* dev, int devsel, void (*fn)(void* ctx, const ydpx_lib* lib), void* ctx);

/* Up to cap devices that libdpx finds, without an instance: the first of
 * each model. The count, or a YDPX_ERR_*; err (when not NULL, 160 bytes)
 * says why none. Not while an instance of lib is open. */
YDPX_API int ydpx_list(ydpx_lib* lib, ydpx_ident* out, int cap, char* err);

#ifdef __cplusplus
}
#endif

#endif /* YSP_DPX_H_INCLUDED */

/* Outside the include guard: including this header again after ysp/screen.h
 * or ysp/device.h adds the glue. */
#if defined(YSP_SCREEN_H_INCLUDED) && defined(YSP_DPX_H_INCLUDED) && !defined(YDPX__SCREEN_GLUE)
#define YDPX__SCREEN_GLUE
/* A ysp/screen.h trigger channel's callback; ctx is the instance. The
 * output's deadline (its OUT record's i64[3]) is the callback's deadline
 * minus the channel's offset: the planned vblank plus the screen's onset
 * offset, the predicted onset. The screen's worker has no use for the
 * result: a failure is an OUT record with FAILED and FLIP and is counted
 * in ydpx_stats.flips_failed, with the code in out_err. */
static inline void ydpx_trigger_fn(void* ctx, const yscr_trigger_info* info) {
    ydpx_dev* dev = (ydpx_dev*)ctx;
    if (info->flags & YSCR_TRIG_FLUSHED) return;   /* the screen's close */
    (void)ydpx_out_flip(dev, info->code, dev->d.trigger_width_ns, info->deadline_ns - dev->trigger_offset_ns);
}
static inline yscr_trigger_desc ydpx_trigger_channel(ydpx_dev* dev, int64_t offset_ns) {
    yscr_trigger_desc t;
    dev->trigger_offset_ns = offset_ns;
    t.fn = ydpx_trigger_fn;
    t.ctx = dev;
    t.offset_ns = offset_ns;
    t.name = dev->d.role;
    return t;
}
static inline void ydpx_screen_sink(void* ctx, const yin_event* e) {
    (void)ctx;
    (void)yscr_push_input(e);
}
#endif
#if defined(YSP_DEVICE_H_INCLUDED) && defined(YSP_DPX_H_INCLUDED) && !defined(YDPX__DEVICE_GLUE)
#define YDPX__DEVICE_GLUE
#include <string.h>
#include <stdio.h>
/* The role's index in a ydev_roles table, added when new: desc.device of
 * the instance. 0 when the table is full, the name is longer than 31, or a
 * running ysp/device.h instance has the role. */
static inline uint32_t ydpx_role(ydev_roles* r, const char* name) {
    int i;
    if (!r || !name || !name[0] || strlen(name) >= sizeof r->name[0]) return 0;
    i = ydev_role_index(r, name);
    if (i) return r->dev[i - 1] ? 0u : (uint32_t)i;
    if (r->n >= YDEV_MAX_ROLES) return 0;
    snprintf(r->name[r->n], sizeof r->name[0], "%s", name);
    r->dev[r->n] = NULL;
    return (uint32_t)++r->n;
}
#endif

/* ======================================================================= *
 *                            IMPLEMENTATION                               *
 * ======================================================================= */
#ifdef YSP_DPX_IMPLEMENTATION
#ifndef YSP_DPX_IMPLEMENTATION_GUARD
#define YSP_DPX_IMPLEMENTATION_GUARD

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
#else
    #include <pthread.h>
    #include <sched.h>
    #include <dlfcn.h>
    #include <time.h>
#endif

/* libdpx binds to its own symbols first (glibc's RTLD_DEEPBIND): it carries
 * its own libusb functions, and a host's libusb-1.0 in the global scope
 * took its calls (the v0.1.3 changelog). The value is glibc's ABI, for a
 * build without _GNU_SOURCE. The sanitizer runtimes refuse the flag, so a
 * sanitized build goes without it, as before. 0: not used. */
#if defined(__GLIBC__) && !defined(YDPX_NO_DEEPBIND)
#  if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#    define YDPX__DEEPBIND 0
#  elif defined(__has_feature)
#    if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#      define YDPX__DEEPBIND 0
#    endif
#  endif
#  ifndef YDPX__DEEPBIND
#    ifdef RTLD_DEEPBIND
#      define YDPX__DEEPBIND RTLD_DEEPBIND
#    else
#      define YDPX__DEEPBIND 0x00008
#    endif
#  endif
#else
#  define YDPX__DEEPBIND 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* --- locks ------------------------------------------------------------------------ */

#if defined(_WIN32)
typedef CRITICAL_SECTION ydpx__mutex;
static void ydpx__lock_init(ydpx__mutex* m) { InitializeCriticalSection(m); }
static void ydpx__lock_free(ydpx__mutex* m) { DeleteCriticalSection(m); }
static void ydpx__lock(ydpx__mutex* m)      { EnterCriticalSection(m); }
static void ydpx__unlock(ydpx__mutex* m)    { LeaveCriticalSection(m); }
#else
typedef pthread_mutex_t ydpx__mutex;
static void ydpx__lock_init(ydpx__mutex* m) { pthread_mutex_init(m, NULL); }
static void ydpx__lock_free(ydpx__mutex* m) { pthread_mutex_destroy(m); }
static void ydpx__lock(ydpx__mutex* m)      { pthread_mutex_lock(m); }
static void ydpx__unlock(ydpx__mutex* m)    { pthread_mutex_unlock(m); }
#endif
/* The locks live in the table and the instance (no allocation). */
typedef char ydpx__lock_fits[sizeof(ydpx__mutex) <= 64 ? 1 : -1];

static ydpx__mutex* ydpx__lmx(ydpx_lib* lib) { return (ydpx__mutex*)(void*)lib->lock_mem.b; }
static ydpx__mutex* ydpx__smx(ydpx_dev* dev) { return (ydpx__mutex*)(void*)dev->state_mem.b; }

YDPX_API const char* ydpx_version(void) { return YDPX_VERSION_STRING; }

YDPX_API const char* ydpx_strerror(int code) {
    switch (code) {
    case YDPX_OK:              return "ok";
    case YDPX_ERR_ARG:         return "bad argument";
    case YDPX_ERR_NOLIB:       return "libdpx not found";
    case YDPX_ERR_SYMBOL:      return "libdpx lacks a function";
    case YDPX_ERR_STATE:       return "not running";
    case YDPX_ERR_DPX:         return "libdpx error";
    case YDPX_ERR_UNSUPPORTED: return "not supported by the device";
    case YDPX_ERR_READBACK:    return "the device did not take the value";
    default:                   return "?";
    }
}

YDPX_API const char* ydpx_state_name(int state) {
    switch (state) {
    case YDPX_CLOSED:  return "closed";
    case YDPX_OPENING: return "opening";
    case YDPX_RUNNING: return "running";
    case YDPX_LOST:    return "lost";
    case YDPX_FAILED:  return "failed";
    default:           return "?";
    }
}

/* --- the loader ------------------------------------------------------------------- */

typedef struct ydpx__sym { const char* name; size_t off; unsigned group; } ydpx__sym;
#define YDPX__S(g, f) { "DPx" #f, offsetof(ydpx_lib, f), g }
static const ydpx__sym ydpx__syms[] = {
    YDPX__S(0, Open), YDPX__S(0, Close), YDPX__S(0, IsReady), YDPX__S(0, GetError), YDPX__S(0, ClearError),
    YDPX__S(0, IsConnectedToServer), YDPX__S(0, SelectDevice), YDPX__S(0, DetectDevice),
    YDPX__S(0, UpdateRegCache), YDPX__S(0, WriteRegCache), YDPX__S(0, WriteRegCacheAfterVideoSync),
    YDPX__S(0, GetNanoTime), YDPX__S(0, SetMarker), YDPX__S(0, GetNanoMarker), YDPX__S(0, ReadRam),
    YDPX__S(0, WriteRam), YDPX__S(0, GetRamSize), YDPX__S(0, GetPartNumber), YDPX__S(0, GetFirmwareRev),
    YDPX__S(0, EnableDinLogTimetags), YDPX__S(0, EnableDinLogEvents), YDPX__S(0, DisableDinLogEvents),
    YDPX__S(0, SetDinBuff), YDPX__S(0, GetDinBuffWriteAddr), YDPX__S(0, GetDinValue), YDPX__S(0, SetDinDataDir),
    YDPX__S(0, GetDinDataDir), YDPX__S(0, SetDinDataOut), YDPX__S(0, GetDinDataOut),
    YDPX__S(0, EnableDinDebounce), YDPX__S(0, DisableDinDebounce), YDPX__S(0, SetDoutValue),
    YDPX__S(0, GetDoutValue), YDPX__S(0, SetDoutBuff), YDPX__S(0, SetDoutSched), YDPX__S(0, StartDoutSched),
    YDPX__S(0, StopDoutSched),
    YDPX__S(YDPX_FEAT_PIXEL, EnableDoutPixelMode), YDPX__S(YDPX_FEAT_PIXEL, DisableDoutPixelMode),
    YDPX__S(YDPX_FEAT_PIXEL, IsDoutPixelMode),
    YDPX__S(YDPX_FEAT_PIXEL_GB, EnableDoutPixelModeGB), YDPX__S(YDPX_FEAT_PIXEL_GB, DisableDoutPixelModeGB),
    YDPX__S(YDPX_FEAT_PIXEL_GB, IsDoutPixelModeGB),
    YDPX__S(YDPX_FEAT_PIXEL_B, EnableDoutPixelModeB), YDPX__S(YDPX_FEAT_PIXEL_B, DisableDoutPixelModeB),
    YDPX__S(YDPX_FEAT_PIXEL_B, IsDoutPixelModeB),
    YDPX__S(YDPX_FEAT_PSYNC, SetVidPsyncRasterLine), YDPX__S(YDPX_FEAT_PSYNC, GetVidPsyncRasterLine),
    YDPX__S(YDPX_FEAT_PSYNC, EnableVidPsyncSingleLine), YDPX__S(YDPX_FEAT_PSYNC, DisableVidPsyncSingleLine),
    YDPX__S(YDPX_FEAT_PSYNC, IsVidPsyncSingleLine), YDPX__S(YDPX_FEAT_PSYNC, EnableVidPsyncBlankLine),
    YDPX__S(YDPX_FEAT_PSYNC, DisableVidPsyncBlankLine), YDPX__S(YDPX_FEAT_PSYNC, IsVidPsyncBlankLine),
    YDPX__S(YDPX_FEAT_VIDEO, SetVidMode), YDPX__S(YDPX_FEAT_VIDEO, GetVidMode), YDPX__S(YDPX_FEAT_VIDEO, SetVidClut),
    YDPX__S(YDPX_FEAT_VIDEO, GetVidVPeriod), YDPX__S(YDPX_FEAT_VIDEO, GetVidHActive),
    YDPX__S(YDPX_FEAT_VIDEO, GetVidVActive), YDPX__S(YDPX_FEAT_VIDEO, GetVidVTotal),
    YDPX__S(YDPX_FEAT_SEQ, SetPPxDlpSeqPgrm), YDPX__S(YDPX_FEAT_SEQ, GetPPxDlpSeqPgrm),
    YDPX__S(YDPX_FEAT_SEQ, EnablePPxRearProjection), YDPX__S(YDPX_FEAT_SEQ, DisablePPxRearProjection),
    YDPX__S(YDPX_FEAT_SEQ, IsPPxRearProjection), YDPX__S(YDPX_FEAT_SEQ, EnablePPxCeilingMount),
    YDPX__S(YDPX_FEAT_SEQ, DisablePPxCeilingMount), YDPX__S(YDPX_FEAT_SEQ, IsPPxCeilingMount),
    YDPX__S(YDPX_FEAT_SERIAL, GetSerialNumber)
};
#undef YDPX__S
#define YDPX__NSYMS (sizeof ydpx__syms / sizeof ydpx__syms[0])

static int ydpx__group_index(unsigned g) {
    int i = 0;
    while (g > 1u) { g >>= 1; i++; }
    return i;
}

static void* ydpx__dlopen(const char* p) {
#if defined(_WIN32)
    if (strcmp(p, YDPX_LIB_SELF) == 0) return (void*)GetModuleHandleA(NULL);
    /* never the current folder, where a data file's neighbor could be
     * planted (as ysp/net.h loads liblsl) */
    if (strchr(p, '\\') || strchr(p, '/')) {
        char full[MAX_PATH];
        DWORD n = GetFullPathNameA(p, (DWORD)sizeof full, full, NULL);
        if (n == 0 || n >= sizeof full) return NULL;
        return (void*)LoadLibraryExA(full, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    }
    return (void*)LoadLibraryExA(p, NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
    if (strcmp(p, YDPX_LIB_SELF) == 0) return dlopen(NULL, RTLD_NOW);
    return dlopen(p, RTLD_NOW | RTLD_LOCAL | YDPX__DEEPBIND);
#endif
}

static void ydpx__dlclose(void* h, const char* path) {
    if (!h) return;
#if defined(_WIN32)
    if (strcmp(path, YDPX_LIB_SELF) != 0) FreeLibrary((HMODULE)h);
#else
    (void)path;
    dlclose(h);
#endif
}

static void* ydpx__dlsym(void* h, const char* name) {
    void* f = NULL;
#if defined(_WIN32)
    FARPROC p = GetProcAddress((HMODULE)h, name);
    memcpy(&f, &p, sizeof f);
#else
    f = dlsym(h, name);
#endif
    return f;
}

YDPX_API bool ydpx_lib_init(ydpx_lib* lib) {
    size_t k;
    if (!lib) return false;
    if (lib->ready) return true;
    lib->missing = 0;
    for (k = 0; k < 8; k++) lib->missing_name[k] = NULL;
    for (k = 0; k < YDPX__NSYMS; k++) {
        void* f;
        memcpy(&f, (const unsigned char*)lib + ydpx__syms[k].off, sizeof f);
        if (f) continue;
        if (ydpx__syms[k].group == 0) {
            snprintf(lib->error, sizeof lib->error, "ysp_dpx: %.160s has no %.40s: libdpx of VPixx Software Tools "
                     "2024-10-23 or later is needed", lib->path[0] ? lib->path : "the table",
                     ydpx__syms[k].name);
            return false;
        }
        if (!(lib->missing & ydpx__syms[k].group))
            lib->missing_name[ydpx__group_index(ydpx__syms[k].group)] = ydpx__syms[k].name;
        lib->missing |= ydpx__syms[k].group;
    }
    ydpx__lock_init(ydpx__lmx(lib));
    lib->owner = NULL;
    lib->ready = 1;
    return true;
}

YDPX_API bool ydpx_lib_open(ydpx_lib* lib, const char* path) {
#if defined(_WIN32)
    static const char* const names[] = { "libdpx.dll", NULL };
#elif defined(__APPLE__)
    static const char* const names[] = { "libdpx.dylib", NULL };
#else
    static const char* const names[] = {
        "libdpx.so", "/usr/local/share/VPixx Software Tools/Software Tools/libdpx/lib/libdpx.so", NULL };
#endif
    const char* env;
    char envbuf[260];
    const char* tried[8];
    int nt = 0, i;
    size_t k;
    void* h = NULL;
    if (!lib) return false;
    memset(lib, 0, sizeof *lib);
#if defined(_WIN32)
    {   /* not getenv(): MSVC deprecates it */
        DWORD n = GetEnvironmentVariableA("YSP_DPX_PATH", envbuf, (DWORD)sizeof envbuf);
        env = n > 0 && n < sizeof envbuf ? envbuf : NULL;
    }
#else
    (void)envbuf;
    env = getenv("YSP_DPX_PATH");
#endif
    if (path && path[0]) tried[nt++] = path;
    else {
        if (env && env[0]) tried[nt++] = env;
        for (i = 0; names[i]; i++) tried[nt++] = names[i];
    }
    for (i = 0; i < nt && !h; i++) {
        h = ydpx__dlopen(tried[i]);
        if (h) snprintf(lib->path, sizeof lib->path, "%s", tried[i]);
    }
    if (!h) {
        size_t n = 0;
        n += (size_t)snprintf(lib->error, sizeof lib->error, "ysp_dpx: libdpx not found (tried");
        for (i = 0; i < nt && n < sizeof lib->error; i++)
            n += (size_t)snprintf(lib->error + n, sizeof lib->error - n, " %s", tried[i]);
        if (n < sizeof lib->error) snprintf(lib->error + n, sizeof lib->error - n, "); set YSP_DPX_PATH");
        return false;
    }
    for (k = 0; k < YDPX__NSYMS; k++) {
        void* f = ydpx__dlsym(h, ydpx__syms[k].name);
        /* a function pointer into its slot: memcpy, which no cast warning sees */
        memcpy((unsigned char*)lib + ydpx__syms[k].off, &f, sizeof f);
    }
    if (!ydpx_lib_init(lib)) {
        char keep[300];
        memcpy(keep, lib->error, sizeof keep);
        ydpx__dlclose(h, lib->path);
        memset(lib, 0, sizeof *lib);
        memcpy(lib->error, keep, sizeof keep);
        return false;
    }
    lib->handle = h;
    return true;
}

YDPX_API const char* ydpx_lib_error(const ydpx_lib* lib) { return lib ? lib->error : "ysp_dpx: NULL lib"; }

YDPX_API void* ydpx_lib_sym(const ydpx_lib* lib, const char* name) {
    if (!lib || !lib->handle || !name) return NULL;
    return ydpx__dlsym(lib->handle, name);
}

YDPX_API void ydpx_lib_close(ydpx_lib* lib) {
    if (!lib) return;
    if (lib->ready) ydpx__lock_free(ydpx__lmx(lib));
    ydpx__dlclose(lib->handle, lib->path);
    memset(lib, 0, sizeof *lib);
}

/* --- identity, capabilities, names ------------------------------------------------ */

YDPX_API const char* ydpx_model_name(int model) {
    switch (model) {
    case YDPX_MODEL_DATAPIXX:     return "DATAPixx";
    case YDPX_MODEL_DATAPIXX2:    return "DATAPixx2";
    case YDPX_MODEL_DATAPIXX3:    return "DATAPixx3";
    case YDPX_MODEL_VIEWPIXX:     return "VIEWPixx";
    case YDPX_MODEL_PROPIXX_CTRL: return "PROPixx controller";
    case YDPX_MODEL_PROPIXX:      return "PROPixx";
    case YDPX_MODEL_TRACKPIXX:    return "TRACKPixx";
    case YDPX_MODEL_IOHUB:        return "IO-Hub";
    default:                      return "none";
    }
}

/* libdpx.h, DPxSetPPxDlpSeqPgrm(): the PROPixx revision each program
 * needs. The function itself needs 6, so RB3D's 5 counts as 6. RGB2's
 * revision is not given (pypixxlib: "older 120 Hz sequencer"): 6, the
 * function's own floor. GREY_480 (rev 58) has no value in libdpx.h or
 * pypixxlib, so this header does not offer it. */
YDPX_API unsigned ydpx_seq_min_rev(int prog) {
    switch (prog) {
    case YDPX_SEQ_RGB:         return 6;
    case YDPX_SEQ_RB3D:        return 6;
    case YDPX_SEQ_QUAD4X:      return 9;
    case YDPX_SEQ_RGB240:      return 10;
    case YDPX_SEQ_RGB180:      return 10;
    case YDPX_SEQ_QUAD12X:     return 11;
    case YDPX_SEQ_RGB_CAL_HBD: return 24;
    case YDPX_SEQ_GREY3X:      return 26;
    case YDPX_SEQ_GREY720:     return 26;
    case YDPX_SEQ_RGB2:        return 6;
    default:                   return 0;
    }
}

YDPX_API const char* ydpx_seq_name(int prog) {
    switch (prog) {
    case YDPX_SEQ_RGB:         return "RGB";
    case YDPX_SEQ_RB3D:        return "RB3D";
    case YDPX_SEQ_QUAD4X:      return "QUAD4X";
    case YDPX_SEQ_RGB240:      return "RGB240";
    case YDPX_SEQ_RGB180:      return "RGB180";
    case YDPX_SEQ_QUAD12X:     return "QUAD12X";
    case YDPX_SEQ_RGB_CAL_HBD: return "RGB_CAL_HBD";
    case YDPX_SEQ_GREY3X:      return "GREY3X";
    case YDPX_SEQ_GREY720:     return "GREY720";
    case YDPX_SEQ_RGB2:        return "RGB2";
    case YDPX_SEQ_CUSTOM:      return "CUSTOM";
    default:                   return "?";
    }
}

YDPX_API const char* ydpx_vid_mode_name(int mode) {
    switch (mode) {
    case YDPX_VID_C24:  return "C24";
    case YDPX_VID_L48:  return "L48";
    case YDPX_VID_M16:  return "M16";
    case YDPX_VID_C48:  return "C48";
    case YDPX_VID_L48D: return "L48D";
    case YDPX_VID_M16D: return "M16D";
    case YDPX_VID_C36D: return "C36D";
    case YDPX_VID_RB24: return "RB24";
    case YDPX_VID_RB3D: return "RB3D";
    case YDPX_VID_M16G: return "M16G";
    default:            return "?";
    }
}

static int ydpx__video_io(int m) {
    return m == YDPX_MODEL_DATAPIXX || m == YDPX_MODEL_DATAPIXX2 || m == YDPX_MODEL_DATAPIXX3 ||
           m == YDPX_MODEL_VIEWPIXX || m == YDPX_MODEL_PROPIXX_CTRL;
}

static int ydpx__cap_ret(const char** why, const char* text, int v) {
    if (why) *why = text;
    return v;
}

/* The table is libdpx.h's comments; docs/dpx.md, "Capabilities", gives
 * each row's source. TRY where VPixx says nothing for that model. */
YDPX_API int ydpx_cap(const ydpx_ident* id, unsigned feat, const char** why) {
    int m;
    unsigned fw;
    if (!id) return ydpx__cap_ret(why, "no identity", YDPX_CAP_NO);
    m = id->model;
    fw = id->firmware;
    switch (feat) {
    case YDPX_FEAT_DIN_LOG:
    case YDPX_FEAT_DOUT_SCHED:
        if (m == YDPX_MODEL_DATAPIXX || m == YDPX_MODEL_DATAPIXX2 || m == YDPX_MODEL_DATAPIXX3 ||
            m == YDPX_MODEL_VIEWPIXX || m == YDPX_MODEL_PROPIXX_CTRL)
            return ydpx__cap_ret(why, "the I/O subsystem of DATAPixx, VIEWPixx and the PROPixx controller", YDPX_CAP_YES);
        return ydpx__cap_ret(why, "not an I/O device", YDPX_CAP_NO);
    /* Pixel Mode needs a device with both video and DOUT: the video
     * processors with an I/O subsystem. libdpx.h names one model for each
     * mode; the others of that group are TRY alike. libdpx's six RGB and
     * GB functions take the user's devsel only in 20 to 59 (DATAPixx2,
     * DATAPixx3, VIEWPixx, PROPixx controller; disassembled): on a
     * DATAPixx (10) they print "Invalid device" and set -1012. */
    case YDPX_FEAT_PIXEL:
        if (m == YDPX_MODEL_VIEWPIXX)
            return fw >= 31 ? ydpx__cap_ret(why, "libdpx.h: VIEWPixx rev >= 31", YDPX_CAP_YES)
                            : ydpx__cap_ret(why, "libdpx.h: VIEWPixx rev >= 31 only", YDPX_CAP_NO);
        if (m == YDPX_MODEL_DATAPIXX)
            return ydpx__cap_ret(why, "libdpx's Pixel Mode functions refuse a DATAPixx (devsel 20 to 59 only)", YDPX_CAP_NO);
        if (ydpx__video_io(m))
            return ydpx__cap_ret(why, "libdpx.h names VIEWPixx only; the read back decides", YDPX_CAP_TRY);
        return ydpx__cap_ret(why, "not a video processor with digital outputs", YDPX_CAP_NO);
    case YDPX_FEAT_PIXEL_GB:
        if (m == YDPX_MODEL_VIEWPIXX)
            return fw >= 48 ? ydpx__cap_ret(why, "libdpx.h: VIEWPixx rev >= 48", YDPX_CAP_YES)
                            : ydpx__cap_ret(why, "libdpx.h: VIEWPixx rev >= 48 only", YDPX_CAP_NO);
        if (m == YDPX_MODEL_DATAPIXX)
            return ydpx__cap_ret(why, "libdpx's Pixel Mode GB functions refuse a DATAPixx (devsel 20 to 59 only)", YDPX_CAP_NO);
        if (ydpx__video_io(m))
            return ydpx__cap_ret(why, "libdpx.h names VIEWPixx only; the read back decides", YDPX_CAP_TRY);
        return ydpx__cap_ret(why, "not a video processor with digital outputs", YDPX_CAP_NO);
    /* libdpx's DPx{Enable,Disable,Is}DoutPixelModeB select the DATAPixx3
     * themselves (devsel 30, disassembled): without one they print
     * "Invalid device" and set -1012, whatever the user selected */
    case YDPX_FEAT_PIXEL_B:
        if (m == YDPX_MODEL_DATAPIXX3)
            return fw >= 27 ? ydpx__cap_ret(why, "libdpx.h: DATAPixx3 rev >= 27", YDPX_CAP_YES)
                            : ydpx__cap_ret(why, "libdpx.h: DATAPixx3 rev >= 27 only", YDPX_CAP_NO);
        return ydpx__cap_ret(why, "libdpx's Pixel Mode B functions act on a DATAPixx3 only", YDPX_CAP_NO);
    case YDPX_FEAT_PSYNC:
    case YDPX_FEAT_VIDEO:
        if (m == YDPX_MODEL_DATAPIXX || m == YDPX_MODEL_DATAPIXX2 || m == YDPX_MODEL_DATAPIXX3 ||
            m == YDPX_MODEL_VIEWPIXX || m == YDPX_MODEL_PROPIXX_CTRL)
            return ydpx__cap_ret(why, "the video processor of DATAPixx, VIEWPixx and the PROPixx controller", YDPX_CAP_YES);
        return ydpx__cap_ret(why, "no video processor", YDPX_CAP_NO);
    case YDPX_FEAT_SEQ:
        if (!(id->has & YDPX_HAS_PROPIXX)) return ydpx__cap_ret(why, "no PROPixx", YDPX_CAP_NO);
        return id->ppx_firmware >= 6 ? ydpx__cap_ret(why, "libdpx.h: PROPixx rev >= 6", YDPX_CAP_YES)
                                     : ydpx__cap_ret(why, "libdpx.h: PROPixx rev >= 6 only", YDPX_CAP_NO);
    case YDPX_FEAT_SERIAL:
        return ydpx__cap_ret(why, "DPxGetSerialNumber, exported, not in libdpx.h", YDPX_CAP_TRY);
    default:
        return ydpx__cap_ret(why, "unknown feature", YDPX_CAP_NO);
    }
}

/* --- sub-frames and encodings ----------------------------------------------------- */

static int64_t ydpx__div_round(int64_t a, int64_t b) { return (a + b / 2) / b; }

YDPX_API int ydpx_subframes_get(int prog, int w, int h, int64_t period_ns, unsigned orient, ydpx_subframes* out) {
    int k;
    if (!out) return YDPX_ERR_ARG;
    memset(out, 0, sizeof *out);
    /* (k + 1) * period + n / 2 with k + 1 <= 12 stays below INT64_MAX */
    if (w <= 0 || h <= 0 || period_ns <= 0 || period_ns > INT64_MAX / 13) return YDPX_ERR_ARG;
    out->prog = prog;
    out->in_w = w;
    out->in_h = h;
    out->period_ns = period_ns;
    out->latency_ns = period_ns;
    if (orient & YDPX_ORIENT_REAR) out->flags |= YDPX_SF_FLIP_X;
    if (orient & YDPX_ORIENT_CEILING) out->flags |= YDPX_SF_FLIP_X | YDPX_SF_FLIP_Y;
    switch (prog) {
    case YDPX_SEQ_QUAD4X:
    case YDPX_SEQ_QUAD12X: {
        /* PsychProPixx.m: quadrants(1..4) = top left, top right, bottom
         * left, bottom right, each [0 0 w/2 h/2]; the k-th sub-frame is
         * quadrant mod(k, 4) and, at 12x, channel R for k 0-3, G 4-7, B
         * 8-11 (dstColorMask). VPixx's PTB demos 2.20 and 2.21 give the
         * same order. */
        int n = prog == YDPX_SEQ_QUAD4X ? 4 : 12;
        int hw, hh;
        if ((w & 1) || (h & 1)) return YDPX_ERR_ARG;
        hw = w / 2;
        hh = h / 2;
        out->n = n;
        out->flags |= YDPX_SF_EQUAL_SLOTS;
        for (k = 0; k < n; k++) {
            ydpx_subframe* s = &out->s[k];
            int q = k % 4;
            s->x = (q & 1) ? hw : 0;
            s->y = (q & 2) ? hh : 0;
            s->w = hw;
            s->h = hh;
            s->channel = n == 4 ? YDPX_CH_RGB : (k < 4 ? YDPX_CH_R : (k < 8 ? YDPX_CH_G : YDPX_CH_B));
            s->view = YDPX_VIEW_BOTH;
            /* integer onsets: rounding each, not adding a rounded step,
             * keeps the last one within 1 ns of k * T / n */
            s->onset_ns = ydpx__div_round((int64_t)k * period_ns, n);
            s->dur_ns = ydpx__div_round((int64_t)(k + 1) * period_ns, n) - s->onset_ns;
        }
        return YDPX_OK;
    }
    case YDPX_SEQ_RGB:
    case YDPX_SEQ_RGB2:
    case YDPX_SEQ_RGB_CAL_HBD:
        out->n = 1;
        out->s[0].w = w;
        out->s[0].h = h;
        out->s[0].dur_ns = period_ns;
        return YDPX_OK;
    case YDPX_SEQ_RGB240:
    case YDPX_SEQ_RGB180: {
        /* pypixxlib: "only show the frame for 1/2 (2/3) of a 120 Hz frame
         * duration"; said of 120 Hz only */
        int is120 = period_ns > 8250000 && period_ns < 8420000;
        out->n = 1;
        out->flags |= YDPX_SF_PARTIAL | YDPX_SF_DOC_120HZ;
        out->s[0].w = w;
        out->s[0].h = h;
        out->s[0].onset_ns = is120 ? 0 : -1;
        out->s[0].dur_ns = !is120 ? -1 : prog == YDPX_SEQ_RGB240 ? ydpx__div_round(period_ns, 2)
                                                                 : ydpx__div_round(2 * period_ns, 3);
        return YDPX_OK;
    }
    case YDPX_SEQ_RB3D: {
        /* Application Guide (RB3D): left eye (blue) 1.2 ms, right eye
         * (red) 2.4 ms, left again 1.2 ms, then blank; for a 120 Hz input
         * only */
        static const int64_t on[3] = { 0, 1200000, 3600000 };
        static const int64_t du[3] = { 1200000, 2400000, 1200000 };
        int is120 = period_ns > 8250000 && period_ns < 8420000;
        out->n = 3;
        out->flags |= YDPX_SF_PARTIAL | YDPX_SF_DOC_120HZ;
        for (k = 0; k < 3; k++) {
            ydpx_subframe* s = &out->s[k];
            s->w = w;
            s->h = h;
            s->channel = k == 1 ? YDPX_CH_R : YDPX_CH_B;
            s->view = k == 1 ? YDPX_VIEW_RIGHT : YDPX_VIEW_LEFT;
            s->onset_ns = is120 ? on[k] : -1;
            s->dur_ns = is120 ? du[k] : -1;
        }
        return YDPX_OK;
    }
    default:
        /* GREY3X, GREY720, CUSTOM: VPixx gives the input size and the rate,
         * not which part of the input each sub-frame shows */
        out->n = 0;
        return YDPX_ERR_UNSUPPORTED;
    }
}

/* Four pixels as three 32-bit words. The byte loop let GCC 12 at -O3 build
 * 16-byte vectors on the stack and read them back a byte at a time, which
 * E-cores cannot forward: 13.9 ms a 1920 x 1080 frame on an i5-14500
 * E-core, 0.87 ms this way (docs/dpx.md, "Bindings"). The word's byte order
 * is the host's, tested at run time (a constant after folding). */
#define YDPX__W4(le, b0, b1, b2, b3)                                                              \
    ((le) ? ((uint32_t)(b0) | (uint32_t)(b1) << 8 | (uint32_t)(b2) << 16 | (uint32_t)(b3) << 24) \
          : ((uint32_t)(b0) << 24 | (uint32_t)(b1) << 16 | (uint32_t)(b2) << 8 | (uint32_t)(b3)))
YDPX_API void ydpx_m16_encode(const uint16_t* v, size_t n, const uint8_t* overlay, uint8_t* rgb) {
    const uint16_t one = 1;
    const int le = *(const uint8_t*)&one == 1;
    size_t i = 0;
    uint32_t a, b, c, d, w;
    if (overlay)
        for (; i + 4 <= n; i += 4, rgb += 12) {
            const uint8_t* o = overlay + i;
            a = v[i]; b = v[i + 1]; c = v[i + 2]; d = v[i + 3];
            w = YDPX__W4(le, a >> 8, a & 0xFFu, o[0], b >> 8); memcpy(rgb, &w, 4);
            w = YDPX__W4(le, b & 0xFFu, o[1], c >> 8, c & 0xFFu); memcpy(rgb + 4, &w, 4);
            w = YDPX__W4(le, o[2], d >> 8, d & 0xFFu, o[3]); memcpy(rgb + 8, &w, 4);
        }
    else   /* its own loop: the zero bytes fold into the shifts */
        for (; i + 4 <= n; i += 4, rgb += 12) {
            a = v[i]; b = v[i + 1]; c = v[i + 2]; d = v[i + 3];
            w = YDPX__W4(le, a >> 8, a & 0xFFu, 0u, b >> 8); memcpy(rgb, &w, 4);
            w = YDPX__W4(le, b & 0xFFu, 0u, c >> 8, c & 0xFFu); memcpy(rgb + 4, &w, 4);
            w = YDPX__W4(le, 0u, d >> 8, d & 0xFFu, 0u); memcpy(rgb + 8, &w, 4);
        }
    for (; i < n; i++, rgb += 3) {
        rgb[0] = (uint8_t)(v[i] >> 8);
        rgb[1] = (uint8_t)(v[i] & 0xFFu);
        rgb[2] = overlay ? overlay[i] : 0;
    }
}
#undef YDPX__W4

YDPX_API void ydpx_m16_decode(const uint8_t* rgb, size_t n, uint16_t* v, uint8_t* overlay) {
    size_t i;
    for (i = 0; i < n; i++) {
        v[i] = (uint16_t)(((unsigned)rgb[3 * i] << 8) | rgb[3 * i + 1]);
        if (overlay) overlay[i] = rgb[3 * i + 2];
    }
}

YDPX_API void ydpx_c48_encode(const uint16_t* rgb16, size_t n, uint8_t* out) {
    size_t i, c;
    for (i = 0; i < n; i++)
        for (c = 0; c < 3; c++) {
            out[6 * i + c] = (uint8_t)(rgb16[3 * i + c] >> 8);
            out[6 * i + 3 + c] = (uint8_t)(rgb16[3 * i + c] & 0xFFu);
        }
}

YDPX_API void ydpx_c48_decode(const uint8_t* in, size_t n, uint16_t* rgb16) {
    size_t i, c;
    for (i = 0; i < n; i++)
        for (c = 0; c < 3; c++)
            rgb16[3 * i + c] = (uint16_t)(((unsigned)in[6 * i + c] << 8) | in[6 * i + 3 + c]);
}

YDPX_API uint16_t ydpx_u16_from_unit(double x) {
    double v;
    if (!(x > 0.0)) return 0;   /* NaN too */
    if (x >= 1.0) return 65535;
    v = floor(x * 65535.0 + 0.5);
    return (uint16_t)v;
}

YDPX_API void ydpx_din_record(const unsigned char* p, uint64_t* ns, uint16_t* datum) {
    uint64_t t = 0;
    int i;
    for (i = 7; i >= 0; i--) t = (t << 8) | p[i];
    if (ns) *ns = t;
    if (datum) *datum = (uint16_t)(p[8] | ((unsigned)p[9] << 8));
}

/* --- records ------------------------------------------------------------------------ */

static int64_t ydpx__now(const ydpx_dev* dev) { return dev->d.now ? dev->d.now(dev->d.now_ctx) : yrt_now_ns(); }

static int64_t ydpx__after(int64_t t, int64_t d) {
    return d > 0 && t > INT64_MAX - d ? INT64_MAX : t + d;
}

static void ydpx__rec(ydpx_dev* dev, uint16_t kind, int64_t t, const yrt_payload* u) {
    yrt_event ev;
    if (!dev->d.ring) return;
    memset(&ev, 0, sizeof ev);
    ev.t_ns = t;
    ev.source = (uint16_t)YRT_SRC_DEVICE;
    ev.kind = kind;
    ev.aux = dev->d.device;
    ev.u = *u;
    (void)yrt_ring_push(dev->d.ring, &ev);
}

/* TEXT records "<what> <text>", as ysp/net.h writes them: what was
 * written is the step, so no character is lost. */
static void ydpx__text(ydpx_dev* dev, int64_t t, const char* what, const char* text) {
    enum { CAP = (int)sizeof(((yrt_payload*)0)->text) };
    size_t n, i, w, room;
    if (!dev->d.ring || !text) return;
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
        ydpx__rec(dev, (uint16_t)YDPX_REC_TEXT, t, &u);
        i += k;
    } while (i < n);
}

static int ydpx__running(ydpx_dev* dev) {
    int s;
    ydpx__lock(ydpx__smx(dev));
    s = dev->state;
    ydpx__unlock(ydpx__smx(dev));
    return s == YDPX_RUNNING;
}

static void ydpx__set_state(ydpx_dev* dev, int s, uint32_t why) {
    yrt_payload u;
    int old;
    ydpx__lock(ydpx__smx(dev));
    old = dev->state;
    dev->state = s;
    dev->st.state = s;
    if (s == YDPX_RUNNING) dev->st.opens++;
    ydpx__unlock(ydpx__smx(dev));
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)old;
    u.u32[1] = (uint32_t)s;
    u.u32[2] = why;
    u.u32[3] = dev->st.opens;
    ydpx__rec(dev, (uint16_t)YDPX_REC_STATE, ydpx__now(dev), &u);
}

/* --- libdpx calls (the libdpx lock held) ---------------------------------------------- */

/* A round trip, timed and counted: its kind and its length. */
static void ydpx__count(ydpx_dev* dev, int kind, int64_t ns) {
    ydpx__lock(ydpx__smx(dev));
    dev->st.rt[kind]++;
    dev->st.rt_ns[kind] += ns;
    if (ns > dev->st.rt_max_ns[kind]) dev->st.rt_max_ns[kind] = ns;
    if (kind == YDPX_RT_UPDATE) {
        int64_t b = ns < 0 ? 0 : ns / 10000;
        dev->st.update_hist[b < YDPX_HIST_BINS - 1 ? b : YDPX_HIST_BINS - 1]++;
    }
    ydpx__unlock(ydpx__smx(dev));
}

static void ydpx__update(ydpx_dev* dev) {
    int64_t a = ydpx__now(dev);
    dev->d.lib->UpdateRegCache();
    ydpx__count(dev, YDPX_RT_UPDATE, ydpx__now(dev) - a);
}

/* libdpx keeps one selected device for the process. Every entry point
 * selects the device it needs first, so none restores the selection. The
 * detect first: selecting a device that went away prints to stderr and
 * sets libdpx's error. A failure is noted in sel_failed, which the
 * configuration calls report. */
static int ydpx__select(ydpx_dev* dev, int devsel) {
    const ydpx_lib* L = dev->d.lib;
    if (L->DetectDevice(devsel) && L->SelectDevice(devsel)) return 1;
    dev->sel_failed = 1;
    return 0;
}

static void ydpx__le16(unsigned char* p, unsigned v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

/* The pulse table: [code, 0] for codes 0 to 255, then a scratch pair. */
static void ydpx__write_dout_table(ydpx_dev* dev) {
    unsigned char tab[1024];
    unsigned c;
    int64_t a;
    for (c = 0; c < 256; c++) {
        ydpx__le16(tab + 4 * c, c);
        ydpx__le16(tab + 4 * c + 2, 0);
    }
    a = ydpx__now(dev);
    dev->d.lib->WriteRam(dev->d.dout_base, (unsigned)sizeof tab, tab);
    ydpx__count(dev, YDPX_RT_RAM, ydpx__now(dev) - a);
}

/* The Pixel Mode variants this device has (YDPX_FEAT_PIXEL*): a call of
 * one it lacks is a libdpx error (-1012 for B), which would fail "off"
 * on every device without the DATAPixx3's B mode. TRY counts: the read
 * back decides. */
static unsigned ydpx__pixel_have(const ydpx_dev* dev) {
    static const unsigned f[3] = { YDPX_FEAT_PIXEL, YDPX_FEAT_PIXEL_GB, YDPX_FEAT_PIXEL_B };
    unsigned have = 0;
    int k;
    for (k = 0; k < 3; k++)
        if (!(dev->d.lib->missing & f[k]) && ydpx_cap(&dev->id, f[k], NULL) != YDPX_CAP_NO) have |= f[k];
    return have;
}

/* The stored configuration into the register cache (no round trip). */
static void ydpx__apply_io_cfg(ydpx_dev* dev) {
    const ydpx_lib* L = dev->d.lib;
    if (dev->cfg.set & (1u << YDPX_CFG_PIXEL)) {
        unsigned have = ydpx__pixel_have(dev);
        if (have & YDPX_FEAT_PIXEL) L->DisableDoutPixelMode();
        if (have & YDPX_FEAT_PIXEL_GB) L->DisableDoutPixelModeGB();
        if (have & YDPX_FEAT_PIXEL_B) L->DisableDoutPixelModeB();
        if (dev->cfg.pixel == YDPX_PIXEL_RGB && (have & YDPX_FEAT_PIXEL)) L->EnableDoutPixelMode();
        if (dev->cfg.pixel == YDPX_PIXEL_GB && (have & YDPX_FEAT_PIXEL_GB)) L->EnableDoutPixelModeGB();
        if (dev->cfg.pixel == YDPX_PIXEL_B && (have & YDPX_FEAT_PIXEL_B)) L->EnableDoutPixelModeB();
    }
    if ((dev->cfg.set & (1u << YDPX_CFG_PSYNC)) && !(L->missing & YDPX_FEAT_PSYNC)) {
        L->SetVidPsyncRasterLine(dev->cfg.psync_line);
        if (dev->cfg.psync_flags & YDPX_PSYNC_SINGLE_LINE) L->EnableVidPsyncSingleLine();
        else L->DisableVidPsyncSingleLine();
        if (dev->cfg.psync_flags & YDPX_PSYNC_BLANK_LINE) L->EnableVidPsyncBlankLine();
        else L->DisableVidPsyncBlankLine();
    }
    if (dev->cfg.set & (1u << YDPX_CFG_DRIVE)) {
        L->SetDinDataDir((int)dev->cfg.dir);
        L->SetDinDataOut((int)dev->cfg.out);
    }
    if ((dev->cfg.set & (1u << YDPX_CFG_VID)) && !(L->missing & YDPX_FEAT_VIDEO)) L->SetVidMode(dev->cfg.vid);
}

static void ydpx__apply_ppx_cfg(ydpx_dev* dev) {
    const ydpx_lib* L = dev->d.lib;
    if (L->missing & YDPX_FEAT_SEQ) return;
    if (dev->cfg.set & (1u << YDPX_CFG_ORIENT)) {
        if (dev->cfg.orient & YDPX_ORIENT_REAR) L->EnablePPxRearProjection();
        else L->DisablePPxRearProjection();
        if (dev->cfg.orient & YDPX_ORIENT_CEILING) L->EnablePPxCeilingMount();
        else L->DisablePPxCeilingMount();
    }
}

static void ydpx__clean_serial(char* dst, size_t cap, const char* src) {
    size_t n = 0;
    if (src)
        for (; *src && n + 1 < cap; src++) {
            unsigned char c = (unsigned char)*src;
            if (c > 0x20 && c < 0x7f) dst[n++] = (char)c;
        }
    dst[n] = '\0';
}

/* The selected device's part, firmware, RAM and serial. Called right after
 * a DPxSelectDevice() that succeeded: DPxGetSerialNumber() indexes libdpx's
 * device table by its system selection, which DPxSelectDevice() and every
 * register getter set from the user's selection, and which is -2 (out of
 * the table) after a failed select. The getters before it set it again. */
static void ydpx__read_ident(const ydpx_lib* L, ydpx_ident* id) {
    id->part = L->GetPartNumber();
    id->firmware = L->GetFirmwareRev();
    id->ram_bytes = L->GetRamSize();
    if (L->GetSerialNumber) ydpx__clean_serial(id->serial, sizeof id->serial, L->GetSerialNumber());
}

/* DPxOpen() and identification. 0, or a YDPX_ERR_* with the message in
 * msg. The libdpx lock held. */
static int ydpx__identify(const ydpx_lib* L, ydpx_ident* id, char* msg, size_t cap) {
    static const int order[5] = { YDPX_MODEL_DATAPIXX3, YDPX_MODEL_DATAPIXX2, YDPX_MODEL_DATAPIXX,
                                  YDPX_MODEL_VIEWPIXX, YDPX_MODEL_PROPIXX_CTRL };
    int r, i;
    memset(id, 0, sizeof *id);
    L->ClearError();
    r = L->Open();
    /* libdpx leaves DPxGetError() at 0 when no device answers (DPxOpen()
     * returns -2 then); the return value and DPxIsReady() tell */
    if (r < 0 || !L->IsReady()) {
        if (!L->IsConnectedToServer())
            snprintf(msg, cap, "no VPixx device server (libdpx could not connect to vpixxdeviceserver; DPxOpen "
                     "returned %d)", r);
        else
            snprintf(msg, cap, "no VPixx device (DPxOpen returned %d)", r);
        L->Close();
        return YDPX_ERR_DPX;
    }
    /* DPxDetectDevice() first: a DPxSelectDevice() of an absent device
     * prints to stderr, sets libdpx's error and leaves no device selected
     * (libdpx 2024-10-23, disassembled); the detect is a table look-up */
    for (i = 0; i < 5; i++)
        if (L->DetectDevice(YDPX_DEVSEL(order[i]))) { id->model = order[i]; break; }
    if (!id->model) {
        snprintf(msg, cap, "libdpx opened, but no DATAPixx, VIEWPixx or PROPixx controller is among its devices");
        L->Close();
        return YDPX_ERR_UNSUPPORTED;
    }
    if (L->DetectDevice(YDPX_DEVSEL(YDPX_MODEL_TRACKPIXX))) id->has |= YDPX_HAS_TRACKPIXX;
    if (L->DetectDevice(YDPX_DEVSEL(YDPX_MODEL_PROPIXX)) && L->SelectDevice(YDPX_DEVSEL(YDPX_MODEL_PROPIXX))) {
        id->has |= YDPX_HAS_PROPIXX;
        id->ppx_firmware = L->GetFirmwareRev();
    }
    id->devsel = YDPX_DEVSEL(id->model);
    if (!L->SelectDevice(id->devsel)) {
        snprintf(msg, cap, "libdpx detected %s but did not select it", ydpx_model_name(id->model));
        L->Close();
        return YDPX_ERR_DPX;
    }
    ydpx__read_ident(L, id);
    return YDPX_OK;
}

/* Setup after an identification: the DIN log, the pulse table, the stored
 * configuration, in as few round trips as libdpx allows. The libdpx lock
 * held; 0 or a YDPX_ERR_* with the reason in msg (not dev->err: the
 * reader thread runs it on a reconnect, while the caller may read that). */
static int ydpx__setup(ydpx_dev* dev, char* msg, size_t cap) {
    const ydpx_lib* L = dev->d.lib;
    uint64_t need_din = (uint64_t)dev->d.din_base + dev->d.din_bytes;
    uint64_t need_dout = (uint64_t)dev->d.dout_base + 1028u;
    if (dev->id.ram_bytes && (need_din > dev->id.ram_bytes || need_dout > dev->id.ram_bytes)) {
        snprintf(msg, cap, "the device has %u bytes of RAM; desc's DIN ring ends at %llu "
                 "and the pulse table at %llu", dev->id.ram_bytes, (unsigned long long)need_din,
                 (unsigned long long)need_dout);
        return YDPX_ERR_UNSUPPORTED;
    }
    ydpx__select(dev, (int)dev->io_devsel);
    L->ClearError();
    if (!dev->d.no_din) {
        L->EnableDinLogTimetags();
        L->EnableDinLogEvents();
        L->SetDinBuff(dev->d.din_base, dev->d.din_bytes);
        if (dev->d.debounce) L->EnableDinDebounce();
        else L->DisableDinDebounce();
    }
    L->StopDoutSched();
    ydpx__apply_io_cfg(dev);
    ydpx__update(dev);
    dev->din_rd = dev->d.no_din ? 0 : L->GetDinBuffWriteAddr();
    dev->din_state = (uint32_t)L->GetDinValue() & 0xFFFFu;
    ydpx__write_dout_table(dev);
    if ((dev->cfg.set & (1u << YDPX_CFG_CLUT)) && !(L->missing & YDPX_FEAT_VIDEO)) {
        uint16_t copy[768];
        int64_t a = ydpx__now(dev);
        memcpy(copy, dev->cfg_clut, sizeof copy);
        L->SetVidClut(copy);
        ydpx__count(dev, YDPX_RT_OTHER, ydpx__now(dev) - a);
    }
    if ((dev->id.has & YDPX_HAS_PROPIXX) && (dev->cfg.set & ((1u << YDPX_CFG_SEQ) | (1u << YDPX_CFG_ORIENT))) &&
        !(L->missing & YDPX_FEAT_SEQ)) {
        ydpx__select(dev, YDPX_DEVSEL(YDPX_MODEL_PROPIXX));
        ydpx__apply_ppx_cfg(dev);
        if (dev->cfg.set & (1u << YDPX_CFG_SEQ)) {
            int64_t a = ydpx__now(dev);
            L->SetPPxDlpSeqPgrm(dev->cfg.seq);   /* updates the cache itself */
            ydpx__count(dev, YDPX_RT_UPDATE, ydpx__now(dev) - a);
        } else ydpx__update(dev);
    }
    if (L->GetError() < 0) {
        snprintf(msg, cap, "libdpx error %d in the setup", L->GetError());
        return YDPX_ERR_DPX;
    }
    dev->mark_pending = 0;
    return YDPX_OK;
}

static void ydpx__fit_restart(ydpx_dev* dev) {
    yrt_fit_desc fd;
    memset(&fd, 0, sizeof fd);
    fd.mode = YRT_FIT_BRACKET;
    fd.ns_per_tick = 1.0;
    fd.clock_id = dev->d.device;
    fd.ring = dev->d.ring;
    ydpx__lock(ydpx__smx(dev));
    yrt_fit_close(&dev->fit);
    (void)yrt_fit_open(&dev->fit, &fd);
    ydpx__unlock(ydpx__smx(dev));
}

static void ydpx__log_ident(ydpx_dev* dev) {
    yrt_payload u;
    int64_t t = ydpx__now(dev);
    char text[64];
    memset(&u, 0, sizeof u);
    u.u32[0] = (uint32_t)dev->id.model;
    u.u32[1] = (uint32_t)dev->id.part;
    u.u32[2] = dev->id.firmware;
    u.u32[3] = dev->id.ram_bytes;
    u.u32[4] = dev->id.ppx_firmware;
    u.u32[5] = dev->id.has;
    ydpx__rec(dev, (uint16_t)YDPX_REC_IDENT, t, &u);
    snprintf(text, sizeof text, "%s rev %u", ydpx_model_name(dev->id.model), dev->id.firmware);
    ydpx__text(dev, t, "model", text);
    ydpx__text(dev, t, "serial", dev->id.serial[0] ? dev->id.serial : "?");
}

/* The key's serial against the device's. */
static bool ydpx__key_ok(const ydpx_dev* dev) {
    const char* want = dev->d.key + 4;
    return !want[0] || strcmp(want, dev->id.serial) == 0;
}

/* --- the reader --------------------------------------------------------------------- */

static uint16_t ydpx__unc_us(const yrt_fit_info* fi) {
    int64_t ns;
    if (!fi->ready) return 65535;
    ns = fi->width_ns + fi->spread_ns;
    if (ns < 0) ns = 0;
    ns = (ns + 999) / 1000;
    return (uint16_t)(ns > 65535 ? 65535 : (ns < 1 ? 1 : ns));
}

static void ydpx__emit(ydpx_dev* dev, const unsigned char* buf, size_t bytes, int64_t t_read) {
    yrt_fit_info fi;
    size_t off;
    uint16_t unc;
    uint64_t nev = 0, nclamp = 0;
    ydpx__lock(ydpx__smx(dev));
    yrt_fit_get(&dev->fit, &fi);
    ydpx__unlock(ydpx__smx(dev));
    unc = ydpx__unc_us(&fi);
    for (off = 0; off + 10 <= bytes; off += 10) {
        uint64_t ns;
        uint16_t datum;
        uint32_t changed, b;
        int64_t t;
        ydpx_din_record(buf + off, &ns, &datum);
        changed = (dev->din_state ^ datum) & dev->din_mask;
        dev->din_state = datum;
        if (!changed) continue;
        if (fi.ready) {
            ydpx__lock(ydpx__smx(dev));
            t = yrt_fit_map(&dev->fit, ns);
            ydpx__unlock(ydpx__smx(dev));
            if (t > t_read) { t = t_read; nclamp++; }
        } else t = t_read;
        for (b = 0; b < 16; b++) {
            yin_event e;
            int active;
            if (!(changed & (1u << b))) continue;
            active = (int)(((uint32_t)datum ^ dev->d.active_low) >> b) & 1;
            memset(&e, 0, sizeof e);
            e.t = t;
            e.device = dev->d.device;
            e.control = b + 1;
            e.kind = (uint8_t)((dev->d.box_bits & (1u << b)) ? YIN_KIND_BOX : YIN_KIND_SYNC);
            e.type = (uint8_t)(active ? YIN_PRESS : YIN_RELEASE);
            e.flags = (uint8_t)YIN_DEVTICKS;
            e.unc_us = fi.ready ? unc : 65535;
            e.value = (float)active;
            e.x = (float)datum;
            e.ticks = (uint32_t)(ns & 0xFFFFFFFFu);
            nev++;
            if (dev->d.sink) dev->d.sink(dev->d.sink_ctx, &e);
        }
    }
    ydpx__lock(ydpx__smx(dev));
    dev->st.din_records += bytes / 10;
    dev->st.events += nev;
    dev->st.clamped += nclamp;
    ydpx__unlock(ydpx__smx(dev));
}

static int64_t ydpx__thread_cpu_ns(void) {
#if defined(_WIN32)
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    return (int64_t)((((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) +
                      ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) * 100u);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

static void ydpx__lose(ydpx_dev* dev, uint32_t why, int64_t now) {
    ydpx_lib* L = dev->d.lib;
    ydpx__lock(ydpx__lmx(L));
    L->Close();
    dev->mark_pending = 0;
    ydpx__unlock(ydpx__lmx(L));
    dev->lost_at = dev->last_good;
    dev->next_try = ydpx__after(now, dev->d.retry_ns);
    ydpx__set_state(dev, YDPX_LOST, why);
}

static void ydpx__reconnect(ydpx_dev* dev, int64_t now) {
    ydpx_lib* L = dev->d.lib;
    ydpx_ident id;
    char msg[160];
    int rc, setup_failed = 0;
    int64_t t_open;
    dev->next_try = ydpx__after(now, dev->d.retry_ns);
    ydpx__lock(ydpx__lmx(L));
    t_open = ydpx__now(dev);
    rc = ydpx__identify(L, &id, msg, sizeof msg);
    ydpx__count(dev, YDPX_RT_OTHER, ydpx__now(dev) - t_open);
    if (rc == YDPX_OK) {
        ydpx_ident old = dev->id;
        dev->id = id;
        dev->io_devsel = (uint32_t)id.devsel;
        if (!ydpx__key_ok(dev) || (old.serial[0] && strcmp(old.serial, id.serial) != 0)) {
            L->Close();
            ydpx__unlock(ydpx__lmx(L));
            snprintf(msg, sizeof msg, "another device came back: serial %s", id.serial[0] ? id.serial : "?");
            ydpx__text(dev, ydpx__now(dev), "wrong", msg);
            ydpx__set_state(dev, YDPX_FAILED, YDPX_WHY_WRONG_DEVICE);
            return;
        }
        rc = ydpx__setup(dev, msg, sizeof msg);
        if (rc != YDPX_OK) {
            L->Close();
            setup_failed = 1;
        }
    }
    ydpx__unlock(ydpx__lmx(L));
    if (setup_failed) ydpx__text(dev, ydpx__now(dev), "setup", msg);
    if (rc != YDPX_OK) return;
    ydpx__fit_restart(dev);
    dev->stall_since = 0;
    dev->last_dev_ns = 0;
    ydpx__log_ident(dev);
    {
        yrt_payload u;
        int64_t t = ydpx__now(dev);
        memset(&u, 0, sizeof u);
        u.i64[0] = dev->lost_at;
        u.i64[1] = t;
        ydpx__rec(dev, (uint16_t)YDPX_REC_GAP, t, &u);
    }
    ydpx__set_state(dev, YDPX_RUNNING, YDPX_WHY_IDENTIFIED);
}

/* One poll of a running instance. */
static void ydpx__poll_running(ydpx_dev* dev) {
    ydpx_lib* L = dev->d.lib;
    unsigned hi = 0, lo = 0, mhi = 0, mlo = 0, wr = 0;
    int64_t t0, t1, t_end;
    int err, ready, mark = 0, misaligned = 0;
    uint16_t mseq = 0, mflags = 0;
    uint32_t mcode = 0;
    int64_t mt0 = 0;
    size_t got = 0;

    ydpx__lock(ydpx__lmx(L));
    if (!ydpx__select(dev, (int)dev->io_devsel)) {   /* gone from libdpx's table */
        ydpx__unlock(ydpx__lmx(L));
        ydpx__lose(dev, YDPX_WHY_DISCONNECTED, ydpx__now(dev));
        return;
    }
    L->ClearError();
    t0 = ydpx__now(dev);
    L->UpdateRegCache();
    t1 = ydpx__now(dev);
    /* libdpx's error is read once, after the RAM read too: a failed round
     * trip leaves the cache stale, and nothing read from it is used before
     * that check */
    ready = L->IsReady();
    if (!ready) {
        ydpx__unlock(ydpx__lmx(L));
        ydpx__count(dev, YDPX_RT_UPDATE, t1 - t0);
        ydpx__lose(dev, YDPX_WHY_DISCONNECTED, t1);
        return;
    }
    L->GetNanoTime(&hi, &lo);
    if (dev->mark_pending) {
        L->GetNanoMarker(&mhi, &mlo);
        mark = 1;
        mseq = dev->mark_seq;
        mflags = dev->mark_flags;
        mcode = dev->mark_code;
        mt0 = dev->mark_t0;
        dev->mark_pending = 0;
    }
    if (!dev->d.no_din) {
        uint32_t base = dev->d.din_base, size = dev->d.din_bytes;
        wr = L->GetDinBuffWriteAddr();
        if (wr >= base && wr < base + size && wr != dev->din_rd) {
            uint32_t avail = (wr + size - dev->din_rd) % size;
            uint32_t run = dev->din_rd + avail <= base + size ? avail : base + size - dev->din_rd;
            /* libdpx keeps no count of records written, so a reader more
             * than a ring behind cannot tell: the ring is sized for that */
            if (run > YDPX__DIN_CHUNK) run = YDPX__DIN_CHUNK;
            /* whole records only, as pypixxlib reads: a write address inside
             * a record (one being written) waits for the next poll, and the
             * read address stays on a record boundary */
            if ((wr - base) % 10u) misaligned = 1;
            run -= run % 10u;
            if (run) {
                int64_t a = ydpx__now(dev);
                L->ReadRam(dev->din_rd, run, dev->din_buf);
                ydpx__count(dev, YDPX_RT_READ, ydpx__now(dev) - a);
                got = run;
                dev->din_rd += run;
                if (dev->din_rd >= base + size) dev->din_rd = base;
            }
        }
    }
    err = L->GetError();
    ydpx__unlock(ydpx__lmx(L));
    ydpx__count(dev, YDPX_RT_UPDATE, t1 - t0);
    if (err < 0) { ydpx__lose(dev, YDPX_WHY_DISCONNECTED, t1); return; }

    {
        uint64_t dns = ((uint64_t)hi << 32) | lo;
        if (dns == dev->last_dev_ns) {
            if (!dev->stall_since) dev->stall_since = t1;
            else if (t1 - dev->stall_since >= dev->d.stall_ns) { ydpx__lose(dev, YDPX_WHY_SILENT, t1); return; }
        } else {
            dev->stall_since = 0;
            dev->last_dev_ns = dns;
            dev->last_good = t1;
            ydpx__lock(ydpx__smx(dev));
            (void)yrt_fit_add(&dev->fit, dns, t1, t1 - t0);
            ydpx__unlock(ydpx__smx(dev));
        }
        ydpx__lock(ydpx__smx(dev));
        dev->st.polls++;
        if (misaligned) dev->st.din_torn++;
        dev->st.last_poll_ns = t1;
        dev->st.last_device_ns = dns;
        if (mark) dev->st.marks++;
        ydpx__unlock(ydpx__smx(dev));
    }
    if (mark) {
        yrt_payload u;
        uint64_t mns = ((uint64_t)mhi << 32) | mlo;
        memset(&u, 0, sizeof u);
        u.i64[0] = (int64_t)mns;
        u.i64[1] = ydpx_map(dev, mns);
        u.i64[2] = mt0;
        u.u32[6] = mcode;
        u.u16[14] = mflags;
        u.u16[15] = mseq;
        ydpx__rec(dev, (uint16_t)YDPX_REC_MARK, t1, &u);
    }
    if (got) ydpx__emit(dev, dev->din_buf, got, t1);
    t_end = ydpx__now(dev);
    ydpx__lock(ydpx__smx(dev));
    if (t_end - t0 > dev->st.poll_max_ns) dev->st.poll_max_ns = t_end - t0;
    ydpx__unlock(ydpx__smx(dev));
}

static void ydpx__step(ydpx_dev* dev) {
    int64_t now = ydpx__now(dev);
    int s;
    ydpx__lock(ydpx__smx(dev));
    s = dev->state;
    ydpx__unlock(ydpx__smx(dev));
    if (s == YDPX_RUNNING) ydpx__poll_running(dev);
    else if (s == YDPX_LOST && now >= dev->next_try) ydpx__reconnect(dev, now);
}

static bool ydpx__stopping(ydpx_dev* dev) {
    int s;
    ydpx__lock(ydpx__smx(dev));
    s = dev->stop;
    ydpx__unlock(ydpx__smx(dev));
    return s != 0;
}

#if defined(_WIN32)
static DWORD WINAPI ydpx__thread(LPVOID arg)
#else
static void* ydpx__thread(void* arg)
#endif
{
    ydpx_dev* dev = (ydpx_dev*)arg;
    int64_t next;
    uint32_t n = 0;
    if (!dev->d.no_elevate) (void)yrt_thread_elevate(NULL);
    next = yrt_now_ns();
    while (!ydpx__stopping(dev)) {
        int64_t now;
        ydpx__step(dev);
        if ((++n & 255u) == 0) {
            int64_t cpu = ydpx__thread_cpu_ns();
            ydpx__lock(ydpx__smx(dev));
            dev->st.reader_cpu_ns = cpu;
            ydpx__unlock(ydpx__smx(dev));
        }
        /* a running deadline, so wake latency does not add up; after a
         * stall (a vsync write's wait), start again from now */
        next += dev->d.poll_ns;
        now = yrt_now_ns();
        if (next < now) next = now;
        (void)yrt_sleep_until(next, 0);
    }
    {
        int64_t cpu = ydpx__thread_cpu_ns();
        ydpx__lock(ydpx__smx(dev));
        dev->st.reader_cpu_ns = cpu;
        ydpx__unlock(ydpx__smx(dev));
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* --- open and close ---------------------------------------------------------------------- */

#if defined(YSP_SCREEN_H_INCLUDED)
static void ydpx__screen_sink(void* ctx, const yin_event* e) {
    (void)ctx;
    (void)yscr_push_input(e);
}
#endif

YDPX_API const char* ydpx_error(const ydpx_dev* dev) { return dev ? dev->err : "ysp_dpx: NULL instance"; }

YDPX_API bool ydpx_open(ydpx_dev* dev, const ydpx_desc* desc) {
    ydpx_lib* L;
    const char* key;
    char msg[160];
    int rc;
    int64_t t_open;
    if (!dev) return false;
    memset(dev, 0, sizeof *dev);
#define YDPX__FAIL(...) do { snprintf(dev->err, sizeof dev->err, "ysp_dpx: " __VA_ARGS__); return false; } while (0)
    if (!desc) YDPX__FAIL("NULL desc");
    L = desc->lib;
    if (!L || !L->ready) YDPX__FAIL("desc.lib is not an open libdpx (ydpx_lib_open)");
    if (!desc->role || !desc->role[0]) YDPX__FAIL("desc.role is required");
    if (strlen(desc->role) >= sizeof dev->role_buf) YDPX__FAIL("desc.role: at most 31 characters");
    key = desc->key ? desc->key : "dpx:";
    if (strcmp(key, "dpx") == 0) key = "dpx:";
    if (strncmp(key, "dpx:", 4) != 0) YDPX__FAIL("desc.key must be dpx: or dpx:<serial>");
    if (strlen(key) >= sizeof dev->key_buf) YDPX__FAIL("desc.key: at most 79 characters");
    if (desc->device == 0) YDPX__FAIL("desc.device must be > 0 (the role's index)");
    if ((desc->box_bits | desc->sync_bits | desc->active_low) & ~0xFFFFu)
        YDPX__FAIL("desc.box_bits, sync_bits, active_low: DIN 15:0 only (the log has 16 bits)");
    if (desc->box_bits & desc->sync_bits) YDPX__FAIL("desc.box_bits and sync_bits overlap");
    if (desc->poll_ns < 0 || desc->retry_ns < 0 || desc->stall_ns < 0) YDPX__FAIL("desc times must be >= 0");
    if (desc->din_bytes && (desc->din_bytes % 10u || desc->din_bytes & 1u || desc->din_bytes < 20u))
        YDPX__FAIL("desc.din_bytes: even, a multiple of 10 (a record), at least 20");
    if ((desc->din_base | desc->dout_base) & 1u) YDPX__FAIL("desc.din_base and dout_base must be even");
    /* refused here, not at each flip: the trigger channel's caller drops
     * the result, so a bad width would fail every flip */
    if (desc->trigger_width_ns && (desc->trigger_width_ns < 100 || desc->trigger_width_ns > (int64_t)UINT32_MAX))
        YDPX__FAIL("desc.trigger_width_ns: 0 (a set) or 100 ns to 4.29 s");
    if (key[4] && (L->missing & YDPX_FEAT_SERIAL))
        YDPX__FAIL("a key with a serial needs %.40s, which %.100s lacks", L->missing_name[ydpx__group_index(YDPX_FEAT_SERIAL)],
                   L->path[0] ? L->path : "the table");
    dev->d = *desc;
    memcpy(dev->role_buf, desc->role, strlen(desc->role) + 1);
    memcpy(dev->key_buf, key, strlen(key) + 1);
    dev->d.role = dev->role_buf;
    dev->d.key = dev->key_buf;
    if (!dev->d.din_custom) {
        dev->d.box_bits = 0x1Fu;
        dev->d.sync_bits = 0;
        dev->d.active_low = 0x1Fu;
    }
    dev->din_mask = dev->d.box_bits | dev->d.sync_bits;
    if (!dev->d.poll_ns) dev->d.poll_ns = 1000000;
    if (!dev->d.retry_ns) dev->d.retry_ns = 1000000000;
    if (!dev->d.stall_ns) dev->d.stall_ns = 100000000;
    if (!dev->d.din_base) dev->d.din_base = 0x00800000u;
    if (!dev->d.din_bytes) dev->d.din_bytes = 640000u;
    if (!dev->d.dout_base) dev->d.dout_base = 0x00A00000u;
    if (dev->d.din_base < dev->d.dout_base + 1028u && dev->d.dout_base < dev->d.din_base + dev->d.din_bytes)
        YDPX__FAIL("desc's DIN ring and pulse table overlap");
#if defined(YSP_SCREEN_H_INCLUDED)
    if (!dev->d.sink) dev->d.sink = ydpx__screen_sink;
#endif
    ydpx__lock(ydpx__lmx(L));
    if (L->owner) {
        ydpx__unlock(ydpx__lmx(L));
        YDPX__FAIL("libdpx has one global state: another instance of this lib is open");
    }
    L->owner = dev;
    ydpx__unlock(ydpx__lmx(L));
    ydpx__lock_init(ydpx__smx(dev));
    dev->started = 1;
    ydpx__fit_restart(dev);
    ydpx__text(dev, ydpx__now(dev), "role", dev->d.role);
    ydpx__text(dev, ydpx__now(dev), "key", dev->d.key);
    ydpx__set_state(dev, YDPX_OPENING, YDPX_WHY_START);

    ydpx__lock(ydpx__lmx(L));
    t_open = ydpx__now(dev);
    rc = ydpx__identify(L, &dev->id, msg, sizeof msg);
    ydpx__count(dev, YDPX_RT_OTHER, ydpx__now(dev) - t_open);
    if (rc == YDPX_OK) {
        dev->io_devsel = (uint32_t)dev->id.devsel;
        if (!ydpx__key_ok(dev)) {
            snprintf(msg, sizeof msg, "the device's serial is %s, not %s", dev->id.serial[0] ? dev->id.serial : "?",
                     dev->d.key + 4);
            rc = YDPX_ERR_STATE;
            L->Close();
        } else {
            rc = ydpx__setup(dev, msg, sizeof msg);
            if (rc != YDPX_OK) L->Close();
        }
    }
    if (rc != YDPX_OK) L->owner = NULL;
    ydpx__unlock(ydpx__lmx(L));
    if (rc != YDPX_OK) {
        ydpx__text(dev, ydpx__now(dev), "fail", msg);
        ydpx__set_state(dev, YDPX_CLOSED, YDPX_WHY_STOP);
        ydpx__lock(ydpx__smx(dev));
        yrt_fit_close(&dev->fit);
        ydpx__unlock(ydpx__smx(dev));
        ydpx__lock_free(ydpx__smx(dev));
        dev->started = 0;
        YDPX__FAIL("%s", msg);
    }
    ydpx__log_ident(dev);
    dev->last_good = ydpx__now(dev);
    ydpx__set_state(dev, YDPX_RUNNING, YDPX_WHY_IDENTIFIED);
    if (dev->d.manual) return true;
#if defined(_WIN32)
    {
        HANDLE h = CreateThread(NULL, 0, ydpx__thread, dev, 0, NULL);
        if (h) { memcpy(dev->thread_mem.b, &h, sizeof h); dev->have_thread = 1; }
    }
#else
    {
        pthread_t th;
        pthread_attr_t a;
        struct sched_param sp;
        int made = 0;
        typedef char ydpx__thread_fits[sizeof(pthread_t) <= sizeof dev->thread_mem ? 1 : -1];
        (void)sizeof(ydpx__thread_fits);
        /* SCHED_OTHER, not the creator's policy: opened by an elevated
         * frame thread, a no_elevate reader would otherwise run SCHED_FIFO
         * (docs/rt.md, "Inherited policy"). It elevates itself if asked. */
        memset(&sp, 0, sizeof sp);
        if (pthread_attr_init(&a) == 0) {
            if (pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED) == 0 &&
                pthread_attr_setschedpolicy(&a, SCHED_OTHER) == 0 && pthread_attr_setschedparam(&a, &sp) == 0)
                made = pthread_create(&th, &a, ydpx__thread, dev) == 0;
            pthread_attr_destroy(&a);
        }
        if (made || pthread_create(&th, NULL, ydpx__thread, dev) == 0) {
            memcpy(dev->thread_mem.b, &th, sizeof th);
            dev->have_thread = 1;
        }
    }
#endif
    if (!dev->have_thread) {
        ydpx__lock(ydpx__lmx(L));
        L->Close();
        L->owner = NULL;
        ydpx__unlock(ydpx__lmx(L));
        ydpx__set_state(dev, YDPX_CLOSED, YDPX_WHY_STOP);
        ydpx__lock_free(ydpx__smx(dev));
        dev->started = 0;
        YDPX__FAIL("the reader thread did not start");
    }
#undef YDPX__FAIL
    return true;
}

YDPX_API void ydpx_close(ydpx_dev* dev) {
    ydpx_lib* L;
    if (!dev || !dev->started) return;
    L = dev->d.lib;
    ydpx__lock(ydpx__smx(dev));
    dev->stop = 1;
    ydpx__unlock(ydpx__smx(dev));
    if (dev->have_thread) {
#if defined(_WIN32)
        HANDLE h;
        memcpy(&h, dev->thread_mem.b, sizeof h);
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
#else
        pthread_t th;
        memcpy(&th, dev->thread_mem.b, sizeof th);
        pthread_join(th, NULL);
#endif
        dev->have_thread = 0;
    }
    ydpx__lock(ydpx__lmx(L));
    if (dev->state == YDPX_RUNNING) {
        /* the log would go on writing RAM after the program ended */
        ydpx__select(dev, (int)dev->io_devsel);
        if (!dev->d.no_din) L->DisableDinLogEvents();
        ydpx__update(dev);
        L->Close();
    }
    L->owner = NULL;
    ydpx__unlock(ydpx__lmx(L));
    ydpx__set_state(dev, YDPX_CLOSED, YDPX_WHY_STOP);
    ydpx__lock(ydpx__smx(dev));
    yrt_fit_close(&dev->fit);
    ydpx__unlock(ydpx__smx(dev));
    dev->started = 0;
    ydpx__lock_free(ydpx__smx(dev));
}

YDPX_API int ydpx_poll(ydpx_dev* dev) {
    if (!dev || !dev->started) return YDPX_CLOSED;
    if (dev->d.manual) ydpx__step(dev);
    return ydpx_state(dev);
}

YDPX_API int ydpx_state(ydpx_dev* dev) {
    int s;
    if (!dev || !dev->started) return YDPX_CLOSED;
    ydpx__lock(ydpx__smx(dev));
    s = dev->state;
    ydpx__unlock(ydpx__smx(dev));
    return s;
}

YDPX_API void ydpx_stats_get(ydpx_dev* dev, ydpx_stats* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!dev || !dev->started) return;
    ydpx__lock(ydpx__smx(dev));
    *out = dev->st;
    yrt_fit_get(&dev->fit, &out->fit);
    ydpx__unlock(ydpx__smx(dev));
}

YDPX_API void ydpx_identity(ydpx_dev* dev, ydpx_ident* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!dev || !dev->started) return;
    ydpx__lock(ydpx__lmx(dev->d.lib));
    *out = dev->id;
    ydpx__unlock(ydpx__lmx(dev->d.lib));
}

YDPX_API int64_t ydpx_map(ydpx_dev* dev, uint64_t device_ns) {
    yrt_fit_info fi;
    int64_t t = 0;
    if (!dev || !dev->started) return 0;
    ydpx__lock(ydpx__smx(dev));
    yrt_fit_get(&dev->fit, &fi);
    if (fi.ready) t = yrt_fit_map(&dev->fit, device_ns);
    ydpx__unlock(ydpx__smx(dev));
    return t;
}

YDPX_API yin_source ydpx_source(const ydpx_dev* dev, int kind) {
    yin_source s;
    memset(&s, 0, sizeof s);
    s.kind = (uint8_t)kind;
    s.tier = (uint8_t)YIN_TIER_UNKNOWN;
    s.device = dev ? dev->d.device : 0;
    s.note = "VPixx DIN log: device timetags on a BRACKET fit (ysp/dpx.h); no loopback has checked it";
    return s;
}

/* --- outputs ----------------------------------------------------------------------------- */

static void ydpx__out_rec(ydpx_dev* dev, int64_t t0, int64_t t1, int64_t width, int64_t deadline, uint32_t code,
                          uint16_t flags, uint16_t seq) {
    yrt_payload u;
    memset(&u, 0, sizeof u);
    u.i64[0] = t0;
    u.i64[1] = t1;
    u.i64[2] = width;
    u.i64[3] = deadline;
    u.u32[8] = code;
    u.u16[18] = flags;
    u.u16[19] = seq;
    ydpx__rec(dev, (uint16_t)YDPX_REC_OUT, t0, &u);
}

/* Every output call on an open instance ends here, refused or not, so
 * each is one OUT record and counted: a trigger channel's callback has no
 * caller to return a code to, and the stats and the log are where its
 * failures show. */
static void ydpx__out_done(ydpx_dev* dev, int err, int64_t t0, int64_t t1, int64_t width, int64_t deadline,
                           uint32_t code, uint16_t flags, uint16_t seq, int lost_mark) {
    if (err < 0) flags |= (uint16_t)YDPX_OUT_FAILED;
    ydpx__lock(ydpx__smx(dev));
    dev->st.outs++;
    if (flags & YDPX_OUT_FLIP) dev->st.flips++;
    if (err < 0) {
        dev->st.outs_failed++;
        if (flags & YDPX_OUT_FLIP) dev->st.flips_failed++;
        dev->st.out_err = err;
        dev->st.out_err_seq = seq;
    }
    if (lost_mark) dev->st.marks_lost++;
    ydpx__unlock(ydpx__smx(dev));
    ydpx__out_rec(dev, t0, t1, width, deadline, code, flags, seq);
}

/* A call refused before it reached libdpx (rc YDPX_ERR_ARG or _STATE):
 * nothing was written, so the record's two times are equal. */
static int ydpx__out_refused(ydpx_dev* dev, int rc, uint32_t code, int64_t width, int64_t deadline, uint16_t flags) {
    int64_t t;
    uint16_t seq;
    if (!dev || !dev->started) return rc;
    t = ydpx__now(dev);
    ydpx__lock(ydpx__smx(dev));
    seq = ++dev->out_seq;
    ydpx__unlock(ydpx__smx(dev));
    ydpx__out_done(dev, rc, t, t, width, deadline, code, flags, seq, 0);
    return rc;
}

/* Shared by the three outputs. vsync: 0 at once, 1 at the next sync. */
static int ydpx__out(ydpx_dev* dev, uint32_t code, uint32_t mask, int64_t width, int vsync, int64_t deadline,
                     uint16_t extra) {
    ydpx_lib* L;
    int64_t t0, t1;
    uint16_t flags = extra, seq;
    int err, s, lost_mark = 0;
    if (!dev || !dev->started) return YDPX_ERR_STATE;
    if (width < 0 || (width > 0 && (width < 100 || width > (int64_t)UINT32_MAX || code > 0xFFFFu)) ||
        code > 0xFFFFFFu)
        return ydpx__out_refused(dev, YDPX_ERR_ARG, code, width, deadline, flags);
    L = dev->d.lib;
    /* a reconnect holds the libdpx lock through DPxOpen() and the setup:
     * a LOST instance answers without waiting for it */
    if (!ydpx__running(dev)) return ydpx__out_refused(dev, YDPX_ERR_STATE, code, width, deadline, flags);
    ydpx__lock(ydpx__lmx(L));
    ydpx__lock(ydpx__smx(dev));
    s = dev->state;
    seq = ++dev->out_seq;
    ydpx__unlock(ydpx__smx(dev));
    if (s != YDPX_RUNNING || !ydpx__select(dev, (int)dev->io_devsel)) {
        ydpx__unlock(ydpx__lmx(L));
        t0 = ydpx__now(dev);
        ydpx__out_done(dev, YDPX_ERR_STATE, t0, t0, width, deadline, code, flags, seq, 0);
        return YDPX_ERR_STATE;
    }
    L->ClearError();
    t0 = ydpx__now(dev);
    if (width > 0) {
        unsigned addr = dev->d.dout_base + 4u * code;
        flags |= (uint16_t)(YDPX_OUT_PULSE | YDPX_OUT_DEVICE_TIMED);
        if (code > 255u) {
            unsigned char pair[4];
            int64_t a;
            ydpx__le16(pair, code);
            ydpx__le16(pair + 2, 0);
            addr = dev->d.dout_base + 1024u;
            a = ydpx__now(dev);
            L->WriteRam(addr, 4u, pair);
            ydpx__count(dev, YDPX_RT_RAM, ydpx__now(dev) - a);
        }
        if (!vsync && t0 < dev->pulse_end) flags |= (uint16_t)YDPX_OUT_REPLACED;
        L->SetDoutBuff(addr, 4u);
        /* NANO (0x20): rate is the period between the two samples, so the
         * device holds the code for exactly width ns */
        L->SetDoutSched(0u, (unsigned)width, 0x20, 2u);
        L->StartDoutSched();
    } else {
        L->SetDoutValue((int)code, (int)mask);
    }
    if (dev->mark_pending) lost_mark = 1;
    L->SetMarker();
    if (vsync) {
        flags |= (uint16_t)(YDPX_OUT_VSYNC | YDPX_OUT_DEVICE_TIMED);
        L->WriteRegCacheAfterVideoSync();
    } else {
        L->WriteRegCache();
    }
    t1 = ydpx__now(dev);
    err = L->GetError();
    if (err >= 0) {
        dev->mark_pending = 1;
        dev->mark_seq = seq;
        dev->mark_code = code;
        dev->mark_t0 = t0;
        dev->mark_flags = flags;
        if (width > 0) dev->pulse_end = t1 + width;
    }
    ydpx__unlock(ydpx__lmx(L));
    ydpx__count(dev, vsync ? YDPX_RT_VSYNC : YDPX_RT_WRITE, t1 - t0);
    err = err < 0 ? YDPX_ERR_DPX : YDPX_OK;
    ydpx__out_done(dev, err, t0, t1, width, deadline, code, flags, seq, lost_mark);
    return err;
}

YDPX_API int ydpx_out_set(ydpx_dev* dev, uint32_t value, uint32_t mask) {
    if (mask > 0xFFFFFFu || value > 0xFFFFFFu) return ydpx__out_refused(dev, YDPX_ERR_ARG, value, 0, 0, 0);
    return ydpx__out(dev, value & mask, mask, 0, 0, 0, 0);
}

YDPX_API int ydpx_out_pulse(ydpx_dev* dev, uint32_t code, int64_t width_ns) {
    if (width_ns <= 0) return ydpx__out_refused(dev, YDPX_ERR_ARG, code, width_ns, 0, 0);
    return ydpx__out(dev, code, 0xFFFFu, width_ns, 0, 0, 0);
}

YDPX_API int ydpx_out_vsync(ydpx_dev* dev, uint32_t code, int64_t width_ns, int64_t deadline_ns) {
    return ydpx__out(dev, code, 0xFFFFFFu, width_ns, 1, deadline_ns, 0);
}

YDPX_API int ydpx_out_flip(ydpx_dev* dev, uint32_t code, int64_t width_ns, int64_t deadline_ns) {
    return ydpx__out(dev, code, 0xFFFFFFu, width_ns, 1, deadline_ns, (uint16_t)YDPX_OUT_FLIP);
}

/* --- configuration ---------------------------------------------------------------------- */

static void ydpx__cfg_rec(ydpx_dev* dev, unsigned what, uint32_t asked, uint32_t got, int rc) {
    yrt_payload u;
    memset(&u, 0, sizeof u);
    u.u32[0] = what;
    u.u32[1] = asked;
    u.u32[2] = got;
    u.i32[3] = rc;
    ydpx__rec(dev, (uint16_t)YDPX_REC_CONFIG, ydpx__now(dev), &u);
}

/* Enter a configuration call: running, and the functions there. The
 * libdpx lock is held on YDPX_OK. */
static int ydpx__cfg_enter(ydpx_dev* dev, unsigned feat, const char* what) {
    ydpx_lib* L;
    int s;
    if (!dev || !dev->started) return YDPX_ERR_STATE;
    L = dev->d.lib;
    if (feat && (L->missing & feat)) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %.30s needs %.40s, which %.80s lacks", what,
                 L->missing_name[ydpx__group_index(feat)], L->path[0] ? L->path : "the table");
        return YDPX_ERR_SYMBOL;
    }
    s = YDPX_LOST;
    if (ydpx__running(dev)) {   /* not waiting for a reconnect's lock */
        ydpx__lock(ydpx__lmx(L));
        ydpx__lock(ydpx__smx(dev));
        s = dev->state;
        ydpx__unlock(ydpx__smx(dev));
        if (s != YDPX_RUNNING) ydpx__unlock(ydpx__lmx(L));
    } else {
        ydpx__lock(ydpx__smx(dev));
        s = dev->state;
        ydpx__unlock(ydpx__smx(dev));
        if (s == YDPX_RUNNING) s = YDPX_LOST;   /* back since the check */
    }
    if (s != YDPX_RUNNING) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %s: the device is %s", what, ydpx_state_name(s));
        return YDPX_ERR_STATE;
    }
    dev->sel_failed = 0;
    L->ClearError();
    return YDPX_OK;
}

/* Refuse inside a configuration call: the lock released. */
static int ydpx__cfg_refuse(ydpx_dev* dev, int rc) {
    ydpx__unlock(ydpx__lmx(dev->d.lib));
    return rc;
}

/* Leave it: the result, from libdpx's error and the read back. A value
 * the device did not take is not stored: old goes back, so a reconnect
 * and the next configuration call write what was stored before. */
static int ydpx__cfg_leave(ydpx_dev* dev, const ydpx__cfg_t* old, unsigned what, uint32_t asked, uint32_t got,
                           const char* name) {
    ydpx_lib* L = dev->d.lib;
    int err = L->GetError(), rc = YDPX_OK;
    if (dev->sel_failed && err >= 0) err = -1012;   /* libdpx's "invalid device" */
    if (err < 0) rc = YDPX_ERR_DPX;
    else if (asked != got) rc = YDPX_ERR_READBACK;
    if (rc != YDPX_OK) dev->cfg = *old;
    ydpx__unlock(ydpx__lmx(L));
    if (rc == YDPX_ERR_DPX)
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %s: libdpx error %d", name, err);
    else if (rc == YDPX_ERR_READBACK)
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %s: asked 0x%x, the device has 0x%x", name, (unsigned)asked,
                 (unsigned)got);
    ydpx__cfg_rec(dev, what, asked, got, rc);
    return rc;
}

YDPX_API int ydpx_pixel_mode(ydpx_dev* dev, int mode) {
    const ydpx_lib* L;
    unsigned feat, have;
    ydpx__cfg_t old;
    uint32_t got;
    int rc;
    if (!dev || mode < YDPX_PIXEL_OFF || mode > YDPX_PIXEL_B) return YDPX_ERR_ARG;
    feat = mode == YDPX_PIXEL_RGB ? YDPX_FEAT_PIXEL : mode == YDPX_PIXEL_GB ? YDPX_FEAT_PIXEL_GB
         : mode == YDPX_PIXEL_B ? YDPX_FEAT_PIXEL_B : 0u;
    rc = ydpx__cfg_enter(dev, feat, "Pixel Mode");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    if (feat) {
        const char* why = NULL;
        if (ydpx_cap(&dev->id, feat, &why) == YDPX_CAP_NO) {
            snprintf(dev->err, sizeof dev->err, "ysp_dpx: Pixel Mode %d on %s rev %u: %s", mode,
                     ydpx_model_name(dev->id.model), dev->id.firmware, why);
            return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
        }
    }
    old = dev->cfg;
    dev->cfg.pixel = mode;
    dev->cfg.set |= 1u << YDPX_CFG_PIXEL;
    ydpx__select(dev, (int)dev->io_devsel);
    ydpx__apply_io_cfg(dev);
    ydpx__update(dev);
    got = 0;
    have = ydpx__pixel_have(dev);
    if ((have & YDPX_FEAT_PIXEL_B) && L->IsDoutPixelModeB()) got = YDPX_PIXEL_B;
    else if ((have & YDPX_FEAT_PIXEL_GB) && L->IsDoutPixelModeGB()) got = YDPX_PIXEL_GB;
    else if ((have & YDPX_FEAT_PIXEL) && L->IsDoutPixelMode()) got = YDPX_PIXEL_RGB;
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_PIXEL, (uint32_t)mode, got, "Pixel Mode");
}

YDPX_API int ydpx_psync(ydpx_dev* dev, int line, unsigned flags) {
    const ydpx_lib* L;
    ydpx__cfg_t old;
    uint32_t got;
    int rc;
    if (!dev || line < 0 || line > 0xFFFF || (flags & ~3u)) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_PSYNC, "pixel sync");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    old = dev->cfg;
    dev->cfg.psync_line = line;
    dev->cfg.psync_flags = flags;
    dev->cfg.set |= 1u << YDPX_CFG_PSYNC;
    ydpx__select(dev, (int)dev->io_devsel);
    ydpx__apply_io_cfg(dev);
    ydpx__update(dev);
    got = ((uint32_t)L->GetVidPsyncRasterLine() & 0xFFFFu) | (L->IsVidPsyncSingleLine() ? 0x10000u : 0u) |
          (L->IsVidPsyncBlankLine() ? 0x20000u : 0u);
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_PSYNC, (uint32_t)line | (flags << 16), got, "pixel sync");
}

YDPX_API int ydpx_din_drive(ydpx_dev* dev, uint32_t dir, uint32_t value) {
    const ydpx_lib* L;
    ydpx__cfg_t old;
    uint32_t got;
    int rc;
    if (!dev || dir > 0xFFFFFFu || value > 0xFFFFFFu) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, 0, "DIN drive");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    old = dev->cfg;
    dev->cfg.dir = dir;
    dev->cfg.out = value & dir;
    dev->cfg.set |= 1u << YDPX_CFG_DRIVE;
    ydpx__select(dev, (int)dev->io_devsel);
    ydpx__apply_io_cfg(dev);
    ydpx__update(dev);
    /* the direction is the check; the driven value of an input pin is
     * what the device reads, not what was asked */
    got = (uint32_t)L->GetDinDataDir() & 0xFFFFFFu;
    if (got == dir) got = ((uint32_t)L->GetDinDataOut() & dir) == (value & dir) ? dir : ~dir;
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_DRIVE, dir, got, "DIN drive");
}

YDPX_API int ydpx_vid_mode(ydpx_dev* dev, int mode) {
    const ydpx_lib* L;
    ydpx__cfg_t old;
    uint32_t got;
    int rc;
    if (!dev || !strcmp(ydpx_vid_mode_name(mode), "?")) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_VIDEO, "video mode");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    if (mode == YDPX_VID_M16G && dev->id.model != YDPX_MODEL_DATAPIXX3) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: M16G is a DATAPixx3 mode (libdpx.h)");
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    if (ydpx_cap(&dev->id, YDPX_FEAT_VIDEO, NULL) == YDPX_CAP_NO) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %s has no video processor", ydpx_model_name(dev->id.model));
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    old = dev->cfg;
    dev->cfg.vid = mode;
    dev->cfg.set |= 1u << YDPX_CFG_VID;
    ydpx__select(dev, (int)dev->io_devsel);
    L->SetVidMode(mode);
    ydpx__update(dev);
    got = (uint32_t)L->GetVidMode();
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_VID, (uint32_t)mode, got, "video mode");
}

YDPX_API int ydpx_vid_clut(ydpx_dev* dev, const uint16_t* clut768) {
    const ydpx_lib* L;
    uint16_t copy[768];
    ydpx__cfg_t old;
    int64_t a;
    int rc;
    if (!dev || !clut768) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_VIDEO, "CLUT");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    memcpy(copy, clut768, sizeof copy);   /* libdpx's parameter is not const */
    old = dev->cfg;
    ydpx__select(dev, (int)dev->io_devsel);
    a = ydpx__now(dev);
    L->SetVidClut(copy);
    ydpx__count(dev, YDPX_RT_OTHER, ydpx__now(dev) - a);
    /* no read back exists for the CLUT: libdpx's error is the check. Stored
     * only then, and written again after a reconnect: a power cycle loses
     * it, and a silent luminance error is the failure to avoid */
    if (L->GetError() >= 0) {
        memcpy(dev->cfg_clut, clut768, sizeof dev->cfg_clut);
        dev->cfg.set |= 1u << YDPX_CFG_CLUT;
    }
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_CLUT, 768u, 768u, "CLUT");
}

YDPX_API int ydpx_seq_set(ydpx_dev* dev, int prog) {
    const ydpx_lib* L;
    unsigned need = ydpx_seq_min_rev(prog);
    ydpx__cfg_t old;
    uint32_t got;
    int64_t a;
    int rc;
    if (!dev || need == 0) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_SEQ, "the sequencer");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    if (!(dev->id.has & YDPX_HAS_PROPIXX)) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: no PROPixx among the devices");
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    if (dev->id.ppx_firmware < need) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: %s needs PROPixx rev %u; this one is rev %u (libdpx.h)",
                 ydpx_seq_name(prog), need, dev->id.ppx_firmware);
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    old = dev->cfg;
    dev->cfg.seq = prog;
    dev->cfg.set |= 1u << YDPX_CFG_SEQ;
    ydpx__select(dev, YDPX_DEVSEL(YDPX_MODEL_PROPIXX));
    a = ydpx__now(dev);
    L->SetPPxDlpSeqPgrm(prog);   /* updates the register cache itself */
    ydpx__count(dev, YDPX_RT_UPDATE, ydpx__now(dev) - a);
    got = (uint32_t)L->GetPPxDlpSeqPgrm();
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_SEQ, (uint32_t)prog, got, "the sequencer");
}

YDPX_API int ydpx_seq_get(ydpx_dev* dev) {
    const ydpx_lib* L;
    int rc, prog, err;
    if (!dev) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_SEQ, "the sequencer");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    if (!(dev->id.has & YDPX_HAS_PROPIXX)) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: no PROPixx among the devices");
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    ydpx__select(dev, YDPX_DEVSEL(YDPX_MODEL_PROPIXX));
    ydpx__update(dev);
    prog = L->GetPPxDlpSeqPgrm();
    err = L->GetError();
    ydpx__unlock(ydpx__lmx(dev->d.lib));
    if (err < 0) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: the sequencer: libdpx error %d", err);
        return YDPX_ERR_DPX;
    }
    return prog;
}

YDPX_API int ydpx_ppx_orient(ydpx_dev* dev, unsigned orient) {
    const ydpx_lib* L;
    ydpx__cfg_t old;
    uint32_t got;
    int rc;
    if (!dev || (orient & ~3u)) return YDPX_ERR_ARG;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_SEQ, "the orientation");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    if (!(dev->id.has & YDPX_HAS_PROPIXX)) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: no PROPixx among the devices");
        return ydpx__cfg_refuse(dev, YDPX_ERR_UNSUPPORTED);
    }
    old = dev->cfg;
    dev->cfg.orient = orient;
    dev->cfg.set |= 1u << YDPX_CFG_ORIENT;
    ydpx__select(dev, YDPX_DEVSEL(YDPX_MODEL_PROPIXX));
    ydpx__apply_ppx_cfg(dev);
    ydpx__update(dev);
    got = (L->IsPPxRearProjection() ? YDPX_ORIENT_REAR : 0u) | (L->IsPPxCeilingMount() ? YDPX_ORIENT_CEILING : 0u);
    return ydpx__cfg_leave(dev, &old, YDPX_CFG_ORIENT, orient, got, "the orientation");
}

YDPX_API int ydpx_video(ydpx_dev* dev, ydpx_video_info* out) {
    const ydpx_lib* L;
    int rc, err;
    if (!dev || !out) return YDPX_ERR_ARG;
    memset(out, 0, sizeof *out);
    out->seq = -1;
    rc = ydpx__cfg_enter(dev, YDPX_FEAT_VIDEO, "video");
    if (rc != YDPX_OK) return rc;
    L = dev->d.lib;
    ydpx__select(dev, (int)dev->io_devsel);
    ydpx__update(dev);
    out->period_ns = (int64_t)L->GetVidVPeriod();
    out->w = L->GetVidHActive();
    out->h = L->GetVidVActive();
    out->vtotal = L->GetVidVTotal();
    out->mode = L->GetVidMode();
    if ((dev->id.has & YDPX_HAS_PROPIXX) && !(L->missing & YDPX_FEAT_SEQ)) {
        ydpx__select(dev, YDPX_DEVSEL(YDPX_MODEL_PROPIXX));
        ydpx__update(dev);
        out->seq = L->GetPPxDlpSeqPgrm();
        out->orient = (L->IsPPxRearProjection() ? YDPX_ORIENT_REAR : 0u) |
                      (L->IsPPxCeilingMount() ? YDPX_ORIENT_CEILING : 0u);
    }
    err = L->GetError();
    ydpx__unlock(ydpx__lmx(dev->d.lib));
    if (err < 0) {
        snprintf(dev->err, sizeof dev->err, "ysp_dpx: video: libdpx error %d", err);
        return YDPX_ERR_DPX;
    }
    return YDPX_OK;
}

YDPX_API int ydpx_with(ydpx_dev* dev, int devsel, void (*fn)(void* ctx, const ydpx_lib* lib), void* ctx) {
    ydpx_lib* L;
    int s, ok;
    if (!dev || !dev->started || !fn) return YDPX_ERR_ARG;
    L = dev->d.lib;
    if (!ydpx__running(dev)) return YDPX_ERR_STATE;
    ydpx__lock(ydpx__lmx(L));
    ydpx__lock(ydpx__smx(dev));
    s = dev->state;
    ydpx__unlock(ydpx__smx(dev));
    if (s != YDPX_RUNNING) { ydpx__unlock(ydpx__lmx(L)); return YDPX_ERR_STATE; }
    ok = L->DetectDevice(devsel) && L->SelectDevice(devsel);
    if (ok) fn(ctx, L);
    ydpx__unlock(ydpx__lmx(L));
    return ok ? YDPX_OK : YDPX_ERR_UNSUPPORTED;
}

YDPX_API int ydpx_list(ydpx_lib* lib, ydpx_ident* out, int cap, char* err) {
    static const int models[7] = { YDPX_MODEL_DATAPIXX, YDPX_MODEL_DATAPIXX2, YDPX_MODEL_DATAPIXX3,
                                   YDPX_MODEL_VIEWPIXX, YDPX_MODEL_PROPIXX_CTRL, YDPX_MODEL_PROPIXX,
                                   YDPX_MODEL_TRACKPIXX };
    ydpx_ident first;
    char msg[160];
    int rc, i, n = 0;
    if (err) err[0] = '\0';
    if (!lib || !lib->ready || !out || cap <= 0) return YDPX_ERR_ARG;
    ydpx__lock(ydpx__lmx(lib));
    if (lib->owner) {
        ydpx__unlock(ydpx__lmx(lib));
        if (err) snprintf(err, 160, "an instance of this lib is open");
        return YDPX_ERR_STATE;
    }
    rc = ydpx__identify(lib, &first, msg, sizeof msg);
    if (rc != YDPX_OK) {
        ydpx__unlock(ydpx__lmx(lib));
        if (err) snprintf(err, 160, "%s", msg);
        return 0;
    }
    for (i = 0; i < 7 && n < cap; i++) {
        ydpx_ident* id;
        if (!lib->DetectDevice(YDPX_DEVSEL(models[i])) || !lib->SelectDevice(YDPX_DEVSEL(models[i]))) continue;
        id = &out[n++];
        memset(id, 0, sizeof *id);
        id->model = models[i];
        id->devsel = YDPX_DEVSEL(models[i]);
        ydpx__read_ident(lib, id);
        id->has = first.has;
        id->ppx_firmware = first.ppx_firmware;
    }
    lib->Close();
    ydpx__unlock(ydpx__lmx(lib));
    return n;
}

#ifdef __cplusplus
}
#endif

#endif /* YSP_DPX_IMPLEMENTATION_GUARD */
#endif /* YSP_DPX_IMPLEMENTATION */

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
