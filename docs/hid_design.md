# ysp/hid.h: design

Status: proposal, 2026-12-15. Nothing in this page is built.
`include/ysp/hid.h` does not exist. This page is the plan for it: what it
does, its API, the OS calls on each platform, how to measure it and how
to test it. A later worker implements from it; where the built header and
this page disagree, the header and its manual (`docs/hid.md`) win.

The basis: `docs/devices_spec.md` (sections 4.2, 4.4, 4.6, 4.8, 10.1, 13
and 14.1, row 9), `ysp/serial.h` v0.7.1 and `docs/serial.md`, `ysp/box.h`
v0.3.1, `ysp/device.h` v0.5.2, `ysp/input.h` v0.7.0, `ysp/rt.h` v0.10.3,
`ysp/rigfile.h` v0.9.0, and `firmware/ysp_echo/`.

No HID device was opened for this page, and no number in it was measured
for it. A number from another source carries its source. "Unverified"
marks a statement that was not checked against a primary source (an OS
header, a manual, source code). "TBD" marks a number that a measurement
in section 6 must supply.

## Summary

- **What.** `ysp/hid.h` (prefix `yhid_`) is a transport for
  vendor-defined HID devices: a Teensy in Raw HID mode, a response pad in
  its generic HID mode. It lists HID collections with their match keys,
  opens one by key or path, reads its input reports on a reader thread
  with a HOST stamp and a sequence number, and writes output and feature
  reports. It depends on `ysp/rt.h` only.
- **What not.** Keyboards, mice, pens and touch stay with `ysp/screen.h`
  and SDL. Gamepads stay with SDL. No report-descriptor input mapping, no
  libusb, no Bluetooth transport of its own.
- **Stamps.** On Windows and Linux the stamp is the reader's clock read
  after the OS read returns: the OS gives no time per report. On macOS the
  stamp is the HID driver's time of arrival, from
  `IOHIDDeviceRegisterInputReportWithTimeStampCallback`. All three are
  tier UNKNOWN until a loopback (devices_spec 4.4).
- **Into the device layer.** `ysp/device.h` gets a HID transport through
  glue (as its parallel-port route), and runs `ysp/hid.h` in manual mode
  on its own reader thread, so an instance keeps one thread. A
  `ysp/box.h` decoder takes one report per call with that report's stamp.
- **First measurement.** A Teensy 4.0 with `firmware/ysp_hid_echo/`
  against the same board with `firmware/ysp_echo/` over CDC, on the same
  host, on the same day, idle and with a bulk load on the same host
  controller. Interrupt and bulk transfers trade a bounded poll for
  throughput, so the answer is a rule for events and one for streams, not
  one winner (section 6.2). Both firmware sides are written; the numbers
  are TBD.

## 1. Scope and non-goals

In scope:

| Item | Why |
|---|---|
| Vendor-defined top-level collections (usage page 0xFF00 to 0xFFFF) | devices_spec 10.1, "HID vendor devices": Teensy raw HID, HID-mode pads, with decoders in `ysp/box.h` |
| Other non-system collections, opt-in (`desc.allow_any_usage`) | A pad that reports on a page such as consumer controls has no other path. The default refuses them, so a gamepad does not open here by mistake |
| Input reports, output reports, feature reports | The three report types of every OS HID API (section 5) |
| Enumeration with the devices_spec 4.6 key, `hid:<vid>:<pid>:<serial>:<usage page>:<usage>:<interface>` | A role binds by key; ports and paths change at a replug |
| A HOST stamp per report, a sequence number, loss counts | devices_spec 4.4 (HOST) and principle 2 (the stamp states its evidence) |

Not in scope:

| Not done | Why |
|---|---|
| Keyboards, mice, pens, touch screens, touchpads | Windows opens these collections exclusively for system use (Microsoft's [table](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/top-level-collections-opened-by-windows-for-system-use): mouse 0x01/0x01 to 0x02, keyboard 0x01/0x06 to 0x07, pens and touch on page 0x0D, all "Exclusive"). `ysp/screen.h` already reads keyboards and mice per device with OS stamps (Raw Input, IOHIDManager, evdev). `yhid_open()` refuses these collections on every platform, so a key that works on Linux does not fail only on Windows |
| Gamepads and joysticks (0x01/0x04 to 0x05) | SDL's gamepad layer maps them (`ysp/screen.h` `desc.gamepads`, devices_spec 4.2). They open here only with `allow_any_usage` |
| A generic input mapping from the report descriptor (buttons and axes to events) | The decoder is code with a test on captured bytes (devices_spec 13, "a device description language"). The header parses the descriptor only for report lengths, report IDs and the top-level usages (section 3.6) |
| Raw USB through libusb or WinUSB | devices_spec 13: it needs a driver replacement on Windows |
| Bluetooth and BLE as transports of their own | devices_spec 13. A Bluetooth HID device that the OS lists is listed here with `bus` = BLUETOOTH and opens like any other, as a HOST device whose tier only a loopback can give |
| Hotplug notification | The device layer retries an open every `retry_ns` (1 s) by key (devices_spec 4.7). A notification API (udev monitor, `RegisterDeviceNotification`, IOHIDManager matching) is a later option, if a measurement shows the retry costs too much |
| Records in a `yrt_ring` | `ysp/device.h` logs the lifecycle of an instance. `ysp/hid.h` keeps counters (section 4.5). A standalone record source (`YRT_SRC_HID`) is open question 7 |
| WebHID in the web player | devices_spec 13 |

## 2. Prior art

| Tool | What it does | Copy | Avoid |
|---|---|---|---|
| [hidapi](https://github.com/libusb/hidapi) (libusb org; backends: Windows `hid.dll`, Linux hidraw, macOS IOHIDManager, and libusb) | `hid_enumerate`, `hid_open_path`, `hid_read_timeout`, `hid_write`, feature and input-report get and set | Windows: interface list through `CM_Get_Device_Interface_ListW` on `HidD_GetHidGuid`; usages from `HidD_GetPreparsedData` and `HidP_GetCaps`; `CreateFileW` with `FILE_FLAG_OVERLAPPED` and a retry without access bits for system collections ([windows/hid.c](https://github.com/libusb/hidapi/blob/master/windows/hid.c)). Linux: `HID_ID`, `HID_NAME`, `HID_UNIQ` from `<syspath>/device/uevent`; usages from `<syspath>/device/report_descriptor`, one record per top-level usage pair ([linux/hid.c](https://github.com/libusb/hidapi/blob/master/linux/hid.c)). macOS: a reader thread with its own run loop, which every input report needs ([mac/hid.c](https://github.com/libusb/hidapi/blob/master/mac/hid.c)) | No time on a report anywhere in its API. The caller's thread does the read, so a stamp taken after `hid_read` measures the caller's poll. macOS: it seizes the device by default (`hid_init` calls `hid_darwin_set_open_exclusive(1)`, "Backward compatibility"), its input ring holds 30 reports (`num_input_buffers = 30`) and drops the oldest when full (`src/core/hidapi_input_ring.h`, "Drop-oldest-when-full semantics"; release 0.14.0 dropped the oldest above 30 too), silently. Windows: one outstanding read; `HidD_SetNumInputBuffers(64)`. Linux: `hid_set_num_input_buffers` range-checks and does nothing. Report ID 0 conventions differ per backend (a leading 0x00 byte stripped on Windows reads, stripped before `IOHIDDeviceSetReport` on macOS, kept on Linux) |
| SDL's copy of hidapi ([src/hidapi](https://github.com/libsdl-org/SDL/tree/main/src/hidapi)) | The upstream tree vendored, with SDL glue per platform (`SDL_hidapi_linux.h`, `_mac.h`, `_windows.h`), behind `SDL_hid_*` | Nothing beyond hidapi | The same gaps. `ysp/hid.h` cannot use it anyway: headers in `include/ysp` stay dependency-free. Whether `SDL_hid_*` gives a time per report was not read (unverified; upstream hidapi's API has no field for one) |
| Psychtoolbox [PsychHID](http://psychtoolbox.org/docs/PsychHID) (`PsychHIDReceiveReports.c`) | `ReceiveReports`, `GiveMeReports`, `SetReport`, `GetReport`; hidapi as the backend on Linux and Windows, Apple's HID Utilities on macOS | A preallocated report buffer per device (`optionsMaxReports = 10000`, `optionsMaxReportSize = 65`) | Linux and Windows: reports move from the OS only during `ReceiveReports` calls, which call `hid_read()` in a loop for `optionsSecs` (default 0.010), and the time is `PsychGetPrecisionTimerSeconds()` after `hid_read()` returns. A report that waited in the OS queue gets the time of the poll. A full buffer drops the newest report ("for now, we'll just ignore the new one"). macOS uses the legacy `IOHIDDeviceInterface122` and stamps in the callback, not with the driver's time ([source](https://github.com/Psychtoolbox-3/Psychtoolbox-3/blob/master/PsychSourceGL/Source/Common/PsychHID/PsychHIDReceiveReports.c)) |
| PsychoPy ioHub | One process per device (devices_spec 2.1 and 13) | nothing | Its HID paths were not read for this page |
| `ysp/screen.h` raw mice on macOS (v0.16.1, docs/screen.md "Raw mice") | IOHIDManager on a thread of its own, `IOHIDValueGetTimeStamp` per value | The stamp is the HID driver's time in mach ticks, which is the ysp_rt clock on macOS; measured: the callback came 55 us (min), 122 us (median), 266 us (p99), 486 us (max) after it (M2 Mac mini, one Dell MS116 at 125 Hz). The rules for stale and late stamps | IOKit's cached element values with old stamps: a report callback has no such cache, which is one reason to use it here (section 5.3) |

What the survey settles:

1. **A reader thread, not the caller's poll.** PsychHID's and hidapi's
   stamps are the caller's poll time. The OS queues are short (section
   5): Linux keeps 63 reports per open file, Windows 32 by default. A
   blocked reader that wakes on each report gives the stamp that is
   closest to arrival without an OS time, and keeps the OS queue empty.
2. **Loss must be counted, and only the device can count all of it.**
   hidraw and hidapi's macOS ring drop reports silently. Windows says
   nothing either. `ysp/hid.h` counts what it drops itself; a report
   counter in the device's reports (the echo firmware has one) counts the
   OS's drops.
3. **Never seize by default** (hidapi on macOS does). `desc.exclusive`
   asks for it.
4. **One report ID convention on every platform.** The API takes and
   gives the report ID as a separate field and the payload without it
   (section 3.4).

## 3. Decisions

### 3.1 Name and dependencies

`ysp/hid.h`, prefix `yhid_` and `YHID_`, implementation macro
`YSP_HID_IMPLEMENTATION`. `yhid_` is free in the README Prefix column and
follows the rule "short while unique" (docs/conventions.md, Names). It
requires `ysp/rt.h` (the clock, `yrt_thread_elevate()`, the unit macros)
and nothing else. Copy two files, as for `ysp/serial.h`.

On macOS the header loads IOKit and CoreFoundation at run time
(`dlopen` and `dlsym`), as `ysp/screen.h` does for its IOHIDManager
(`yscr__mac_sym`). Then a user links no framework flag. `ysp/serial.h`
leaves USB fields out on macOS for the same reason (its "Enumeration, per
platform"); `ysp/hid.h` cannot, because IOKit is the only HID API there.

### 3.2 Who owns the reader thread

Two needs pull apart:

- devices_spec 4.8: one reader thread per device instance, owned by
  `ysp/device.h`.
- macOS delivers input reports only to a run loop that runs, so a reader
  on macOS needs a thread that runs one. A standalone user (a bench, a
  script) wants reports without writing that thread.

Decision: `yhid_open()` starts one reader thread per device by default.
`desc.manual` starts none; the caller then calls `yhid_pump()` from its
own thread, which does one OS read cycle there (on macOS: runs the
device's run loop source on the calling thread for up to the timeout).
In manual mode the thread that calls `yhid_open()` must be the thread
that pumps, because macOS schedules the device on that thread's run loop.
`ysp/device.h` calls its transport's `open` and `read` on its reader
thread (ydev_transport's comment: "Every function is called on the reader
thread except interrupt"), so its glue uses manual mode and an instance
keeps one thread. This matches `ysp/device.h` and `ysp/net.h`, whose
manual mode is the form without a thread (docs/conventions.md, Threads);
there is no `YHID_NO_THREADS` macro.

The reader thread is made with explicit SCHED_OTHER attributes and then
calls `yrt_thread_elevate()` itself unless `desc.no_elevate`, as
`ysp/eye.h` does (CLAUDE.md, "Linux real-time priority": an inherited
SCHED_FIFO on a busy thread froze the Linux rig). The reader blocks, so
an elevated reader does not spin.

### 3.3 The ring: in this header, single producer, drop the newest

Each open device has one ring of report slots. The reader is its only
producer; the consumer role (`yhid_read()`, `yhid_drain()`) is its only
consumer. So the ring is single-producer, single-consumer and needs no
lock on its fast path. Not `yrt_ring`: a `yrt_ring` record is 64 bytes
with a 40-byte payload, a Teensy report is 64 bytes, and `yrt_ring` is
multi-producer, which costs a ticket counter that one producer does not
need.

When the ring is full the reader drops the new report and counts it
(`ring_drops`), and `seq` still advances. So:

- the consumer sees the gap as a jump in `seq`, at the place where it
  happened;
- the producer never writes the consumer's index, so the ring stays
  lock-free with plain acquire and release on two indices;
- the oldest report in the ring, often the press that a response rule
  waits for, is never overwritten.

hidraw makes the same choice in the kernel (section 5.2); hidapi's macOS
ring makes the other one.

### 3.4 Report IDs

A report is (`id`, payload). `id` is 0 when the device numbers no reports.
The payload never holds the ID byte. On write, the header adds the byte
where the OS wants it:

| Platform | Input read | Output and feature write |
|---|---|---|
| Windows | `ReadFile` always gives a leading byte, 0 for an unnumbered device (hidapi strips it: "Windows sticks a report number (0x0) on the beginning") | The buffer starts with the ID byte, 0 when unnumbered, and has `OutputReportByteLength` or `FeatureReportByteLength` bytes |
| Linux hidraw | The first byte is the report number "on a device which uses numbered reports" ([hidraw.html](https://docs.kernel.org/hid/hidraw.html)); otherwise no ID byte | "The first byte of the buffer passed to write() should be set to the report number" (same page), 0 when unnumbered |
| macOS | The callback gets `reportID` as an argument. Whether the report bytes also start with it for a numbered device is unverified; the implementation checks it on the first numbered device (or a uhid twin on Linux, which does not answer it) | `IOHIDDeviceSetReport(device, type, reportID, report, length)`: the ID is an argument |

Why not hidapi's form (the first byte is the ID, 0 when there is none):
every caller then writes a byte that means nothing on most devices, and
each backend strips or keeps it differently (section 2). A separate field
has one meaning.

### 3.5 Clocks

- **Stamps** read `yrt_now_ns()`, or `desc.now` when set (a test's
  clock). A stamp feeds a record and a plan, so it is on the clock that
  `ysp/rt.h` reports (docs/rt.md, "Virtual clock", COSTS).
- **Timeouts and waits** (`yhid_read()`'s wait, the write and feature
  timeouts, `yhid_pump()`'s cycle) end on `yrt_real_ns()`. A wait for a
  real device must not end on a clock that stands still while the
  virtual clock's driver waits. `ysp/eye.h` v0.6.2 fixed that hang
  (its reader spun forever on a connect that did not complete).
- **The real backends refuse to open on the virtual clock**
  (`yrt_is_virtual()`), as `ysp/screen.h` and `ysp/audio.h` refuse a
  real device there. The fake backend (section 7.3) opens on it, and with
  `desc.manual` and `desc.now` a test repeats exactly.

### 3.6 The report descriptor parser

The header reads the report descriptor (Linux: `HIDIOCGRDESC` or
`<syspath>/device/report_descriptor`; Windows and macOS give the same
facts through `HidP_GetCaps` and IOKit properties, so the parser runs
there only in tests). It extracts:

- each top-level collection's usage page and usage (Application
  collections at depth 0);
- whether the device uses report IDs;
- the longest input, output and feature report payload, per report ID,
  from Report Size times Report Count of each main item.

It walks short items only (a long item is skipped by its size byte), keeps
a fixed stack of 8 global-item frames (Push and Pop), and never
allocates. It is a parser of bytes from a device, so it gets a fuzz
target (`tests/fuzz/hid_fuzz.c`). It does not map usages to events.

### 3.7 Unplug and replug

The header does not reconnect. On unplug the reader stops reading, sets
the state to GONE and wakes the consumer. `yhid_read()` and
`yhid_drain()` give the reports still in the ring, then return
`YHID_ERR_DISCONNECTED`, never 0, so a long wait cannot spin on a dead
device (docs/serial.md, "Disconnect mapping"). Writes return
`YHID_ERR_DISCONNECTED`. The caller closes the handle and opens again by
key. `ysp/device.h` does this already: LOST, a retry every `retry_ns`,
the gap record (devices_spec 4.7). A replug gives a new path (a new
`/dev/hidrawN`, a new Windows instance path, a new IORegistry ID), and the
key finds it.

## 4. The API

### 4.1 Declarations

A sketch in the form of the other headers. Field order is the layout
order. Sizes are for 64-bit targets.

```c
/* ysp/hid.h - v0.1.0 (draft, not built) - vendor-defined HID devices */
#include "ysp/rt.h"

#define YHID_VERSION_MAJOR  0
#define YHID_VERSION_MINOR  1
#define YHID_VERSION_PATCH  0
#define YHID_VERSION_STRING "0.1.0"

#define YHID_ERR_IO           (-1)  /* OS error; yhid_stats.os_error has it   */
#define YHID_ERR_DISCONNECTED (-2)  /* unplugged; close and open again by key  */
#define YHID_ERR_CLOSED       (-3)
#define YHID_ERR_INTERRUPTED  (-4)  /* yhid_interrupt() or yhid_close()       */
#define YHID_ERR_ARG          (-5)
#define YHID_ERR_TIMEOUT      (-6)  /* a write or feature call ran out of time */
#define YHID_ERR_REFUSED      (-7)  /* a system collection, or no permission   */
#define YHID_ERR_UNSUPPORTED  (-8)  /* no such report type or ID on the device */

#define YHID_TIMEOUT_INFINITE ((int64_t)-1)
#define YHID_REPORT_MAX       4096  /* longest payload opened; Teensy raw HID: 64 */
#define YHID_KEY_MAX          160   /* as YDEV_KEY_MAX                          */
#define YHID_PATH_MAX         256

typedef enum yhid_backend { YHID_BACKEND_AUTO = 0, YHID_BACKEND_FAKE = 1 } yhid_backend;
typedef enum yhid_bus {
    YHID_BUS_UNKNOWN = 0, YHID_BUS_USB = 1, YHID_BUS_BLUETOOTH = 2,
    YHID_BUS_I2C = 3, YHID_BUS_SPI = 4, YHID_BUS_VIRTUAL = 5   /* uhid */
} yhid_bus;

/* One top-level collection, as yhid_list() finds it. A device with two
 * collections in one interface is two entries with one path on Linux and
 * macOS, and two paths on Windows (hidapi does the same). 662 bytes. */
typedef struct yhid_info {
    char     path[YHID_PATH_MAX];  /* "\\?\hid#vid_16c0&pid_0486&mi_00#...",
                                    * "/dev/hidraw3", "DevSrvsID:4294971234" */
    char     key[YHID_KEY_MAX];    /* "hid:16C0:0486:12345:FFAB:0200:0"         */
    char     serial[64];           /* UTF-8; "" when the device has none        */
    char     manufacturer[64];
    char     product[64];
    char     location[32];         /* bus position, for the log: "1-1.4:1.0"   */
    uint16_t vid, pid;
    uint16_t usage_page, usage;
    uint16_t release;              /* bcdDevice; 0 when unknown                */
    int16_t  interface;            /* USB interface number; -1 when not USB    */
    uint16_t in_len, out_len, feature_len; /* longest payloads, ID excluded    */
    uint8_t  bus;                  /* yhid_bus                                 */
    uint8_t  numbered;             /* 1: the device uses report IDs            */
    uint8_t  system;               /* 1: keyboard, mouse, pen or touch; refused */
    uint8_t  vendor;               /* 1: usage page 0xFF00 to 0xFFFF           */
} yhid_info;

/* Each report's header. The payload sits in a parallel array, so four
 * headers share a cache line and a 64-byte payload fills one. 32 bytes. */
typedef struct yhid_report {
    int64_t  t;        /* the stamp, ns on the ysp_rt clock: the OS's time of
                        * arrival where it gives one (macOS), else t_read     */
    int64_t  t_read;   /* the reader's clock after the OS read returned (macOS:
                        * in the callback)                                    */
    uint32_t seq;      /* reports taken from the OS, from 1; a jump = reports
                        * this header dropped (ring_drops)                    */
    uint16_t len;      /* payload bytes                                       */
    uint8_t  id;       /* report ID; 0 when the device numbers none           */
    uint8_t  flags;    /* YHID_REP_*                                          */
    uint32_t reserved_[2];
} yhid_report;

#define YHID_REP_OS_STAMP 0x01u  /* t is the OS's time, not t_read             */
#define YHID_REP_BATCH    0x02u  /* not the first report of its wake: it waited
                                  * in the OS queue, so t_read is late by the
                                  * wake before it                            */
#define YHID_REP_STAMP_BAD 0x04u /* macOS: the OS time was after t_read or before
                                  * the previous report's; t = t_read         */

/* Bytes of ring memory for n reports of payload_len bytes: two 64-aligned
 * arrays, n headers and n payloads of payload_len rounded up to 16. n is a
 * power of two, 2 to 65536. */
#define YHID_RING_BYTES(n, payload_len) \
    ((size_t)(n) * (32u + (((size_t)(payload_len) + 15u) & ~(size_t)15u)) + 128u)

typedef void (*yhid_report_fn)(void* ctx, const yhid_report* r, const uint8_t* data);

/* The fake backend's functions (section 7.3): a test's device. */
typedef struct yhid_fake {
    int   (*list)(void* user, yhid_info* out, int max);
    void* (*open)(void* user, const char* path, yhid_info* info);
    /* One report: > 0 payload bytes with *id and *t_os (0 = none) set, 0
     * after timeout_ns with none, < 0 a YHID_ERR_*. */
    int   (*read)(void* conn, uint8_t* id, uint8_t* buf, int cap,
                  int64_t timeout_ns, int64_t* t_os);
    int   (*write)(void* conn, int type, uint8_t id, const uint8_t* buf, int len);
    int   (*get)(void* conn, int type, uint8_t id, uint8_t* buf, int cap);
    void  (*interrupt)(void* conn);
    void  (*close)(void* conn);
    void* user;
} yhid_fake;

/* Zero it, then set key or path. */
typedef struct yhid_desc {
    const char*    key;             /* a match key (MATCH KEYS); or:            */
    const char*    path;            /* yhid_info.path; exactly one of the two   */
    void*          ring_memory;     /* YHID_RING_BYTES(n, in_len); NULL = one
                                     * allocation at open                       */
    size_t         ring_bytes;      /* 0 with NULL memory = 1024 reports        */
    yhid_report_fn on_report;       /* on the reader, before the push; NULL = none */
    void*          on_report_ctx;
    int64_t      (*now)(void* ctx); /* the stamp clock; NULL = yrt_now_ns()     */
    void*          now_ctx;
    int64_t        write_timeout_ns;/* 0 = 1 s; see each platform              */
    uint32_t       os_buffers;      /* Windows HidD_SetNumInputBuffers: 0 = 512 */
    uint32_t       reads_pending;   /* Windows overlapped reads in flight: 0 = 2
                                     * (a knob to measure, then delete; 6.4)   */
    yhid_backend   backend;
    const yhid_fake* fake;          /* BACKEND_FAKE: required                   */
    yrt_sched_deadline sched;       /* the reader's reservation; zero = defaults */
    bool           manual;          /* no thread: call yhid_pump()              */
    bool           no_elevate;
    bool           exclusive;       /* macOS kIOHIDOptionsTypeSeizeDevice;
                                     * Linux flock(LOCK_EX | LOCK_NB); Windows
                                     * share mode 0                             */
    bool           allow_any_usage; /* open a non-vendor, non-system collection */
    bool           no_os_stamp;     /* macOS: t = t_read                        */
} yhid_desc;

typedef struct yhid_stats {
    uint64_t reports;        /* taken from the OS                               */
    uint64_t ring_drops;     /* refused by a full ring (the new one dropped)    */
    uint64_t batched;        /* reports flagged YHID_REP_BATCH                  */
    uint64_t read_errors;    /* failed OS reads other than the unplug           */
    uint64_t stamp_bad;      /* reports flagged YHID_REP_STAMP_BAD              */
    uint64_t writes, write_errors, feature_calls;
    int64_t  ivl_min_ns, ivl_max_ns, ivl_sum_ns; /* t of one report minus t of
                                                  * the one before              */
    uint32_t ivl_log2[32];   /* bin k: intervals in [2^k, 2^(k+1)) ns           */
    uint32_t ring_high;      /* most reports the ring held at once              */
    uint32_t ring_capacity;
    int      state;          /* YHID_STATE_RUNNING, YHID_STATE_GONE             */
    int      os_error;       /* errno, GetLastError or IOReturn of the last failure */
    yrt_policy policy;       /* the reader's rung; NONE in manual mode          */
} yhid_stats;

/* The handle: zeroed or closed before yhid_open(). Opaque but public, as
 * yser_port. Producer and consumer fields sit 128 bytes apart (docs/rt.md,
 * "`used` and `head` on separate cache lines"). About 2 KB without the ring. */
typedef struct yhid_device yhid_device;

/* --- discovery (any thread; not the frame loop: enumeration costs TBD) --- */
YHID_API int  yhid_list(yhid_info* out, int max);          /* total found, or < 0 */
YHID_API int  yhid_find(const char* pattern, yhid_info* out, int max);
YHID_API int  yhid_key(const yhid_info* info, char* out, size_t cap);
YHID_API bool yhid_key_match(const char* pattern, const char* key);

/* --- lifecycle ------------------------------------------------------------ */
YHID_API bool        yhid_open(yhid_device* d, const yhid_desc* desc);
YHID_API void        yhid_close(yhid_device* d);
YHID_API const char* yhid_error(const yhid_device* d);
YHID_API const char* yhid_strerror(int code);
YHID_API bool        yhid_is_open(const yhid_device* d);
YHID_API const yhid_info* yhid_device_info(const yhid_device* d);
YHID_API int         yhid_descriptor(const yhid_device* d, uint8_t* out, int cap);

/* --- consumer role (one thread at a time) --------------------------------- */
/* One report: 1, 0 after timeout_ns with none (0 polls), or < 0. The wait
 * ends on yrt_real_ns(). data gets min(len, cap) bytes; r->len is the full
 * length. */
YHID_API int yhid_read(yhid_device* d, yhid_report* r, uint8_t* data, int cap,
                       int64_t timeout_ns);
/* Up to max reports with no wait: report k's payload at data + k * stride. */
YHID_API int yhid_drain(yhid_device* d, yhid_report* r, uint8_t* data, int stride,
                        int max);
/* Manual mode: one OS read cycle on this thread (the thread that opened):
 * the count of reports pushed, 0 after timeout_ns, or < 0. */
YHID_API int yhid_pump(yhid_device* d, int64_t timeout_ns);
/* Wake a blocked yhid_read() or yhid_pump(); latched, as yser_interrupt(). */
YHID_API int yhid_interrupt(yhid_device* d);

/* --- writer role (one thread at a time; not the consumer's) --------------- */
typedef struct yhid_io { int64_t t_before, t_after; } yhid_io;  /* yrt_now_ns() */
/* An output report on the interrupt pipe where the device has one: len, or
 * < 0. io may be NULL. */
YHID_API int yhid_write(yhid_device* d, uint8_t id, const uint8_t* data, int len,
                        yhid_io* io);
YHID_API int yhid_set_feature(yhid_device* d, uint8_t id, const uint8_t* data,
                              int len, int64_t timeout_ns, yhid_io* io);
/* data gets the payload without the ID: its length, or < 0. */
YHID_API int yhid_get_feature(yhid_device* d, uint8_t id, uint8_t* data, int cap,
                              int64_t timeout_ns, yhid_io* io);

/* --- any thread ------------------------------------------------------------ */
YHID_API void yhid_stats_get(const yhid_device* d, yhid_stats* s);
```

Return values and errors follow docs/conventions.md: `yhid_open()`
returns `bool` and writes `yhid_error()`; every other call returns a code
and, because a second thread may call it, does not write the message
(the exception that `ysp/serial.h` and `ysp/device.h` have).

### 4.2 Match keys

`hid:<vid>:<pid>:<serial>:<usage page>:<usage>:<interface>`, the form of
devices_spec 4.6. vid, pid, usage page and usage are four uppercase hex
digits (as `ydev_port_key()` writes `%04X`); interface is decimal, empty
when the device is not USB (uhid, I2C). In a pattern an empty or missing
field matches anything, case-insensitively, as `ydev_key_match()` does:
`hid:16C0:0486::FFAB:0200:` is any Teensy in Raw HID mode, on its raw
HID collection (the Teensy 4 descriptor in
[usb_desc.h](https://github.com/PaulStoffregen/cores/blob/master/teensy4/usb_desc.h):
`PRODUCT_ID 0x0486`, `RAWHID_USAGE_PAGE 0xFFAB`, `RAWHID_USAGE 0x0200`).
PJRC's [Raw HID page](https://www.pjrc.com/teensy/rawhid.html) gives
0x0480 for its older example code; the Teensy 4 core gives 0x0486.

A serial number may hold a colon or a byte that a key cannot carry.
`yhid_key()` uses the escapes of `ysp/device.h` v0.6.0
([Reference: match keys](device.md#reference-match-keys)): it writes
`%`, `:`, a space, control bytes and bytes above 0x7E as `%XX` in
upper-case hex, and the match decodes both keys before it compares, as
`ydev_key_match()` does. Every field of this key escapes `:`: the
interface, not the serial number, is the last field, and it is decimal.

The usage pair is the top-level collection's. On Windows each collection
is its own device interface; on Linux one hidraw node and on macOS one
IOHIDDevice carry every collection of an interface. `yhid_list()` makes
one entry per collection on all three (hidapi does the same), so one key
finds the same entry everywhere. On Linux and macOS, opening the second
collection's entry opens the node that also gives the first one's
reports; the report ID tells them apart.

### 4.3 Layout, memory and the ring's size

- Nothing allocates after `yhid_open()`. With `desc.ring_memory` NULL,
  open makes one allocation for the ring and close frees it, as
  `ysp/device.h` holds its buffers. The reader's OS buffers (Windows
  OVERLAPPED blocks and report buffers, the macOS callback buffer) live in
  the handle or in that one allocation.
- The handle puts the producer's fields (head index, stats, the reader's
  state) and the consumer's (tail index, the waiting flag) in separate
  128-byte groups, so a push and a drain do not share a cache line.
  Stats are written by the reader only; `yhid_stats_get()` copies them
  under a sequence lock, so a 32-bit target does not read a torn 64-bit
  count.
- Ring size: the ring must hold the longest stall of the consumer at the
  device's rate (docs/rt.md, "Loss is reported in band"; devices_spec
  4.8). A Teensy 4 at bInterval 1 on high speed can send one report per
  125 us microframe (USB 2.0, section 9.6.6: a high-speed interrupt
  endpoint's period is 2^(bInterval - 1) microframes; the Teensy core's
  `RAWHID_TX_INTERVAL 1` carries the comment "TODO: is this ok for 480
  Mbit speed", and the descriptor the board sends is not read yet). That
  is 8000 reports per second; a 100 ms stall needs 800 slots. The default
  of 1024 slots of 64 bytes is 96 KB plus 128 bytes. A 1 kHz full-speed
  device (the RP2040) with the same 1024 slots holds 1 s.
- The consumer waits on a condition variable (Windows
  `CONDITION_VARIABLE` and `SRWLOCK`; POSIX `pthread_cond_t`) only after
  it sets a waiting flag; the reader signals only when the flag is set.
  So a report that nobody waits for costs no system call. The cost of
  the signal is TBD (section 6.4).

### 4.4 The reader's loop

Per platform in section 5. In outline, for one wake:

1. Wait for the OS (overlapped completion, `poll()`, the run loop).
2. Read `t_read` from the stamp clock at once.
3. Take every report that is ready without another wait. The first gets
   `t_read`; the rest get their own clock read and `YHID_REP_BATCH`.
4. For each: strip or read the report ID, fill the header, call
   `on_report` if set, push (or count a drop), update the interval stats.
5. Wake the consumer if it waits.

The stamp comes before any parse, as devices_spec 4.8 says ("The reader
stamps first, then parses").

### 4.5 Counters: what each loss looks like

| Where a report is lost | Seen by | How |
|---|---|---|
| This header's ring is full | the header | `ring_drops`, and a jump in `seq` |
| The OS queue is full (Linux 63 reports per open file, Windows `os_buffers`) | nobody on the host | a jump in a report counter that the device puts in each report |
| The device could not send (the host did not poll in time) | the device | the device's own count (the echo firmware's `G` report) |
| The reader was late | the header | `YHID_REP_BATCH`, and the interval histogram |

No OS API that this page read reports its own HID queue's drops.

### 4.6 How `ysp/device.h` and `ysp/box.h` use it

- **Glue in `ysp/device.h`.** When `ysp/hid.h` is included first,
  `ysp/device.h` gets `ydev_hid_transport()`, as it gets
  `ydev_parallel_transport()` after `ysp/parallel.h`. `ydev_open()`
  accepts a `hid:` key with that transport. Its `open` runs
  `yhid_open()` with `manual = true` on the reader thread; its read runs
  `yhid_pump()` and `yhid_drain()` there.
- **One stamp per report.** `ydev_transport.read` returns bytes and no
  time; the reader stamps after it returns. For HID the stamp must be the
  report's (`yhid_report.t`), and on macOS it is the driver's. So
  `ydev_transport` gains an optional `read_stamped(conn, buf, cap,
  timeout_ns, int64_t* t)` that returns one report, and the reader
  decodes each report alone with its own time. That changes a struct of
  `ysp/device.h`, so it is a minor version (CLAUDE.md, "Changing a
  header").
- **`ysp/box.h` unchanged at first.** A decoder takes bytes and a read
  time. Two ways to use it over HID (open question 3): the ysp line
  protocol as text in reports, padded with 0x00 (the transport passes the
  payload up to its first 0x00; the line decoder drops a line with a
  control byte, so the padding must not reach it), or a new binary family
  for the report layout of section 6.1.
- **`ysp/rigfile.h`.** A role's family is the protocol (`line`, `xid`) and
  its key's prefix names the transport, so no `hid` family is needed: a
  role `{ "family": "line", "key": "hid:16C0:0486::FFAB:0200:" }` binds a
  Teensy in Raw HID mode. The glue that fills a desc sets
  `desc.transport` for a `hid:` key when `ysp/hid.h` is included.

## 5. Platform plans

### 5.1 Windows

| Step | Calls | Notes |
|---|---|---|
| Enumerate | `HidD_GetHidGuid`; `CM_Get_Device_Interface_List_SizeW` and `CM_Get_Device_Interface_ListW` with `CM_GET_DEVICE_INTERFACE_LIST_PRESENT`, retried on `CR_BUFFER_SMALL` (hidapi); or `SetupDiGetClassDevsW(&GUID_DEVINTERFACE_HID, NULL, NULL, DIGCF_PRESENT \| DIGCF_DEVICEINTERFACE)` and `SetupDiEnumDeviceInterfaces`, as `ysp/serial.h` does for COM ports | The SetupAPI form reuses code that `ysp/serial.h` has run; pick one at implementation. The interface number comes from `&mi_XX` in the path |
| Facts per interface | `CreateFileW(path, 0, FILE_SHARE_READ \| FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)` (no access, so a system collection opens too); `HidD_GetAttributes` (vid, pid, version); `HidD_GetSerialNumberString`, `HidD_GetManufacturerString`, `HidD_GetProductString` (126 wide characters at most, hidapi's `MAX_STRING_WCHARS_USB`); `HidD_GetPreparsedData`, `HidP_GetCaps` (`UsagePage`, `Usage`, `InputReportByteLength`, `OutputReportByteLength`, `FeatureReportByteLength`), `HidD_FreePreparsedData` | The byte lengths include the ID byte. `numbered`: from `HidP_GetValueCaps`/`HidP_GetButtonCaps` `ReportID` fields, or from the lengths (unverified which is reliable; the implementation reads both on the Teensy) |
| Open | Refuse `system` collections first. `CreateFileW(path, GENERIC_READ \| GENERIC_WRITE, FILE_SHARE_READ \| FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL)`; `HidD_SetNumInputBuffers(h, desc.os_buffers)` | Microsoft: the class driver's ring for a collection holds 32 reports by default, 512 at most, 2 at least ([HidD_SetNumInputBuffers](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/hidsdi/nf-hidsdi-hidd_setnuminputbuffers)). 512 costs no latency (a report goes to a pending read at once) and buys 64 ms at 8 kHz. Unverified: whether the count is per handle or per collection |
| Read | `reads_pending` overlapped `ReadFile` calls of `InputReportByteLength` bytes, each with its own OVERLAPPED and manual-reset event, reissued in order. `WaitForMultipleObjects` on the oldest read's event and the wake event; then `GetOverlappedResult(..., FALSE)` on the next ones until one is still pending (step 3 of 4.4) | Microsoft: overlapped I/O allows "more than one outstanding read request" ([Obtaining HID reports](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports)). Whether a buffer can receive more than one report per read was not checked; one report per read is the plan |
| Not used | `HidD_GetInputReport`, `IOCTL_HID_GET_INPUT_REPORT` | Microsoft, same page: "the reports can be lost", and "some devices don't support HidD_GetInputReport and become unresponsive" |
| Write | Overlapped `WriteFile` of `OutputReportByteLength` bytes (ID byte, payload, zero padding), wait on its event for `write_timeout_ns` on `yrt_real_ns()`, `CancelIoEx` on timeout | A device without an interrupt OUT endpoint gets the report as a control transfer (SET_REPORT) from the class driver (unverified) |
| Feature | `DeviceIoControl(IOCTL_HID_SET_FEATURE)` and `IOCTL_HID_GET_FEATURE`, overlapped, waited with the timeout and canceled with `CancelIoEx` | `HidD_SetFeature` and `HidD_GetFeature` take no timeout and no OVERLAPPED. hidapi uses the IOCTLs for get (from a summary of its source, not verbatim) |
| Unplug | The pending reads fail; the expected error is `ERROR_DEVICE_NOT_CONNECTED` (1167) or `ERROR_OPERATION_ABORTED` (995) | Unverified: no device was unplugged here. The test of step 7 (section 10) records which code comes |
| Wake | `SetEvent` on a manual-reset wake event, as `ysp/serial.h` does | |

**Stamp.** QueryPerformanceCounter (`yrt_now_ns()`) right after
`WaitForMultipleObjects` returns. The HID class driver gives no time per
report, so `t` is `t_read`: the USB completion, the class driver, the
completion of the I/O request and the reader's wake are all before it.
The wake latency of a blocked elevated thread on this laptop's P-cores
and E-cores is not measured (devices_spec 4.8). For comparison only, the
CDC board-to-host time on the same Teensy through `usbser.sys` was 104.5
us median, 246.5 us p99 (`ysp/serial.h` blocking read, Windows 11, Intel
Core i7-1360P, 2026-10-11; docs/serial.md "Results with the Teensy 4.0
echo board"). The HID figure is TBD.

**Permissions.** None for a vendor collection. A system collection opens
only with no access bits (hidapi's comment: "System devices, such as
keyboards and mice, cannot be opened in read-write mode"), and
`yhid_open()` refuses it before that.

### 5.2 Linux (hidraw)

| Step | Calls | Notes |
|---|---|---|
| Enumerate | `opendir("/sys/class/hidraw")`; per `hidrawN`, read `/sys/class/hidraw/hidrawN/device/uevent` for `HID_ID=<bus>:<vid>:<pid>` (hex: 4, 8 and 8 digits, as `HID_ID=0003:0000413C:00002514` for this desktop's Dell receiver; parse as `%x:%x:%x`), `HID_NAME`, `HID_UNIQ` (the serial for USB), `HID_PHYS`; read `.../device/report_descriptor` (binary) for the usages, lengths and IDs (3.6); for USB, walk up to the interface directory for `bInterfaceNumber` and to the device for `bcdDevice`, `manufacturer`, `product` | No libudev: hidapi loads it with `dlopen("libudev.so.1")`; sysfs is plain files, and `ysp/serial.h` already enumerates `/sys/class/tty` this way. hidapi drops a device without `HID_UNIQ` (`found_id && found_name && found_serial`); this header keeps it with an empty serial. The uevent text comes from the device's strings, so the parser is fuzzed too |
| Open | `open("/dev/hidrawN", O_RDWR \| O_NONBLOCK \| O_CLOEXEC)`; `HIDIOCGRAWINFO` (bus, vendor, product) to check the node is the one listed; `HIDIOCGRDESCSIZE` and `HIDIOCGRDESC` for the descriptor; `flock(LOCK_EX \| LOCK_NB)` with `desc.exclusive` | A replug between list and open can give the node number to another device; the info check catches it. `EACCES` maps to `YHID_ERR_REFUSED` with a message that names the udev rule (section 8) |
| Read | `poll()` on the node and a self-pipe (as `ysp/serial.h`; an eventfd would do), then `read(fd, buf, in_len + 1)` until `EAGAIN` | "read() will read a queued report" (hidraw.html): one report per read. The kernel queues `HIDRAW_BUFFER_SIZE` = 64 entries per open file ([uapi hidraw.h](https://github.com/torvalds/linux/blob/master/include/uapi/linux/hidraw.h)); the ring keeps one slot free, so 63 reports, and a full queue drops the incoming report (`if (... new_head == list->tail) continue;` in [hidraw.c](https://github.com/torvalds/linux/blob/master/drivers/hid/hidraw.c)). 63 reports are 7.9 ms at 8 kHz |
| Write | `write(fd, buf, len + 1)`, the ID byte first | hidraw's write sends the report through the HID driver and returns after it; `O_NONBLOCK` does not make it asynchronous (from reading hidraw.c; check on uhid, where the kernel waits for no reply for an output report). The kernel bounds the USB transfer with its own timeout; `write_timeout_ns` cannot cut it. The header documents this and still reports `YHID_ERR_TIMEOUT` when the call took longer |
| Feature | `ioctl(fd, HIDIOCSFEATURE(len + 1), buf)` and `HIDIOCGFEATURE(cap + 1)`, the ID in `buf[0]` | Synchronous. On uhid the kernel's wait for the reply is `5 * HZ` ([uhid.c](https://github.com/torvalds/linux/blob/master/drivers/hid/uhid.c), `__uhid_report_queue_and_wait`). The timeout argument has the same limit as the write |
| Also | `HIDIOCGINPUT`, `HIDIOCSOUTPUT` exist (hidraw.html) | Not used: an input report comes from the stream; an output report goes by `write()` |
| Unplug | `poll()` gives `POLLHUP` or `POLLERR`; `read()` fails | The errno (EIO or ENODEV) is from reading hidraw.c, not run; the uhid test (7.1) pins it |

**Stamp.** `clock_gettime(CLOCK_MONOTONIC)` (`yrt_now_ns()`) right after
`poll()` returns. hidraw stores no time with a queued report (hidraw.c
keeps the bytes and their length only), so `t` is `t_read`. evdev has
kernel times, but a vendor-defined collection makes no input device.
HID-BPF could stamp in the kernel; it is not considered here.

For comparison only, on this desktop the CDC path of the same Teensy gave
a board-to-host time of 29 to 31 us median, 41 us p99, and a 1 kHz stream
26.6 to 30.7 us median, 44.3 to 45.7 us p99, with a blocking `read()` in
C (`raw_posix block`; Debian 12, kernel 6.11.5 liquorix, Intel Core
i5-14500, 2026-10-12; docs/serial.md "Results on Linux"). The hidraw
figures are TBD.

**Permissions.** `/dev/hidraw*` are `root:root 0600` on this desktop
(read 2026-12-15). Section 8 has the rule.

### 5.3 macOS (IOKit)

| Step | Calls | Notes |
|---|---|---|
| Enumerate | `IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOHIDDevice"), &it)`; per service `IORegistryEntryCreateCFProperty` for `VendorID`, `ProductID`, `SerialNumber`, `Manufacturer`, `Product`, `PrimaryUsagePage`, `PrimaryUsage`, `DeviceUsagePairs`, `MaxInputReportSize`, `MaxOutputReportSize`, `MaxFeatureReportSize`, `LocationID`, `VersionNumber`; `IORegistryEntryGetRegistryEntryID` for the path `DevSrvsID:<id>` (hidapi's form) | No IOHIDManager is opened to list, so listing should not need Input Monitoring (unverified: the probe of step 8 checks it). The USB interface number: unverified which property gives it; hidapi reads it from the USB interface parent |
| Open | `IORegistryEntryIDMatching(id)`, `IOServiceGetMatchingService`, `IOHIDDeviceCreate(kCFAllocatorDefault, service)`, `IOHIDDeviceOpen(dev, desc.exclusive ? kIOHIDOptionsTypeSeizeDevice : kIOHIDOptionsTypeNone)` | Apple's header: "To establish an exclusive link use the kIOHIDOptionsTypeSeizeDevice option" ([IOHIDDevice.h](https://github.com/apple-oss-distributions/IOKitUser/blob/main/hid.subproj/IOHIDDevice.h)) |
| Read | On the reader thread: `IOHIDDeviceRegisterInputReportWithTimeStampCallback(dev, buf, in_len + 1, cb, ctx)`, `IOHIDDeviceRegisterRemovalCallback`, `IOHIDDeviceScheduleWithRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode)`, a `CFRunLoopSource` for the wake, then `CFRunLoopRunInMode(kCFRunLoopDefaultMode, ..., false)` in a loop (hidapi's pattern) | Apple: scheduling "is necessary before making use of any asynchronous APIs" (same header). A dispatch queue (`IOHIDDeviceSetDispatchQueue`, `IOHIDDeviceActivate`, macOS 10.15 and later) would run the callback on a thread that GCD owns, which `yrt_thread_elevate()` cannot raise; the run loop keeps the thread ours |
| Write | `IOHIDDeviceSetReport(dev, kIOHIDReportTypeOutput, id, data, len)` | Apple: it "behaves synchronously and will block until the report has been issued to the device". No timeout. `IOHIDDeviceSetReportWithCallback` takes a timeout "in milliseconds" and completes on the scheduled run loop, which is the reader's; whether a second thread may start it was not checked. Plan: the synchronous call, and measure (section 6.4) |
| Feature | `IOHIDDeviceSetReport` and `IOHIDDeviceGetReport` with `kIOHIDReportTypeFeature` | Synchronous, as above |
| Unplug | The removal callback sets GONE and stops the run loop | |

**Stamp.** The callback's `timeStamp`: Apple's IOHIDBase.h says "The
time at which the report arrived" and gives a `uint64_t` with no unit
([IOHIDBase.h](https://github.com/apple-oss-distributions/IOKitUser/blob/main/hid.subproj/IOHIDBase.h)).
`IOHIDValueGetTimeStamp` is mach time, measured by `ysp/screen.h`
v0.16.1 on an M2 Mac mini; that the report callback's stamp is mach
time too is unverified until the step 8 probe compares it with
`mach_absolute_time()` in the callback. `ysp/rt.h` reads
`mach_absolute_time()` on macOS (docs/rt.md, "The clock is
mach_absolute_time()"), so a mach stamp converts to the ysp_rt clock by
the timebase alone. `t_read` is the clock in the callback. The checks of
docs/screen.md "Raw mice" carry over: a stamp after `t_read`, or before
the previous report's, is replaced by `t_read` and flagged
`YHID_REP_STAMP_BAD`. A report callback gives each report once, so
IOKit's cached element values (the stale-value bug of v0.16.0) do not
arise. For mouse values, the callback came 55 us (min), 122 us (median),
266 us (p99) and 486 us (max) after the driver's stamp (docs/screen.md);
for vendor reports it is TBD.

**Permissions.** `ysp/screen.h` needed Input Monitoring to open an
IOHIDManager on mice (docs/screen.md, "Permissions", `IOHIDCheckAccess`
granted). hidapi's maintainers say that a device that is also a keyboard
cannot be used on macOS without Input Monitoring, and advise a separate
interface without a keyboard usage
([hidapi #371](https://github.com/libusb/hidapi/issues/371)). No source
read for this page says whether a vendor-defined collection needs it.
The step 8 probe opens the Teensy's raw HID collection from a terminal
without the grant and records `IOHIDCheckAccess(kIOHIDRequestTypeListenEvent)`,
the `IOHIDDeviceOpen` result and whether reports come. `yhid_open()`
names Input Monitoring in its message when the open is refused, as
`ysp/screen.h` does.

### 5.4 Summary of the stamps

| Platform | `t` comes from | What is before it | OS time per report |
|---|---|---|---|
| Windows | QPC after the overlapped read's wait returns | USB poll, class driver, I/O completion, thread wake | no |
| Linux | `CLOCK_MONOTONIC` after `poll()` returns | USB poll, usbhid, hid core, hidraw queue, thread wake | no |
| macOS | IOHIDFamily's arrival time (unit to verify) | USB poll, the driver up to its stamp | yes |

The USB poll interval is before every stamp: 125 us at bInterval 1 on
high speed, 1 ms at bInterval 1 on full speed (USB 2.0, 9.6.6). A device
that puts its own clock in the report (the echo firmware, the ysp line
protocol) gets a FIT stamp in `ysp/device.h` that removes the poll and
the host's part, within the fit's bound (devices_spec 4.4).

## 6. Timing plan

All rows are plans. Every number is TBD, and each comes with its
machine, OS, kernel or build, board, firmware version and date, run on a
quiet machine one measurement at a time (CLAUDE.md, "Building").

### 6.1 The echo board

`firmware/ysp_hid_echo/ysp_hid_echo.ino` (drafted with this page, not
compiled, not flashed) is `ysp_echo` for Raw HID: 64-byte reports in both
directions, no report IDs. Host to board (output report): byte 0 the
command, bytes 4 to 7 and 8 to 11 two little-endian `uint32` arguments.
Board to host (input report): byte 0 the type, bytes 4 to 7 the board's
count of input reports sent (from 1), bytes 8 to 11 `t` (`micros()` just
before the send), bytes 12 to 15 and 16 to 19 two fields.

| Command | Answer | Fields |
|---|---|---|
| `e` seq | `R` | seq, `t_rx` (`micros()` when the output report was read) |
| `q` seq | `Q` | seq, `t_rx`: a BRACKET pair, as the line protocol's `Q` |
| `s` hz n | n reports `A` at hz (1 to 8000) | k (1 to n) |
| `x` | none | stops a stream |
| `g` | `G` | the longest gap between two passes of `loop()` since the last `g`, in us; sends that failed |
| `i` | `I` | text from byte 12: `ysp-hid-echo 1 teensy` |

The count in bytes 4 to 7 shows every report the OS lost on the way
(section 4.5). The `G` report's gap bounds how late `t_rx` can be, as in
`ysp_echo`.

### 6.2 Round trip and stream: raw HID against CDC

The two transports use different USB transfer types, so the bench
compares tradeoffs, not one speed:

- **Raw HID uses interrupt endpoints.** The host reserves bus time for
  them when the device enumerates and polls them once per period
  (2^(bInterval - 1) microframes on high speed), whatever else is on the
  bus. Each report is one framed message with one stamp. The throughput
  has a ceiling: 64-byte reports at 8000 per second are 512 KB/s.
- **CDC uses bulk endpoints.** They get only the bus time that is left
  over, with no guarantee, and the host is not limited to one poll per
  period. On an idle bus, bulk can be as fast as interrupt or faster
  (unverified). On a loaded bus, its latency can grow with the other
  traffic. The throughput is much higher (512-byte packets), but the data
  is a byte stream with its own framing, and the tty layer (Linux
  cdc-acm) or `usbser.sys` (Windows) is in the path.

The bench (step 4 of section 10): `tests/compare/hid_bench/hid_bench.c`,
in C on `ysp/hid.h`, beside `tests/compare/serial_bench/raw_posix.c` and
`raw_win32.c`, so both transports are measured in one language with one
clock.

| Part | Method | Output |
|---|---|---|
| Descriptors | Before each run: `lsusb -v` for the board (the speed, each endpoint's type, `bInterval` and `wMaxPacketSize`) and `lsusb -t` (the host controller and root hub the board is on) | The poll period that the board really asks for. Section 4.3's 125 us rests on the USB 2.0 rule and the Teensy core's source, not on a descriptor that was read |
| Round trip | 1000 `e` exchanges; `t0` before `yhid_write()`, `t1` after, `t2` = the answer's `t` | RTT (`t2 - t0`) median, p99, max; the write's cost (`t1 - t0`) |
| One-way split | The board's `t_rx` and `t` mapped by a BRACKET fit of the `e` exchanges (the smallest path time in each 200 ms, as docs/serial.md "What the bench measures" item 2) | host to board, board to host, each median and p99, with the fit's bound |
| Stream | `s 1000 10000` and `s 8000 80000` (high speed only); latency = `t` minus the board's `t` mapped | missed (from the board's count), `YHID_REP_BATCH` share, latency median and p99, the reader's CPU (thread CPU time over wall time) |
| Feature | 1000 `yhid_get_feature()` and `yhid_set_feature()` on a feature report (the echo firmware has none yet; open question 6) | call cost median, p99 |
| Throughput ceiling | HID: `s 8000 80000`, 64-byte reports. CDC: fixed-size blocks sent as fast as the board can (`ysp_echo`'s `s` sends one short line per period, at most 10000 per second, so this needs a new command in `ysp_echo`) | bytes per second received, missed (from the board's count), the reader's CPU |
| Loaded bus | The round trip and both streams again, with a bulk load on the same host controller as the board (from `lsusb -t`): a large file copy to a USB drive, or a webcam streaming at its highest mode | the same columns as idle, and the load's own throughput, so a later run can repeat it |
| Same board on CDC | The same host, the same day, `firmware/ysp_echo` and the `serial_bench` C floor | the same columns, for a row-by-row table |

Run order: CDC, HID, HID, CDC (the board reflashed between, with the
USB type changed in Teensyduino), so a drift of the machine shows as a
difference between the two runs of one transport. Each order runs idle,
then loaded.

The result is a rule for each use, not one winner, given per platform
and against the run-to-run spread:

- **Events** (buttons, TTL edges, a counter): which transport gives the
  lower board-to-host p99, idle and loaded. A bound on a loaded bus is the
  expected reason to choose raw HID (not measured).
- **Streams** (analog channels at a high rate): which transport carries
  the rig's rate, with how much margin, and at what latency.

A rig that needs both can use both on one board, if a Teensyduino USB
type gives a CDC interface and a Raw HID interface together (unverified
which type, if any, does). Until the bench runs, this page recommends
neither transport.

### 6.3 Absolute latency and tiers

devices_spec 12 applies: the tier comes from a loopback, never from the
manual or from these round trips.

| Path | Wiring | Measures |
|---|---|---|
| Input (board to host) | A TTL edge into a board input and into line-in channel 2 (or the LabStreamer); the board sends a report on the edge | report `t` minus the edge on the capture: the bounds of the HOST stamp (`yin_source.lo_ns`, `hi_ns`), and of the FIT map when the report carries the board's time |
| Output (host to board) | A board pin set when an output report arrives, into line-in | `yhid_io.t_before` minus the edge: the output role's latency |
| macOS driver stamp | The input wiring above | the driver stamp minus the edge, and `t_read` minus the edge, both |

Expected (not measured): HOST stamps on all three platforms are tier
UNKNOWN until this loopback, tier 2 with bounds after it; FIT through a
board clock can reach tier 1 when the loopback checks the map within the
fit's bound (devices_spec 4.4).

### 6.4 Costs and knobs to measure, then keep or delete

| Item | Question | Keep if |
|---|---|---|
| `reads_pending` (Windows) | Do 2 or 4 outstanding reads lower the stamp's p99 or the CPU against 1? | it measures better; otherwise delete the field and keep 1 |
| `os_buffers` (Windows) | Any cost of 512 against 32? | no cost: keep 512 as the default |
| The consumer's signal | The cost of the flag and the condition variable per report at 8 kHz | always: it is the wait; the number goes in the manual |
| `yhid_list()` | Its cost per platform with the devices of each machine | it must not run in the frame loop; the number says how far to keep it away |
| macOS synchronous `IOHIDDeviceSetReport` | Its duration per output report | if p99 is below the transport's own spread; else try `IOHIDDeviceSetReportWithCallback` |
| Thread mode against manual mode | The extra wake when a consumer reads from the ring | measured with `on_report` as the baseline |

## 7. Tests without hardware

### 7.1 Linux: uhid

`/dev/uhid` makes a HID device from user space that the kernel treats as
real: hid core binds it, hidraw makes a node for it
([uhid.html](https://docs.kernel.org/hid/uhid.html)). The parent of the
new HID device is the uhid misc device (`hid->dev.parent =
uhid_misc.this_device;` in uhid.c), and the bus, vendor and product are
the test's (`hid->bus = ev->u.create2.bus;`, no check). On this desktop
the uhid driver is a module (`CONFIG_UHID=m`) and `/dev/uhid` exists as
a static node, `root:root 0600` (read 2026-12-15).

`tests/adapt/hid_uhid_test.c` (not in ctest; it skips when `/dev/uhid`
or the new hidraw node cannot be opened, as `test_screen_glx` part 11
skips without the uinput rule):

| Case | uhid events | Checks |
|---|---|---|
| Create | `UHID_CREATE2` with the Teensy raw HID descriptor (64-byte input and output, page 0xFFAB, usage 0x0200, no IDs), bus `BUS_VIRTUAL`; wait for `UHID_START` | `yhid_list()` finds it; the key `hid:16C0:0486::FFAB:0200:`; lengths 64, 64, 0; `numbered` 0 |
| A numbered device | A second descriptor with report IDs 1 and 2 and a feature report 3 | `numbered` 1; per-ID lengths; the ID field of reports |
| Input | `UHID_INPUT2` with a counter in the payload, at 1 kHz and in bursts | bytes equal; `seq` from 1; `t` after the write's time; intervals in the stats |
| OS queue overflow | 100 `UHID_INPUT2` with the device in manual mode and no pump; then pump | 63 reports arrive, and the counter in the payload shows which were dropped (expected: the newest) |
| Ring overflow | A 4-slot ring, the reader running, the consumer stalled, 10 reports | `ring_drops` 6, a `seq` jump of 6 after the fourth |
| Output | `yhid_write()` | the test reads `UHID_OUTPUT` with the same ID and bytes |
| Feature | `yhid_get_feature()` and `yhid_set_feature()` | the test answers `UHID_GET_REPORT` and `UHID_SET_REPORT` with `_REPLY`; an error reply gives `YHID_ERR_IO`; no reply gives a failure after the kernel's 5 s (the case runs once, marked slow) |
| Unplug | `UHID_DESTROY` while `yhid_read()` waits | the reports already in the ring, then `YHID_ERR_DISCONNECTED`; the errno recorded |
| Replug | `UHID_CREATE2` again | `yhid_find()` with the old key gives the new node; a reopen reads again |
| Two opens | Open the same node twice | both get every report (hidraw has one queue per open file); `exclusive` refuses the second |
| Under ThreadSanitizer and AddressSanitizer | All cases | clean, built under `setarch -R` (CLAUDE.md) |

### 7.2 Fuzz targets

- `tests/fuzz/hid_fuzz.c`: the report descriptor parser (3.6) on any
  bytes up to 4096 (the kernel's `HID_MAX_DESCRIPTOR_SIZE`, 4096 in
  [uapi/linux/hid.h](https://github.com/torvalds/linux/blob/master/include/uapi/linux/hid.h)), and the uevent text parser. Seeds: the Teensy raw HID
  descriptor, the numbered test descriptor, the descriptors of the
  desktop's own HID devices (the Dell Universal Receiver, the HP mouse),
  read from sysfs with a user who may read them (the files are 0444).
  Run under ASan and UBSan, as the other fuzz targets.

### 7.3 The fake backend

`YHID_BACKEND_FAKE` with a `yhid_fake` table (4.1), in the style of
`ydev_transport` and `ysp/eye.h`'s fake library. `tests/adapt/hid_test.c`
runs the core on every OS in CI: the ring (wrap, full, drops, `seq`
jumps), the batch flag, the stats and their histogram, the consumer's
wait and its timeout on `yrt_real_ns()`, the interrupt (latched),
`on_report`, the unplug path, the report ID rules (an ID byte never in a
payload), the match keys and their `%XX` encoding, the system-collection
refusal, `allow_any_usage`; in manual mode with `desc.now` on the
virtual clock (repeatable), and in thread mode on the real clock. A
mutation list `tests/mutate/hid.toml` covers the ring, the key match,
the parser and the refusal.

### 7.4 Windows and macOS in CI

| Can run in CI | Cannot |
|---|---|
| Compile checks as C99, C11, C++17 (`tests/compile/`) | Any read, write or feature call on a real device |
| `hid_test.c` on the fake | The unplug error codes |
| `yhid_list()` without a crash, whatever the runner lists (perhaps nothing) | The macOS stamp's unit and the Input Monitoring answer |
| The parser and its fuzz seeds | Timing of any kind |

Windows has a Virtual HID Framework, but it is for kernel-mode drivers
(not checked further), so no user-mode test device exists there.
macOS has `IOHIDUserDevice`; whether it needs an entitlement that CI
cannot have was not checked. Both stay hardware runs: the Teensy on the
Windows laptop and on the Mac.

## 8. Permissions on Linux

The repository's `tools/linux/70-ysp-input.rules` gives the seat user
keyboards' and mice's evdev nodes and `/dev/uinput`. hidraw and uhid
nodes are `root:root 0600` here. systemd's own `70-uaccess.rules` tags
some hidraw devices the same way (`SUBSYSTEM=="hidraw",
ENV{ID_HARDWARE_WALLET}=="1", TAG+="uaccess"`), so `uaccess` is the
established form. This page adds three lines to that file, after the
uinput line (done in this commit; the user installs it as the file's
header says; nothing is installed here):

```
SUBSYSTEM=="hidraw", ATTRS{idVendor}=="16c0", ATTRS{idProduct}=="0486", TAG+="uaccess"
KERNEL=="uhid", SUBSYSTEM=="misc", TAG+="uaccess", OPTIONS+="static_node=uhid"
SUBSYSTEM=="hidraw", DEVPATH=="/devices/virtual/misc/uhid/0006:*", TAG+="uaccess"
```

| Line | Gives the seat user | Why it is narrow enough |
|---|---|---|
| 1 | The hidraw nodes of a Teensy in Raw HID mode (VID 0x16C0, PID 0x0486, usb_desc.h) | One vendor and product. `ATTRS` matches the USB device above the node. PJRC's own rule is wider: `MODE:="0666"` on every 16C0:0480 node for every user. A lab's own vendor device gets a copy of this line with its IDs |
| 2 | `/dev/uhid`: make virtual HID devices (the tests) | The same power as the uinput line already in the file: a user who may write it can make a keyboard. Tests only, as the uinput line. `static_node` gives the ACL before the module loads (the node exists here with the module not loaded) |
| 3 | The hidraw nodes of uhid devices on the virtual bus (0x0006) | The test makes its devices with `BUS_VIRTUAL`. BlueZ makes HID-over-GATT devices through uhid too, on the Bluetooth bus (0x0005), so they do not match. The path form comes from uhid.c (the parent) and hid core's device name (`dev_set_name(&hdev->dev, "%04X:%04X:%04X.%04X", hdev->bus, ...)` in [hid-core.c](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-core.c)); `udevadm info /dev/hidrawN` on the first test device confirms it |

`uaccess` gives the active local session an ACL, not a user logged in
over SSH. A rig that runs over SSH needs a group rule instead
(`GROUP="<group>", MODE="0660"`), which is the lab's choice, not this
file's.

## 9. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Default reader: the header's own thread, with manual mode as the option (this page), or manual only? | Own thread by default. A bench and a script get stamps without writing a thread; `ysp/device.h` takes manual mode and keeps one thread per instance |
| 2 | Which usages open by default: vendor pages only, with `allow_any_usage` for the rest (this page), or everything except system collections? | Vendor pages only. A gamepad then cannot open here by accident and bypass SDL's mapping; a pad on another page is one flag away |
| 3 | How a board speaks over raw HID: the ysp line protocol as text in reports (one decoder, one firmware logic, `YBOX_LINE` unchanged) or a binary report family in `ysp/box.h`? | Text first: `ysp_line` gains a Raw HID build with the same lines, and `YBOX_LINE` decodes them. A binary family only if the bench shows the text's parse cost or report count matters at 8 kHz |
| 4 | Does `ysp/device.h` get `read_stamped` (a minor version) for HID, or does it keep its own stamp after `read()`? | `read_stamped`. Without it, the macOS driver stamp is lost and a batch of reports gets one stamp |
| 5 | Linux enumeration: sysfs files (this page) or libudev loaded at run time (hidapi)? | sysfs. No library, the same method as `ysp/serial.h`, and the uhid test covers it |
| 6 | Should the echo firmware have a feature report, for the feature-call costs of 6.2? The Teensy Raw HID descriptor has none | Not in the Teensy's Raw HID mode (its descriptor is the core's). Measure feature calls on uhid for function, and on a board only when a device that needs them is named |
| 7 | Records: should `ysp/hid.h` write its own records (open, gone, drops) to a `yrt_ring` under a new `YRT_SRC_HID` (14), or leave the log to `ysp/device.h`? | Leave it to `ysp/device.h` in v0.1.0. Reserve 14 in `ysp/rt.h` only when a standalone user needs records |
| 8 | Which platform first? | Linux: uhid tests every path without a device, and the desktop has the rtprio grant. Then Windows (the Teensy on the laptop), then macOS |
| 9 | An RP2040 build of the echo firmware? The earlephilhower core has no `RawHID` object; it needs TinyUSB's HID class | Later. The Teensy 4.0 answers the high-speed question first; the RP2040 adds a full-speed row (1 ms polls) when a lab asks |

## 10. Order of work

Each step ends with its tests passing and its numbers, if any, in
`docs/hid.md`.

1. **Linux probe.** With the rule lines installed:
   `tests/probe/hid/uhid_probe.c` makes a uhid device, finds its hidraw
   node, prints `udevadm info` facts (the DEVPATH of rule line 3), reads
   and writes one report, feature get and set, destroys the device and
   prints the errno of `poll()` and `read()`. Output: the facts this
   page marks unverified for Linux, settled.
2. **The core on the fake.** Key format and match, the descriptor parser
   with its fuzz target, the ring, the stats, the consumer's wait, the
   interrupt, manual mode, `YHID_BACKEND_FAKE`. `hid_test.c`, the
   compile checks, `hid.toml` mutants. Builds on all three OSes; CI.
3. **Linux backend.** sysfs enumeration, open, the reader, write,
   feature, unplug. `hid_uhid_test.c` (7.1) under ASan, UBSan and TSan.
   README row (`hid`, `yhid_`, 0.1.0, tested), `docs/status.md` entry,
   `docs/hid.md`.
4. **The echo board and the bench on Linux.** Compile
   `firmware/ysp_hid_echo` for the Teensy 4.0, the user flashes it. Run
   `tests/compare/hid_bench` against CDC (6.2), with the reader at
   SCHED_FIFO under the rtprio grant, idle and on a loaded bus. First
   rule for events and for streams on Linux. The README status becomes
   "1 machine" (Linux).
5. **The device layer.** `ydev_hid_transport()` and `read_stamped` in
   `ysp/device.h` (minor version), the rigfile glue for `hid:` keys, and
   question 3's choice (a Raw HID build of `ysp_line`, or a binary
   family). `ysp/device.h`'s own tests with the fake HID backend.
6. **Loopback on Linux.** The input and output wiring of 6.3 with line-in
   or the LabStreamer; bounds into the rig profile.
7. **Windows backend.** Enumeration, overlapped reads, writes, feature
   IOCTLs; the `reads_pending` and `os_buffers` measurements (6.4); the
   bench on the laptop against `usbser.sys`; the unplug codes recorded.
8. **macOS backend.** IOKit loaded at run time, the run-loop reader, the
   timestamp callback; the probe for the stamp's unit and for Input
   Monitoring; the bench on the Mac.
9. **Bindings** (`ysp-hid` for Python, a MEX), when the user asks.

## Sources

Read for this page on 2026-12-15:

- hidapi: [README](https://github.com/libusb/hidapi),
  [windows/hid.c](https://github.com/libusb/hidapi/blob/master/windows/hid.c)
  (the feature and output paths from a summary of the file's end, not
  verbatim), [linux/hid.c](https://github.com/libusb/hidapi/blob/master/linux/hid.c),
  [mac/hid.c](https://github.com/libusb/hidapi/blob/master/mac/hid.c) at
  master and at [hidapi-0.14.0](https://github.com/libusb/hidapi/blob/hidapi-0.14.0/mac/hid.c),
  [src/core/hidapi_input_ring.h](https://github.com/libusb/hidapi/blob/master/src/core/hidapi_input_ring.h),
  [issue #371](https://github.com/libusb/hidapi/issues/371). Issue
  searches for dropped reports, the input buffer count and latency found
  no issue on those subjects (titles only).
- SDL: [src/hidapi](https://github.com/libsdl-org/SDL/tree/main/src/hidapi)
  (the tree only).
- Psychtoolbox: [PsychHID](http://psychtoolbox.org/docs/PsychHID),
  [PsychHIDReceiveReports.c](https://github.com/Psychtoolbox-3/Psychtoolbox-3/blob/master/PsychSourceGL/Source/Common/PsychHID/PsychHIDReceiveReports.c)
  (the last fifth from a summary).
- Microsoft: [HidD_SetNumInputBuffers](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/hidsdi/nf-hidsdi-hidd_setnuminputbuffers),
  [Obtaining HID reports](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports),
  [Top-level collections opened by Windows for system use](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/top-level-collections-opened-by-windows-for-system-use).
- Linux: [hidraw](https://docs.kernel.org/hid/hidraw.html),
  [uhid](https://docs.kernel.org/hid/uhid.html),
  [drivers/hid/hidraw.c](https://github.com/torvalds/linux/blob/master/drivers/hid/hidraw.c),
  [drivers/hid/uhid.c](https://github.com/torvalds/linux/blob/master/drivers/hid/uhid.c),
  [include/uapi/linux/hidraw.h](https://github.com/torvalds/linux/blob/master/include/uapi/linux/hidraw.h),
  [include/linux/hid.h](https://github.com/torvalds/linux/blob/master/include/linux/hid.h)
  (`HID_MAX_BUFFER_SIZE 16384`); this desktop's `/dev` nodes, its udev
  rules and its kernel config.
- Apple: [IOHIDDevice.h](https://github.com/apple-oss-distributions/IOKitUser/blob/main/hid.subproj/IOHIDDevice.h),
  [IOHIDBase.h](https://github.com/apple-oss-distributions/IOKitUser/blob/main/hid.subproj/IOHIDBase.h).
  developer.apple.com's pages for these calls returned 404.
- PJRC: [Raw HID](https://www.pjrc.com/teensy/rawhid.html),
  [teensy4/usb_desc.h](https://github.com/PaulStoffregen/cores/blob/master/teensy4/usb_desc.h),
  [teensy4/usb_rawhid.h](https://github.com/PaulStoffregen/cores/blob/master/teensy4/usb_rawhid.h).
  The interval encoding in `usb_desc.c` for high speed was not read; the
  125 us figure rests on the USB 2.0 specification's rule and the
  descriptor value.
- This repository: docs/devices_spec.md, docs/serial.md, docs/screen.md
  ("Raw mice", "Permissions"), docs/rt.md, docs/conventions.md,
  `ysp/serial.h`, `ysp/device.h`, `ysp/box.h`, `ysp/input.h`,
  `ysp/rt.h`, `ysp/rigfile.h`, `ysp/eye.h` (threads, v0.6.2),
  `firmware/ysp_echo`.
