# ysp/dataset.h

Status: v0.4.0, 2026-11-18 (v0.1.0, 2026-10-21). The header's manual is the reference (THE
FOLDER, SESSION.JSON, THE TABLES, THE ZIP). This page records why the
header exists, where it lives, the decisions, and the results.

## Why a header

The player writes a session's data as a folder of CSV files and
`session.json` (experiment_format.md, D9 and 2.10). Gap G13 was that
nothing wrote that folder. The player does not exist yet, so the writer
is library code with tests now, and the player's later work is to call
it.

### Where it lives (the user confirmed the name and the prefix, 2026-10-21)

No document placed the writer. rig_spec 6 and experiment_format.md 2.10
say only "the player" writes each file. trials.md (v0.4) gave the trial
table to `ysp/trials.h` and left "the data file" to the player.

| Option | Verdict |
|---|---|
| A new header, `ysp/dataset.h`, prefix `yds_` | Chosen. The native player, the WebAssembly player and C from the designer's eject path all need the same writer. A header gets the repository's compile checks, tests, mutants and CI on every platform. `yds_` is free in the README's Prefix column |
| In `ysp/trials.h` | Refused. That header is pure computation and stdio. The data set needs `ysp/json.h`, folders and an atomic rename, and has no part in trial sequencing |
| Player code | Refused for now. No player exists, so the code would have no build and no test, and the eject path could not use it |
| Other names | `ysp/session.h` (`yses_`): "session" is already the trial handler's word for one run of `ytr_trials`. `ysp/data.h`: too wide. `ysp/record.h`: "record" is a flip record. "Data set" is D9's own term |

The header sits in the `ysp::methods` CMake group beside `ysp/trials.h`,
whose writer it uses.

## How-to: write a session's data set

1. Build the player's keys of `session.json` in a `ysp/json.h` arena
   (the experiment ID, the pack ID, the rig profile's hash, the session
   fields, the seed, the versions). The writer adds `format`, `version`,
   `closed`, `start_utc`, `rows` and `write_errors`, and refuses those
   keys from you (except `start_utc`).
2. Declare the trial row's columns as for `ytr_data` (`YTR_COL`,
   `YTR_COL_SET`, `YTR_COL_TEXT`), then open:

   ```c
   static yds_dataset ds;                 /* about 770 KB: static storage */
   yds_desc d = { 0 };
   d.dir = "data/P07_20261021T140312Z";   /* must not exist; its parent must */
   d.session = session;                   /* copied */
   d.trial_cols = cols;
   d.n_trial_cols = n_cols;
   if (!yds_open(&ds, &d)) { fputs(yds_error(&ds), stderr); return 1; }
   ```

3. Write rows as they happen. Include `ysp/screen.h`, `ysp/input.h`,
   `ysp/timeline.h` or `ysp/rt.h` before `ysp/dataset.h` to get the
   adapters:

   ```c
   for (i = 0; i < f.n_done; i++) {
       yds_frame fr;
       yds_frame_from_screen(&fr, &f.done[i], trial_index);
       yds_write_frame(&ds, &fr);
   }
   yds_write_trial(&ds, &row);            /* after ytr_update() */
   ```

   Use `yds_trials_writer(&ds)` for `ytr_data_set_*()` and
   `yrsp_data_set()`, and `yds_stream()` for one more table
   (`streams/<name>.csv`, an RDK's steps or a device stream).
4. Log a live change with `yds_session_push(&ds, "changes", change)`.
   Each call rewrites `session.json` atomically.
5. End the session:

   ```c
   if (yds_finish(&ds) < 0) fputs(yds_error(&ds), stderr);
   yds_close(&ds);
   ```

   `yds_close()` alone also finishes, so a cleanup path that only closes
   still marks the data set closed.
6. If the session fails (an error path, an exception, a binding's
   teardown of a data set nobody closed), call `yds_abandon(&ds)`
   instead (v0.2). The files close, and `session.json` keeps
   `"closed": false`, as after a crash.

`examples/dataset/session.c` is a complete program that does this for a
simulated session.

## How-to: make the web form

On the web the folder is in Emscripten's in-memory file system. After
`yds_finish()`, call `yds_zip(&ds, NULL, write, ctx)` and post or
download the bytes that `write` gets, or give a path. The zip is stored
(no compression), with the folder's name as its top folder.

## How-to: read a data set

- pandas: `pd.read_csv("trials.csv")`; R: `read.csv("trials.csv")`.
  Both read every file with their defaults, line breaks in quoted text
  included.
- `ysp/table.h`: `ytb_open_csv()` with `allow_empty`, up to its 32767
  rows. `frames.csv` of a long session has more rows than that.
- Check `session.json` first. `"closed": false` means the session did
  not end normally; the rows in the files are the rows written before
  the end. `rows` gives the count of each file at the finish, and
  `write_errors` names a file that lost rows.

## Decisions

| Question | Decision | Why |
|---|---|---|
| CSV text | Each table is a `ytr_data` with no session (`desc.trials` NULL) | D9 names the trials writer; one writer means one text rule for numbers, missing values, quoting and `_s` names, and its tests and mutants cover every file. No fork |
| A row reaches the OS | When the write call returns (`YTR_FLUSH_ROW`); `YTR_FLUSH_SYNC` on request | The trials writer's measured rule: a crash keeps every row. The cost is below |
| An existing folder | Refused (`YDS_ERR_EXISTS`); its parent must exist | A data set never writes into another one. Making parents would hide a mistyped path |
| A failed open | Checks the trial columns before the folder exists, and removes what it made | A refused column leaves nothing to clean up |
| `session.json` | `ysp/json.h`'s canonical form and one LF; `"closed": false` from the open, `true` at the finish | D9. The canonical form gives one byte string per content |
| Atomic rewrite | Write `session.json.tmp`, sync it to the disk, rename it over | A reader or a crash sees the old file or the new one. The sync is before the rename, so a power cut cannot leave a renamed empty file |
| Rename over a file on Windows | `MoveFileExW(MOVEFILE_REPLACE_EXISTING \| MOVEFILE_WRITE_THROUGH)`, 5 tries 10 ms apart | The C library's `rename()` refuses an existing target on Windows. `MoveFileExW` with REPLACE_EXISTING is one rename on the volume (the method `ysp/rigfile.h` uses for the rig profile). It fails while another program holds the file without FILE_SHARE_DELETE, which virus scanners do for milliseconds; the retries cover that. `ReplaceFileW` was not used: it fails in more cases (another volume, attributes) and gains nothing here. POSIX `rename()` replaces atomically; the folder is synced after it |
| The sync on macOS | `fcntl(F_FULLFSYNC)` on `session.json.tmp` and on the folder after the rename; `fsync()` when the volume refuses it | macOS `fsync()` hands the data to the drive and returns; the drive may hold it in its write cache, and a power cut then loses it (Apple's `fsync(2)` manual page). `F_FULLFSYNC` also asks the drive to flush that cache. A network or FAT volume may refuse it, and `fsync()` is then the most there is (SQLite does the same). Measured on an M2 Mac mini (APFS, median): a `YTR_FLUSH_SYNC` row 3.0 ms against 26 us with `fsync()` alone, which does not reach the flash; a rewrite of `session.json` 7.0 ms against 0.18 ms ([macOS](#macos-v021-2026-11-04)). `YTR_FLUSH_SYNC` rows get the same in ysp/trials.h 0.6.1 or later |
| Writer's keys | `format`, `version`, `closed`, `start_utc` (when absent), `rows` and `write_errors` | `rows` is the check that a file is whole, as the trials sidecar's `rows=N`; `write_errors` says which file has a hole |
| frames.csv's first column | `frame`, not 2.10's `index` | events.csv has a `frame` column; one name joins the two tables. experiment_format.md 2.10 now says `frame` |
| events.csv | One table, a `kind` column, a union of columns | 2.10 lists landings, responses, device events, outputs and marks in one file. A `kind` value per source keeps one file and one reader; an empty cell is a field that the kind does not have |
| `trial_index` in frames.csv and events.csv | Yes | It joins a frame or an event to its trial row without a time window |
| Missing values in frames, events, clock | `_init()` sets each field to the trials writer's missing value; the caller sets what the row has | A zeroed struct would write 0, a value, in every field the caller did not set |
| Stream names | The column rule and unique in more than case | Each name is a file name; on Windows `dots.csv` and `DOTS.csv` are one file |
| A stream's checks with no data set | `yds_stream_check()`: the names taken before, the name, the count, the columns through a caller's `ytr_data`; `yds_stream()` runs the same function | The player's `pl_check()` checks a definition before any folder exists, and must refuse what `yds_stream()` refuses with the same message. A copy of the rules in the player would drift. The caller gives the `ytr_data` (38 KB), so the check allocates nothing and puts nothing large on the stack |
| The zip | Stored, CRC-32, UTF-8 names (bit 11), every date 1980-01-01, the folder's name as the top folder; no zip64 | The pack tool's zip knowledge (`pack/pack_tool.c`), without its alignment and private records. Fixed dates make the bytes depend on the files only (the test pins a digest). A data set of 4 GiB or more does not fit wasm32's memory; on a rig the folder is the data set |
| Memory | A `ytr_data` per table in the handle (16 streams: about 770 KB with 256 columns a table, 380 KB with 64); `session.json`'s values in a heap arena | No allocation per row. The arena grows by the values set, which happens at the open, per live change and at the finish |
| An abnormal end | `yds_abandon()`: close every table file, free the arena, leave session.json as it is | `"closed": true` must mean that the session ended normally. With `yds_close()`, which finishes, as the only end, a binding's teardown after an exception (Python's garbage collector, `clear mex`, the exit of MATLAB) wrote `"closed": true` and the row counts for a session that failed. A crash leaves `"closed": false` already; the abandon gives a cleanup path the same result on purpose |
| The open's failure code | `ds.error_code`, the `YDS_ERR_*` of the last failure, set by every failing call and by `yds_open()` (`YDS_ERR_EXISTS`, `YDS_ERR_IO`, `YDS_ERR_ARG`, `YDS_ERR_NOMEM`) | The conventions keep errors in the handle; `ysp/pack.h` and `ysp/audio.h` keep the code as `error_code`. `yds_open()` returns bool, so without the code the bindings told a folder that exists from one that cannot be made by matching the message text |
| The handle's size with 256 columns a table | Accepted (option c), with the open zeroing a stream's writer only when `yds_stream()` makes it | 256 columns doubled `ytr_data` against 64 (18,760 to 38,224 bytes) and the handle (377,496 to 766,776). Measured below: no row, open or close got slower; the cost was the working set, because the open zeroed the whole handle. Zeroing the used parts only brings the open's working set from 936 to 948 KB down to 340 to 352 KB, below the 64-column handle's 564 KB, with no API change. A lower YDS_MAX_STREAMS default would cut capacity for nothing the lazy zeroing does not already save. Caller storage for `ytr_data`'s columns (a trials API change) saves address space only, which a static handle does not spend |

## Results

On 2026-10-21, Windows 11 (i7-1360P), MinGW-w64 gcc 16.1, MSVC 19.44,
WSL2 Ubuntu 22.04 gcc 11.4, emcc under node 24.19.

| Check | Result |
|---|---|
| `tests/adapt/dataset_test.c`, v0.2.0 (2026-10-25) | 662 checks pass on MSVC 19.44 (/O2 /W4 /WX, C) and MinGW gcc 16.1 (C11 -O2, warnings as errors); 656 on WSL2 gcc 11.4 at -O2 and at -O1 with ASan and UBSan (no Windows lock check). New: `yds_abandon()` after rows, a stream and a live change (the files of the crash test, the table files no longer held, every write, the finish and the zip refused, a second abandon and a close change nothing), on a zeroed handle, after a failed open and after the finish (`"closed": true` stays, the zip works); `ds.error_code` for the open's failures by kind, a write's, and 0 after an open that succeeds. The compile checks build as C99, C11 -O3 and C++17 with warnings as errors on MinGW gcc, WSL2 gcc and MSVC. emcc was not run for v0.2 |
| `tests/adapt/dataset_test.c`, v0.1.0 | On ysp/trials.h v0.6.0: 561 checks pass on MSVC (Release, C) and MinGW (C11), in ctest with every other test (76 of 76 and 81 of 81); 555 on WSL2 gcc at -O2 and at -O1 with ASan and UBSan (no Windows lock checks); 536 under emcc and node (no child process). The ysp_trials Python binding's 163 tests pass on the merged tree. The compile checks build as C99, C11, C11 -O3 and C++17 with warnings as errors on gcc, and with a system header before the header under -std=c11 |
| The golden session | `session.json` at the open and at the finish, the four tables and a stream, byte for byte (`tests/adapt/dataset_golden.h`); every CSV read back by `ysp/table.h`; `session.json` parses and is its own canonical form |
| Crash | A child process writes rows and a live change, then leaves with `_Exit()` (no finish, no stdio flush): `session.json` parses with `"closed": false` and no `rows`, no temporary file, every row of every file reads back. The same in-process while the data set is open |
| Atomic rewrite | A folder in the place of `session.json.tmp`: the rewrite fails, the old file stays byte for byte. On Windows, `session.json` held without FILE_SHARE_DELETE: `YDS_ERR_IO` after the 5 tries, the old file whole, no temporary file; the value is written by the next rewrite |
| The zip | Parsed entry by entry in the test (names, sizes, CRC-32, offsets, modes), the same bytes to a file and to memory, the golden digest; Python's `zipfile` (`testzip()`), Info-ZIP `unzip` and PowerShell's `Expand-Archive` extract the golden zip to the same files |
| pandas | pandas 2 reads every golden file with its defaults, the quoted line break included |
| trials v0.6's data-line columns | A session with a variable and a seed: each row's variable text and `trial_seed` (`yds_seed_text()`) equal the trials writer's own data line (`ytr_format_row()`), and read back from trials.csv as text |
| Mutants (`tests/mutate/dataset.toml`) | v0.2.0: 39 in all, MinGW gcc 16.1: 38 killed, among them the 6 new ones (ds-34 to ds-39: the abandon finishes, leaves the streams' files open, leaves the handle open; the existing folder reported as I/O; the open keeps an earlier code; a failure without a code). ds-35 needs Windows (a held file refuses a writer); on POSIX it survives. v0.1.0: 33 in all, 32 killed; ds-09 (no sync before the rename) survives as expected, since only a power cut shows it |

### A stream's checks with no data set (v0.4.0, 2026-11-18)

`yds_stream_check(taken, n_taken, name, cols, n_cols, scratch, err, cap)`
runs `yds_stream()`'s checks with no data set, no folder and no file: the
name rule, the names taken before it in any case, `YDS_MAX_STREAMS`, then
the columns through `scratch`, which it closes again. It returns
`yds_stream()`'s code and writes `yds_stream()`'s message to `err`, with
the `ysp_dataset: ` prefix of `yds_error()`; `err` is empty on `YDS_OK`.
`yds_stream()` calls the same internal function with its own names, so
the two cannot drift. The player's `pl_check()` (0.15.0) uses it for the
rdk and trace streams ([player.md](player.md#reference-pl_check)). No
struct change; the bindings do not wrap it. ysp-dataset 0.4.0 (Python)
reports the version, with no binding change.

On the Linux desktop (GCC 12.2): `tests/adapt/dataset_test.c` 800 checks
pass (C11 -O2, and -O1 with ASan and UBSan under `setarch -R`). Each `yds_stream()` call of the refusal test first runs
`yds_stream_check()` with the data set's names, and the two give the same
code and message; the check makes no file and leaves no message on
`YDS_OK`. Its own arguments: a NULL scratch, a negative count, a NULL
name in `taken`, an `err` shorter than the prefix (cut, nothing written
past it). `tests/compile/dataset.c` calls it as C and C++. The Python
binding's 21 tests pass (CPython 3.12). Mutants `dk-01` to `dk-07` (the
columns skipped, `yds_stream()` with no names taken, a NULL scratch or
name read, no empty message, a write past a short `err`, no error code),
and `ds-20` and `ds-22` with their new anchors: 9 of 9 killed. The whole
list: 45 killed, `ds-06`, `ds-07` and `ds-35` survive on POSIX and
`ds-09` survives, as before; the three macOS mutants are skipped.

### frames.csv's extension_s (v0.3.0, 2026-11-18)

ysp/screen.h 0.20.0 adds `YSCR_PHASE_EXTENSION`, a renderer extension's
CPU time on the frame thread ([screen.md](screen.md#an-extension-phase-v0200)).
frames.csv gains `extension_s` as its last column (`yds_frame.extension_ns`,
appended; `YDS_FRAME_COLS` 18), so the other columns keep their names and
places for a reader by position. `yds_frame_from_screen()` copies it;
`yds_frame_init()` makes it missing, so a row filled field by field, or
from an older ysp/screen.h, writes an empty cell. The bindings build their
column lists from the header's table: ysp-dataset 0.3.0 (Python,
`FRAME_COLUMNS` has 18) and the MEX `ysp_dataset` 1.1.0.

On the Linux desktop (GCC 12.2): `tests/adapt/dataset_test.c` 659 checks
pass (C11 -O2, and -O1 with ASan and UBSan under `setarch -R`); the golden
frames.csv has the column (one row 131,072 ns, the others 0) and the
golden zip's digest and size (2,943 bytes) are new. `tests/compile/dataset.c`
copies a phase through. The Python binding's 21 tests pass (CPython
3.12.14). Mutants `dx-01` to `dx-03` (the phase not copied, the column
before `gpu_s`, the init leaving it 0): 3 of 3 killed. The MEX
`ysp_dataset` passed a syntax check only (no MEX build here).

### macOS (v0.2.1, 2026-11-04)

The first run on a Mac: an Apple M2 Mac mini, macOS 27.0.1, Apple clang
21, arm64, the internal SSD (APFS, case-insensitive, the default). The
costs are below the table.

| Check | Result |
|---|---|
| `tests/adapt/dataset_test.c` | 702 checks pass, Release and under ASan and UBSan (Debug). The crash test's child process (`_Exit()` after rows and a live change) leaves `"closed": false`, no temporary file and every row; the atomic rewrite keeps the old file when the temporary file cannot be made; streams that differ only in case are refused, as the volume needs |
| `F_FULLFSYNC` (new) | Counted through a test hook: each rewrite of `session.json` calls it once on the file and once on the folder. With a volume that refuses it (the hook returns `ENOTSUP`), the open, a row and the finish still succeed through `fsync()`, and `session.json` says `"closed": true` |
| On APFS | `fcntl(F_FULLFSYNC)` succeeds on a file and on a folder. On `/dev/null` it fails with `ENOTSUP` and `fsync()` succeeds, which is the fallback's case |
| Mutants | `mac-01` to `mac-03` in `tests/mutate/dataset.toml` (the file without `F_FULLFSYNC`, the folder without it, no `fsync()` after a refusal): 3 of 3 killed. They exist on macOS only |

Not done: a power cut. Nothing here shows that the bytes survive one; the
change follows Apple's manual page.

Costs on the Mac, 2026-11-05 at 01:40: the same Mac, AC power, the
console locked, no other build or test running (load average 1.7 to 2.2,
falling). `examples/dataset/bench.c` built twice with
`clang -O2 -std=c11`: as shipped (`F_FULLFSYNC`), and with
`-D'YDS__FULLFSYNC(fd)=(-1)' -D'YTR__FULLFSYNC(fd)=(-1)'`, which takes the
`fsync()` fallback (what v0.2.0 did). Two rounds, alternating. Median
(p99), the two rounds:

| Call | n | `F_FULLFSYNC` (v0.2.1) | `fsync()` (v0.2.0) |
|---|---|---|---|
| Frame row, `YTR_FLUSH_ROW` | 10000 | 2.5 (5.4); 2.0 (4.0) us | 2.8 (5.9); 3.4 (8.2) us |
| Frame row, `YTR_FLUSH_SYNC` | 500 | 2.99 (3.10); 2.99 (3.09) ms | 26 (36); 29 (37) us |
| `yds_session_set()`, the atomic rewrite | 200 | 7.0 (8.1); 7.0 (8.0) ms | 0.18 (0.41); 0.18 (0.38) ms |
| `yds_open()`, empty (n = 20) | 20 | 7.2; 7.3 ms | 0.45; 0.46 ms |
| `yds_finish()` | 1 | 6.2; 7.0 ms | 0.52; 0.55 ms |

`F_FULLFSYNC` makes a synced row 100 times dearer than `fsync()`: 3.0 ms,
about the 2.9 ms that `_commit()` costs on the Windows laptop's SSD. The
26 us of `fsync()` is the cost of not reaching the flash. The rewrite of
`session.json` (two `F_FULLFSYNC` calls) costs 7 ms, the Windows laptop's
8.2 ms. Both stay between trials, as before; no row of `YTR_FLUSH_ROW`
changed.

The handle's size on ysp/trials.h v0.6 (2026-10-21): the same laptop,
MinGW-w64 gcc 16.1 -O2, under the measurement lock (load 1 %), A and B
alternating, three rounds each; A on trials v0.5.1 (handle 377,496
bytes), B on v0.6.0 (766,776 bytes); medians of each round:

| Call | A | B |
|---|---|---|
| Frame row | 11.9, 11.7, 11.6 us | 11.7, 9.0, 9.5 us |
| Event row | 12.9, 11.7, 11.9 us | 11.7, 11.9, 11.7 us |
| Trial row | 9.7, 8.4, 9.2 us | 8.9, 8.9, 10.4 us |
| Open, empty data set (n = 20) | 12.9, 11.9, 12.2 ms | 13.3, 15.4, 13.6 ms |
| Close, empty data set (n = 20) | 10.8, 9.4, 9.7 ms | 11.0, 11.8, 10.2 ms |
| session.json rewrite (n = 200) | 9.5, 8.1, 8.5 ms | 8.4, 8.5, 8.2 ms |

The open and the close are the syncs of `session.json` to the disk;
their spread between rounds (1 to 3 ms) is larger than any difference
between A and B. The working set that the open adds (a static handle,
`GetProcessMemoryInfo()`, three runs): 936 to 948 KB with B zeroing the
whole handle, 340 to 352 KB with B zeroing the used parts (the fix), 564
KB with A.

Costs (`examples/dataset/bench.c`, 2026-10-21): the Iris Xe laptop
(i7-1360P) on AC, Windows 11, its internal SSD (NTFS), MSVC 19.44 /O2,
under the measurement lock (load 1 % at its start). Per call, median
(p99, max):

| Call | n | Cost |
|---|---|---|
| `yds_write_frame()`, `YTR_FLUSH_ROW` | 10000 | 12.0 us (25.3, 193) |
| `yds_write_event()`, `YTR_FLUSH_ROW` | 10000 | 12.3 us (21.1, 410) |
| `yds_write_trial()`, 6 columns | 1000 | 9.2 us (47.1, 225) |
| `yds_write_frame()`, `YTR_FLUSH_SYNC` | 500 | 2.9 ms (7.8, 12.5) |
| `yds_session_set()`: the atomic rewrite | 200 | 8.2 ms (13.1, 14.8) |
| `yds_open()` | 1 | 15.7 ms |
| `yds_finish()` | 1 | 12.1 ms |
| `yds_zip()` of the 1.6 MB folder to a file | 1 | 14.4 ms (114 MB/s) |

A frame row costs about 12 us, under 0.1 % of a 16.7 ms frame; its
worst case (0.2 to 0.4 ms) is a write call that the OS held. Write frame
rows from the frame loop only with that worst case in the budget. A
player that writes them between trials instead must copy them out of
`yscr_frame.done`, which holds them until the next `begin()` only. The
rewrite of `session.json` costs 8 ms (the sync to the disk and the
rename), so it belongs between trials, never in a trial's frames; a
session has a few (the open, the live changes, the finish).

## Bindings

Python `ysp-dataset` 0.2.0 (`ysp.dataset`,
[bindings/python/ysp_dataset](../bindings/python/ysp_dataset/README.md))
and the MEX `ysp_dataset`
([bindings/mex/README.md](../bindings/mex/README.md#ysp_dataset)), added
2026-10-25. Their user is a PsychoPy or Psychtoolbox experiment that
writes its session in this format, so the analysis of a player session
reads it too.

Bound: the open (folder, trial columns, session keys, `sync` for
`YTR_FLUSH_SYNC`), a row of each of the four tables, streams, the
session's set and push, the row counts, the finish, the close and the zip
(bytes or a file), `yds_abandon()`, `yds_seed_text()`. A row is a dict or keywords in
Python, a struct or name-value pairs in MATLAB and Octave; the keys are
the CSV's column names (`onset_s`, not `onset_ns`). Times are seconds,
rounded to the nearest ns with `fma()` (ysp.rdk's method), so ns -> s ->
ns holds below 2^23 s. A time may be negative (a residual, an SOA), and
`None`, `[]` and `NaN` are a missing value: in a data file NaN is
pandas' and MATLAB's own missing value, so the bindings take it as one
instead of refusing it as an argument.

| Question | Decision | Why |
|---|---|---|
| Rows from `ysp.trials` / `ysp_trials` | Generic rows; the caller writes the sequencer's columns as its own | The header opens trials.csv with `desc.trials` NULL (THE TABLES: a tree has several `ytr_trials`), so it takes no session to share. Two extensions (two MEX files) are two shared libraries, each with its own copy of ysp/trials.h; passing a `ytr_trials*` across them is not clean. The tests write each trial's columns from `history()`, `var()`, `jitter().s` and `seed_text(trial_seed())` and check them against `format_row()`, text for text |
| A column's value | Every trials.csv and stream column is a `YTR_COL_SET` column (`YTR_COL_TEXT` for const) | A bound struct field has no missing `bool`; a set column not set is empty for every type. The fixed tables fill the header's structs after their `_init()` |
| The fixed tables' fields | From the header's own `yds__frame_cols`, `yds__event_cols`, `yds__clock_cols`, compiled into the binding | A field the header adds is bound without an edit; the names cannot drift from the files' |
| A refused value | Every value of a row is converted before any is set | A refused row leaves nothing in the writer for the next row |
| Text without allocation | A scratch buffer per handle; Python reads code points with `PyUnicode_ReadChar()`, MATLAB reads `mxChar` (UTF-16; bytes in Octave); the MEX command into a stack buffer | `PyUnicode_AsUTF8()` is Limited API only from 3.10; `PyUnicode_AsUTF8String()` and `mxArrayToString()` allocate per value |
| A `time` column named `_ns` | Refused by the bindings (the header accepts it and writes `_s`) | Every binding value is seconds; the name says so as the file does |
| The GIL | Released in the open, `session_set()`, `session_push()`, `finish()`, `close()` and `zip()`; kept in row writes; a busy flag refuses a second call meanwhile | The syncs cost milliseconds; a row costs microseconds, and getting the GIL back can wait for another thread's switch interval (5 ms) |
| `yds_open()`'s failure class | `ds.error_code` (v0.2) | 0.1.0 matched the message text; the header now keeps the code |
| An abnormal end (0.2.0) | Python: a `with` block left by an exception, `abandon()`, and the teardown of a `Dataset` never finished or closed (with a `ResourceWarning`, as an unclosed file) call `yds_abandon()`; `finish()`, `close()` and a `with` block that ends normally finish. MEX: `'abandon'`, and the end of a handle still open at `clear mex` or at the exit of MATLAB or Octave, abandon; `'finish'` and `'close'` finish | `"closed": true` means a normal end. 0.1.0 finished the data set on every teardown, so a script that failed at trial 40 left `"closed": true` |

### Enums

A column's type is one set, ysp/trials.h's `ytr_col_type` less `CHARS`
(a fixed char array in a bound struct). Python: the members of
`ysp.dataset.ColType` only (`INT`, `INT64`, `DOUBLE`, `BOOL`, `STRING`,
`TIME`, `CONST`), checked with `isinstance`; a string, a bare int, `None`
or another class's member raises `TypeError` that names the class. MEX:
the lower-case names (`'int'`, ..., `'const'`), matched without case; a
number is refused with `ysp_dataset:arg`. The table is
`bindings/python/ysp_dataset/ysp_dataset_bind.h`, which both read
(docs/bindings.md, "One way: enums"). `ysp-dataset` 0.4.0.1 and MEX
`ysp_dataset` 2.0.0, 2026-12-14.

| Decision | Why |
|---|---|
| `"float"` and `"str"` (Python), `'float'`, `'str'`, `'logical'` and `'char'` (MEX) are gone; `double`, `string`, `bool` stay | One name per value. The kept ones are the C names (`YTR_COL_DOUBLE`, `YTR_COL_STRING`, `YTR_COL_BOOL`) |
| `TIME` for `YTR_COL_TIME_NS` | The binding's values are seconds and the name ends in `_s`; `TIME_NS` would say the opposite |
| `ColType` is `ysp.dataset`'s own class, not `ysp.trials.ColumnType` | `ColumnType` is ysp/table.h's `ytb_type` (`AUTO`, `INTEGER`, `NUMBER`, `STRING`), a conditions table's column: other members and values. The name follows the C name, `ytr_col_type`, and the docstring says it is not `ColumnType` |
| MEX `'columns'` keeps its table names (`'frames'`, `'events'`, `'clock'`) | They are names already, and no other language takes them: Python has `FRAME_COLUMNS`, `EVENT_COLUMNS` and `CLOCK_COLUMNS` |
| The data values (an event's `kind`, a frame's `path` and `tier`) stay strings and numbers | They are a row's data, written as they are, not arguments |

The wheel ships the stub `ysp-stubs/dataset.pyi`.

Not bound: the adapters (`yds_frame_from_screen()` and the others take
structs of headers that have no binding; the row keywords are their
fields), `yds_trials_writer()` and `yds_stream_writer()` (used inside
every row), bound and `CHARS` columns, `yds_session()` (read
session.json), and a reader (the header has none; pandas, R and
`readtable` read every file).

Tests, 2026-10-25, i7-1360P laptop, Windows 11:

| Run | Result |
|---|---|
| Python 3.14.3, MSVC build, NTFS | 0.2.0: 23 passed, 1 skipped (the POSIX rename test); with `ysp.trials` and pandas installed (0.1.0: 22 passed) |
| WSL2 Ubuntu 22.04, gcc 11.4, Python 3.10, ext4 | 0.2.0: 23 passed, 1 skipped (the Windows lock test); `-Wall -Wextra` clean but CPython's own `PyModuleDef` initializer warning |
| MATLAB R2023a (MSVC 2022) | `test_mex_dataset`: PASS (93 checks; 0.1.0: 81) |
| Octave 10.1 (MinGW) | `test_mex_dataset`: PASS (93 checks; 0.1.0: 81) |

The tests cover: every column type and its missing values, text with
commas, quotes, line breaks, non-BMP and lone surrogates (U+FFFD), the
refusals and that a refused row writes nothing, the fixed tables' full
rows, streams by id and by name, the 17th stream, session values (nested,
big integers, `uint64`), the writer's keys refused, the finish and the
calls after it, the zip (Python's `zipfile.testzip()`, names, stored,
1980 dates, the same bytes twice and to a file), the folder that exists
and the missing parent, a refused open that leaves nothing, `close()`,
`with` and `close()` finishing the data set; an exception through `with`, `abandon()`, a `Dataset` deleted while open (its `ResourceWarning`), a MATLAB catch block's `'abandon'` and `clear ysp_dataset` with a handle open each leaving `"closed": false`, no `rows` and every row (0.2.0),
`sync`, the files read while open. A crash: a child process (Python's
`os._exit()`; a second MATLAB or Octave killed with `taskkill /F` or
`kill -9`) writes frames, an event, trials, a live change and a stream
row: `session.json` parses with `"closed": false` and no `rows`, no
temporary file, every row reads. The atomic rewrite: on Windows,
`session.json` held open by Python (no `FILE_SHARE_DELETE`) makes
`session_set()` raise `WriteError` after the header's 5 tries, the old
file stays byte for byte, no temporary file, and the next rewrite writes
the value that failed; on WSL2 the rename replaces the held file and the
reader keeps the old one whole. Python checks that the live interpreter
blocks do not grow over 6000 rows.

Costs, 2026-10-25, the same i7-1360P laptop on AC, Windows 11, its
internal SSD (NTFS, the user's temporary folder), each run alone under
the measurement lock (load 20 % and 0 % at the start), 10000 calls after
200 to warm up, median (p99, max):

| Call | Cost |
|---|---|
| Python 3.14.3, a no-op function with 4 keywords (the interpreter alone) | 0.3 us (0.6, 13) |
| Python `write_frame()`, 4 keywords | 8.6 us (22.4, 252) |
| Python `write_event()`, 5 keywords, 2 of them text | 10.1 us (45.6, 805) |
| Python `write_trial()`, 6 columns | 8.4 us (24.0, 224) |
| Python `session_set()`, the atomic rewrite (n = 100) | 8.3 ms (15.6, 15.6) |
| MATLAB R2023a `'write_frame'`, 4 name-value pairs (`tic`/`toc`) | 20.1 us (81.6, 3444) |
| MATLAB `'write_event'`, 5 pairs, 2 of them text | 22.1 us (95.6, 2131) |
| MATLAB `'write_trial'`, 6 pairs | 19.4 us (98.9, 341) |

A Python row costs what the header's row costs in C (12 us in the table
above, another day): the write call dominates, and the binding adds no
measurable time over the interpreter's call. A MATLAB row costs about
twice that: the MEX call and `tic`/`toc` add the rest. Both are below
0.2 % of a 16.7 ms frame at the median; the worst cases (0.8 ms in
Python, 3.4 ms in MATLAB, one call in 10000 each) are write calls the OS
held, as in C. Write rows from the frame loop only with that in the
budget, and keep `session_set()` and `sync=True` between trials.

## Not done

- No fuzz target: the header parses no input. `session.json`'s values
  come in as a built `ysp/json.h` tree, the rows as structs, and the zip
  reads back the files that the writer wrote.
- No zip64: a file or a zip of 4 GiB or more is refused.
- A write failure on a real disk is simulated in the test (the trials
  writer's failure flag), not made; the trials writer's own tests fail a
  write function.
- A failed open after the folder exists (a table that cannot be
  created) is not reached by a test; its clean-up has no mutant.
- No adapter for `ysp/device.h`'s output records (`YDEV_REC_OUT`) or an
  LSL inlet's samples: the player fills `yds_event` and stream rows from
  them.
- No power cut on any disk. macOS ran the tests (v0.2.1); its costs are
  not measured yet.
