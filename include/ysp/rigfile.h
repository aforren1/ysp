/* ysp/rigfile.h - v0.13.0 - public domain single-header rig profile
 *
 *   The file on a rig that says which device plays each role and what the
 *   rig's loopbacks measured, kept outside every pack (docs/devices_spec.md
 *   11.2, decided 2026-10-09): "ysp-rig 1", JSON in one canonical form,
 *   in the user's config folder. Load it with errors that name the field,
 *   check every loopback file it names by SHA-256, give a role's desc for
 *   ysp/device.h and open the instance, give the viewing geometry and
 *   the signal adapters, change a binding, store a loopback result, write
 *   it back canonically, and give its hash for the data file header.
 *
 *   REQUIRES ysp/device.h (and so ysp/rt.h, ysp/input.h, ysp/box.h,
 *   ysp/serial.h) and ysp/json.h beside it; this header includes them, and
 *   its implementation implements ysp/json.h and ysp/device.h unless the
 *   translation unit already does. Windows, Linux and macOS. C99 is the
 *   floor: it builds as C99, C11 and C++17.
 *
 *   ---------------------------------------------------------------------
 *   USAGE
 *   ---------------------------------------------------------------------
 *       #define YSP_RIGFILE_IMPLEMENTATION
 *       #include "ysp/rigfile.h"
 *
 *       static yrig_profile prof;                      // about 110 KB
 *       static ydev_device resp;
 *       char err[256], hash[65];
 *       int i;
 *       if (yrig_load(&prof, NULL, err, sizeof err) != YRIG_OK) die(err);
 *       for (i = 0; i < prof.n_notes; i++) log_line(prof.notes[i]);   // checks
 *       if (yrig_hash(&prof, hash) != YRIG_OK) die("hash"); // for the data file
 *       ydev_desc base = { 0 };                        // sink, ring, roles
 *       base.sink = to_bridge;
 *       base.roles = &roles;
 *       if (!yrig_open_device(&resp, &prof, "resp", &base)) die(ydev_error(&resp));
 *       if (ydev_wait_running(&resp, YRT_S(3)) < 0) die(ydev_error(&resp));
 *       yin_source src = yrig_source(&prof, &resp);    // tier 1 only when checked
 *       ...
 *       ydev_close(&resp);
 *
 *   ---------------------------------------------------------------------
 *   THE FILE
 *   ---------------------------------------------------------------------
 *   One JSON object (ysp/json.h's strict reader; at most 1 MiB). Unknown
 *   keys are refused at every level, so a misspelled field is an error,
 *   not a default. Durations are seconds, read exactly to the nanosecond
 *   (ysp/json.h's yjs_fixed()); dates are UTC, "2026-10-09T14:03:00Z".
 *     format    "ysp-rig 1"                                    required
 *     rig       the rig's name, 1 to 63 bytes                  required
 *     written   when it was last written                       required
 *     roles     { NAME: role, ... }, at most 32; NAME is 1 to 31 of
 *               A-Z a-z 0-9 _ . - (the ydev_roles name)         required
 *     display   { onset_offset_s, latency, calibration: { file, sha256 } }
 *     view      { distance_mm, width_mm, width_px }, all required
 *               (v0.5.0, VIEWING GEOMETRY)
 *     signals   { NAME: signal, ... }, at most 16; NAME as a role's
 *               (v0.6.0, SIGNALS)
 *     audio     { device }, device required (v0.13.0, OUTPUTS)
 *     monitor   { name, bounds }, one or both (v0.13.0, OUTPUTS)
 *   A role:
 *     family    a ysp/box.h family name: xid, line, photo, triggerbox,
 *               biosemi, mmbts, lines, parallel; or lsl, a Lab
 *               Streaming Layer stream (ysp/net.h); or eyelink,
 *               pupil_neon, pupil_core (v0.7.0), mouse, webcam
 *               (v0.8.0), an eye tracker (ysp/eye.h); or dpx, a VPixx
 *               device (ysp/dpx.h, v0.7.0)
 *                                                              required
 *     key       the match key (ysp/device.h, MATCH KEYS; for lsl,
 *               ysp/net.h's "lsl:<name>:<type>:<source_id>:<hostname>",
 *               with %XX decoded no field holding a control byte or both
 *               quotes (v0.10.0); the others in OTHER HEADERS' FAMILIES;
 *               KEYS AND QUOTES)
 *                                                              required
 *     options   { baud, latched, ftdi_latency_s, buttons }: baud 1 to
 *               10,000,000; latched (MMBT-S at switch S) for mmbts only;
 *               ftdi_latency_s 0.001 to 0.255 as measured; buttons
 *               { CODE: NAME }, at most 16, CODE 1 to 15 bytes, NAME 1
 *               to 31; an lsl role takes buttons only; the eye tracker
 *               and dpx options are in OTHER HEADERS' FAMILIES
 *     pulse_s   the rig's fixed pulse width, above 0, at most 10; not
 *               for lsl or an eye tracker
 *     latency   an output's write to edge: { n, p5_s, median_s, p95_s,
 *               max_s, date, sha256 }, all required, p5 <= median <= p95
 *               <= max
 *     bounds    an input's stamp minus event: { n, lo_s, hi_s, date,
 *               sha256 }, all required, lo <= hi
 *   display.onset_offset_s is desc.onset_offset_ns of ysp/screen.h, -1 to
 *   1 s, required; display.latency (v0.4.0) is the photodiode run it came
 *   from, light minus flip onset, in a role latency's shape.
 *   sha256 names the loopback's own result file, kept beside the profile
 *   in loopback/<sha256>.txt (yrig_store_loopback() puts it there), 64
 *   lowercase hex digits. display.calibration.file is a plain file name in
 *   the rig folder (a .yspcal), no separator, not starting with '.'.
 *   KEYS AND QUOTES (v0.10.1). The load and yrig_bind() take the same
 *   keys, by family. No key holds a raw control byte or invalid UTF-8:
 *   the reader refuses them in every string. An lsl key's fields, %XX decoded, hold no
 *   control byte and not both quotes, because ysp/net.h puts them in an
 *   XPath predicate. A key of a ysp/box.h family may hold ' and %27:
 *   ysp/device.h decodes %XX and compares the fields with a listed
 *   port's, or opens a "port:" name as it is, and puts no key in a query
 *   or a command line; ydev_port_key() writes a ' as it is. A dpx key's
 *   serial and a webcam key's camera name may hold them too: each is
 *   compared as text, with no decoding (DPxGetSerialNumber(),
 *   SDL_GetCameraName()). An eyelink, pupil_neon, pupil_core or mouse key
 *   holds no ' and no %: the grammar of OTHER HEADERS' FAMILIES has
 *   neither.
 *
 *   CANONICAL FORM. yrig_write() gives the bytes: ysp/json.h's
 *   YJS_WRITE_PRETTY (keys in bytewise order, two spaces, LF) and one
 *   final LF; seconds as exact decimals of the nanoseconds with no
 *   trailing zeros (0.000577, 2); millimeters as the shortest decimal that
 *   reads back as the same double (570, 518.4); a default is left out
 *   (options with no option, latched false, an unset pulse, an empty
 *   button map, no view, no signals, device "any", an unset late_s, a
 *   per_count of equal lanes as one number). The profile's hash,
 *   yrig_hash(), is the SHA-256 of these bytes, so it does not change with
 *   the whitespace or number spelling of a hand edit. A profile without
 *   view has the bytes, and so the hash, that v0.4.0 gave it; adding or
 *   changing view changes the hash, as it changes every size in degrees.
 *   A profile without signals has the bytes that v0.5.2 gave it, and a
 *   profile with no eyelink, pupil_neon, pupil_core or dpx role the bytes
 *   that v0.6.0 gave it, and one with no mouse or webcam role the bytes
 *   that v0.7.0 gave it. edf true is the default and is left out, so a
 *   profile without "edf": false has the bytes that v0.8.0 gave it. A
 *   profile with no eye signal has the bytes that v0.11.1 gave it. A
 *   profile without audio and monitor has the bytes, and so the hash,
 *   that v0.12.0 gave it.
 *
 *   ---------------------------------------------------------------------
 *   OTHER HEADERS' FAMILIES (v0.7.0)
 *   ---------------------------------------------------------------------
 *   An eye tracker of ysp/eye.h or a VPixx device of ysp/dpx.h is a role
 *   as a serial box is, with the family that names the backend. This
 *   header includes neither: it reads, checks and writes the role, and
 *   fills that header's desc when the caller includes it (GLUE).
 *     eyelink     key "eyelink:<IPv4>": the EyeLink Host PC's address,
 *                 desc.address (SR Research's default is 100.1.1.1),
 *                 dotted, four parts 0 to 255 with no leading zero: the
 *                 only form set_eyelink_address() parses
 *     pupil_neon  key "pupil_neon:<host>:<port>[/<serial>]": the Neon
 *                 Companion phone's address and its API port (8080);
 *                 no IPv6, as ysp/eye.h writes the host bare into its
 *                 HTTP Host header and RTSP URL. <serial>, optional, is
 *                 the module serial yeye_info.serial reports, 1 to 63 of
 *                 A-Z a-z 0-9 . - _ (yeye_desc.serial: another unit at
 *                 the address ends FAILED)
 *     pupil_core  key "pupil_core:<host>:<port>": Pupil Capture's host
 *                 and Pupil Remote's port (50020)
 *     mouse       key "mouse:" (v0.8.0): ysp/eye.h's mouse emulation,
 *                 for a rig with no tracker (a desk); it names no device
 *     webcam      key "webcam:" or "webcam:<camera name>" (v0.8.0): the
 *                 camera the program opens and feeds to ysp/eye.h's
 *                 webcam backend, by SDL_GetCameraName()'s name (a
 *                 camera's index can change between boots); "" is the
 *                 first camera the program finds. The name is 0 to 127
 *                 bytes with no control character and may hold ':' and
 *                 '/'. In yrig_role.eye.camera after a load or a bind
 *     dpx         key "dpx:" (the system libdpx finds) or "dpx:<serial>"
 *                 (its I/O device's serial), ysp/dpx.h's MATCH KEYS, at
 *                 most 79 bytes
 *   <host> is a name or an IPv4 address of A-Z a-z 0-9 . - _, or, for
 *   pupil_core, an IPv6 address in brackets ("[2001:db8::1]"), 1 to 63
 *   bytes without the brackets. A link-local IPv6 address needs a zone
 *   ("%eth0"), which the key does not take. <port> is 1 to 65535 with no
 *   leading zero. The parts are in yrig_role.eye (host, port, serial)
 *   after a load or a bind. The address is the match key; a Neon key's
 *   serial also names the unit, because a phone's address can move to
 *   another phone. EyeLink and Pupil Capture report no serial
 *   (yeye_info.serial ""), so their keys take none.
 *   Options: an eye tracker has no serial options, no pulse_s and no
 *   buttons; dpx has no serial options. Each option below is refused on
 *   another family:
 *     clock         eyelink: "bracket" (the default) or "sdk", the map
 *                   that stamps samples (desc.clock), as this rig's
 *                   loopback chose it (docs/eye.md)
 *     max_width_s   an eye tracker: the widest BRACKET pair the fit takes
 *                   on this rig's network (desc.max_width_ns), above 0,
 *                   at most 1; unset, the backend's
 *     tcp           pupil_neon: RTP over the RTSP connection, for a
 *                   network that blocks UDP (desc.neon_tcp)
 *     edf           eyelink (v0.9.0): false when the program must not
 *                   open a data file (an EDF) on the Host PC, as for a
 *                   tracker that another program records with and whose
 *                   file that program manages; true or unset, it may
 *                   open one. Not a desc field: ysp/eye.h opens a file
 *                   only at yeye_file_open(), so the program reads
 *                   yrig_role.eye.edf_off (GLUE)
 *     commands      eyelink, pupil_core (v0.11.0): a list of 1 to 16
 *                   commands that ysp/eye.h sends at every connect, in
 *                   the list's order (desc.commands; docs/eye.md,
 *                   "Connect commands"). Each is 1 to 240 bytes with no
 *                   control character, in the tracker's own language
 *                   (an EyeLink command such as "calibration_type =
 *                   HV9"); at most 1023 bytes with a newline between
 *                   each two.
 *                   yrig_bind() to another family clears it
 *     restore       eyelink (v0.11.0): a list of 1 to 16 variable names,
 *                   each 1 to 63 of A-Z a-z 0-9 _, that ysp/eye.h reads
 *                   at the first connect and writes back at yeye_close()
 *                   (desc.eyelink_restore; docs/eye.md, "Save and
 *                   restore"); at most 511 bytes with a newline between
 *                   each two
 *     model         dpx: the I/O device ydpx_identity() must report:
 *                   "DATAPixx", "DATAPixx2", "DATAPixx3", "VIEWPixx" or
 *                   "PROPixx controller"; unset, any
 *     din           dpx: { box, sync, active_low }, all required, each 0
 *                   to 65535 (DIN 15:0), box and sync apart: the wiring
 *                   (desc.din_custom and its masks); unset, ysp/dpx.h's
 *                   RESPONSEPixx default. box 0 and sync 0 is a role
 *                   with no DIN input (DOUT only)
 *     debounce      dpx: the device's 30 ms DIN debounce
 *     pixel_mode    dpx: "off" (the default), "rgb", "gb" or "b": which
 *                   video lines drive DOUT (ydpx_pixel_mode())
 *     rear, ceiling dpx: the PROPixx's mounting (ydpx_ppx_orient())
 *     buttons       dpx: CODE is the DIN bit + 1, as the event's control,
 *                   "1" to "16"
 *     camera_size   webcam: [w, h], 16 to 8192 px each: the camera mode
 *                   the program opens and the rig's loopback measured;
 *                   yeye_cam_desc.max_w and max_h
 *     threads       webcam: ONNX Runtime's threads per model, 1 to 64
 *                   (yeye_cam_desc.threads)
 *     workers       webcam: 1 or 2 (yeye_cam_desc.workers)
 *     cpus          webcam: the CPUs of its workers and the runtime's
 *                   pools, a list of 1 or more of 0 to 1023, each once,
 *                   written in ascending order (yeye_cam_desc.cpus;
 *                   Linux only, ysp/eye.h ignores it elsewhere)
 *   The machine's cores decide threads, workers and cpus (one thread a
 *   model took 46 ms a frame on an i5-14500 P-core, over a 30 fps
 *   camera's 33 ms: docs/eye.md), so they are the rig's. The program
 *   keeps the webcam's model folder (the model is part of the method,
 *   and the same files must run on every rig; $YSP_EYE_CAM_MODELS names
 *   them, and their SHA-256 go to the log), the runtime (code, as the
 *   vendor libraries below), the calibration's timing, lambda, max_rows
 *   and image_mode (the method). The mouse has no options: its knobs
 *   (noise, offset, dropout, latency, drift, rate, seed) make a
 *   simulation, which is the program's, and its ppd is yrig_ppd() of a
 *   profile with view. mouse and webcam take no pulse_s and no latency
 *   (the mouse's clock is its own; the webcam's is ysp_rt, so a mark's
 *   latency is 0); a mouse takes no bounds either: no loopback measures
 *   an emulation. A webcam's bounds are a sample's t minus the light
 *   change the camera saw.
 *   pulse_s of a dpx role is desc.trigger_width_ns, 100 ns to
 *   4.294967295 s (ydpx_out_pulse()'s range; ydpx_open() refuses another
 *   from ysp/dpx.h v0.2.0). A bind to dpx from another family drops the
 *   buttons and a pulse outside that range. latency and bounds
 *   keep their shapes and loopback files: an eye tracker's latency is a
 *   mark's (the tracker's time of a yeye_mark() minus its t_ns), its
 *   bounds a sample's t minus the light change the camera saw; a dpx
 *   role's latency is a DOUT output's write to edge, its bounds a DIN
 *   event's t minus the TTL edge (docs/devices_spec.md 12). No device run
 *   has made one yet. What stays the experiment's: calibration targets,
 *   screen_w and screen_h, gaze events, the stream, desc.map, the
 *   sequencer program, the video mode and the CLUT (the display's
 *   calibration has the CLUT). A path to the vendor library is not in the
 *   profile: YSP_EYELINK_PATH and YSP_DPX_PATH name one, so a profile never
 *   makes a program load code.
 *
 *   ---------------------------------------------------------------------
 *   VIEWING GEOMETRY
 *   ---------------------------------------------------------------------
 *   view says what a degree of visual angle is on this rig: distance_mm
 *   from the eye to the screen's center (the chin rest), width_mm the
 *   width of the lit image on the screen, and width_px the pixels across
 *   it (the mode it was measured in), each from a tape or a ruler. Each mm
 *   value is above 0 and at most 100000; width_px is 1 to 100000.
 *   yrig_ppd() gives the pixels per degree at the center, width_px /
 *   width_mm * distance_mm * tan(1 deg), the scale ysp/gfx.h's YGFX_DEG
 *   uses. For ysp/gfx.h's ygfx_view of a drawable w pixels wide:
 *       view.distance_mm = p.view.distance_mm;
 *       view.width_mm    = w * p.view.width_mm / p.view.width_px;
 *   which holds for a window too, because the pitch, width_mm / width_px,
 *   does not change with the window. A full-screen mode of another width
 *   scales the image: measure again in that mode. The geometry is the
 *   rig's, never a pack's (docs/experiment_format.md, D4).
 *
 *   ---------------------------------------------------------------------
 *   SIGNALS
 *   ---------------------------------------------------------------------
 *   signals says which device feeds each signal role of a version 2
 *   definition (docs/experiment_format.md 3.5), in which units, at which
 *   scale: the rig's part of an adapter (docs/devices_spec.md 11.2, "The
 *   signal block"; gap G18). A raw_mouse signal is not a ysp/device.h
 *   role: a raw mouse comes through ysp/screen.h's desc.raw_mice and has
 *   no match key. An eye signal reads a role of roles (v0.12.0).
 *     adapter    "raw_mouse", a raw mouse's counts, integrated; "eye", an
 *                eye tracker role's gaze (v0.12.0)             required
 *     units      the adapter's: "display_px", "display_cm",
 *                "display_deg", "workspace_cm", "device"; for eye,
 *                "display_px" or "device" only                  required
 *     per_count  raw_mouse only: the scale per count in units: a number
 *                for both lanes, or [x, y]; each not 0, magnitude at most
 *                1e6; a negative y turns y up                   required
 *     bounds     raw_mouse only: { lo: [x, y], hi: [x, y] } in units, lo
 *                below hi in each lane, each magnitude at most 1e9: the
 *                integrator's bounds
 *     device     raw_mouse only: "any", every raw mouse's counts (the
 *                default); "click", the mouse of a click at the start
 *     role       eye only: the role of roles that gives the gaze; its
 *                family is eyelink, pupil_neon, pupil_core, mouse or
 *                webcam                                         required
 *     eye        eye only: "left", "right", or "both" (the mean of the
 *                eyes a sample has)                             required
 *     late_s     the longest time after its stamp that a report of this
 *                device reaches the program, measured on this rig, 0 to
 *                1; unset, the program's default
 *   A raw_mouse signal with device "any" must be the only raw_mouse
 *   signal: it takes every mouse's counts, a bound one's too. An eye
 *   signal has no scale: display_px is the tracker's screen coordinates
 *   set to the display's mode (ysp/eye.h's desc.screen_w and screen_h),
 *   which EyeLink, the mouse emulation and the webcam give
 *   (yeye_info.units YEYE_UNITS_SCREEN_PX; the player opens no webcam
 *   yet); Pupil gaze is in the scene camera's units, so its signal
 *   states "device". yrig_eye_name() names YRIG_EYE_*. yrig_remove()
 *   refuses a role that an eye signal
 *   reads, and yrig_bind() refuses to bind it to a family that is not an
 *   eye tracker (YRIG_ERR_FORMAT); remove or change the signal first.
 *   yrig_units_factor() gives the factor from one unit to another: 1 for
 *   the same units; for two display units, through view (width_px /
 *   width_mm pixels per mm, yrig_ppd() per degree); else 0, which the
 *   program refuses. The program checks a definition's roles against the
 *   signals, lowers each adapter and binds a "click" mouse; this header
 *   reads, checks and writes the block only.
 *
 *   ---------------------------------------------------------------------
 *   OUTPUTS (v0.13.0)
 *   ---------------------------------------------------------------------
 *   audio and monitor say which sound device and which display the
 *   program opens on this rig. Without them a program takes the OS's
 *   default for each, which can change with a cable, a driver update or
 *   a desktop setting, with no error.
 *     audio.device    what ysp/audio.h's desc.device takes: a device's id,
 *                     or a part of its name that only one device has
 *                     (yau_list_devices(); the describe line's device=
 *                     and id=). 1 to 255 bytes, no control character. An
 *                     ALSA id (":1,0") is a card number, which can change
 *                     between boots when a USB card is plugged in; a part
 *                     of the name does not.
 *     monitor.name    a display's name as ysp/screen.h's yscr_displays()
 *                     gives it (yscr_display_info.name), 1 to 63 bytes, no
 *                     control character
 *     monitor.bounds  [x, y, w, h]: its desktop bounds in pixels, as
 *                     yscr_display_info's; x and y -1,000,000 to
 *                     1,000,000, w and h 1 to 1,000,000
 *   monitor holds name and bounds, not an id, because SDL numbers the
 *   displays again at each start. Every field the profile gives must match
 *   the display, and exactly one display must match: the program refuses
 *   none or several, and lists the displays. A name alone survives a
 *   change of the arrangement when the monitors are of different models;
 *   bounds alone tell two monitors of the same model apart on one desktop
 *   or X screen. On X11 with several X screens, a match on each screen
 *   gives the one on $DISPLAY's (yscr_find_display()). This header
 *   reads, checks and writes both, and opens nothing: the program gives
 *   audio.device to yau_desc.device and finds the monitor with ysp/screen.h's
 *   yscr_find_display() (ysp/screen.h v0.23.0). yrig_set_audio() and
 *   yrig_set_monitor() change them with the load's checks.
 *
 *   ---------------------------------------------------------------------
 *   LOOPBACK FILES
 *   ---------------------------------------------------------------------
 *   Text, "name value" lines, durations in seconds read exactly to the ns;
 *   other lines (comments, samples_s, the tool's notes) are in the hash, not
 *   read. One "format" line says which file it is:
 *     ysp-out-latency 1    n p5_s median_s p95_s max_s date
 *                          (examples/device/out_latency.c; role latency)
 *     ysp-in-bounds 1      n lo_s hi_s date
 *                          (examples/rigfile/bounds.c; role bounds)
 *     ysp-display-onset 1  n p5_s median_s p95_s max_s date onset_offset_s
 *                          (examples/rigfile/onset.c; display.latency)
 *   yrig_read_loopback() reads any of them and returns which.
 *
 *   ---------------------------------------------------------------------
 *   WHERE IT LIVES
 *   ---------------------------------------------------------------------
 *   yrig_dir(): yrt_user_dir(YRT_DIR_CONFIG, "rig"), so %APPDATA%\ysp\rig
 *   on Windows and $XDG_CONFIG_HOME/ysp/rig or ~/.config/ysp/rig on Linux.
 *   On POSIX that function refuses a folder that all users can write or
 *   another user owns, so a planted profile cannot bind a role to another
 *   device or state a false latency: yrig_load() and yrig_save() then fail
 *   with YRIG_ERR_FOLDER and use no other folder. profile.json is the
 *   default profile; a machine with two rigs keeps <NAME>.json beside it
 *   (NAME is 1 to 63 of A-Z a-z 0-9 _ -), the player's --rig NAME.
 *   yrig_save() makes the folder (0700 on POSIX) and writes through a
 *   temporary file that it renames, so a reader never sees half a file.
 *   On POSIX the temporary file goes to the disk before the rename and the
 *   folder after it, so a power cut after yrig_save() returned keeps the
 *   new profile: fcntl(F_FULLFSYNC) on macOS, where fsync() leaves them in
 *   the drive's write cache, and fsync() elsewhere or on a macOS volume
 *   that refuses F_FULLFSYNC.
 *
 *   ---------------------------------------------------------------------
 *   CHECKS AT LOAD
 *   ---------------------------------------------------------------------
 *   With a folder (yrig_load(), yrig_load_file(), or yrig_parse() with a
 *   dir), each latency and bounds file and the calibration file is read
 *   and hashed: check is YRIG_CHECK_OK, MISSING, CHANGED (another hash), or
 *   DIFFERS (the hash is right, but the profile's summary is not the
 *   file's, or the file is another kind: a file with a LOOPBACK FILES
 *   format line is compared field by field, and display.onset_offset_s
 *   with the file's onset_offset_s; a file without one is checked by its
 *   hash only). Every check that is not OK adds a line to
 *   notes, and yrig_source() gives that role YIN_TIER_UNKNOWN: the numbers
 *   stay in the struct for the log, never for a tier. Without a folder
 *   every check is YRIG_CHECK_NOT_RUN. A file that fails its check is not
 *   a load error: the rig can still run, with the tier it can prove.
 *   TIER. yrig_source() gives YIN_TIER_1 and the bounds (lo_ns, hi_ns)
 *   only for a role whose bounds' check is OK and whose family maps a
 *   device clock (an input family: xid, line, photo; lsl, whose sender's
 *   clock ysp/net.h maps; eyelink, pupil_neon, pupil_core and dpx, whose
 *   device clocks ysp/eye.h and ysp/dpx.h map by BRACKET fits), as
 *   ysp/input.h defines tier 1; else the device's own source with
 *   YIN_TIER_UNKNOWN. Not webcam: its t is SDL's capture stamp moved by
 *   one offset, not a fit (docs/eye.md, "Webcam: decisions"). A mouse
 *   role keeps its source's YIN_TIER_SIM (yeye_source()), which says
 *   that no eye was measured. yrig_source_role() is the same rule by role name,
 *   for an instance of another header (an LSL inlet's
 *   ynet_inlet_source(), yeye_source(), ydpx_source()). An eye tracker's
 *   bounds hold for the clock option they were measured with: measure
 *   again after a change.
 *
 *   ---------------------------------------------------------------------
 *   BINDING
 *   ---------------------------------------------------------------------
 *   yrig_desc() fills role, family, key, baud, latched and (when the rig
 *   fixes it) pulse_ns of a ydev_desc; desc.role and desc.key point into
 *   the profile. yrig_open_device() copies a base desc (sink, ring, roles,
 *   transport, ...), fills it the same way and opens the instance with
 *   ydev_open(), which copies the role and the key: the profile need not
 *   outlive the instance. It returns false with the message in
 *   ydev_error(dev), also when the profile refuses the role before the
 *   device opens; ydev_close(dev) is safe after it either way. Both
 *   refuse an lsl role (YRIG_ERR_FORMAT, the message names ysp/net.h):
 *   give its key to a ysp/net.h inlet or outlet instead (yrig_find(p,
 *   role)->key). They refuse an eye tracker and a dpx role the same way,
 *   naming ysp/eye.h or ysp/dpx.h: open those with GLUE. yrig_init() is
 *   an init (no file, no close); yrig_load*() and yrig_save*() write
 *   their message into the caller's err buffer, which may be NULL.
 *   yrig_bind() sets a role's family and key (a binder by activity, the
 *   designer's Run view; YRIG_ERR_ARG for a key the load refuses, KEYS
 *   AND QUOTES), clears its latency and bounds, which belonged to
 *   the old device, and clears the options the new family refuses;
 *   yrig_save() writes it. yrig_set_option(p, role, name, value, err,
 *   cap) sets one option of a role (the options above and in OTHER
 *   HEADERS' FAMILIES): value is JSON text, a bare word is a string
 *   ("sdk"), null removes the option. It puts the role through the
 *   reader, so a refused value gets the load's message (no line and
 *   column) and changes nothing; it returns YRIG_ERR_MISSING for no such
 *   role, YRIG_ERR_ARG for a name not 1 to 31 of A-Z a-z 0-9 _ -, and
 *   YRIG_ERR_FORMAT for a refused value, a name the role's family does
 *   not have (a null too), and a value larger than YRIG_MAX_BYTES or
 *   too large for the check to parse (the message names the field). yrig_family_name() and
 *   yrig_family_id() map a family between its number and its name, for
 *   every family above.
 *
 *   ---------------------------------------------------------------------
 *   GLUE (v0.7.0)
 *   ---------------------------------------------------------------------
 *   Include ysp/eye.h or ysp/dpx.h before this header, or this header
 *   again after them, and these static inline functions are defined:
 *     yrig_eye_desc(p, role, &d, err, cap)   fills a yeye_desc's backend,
 *         address, port, role, clock, max_width_ns (when set), neon_tcp
 *         and serial (a Neon key's, else NULL: ysp/eye.h checks it at
 *         every connect and ends FAILED on another unit); address, role
 *         and serial point into p (yeye_open() copies them). It parses
 *         r->key again (yrig_eye_key()) and refuses a key that is bad or
 *         no longer matches r->eye: change a key with yrig_bind(). For
 *         mouse and webcam the address is NULL and the port 0;
 *         desc.mouse and desc.cam stay the caller's. An eyelink role's
 *         edf option has no desc field: a program that opens the
 *         tracker's file reads r->eye.edf_off and opens none when it
 *         is true (v0.9.0). commands and restore (v0.11.0) point into
 *         p (desc.commands, desc.eyelink_restore), NULL when the role
 *         does not state them; with ysp/eye.h before v0.8.0 a role that
 *         states one is refused
 *     yrig_eye_cam_desc(p, role, &c, err, cap)   a webcam role only
 *         (v0.8.0): fills a yeye_cam_desc's max_w and max_h, threads,
 *         workers and cpus when the role states them, and ppd from
 *         yrig_ppd() when the profile has view; the caller sets
 *         d.cam = &c. The camera to open is r->eye.camera, at
 *         camera_size
 *     yrig_dpx_desc(p, role, &d, err, cap)   fills a ydpx_desc's role,
 *         key, din_custom and its masks (when din is set), debounce and
 *         trigger_width_ns (when pulse_s is set); role and key point
 *         into p (ydpx_open() copies them). A pulse_ns set in memory
 *         outside the load's range is refused, d unchanged
 *     yrig_dpx_setup(p, role, dev, err, cap) after ydpx_open(), on the
 *         thread that opened: refuses a device whose model is not the
 *         role's model, then sets pixel_mode and the PROPixx's
 *         orientation, "off" and false too, because the device keeps
 *         them across programs (no PROPixx: front and floor are
 *         skipped, rear or ceiling refused). ydpx_open() has already
 *         written the DIN log, the DOUT table and the debounce when the
 *         model check runs: with a "dpx:" key a wrong device gets them
 *         before the refusal. A refused value is
 *         YRIG_ERR_FORMAT with a message that names the option and gives
 *         ysp/dpx.h's reason
 *   Each returns YRIG_OK, or YRIG_ERR_MISSING (no such role) or
 *   YRIG_ERR_FORMAT (unbound, another family, or refused) with the
 *   message in err; every other desc field stays the caller's (device,
 *   sink, ring, stream, lib, screen_w, ...).
 *
 *   ---------------------------------------------------------------------
 *   CHANGELOG
 *   ---------------------------------------------------------------------
 *   v0.13.0 - OUTPUTS: the top-level keys audio ({ device }) and monitor
 *          ({ name, bounds }), the sound device and the display that the
 *          program opens; yrig_set_audio() and yrig_set_monitor().
 *          yrig_profile grows at its end (audio, monitor): 113,824
 *          bytes, was 113,480 (GCC 12, x86-64). A profile without them
 *          writes and hashes as in v0.12.0; a v0.12.0 reader refuses
 *          them (an unknown key).
 *   v0.12.0 - The signal adapter "eye" (SIGNALS): a gaze signal role read
 *          from an eye tracker role of roles, with role and eye
 *          ("left", "right", "both") and units display_px or device; no
 *          per_count, bounds or device. YRIG_ADAPTER_EYE, YRIG_EYE_*,
 *          yrig_eye_name(). yrig_signal grows at its end (role[32],
 *          eye): yrig_profile is 113,480 bytes, was 112,840 (GCC 12,
 *          x86-64). yrig_remove() refuses a role an eye signal reads;
 *          yrig_bind() refuses to bind it to a family that is not an eye
 *          tracker. A profile with no eye signal keeps its bytes and its
 *          hash.
 *   v0.11.1 - yrig_eye_desc() sets ysp/eye.h v0.8.0's desc.eyelink_restore
 *          (v0.7.0's name is gone), so the lists need ysp/eye.h v0.8.0;
 *          with an older eye.h a role that states one is refused, as
 *          before v0.7.0. The option keeps its name, restore: it is on
 *          an eyelink role. No layout or format change.
 *   v0.11.0 - The options commands (eyelink, pupil_core) and restore
 *          (eyelink): lists of strings that yrig_eye_desc() gives to
 *          ysp/eye.h v0.7.0's desc.commands and desc.restore. The load
 *          refuses what yeye_open() would (count, length, characters).
 *          yrig_eye grows at its end (commands[1024], restore[512]):
 *          yrig_profile is 112,840 bytes, was 63,688 (GCC 12, x86-64).
 *          yrig_bind() to another family clears commands, and to a
 *          family other than eyelink clears restore. A profile without
 *          these options writes and hashes as in v0.10.1; a v0.10.1
 *          reader refuses them (an unknown key).
 *   v0.10.1 - yrig_bind() takes a ' in a key of a ysp/box.h family, dpx
 *          or webcam, as the load does. v0.10.0 refused it, so a profile
 *          that loaded did not bind again, and a device whose serial
 *          number holds a ' (ydev_port_key() writes it as it is) did not
 *          bind. yrig_bind() refuses a raw control byte and invalid UTF-8
 *          in any key, as the load does: v0.10.0 took a control byte in
 *          a box or dpx key and invalid UTF-8 in any key, and the profile
 *          it wrote did not load. The load takes the keys it took
 *          (KEYS AND QUOTES). yrig_bind() of a role with max_width_s to
 *          mouse or webcam clears it, as for the other families that
 *          refuse it: v0.8.0 to v0.10.0 kept it, and the profile written
 *          did not load.
 *   v0.10.0 - An lsl key follows ysp/net.h 0.4.0's rule (MATCH KEYS,
 *          escapes): %XX decoded, no field may hold a control byte or
 *          both quotes (' and "). A field with one ' is taken: net.h puts
 *          it in double quotes. The load and yrig_bind() refused any '
 *          in the raw key, which missed %27 once net.h decodes it, and
 *          refused stream names that net.h now resolves. A profile with
 *          a ' in an lsl key loads here and not in v0.9.0; one with a
 *          decoded control byte or both quotes in a field loaded in
 *          v0.9.0 and does not here. Other families' keys: unchanged.
 *   v0.9.0 - The eyelink option edf: false says that the program opens
 *          no EDF on the Host PC (a tracker shared with a program that
 *          manages its own file). yrig_eye grows at its end (edf_off);
 *          yrig_bind() clears it at a bind to another family. A profile
 *          without "edf": false writes and hashes as in v0.8.0; a v0.8.0
 *          reader refuses the option (an unknown key).
 *   v0.8.0 - Families mouse and webcam, ysp/eye.h's mouse emulation and
 *          webcam backend: keys "mouse:" and "webcam:[<camera name>]",
 *          the webcam's options camera_size, threads, workers and cpus,
 *          refused on every other family; no pulse_s, no latency, and no
 *          bounds for the mouse. yrig_eye_desc() fills their backend;
 *          new yrig_eye_cam_desc() fills a yeye_cam_desc. Neither is
 *          tier 1; a mouse role keeps YIN_TIER_SIM. yrig_eye grows at its
 *          end (camera, cam_w, cam_h, threads, workers, cpus). The eye
 *          glue needs ysp/eye.h v0.4.0 (was v0.2.0). A profile without
 *          these families writes and hashes as in v0.7.0; a v0.7.0
 *          reader refuses them (an unknown family).
 *   v0.7.0 - Families eyelink, pupil_neon, pupil_core (ysp/eye.h) and dpx
 *          (ysp/dpx.h): their keys, options and refusals (OTHER HEADERS'
 *          FAMILIES), the tier rule counts their device clocks, GLUE
 *          fills their descs (yrig_eye_desc(), yrig_dpx_desc(),
 *          yrig_dpx_setup(); a Neon key's optional serial goes to
 *          yeye_desc.serial, ysp/eye.h v0.2.0).
 *          yrig_family_name(), yrig_family_id(), yrig_eye_key(),
 *          yrig_set_option().
 *          yrig_role grows (eye, dpx). A profile without these families
 *          writes and hashes as in v0.6.0; a v0.6.0 reader refuses them
 *          (an unknown family, an unknown option).
 *   v0.6.0 - signals: one adapter per signal role (SIGNALS; yrig_signal,
 *          yrig_find_signal(), yrig_add_signal(), yrig_remove_signal(),
 *          yrig_units_factor(), yrig_units_name(), yrig_adapter_name()).
 *          yrig_profile grows (n_signals, signal[]). A profile without
 *          signals writes and hashes as in v0.5.2; a v0.5.2 reader refuses
 *          signals (an unknown key). Gap G18 of docs/experiment_format.md,
 *          the profile's part.
 *   v0.5.2 - macOS: a save's temporary file gets fcntl(F_FULLFSYNC) before
 *          the rename, and fsync() only when the volume refuses it.
 *          fsync() alone left it in the drive's write cache, so a power
 *          cut after the rename could leave a profile that does not load.
 *          POSIX: the folder is synced after the rename (F_FULLFSYNC, then
 *          fsync(), on macOS), as ysp/dataset.h does, so a power cut after
 *          the save returned cannot bring the old profile back. No API
 *          change.
 *   v0.5.1 - Held files. yrig_save_file(), yrig_save() and
 *          yrig_store_loopback() try the rename 5 times, 10 ms apart, when
 *          another program has the file open (ERROR_ACCESS_DENIED,
 *          ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION), as
 *          ysp/dataset.h does: under ctest -j 4 a save failed in about 1
 *          run of 150 with ERROR_ACCESS_DENIED. The message names the step
 *          that failed and the OS error. Files open shared as in
 *          ysp/dataset.h, a reader denying no one: MSVC builds used
 *          _wfopen_s, which denied every other open, so a load failed
 *          while another program had the profile open. No API change.
 *   v0.5.0 - view: the viewing geometry (distance_mm, width_mm, width_px;
 *          yrig_view, VIEWING GEOMETRY) and yrig_ppd(). A profile without
 *          view writes and hashes as in v0.4.0; a v0.4.0 reader refuses
 *          view (an unknown key). Closes gap G2 of
 *          docs/experiment_format.md.
 *   v0.4.0 - display.latency: the photodiode run behind onset_offset_s,
 *          checked at load like a role's latency (yrig_display.latency).
 *          yrig_read_loopback() reads the three LOOPBACK FILES formats:
 *          the new "ysp-in-bounds 1" (examples/rigfile/bounds.c) and
 *          "ysp-display-onset 1" (examples/rigfile/onset.c) beside
 *          "ysp-out-latency 1"; yrig_loopback.offset_ns. Bounds files, like
 *          the display's file, are now compared with the profile's summary
 *          (DIFFERS), and a file of the wrong kind DIFFERS. Profiles of
 *          v0.3.0 load unchanged; a v0.3.0 reader refuses display.latency.
 *   v0.3.0 - The ysp conventions (README.md, Conventions); breaks the API.
 *          yrig_start(dev, p, role, base, err, cap) is
 *          bool yrig_open_device(dev, p, role, base): it opens a device,
 *          so its message is the device's, in ydev_error(dev), also for
 *          a role the profile refuses before the open. On ysp/device.h
 *          v0.3.0, which copies the key and the role: the profile need
 *          not outlive the instance any more. Nothing else changed.
 *   v0.2.0 - Family "lsl": a role bound to a Lab Streaming Layer stream
 *          (ysp/net.h), keyed "lsl:<name>:<type>:<source_id>:<hostname>",
 *          with no serial options and no pulse_s; YRIG_FAMILY_LSL;
 *          yrig_desc() and yrig_start() refuse it, naming ysp/net.h;
 *          yrig_source_role(), the tier rule by role name, for instances
 *          that are not ysp/device.h's. The file format is unchanged.
 *   v0.1.0 - first version: the "ysp-rig 1" format, load, check, write,
 *          hash, bind, store a loopback result.
 *
 *   STATUS: v0.12.0, 2026-12-16 (docs/device.md, "The eye adapter"):
 *   tests/adapt/rigfile_test.c on Linux (GCC 12): the block's load,
 *   refusals, write, hash, bind and remove rules. The player 0.19.0 reads
 *   it (docs/player.md, "Gaze roles on a rig"): --sim, and a real window
 *   on the mouse emulation; no tracker attached.
 *   STATUS: v0.11.0, 2026-12-16 (docs/device.md, "Connect commands
 *   and restore lists"): tests/adapt/rigfile_test.c and
 *   rigfile_eye_test.c on Linux (GCC 12): the lists' load, refusals,
 *   write, bind and set_option, and yrig_eye_desc() to yeye_open().
 *   STATUS: v0.10.1, 2026-12-16 (docs/device.md, "One key rule for the
 *   load and the bind"): tests/adapt/rigfile_test.c on Linux (GCC 12), as
 *   C, C++17 and under ASan and UBSan: each family's keys with ', %27 and
 *   none through the load and yrig_bind(); json_fuzz target 2 rebinds
 *   every role it loads (9,500,000 inputs, no report).
 *   STATUS: v0.10.0, 2026-12-16 (docs/device.md, "lsl keys with
 *   escapes"): tests/adapt/rigfile_test.c on Linux (GCC 12): the rule at
 *   the load and at yrig_bind(), refusals and keys taken.
 *   STATUS: v0.9.0, 2026-12-15 (docs/device.md, "The tracker's file"):
 *   tests/adapt/rigfile_test.c on Linux (GCC 12); the player 0.18.0
 *   reads the option (tests/player/devices_test.c). No tracker attached.
 *   STATUS: v0.8.0, 2026-12-14 (docs/device.md, "The mouse and the
 *   webcam"): tests/adapt/rigfile_test.c on Linux (GCC 12);
 *   tests/adapt/rigfile_eye_test.c opens a mouse role on ysp/eye.h and
 *   passes a webcam role's descs through yeye_open()'s checks. No camera
 *   was attached.
 *   STATUS: v0.7.0, 2026-12-13 (docs/device.md, "Eye trackers and VPixx
 *   devices"): tests/adapt/rigfile_test.c on Linux (GCC 12), the GLUE
 *   against ysp/dpx.h's fake libdpx; no tracker or VPixx device attached,
 *   and no player reads these families yet.
 *   STATUS: v0.6.0, 2026-11-16 (docs/device.md, "The signal adapters"):
 *   tests/adapt/rigfile_test.c on Linux (GCC 12), Release and ASan with
 *   UBSan. The player (0.13.0) reads them: docs/player.md, "Signal roles
 *   on a rig".
 *   STATUS: v0.5.2, 2026-11-04 (docs/device.md, "F_FULLFSYNC on
 *   macOS"): an Apple M2 Mac mini, macOS 27.0.1, Apple clang 21, APFS;
 *   tests/adapt/rigfile_test.c counts one F_FULLFSYNC on the file and one
 *   on the folder a save, and saves through fsync() on a volume that
 *   refuses it. Release, ASan and UBSan.
 *   No power cut was made.
 *   STATUS: v0.5.1, 2026-10-27 (docs/device.md, "A held profile"):
 *   tests/adapt/rigfile_test.c holds the profile without
 *   FILE_SHARE_DELETE during a save and lets go during another; 4 copies
 *   at a time, 1200 runs each with MSVC and MinGW-w64.
 *   STATUS: v0.5.0, 2026-10-21. docs/device.md ("The rig profile") has the
 *   how-to, the reference and the test counts.
 *
 *   ---------------------------------------------------------------------
 *   LICENSE: public domain / MIT-0, see end of file.
 */
#ifndef YSP_RIGFILE_H_INCLUDED
#define YSP_RIGFILE_H_INCLUDED

#define YRIG_VERSION_MAJOR 0
#define YRIG_VERSION_MINOR 13
#define YRIG_VERSION_PATCH 0
#define YRIG_VERSION_STRING "0.13.0"

#include "ysp/device.h"
#include "ysp/json.h"

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef YRIG_API
#define YRIG_API extern
#endif

#define YRIG_FORMAT      "ysp-rig 1"
#define YRIG_MAX_ROLES   YDEV_MAX_ROLES
#define YRIG_MAX_BUTTONS 16
#define YRIG_MAX_NOTES   16
#define YRIG_MAX_SIGNALS 16
#define YRIG_MAX_BYTES   ((size_t)1 << 20)

/* The family ids of the roles another header opens: no YBOX_ family, so
 * no ysp/box.h number can take them. "lsl", a Lab Streaming Layer stream
 * (ysp/net.h); "eyelink", "pupil_neon", "pupil_core", "mouse", "webcam",
 * an eye tracker (ysp/eye.h's backends, named as yeye_backend_name() names
 * them); "dpx", a VPixx device (ysp/dpx.h). mouse and webcam came after
 * dpx (v0.8.0), so the older numbers stay. */
#define YRIG_FAMILY_LSL         64
#define YRIG_FAMILY_EYELINK     65
#define YRIG_FAMILY_PUPIL_NEON  66
#define YRIG_FAMILY_PUPIL_CORE  67
#define YRIG_FAMILY_DPX         68
#define YRIG_FAMILY_MOUSE       69   /* v0.8.0: ysp/eye.h's mouse emulation */
#define YRIG_FAMILY_WEBCAM      70   /* v0.8.0: ysp/eye.h's webcam backend  */

/* An eye tracker's clock option: ysp/eye.h's YEYE_CLOCK_* numbers. */
#define YRIG_CLOCK_BRACKET 0
#define YRIG_CLOCK_SDK     1
/* A dpx role's pixel_mode: ysp/dpx.h's YDPX_PIXEL_* numbers. */
#define YRIG_PIXEL_OFF 0
#define YRIG_PIXEL_RGB 1
#define YRIG_PIXEL_GB  2
#define YRIG_PIXEL_B   3

/* Results */
#define YRIG_OK          0
#define YRIG_ERR_ARG    -1   /* a NULL or a bad name                        */
#define YRIG_ERR_IO     -2   /* a file could not be read or written         */
#define YRIG_ERR_FOLDER -3   /* no user folder, or one that others can write */
#define YRIG_ERR_JSON   -4   /* not strict JSON                             */
#define YRIG_ERR_FORMAT -5   /* JSON, but a field is wrong (the message names it) */
#define YRIG_ERR_MISSING -6  /* no profile file there                       */
#define YRIG_ERR_FULL   -7   /* YRIG_MAX_ROLES roles already                */

/* The check of a file the profile names (CHECKS AT LOAD) */
#define YRIG_CHECK_NONE    0   /* the profile names none                    */
#define YRIG_CHECK_OK      1
#define YRIG_CHECK_MISSING 2
#define YRIG_CHECK_CHANGED 3   /* another SHA-256                           */
#define YRIG_CHECK_DIFFERS 4   /* the summary is not the file's             */
#define YRIG_CHECK_NOT_RUN 5   /* parsed without a folder                   */

/* The kinds of loopback file (LOOPBACK FILES): yrig_read_loopback()'s
 * result. */
#define YRIG_FILE_OUT_LATENCY   1   /* "ysp-out-latency 1"                     */
#define YRIG_FILE_IN_BOUNDS     2   /* "ysp-in-bounds 1"                       */
#define YRIG_FILE_DISPLAY_ONSET 3   /* "ysp-display-onset 1"                   */

/* A signal's adapter, units and device (SIGNALS); 0 is none. */
#define YRIG_ADAPTER_RAW_MOUSE   1
#define YRIG_ADAPTER_EYE         2   /* v0.12.0: an eye tracker role's gaze */
#define YRIG_UNITS_DISPLAY_PX    1
#define YRIG_UNITS_DISPLAY_CM    2
#define YRIG_UNITS_DISPLAY_DEG   3
#define YRIG_UNITS_WORKSPACE_CM  4
#define YRIG_UNITS_DEVICE        5
#define YRIG_DEVICE_ANY          0
#define YRIG_DEVICE_CLICK        1
/* An eye signal's eye (v0.12.0): ysp/input.h's YIN_EYE_* code plus 1, so
 * 0 stays "none" as for the other ids. */
#define YRIG_EYE_LEFT            1
#define YRIG_EYE_RIGHT           2
#define YRIG_EYE_BOTH            3

/* A loopback's summary: latency (an output, the display) uses n, p5,
 * median, p95, max; bounds (an input) uses n, lo, hi. */
typedef struct yrig_loopback {
    bool     set;
    int32_t  n;
    int64_t  p5_ns, median_ns, p95_ns, max_ns;
    int64_t  lo_ns, hi_ns;
    int64_t  offset_ns;          /* a display onset file's onset_offset_s;
                                  * not in the profile's JSON               */
    char     date[24];
    char     sha256[65];
    int      check;              /* YRIG_CHECK_*                              */
} yrig_loopback;

typedef struct yrig_button {
    char code[16];
    char name[32];
} yrig_button;

/* An eye tracker's part of a role (v0.7.0, OTHER HEADERS' FAMILIES). */
typedef struct yrig_eye {
    char     host[64];           /* from the key, without brackets; "" for
                                  * mouse and webcam                         */
    int32_t  port;               /* from the key; 0 for eyelink, mouse, webcam */
    char     serial[64];         /* from the key; "" = any unit (pupil_neon)  */
    int      clock;              /* YRIG_CLOCK_*: eyelink                     */
    int64_t  max_width_ns;       /* -1 = the backend's                        */
    bool     tcp;                /* pupil_neon                                */
    /* v0.8.0, webcam only; 0 and "" elsewhere and when not stated */
    char     camera[128];        /* from the key: the camera's name; "" = the
                                  * first camera the program finds           */
    int32_t  cam_w, cam_h;       /* options.camera_size, px                   */
    int32_t  threads;            /* options.threads                           */
    int32_t  workers;            /* options.workers                           */
    uint64_t cpus[16];           /* options.cpus: CPU c at bit c % 64 of
                                  * cpus[c / 64], as yeye_cam_desc.cpus      */
    /* v0.9.0, eyelink only; false elsewhere. Zero is the default, so a
     * role made by memset opens a file as an unset option does */
    bool     edf_off;            /* options.edf false: no file on the Host PC */
    /* v0.11.0: the lists as yeye_desc.commands and .eyelink_restore take
     * them, one line each, joined by '\n'; "" = the option is not stated */
    char     commands[1024];     /* options.commands: eyelink, pupil_core     */
    char     restore[512];       /* options.restore: eyelink                  */
} yrig_eye;

/* A VPixx device's part of a role (v0.7.0). */
typedef struct yrig_dpx {
    char     model[24];          /* ydpx_model_name() of the I/O device; "" = any */
    bool     din_set;            /* the three masks hold                      */
    uint32_t box_bits, sync_bits, active_low;
    bool     debounce;
    int      pixel_mode;         /* YRIG_PIXEL_*                              */
    bool     rear, ceiling;
} yrig_dpx;

typedef struct yrig_role {
    char          name[32];
    char          family[16];    /* ybox_family_name(), or yrig_family_name() */
    int           family_id;     /* YBOX_*, or YRIG_FAMILY_*                 */
    char          key[160];
    uint32_t      baud;          /* 0 = the family's                         */
    bool          latched;
    int64_t       ftdi_latency_ns;   /* -1 = not stated                       */
    int64_t       pulse_ns;      /* -1 = not fixed by the rig                */
    int           n_buttons;
    yrig_button   buttons[YRIG_MAX_BUTTONS];
    yrig_loopback latency;       /* an output: write to edge                 */
    yrig_loopback bounds;        /* an input: stamp minus event              */
    yrig_eye      eye;           /* eyelink, pupil_neon, pupil_core (v0.7.0),
                                  * mouse, webcam (v0.8.0)                   */
    yrig_dpx      dpx;           /* dpx (v0.7.0)                             */
} yrig_role;

typedef struct yrig_display {
    bool     set;
    int64_t  onset_offset_ns;
    yrig_loopback latency;       /* the photodiode run (v0.4.0)              */
    char     calibration[64];    /* a file in the rig folder; "" = none      */
    char     calibration_sha256[65];
    int      check;              /* the calibration file's                   */
} yrig_display;

/* The viewing geometry (v0.5.0): what degrees of visual angle are on this
 * rig. width_px is the pixel count across width_mm, so the pixel pitch
 * holds for a window as for the full screen. */
typedef struct yrig_view {
    bool     set;
    double   distance_mm;        /* eye to screen, at the screen's center     */
    double   width_mm;           /* the image's width on the screen           */
    int32_t  width_px;           /* the pixels across width_mm                */
} yrig_view;

/* One signal role's adapter (v0.6.0, SIGNALS). */
typedef struct yrig_signal {
    char     name[32];
    int      adapter;            /* YRIG_ADAPTER_*                            */
    int      units;              /* YRIG_UNITS_*                              */
    int      device;             /* YRIG_DEVICE_ANY or YRIG_DEVICE_CLICK      */
    double   per_count[2];       /* x, y: units per count                     */
    bool     bounded;            /* lo and hi hold                            */
    double   lo[2], hi[2];
    int64_t  late_ns;            /* -1 = not stated: the program's default    */
    /* v0.12.0, adapter eye only; "" and 0 for raw_mouse */
    char     role[32];           /* the eye tracker's role in roles           */
    int      eye;                /* YRIG_EYE_*                                */
} yrig_signal;

/* The sound device the program plays to (v0.13.0, OUTPUTS): ysp/audio.h's
 * desc.device, an id or a part of a name only one device has. */
typedef struct yrig_audio {
    bool     set;
    char     device[256];
} yrig_audio;

/* The display the program opens (v0.13.0, OUTPUTS): every field given
 * must match one display of ysp/screen.h's list, and only one. */
typedef struct yrig_monitor {
    bool     set;
    char     name[64];           /* "" = not matched by name                  */
    bool     has_bounds;
    int32_t  x, y, w, h;         /* desktop pixels, as yscr_display_info's    */
} yrig_monitor;

typedef struct yrig_profile {
    char         rig[64];
    char         written[24];
    int          n_roles;
    yrig_role    role[YRIG_MAX_ROLES];
    yrig_display display;
    yrig_view    view;           /* v0.5.0                                    */
    int          n_signals;      /* v0.6.0                                    */
    yrig_signal  signal[YRIG_MAX_SIGNALS];
    char         dir[512];       /* the folder of loopback/; "" = none       */
    int          n_notes;
    char         notes[YRIG_MAX_NOTES][160];   /* what the checks found      */
    yrig_audio   audio;          /* v0.13.0, OUTPUTS                          */
    yrig_monitor monitor;        /* v0.13.0, OUTPUTS                          */
} yrig_profile;

YRIG_API const char* yrig_version(void);
YRIG_API const char* yrig_check_name(int check);
/* A family's name ("xid", ..., "lsl", "eyelink", "dpx", "webcam"), "" for an unknown
 * number; its number, 0 for an unknown name. */
YRIG_API const char* yrig_family_name(int family);
YRIG_API int         yrig_family_id(const char* name);
/* An eye tracker's key (OTHER HEADERS' FAMILIES): its host, without
 * brackets, port (0 for eyelink) and serial ("" for none); false for a
 * key the family refuses. mouse and webcam: host "" and port 0; a webcam
 * key's camera name is yrig_role.eye.camera. Each output may be NULL. */
YRIG_API bool        yrig_eye_key(int family, const char* key, char host[64], int32_t* port, char serial[64]);

/* --- files ------------------------------------------------------------------- */
/* The user's rig folder (WHERE IT LIVES); YRIG_ERR_FOLDER when refused. */
YRIG_API int  yrig_dir(char* out, size_t cap);
/* dir/profile.json (name NULL, "" or "profile") or dir/<name>.json. */
YRIG_API int  yrig_path(const char* dir, const char* name, char* out, size_t cap);
YRIG_API int  yrig_load(yrig_profile* p, const char* name, char* err, size_t cap);
/* A profile file anywhere; its loopback/ is beside it. */
YRIG_API int  yrig_load_file(yrig_profile* p, const char* path, char* err, size_t cap);
/* From text; dir is the folder for the checks, NULL for none. */
YRIG_API int  yrig_parse(yrig_profile* p, const char* text, size_t n, const char* dir, char* err, size_t cap);
/* Sets written to now, checks the profile, writes it (WHERE IT LIVES). */
YRIG_API int  yrig_save(yrig_profile* p, const char* name, char* err, size_t cap);
YRIG_API int  yrig_save_file(yrig_profile* p, const char* path, char* err, size_t cap);

/* --- the profile in memory ----------------------------------------------------- */
YRIG_API void yrig_init(yrig_profile* p, const char* rig);
/* The canonical bytes: their length, and the bytes with a NUL when they
 * fit in cap. 0 when the profile has a value the format cannot hold. */
YRIG_API size_t yrig_write(const yrig_profile* p, char* buf, size_t cap);
/* The SHA-256 of yrig_write()'s bytes, in hex. */
YRIG_API int  yrig_hash(const yrig_profile* p, char hex[65]);
YRIG_API yrig_role* yrig_find(const yrig_profile* p, const char* role);
/* The role, added with family and key empty when it is new. */
YRIG_API yrig_role* yrig_add(yrig_profile* p, const char* role);
YRIG_API bool yrig_remove(yrig_profile* p, const char* role);
/* Binds role to a device: family, key; clears its latency and bounds. */
YRIG_API int  yrig_bind(yrig_profile* p, const char* role, int family, const char* key);
/* Sets option name of role to value, JSON text ("sdk" may go unquoted;
 * null removes the option), with the reader's checks and messages; a
 * refused value changes nothing (v0.7.0). */
YRIG_API int  yrig_set_option(yrig_profile* p, const char* role, const char* name, const char* value, char* err, size_t cap);
/* Pixels per degree of visual angle at the screen's center, from view;
 * 0 when the profile has none (VIEWING GEOMETRY). */
YRIG_API double yrig_ppd(const yrig_profile* p);
/* Sets audio.device (OUTPUTS, v0.13.0) with the load's checks; NULL or ""
 * removes it. YRIG_ERR_ARG for a refused value, which changes nothing. */
YRIG_API int  yrig_set_audio(yrig_profile* p, const char* device, char* err, size_t cap);
/* Sets monitor (OUTPUTS, v0.13.0): name (NULL or "" for none) and bounds
 * (x, y, w, h, or NULL for none), with the load's checks; neither removes
 * it. YRIG_ERR_ARG for a refused value, which changes nothing. */
YRIG_API int  yrig_set_monitor(yrig_profile* p, const char* name, const int32_t* bounds, char* err, size_t cap);
/* Signals (SIGNALS). add: the signal, added with adapter and units 0
 * (which a write refuses until they are set), device any, per_count 1
 * and late_ns -1 when it is new; NULL for a bad name or a full table. */
YRIG_API yrig_signal* yrig_find_signal(const yrig_profile* p, const char* name);
YRIG_API yrig_signal* yrig_add_signal(yrig_profile* p, const char* name);
YRIG_API bool yrig_remove_signal(yrig_profile* p, const char* name);
/* The factor from units from to units to (YRIG_UNITS_*): 1 for the same
 * units, through view for two display units, else 0. */
YRIG_API double yrig_units_factor(const yrig_profile* p, int from, int to);
/* "display_px", ...; "raw_mouse", "eye"; "left", "right", "both"; "" for
 * 0 or an unknown id. */
YRIG_API const char* yrig_units_name(int units);
YRIG_API const char* yrig_adapter_name(int adapter);
YRIG_API const char* yrig_eye_name(int eye);

/* --- loopback files ------------------------------------------------------------ */
/* Writes data to dir/loopback/<sha256>.txt; sha_hex gets the name. */
YRIG_API int  yrig_store_loopback(const char* dir, const void* data, size_t n, char sha_hex[65], char* err, size_t cap);
/* The summary of an output latency file ("format ysp-out-latency 1"). */
YRIG_API int  yrig_read_latency(const char* text, size_t n, yrig_loopback* out, char* err, size_t cap);
/* The summary of a file of any LOOPBACK FILES format: its YRIG_FILE_*
 * kind, or a YRIG_ERR_*. out gets that kind's fields, the date and the
 * text's SHA-256. */
YRIG_API int  yrig_read_loopback(const char* text, size_t n, yrig_loopback* out, char* err, size_t cap);
YRIG_API void yrig_sha256(const void* data, size_t n, uint8_t out[32]);

/* --- binding (ysp/device.h) ---------------------------------------------------- */
/* Fills role, family, key, baud, latched and pulse_ns of d (BINDING); the
 * strings point into p. */
YRIG_API int  yrig_desc(const yrig_profile* p, const char* role, ydev_desc* d, char* err, size_t cap);
/* base (NULL = zeroed) filled by yrig_desc(), then ydev_open(). false with
 * the message in ydev_error(dev): the profile's ("roles.trig: no device is
 * bound") or the device layer's, after "roles.<role>: ". */
YRIG_API bool yrig_open_device(ydev_device* dev, const yrig_profile* p, const char* role, const ydev_desc* base);
YRIG_API yin_source yrig_source(const yrig_profile* p, const ydev_device* dev);
/* The same rule by role name: src with tier 1 and the role's bounds when
 * they checked and the family maps a device clock, else src with tier
 * UNKNOWN and no bounds. */
YRIG_API yin_source yrig_source_role(const yrig_profile* p, const char* role, yin_source src);

/* ysp/dpx.h's pulse widths (ydpx_out_pulse()): 100 ns to UINT32_MAX ns.
 * Here, not in the implementation, for yrig_dpx_desc()'s check. */
#define YRIG__DPX_PULSE_OK(ns) ((ns) >= 100 && (ns) <= (int64_t)4294967295LL)
/* The ysp/eye.h families; here for the glue too. Not a range: mouse and
 * webcam came after dpx. */
#define YRIG__EYE(f) (((f) >= YRIG_FAMILY_EYELINK && (f) <= YRIG_FAMILY_PUPIL_CORE) || (f) == YRIG_FAMILY_MOUSE || \
                      (f) == YRIG_FAMILY_WEBCAM)
/* The webcam's camera name: a key's part after "webcam:". */
#define YRIG__CAM_PREFIX 7

#ifdef __cplusplus
}
#endif

#endif /* YSP_RIGFILE_H_INCLUDED */

/* GLUE. Outside the include guard: including this header again after
 * ysp/eye.h or ysp/dpx.h adds it. This header includes neither, so a
 * program without them never needs their libraries. */
#if (defined(YSP_EYE_H_INCLUDED) && !defined(YRIG__EYE_GLUE)) || (defined(YSP_DPX_H_INCLUDED) && !defined(YRIG__DPX_GLUE))
#include <stdio.h>
#include <string.h>
#ifndef YRIG__GLUE_ROLE
#define YRIG__GLUE_ROLE
/* The role, bound to a family that ok() takes; NULL with the message.
 * what names the header the caller asked for. */
static inline const yrig_role* yrig__glue_role(const yrig_profile* p, const char* role, bool (*ok)(int), const char* what, int* rc,
                                               char* err, size_t cap) {
    const yrig_role* r;
    int fam;
    if (!p || !role) {
        if (err && cap) snprintf(err, cap, "yrig_%s_desc: NULL", what);
        *rc = YRIG_ERR_ARG;
        return NULL;
    }
    r = yrig_find(p, role);
    if (!r) {
        if (err && cap) snprintf(err, cap, "the rig profile \"%s\" has no role \"%.31s\"", p->rig, role);
        *rc = YRIG_ERR_MISSING;
        return NULL;
    }
    /* by its name, which is what the file holds, as yrig_desc() */
    fam = yrig_family_id(r->family);
    if (!fam || !r->key[0]) {
        if (err && cap) snprintf(err, cap, "roles.%s: no device is bound", r->name);
        *rc = YRIG_ERR_FORMAT;
        return NULL;
    }
    if (!ok(fam)) {
        if (err && cap) snprintf(err, cap, "roles.%s is family %s, not one of ysp/%s.h's", r->name, r->family, what);
        *rc = YRIG_ERR_FORMAT;
        return NULL;
    }
    *rc = YRIG_OK;
    return r;
}
#endif
#endif

#if defined(YSP_EYE_H_INCLUDED) && !defined(YRIG__EYE_GLUE)
#define YRIG__EYE_GLUE
#if YEYE_VERSION_MAJOR == 0 && YEYE_VERSION_MINOR < 4
#error "ysp/rigfile.h's eye glue needs ysp/eye.h v0.4.0 or later (yeye_desc.serial, the webcam's cam.workers)"
#endif
static inline bool yrig__eye_fam(int f) { return YRIG__EYE(f); }
/* A yeye_desc's backend, address, port, role, clock, max_width_ns,
 * neon_tcp, serial, commands and eyelink_restore from the role (GLUE); the rest
 * is the caller's. */
static inline int yrig_eye_desc(const yrig_profile* p, const char* role, yeye_desc* d, char* err, size_t cap) {
    int rc, fam;
    char host[64], serial[64];
    int32_t port = 0;
    const yrig_role* r = yrig__glue_role(p, role, yrig__eye_fam, "eye", &rc, err, cap);
    if (!r) return rc;
    if (!d) {
        if (err && cap) snprintf(err, cap, "yrig_eye_desc: NULL");
        return YRIG_ERR_ARG;
    }
    /* the key is what the hash covers: a key edited in memory must not
     * open the host a load or a bind left in r->eye */
    fam = yrig_family_id(r->family);
    if (!yrig_eye_key(fam, r->key, host, &port, serial)) {
        if (err && cap) snprintf(err, cap, "roles.%s.key: \"%.80s\" is not a %s key (OTHER HEADERS' FAMILIES)", r->name, r->key, r->family);
        return YRIG_ERR_FORMAT;
    }
    if (strcmp(host, r->eye.host) != 0 || port != r->eye.port || strcmp(serial, r->eye.serial) != 0 ||
        (fam == YRIG_FAMILY_WEBCAM && strcmp(r->key + YRIG__CAM_PREFIX, r->eye.camera) != 0)) {
        if (err && cap)
            snprintf(err, cap, "roles.%s.key: changed in memory since the load or the bind; bind it with yrig_bind()", r->name);
        return YRIG_ERR_FORMAT;
    }
    switch (fam) {
    case YRIG_FAMILY_EYELINK:    d->backend = YEYE_BACKEND_EYELINK; break;
    case YRIG_FAMILY_PUPIL_NEON: d->backend = YEYE_BACKEND_PUPIL_NEON; break;
    case YRIG_FAMILY_MOUSE:      d->backend = YEYE_BACKEND_MOUSE; break;
    case YRIG_FAMILY_WEBCAM:     d->backend = YEYE_BACKEND_WEBCAM; break;
    default:                     d->backend = YEYE_BACKEND_PUPIL_CORE; break;
    }
    /* mouse and webcam have no address: NULL, so a desc reused from a
     * tracker's open does not carry one over */
    d->address = r->eye.host[0] ? r->eye.host : NULL;
    d->port = r->eye.port;
    d->role = r->name;
    d->clock = r->eye.clock == YRIG_CLOCK_SDK ? YEYE_CLOCK_SDK : YEYE_CLOCK_BRACKET;
    if (r->eye.max_width_ns >= 0) d->max_width_ns = r->eye.max_width_ns;
    d->neon_tcp = r->eye.tcp;
    /* ysp/eye.h checks it at every connect, a reconnect too, before any
     * sample: an address can move to another phone on the rig's network */
    d->serial = r->eye.serial[0] ? r->eye.serial : NULL;
#if YEYE_VERSION_MAJOR > 0 || YEYE_VERSION_MINOR >= 8
    /* v0.11.0: NULL when not stated, so a desc reused from another role's
     * open does not carry its commands over */
    d->commands = r->eye.commands[0] ? r->eye.commands : NULL;
    d->eyelink_restore = r->eye.restore[0] ? r->eye.restore : NULL;
#else
    if (r->eye.commands[0] || r->eye.restore[0]) {
        if (err && cap) snprintf(err, cap, "roles.%s.options: commands and restore need ysp/eye.h v0.8.0 or later", r->name);
        return YRIG_ERR_FORMAT;
    }
#endif
    return YRIG_OK;
}

/* The webcam's yeye_cam_desc fields that the rig states (GLUE): max_w and
 * max_h, threads, workers and cpus when stated, ppd from view; the rest
 * (model_dir, the calibration's timing, lambda, max_rows, image_mode,
 * ort_api_base) is the caller's. */
static inline int yrig_eye_cam_desc(const yrig_profile* p, const char* role, yeye_cam_desc* c, char* err, size_t cap) {
    int rc, k;
    double ppd;
    bool any = false;
    const yrig_role* r = yrig__glue_role(p, role, yrig__eye_fam, "eye", &rc, err, cap);
    if (!r) return rc;
    if (yrig_family_id(r->family) != YRIG_FAMILY_WEBCAM) {
        if (err && cap) snprintf(err, cap, "roles.%s is family %s: yrig_eye_cam_desc() takes a webcam role", r->name, r->family);
        return YRIG_ERR_FORMAT;
    }
    if (!c) {
        if (err && cap) snprintf(err, cap, "yrig_eye_cam_desc: NULL");
        return YRIG_ERR_ARG;
    }
    if (r->eye.cam_w > 0 && r->eye.cam_h > 0) {
        c->max_w = r->eye.cam_w;
        c->max_h = r->eye.cam_h;
    }
    if (r->eye.threads > 0) c->threads = r->eye.threads;
    if (r->eye.workers > 0) c->workers = r->eye.workers;
    for (k = 0; k < 16; k++) any = any || r->eye.cpus[k];
    /* all 0 is ysp/eye.h's default (the process's CPUs without the
     * opener's): left so, it stays the caller's */
    if (any) memcpy(c->cpus, r->eye.cpus, sizeof c->cpus);
    ppd = yrig_ppd(p);
    if (ppd > 0.0) c->ppd = (float)ppd;
    return YRIG_OK;
}

#endif

#if defined(YSP_DPX_H_INCLUDED) && !defined(YRIG__DPX_GLUE)
#define YRIG__DPX_GLUE
/* A ydpx_desc's role, key, DIN wiring, debounce and trigger width from the
 * role (GLUE); the rest is the caller's. */
static inline bool yrig__dpx_fam(int f) { return f == YRIG_FAMILY_DPX; }
static inline int yrig_dpx_desc(const yrig_profile* p, const char* role, ydpx_desc* d, char* err, size_t cap) {
    int rc;
    const yrig_role* r = yrig__glue_role(p, role, yrig__dpx_fam, "dpx", &rc, err, cap);
    if (!r) return rc;
    if (!d) {
        if (err && cap) snprintf(err, cap, "yrig_dpx_desc: NULL");
        return YRIG_ERR_ARG;
    }
    /* a width set in memory skips the load's check; ydpx_open() refuses it
     * from ysp/dpx.h v0.2.0, but this message names the field */
    if (r->pulse_ns >= 0 && !YRIG__DPX_PULSE_OK(r->pulse_ns)) {
        if (err && cap) snprintf(err, cap, "roles.%s.pulse_s: a dpx pulse is 100 ns to 4.294967295 s (ysp/dpx.h)", r->name);
        return YRIG_ERR_FORMAT;
    }
    d->role = r->name;
    d->key = r->key;
    if (r->dpx.din_set) {
        d->din_custom = true;
        d->box_bits = r->dpx.box_bits;
        d->sync_bits = r->dpx.sync_bits;
        d->active_low = r->dpx.active_low;
    }
    d->debounce = r->dpx.debounce;
    if (r->pulse_ns >= 0) d->trigger_width_ns = r->pulse_ns;
    return YRIG_OK;
}

/* After ydpx_open(): the model check, then pixel_mode and the orientation
 * (GLUE). On the thread that opened, as ysp/dpx.h's configuration calls. */
static inline int yrig_dpx_setup(const yrig_profile* p, const char* role, ydpx_dev* dev, char* err, size_t cap) {
    int rc;
    const yrig_role* r = yrig__glue_role(p, role, yrig__dpx_fam, "dpx", &rc, err, cap);
    if (!r) return rc;
    if (!dev) {
        if (err && cap) snprintf(err, cap, "yrig_dpx_setup: NULL");
        return YRIG_ERR_ARG;
    }
    if (r->dpx.model[0]) {
        ydpx_ident id;
        memset(&id, 0, sizeof id);
        ydpx_identity(dev, &id);
        /* a key that matches the wrong kind of device fails before the
         * session (docs/devices_spec.md 4.6) */
        if (strcmp(ydpx_model_name(id.model), r->dpx.model) != 0) {
            if (err && cap)
                snprintf(err, cap, "roles.%s.options.model: the profile names a %s, the device is a %s (serial %s)", r->name,
                         r->dpx.model, ydpx_model_name(id.model), id.serial[0] ? id.serial : "unknown");
            return YRIG_ERR_FORMAT;
        }
    }
    /* off and false too: the device keeps its registers across programs,
     * so a mode the last program set would outlive a profile that says off */
    {
        int m = r->dpx.pixel_mode == YRIG_PIXEL_RGB ? YDPX_PIXEL_RGB : r->dpx.pixel_mode == YRIG_PIXEL_GB ? YDPX_PIXEL_GB
              : r->dpx.pixel_mode == YRIG_PIXEL_B ? YDPX_PIXEL_B : YDPX_PIXEL_OFF;
        rc = ydpx_pixel_mode(dev, m);
        if (rc != YDPX_OK) {
            if (err && cap) snprintf(err, cap, "roles.%s.options.pixel_mode: %s (%s)", r->name, ydpx_strerror(rc), ydpx_error(dev));
            return YRIG_ERR_FORMAT;
        }
    }
    {
        ydpx_ident id;
        memset(&id, 0, sizeof id);
        ydpx_identity(dev, &id);
        /* without a PROPixx there is no mounting to put back; ysp/dpx.h
         * refuses any orientation there, so a front, floor setting is
         * skipped and only rear or ceiling fails */
        if (!(id.has & YDPX_HAS_PROPIXX) && !r->dpx.rear && !r->dpx.ceiling) return YRIG_OK;
        rc = ydpx_ppx_orient(dev, (r->dpx.rear ? YDPX_ORIENT_REAR : 0u) | (r->dpx.ceiling ? YDPX_ORIENT_CEILING : 0u));
        if (rc != YDPX_OK) {
            if (err && cap)
                snprintf(err, cap, "roles.%s.options.%s: %s (%s)", r->name, r->dpx.ceiling && !r->dpx.rear ? "ceiling" : "rear", ydpx_strerror(rc),
                         ydpx_error(dev));
            return YRIG_ERR_FORMAT;
        }
    }
    return YRIG_OK;
}
#endif

/* ======================================================================= *
 *                            IMPLEMENTATION                               *
 * ======================================================================= */
#ifdef YSP_RIGFILE_IMPLEMENTATION
#ifndef YSP_RIGFILE_IMPLEMENTATION_GUARD
#define YSP_RIGFILE_IMPLEMENTATION_GUARD

#ifndef YSP_JSON_IMPLEMENTATION_GUARD
    #define YSP_JSON_IMPLEMENTATION
    #include "ysp/json.h"
#endif
#ifndef YSP_DEVICE_IMPLEMENTATION_GUARD
    #define YSP_DEVICE_IMPLEMENTATION
    #include "ysp/device.h"
#endif

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <errno.h>
#include <math.h>
#include <time.h>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <share.h>     /* _SH_DENYNO, _SH_DENYWR */
#else
    #include <sys/stat.h>
    #include <sys/types.h>
    #include <unistd.h>
    #include <fcntl.h>     /* open() of the folder; F_FULLFSYNC on macOS */
#endif

#ifdef __cplusplus
extern "C" {
#endif

YRIG_API const char* yrig_version(void) { return YRIG_VERSION_STRING; }

YRIG_API const char* yrig_check_name(int check) {
    switch (check) {
    case YRIG_CHECK_NONE:    return "none";
    case YRIG_CHECK_OK:      return "ok";
    case YRIG_CHECK_MISSING: return "missing";
    case YRIG_CHECK_CHANGED: return "changed";
    case YRIG_CHECK_DIFFERS: return "differs";
    case YRIG_CHECK_NOT_RUN: return "not run";
    default:                 return "?";
    }
}

static const char* const yrig__units[6] = { "", "display_px", "display_cm", "display_deg", "workspace_cm", "device" };
static const char* const yrig__adapters[3] = { "", "raw_mouse", "eye" };
static const char* const yrig__eyes[4] = { "", "left", "right", "both" };

YRIG_API const char* yrig_units_name(int units) { return units >= 1 && units <= 5 ? yrig__units[units] : ""; }
YRIG_API const char* yrig_adapter_name(int adapter) { return adapter >= 1 && adapter <= 2 ? yrig__adapters[adapter] : ""; }
YRIG_API const char* yrig_eye_name(int eye) { return eye >= 1 && eye <= 3 ? yrig__eyes[eye] : ""; }

/* The families another header opens (YRIG_FAMILY_LSL and on): their
 * names, which are their keys' prefixes too. */
static const char* const yrig__xfam[7] = { "lsl", "eyelink", "pupil_neon", "pupil_core", "dpx", "mouse", "webcam" };
#define YRIG__XFAM(f) ((f) >= YRIG_FAMILY_LSL && (f) <= YRIG_FAMILY_WEBCAM)
/* A dpx button code: the event's control, a DIN bit + 1, "1" to "16". */
static bool yrig__dpx_code(const char* c, size_t n) {
    if (n == 1) return c[0] >= '1' && c[0] <= '9';
    return n == 2 && c[0] == '1' && c[1] >= '0' && c[1] <= '6';
}

YRIG_API const char* yrig_family_name(int family) {
    if (family >= 1 && family <= YBOX_FAMILY_LAST) return ybox_family_name(family);
    return YRIG__XFAM(family) ? yrig__xfam[family - YRIG_FAMILY_LSL] : "";
}

YRIG_API int yrig_family_id(const char* name) {
    int k;
    if (!name || !name[0]) return 0;
    for (k = 1; k <= YBOX_FAMILY_LAST; k++)
        if (strcmp(ybox_family_name(k), name) == 0) return k;
    for (k = YRIG_FAMILY_LSL; k <= YRIG_FAMILY_WEBCAM; k++)
        if (strcmp(yrig__xfam[k - YRIG_FAMILY_LSL], name) == 0) return k;
    return 0;
}

/* The family a key's prefix ("lsl:", "eyelink:", ...) names; 0 for a key
 * of a ysp/box.h family. */
static int yrig__key_family(const char* key) {
    int k;
    for (k = YRIG_FAMILY_LSL; k <= YRIG_FAMILY_WEBCAM; k++) {
        size_t n = strlen(yrig__xfam[k - YRIG_FAMILY_LSL]);
        if (strncmp(key, yrig__xfam[k - YRIG_FAMILY_LSL], n) == 0 && key[n] == ':') return k;
    }
    return 0;
}

static int yrig__hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* ysp/net.h's rule for an lsl key's fields, which go into an XPath
 * predicate that every outlet on the network evaluates: decoded (%XX is
 * a byte, net.h 0.4.0), no field may hold a control byte (a line end
 * breaks liblsl's query) or both quotes (no literal can hold it). One '
 * is fine: net.h puts that field in double quotes. A check of the raw
 * key's ' missed %27, and refused names that net.h takes. */
static bool yrig__lsl_fields_ok(const char* key) {
    size_t i = 4;
    bool sq = false, dq = false;
    if (strncmp(key, "lsl:", 4) != 0) return false;
    for (;;) {
        int c = (unsigned char)key[i], h, l;
        if (!c || c == ':') {
            if (sq && dq) return false;
            if (!c) return true;
            sq = dq = false;
            i++;
            continue;
        }
        if (c == '%' && (h = yrig__hexv(key[i + 1])) >= 0 && (l = yrig__hexv(key[i + 2])) >= 0) {
            c = h * 16 + l;
            i += 3;
        } else {
            i++;
        }
        if (c < 0x20 || c == 0x7f) return false;
        if (c == '\'') sq = true;
        if (c == '"') dq = true;
    }
}

/* No raw control byte, as the reader's string check (yrig__str()). */
static bool yrig__no_ctl(const char* s) {
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7F) return false;
    return true;
}

/* A dotted IPv4 address: four parts 0 to 255, no leading zero, the only
 * form libeyelink_core's set_eyelink_address() parses (2.0.0.548 refused
 * a name, an IPv6 address and a trailing space; a leading zero it took,
 * but in which base is not documented). */
static bool yrig__ipv4(const char* s, size_t n) {
    size_t i = 0;
    int part;
    for (part = 0; part < 4; part++) {
        size_t d = 0;
        int v = 0;
        if (part && (i >= n || s[i++] != '.')) return false;
        while (i < n && s[i] >= '0' && s[i] <= '9' && d < 4) { v = v * 10 + (s[i] - '0'); i++; d++; }
        if (d == 0 || d > 3 || v > 255 || (d > 1 && s[i - d] == '0')) return false;
    }
    return i == n;
}

/* <host> (OTHER HEADERS' FAMILIES) of n bytes into out, without brackets;
 * IPv6 only where the backend can use it. */
static bool yrig__host(const char* s, size_t n, bool v6, char out[64]) {
    size_t i;
    bool colon = false;
    if (n >= 2 && s[0] == '[' && s[n - 1] == ']') {
        if (!v6) return false;
        s++;
        n -= 2;
        for (i = 0; i < n; i++) {
            char c = s[i];
            if (c == ':') colon = true;
            else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '.')) return false;
        }
        if (!colon) return false;   /* an IPv6 address has one at least */
        /* fe80::/10 needs a zone ("%eth0") to be reached, which the key
         * does not take */
        if (n > 4 && s[4] == ':' && s[3] != ':' && s[3] != '.' && (s[0] == 'f' || s[0] == 'F') &&
            (s[1] == 'e' || s[1] == 'E') && (s[2] == '8' || s[2] == '9' || (s[2] >= 'a' && s[2] <= 'b') ||
                                             (s[2] >= 'A' && s[2] <= 'B')))
            return false;
    } else {
        for (i = 0; i < n; i++) {
            char c = s[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_'))
                return false;
        }
    }
    if (n == 0 || n > 63) return false;
    memcpy(out, s, n);
    out[n] = '\0';
    return true;
}

/* A webcam key's camera name: 0 to 127 bytes, no control character. The
 * name is SDL_GetCameraName()'s, which may hold any other byte ('/' and
 * ':' too), so it is not parsed further. */
static bool yrig__cam_name_ok(const char* s) {
    size_t i, n = strlen(s);
    if (n > 127) return false;
    for (i = 0; i < n; i++)
        if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] == 0x7F) return false;
    return true;
}

/* An eye tracker's key: its host, port (0 for eyelink, whose library
 * takes an address only) and the unit's serial after a '/' ("" for none;
 * pupil_neon only, the one backend that reports a serial). mouse and
 * webcam have neither host nor port: "mouse:" names no device, and the
 * webcam's camera name is checked here and kept by the caller. */
static bool yrig__eye_key(int fam, const char* key, char host[64], int32_t* port, char serial[64]) {
    const char* rest;
    const char* colon;
    const char* slash;
    size_t i, pn, rn;
    int32_t v = 0;
    if (!YRIG__EYE(fam) || yrig__key_family(key) != fam) return false;
    rest = key + strlen(yrig__xfam[fam - YRIG_FAMILY_LSL]) + 1;
    if (fam == YRIG_FAMILY_MOUSE || fam == YRIG_FAMILY_WEBCAM) {
        host[0] = serial[0] = '\0';
        *port = 0;
        return fam == YRIG_FAMILY_MOUSE ? rest[0] == '\0' : yrig__cam_name_ok(rest);
    }
    slash = strchr(rest, '/');
    rn = slash ? (size_t)(slash - rest) : strlen(rest);
    serial[0] = '\0';
    if (slash) {
        size_t sn = strlen(slash + 1);
        if (fam != YRIG_FAMILY_PUPIL_NEON || sn < 1 || sn > 63) return false;
        for (i = 1; i <= sn; i++) {
            char c = slash[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_'))
                return false;
        }
        memcpy(serial, slash + 1, sn + 1);
    }
    if (fam == YRIG_FAMILY_EYELINK) {
        *port = 0;
        return yrig__ipv4(rest, rn) && yrig__host(rest, rn, false, host);
    }
    /* the last colon: an IPv6 host has its own inside the brackets */
    for (colon = rest + rn; colon > rest && colon[-1] != ':'; colon--) { }
    if (colon == rest) return false;
    colon--;
    pn = rn - (size_t)(colon + 1 - rest);
    if (pn < 1 || pn > 5 || colon[1] == '0') return false;
    for (i = 1; i <= pn; i++) {
        if (colon[i] < '0' || colon[i] > '9') return false;
        v = v * 10 + (colon[i] - '0');
    }
    if (v > 65535) return false;
    /* ysp/eye.h's Neon client writes the host bare into its HTTP Host
     * header and RTSP URL, which an IPv6 address breaks */
    if (!yrig__host(rest, (size_t)(colon - rest), fam == YRIG_FAMILY_PUPIL_CORE, host)) return false;
    *port = v;
    return true;
}

YRIG_API bool yrig_eye_key(int family, const char* key, char host[64], int32_t* port, char serial[64]) {
    char h[64], sr[64];
    int32_t pt = 0;
    if (!key || !yrig__eye_key(family, key, h, &pt, sr)) return false;
    if (host) memcpy(host, h, sizeof h);
    if (port) *port = pt;
    if (serial) memcpy(serial, sr, sizeof sr);
    return true;
}

static int yrig__err(char* err, size_t cap, int code, const char* fmt, ...) {
    va_list ap;
    if (!err || !cap) return code;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
    return code;
}

static void yrig__copy(char* dst, size_t cap, const char* s, size_t n) {
    if (n >= cap) n = cap - 1;
    memcpy(dst, s, n);
    dst[n] = '\0';
}

/* ======================================================================= *
 *  SHA-256 (FIPS 180-4)
 * ======================================================================= */

static const uint32_t yrig__k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static uint32_t yrig__ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void yrig__sha_block(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64], a, b, c, d, e, f, g, k, t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = yrig__ror(w[i - 15], 7) ^ yrig__ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = yrig__ror(w[i - 2], 17) ^ yrig__ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for (i = 0; i < 64; i++) {
        t1 = k + (yrig__ror(e, 6) ^ yrig__ror(e, 11) ^ yrig__ror(e, 25)) + ((e & f) ^ (~e & g)) + yrig__k[i] + w[i];
        t2 = (yrig__ror(a, 2) ^ yrig__ror(a, 13) ^ yrig__ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

YRIG_API void yrig_sha256(const void* data, size_t n, uint8_t out[32]) {
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const uint8_t* msg = (const uint8_t*)data;
    uint8_t tail[128];
    size_t i, full = n / 64 * 64, rest = n - full, tn;
    uint64_t bits = (uint64_t)n * 8u;
    for (i = 0; i < full; i += 64) yrig__sha_block(h, msg + i);
    memset(tail, 0, sizeof tail);
    if (rest) memcpy(tail, msg + full, rest);
    tail[rest] = 0x80;
    tn = rest + 9 <= 64 ? 64 : 128;
    for (i = 0; i < 8; i++) tail[tn - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (i = 0; i < tn; i += 64) yrig__sha_block(h, tail + i);
    for (i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(h[i] >> 8);
        out[4 * i + 3] = (uint8_t)h[i];
    }
}

static void yrig__sha_hex(const void* data, size_t n, char hex[65]) {
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    int i;
    yrig_sha256(data, n, d);
    for (i = 0; i < 32; i++) { hex[2 * i] = hx[d[i] >> 4]; hex[2 * i + 1] = hx[d[i] & 15u]; }
    hex[64] = '\0';
}

/* ======================================================================= *
 *  FILES
 * ======================================================================= */

#if defined(_WIN32)
static bool yrig__wide(const char* s, wchar_t* w, int cap) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, cap) > 0;
}
/* 0, or the errno of the failure. A read denies no one and a write denies
 * other writers, as ysp/dataset.h opens its files. _wfopen_s (MSVC builds
 * until v0.5.1) denied every other open, so a load failed while another
 * program, or a second rig program loading the profile, had it open. */
static int yrig__wopen(const wchar_t* w, const wchar_t* mode, FILE** f) {
    *f = _wfsopen(w, mode, mode[0] == L'r' ? _SH_DENYNO : _SH_DENYWR);
    return *f ? 0 : errno;
}

/* MoveFileExW of tmp over path; 0 or the Windows error. A program that
 * has either file open without FILE_SHARE_DELETE (a virus scanner, an
 * indexer) makes it fail for a moment: 9 of 1200 runs of
 * tests/adapt/rigfile_test.c, 4 at a time, saw ERROR_ACCESS_DENIED
 * (2026-10-27). 5 tries, 10 ms apart, as ysp/dataset.h does. */
static unsigned long yrig__replace(const wchar_t* wt, const wchar_t* w) {
    int tries;
    DWORD e = 0;
    for (tries = 0; tries < 5; tries++) {
        if (tries) Sleep(10);
        if (MoveFileExW(wt, w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
        e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION) break;
    }
    return e ? (unsigned long)e : 1ul;
}
#endif

/* The whole file into a malloc'd buffer (with a NUL after it).
 * YRIG_ERR_MISSING when it is not there. */
static int yrig__read(const char* path, size_t max, char** out, size_t* n) {
    FILE* f;
    char* b;
    long sz;
    int e;
    *out = NULL;
    *n = 0;
#if defined(_WIN32)
    {
        wchar_t w[1024];
        if (!yrig__wide(path, w, 1024)) return YRIG_ERR_ARG;
        e = yrig__wopen(w, L"rb", &f);
    }
#else
    f = fopen(path, "rb");
    e = f ? 0 : errno;
#endif
    if (!f) return e == ENOENT ? YRIG_ERR_MISSING : YRIG_ERR_IO;
    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return YRIG_ERR_IO; }
    if ((size_t)sz > max) { fclose(f); return YRIG_ERR_FORMAT; }
    b = (char*)malloc((size_t)sz + 1);
    if (!b) { fclose(f); return YRIG_ERR_IO; }
    if (sz && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return YRIG_ERR_IO; }
    fclose(f);
    b[sz] = '\0';
    *out = b;
    *n = (size_t)sz;
    return YRIG_OK;
}

/* Makes path and each missing folder above it (0700 on POSIX). */
static bool yrig__mkdirs(const char* path) {
    char t[1024];
    size_t n = strlen(path), i, start = 1;
    if (n == 0 || n >= sizeof t) return false;
    memcpy(t, path, n + 1);
#if defined(_WIN32)
    if (n >= 3 && t[1] == ':') start = 3;
    else if (t[0] == '\\' && t[1] == '\\') {      /* \\server\share\ */
        int seps = 0;
        for (start = 2; start < n && seps < 2; start++) if (t[start] == '\\' || t[start] == '/') seps++;
    }
#endif
    for (i = start; i <= n; i++) {
        if (i == n || t[i] == '/' || t[i] == '\\') {
            char c = t[i];
            t[i] = '\0';
#if defined(_WIN32)
            {
                wchar_t w[1024];
                if (!yrig__wide(t, w, 1024)) return false;
                if (!CreateDirectoryW(w, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
            }
#else
            if (mkdir(t, 0700) != 0 && errno != EEXIST) return false;
#endif
            t[i] = c;
        }
    }
    return true;
}

/* On macOS fsync() stops at the drive: the bytes can wait in its write
 * cache, and a power cut after the rename can leave a profile of zeros, or
 * bring the old one back.
 * F_FULLFSYNC also flushes that cache. A file system without it (a network
 * or a FAT volume) refuses it, and fsync() is then the most there is, as
 * SQLite does. The macro is a test's way in. */
#if defined(__APPLE__) && !defined(YRIG__FULLFSYNC)
    #define YRIG__FULLFSYNC(fd) fcntl((fd), F_FULLFSYNC)
#endif
#if !defined(_WIN32)
static bool yrig__sync_fd(int fd) {
#if defined(__APPLE__)
    if (YRIG__FULLFSYNC(fd) == 0) return true;
#endif
    return fsync(fd) == 0;
}

/* The rename is in the folder's entries: sync them, so a power cut after
 * yrig_save() returned cannot bring the old profile back. A file system
 * that cannot sync a folder (EINVAL) has nothing to sync, and the rename
 * stands either way, so a failure here is not the save's. */
static void yrig__sync_dir(const char* path) {
    char dir[1040];
    const char* slash = strrchr(path, '/');
    size_t k = slash ? (size_t)(slash - path) : 0;
    int fd;
    if (!slash) strcpy(dir, ".");
    else if (k == 0) strcpy(dir, "/");
    else if (k < sizeof dir) { memcpy(dir, path, k); dir[k] = '\0'; }
    else return;
    fd = open(dir, O_RDONLY);
    if (fd >= 0) {
        (void)yrig__sync_fd(fd);
        close(fd);
    }
}
#endif

/* path through path.tmp and a rename, so a reader sees the old file or the
 * new one, never a part. On failure the old file stays, the temporary goes,
 * and why says what failed (the OS error number in the message). */
static int yrig__write_file(const char* path, const void* data, size_t n, char* why, size_t cap) {
    char tmp[1040];
    FILE* f;
    bool ok;
    why[0] = '\0';
    if (strlen(path) + 5 >= sizeof tmp) return YRIG_ERR_ARG;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
#if defined(_WIN32)
    {
        wchar_t w[1040], wt[1040];
        unsigned long e;
        int oe;
        if (!yrig__wide(path, w, 1040) || !yrig__wide(tmp, wt, 1040)) return YRIG_ERR_ARG;
        if ((oe = yrig__wopen(wt, L"wb", &f)) != 0 || !f) {
            snprintf(why, cap, "cannot create its .tmp (errno %d)", oe);
            return YRIG_ERR_IO;
        }
        ok = fwrite(data, 1, n, f) == n;
        ok = fclose(f) == 0 && ok;
        if (!ok) snprintf(why, cap, "cannot write its .tmp");
        else if ((e = yrig__replace(wt, w)) != 0) {
            ok = false;
            snprintf(why, cap, "cannot replace it (Windows error %lu; another program has it open?); the old file stays", e);
        }
        if (!ok) DeleteFileW(wt);
    }
#else
    f = fopen(tmp, "wb");
    if (!f) {
        snprintf(why, cap, "cannot create its .tmp (errno %d)", errno);
        return YRIG_ERR_IO;
    }
    ok = fwrite(data, 1, n, f) == n;
    ok = fflush(f) == 0 && ok;
    ok = yrig__sync_fd(fileno(f)) && ok;
    ok = fclose(f) == 0 && ok;
    if (!ok) snprintf(why, cap, "cannot write its .tmp");
    else if (rename(tmp, path) != 0) {
        ok = false;
        snprintf(why, cap, "cannot replace it (errno %d); the old file stays", errno);
    } else {
        yrig__sync_dir(path);
    }
    if (!ok) remove(tmp);
#endif
    return ok ? YRIG_OK : YRIG_ERR_IO;
}

#if defined(_WIN32)
#define YRIG__SEP "\\"
#else
#define YRIG__SEP "/"
#endif

YRIG_API int yrig_dir(char* out, size_t cap) {
    if (!out || !cap) return YRIG_ERR_ARG;
    return yrt_user_dir(YRT_DIR_CONFIG, "rig", out, cap) == YRT_OK ? YRIG_OK : YRIG_ERR_FOLDER;
}

static bool yrig__name_ok(const char* s, size_t max, bool dot) {
    size_t i, n = s ? strlen(s) : 0;
    if (n == 0 || n > max) return false;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || (dot && c == '.')))
            return false;
    }
    return true;
}

YRIG_API int yrig_path(const char* dir, const char* name, char* out, size_t cap) {
    int w;
    if (!dir || !dir[0] || !out || !cap) return YRIG_ERR_ARG;
    out[0] = '\0';
    if (!name || !name[0]) name = "profile";
    if (!yrig__name_ok(name, 63, false)) return YRIG_ERR_ARG;
    w = snprintf(out, cap, "%s" YRIG__SEP "%s.json", dir, name);
    if (w < 0 || (size_t)w >= cap) { out[0] = '\0'; return YRIG_ERR_ARG; }
    return YRIG_OK;
}

/* ======================================================================= *
 *  READING
 * ======================================================================= */

typedef struct yrig__rd {
    const char* what;     /* the file, or "the rig profile"               */
    const char* text;
    size_t      n;
    char*       err;
    size_t      cap;
} yrig__rd;

/* "what: field: msg (line L, column C)". */
static int yrig__bad(yrig__rd* r, const yjs_value* at, const char* field, const char* fmt, ...) {
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (at && r->text) {   /* no text: a tree built in memory (yrig_set_option()) */
        uint32_t line, col;
        yjs_line_col(r->text, r->n, at->pos, &line, &col);
        return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT, "%s: %s: %s (line %u, column %u)", r->what, field, msg, (unsigned)line,
                         (unsigned)col);
    }
    return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT, "%s: %s: %s", r->what, field, msg);
}

static int yrig__keys(yrig__rd* r, const yjs_value* o, const char* field, const char* const* allowed) {
    uint32_t i;
    if (!o || o->type != YJS_OBJECT) return yrig__bad(r, o, field, "must be an object");
    for (i = 0; i < o->n; i++) {
        const yjs_member* m = &o->u.members[i];
        int k;
        bool ok = false;
        for (k = 0; allowed[k]; k++)
            if (strlen(allowed[k]) == m->key_len && memcmp(allowed[k], m->key, m->key_len) == 0) ok = true;
        if (!ok && !r->text) return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT, "%s: %s: unknown key \"%.40s\"", r->what, field, m->key);
        if (!ok) {
            uint32_t line, col;
            yjs_line_col(r->text, r->n, m->key_pos, &line, &col);
            return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT, "%s: %s: unknown key \"%.40s\" (line %u, column %u)", r->what, field, m->key,
                             (unsigned)line, (unsigned)col);
        }
    }
    return YRIG_OK;
}

/* A string of 1 to max bytes with no control character, into dst. */
static int yrig__str(yrig__rd* r, const yjs_value* o, const char* key, const char* field, char* dst, size_t max, bool required) {
    const yjs_value* v = yjs_get(o, key);
    size_t i;
    if (!v) return required ? yrig__bad(r, o, field, "is missing") : YRIG_OK;
    if (v->type != YJS_STRING) return yrig__bad(r, v, field, "must be a string");
    if (v->n == 0 || v->n > max) return yrig__bad(r, v, field, "must be 1 to %u bytes", (unsigned)max);
    for (i = 0; i < v->n; i++)
        if ((unsigned char)v->u.s[i] < 0x20 || v->u.s[i] == 0x7F) return yrig__bad(r, v, field, "has a control character");
    yrig__copy(dst, max + 1, v->u.s, v->n);
    return YRIG_OK;
}

/* Seconds into nanoseconds, exactly, within [lo, hi]. */
static int yrig__secs(yrig__rd* r, const yjs_value* o, const char* key, const char* field, int64_t* out, int64_t lo, int64_t hi,
                      bool required) {
    const yjs_value* v = yjs_get(o, key);
    int rc;
    if (!v) return required ? yrig__bad(r, o, field, "is missing") : YRIG_OK;
    if (v->type != YJS_NUMBER) return yrig__bad(r, v, field, "must be a number (seconds)");
    rc = yjs_fixed(v, 9, out);
    if (rc != YJS_OK || *out < lo || *out > hi) return yrig__bad(r, v, field, "%s is out of range", v->u.s);
    return YRIG_OK;
}

static int yrig__int(yrig__rd* r, const yjs_value* o, const char* key, const char* field, int64_t* out, int64_t lo, int64_t hi,
                     bool required) {
    const yjs_value* v = yjs_get(o, key);
    if (!v) return required ? yrig__bad(r, o, field, "is missing") : YRIG_OK;
    if (v->type != YJS_NUMBER || yjs_int64(v, out) != YJS_OK) return yrig__bad(r, v, field, "must be an integer");
    if (*out < lo || *out > hi) return yrig__bad(r, v, field, "%s is out of range", v->u.s);
    return YRIG_OK;
}

static bool yrig__date_ok(const char* s) {
    static const char shape[] = "dddd-dd-ddTdd:dd:ddZ";
    int i, mo, d, h, mi, se;
    if (strlen(s) != 20) return false;
    for (i = 0; i < 20; i++) {
        if (shape[i] == 'd' ? (s[i] < '0' || s[i] > '9') : s[i] != shape[i]) return false;
    }
    mo = (s[5] - '0') * 10 + (s[6] - '0');
    d = (s[8] - '0') * 10 + (s[9] - '0');
    h = (s[11] - '0') * 10 + (s[12] - '0');
    mi = (s[14] - '0') * 10 + (s[15] - '0');
    se = (s[17] - '0') * 10 + (s[18] - '0');
    return mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && h <= 23 && mi <= 59 && se <= 60;
}

static int yrig__date(yrig__rd* r, const yjs_value* o, const char* key, const char* field, char* dst) {
    int rc = yrig__str(r, o, key, field, dst, 23, true);
    if (rc) return rc;
    if (!yrig__date_ok(dst)) return yrig__bad(r, yjs_get(o, key), field, "must be a UTC date like 2026-10-09T14:03:00Z");
    return YRIG_OK;
}

static int yrig__sha(yrig__rd* r, const yjs_value* o, const char* field, char* dst) {
    const yjs_value* v = yjs_get(o, "sha256");
    int i;
    char f[96];
    snprintf(f, sizeof f, "%s.sha256", field);
    if (!v) return yrig__bad(r, o, f, "is missing");
    if (v->type != YJS_STRING || v->n != 64) return yrig__bad(r, v, f, "must be 64 lowercase hex digits");
    for (i = 0; i < 64; i++) {
        char c = v->u.s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return yrig__bad(r, v, f, "must be 64 lowercase hex digits");
    }
    memcpy(dst, v->u.s, 65);
    return YRIG_OK;
}

#define YRIG__S_MAX ((int64_t)1000000000 * 3600)   /* an hour: above any loopback */

static int yrig__loopback(yrig__rd* r, const yjs_value* o, const char* field, yrig_loopback* lb, bool latency) {
    static const char* const lkeys[] = { "n", "p5_s", "median_s", "p95_s", "max_s", "date", "sha256", NULL };
    static const char* const bkeys[] = { "n", "lo_s", "hi_s", "date", "sha256", NULL };
    char f[96];
    int64_t n = 0;
    int rc;
    if ((rc = yrig__keys(r, o, field, latency ? lkeys : bkeys)) != YRIG_OK) return rc;
    snprintf(f, sizeof f, "%s.n", field);
    if ((rc = yrig__int(r, o, "n", f, &n, 1, 100000000, true)) != YRIG_OK) return rc;
    lb->n = (int32_t)n;
    if (latency) {
        snprintf(f, sizeof f, "%s.p5_s", field);
        if ((rc = yrig__secs(r, o, "p5_s", f, &lb->p5_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "%s.median_s", field);
        if ((rc = yrig__secs(r, o, "median_s", f, &lb->median_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "%s.p95_s", field);
        if ((rc = yrig__secs(r, o, "p95_s", f, &lb->p95_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "%s.max_s", field);
        if ((rc = yrig__secs(r, o, "max_s", f, &lb->max_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        if (!(lb->p5_ns <= lb->median_ns && lb->median_ns <= lb->p95_ns && lb->p95_ns <= lb->max_ns))
            return yrig__bad(r, o, field, "p5_s <= median_s <= p95_s <= max_s does not hold");
    } else {
        snprintf(f, sizeof f, "%s.lo_s", field);
        if ((rc = yrig__secs(r, o, "lo_s", f, &lb->lo_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "%s.hi_s", field);
        if ((rc = yrig__secs(r, o, "hi_s", f, &lb->hi_ns, -YRIG__S_MAX, YRIG__S_MAX, true)) != YRIG_OK) return rc;
        if (lb->lo_ns > lb->hi_ns) return yrig__bad(r, o, field, "lo_s <= hi_s does not hold");
    }
    snprintf(f, sizeof f, "%s.date", field);
    if ((rc = yrig__date(r, o, "date", f, lb->date)) != YRIG_OK) return rc;
    if ((rc = yrig__sha(r, o, field, lb->sha256)) != YRIG_OK) return rc;
    lb->set = true;
    return YRIG_OK;
}

static int yrig__family_id(const char* name) { return yrig_family_id(name); }

/* A role's option names, and the families that take each: 1 a ysp/box.h
 * family, 2 lsl, 4 eyelink, 8 pupil_neon, 16 pupil_core, 32 dpx, 64
 * mouse, 128 webcam. The reader and yrig_set_option() share them. */
static const char* const yrig__okeys[] = { "baud", "latched", "ftdi_latency_s", "buttons", "clock", "max_width_s", "tcp", "model",
                                           "din", "debounce", "pixel_mode", "rear", "ceiling", "camera_size", "threads", "workers",
                                           "cpus", "edf", "commands", "restore", NULL };
static const int yrig__oallow[] = { 1, 1, 1, 1 | 2 | 32, 4, 4 | 8 | 16, 8, 32, 32, 32, 32, 32, 32, 128, 128, 128, 128, 4, 4 | 16, 4 };
#define YRIG__MAX_CPU 1023   /* yeye_cam_desc.cpus: 16 words of 64 */
#define YRIG__EYE_LINES 16   /* YEYE_COMMANDS_MAX and YEYE_EYELINK_RESTORE_MAX */

/* options.commands (names false) or options.restore (names true): a list
 * of the strings ysp/eye.h's yeye_open() takes, so a profile that loads
 * opens. Joined by '\n' into dst, as yeye_desc holds them. */
static int yrig__lines(yrig__rd* r, const yjs_value* v, const char* f, char* dst, size_t cap, bool names) {
    uint32_t i, k;
    size_t at = 0;
    if (v->type != YJS_ARRAY || v->n == 0)
        return yrig__bad(r, v, f, names ? "must be a list of variable names, at least one" : "must be a list of commands, at least one");
    if (v->n > YRIG__EYE_LINES) return yrig__bad(r, v, f, "at most %d %s", YRIG__EYE_LINES, names ? "names" : "commands");
    for (i = 0; i < v->n; i++) {
        const yjs_value* e = yjs_at(v, (size_t)i);
        bool ok = e->type == YJS_STRING && e->n > 0 && e->n <= (names ? 63u : 240u);
        for (k = 0; ok && k < e->n; k++) {
            unsigned char c = (unsigned char)e->u.s[k];
            ok = names ? (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' : c >= 0x20 && c != 0x7F;
        }
        if (!ok)
            return yrig__bad(r, e, f, names ? "[%u] is not a variable's name (1 to 63 of A-Z a-z 0-9 _)"
                                            : "[%u] is not a command (1 to 240 bytes, no control character)",
                             (unsigned)i);
        if (at + (i > 0) + e->n >= cap)
            return yrig__bad(r, e, f, "longer than %u bytes, one newline between each two", (unsigned)(cap - 1));
        if (i > 0) dst[at++] = '\n';
        memcpy(dst + at, e->u.s, e->n);
        at += e->n;
    }
    dst[at] = '\0';
    return YRIG_OK;
}

static int yrig__fbit(int family_id) { return YRIG__XFAM(family_id) ? 2 << (family_id - YRIG_FAMILY_LSL) : 1; }

static int yrig__role(yrig__rd* r, const yjs_member* m, yrig_role* ro) {
    static const char* const keys[] = { "family", "key", "options", "pulse_s", "latency", "bounds", NULL };
    const char* const* okeys = yrig__okeys;
    const int* oallow = yrig__oallow;
    static const char* const models[] = { "DATAPixx", "DATAPixx2", "DATAPixx3", "VIEWPixx", "PROPixx controller", NULL };
    static const char* const pmodes[] = { "off", "rgb", "gb", "b", NULL };
    const yjs_value* o = m->value;
    const yjs_value* opt;
    char f[96];
    int rc, kfam, fbit;
    if (!yrig__name_ok(m->key, 31, true)) {
        uint32_t line, col;
        yjs_line_col(r->text, r->n, m->key_pos, &line, &col);
        return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT,
                         "%s: roles: \"%.40s\" is not a role name (1 to 31 of A-Z a-z 0-9 _ . -) (line %u, column %u)", r->what, m->key,
                         (unsigned)line, (unsigned)col);
    }
    memset(ro, 0, sizeof *ro);
    ro->ftdi_latency_ns = -1;
    ro->pulse_ns = -1;
    ro->eye.max_width_ns = -1;
    yrig__copy(ro->name, sizeof ro->name, m->key, m->key_len);
    snprintf(f, sizeof f, "roles.%s", ro->name);
    if ((rc = yrig__keys(r, o, f, keys)) != YRIG_OK) return rc;
    snprintf(f, sizeof f, "roles.%s.family", ro->name);
    if ((rc = yrig__str(r, o, "family", f, ro->family, 15, true)) != YRIG_OK) return rc;
    ro->family_id = yrig__family_id(ro->family);
    if (!ro->family_id)
        return yrig__bad(r, yjs_get(o, "family"), f,
                         "\"%s\" is not a ysp/box.h family, lsl, eyelink, pupil_neon, pupil_core, mouse, webcam or dpx", ro->family);
    fbit = yrig__fbit(ro->family_id);
    snprintf(f, sizeof f, "roles.%s.key", ro->name);
    if ((rc = yrig__str(r, o, "key", f, ro->key, sizeof ro->key - 1, true)) != YRIG_OK) return rc;
    kfam = yrig__key_family(ro->key);
    if (ro->family_id == YRIG_FAMILY_LSL && !yrig__lsl_fields_ok(ro->key))
        return yrig__bad(r, yjs_get(o, "key"), f,
                         "an lsl key is lsl:<name>:<type>:<source_id>:<hostname>; no field, %%XX decoded, with a control "
                         "byte or both ' and \"");
    if (ro->family_id != YRIG_FAMILY_LSL && strncmp(ro->key, "lsl:", 4) == 0)
        return yrig__bad(r, yjs_get(o, "key"), f, "an lsl key needs the family lsl");
    if (kfam && kfam != ro->family_id)
        return yrig__bad(r, yjs_get(o, "key"), f, "a key that starts with %s: needs the family %s", yrig_family_name(kfam),
                         yrig_family_name(kfam));
    if ((ro->family_id == YRIG_FAMILY_EYELINK || ro->family_id == YRIG_FAMILY_PUPIL_CORE) && strchr(ro->key, '/'))
        return yrig__bad(r, yjs_get(o, "key"), f, "a %s key takes no serial: the tracker reports none (ysp/eye.h)", ro->family);
    if (YRIG__EYE(ro->family_id) && !yrig__eye_key(ro->family_id, ro->key, ro->eye.host, &ro->eye.port, ro->eye.serial)) {
        if (ro->family_id == YRIG_FAMILY_MOUSE)
            return yrig__bad(r, yjs_get(o, "key"), f, "a mouse key is mouse: (the emulation has no device to name)");
        if (ro->family_id == YRIG_FAMILY_WEBCAM)
            return yrig__bad(r, yjs_get(o, "key"), f, "a webcam key is webcam: or webcam:<camera name>, the name 1 to 127 bytes "
                             "with no control character");
        if (ro->family_id == YRIG_FAMILY_EYELINK)
            return yrig__bad(r, yjs_get(o, "key"), f, "an eyelink key is eyelink:<IPv4 address> (dotted, as libeyelink_core takes it)");
        if (ro->family_id == YRIG_FAMILY_PUPIL_NEON)
            return yrig__bad(r, yjs_get(o, "key"), f, "a pupil_neon key is pupil_neon:<host>:<port>[/<serial>] (a name or an IPv4 "
                             "address; 1 to 65535; the module serial, 1 to 63 of A-Z a-z 0-9 . - _)");
        return yrig__bad(r, yjs_get(o, "key"), f, "a pupil_core key is pupil_core:<host>:<port> (a name, an IPv4 address or "
                         "[an IPv6 address, not link-local]; 1 to 65535)");
    }
    if (ro->family_id == YRIG_FAMILY_DPX && (kfam != YRIG_FAMILY_DPX || strlen(ro->key) >= 80))
        return yrig__bad(r, yjs_get(o, "key"), f, "a dpx key is dpx: or dpx:<serial>, at most 79 bytes (ysp/dpx.h)");
    if (ro->family_id == YRIG_FAMILY_WEBCAM) yrig__copy(ro->eye.camera, sizeof ro->eye.camera, ro->key + YRIG__CAM_PREFIX,
                                                        strlen(ro->key + YRIG__CAM_PREFIX));
    snprintf(f, sizeof f, "roles.%s.pulse_s", ro->name);
    if (ro->family_id == YRIG_FAMILY_LSL && yjs_get(o, "pulse_s"))
        return yrig__bad(r, yjs_get(o, "pulse_s"), f, "an lsl role has no pulse");
    if (YRIG__EYE(ro->family_id) && yjs_get(o, "pulse_s"))
        return yrig__bad(r, yjs_get(o, "pulse_s"), f, "family %s has no pulse", ro->family);
    if ((rc = yrig__secs(r, o, "pulse_s", f, &ro->pulse_ns, 1, (int64_t)10000000000LL, false)) != YRIG_OK) return rc;
    /* checked here too, though ydpx_open() refuses it from ysp/dpx.h
     * v0.2.0: the load names the field and the line */
    if (ro->family_id == YRIG_FAMILY_DPX && ro->pulse_ns >= 0 && !YRIG__DPX_PULSE_OK(ro->pulse_ns))
        return yrig__bad(r, yjs_get(o, "pulse_s"), f, "a dpx pulse is 100 ns to 4.294967295 s (ysp/dpx.h)");
    opt = yjs_get(o, "options");
    if (opt) {
        const yjs_value* v;
        int64_t baud = 0;
        uint32_t oi;
        snprintf(f, sizeof f, "roles.%s.options", ro->name);
        if ((rc = yrig__keys(r, opt, f, okeys)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "roles.%s.options", ro->name);
        if (ro->family_id == YRIG_FAMILY_LSL && (yjs_get(opt, "baud") || yjs_get(opt, "ftdi_latency_s") || yjs_get(opt, "latched")))
            return yrig__bad(r, opt, f, "an lsl role has no serial options (baud, ftdi_latency_s, latched)");
        for (oi = 0; oi < opt->n; oi++) {   /* each option on the families that take it */
            const yjs_member* om = &opt->u.members[oi];
            int k;
            for (k = 0; okeys[k]; k++)
                if (strlen(okeys[k]) == om->key_len && memcmp(okeys[k], om->key, om->key_len) == 0) break;
            if (okeys[k] && !(oallow[k] & fbit)) {
                snprintf(f, sizeof f, "roles.%s.options.%s", ro->name, okeys[k]);
                return yrig__bad(r, om->value, f, "family %s has no %s", ro->family, okeys[k]);
            }
        }
        snprintf(f, sizeof f, "roles.%s.options.baud", ro->name);
        if ((rc = yrig__int(r, opt, "baud", f, &baud, 1, 10000000, false)) != YRIG_OK) return rc;
        ro->baud = (uint32_t)baud;
        snprintf(f, sizeof f, "roles.%s.options.ftdi_latency_s", ro->name);
        if ((rc = yrig__secs(r, opt, "ftdi_latency_s", f, &ro->ftdi_latency_ns, 1000000, 255000000, false)) != YRIG_OK) return rc;
        if ((v = yjs_get(opt, "latched")) != NULL) {
            snprintf(f, sizeof f, "roles.%s.options.latched", ro->name);
            if (yjs_bool(v, &ro->latched) != YJS_OK) return yrig__bad(r, v, f, "must be true or false");
            if (ro->latched && ro->family_id != YBOX_MMBTS) return yrig__bad(r, v, f, "only an mmbts can be latched");
        }
        if ((v = yjs_get(opt, "buttons")) != NULL) {
            uint32_t i;
            snprintf(f, sizeof f, "roles.%s.options.buttons", ro->name);
            if (v->type != YJS_OBJECT) return yrig__bad(r, v, f, "must be an object");
            if (v->n > YRIG_MAX_BUTTONS) return yrig__bad(r, v, f, "more than %d buttons", YRIG_MAX_BUTTONS);
            for (i = 0; i < v->n; i++) {
                const yjs_member* b = &v->u.members[i];
                char bf[96];
                size_t k;
                snprintf(bf, sizeof bf, "roles.%s.options.buttons.%.15s", ro->name, b->key);
                if (b->key_len == 0 || b->key_len > 15) return yrig__bad(r, b->value, bf, "a button code is 1 to 15 bytes");
                for (k = 0; k < b->key_len; k++)
                    if ((unsigned char)b->key[k] < 0x20) return yrig__bad(r, b->value, bf, "a button code has a control character");
                if (ro->family_id == YRIG_FAMILY_DPX && !yrig__dpx_code(b->key, b->key_len))
                    return yrig__bad(r, b->value, bf, "a dpx button code is a DIN bit + 1, 1 to 16");
                if ((rc = yrig__str(r, v, b->key, bf, ro->buttons[i].name, 31, true)) != YRIG_OK) return rc;
                yrig__copy(ro->buttons[i].code, sizeof ro->buttons[i].code, b->key, b->key_len);
            }
            ro->n_buttons = (int)v->n;
        }
        if ((v = yjs_get(opt, "clock")) != NULL) {
            snprintf(f, sizeof f, "roles.%s.options.clock", ro->name);
            if (v->type != YJS_STRING || (strcmp(v->u.s, "bracket") != 0 && strcmp(v->u.s, "sdk") != 0))
                return yrig__bad(r, v, f, "must be \"bracket\" or \"sdk\"");
            ro->eye.clock = strcmp(v->u.s, "sdk") == 0 ? YRIG_CLOCK_SDK : YRIG_CLOCK_BRACKET;
        }
        snprintf(f, sizeof f, "roles.%s.options.max_width_s", ro->name);
        if ((rc = yrig__secs(r, opt, "max_width_s", f, &ro->eye.max_width_ns, 1, 1000000000, false)) != YRIG_OK) return rc;
        if ((v = yjs_get(opt, "tcp")) != NULL) {
            snprintf(f, sizeof f, "roles.%s.options.tcp", ro->name);
            if (yjs_bool(v, &ro->eye.tcp) != YJS_OK) return yrig__bad(r, v, f, "must be true or false");
        }
        if ((v = yjs_get(opt, "edf")) != NULL) {
            bool on;
            snprintf(f, sizeof f, "roles.%s.options.edf", ro->name);
            if (yjs_bool(v, &on) != YJS_OK) return yrig__bad(r, v, f, "must be true or false");
            ro->eye.edf_off = !on;
        }
        if ((v = yjs_get(opt, "commands")) != NULL) {
            snprintf(f, sizeof f, "roles.%s.options.commands", ro->name);
            if ((rc = yrig__lines(r, v, f, ro->eye.commands, sizeof ro->eye.commands, false)) != YRIG_OK) return rc;
        }
        if ((v = yjs_get(opt, "restore")) != NULL) {
            snprintf(f, sizeof f, "roles.%s.options.restore", ro->name);
            if ((rc = yrig__lines(r, v, f, ro->eye.restore, sizeof ro->eye.restore, true)) != YRIG_OK) return rc;
        }
        if ((v = yjs_get(opt, "model")) != NULL) {
            int k = 0;
            snprintf(f, sizeof f, "roles.%s.options.model", ro->name);
            if (v->type == YJS_STRING)
                for (k = 0; models[k] && strcmp(models[k], v->u.s) != 0; k++) { }
            if (v->type != YJS_STRING || !models[k])
                return yrig__bad(r, v, f, "must be DATAPixx, DATAPixx2, DATAPixx3, VIEWPixx or PROPixx controller (ysp/dpx.h's I/O devices)");
            yrig__copy(ro->dpx.model, sizeof ro->dpx.model, models[k], strlen(models[k]));
        }
        if ((v = yjs_get(opt, "din")) != NULL) {
            static const char* const dkeys[] = { "box", "sync", "active_low", NULL };
            int64_t mk[3];
            int k;
            snprintf(f, sizeof f, "roles.%s.options.din", ro->name);
            if ((rc = yrig__keys(r, v, f, dkeys)) != YRIG_OK) return rc;
            for (k = 0; k < 3; k++) {
                snprintf(f, sizeof f, "roles.%s.options.din.%s", ro->name, dkeys[k]);
                if ((rc = yrig__int(r, v, dkeys[k], f, &mk[k], 0, 65535, true)) != YRIG_OK) return rc;
            }
            if (mk[0] & mk[1]) {   /* ysp/dpx.h refuses a bit that is both */
                snprintf(f, sizeof f, "roles.%s.options.din", ro->name);
                return yrig__bad(r, v, f, "box and sync share a bit");
            }
            ro->dpx.din_set = true;
            ro->dpx.box_bits = (uint32_t)mk[0];
            ro->dpx.sync_bits = (uint32_t)mk[1];
            ro->dpx.active_low = (uint32_t)mk[2];
        }
        if ((v = yjs_get(opt, "pixel_mode")) != NULL) {
            int k = 0;
            snprintf(f, sizeof f, "roles.%s.options.pixel_mode", ro->name);
            if (v->type == YJS_STRING)
                for (k = 0; pmodes[k] && strcmp(pmodes[k], v->u.s) != 0; k++) { }
            if (v->type != YJS_STRING || !pmodes[k]) return yrig__bad(r, v, f, "must be \"off\", \"rgb\", \"gb\" or \"b\"");
            ro->dpx.pixel_mode = k;   /* YRIG_PIXEL_* in pmodes' order */
        }
        if ((v = yjs_get(opt, "camera_size")) != NULL) {
            int64_t wh[2];
            int k;
            snprintf(f, sizeof f, "roles.%s.options.camera_size", ro->name);
            if (v->type != YJS_ARRAY || v->n != 2) return yrig__bad(r, v, f, "must be [w, h], pixels");
            for (k = 0; k < 2; k++) {
                const yjs_value* e = yjs_at(v, (size_t)k);
                if (e->type != YJS_NUMBER || yjs_int64(e, &wh[k]) != YJS_OK) return yrig__bad(r, v, f, "must be [w, h], pixels");
                /* ysp/eye.h's yeye_cam_desc range for max_w and max_h */
                if (wh[k] < 16 || wh[k] > 8192) return yrig__bad(r, e, f, "%s is out of range (16 to 8192)", e->u.s);
            }
            ro->eye.cam_w = (int32_t)wh[0];
            ro->eye.cam_h = (int32_t)wh[1];
        }
        {
            int64_t t = 0, w = 0;
            snprintf(f, sizeof f, "roles.%s.options.threads", ro->name);
            if ((rc = yrig__int(r, opt, "threads", f, &t, 1, 64, false)) != YRIG_OK) return rc;
            snprintf(f, sizeof f, "roles.%s.options.workers", ro->name);
            if ((rc = yrig__int(r, opt, "workers", f, &w, 1, 2, false)) != YRIG_OK) return rc;
            ro->eye.threads = (int32_t)t;
            ro->eye.workers = (int32_t)w;
        }
        if ((v = yjs_get(opt, "cpus")) != NULL) {
            uint32_t i;
            snprintf(f, sizeof f, "roles.%s.options.cpus", ro->name);
            /* an empty set would read as ysp/eye.h's default: leave the
             * option out for that */
            if (v->type != YJS_ARRAY || v->n == 0) return yrig__bad(r, v, f, "must be a list of CPU numbers, at least one");
            for (i = 0; i < v->n; i++) {
                const yjs_value* e = yjs_at(v, (size_t)i);
                int64_t c;
                if (e->type != YJS_NUMBER || yjs_int64(e, &c) != YJS_OK) return yrig__bad(r, e, f, "must be a list of CPU numbers");
                if (c < 0 || c > YRIG__MAX_CPU) return yrig__bad(r, e, f, "%s is out of range (0 to %d)", e->u.s, YRIG__MAX_CPU);
                if (ro->eye.cpus[c / 64] & ((uint64_t)1 << (c % 64))) return yrig__bad(r, e, f, "CPU %s is listed twice", e->u.s);
                ro->eye.cpus[c / 64] |= (uint64_t)1 << (c % 64);
            }
        }
        {
            static const char* const bkeys[] = { "debounce", "rear", "ceiling" };
            bool* dst[3];
            int k;
            dst[0] = &ro->dpx.debounce;
            dst[1] = &ro->dpx.rear;
            dst[2] = &ro->dpx.ceiling;
            for (k = 0; k < 3; k++) {
                if ((v = yjs_get(opt, bkeys[k])) == NULL) continue;
                snprintf(f, sizeof f, "roles.%s.options.%s", ro->name, bkeys[k]);
                if (yjs_bool(v, dst[k]) != YJS_OK) return yrig__bad(r, v, f, "must be true or false");
            }
        }
    }
    if (yjs_get(o, "latency")) {
        snprintf(f, sizeof f, "roles.%s.latency", ro->name);
        /* the mouse's samples and marks are made on its own clock: nothing
         * to measure. The webcam's clock is ysp_rt, so a mark's latency is
         * 0 by construction; its bounds hold its loopback */
        if (ro->family_id == YRIG_FAMILY_MOUSE || ro->family_id == YRIG_FAMILY_WEBCAM)
            return yrig__bad(r, yjs_get(o, "latency"), f, "family %s has no latency to measure", ro->family);
        if ((rc = yrig__loopback(r, yjs_get(o, "latency"), f, &ro->latency, true)) != YRIG_OK) return rc;
    }
    if (yjs_get(o, "bounds")) {
        snprintf(f, sizeof f, "roles.%s.bounds", ro->name);
        if (ro->family_id == YRIG_FAMILY_MOUSE)
            return yrig__bad(r, yjs_get(o, "bounds"), f, "family mouse is an emulation: no loopback measures it");
        if ((rc = yrig__loopback(r, yjs_get(o, "bounds"), f, &ro->bounds, false)) != YRIG_OK) return rc;
    }
    return YRIG_OK;
}

static bool yrig__file_name_ok(const char* s) {
    size_t i, n = strlen(s);
    if (n == 0 || n > 63 || s[0] == '.') return false;
    for (i = 0; i < n; i++)
        if (s[i] == '/' || s[i] == '\\' || s[i] == ':' || (unsigned char)s[i] < 0x20) return false;
    return true;
}

static int yrig__display(yrig__rd* r, const yjs_value* o, yrig_display* d) {
    static const char* const keys[] = { "onset_offset_s", "latency", "calibration", NULL };
    static const char* const ckeys[] = { "file", "sha256", NULL };
    const yjs_value* c;
    int rc;
    if ((rc = yrig__keys(r, o, "display", keys)) != YRIG_OK) return rc;
    if ((rc = yrig__secs(r, o, "onset_offset_s", "display.onset_offset_s", &d->onset_offset_ns, -(int64_t)1000000000, (int64_t)1000000000,
                         true)) != YRIG_OK)
        return rc;
    if ((c = yjs_get(o, "calibration")) != NULL) {
        if ((rc = yrig__keys(r, c, "display.calibration", ckeys)) != YRIG_OK) return rc;
        if ((rc = yrig__str(r, c, "file", "display.calibration.file", d->calibration, 63, true)) != YRIG_OK) return rc;
        if (!yrig__file_name_ok(d->calibration))
            return yrig__bad(r, yjs_get(c, "file"), "display.calibration.file", "must be a file name in the rig folder, with no separator");
        if ((rc = yrig__sha(r, c, "display.calibration", d->calibration_sha256)) != YRIG_OK) return rc;
    }
    if ((c = yjs_get(o, "latency")) != NULL && (rc = yrig__loopback(r, c, "display.latency", &d->latency, true)) != YRIG_OK) return rc;
    d->set = true;
    return YRIG_OK;
}

/* A length in mm, above 0 and at most 100 m: a double, so a hand edit's
 * spelling (570.0, 5.7e2) gives the same canonical bytes. */
static int yrig__mm(yrig__rd* r, const yjs_value* o, const char* key, const char* field, double* out) {
    const yjs_value* v = yjs_get(o, key);
    if (!v) return yrig__bad(r, o, field, "is missing");
    if (v->type != YJS_NUMBER || yjs_double(v, out) != YJS_OK) return yrig__bad(r, v, field, "must be a number (mm)");
    if (!(*out > 0.0 && *out <= 100000.0)) return yrig__bad(r, v, field, "%s is out of range (above 0, at most 100000)", v->u.s);
    return YRIG_OK;
}

static int yrig__view(yrig__rd* r, const yjs_value* o, yrig_view* w) {
    static const char* const keys[] = { "distance_mm", "width_mm", "width_px", NULL };
    int64_t px = 0;
    int rc;
    if ((rc = yrig__keys(r, o, "view", keys)) != YRIG_OK) return rc;
    if ((rc = yrig__mm(r, o, "distance_mm", "view.distance_mm", &w->distance_mm)) != YRIG_OK) return rc;
    if ((rc = yrig__mm(r, o, "width_mm", "view.width_mm", &w->width_mm)) != YRIG_OK) return rc;
    if ((rc = yrig__int(r, o, "width_px", "view.width_px", &px, 1, 100000, true)) != YRIG_OK) return rc;
    w->width_px = (int32_t)px;
    w->set = true;
    return YRIG_OK;
}

static int yrig__audio(yrig__rd* r, const yjs_value* o, yrig_audio* au) {
    static const char* const keys[] = { "device", NULL };
    int rc;
    if ((rc = yrig__keys(r, o, "audio", keys)) != YRIG_OK) return rc;
    if ((rc = yrig__str(r, o, "device", "audio.device", au->device, sizeof au->device - 1, true)) != YRIG_OK) return rc;
    au->set = true;
    return YRIG_OK;
}

#define YRIG__MON_XY 1000000   /* desktop pixels a display's origin may be at */
#define YRIG__MON_WH 1000000

static int yrig__monitor(yrig__rd* r, const yjs_value* o, yrig_monitor* m) {
    static const char* const keys[] = { "name", "bounds", NULL };
    const yjs_value* b;
    int64_t v[4];
    int rc, k;
    if ((rc = yrig__keys(r, o, "monitor", keys)) != YRIG_OK) return rc;
    if ((rc = yrig__str(r, o, "name", "monitor.name", m->name, sizeof m->name - 1, false)) != YRIG_OK) return rc;
    if ((b = yjs_get(o, "bounds")) != NULL) {
        if (b->type != YJS_ARRAY || b->n != 4) return yrig__bad(r, b, "monitor.bounds", "must be [x, y, w, h]");
        for (k = 0; k < 4; k++) {
            const yjs_value* e = yjs_at(b, (size_t)k);
            int64_t lo = k < 2 ? -(int64_t)YRIG__MON_XY : 1, hi = k < 2 ? (int64_t)YRIG__MON_XY : (int64_t)YRIG__MON_WH;
            if (e->type != YJS_NUMBER || yjs_int64(e, &v[k]) != YJS_OK) return yrig__bad(r, e, "monitor.bounds", "must be [x, y, w, h], integers");
            if (v[k] < lo || v[k] > hi)
                return yrig__bad(r, e, "monitor.bounds", "%s is out of range (x and y %d to %d, w and h 1 to %d)", e->u.s, -YRIG__MON_XY,
                                 YRIG__MON_XY, YRIG__MON_WH);
        }
        m->x = (int32_t)v[0];
        m->y = (int32_t)v[1];
        m->w = (int32_t)v[2];
        m->h = (int32_t)v[3];
        m->has_bounds = true;
    }
    /* an empty object would match every display, which is no choice */
    if (!m->name[0] && !m->has_bounds) return yrig__bad(r, o, "monitor", "needs name, bounds or both");
    m->set = true;
    return YRIG_OK;
}

/* The index of v's string in names[1..n], or 0. */
static int yrig__pick(const yjs_value* v, const char* const* names, int n) {
    int k;
    for (k = 1; k <= n; k++)
        if (strlen(names[k]) == v->n && memcmp(names[k], v->u.s, v->n) == 0) return k;
    return 0;
}

/* Two numbers, [x, y]; or, with one_ok, one number for both. Each finite,
 * magnitude at most lim, and not 0 when nonzero. */
static int yrig__xy(yrig__rd* r, const yjs_value* v, const char* field, double out[2], double lim, bool one_ok, bool nonzero) {
    int k;
    const char* shape = one_ok ? "must be a number or [x, y]" : "must be [x, y]";
    if (v->type == YJS_NUMBER && one_ok) {
        if (yjs_double(v, &out[0]) != YJS_OK) return yrig__bad(r, v, field, "%s", shape);
        out[1] = out[0];
    } else if (v->type == YJS_ARRAY && v->n == 2) {
        for (k = 0; k < 2; k++)
            if (yjs_at(v, (size_t)k)->type != YJS_NUMBER || yjs_double(yjs_at(v, (size_t)k), &out[k]) != YJS_OK)
                return yrig__bad(r, v, field, "%s", shape);
    } else {
        return yrig__bad(r, v, field, "%s", shape);
    }
    for (k = 0; k < 2; k++) {
        /* !(a <= b) also takes a NaN, which no JSON number gives but an
         * overflow to infinity can */
        if (!(fabs(out[k]) <= lim)) return yrig__bad(r, v, field, "a magnitude above %g", lim);
        if (nonzero && out[k] == 0.0) return yrig__bad(r, v, field, "must not be 0");
    }
    return YRIG_OK;
}

/* A key of one adapter on a signal of the other: refused by name, as an
 * unknown key is, so a raw_mouse field on an eye signal is not ignored. */
static int yrig__signal_only(yrig__rd* r, const yjs_value* o, const yrig_signal* sg, const char* key, const char* adapter) {
    const yjs_value* v = yjs_get(o, key);
    char f[96];
    if (!v) return YRIG_OK;
    snprintf(f, sizeof f, "signals.%s.%s", sg->name, key);
    return yrig__bad(r, v, f, "is for the %s adapter only", adapter);
}

/* An eye signal's role: a role of roles bound to an eye tracker, read
 * before signals (v0.12.0). */
static bool yrig__eye_role_ok(const yrig_profile* p, const char* role) {
    const yrig_role* ro = yrig_find(p, role);
    return ro && YRIG__EYE(ro->family_id);
}

static int yrig__signal(yrig__rd* r, const yrig_profile* p, const yjs_member* m, yrig_signal* sg) {
    static const char* const keys[] = { "adapter", "units", "per_count", "bounds", "device", "late_s", "role", "eye", NULL };
    static const char* const bkeys[] = { "lo", "hi", NULL };
    static const char* const devices[3] = { "", "any", "click" };
    const yjs_value* o = m->value;
    const yjs_value* v;
    char f[96];
    int rc, k;
    if (!yrig__name_ok(m->key, 31, true)) {
        uint32_t line, col;
        yjs_line_col(r->text, r->n, m->key_pos, &line, &col);
        return yrig__err(r->err, r->cap, YRIG_ERR_FORMAT,
                         "%s: signals: \"%.40s\" is not a role name (1 to 31 of A-Z a-z 0-9 _ . -) (line %u, column %u)", r->what, m->key,
                         (unsigned)line, (unsigned)col);
    }
    memset(sg, 0, sizeof *sg);
    sg->late_ns = -1;
    yrig__copy(sg->name, sizeof sg->name, m->key, m->key_len);
    snprintf(f, sizeof f, "signals.%s", sg->name);
    if ((rc = yrig__keys(r, o, f, keys)) != YRIG_OK) return rc;
    snprintf(f, sizeof f, "signals.%s.adapter", sg->name);
    if (!(v = yjs_get(o, "adapter"))) return yrig__bad(r, o, f, "is missing");
    if (v->type != YJS_STRING || !(sg->adapter = yrig__pick(v, yrig__adapters, 2)))
        return yrig__bad(r, v, f, "must be \"raw_mouse\" or \"eye\"");
    snprintf(f, sizeof f, "signals.%s.units", sg->name);
    if (!(v = yjs_get(o, "units"))) return yrig__bad(r, o, f, "is missing");
    if (v->type != YJS_STRING || !(sg->units = yrig__pick(v, yrig__units, 5)))
        return yrig__bad(r, v, f, "must be display_px, display_cm, display_deg, workspace_cm or device");
    if (sg->adapter == YRIG_ADAPTER_EYE) {
        /* the tracker's own units: display pixels (EyeLink, the mouse,
         * the webcam: the program sets them to the display's) or its
         * device's (a scene camera's). The program converts display px to
         * a role's cm or deg through view; a tracker gives neither */
        if (sg->units != YRIG_UNITS_DISPLAY_PX && sg->units != YRIG_UNITS_DEVICE)
            return yrig__bad(r, v, f, "must be display_px or device for the eye adapter (the tracker's units)");
        if ((rc = yrig__signal_only(r, o, sg, "per_count", "raw_mouse")) != YRIG_OK) return rc;
        if ((rc = yrig__signal_only(r, o, sg, "bounds", "raw_mouse")) != YRIG_OK) return rc;
        if ((rc = yrig__signal_only(r, o, sg, "device", "raw_mouse")) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "signals.%s.role", sg->name);
        if ((rc = yrig__str(r, o, "role", f, sg->role, 31, true)) != YRIG_OK) return rc;
        if (!yrig__name_ok(sg->role, 31, true)) return yrig__bad(r, yjs_get(o, "role"), f, "is not a role name (1 to 31 of A-Z a-z 0-9 _ . -)");
        if (!yrig__eye_role_ok(p, sg->role))
            return yrig__bad(r, yjs_get(o, "role"), f, "must name a role of roles bound to an eye tracker (eyelink, pupil_neon, pupil_core, mouse, "
                                                       "webcam)");
        snprintf(f, sizeof f, "signals.%s.eye", sg->name);
        if (!(v = yjs_get(o, "eye"))) return yrig__bad(r, o, f, "is missing");
        if (v->type != YJS_STRING || !(sg->eye = yrig__pick(v, yrig__eyes, 3))) return yrig__bad(r, v, f, "must be left, right or both");
        sg->per_count[0] = sg->per_count[1] = 1.0;   /* as yrig_add_signal() leaves it */
        snprintf(f, sizeof f, "signals.%s.late_s", sg->name);
        return yrig__secs(r, o, "late_s", f, &sg->late_ns, 0, (int64_t)1000000000, false);
    }
    if ((rc = yrig__signal_only(r, o, sg, "role", "eye")) != YRIG_OK) return rc;
    if ((rc = yrig__signal_only(r, o, sg, "eye", "eye")) != YRIG_OK) return rc;
    snprintf(f, sizeof f, "signals.%s.per_count", sg->name);
    if (!(v = yjs_get(o, "per_count"))) return yrig__bad(r, o, f, "is missing");
    if ((rc = yrig__xy(r, v, f, sg->per_count, 1e6, true, true)) != YRIG_OK) return rc;
    if ((v = yjs_get(o, "bounds")) != NULL) {
        snprintf(f, sizeof f, "signals.%s.bounds", sg->name);
        if ((rc = yrig__keys(r, v, f, bkeys)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "signals.%s.bounds.lo", sg->name);
        if (!yjs_get(v, "lo")) return yrig__bad(r, v, f, "is missing");
        if ((rc = yrig__xy(r, yjs_get(v, "lo"), f, sg->lo, 1e9, false, false)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "signals.%s.bounds.hi", sg->name);
        if (!yjs_get(v, "hi")) return yrig__bad(r, v, f, "is missing");
        if ((rc = yrig__xy(r, yjs_get(v, "hi"), f, sg->hi, 1e9, false, false)) != YRIG_OK) return rc;
        snprintf(f, sizeof f, "signals.%s.bounds", sg->name);
        for (k = 0; k < 2; k++)
            if (!(sg->lo[k] < sg->hi[k])) return yrig__bad(r, v, f, "lo below hi does not hold in %c", k ? 'y' : 'x');
        sg->bounded = true;
    }
    if ((v = yjs_get(o, "device")) != NULL) {
        snprintf(f, sizeof f, "signals.%s.device", sg->name);
        if (v->type != YJS_STRING || !(k = yrig__pick(v, devices, 2))) return yrig__bad(r, v, f, "must be \"any\" or \"click\"");
        sg->device = k == 2 ? YRIG_DEVICE_CLICK : YRIG_DEVICE_ANY;
    }
    snprintf(f, sizeof f, "signals.%s.late_s", sg->name);
    return yrig__secs(r, o, "late_s", f, &sg->late_ns, 0, (int64_t)1000000000, false);
}

/* A raw_mouse signal with device "any" takes every mouse's counts, so it
 * must be the only raw_mouse signal: beside another, one mouse's motion
 * would drive two roles. */
static int yrig__signals_check(const yrig_profile* p, char* err, size_t cap, const char* what) {
    int i, mice = 0, any = -1;
    for (i = 0; i < p->n_signals; i++) {
        if (p->signal[i].adapter != YRIG_ADAPTER_RAW_MOUSE) continue;
        mice++;
        if (p->signal[i].device == YRIG_DEVICE_ANY && any < 0) any = i;
    }
    if (any >= 0 && mice > 1)
        return yrig__err(err, cap, YRIG_ERR_FORMAT,
                         "%s: signals.%s: device \"any\" takes every mouse, so it must be the only raw_mouse signal (bind each by "
                         "\"click\")",
                         what, p->signal[any].name);
    return YRIG_OK;
}

static void yrig__note(yrig_profile* p, const char* fmt, ...) {
    va_list ap;
    if (p->n_notes >= YRIG_MAX_NOTES) return;
    va_start(ap, fmt);
    vsnprintf(p->notes[p->n_notes++], sizeof p->notes[0], fmt, ap);
    va_end(ap);
}

static const char* const yrig__formats[4] = { "", "ysp-out-latency 1", "ysp-in-bounds 1", "ysp-display-onset 1" };
static const char* const yrig__kinds[4] = { "a loopback file", "an output latency file", "an input bounds file", "a display onset file" };

/* The fields each kind must have: format 1, n 2, p5 4, median 8, p95 16,
 * max 32, date 64, lo 128, hi 256, onset_offset 512. */
static const int yrig__need[4] = { 0, 127, 1 | 2 | 64 | 128 | 256, 127 | 512 };

/* A LOOPBACK FILES summary: the kind, a YRIG_ERR_*, or 0 when no line names
 * a known format (err says which). want 0 takes any kind. */
static int yrig__read_lb(const char* text, size_t n, int want, yrig_loopback* out, char* err, size_t cap) {
    size_t i = 0;
    int have = 0, kind = 0;
    yrig_loopback lb;
    memset(&lb, 0, sizeof lb);
    while (i < n) {
        size_t e = i, sp;
        const char* name = text + i;
        const char* val;
        size_t nl, vl;
        while (e < n && text[e] != '\n') e++;
        for (sp = i; sp < e && text[sp] != ' '; sp++) { }
        nl = sp - i;
        val = text + (sp < e ? sp + 1 : e);
        vl = sp < e ? e - sp - 1 : 0;
        if (vl && val[vl - 1] == '\r') vl--;
#define YRIG__IS(lit) (nl == sizeof(lit) - 1 && memcmp(name, lit, nl) == 0)
        if (YRIG__IS("format")) {
            int k;
            for (k = 1; k <= 3; k++)
                if (vl == strlen(yrig__formats[k]) && memcmp(val, yrig__formats[k], vl) == 0) break;
            if (k > 3) {
                yrig__err(err, cap, YRIG_ERR_FORMAT, "not %s (format %.*s)", yrig__kinds[want], (int)(vl < 40 ? vl : 40), val);
                return want ? YRIG_ERR_FORMAT : 0;
            }
            if (want && k != want)
                return yrig__err(err, cap, YRIG_ERR_FORMAT, "not %s (format %.*s)", yrig__kinds[want], (int)(vl < 40 ? vl : 40), val);
            if (kind && k != kind) return yrig__err(err, cap, YRIG_ERR_FORMAT, "two format lines");
            kind = k;
            have |= 1;
        } else if (YRIG__IS("n")) {
            int64_t v;
            if (yjs_parse_fixed(val, vl, 0, &v) != YJS_OK || v < 0 || v > 100000000) return yrig__err(err, cap, YRIG_ERR_FORMAT, "bad n");
            lb.n = (int32_t)v;
            have |= 2;
        } else if (YRIG__IS("p5_s") || YRIG__IS("median_s") || YRIG__IS("p95_s") || YRIG__IS("max_s") || YRIG__IS("lo_s") ||
                   YRIG__IS("hi_s") || YRIG__IS("onset_offset_s")) {
            int64_t v;
            if (yjs_parse_fixed(val, vl, 9, &v) != YJS_OK) return yrig__err(err, cap, YRIG_ERR_FORMAT, "bad %.*s", (int)nl, name);
            if (YRIG__IS("p5_s")) { lb.p5_ns = v; have |= 4; }
            else if (YRIG__IS("median_s")) { lb.median_ns = v; have |= 8; }
            else if (YRIG__IS("p95_s")) { lb.p95_ns = v; have |= 16; }
            else if (YRIG__IS("max_s")) { lb.max_ns = v; have |= 32; }
            else if (YRIG__IS("lo_s")) { lb.lo_ns = v; have |= 128; }
            else if (YRIG__IS("hi_s")) { lb.hi_ns = v; have |= 256; }
            else { lb.offset_ns = v; have |= 512; }
        } else if (YRIG__IS("date")) {
            if (vl >= sizeof lb.date) return yrig__err(err, cap, YRIG_ERR_FORMAT, "bad date");
            yrig__copy(lb.date, sizeof lb.date, val, vl);
            have |= 64;
        }
#undef YRIG__IS
        i = e + 1;
    }
    if (!kind) {
        yrig__err(err, cap, YRIG_ERR_FORMAT, "not %s (no format line)", yrig__kinds[want]);
        return want ? YRIG_ERR_FORMAT : 0;
    }
    if ((have & yrig__need[kind]) != yrig__need[kind])
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "%s without its summary (no edges?)", yrig__kinds[kind]);
    yrig__sha_hex(text, n, lb.sha256);
    lb.set = true;
    lb.check = YRIG_CHECK_OK;
    *out = lb;
    return kind;
}

YRIG_API int yrig_read_latency(const char* text, size_t n, yrig_loopback* out, char* err, size_t cap) {
    int rc;
    if (!text || !out) return YRIG_ERR_ARG;
    rc = yrig__read_lb(text, n, YRIG_FILE_OUT_LATENCY, out, err, cap);
    return rc < 0 ? rc : YRIG_OK;
}

YRIG_API int yrig_read_loopback(const char* text, size_t n, yrig_loopback* out, char* err, size_t cap) {
    int rc;
    if (!text || !out) return YRIG_ERR_ARG;
    rc = yrig__read_lb(text, n, 0, out, err, cap);
    return rc == 0 ? YRIG_ERR_FORMAT : rc;
}

/* The check of one file the profile names. With lb, a file in a LOOPBACK
 * FILES format must be of kind want and hold lb's summary (and, for the
 * display, the profile's onset offset). */
static int yrig__check_file(const char* dir, const char* sub, const char* name, const char* sha, const yrig_loopback* lb, int want,
                            int64_t offset_ns) {
    char path[1100], hex[65];
    char* data;
    size_t n;
    int rc, w;
    if (sub) w = snprintf(path, sizeof path, "%s" YRIG__SEP "%s" YRIG__SEP "%s", dir, sub, name);
    else w = snprintf(path, sizeof path, "%s" YRIG__SEP "%s", dir, name);
    if (w < 0 || (size_t)w >= sizeof path) return YRIG_CHECK_MISSING;
    rc = yrig__read(path, (size_t)64 << 20, &data, &n);
    if (rc != YRIG_OK) return rc == YRIG_ERR_MISSING ? YRIG_CHECK_MISSING : YRIG_CHECK_CHANGED;
    yrig__sha_hex(data, n, hex);
    rc = strcmp(hex, sha) == 0 ? YRIG_CHECK_OK : YRIG_CHECK_CHANGED;
    if (rc == YRIG_CHECK_OK && lb) {
        yrig_loopback f;
        int kind = yrig__read_lb(data, n, 0, &f, NULL, 0);
        if (kind != 0) {   /* a file with no known format line is checked by its hash only */
            bool same = kind == want && f.n == lb->n && strcmp(f.date, lb->date) == 0;
            if (same && want == YRIG_FILE_IN_BOUNDS) same = f.lo_ns == lb->lo_ns && f.hi_ns == lb->hi_ns;
            else if (same)
                same = f.p5_ns == lb->p5_ns && f.median_ns == lb->median_ns && f.p95_ns == lb->p95_ns && f.max_ns == lb->max_ns &&
                       (want != YRIG_FILE_DISPLAY_ONSET || f.offset_ns == offset_ns);
            if (!same) rc = YRIG_CHECK_DIFFERS;
        }
    }
    free(data);
    return rc;
}

static const char* yrig__check_says(int check) {
    return check == YRIG_CHECK_MISSING ? "is missing" : check == YRIG_CHECK_CHANGED ? "has changed" : "does not match the profile's summary";
}

static void yrig__checks(yrig_profile* p, const char* dir) {
    int i;
    yrig_loopback* dl = &p->display.latency;
    for (i = 0; i < p->n_roles; i++) {
        yrig_role* ro = &p->role[i];
        int k;
        for (k = 0; k < 2; k++) {
            yrig_loopback* lb = k ? &ro->bounds : &ro->latency;
            char name[80];
            if (!lb->set) { lb->check = YRIG_CHECK_NONE; continue; }
            if (!dir) { lb->check = YRIG_CHECK_NOT_RUN; continue; }
            snprintf(name, sizeof name, "%s.txt", lb->sha256);
            lb->check = yrig__check_file(dir, "loopback", name, lb->sha256, lb, k ? YRIG_FILE_IN_BOUNDS : YRIG_FILE_OUT_LATENCY, 0);
            if (lb->check != YRIG_CHECK_OK)
                yrig__note(p, "roles.%s.%s: loopback/%.12s....txt %s: the role's tier is UNKNOWN", ro->name, k ? "bounds" : "latency",
                           lb->sha256, yrig__check_says(lb->check));
        }
    }
    if (!dl->set) dl->check = YRIG_CHECK_NONE;
    else if (!dir) dl->check = YRIG_CHECK_NOT_RUN;
    else {
        char name[80];
        snprintf(name, sizeof name, "%s.txt", dl->sha256);
        dl->check = yrig__check_file(dir, "loopback", name, dl->sha256, dl, YRIG_FILE_DISPLAY_ONSET, p->display.onset_offset_ns);
        if (dl->check != YRIG_CHECK_OK)
            yrig__note(p, "display.latency: loopback/%.12s....txt %s: the onset offset is not checked", dl->sha256,
                       yrig__check_says(dl->check));
    }
    if (p->display.set && p->display.calibration[0]) {
        if (!dir) p->display.check = YRIG_CHECK_NOT_RUN;
        else {
            p->display.check = yrig__check_file(dir, NULL, p->display.calibration, p->display.calibration_sha256, NULL, 0, 0);
            if (p->display.check != YRIG_CHECK_OK)
                yrig__note(p, "display.calibration: %.40s %s", p->display.calibration,
                           p->display.check == YRIG_CHECK_MISSING ? "is missing" : "has changed");
        }
    }
}

static int yrig__parse(yrig_profile* p, const char* text, size_t n, const char* dir, const char* what, char* err, size_t cap) {
    static const char* const keys[] = { "format", "rig", "written", "roles", "display", "view", "signals", "audio", "monitor", NULL };
    yjs_arena a;
    yjs_value* root;
    yjs_error e;
    yjs_opts o;
    yrig__rd r;
    const yjs_value* v;
    int rc;
    uint32_t i;
    if (!p || (!text && n)) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_parse: NULL");
    memset(p, 0, sizeof *p);
    if (err && cap) err[0] = '\0';
    r.what = what;
    r.text = text;
    r.n = n;
    r.err = err;
    r.cap = cap;
    if (n > YRIG_MAX_BYTES) return yrig__err(err, cap, YRIG_ERR_FORMAT, "%s: larger than %u bytes", what, (unsigned)YRIG_MAX_BYTES);
    memset(&o, 0, sizeof o);
    o.max_depth = 8;
    yjs_arena_init_heap(&a, (size_t)16 << 20);
    if (yjs_parse(&a, text, n, &o, &root, &e) != YJS_OK) {
        yjs_arena_free(&a);
        return yrig__err(err, cap, e.code == YJS_ERR_NOMEM ? YRIG_ERR_IO : YRIG_ERR_JSON, "%s: line %u, column %u: %s", what,
                         (unsigned)e.line, (unsigned)e.column, e.msg);
    }
    rc = yrig__keys(&r, root, "the profile", keys);
    if (rc == YRIG_OK) {
        v = yjs_get(root, "format");
        if (!v) rc = yrig__bad(&r, root, "format", "is missing");
        else if (v->type != YJS_STRING) rc = yrig__bad(&r, v, "format", "must be a string");
        else if (strcmp(v->u.s, YRIG_FORMAT) != 0)
            rc = yrig__bad(&r, v, "format", "\"%.40s\" is not \"" YRIG_FORMAT "\" (a newer ysp wrote it?)", v->u.s);
    }
    if (rc == YRIG_OK) rc = yrig__str(&r, root, "rig", "rig", p->rig, sizeof p->rig - 1, true);
    if (rc == YRIG_OK) rc = yrig__date(&r, root, "written", "written", p->written);
    if (rc == YRIG_OK) {
        v = yjs_get(root, "roles");
        if (!v) rc = yrig__bad(&r, root, "roles", "is missing");
        else if (v->type != YJS_OBJECT) rc = yrig__bad(&r, v, "roles", "must be an object");
        else if (v->n > YRIG_MAX_ROLES) rc = yrig__bad(&r, v, "roles", "more than %d roles", YRIG_MAX_ROLES);
        for (i = 0; rc == YRIG_OK && v && i < v->n; i++) rc = yrig__role(&r, &v->u.members[i], &p->role[i]);
        if (rc == YRIG_OK) p->n_roles = (int)v->n;
    }
    if (rc == YRIG_OK && (v = yjs_get(root, "display")) != NULL) rc = yrig__display(&r, v, &p->display);
    if (rc == YRIG_OK && (v = yjs_get(root, "view")) != NULL) rc = yrig__view(&r, v, &p->view);
    if (rc == YRIG_OK && (v = yjs_get(root, "audio")) != NULL) rc = yrig__audio(&r, v, &p->audio);
    if (rc == YRIG_OK && (v = yjs_get(root, "monitor")) != NULL) rc = yrig__monitor(&r, v, &p->monitor);
    if (rc == YRIG_OK && (v = yjs_get(root, "signals")) != NULL) {
        if (v->type != YJS_OBJECT) rc = yrig__bad(&r, v, "signals", "must be an object");
        else if (v->n > YRIG_MAX_SIGNALS) rc = yrig__bad(&r, v, "signals", "more than %d signals", YRIG_MAX_SIGNALS);
        for (i = 0; rc == YRIG_OK && i < v->n; i++) rc = yrig__signal(&r, p, &v->u.members[i], &p->signal[i]);
        if (rc == YRIG_OK) {
            p->n_signals = (int)v->n;
            rc = yrig__signals_check(p, err, cap, what);
        }
    }
    yjs_arena_free(&a);
    if (rc != YRIG_OK) {
        memset(p, 0, sizeof *p);
        return rc;
    }
    if (dir) yrig__copy(p->dir, sizeof p->dir, dir, strlen(dir));
    yrig__checks(p, dir);
    return YRIG_OK;
}

YRIG_API int yrig_parse(yrig_profile* p, const char* text, size_t n, const char* dir, char* err, size_t cap) {
    return yrig__parse(p, text, n, dir, "the rig profile", err, cap);
}

YRIG_API int yrig_load_file(yrig_profile* p, const char* path, char* err, size_t cap) {
    char dir[1024];
    char* text;
    size_t n, k;
    int rc;
    if (!p || !path || !path[0]) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_load_file: no path");
    rc = yrig__read(path, YRIG_MAX_BYTES, &text, &n);
    if (rc == YRIG_ERR_MISSING) return yrig__err(err, cap, rc, "no rig profile at %s", path);
    if (rc == YRIG_ERR_FORMAT) return yrig__err(err, cap, rc, "%s: larger than %u bytes", path, (unsigned)YRIG_MAX_BYTES);
    if (rc != YRIG_OK) return yrig__err(err, cap, rc, "%s: cannot read it", path);
    k = strlen(path);
    if (k >= sizeof dir) k = sizeof dir - 1;
    memcpy(dir, path, k);
    dir[k] = '\0';
    while (k > 0 && dir[k - 1] != '/' && dir[k - 1] != '\\') k--;
    if (k > 1) dir[k - 1] = '\0';
    else if (k == 1) dir[1] = '\0';        /* "/profile.json" */
    else { dir[0] = '.'; dir[1] = '\0'; }
    rc = yrig__parse(p, text, n, dir, path, err, cap);
    free(text);
    return rc;
}

YRIG_API int yrig_load(yrig_profile* p, const char* name, char* err, size_t cap) {
    char dir[512], path[600];
    if (!p) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_load: NULL");
    if (yrig_dir(dir, sizeof dir) != YRIG_OK)
        return yrig__err(err, cap, YRIG_ERR_FOLDER,
                         "no rig folder: the config folder is missing, or another user can write it (ysp/rt.h yrt_user_dir)");
    if (yrig_path(dir, name, path, sizeof path) != YRIG_OK)
        return yrig__err(err, cap, YRIG_ERR_ARG, "\"%.40s\" is not a profile name (1 to 63 of A-Z a-z 0-9 _ -)", name ? name : "");
    return yrig_load_file(p, path, err, cap);
}

/* ======================================================================= *
 *  WRITING
 * ======================================================================= */

YRIG_API void yrig_init(yrig_profile* p, const char* rig) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    yrig__copy(p->rig, sizeof p->rig, rig ? rig : "rig", strlen(rig ? rig : "rig"));
    memcpy(p->written, "1970-01-01T00:00:00Z", 21);
}

static bool yrig__set_secs(yjs_arena* a, yjs_value* o, const char* key, int64_t ns) {
    return yjs_set(a, o, key, yjs_new_fixed(a, ns, 9)) == YJS_OK;
}
static bool yrig__set_str(yjs_arena* a, yjs_value* o, const char* key, const char* s) {
    return yjs_set(a, o, key, yjs_new_stringz(a, s)) == YJS_OK;
}

/* A yrig_eye line list as a JSON list; empty lines are none, as
 * ysp/eye.h reads them. A list edited in memory goes out as it is, and
 * the read-back refuses what the reader would. */
static bool yrig__set_lines(yjs_arena* a, yjs_value* o, const char* key, const char* s) {
    yjs_value* l = yjs_new(a, YJS_ARRAY);
    bool ok = l != NULL;
    while (ok && *s) {
        size_t n = strcspn(s, "\n");
        if (n) ok = yjs_push(a, l, yjs_new_string(a, s, n)) == YJS_OK;
        s += n + (s[n] == '\n');
    }
    return ok && yjs_set(a, o, key, l) == YJS_OK;
}

static yjs_value* yrig__lb_json(yjs_arena* a, const yrig_loopback* lb, bool latency) {
    yjs_value* o = yjs_new(a, YJS_OBJECT);
    bool ok = o && yjs_set(a, o, "n", yjs_new_int(a, lb->n)) == YJS_OK && yrig__set_str(a, o, "date", lb->date) &&
              yrig__set_str(a, o, "sha256", lb->sha256);
    if (latency)
        ok = ok && yrig__set_secs(a, o, "p5_s", lb->p5_ns) && yrig__set_secs(a, o, "median_s", lb->median_ns) &&
             yrig__set_secs(a, o, "p95_s", lb->p95_ns) && yrig__set_secs(a, o, "max_s", lb->max_ns);
    else
        ok = ok && yrig__set_secs(a, o, "lo_s", lb->lo_ns) && yrig__set_secs(a, o, "hi_s", lb->hi_ns);
    return ok ? o : NULL;
}

static yjs_value* yrig__xy_json(yjs_arena* a, const double xy[2], bool one) {
    yjs_value* v;
    if (one && xy[0] == xy[1]) return yjs_new_double(a, xy[0]);
    v = yjs_new(a, YJS_ARRAY);
    if (!v || yjs_push(a, v, yjs_new_double(a, xy[0])) != YJS_OK || yjs_push(a, v, yjs_new_double(a, xy[1])) != YJS_OK) return NULL;
    return v;
}

/* NULL for a value the format cannot hold; the read-back in yrig__bytes()
 * refuses the ranges. */
static yjs_value* yrig__signal_json(yjs_arena* a, const yrig_signal* sg) {
    yjs_value* o = yjs_new(a, YJS_OBJECT);
    const char* un = yrig_units_name(sg->units);
    bool ok;
    if (sg->adapter == YRIG_ADAPTER_EYE) {
        /* bounds or a click device would be dropped in silence: the
         * reader refuses them on an eye signal */
        if (!un[0] || !yrig_eye_name(sg->eye)[0] || sg->device != YRIG_DEVICE_ANY || sg->bounded || !sg->role[0]) return NULL;
        ok = o && yrig__set_str(a, o, "adapter", yrig__adapters[sg->adapter]) && yrig__set_str(a, o, "units", un) &&
             yrig__set_str(a, o, "role", sg->role) && yrig__set_str(a, o, "eye", yrig__eyes[sg->eye]);
        if (ok && sg->late_ns >= 0) ok = yrig__set_secs(a, o, "late_s", sg->late_ns);
        return ok ? o : NULL;
    }
    if (sg->adapter != YRIG_ADAPTER_RAW_MOUSE || !un[0] || (sg->device != YRIG_DEVICE_ANY && sg->device != YRIG_DEVICE_CLICK) || sg->role[0] ||
        sg->eye)
        return NULL;
    ok = o && yrig__set_str(a, o, "adapter", yrig__adapters[sg->adapter]) && yrig__set_str(a, o, "units", un) &&
         yjs_set(a, o, "per_count", yrig__xy_json(a, sg->per_count, true)) == YJS_OK;
    if (ok && sg->bounded) {
        yjs_value* b = yjs_new(a, YJS_OBJECT);
        ok = b && yjs_set(a, b, "lo", yrig__xy_json(a, sg->lo, false)) == YJS_OK &&
             yjs_set(a, b, "hi", yrig__xy_json(a, sg->hi, false)) == YJS_OK && yjs_set(a, o, "bounds", b) == YJS_OK;
    }
    if (ok && sg->device == YRIG_DEVICE_CLICK) ok = yrig__set_str(a, o, "device", "click");
    if (ok && sg->late_ns >= 0) ok = yrig__set_secs(a, o, "late_s", sg->late_ns);
    return ok ? o : NULL;
}

static yjs_value* yrig__json(yjs_arena* a, const yrig_profile* p) {
    yjs_value* root = yjs_new(a, YJS_OBJECT);
    yjs_value* roles = yjs_new(a, YJS_OBJECT);
    int i, k;
    bool ok = root && roles && yrig__set_str(a, root, "format", YRIG_FORMAT) && yrig__set_str(a, root, "rig", p->rig) &&
              yrig__set_str(a, root, "written", p->written) && yjs_set(a, root, "roles", roles) == YJS_OK;
    if (p->n_roles < 0 || p->n_roles > YRIG_MAX_ROLES) return NULL;
    for (i = 0; ok && i < p->n_roles; i++) {
        const yrig_role* ro = &p->role[i];
        yjs_value* o = yjs_new(a, YJS_OBJECT);
        yjs_value* opt = yjs_new(a, YJS_OBJECT);
        ok = o && opt && yrig__set_str(a, o, "family", ro->family) && yrig__set_str(a, o, "key", ro->key);
        if (ok && ro->baud) ok = yjs_set(a, opt, "baud", yjs_new_int(a, ro->baud)) == YJS_OK;
        if (ok && ro->latched) ok = yjs_set(a, opt, "latched", yjs_new(a, YJS_TRUE)) == YJS_OK;
        if (ok && ro->ftdi_latency_ns >= 0) ok = yrig__set_secs(a, opt, "ftdi_latency_s", ro->ftdi_latency_ns);
        if (ok && ro->n_buttons > 0) {
            yjs_value* b = yjs_new(a, YJS_OBJECT);
            ok = b != NULL && ro->n_buttons <= YRIG_MAX_BUTTONS;
            for (k = 0; ok && k < ro->n_buttons; k++) ok = yrig__set_str(a, b, ro->buttons[k].code, ro->buttons[k].name);
            if (ok) ok = yjs_set(a, opt, "buttons", b) == YJS_OK;
        }
        /* v0.7.0's options, defaults left out; the read-back in
         * yrig__bytes() refuses one on a family that has none */
        if (ok && ro->eye.clock == YRIG_CLOCK_SDK) ok = yrig__set_str(a, opt, "clock", "sdk");
        if (ok && ro->eye.max_width_ns >= 0) ok = yrig__set_secs(a, opt, "max_width_s", ro->eye.max_width_ns);
        if (ok && ro->eye.tcp) ok = yjs_set(a, opt, "tcp", yjs_new(a, YJS_TRUE)) == YJS_OK;
        /* v0.9.0: true is the default, left out */
        if (ok && ro->eye.edf_off) ok = yjs_set(a, opt, "edf", yjs_new(a, YJS_FALSE)) == YJS_OK;
        /* v0.11.0: one string a line, empty lines left out as ysp/eye.h
         * does */
        if (ok && ro->eye.commands[0]) ok = yrig__set_lines(a, opt, "commands", ro->eye.commands);
        if (ok && ro->eye.restore[0]) ok = yrig__set_lines(a, opt, "restore", ro->eye.restore);
        if (ok && ro->dpx.model[0]) ok = yrig__set_str(a, opt, "model", ro->dpx.model);
        if (ok && ro->dpx.din_set) {
            yjs_value* dn = yjs_new(a, YJS_OBJECT);
            ok = dn && yjs_set(a, dn, "box", yjs_new_int(a, ro->dpx.box_bits)) == YJS_OK &&
                 yjs_set(a, dn, "sync", yjs_new_int(a, ro->dpx.sync_bits)) == YJS_OK &&
                 yjs_set(a, dn, "active_low", yjs_new_int(a, ro->dpx.active_low)) == YJS_OK && yjs_set(a, opt, "din", dn) == YJS_OK;
        }
        if (ok && ro->dpx.debounce) ok = yjs_set(a, opt, "debounce", yjs_new(a, YJS_TRUE)) == YJS_OK;
        if (ok && ro->dpx.pixel_mode != YRIG_PIXEL_OFF) {
            static const char* const pm[4] = { "off", "rgb", "gb", "b" };
            ok = ro->dpx.pixel_mode > 0 && ro->dpx.pixel_mode <= YRIG_PIXEL_B && yrig__set_str(a, opt, "pixel_mode", pm[ro->dpx.pixel_mode]);
        }
        if (ok && ro->dpx.rear) ok = yjs_set(a, opt, "rear", yjs_new(a, YJS_TRUE)) == YJS_OK;
        if (ok && ro->dpx.ceiling) ok = yjs_set(a, opt, "ceiling", yjs_new(a, YJS_TRUE)) == YJS_OK;
        /* v0.8.0's webcam options; one dimension set alone is written so
         * that the read-back refuses it */
        if (ok && (ro->eye.cam_w || ro->eye.cam_h)) {
            yjs_value* wh = yjs_new(a, YJS_ARRAY);
            ok = wh && yjs_push(a, wh, yjs_new_int(a, ro->eye.cam_w)) == YJS_OK && yjs_push(a, wh, yjs_new_int(a, ro->eye.cam_h)) == YJS_OK &&
                 yjs_set(a, opt, "camera_size", wh) == YJS_OK;
        }
        if (ok && ro->eye.threads) ok = yjs_set(a, opt, "threads", yjs_new_int(a, ro->eye.threads)) == YJS_OK;
        if (ok && ro->eye.workers) ok = yjs_set(a, opt, "workers", yjs_new_int(a, ro->eye.workers)) == YJS_OK;
        {
            yjs_value* cl = NULL;
            int c;
            /* ascending: the set's one spelling */
            for (c = 0; ok && c <= YRIG__MAX_CPU; c++) {
                if (!(ro->eye.cpus[c / 64] & ((uint64_t)1 << (c % 64)))) continue;
                if (!cl) ok = (cl = yjs_new(a, YJS_ARRAY)) != NULL;
                if (ok) ok = yjs_push(a, cl, yjs_new_int(a, c)) == YJS_OK;
            }
            if (ok && cl) ok = yjs_set(a, opt, "cpus", cl) == YJS_OK;
        }
        if (ok && opt->n) ok = yjs_set(a, o, "options", opt) == YJS_OK;
        if (ok && ro->pulse_ns >= 0) ok = yrig__set_secs(a, o, "pulse_s", ro->pulse_ns);
        if (ok && ro->latency.set) ok = yjs_set(a, o, "latency", yrig__lb_json(a, &ro->latency, true)) == YJS_OK;
        if (ok && ro->bounds.set) ok = yjs_set(a, o, "bounds", yrig__lb_json(a, &ro->bounds, false)) == YJS_OK;
        if (ok) ok = yjs_set(a, roles, ro->name, o) == YJS_OK;
    }
    if (ok && p->display.set) {
        yjs_value* d = yjs_new(a, YJS_OBJECT);
        ok = d && yrig__set_secs(a, d, "onset_offset_s", p->display.onset_offset_ns);
        if (ok && p->display.calibration[0]) {
            yjs_value* c = yjs_new(a, YJS_OBJECT);
            ok = c && yrig__set_str(a, c, "file", p->display.calibration) && yrig__set_str(a, c, "sha256", p->display.calibration_sha256) &&
                 yjs_set(a, d, "calibration", c) == YJS_OK;
        }
        if (ok && p->display.latency.set) ok = yjs_set(a, d, "latency", yrig__lb_json(a, &p->display.latency, true)) == YJS_OK;
        if (ok) ok = yjs_set(a, root, "display", d) == YJS_OK;
    }
    if (ok && p->view.set) {
        yjs_value* w = yjs_new(a, YJS_OBJECT);
        ok = w && yjs_set(a, w, "distance_mm", yjs_new_double(a, p->view.distance_mm)) == YJS_OK &&
             yjs_set(a, w, "width_mm", yjs_new_double(a, p->view.width_mm)) == YJS_OK &&
             yjs_set(a, w, "width_px", yjs_new_int(a, p->view.width_px)) == YJS_OK && yjs_set(a, root, "view", w) == YJS_OK;
    }
    if (ok && p->audio.set) {
        yjs_value* au = yjs_new(a, YJS_OBJECT);
        ok = au && yrig__set_str(a, au, "device", p->audio.device) && yjs_set(a, root, "audio", au) == YJS_OK;
    }
    if (ok && p->monitor.set) {
        yjs_value* m = yjs_new(a, YJS_OBJECT);
        ok = m != NULL;
        if (ok && p->monitor.name[0]) ok = yrig__set_str(a, m, "name", p->monitor.name);
        if (ok && p->monitor.has_bounds) {
            yjs_value* b = yjs_new(a, YJS_ARRAY);
            ok = b && yjs_push(a, b, yjs_new_int(a, p->monitor.x)) == YJS_OK && yjs_push(a, b, yjs_new_int(a, p->monitor.y)) == YJS_OK &&
                 yjs_push(a, b, yjs_new_int(a, p->monitor.w)) == YJS_OK && yjs_push(a, b, yjs_new_int(a, p->monitor.h)) == YJS_OK &&
                 yjs_set(a, m, "bounds", b) == YJS_OK;
        }
        if (ok) ok = yjs_set(a, root, "monitor", m) == YJS_OK;
    }
    if (p->n_signals < 0 || p->n_signals > YRIG_MAX_SIGNALS) return NULL;
    if (ok && p->n_signals > 0) {
        yjs_value* sgs = yjs_new(a, YJS_OBJECT);
        ok = sgs != NULL;
        for (i = 0; ok && i < p->n_signals; i++) ok = yjs_set(a, sgs, p->signal[i].name, yrig__signal_json(a, &p->signal[i])) == YJS_OK;
        if (ok) ok = yjs_set(a, root, "signals", sgs) == YJS_OK;
    }
    return ok ? root : NULL;
}

YRIG_API size_t yrig_write(const yrig_profile* p, char* buf, size_t cap) {
    yjs_arena a;
    yjs_value* root;
    size_t n = 0;
    if (!p) return 0;
    yjs_arena_init_heap(&a, (size_t)16 << 20);
    root = yrig__json(&a, p);
    if (root) {
        n = yjs_write_mem(root, YJS_WRITE_PRETTY, buf, cap);
        if (n) {
            /* one LF after the value: a text file */
            if (buf && n + 1 < cap) { buf[n] = '\n'; buf[n + 1] = '\0'; }
            else if (buf && cap) buf[cap - 1] = '\0';
            n++;
        }
    }
    yjs_arena_free(&a);
    return n;
}

/* The canonical bytes in a malloc'd buffer, checked by reading them back:
 * a profile that would not load is never written or hashed. */
static char* yrig__bytes(const yrig_profile* p, size_t* n, char* err, size_t cap) {
    size_t need = yrig_write(p, NULL, 0);
    char* b;
    yrig_profile* back;
    int rc;
    if (!need) { yrig__err(err, cap, YRIG_ERR_FORMAT, "the profile has a value its format cannot hold"); return NULL; }
    b = (char*)malloc(need + 1);
    back = (yrig_profile*)malloc(sizeof *back);
    if (!b || !back || yrig_write(p, b, need + 1) != need) {
        free(b);
        free(back);
        yrig__err(err, cap, YRIG_ERR_IO, "out of memory");
        return NULL;
    }
    rc = yrig__parse(back, b, need, NULL, "the profile in memory", err, cap);
    free(back);
    if (rc != YRIG_OK) { free(b); return NULL; }
    *n = need;
    return b;
}

YRIG_API int yrig_hash(const yrig_profile* p, char hex[65]) {
    size_t n;
    char* b;
    if (!hex) return YRIG_ERR_ARG;
    hex[0] = '\0';
    b = yrig__bytes(p, &n, NULL, 0);
    if (!b) return YRIG_ERR_FORMAT;
    yrig__sha_hex(b, n, hex);
    free(b);
    return YRIG_OK;
}

/* Now as "YYYY-MM-DDTHH:MM:SSZ" (days to the civil date, so no gmtime and
 * its shared buffer). */
static void yrig__now_utc(char out[24]) {
    int64_t t = (int64_t)time(NULL), days = t / 86400, sec = t % 86400, z, era, doe, yoe, y, doy, mp, d, m;
    if (sec < 0) { sec += 86400; days--; }
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(out, 24, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int)y, (int)m, (int)d, (int)(sec / 3600), (int)(sec / 60 % 60), (int)(sec % 60));
}

YRIG_API int yrig_save_file(yrig_profile* p, const char* path, char* err, size_t cap) {
    char* b;
    size_t n, k;
    char dir[1024], why[160];
    int rc;
    if (!p || !path || !path[0]) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_save_file: no path");
    yrig__now_utc(p->written);
    b = yrig__bytes(p, &n, err, cap);
    if (!b) return YRIG_ERR_FORMAT;
    k = strlen(path);
    if (k >= sizeof dir) { free(b); return yrig__err(err, cap, YRIG_ERR_ARG, "%s: path too long", path); }
    memcpy(dir, path, k + 1);
    while (k > 0 && dir[k - 1] != '/' && dir[k - 1] != '\\') k--;
    if (k > 1) {
        dir[k - 1] = '\0';
        if (!yrig__mkdirs(dir)) { free(b); return yrig__err(err, cap, YRIG_ERR_IO, "%s: cannot make the folder", dir); }
    }
    rc = yrig__write_file(path, b, n, why, sizeof why);
    free(b);
    if (rc != YRIG_OK) return yrig__err(err, cap, rc, "%s: %s", path, why[0] ? why : "cannot write it");
    return YRIG_OK;
}

YRIG_API int yrig_save(yrig_profile* p, const char* name, char* err, size_t cap) {
    char dir[512], path[600];
    if (yrig_dir(dir, sizeof dir) != YRIG_OK)
        return yrig__err(err, cap, YRIG_ERR_FOLDER,
                         "no rig folder: the config folder is missing, or another user can write it (ysp/rt.h yrt_user_dir)");
    if (yrig_path(dir, name, path, sizeof path) != YRIG_OK)
        return yrig__err(err, cap, YRIG_ERR_ARG, "\"%.40s\" is not a profile name (1 to 63 of A-Z a-z 0-9 _ -)", name ? name : "");
    return yrig_save_file(p, path, err, cap);
}

YRIG_API yrig_role* yrig_find(const yrig_profile* p, const char* role) {
    int i;
    if (!p || !role) return NULL;
    for (i = 0; i < p->n_roles && i < YRIG_MAX_ROLES; i++)
        if (strcmp(p->role[i].name, role) == 0) return (yrig_role*)&p->role[i];
    return NULL;
}

YRIG_API yrig_role* yrig_add(yrig_profile* p, const char* role) {
    yrig_role* r = yrig_find(p, role);
    if (r) return r;
    if (!p || !yrig__name_ok(role, 31, true) || p->n_roles >= YRIG_MAX_ROLES) return NULL;
    r = &p->role[p->n_roles++];
    memset(r, 0, sizeof *r);
    yrig__copy(r->name, sizeof r->name, role, strlen(role));
    r->ftdi_latency_ns = -1;
    r->pulse_ns = -1;
    r->eye.max_width_ns = -1;
    return r;
}

/* Whether an eye signal reads the role (v0.12.0). */
static bool yrig__eye_signal_reads(const yrig_profile* p, const char* role) {
    int i;
    for (i = 0; i < p->n_signals && i < YRIG_MAX_SIGNALS; i++)
        if (p->signal[i].adapter == YRIG_ADAPTER_EYE && strcmp(p->signal[i].role, role) == 0) return true;
    return false;
}

YRIG_API bool yrig_remove(yrig_profile* p, const char* role) {
    yrig_role* r = yrig_find(p, role);
    int i;
    /* the signal would name no role, and the profile would not load */
    if (!r || yrig__eye_signal_reads(p, role)) return false;
    i = (int)(r - p->role);
    memmove(&p->role[i], &p->role[i + 1], (size_t)(p->n_roles - i - 1) * sizeof(yrig_role));
    p->n_roles--;
    return true;
}

YRIG_API int yrig_bind(yrig_profile* p, const char* role, int family, const char* key) {
    yrig_role* r;
    const char* fname;
    char host[64], serial[64];
    int32_t port = 0;
    if (!p || !role || !key || !key[0] || strlen(key) >= sizeof r->key || !yrig_family_name(family)[0]) return YRIG_ERR_ARG;
    /* the key's prefix names the family, or none for a ysp/box.h family */
    if (yrig__key_family(key) != (YRIG__XFAM(family) ? family : 0)) return YRIG_ERR_ARG;
    /* the load's checks, so that a profile that loads binds and a bound
     * one loads (KEYS AND QUOTES): the reader refuses invalid UTF-8 and a
     * raw control byte in every string, and an lsl key gets ysp/net.h's
     * rule, as its fields reach an XPath predicate. A ' reaches no query
     * in another family */
    if (!yjs_utf8_ok(key, strlen(key)) || !yrig__no_ctl(key) || (family == YRIG_FAMILY_LSL && !yrig__lsl_fields_ok(key)))
        return YRIG_ERR_ARG;
    host[0] = serial[0] = '\0';
    if (YRIG__EYE(family) && !yrig__eye_key(family, key, host, &port, serial)) return YRIG_ERR_ARG;
    if (family == YRIG_FAMILY_DPX && strlen(key) >= 80) return YRIG_ERR_ARG;
    r = yrig_find(p, role);
    /* an eye signal reads an eye tracker's gaze: the bound profile must
     * load (v0.12.0) */
    if (r && !YRIG__EYE(family) && yrig__eye_signal_reads(p, role)) return YRIG_ERR_FORMAT;
    if (!r && p->n_roles >= YRIG_MAX_ROLES) return YRIG_ERR_FULL;
    if (!r && !(r = yrig_add(p, role))) return YRIG_ERR_ARG;
    /* another family's button codes mean other buttons, and its pulse may
     * be one ysp/dpx.h cannot send */
    if (family == YRIG_FAMILY_DPX && r->family_id != YRIG_FAMILY_DPX) {
        r->n_buttons = 0;
        if (r->pulse_ns >= 0 && !YRIG__DPX_PULSE_OK(r->pulse_ns)) r->pulse_ns = -1;
    }
    /* commands are in the tracker's own language: another family's mean
     * nothing to it (v0.11.0) */
    if (family != r->family_id) r->eye.commands[0] = '\0';
    fname = yrig_family_name(family);
    yrig__copy(r->family, sizeof r->family, fname, strlen(fname));
    r->family_id = family;
    yrig__copy(r->key, sizeof r->key, key, strlen(key));
    /* the options the new family refuses go; the others stay, as a
     * rebinding to another box of the same wiring keeps its button map */
    if (family != YBOX_MMBTS) r->latched = false;
    if (YRIG__XFAM(family)) {   /* no serial options */
        r->baud = 0;
        r->ftdi_latency_ns = -1;
    }
    if (family == YRIG_FAMILY_LSL || YRIG__EYE(family)) r->pulse_ns = -1;
    if (YRIG__EYE(family)) r->n_buttons = 0;
    memcpy(r->eye.host, host, sizeof host);
    memcpy(r->eye.serial, serial, sizeof serial);
    r->eye.port = port;
    if (family != YRIG_FAMILY_EYELINK) r->eye.clock = YRIG_CLOCK_BRACKET;
    /* the mouse and the webcam have no BRACKET pairs to bound (v0.10.1:
     * kept, the profile written did not load) */
    if (family != YRIG_FAMILY_EYELINK && family != YRIG_FAMILY_PUPIL_NEON && family != YRIG_FAMILY_PUPIL_CORE) r->eye.max_width_ns = -1;
    if (family != YRIG_FAMILY_PUPIL_NEON) r->eye.tcp = false;
    if (family != YRIG_FAMILY_EYELINK) r->eye.edf_off = false;
    if (family != YRIG_FAMILY_EYELINK) r->eye.restore[0] = '\0';
    if (family == YRIG_FAMILY_WEBCAM) {
        yrig__copy(r->eye.camera, sizeof r->eye.camera, key + YRIG__CAM_PREFIX, strlen(key + YRIG__CAM_PREFIX));
    } else {
        r->eye.camera[0] = '\0';
        r->eye.cam_w = r->eye.cam_h = r->eye.threads = r->eye.workers = 0;
        memset(r->eye.cpus, 0, sizeof r->eye.cpus);
    }
    if (family != YRIG_FAMILY_DPX) memset(&r->dpx, 0, sizeof r->dpx);
    memset(&r->latency, 0, sizeof r->latency);   /* measured on the old device */
    memset(&r->bounds, 0, sizeof r->bounds);
    return YRIG_OK;
}

YRIG_API int yrig_set_option(yrig_profile* p, const char* role, const char* name, const char* value, char* err, size_t cap) {
    yjs_arena a;
    yjs_value *root, *ro, *opt, *v = NULL;
    yjs_error je;
    yjs_opts jo;
    yrig__rd rd;
    yrig_role* r;
    yrig_role* nr;
    yjs_member m;
    size_t k;
    int rc;
    if (!p || !role || !name || !value) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_set_option: NULL");
    if (err && cap) err[0] = '\0';
    if (!(r = yrig_find(p, role))) return yrig__err(err, cap, YRIG_ERR_MISSING, "the profile has no role \"%.40s\"", role);
    if (!yrig__name_ok(name, 31, false)) return yrig__err(err, cap, YRIG_ERR_ARG, "\"%.40s\" is not an option name", name);
    /* the reader's messages; checked here as well because a null for a
     * name the role cannot hold removes nothing, and the reader then
     * passes */
    for (k = 0; yrig__okeys[k] && strcmp(yrig__okeys[k], name) != 0; k++) {}
    if (!yrig__okeys[k])
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "the profile in memory: roles.%s.options: unknown key \"%s\"", r->name, name);
    if (!(yrig__oallow[k] & yrig__fbit(yrig_family_id(r->family))))
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "the profile in memory: roles.%s.options.%s: family %s has no %s", r->name, name,
                         r->family, name);
    /* a profile holds at most YRIG_MAX_BYTES, so a larger value can never
     * be written; below it, a value can still fill the check's arena */
    if (strlen(value) > YRIG_MAX_BYTES)
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s.options.%s: larger than %u bytes, a profile's limit", r->name, name,
                         (unsigned)YRIG_MAX_BYTES);
    nr = (yrig_role*)malloc(sizeof *nr);
    if (!nr) return yrig__err(err, cap, YRIG_ERR_IO, "out of memory");
    yjs_arena_init_heap(&a, (size_t)16 << 20);
#define YRIG__SO_BIG() yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s.options.%s: too large to check (16 MB of parsed JSON)", r->name, name)
    /* the reader's own checks on the role as it would be written, so a
     * setter cannot hold a value the next load refuses */
    root = yrig__json(&a, p);
    ro = root ? yjs_get(yjs_get(root, "roles"), role) : NULL;
    rc = ro ? YRIG_OK : yrig__err(err, cap, YRIG_ERR_FORMAT, "the profile has a value its format cannot hold");
    if (rc == YRIG_OK) {
        memset(&jo, 0, sizeof jo);
        jo.max_depth = 4;
        if (yjs_parse(&a, value, strlen(value), &jo, &v, &je) != YJS_OK) {
            v = NULL;
            /* a bare word is the string itself; broken JSON is refused */
            if (!strchr("{[\"", value[strspn(value, " \t\r\n")]) || !value[strspn(value, " \t\r\n")])
                v = yjs_new_stringz(&a, value);
            else if (je.code == YJS_ERR_NOMEM) rc = YRIG__SO_BIG();
            else rc = yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s.options.%s: column %u: %s", r->name, name, (unsigned)je.column, je.msg);
        }
    }
    if (rc == YRIG_OK) {
        opt = yjs_get(ro, "options");
        if (!opt && v && v->type != YJS_NULL && ((opt = yjs_new(&a, YJS_OBJECT)) == NULL || yjs_set(&a, ro, "options", opt) != YJS_OK)) opt = NULL;
        /* the arena's limit, not the machine's memory: the value's fault */
        if (!v || (!opt && v->type != YJS_NULL)) rc = YRIG__SO_BIG();
        else if (v->type != YJS_NULL) rc = yjs_set(&a, opt, name, v) == YJS_OK ? YRIG_OK : YRIG__SO_BIG();
        else if (opt)
            for (k = 0; k < opt->n; k++)
                if (strcmp(opt->u.members[k].key, name) == 0) {
                    memmove(&opt->u.members[k], &opt->u.members[k + 1], (opt->n - k - 1) * sizeof(yjs_member));
                    opt->n--;
                    break;
                }
    }
    if (rc == YRIG_OK) {
        memset(&rd, 0, sizeof rd);
        rd.what = "the profile in memory";
        rd.err = err;
        rd.cap = cap;
        memset(&m, 0, sizeof m);
        m.key = r->name;
        m.key_len = (uint32_t)strlen(r->name);
        m.value = ro;
        memset(nr, 0, sizeof *nr);
        rc = yrig__role(&rd, &m, nr);
    }
    yjs_arena_free(&a);
#undef YRIG__SO_BIG
    if (rc == YRIG_OK) {
        /* the options only: the key, family and loopbacks stay as they
         * are, so an edited key still meets yrig_eye_desc()'s check */
        r->baud = nr->baud;
        r->latched = nr->latched;
        r->ftdi_latency_ns = nr->ftdi_latency_ns;
        r->n_buttons = nr->n_buttons;
        memcpy(r->buttons, nr->buttons, sizeof r->buttons);
        r->eye.clock = nr->eye.clock;
        r->eye.max_width_ns = nr->eye.max_width_ns;
        r->eye.tcp = nr->eye.tcp;
        r->eye.edf_off = nr->eye.edf_off;
        memcpy(r->eye.commands, nr->eye.commands, sizeof r->eye.commands);
        memcpy(r->eye.restore, nr->eye.restore, sizeof r->eye.restore);
        r->eye.cam_w = nr->eye.cam_w;
        r->eye.cam_h = nr->eye.cam_h;
        r->eye.threads = nr->eye.threads;
        r->eye.workers = nr->eye.workers;
        memcpy(r->eye.cpus, nr->eye.cpus, sizeof r->eye.cpus);
        r->dpx = nr->dpx;
    }
    free(nr);
    return rc;
}

YRIG_API double yrig_ppd(const yrig_profile* p) {
    if (!p || !p->view.set || !(p->view.width_mm > 0.0) || !(p->view.distance_mm > 0.0) || p->view.width_px < 1) return 0.0;
    /* ysp/gfx.h's YGFX_DEG scale, the same expression: one factor, exact
     * at the center, where a degree spans distance * tan(1 deg) mm */
    return (double)p->view.width_px / p->view.width_mm * p->view.distance_mm * tan(3.14159265358979323846 / 180.0);
}

/* The setters put the value through the reader on a tree built in memory,
 * so a value the load would refuse is refused here with its message. */
YRIG_API int yrig_set_audio(yrig_profile* p, const char* device, char* err, size_t cap) {
    yjs_arena a;
    yjs_value* o;
    yrig__rd r;
    yrig_audio au;
    int rc = YRIG_ERR_IO;
    if (!p) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_set_audio: NULL");
    if (err && cap) err[0] = '\0';
    if (!device || !device[0]) {
        memset(&p->audio, 0, sizeof p->audio);
        return YRIG_OK;
    }
    memset(&r, 0, sizeof r);
    r.what = "the rig profile";
    r.err = err;
    r.cap = cap;
    memset(&au, 0, sizeof au);
    yjs_arena_init_heap(&a, (size_t)1 << 16);
    o = yjs_new(&a, YJS_OBJECT);
    if (o && yjs_set(&a, o, "device", yjs_new_stringz(&a, device)) == YJS_OK) rc = yrig__audio(&r, o, &au);
    else yrig__err(err, cap, rc, "out of memory");
    yjs_arena_free(&a);
    if (rc == YRIG_OK) p->audio = au;
    return rc == YRIG_ERR_FORMAT ? YRIG_ERR_ARG : rc;
}

YRIG_API int yrig_set_monitor(yrig_profile* p, const char* name, const int32_t* bounds, char* err, size_t cap) {
    yjs_arena a;
    yjs_value* o;
    yrig__rd r;
    yrig_monitor m;
    int rc = YRIG_ERR_IO, ok, k;
    if (!p) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_set_monitor: NULL");
    if (err && cap) err[0] = '\0';
    if ((!name || !name[0]) && !bounds) {
        memset(&p->monitor, 0, sizeof p->monitor);
        return YRIG_OK;
    }
    memset(&r, 0, sizeof r);
    r.what = "the rig profile";
    r.err = err;
    r.cap = cap;
    memset(&m, 0, sizeof m);
    yjs_arena_init_heap(&a, (size_t)1 << 16);
    o = yjs_new(&a, YJS_OBJECT);
    ok = o != NULL;
    if (ok && name && name[0]) ok = yjs_set(&a, o, "name", yjs_new_stringz(&a, name)) == YJS_OK;
    if (ok && bounds) {
        yjs_value* b = yjs_new(&a, YJS_ARRAY);
        ok = b != NULL;
        for (k = 0; ok && k < 4; k++) ok = yjs_push(&a, b, yjs_new_int(&a, bounds[k])) == YJS_OK;
        if (ok) ok = yjs_set(&a, o, "bounds", b) == YJS_OK;
    }
    if (ok) rc = yrig__monitor(&r, o, &m);
    else yrig__err(err, cap, rc, "out of memory");
    yjs_arena_free(&a);
    if (rc == YRIG_OK) p->monitor = m;
    return rc == YRIG_ERR_FORMAT ? YRIG_ERR_ARG : rc;
}

YRIG_API yrig_signal* yrig_find_signal(const yrig_profile* p, const char* name) {
    int i;
    if (!p || !name) return NULL;
    for (i = 0; i < p->n_signals && i < YRIG_MAX_SIGNALS; i++)
        if (strcmp(p->signal[i].name, name) == 0) return (yrig_signal*)&p->signal[i];
    return NULL;
}

YRIG_API yrig_signal* yrig_add_signal(yrig_profile* p, const char* name) {
    yrig_signal* s = yrig_find_signal(p, name);
    if (s) return s;
    if (!p || !yrig__name_ok(name, 31, true) || p->n_signals < 0 || p->n_signals >= YRIG_MAX_SIGNALS) return NULL;
    s = &p->signal[p->n_signals++];
    memset(s, 0, sizeof *s);
    yrig__copy(s->name, sizeof s->name, name, strlen(name));
    s->per_count[0] = s->per_count[1] = 1.0;
    s->late_ns = -1;
    return s;
}

YRIG_API bool yrig_remove_signal(yrig_profile* p, const char* name) {
    yrig_signal* s = yrig_find_signal(p, name);
    int i;
    if (!s) return false;
    i = (int)(s - p->signal);
    memmove(&p->signal[i], &p->signal[i + 1], (size_t)(p->n_signals - i - 1) * sizeof(yrig_signal));
    p->n_signals--;
    return true;
}

/* Pixels per unit of a display unit; 0 for another unit or with no view. */
static double yrig__px_per(const yrig_profile* p, int units) {
    if (units == YRIG_UNITS_DISPLAY_PX) return 1.0;
    if (!p || !p->view.set || !(p->view.width_mm > 0.0) || p->view.width_px < 1) return 0.0;
    if (units == YRIG_UNITS_DISPLAY_CM) return 10.0 * (double)p->view.width_px / p->view.width_mm;
    if (units == YRIG_UNITS_DISPLAY_DEG) return yrig_ppd(p);
    return 0.0;
}

YRIG_API double yrig_units_factor(const yrig_profile* p, int from, int to) {
    double a, b;
    if (from < 1 || from > 5 || to < 1 || to > 5) return 0.0;
    /* the same units need no view, and the factor is exactly 1 */
    if (from == to) return 1.0;
    a = yrig__px_per(p, from);
    b = yrig__px_per(p, to);
    return a > 0.0 && b > 0.0 ? a / b : 0.0;
}

YRIG_API int yrig_store_loopback(const char* dir, const void* data, size_t n, char sha_hex[65], char* err, size_t cap) {
    char sub[600], path[700];
    int rc;
    if (!dir || !dir[0] || (!data && n) || !sha_hex) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_store_loopback: NULL");
    yrig__sha_hex(data, n, sha_hex);
    if (snprintf(sub, sizeof sub, "%s" YRIG__SEP "loopback", dir) >= (int)sizeof sub) return yrig__err(err, cap, YRIG_ERR_ARG, "path too long");
    if (!yrig__mkdirs(sub)) return yrig__err(err, cap, YRIG_ERR_IO, "%s: cannot make the folder", sub);
    snprintf(path, sizeof path, "%s" YRIG__SEP "%s.txt", sub, sha_hex);
    {
        char why[160];
        rc = yrig__write_file(path, data, n, why, sizeof why);
        if (rc != YRIG_OK) return yrig__err(err, cap, rc, "%s: %s", path, why[0] ? why : "cannot write it");
    }
    return YRIG_OK;
}

/* ======================================================================= *
 *  BINDING
 * ======================================================================= */

YRIG_API int yrig_desc(const yrig_profile* p, const char* role, ydev_desc* d, char* err, size_t cap) {
    const yrig_role* r;
    int fam;
    if (!p || !role || !d) return yrig__err(err, cap, YRIG_ERR_ARG, "yrig_desc: NULL");
    r = yrig_find(p, role);
    if (!r) return yrig__err(err, cap, YRIG_ERR_MISSING, "the rig profile \"%s\" has no role \"%.31s\"", p->rig, role);
    /* by its name, which is what the file holds */
    fam = yrig__family_id(r->family);
    if (!fam || !r->key[0]) return yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s: no device is bound", r->name);
    if (fam == YRIG_FAMILY_LSL)
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s is an LSL stream: start it with ysp/net.h and the role's key",
                         r->name);
    if (YRIG__EYE(fam))
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s is an eye tracker (%s): open it with ysp/eye.h (yrig_eye_desc())", r->name,
                         r->family);
    if (fam == YRIG_FAMILY_DPX)
        return yrig__err(err, cap, YRIG_ERR_FORMAT, "roles.%s is a VPixx device: open it with ysp/dpx.h (yrig_dpx_desc())", r->name);
    d->role = r->name;
    d->family = fam;
    d->key = r->key;
    d->baud = r->baud;
    d->latched = r->latched;
    if (r->pulse_ns >= 0) d->pulse_ns = r->pulse_ns;
    return YRIG_OK;
}

YRIG_API bool yrig_open_device(ydev_device* dev, const yrig_profile* p, const char* role, const ydev_desc* base) {
    ydev_desc d;
    char msg[sizeof dev->err];
    if (!dev) return false;
    if (base) d = *base;
    else memset(&d, 0, sizeof d);
    /* a refusal before the open goes where an open's message goes, so the
     * caller reads one place */
    if (yrig_desc(p, role, &d, dev->err, sizeof dev->err) != YRIG_OK) return false;
    if (!ydev_open(dev, &d)) {
        snprintf(msg, sizeof msg, "%s", ydev_error(dev));
        yrig__err(dev->err, sizeof dev->err, YRIG_ERR_ARG, "roles.%.31s: %s", role, msg);
        return false;
    }
    return true;
}

/* Tier 1 with the role's bounds when they checked and fam maps a device
 * clock; else tier UNKNOWN. */
static yin_source yrig__tier(const yrig_role* r, int fam, yin_source s) {
    /* lsl: the sender's clock, mapped by ysp/net.h; eye trackers and dpx:
     * the device's clock, mapped by ysp/eye.h's and ysp/dpx.h's fits. Not
     * mouse (synthetic gaze, tier SIM at the source) and not webcam (SDL's
     * capture stamp moved by one offset, no fit; on three of SDL's paths
     * the acquisition time: docs/eye.md, "Webcam: decisions") */
    bool clock = (YRIG__XFAM(fam) && fam != YRIG_FAMILY_MOUSE && fam != YRIG_FAMILY_WEBCAM) ||
                 (fam >= 1 && fam <= YBOX_FAMILY_LAST && (ybox_caps(fam) & YBOX_CAP_IN));
    /* the emulation's own tier: UNKNOWN would hide that no eye was measured */
    if (fam == YRIG_FAMILY_MOUSE && s.tier == YIN_TIER_SIM && r && yrig__family_id(r->family) == fam) return s;
    s.tier = (uint8_t)YIN_TIER_UNKNOWN;
    s.lo_ns = s.hi_ns = 0;
    if (r && r->bounds.set && r->bounds.check == YRIG_CHECK_OK && clock && yrig__family_id(r->family) == fam) {
        /* ysp/input.h's tier 1: a device clock whose fit a loopback checked */
        s.tier = (uint8_t)YIN_TIER_1;
        s.lo_ns = r->bounds.lo_ns;
        s.hi_ns = r->bounds.hi_ns;
        s.note = "ysp_rig: bounds from a loopback the rig profile names, checked by SHA-256";
    } else {
        s.note = "ysp_rig: no checked loopback for this role: tier UNKNOWN";
    }
    return s;
}

YRIG_API yin_source yrig_source(const yrig_profile* p, const ydev_device* dev) {
    yin_source s;
    memset(&s, 0, sizeof s);
    if (!dev) return s;
    return yrig__tier(dev->d.role && p ? yrig_find(p, dev->d.role) : NULL, dev->d.family, ydev_source(dev));
}

YRIG_API yin_source yrig_source_role(const yrig_profile* p, const char* role, yin_source src) {
    const yrig_role* r = p && role ? yrig_find(p, role) : NULL;
    return yrig__tier(r, r ? yrig__family_id(r->family) : 0, src);
}

#ifdef __cplusplus
}
#endif

#endif /* YSP_RIGFILE_IMPLEMENTATION_GUARD */
#endif /* YSP_RIGFILE_IMPLEMENTATION */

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
