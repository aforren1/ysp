# ysp/pack.h and the pack tool: design notes

This note holds the pack format, the reader `include/ysp/pack.h` (prefix
`ypak_`), the pack tool (the library `pack/ysp/pack_tool.h`, prefix
`ypt_`, and the CLI `ypak`) and the bindings of the reader. Sections 2 to 7
are the reference. The sections after them explain the design, then come
the decisions and the measurements. The plan that asked for the pack is
section 5 of [rig_spec.md](rig_spec.md). Where this page and rig_spec 5
disagree, this page wins.

The numbers come from three machines:

- **The laptop**: Windows 11, an i7-1360P (4 P-cores with 2 threads each
  and 8 E-cores, 16 logical processors; AVX2, no AVX-512) on AC. WSL2
  Ubuntu 22.04 on the same machine gave the Linux runs that name WSL2.
- **The Linux desktop**: Debian 12, an i5-14500, gcc 12.2.
- **The Mac mini**: Apple M2, macOS 27.0.1. Only the reader's test ran
  there.

## 1. Scope

Settled in rig_spec 5, and not reopened here: one zip
file in store-only mode; entries aligned to 4 KB; readable by any zip
tool; a browser reads the central directory from the tail and then only
the entries it needs, by HTTP range; compression per resource, never on
the container; the pack can be appended to the player executable; a
manifest with a format version and, per entry, a checksum, the source
file's hash, the tool version and the exact derivation; the runtime
refuses an unknown format version; canonical in-memory forms equal the
on-disk forms (audio is widened to float at load).

## 2. Reference: the container

A pack is a zip file (APPNOTE 6.3.10) with the profile below. The reader
refuses a file that is outside the profile, with a message that names the
field and the tool that writes a correct pack. File extension:
`.ysppak`.

### 2.1 Layout

```
[ executable, padded with zeros to a multiple of 4096 ]   only in an appended copy
local header 0   "ysp/manifest.json"   extra: [zip64] 0xD935 padding
data 0           at a multiple of 4096 from the zip start
local header 1   next name in bytewise order
data 1
...
local header n-1
data n-1
central directory   n records, same order, each with the 0x7379 record
[ zip64 end record, zip64 locator ]      only when needed
end of central directory record, comment "ysp-pack/1 ..."
```

- There are no gaps. Local header i + 1 starts at the end of data i. The
  central directory starts at the end of the last entry's data. The
  reader checks this, so the only bytes that no hash covers are the
  zero padding (checked) and the comment (fixed syntax).
- "The zip start" is the offset of local header 0 in the file: 0 for a
  pack alone, the padded executable size for an appended copy.

### 2.2 Fixed fields

Every field below has one value, so the container bytes follow from the
entries alone (section 7).

| Field | Value |
|---|---|
| Compression method | 0 (stored) |
| General purpose flags | 0x0800 (UTF-8 names). Bit 0 (encryption) and bit 3 (data descriptor) are refused |
| Version needed | 20; 45 when the entry has a zip64 field |
| Version made by | 0x0314 (UNIX, 2.0); 0x032D when zip64 |
| DOS time, date | 0, 0x0021 (1980-01-01 00:00) |
| CRC-32 | of the data, in both headers |
| Sizes | compressed = uncompressed; 0xFFFFFFFF in both header fields and the real sizes in the zip64 field when size >= 0xFFFFFFFF |
| Internal and external attributes | 0, and 0100644 << 16 (a regular file, rw-r--r--) |
| Disk numbers | 0 |
| File comment | none |
| Other extra fields | none (no timestamps, no UID or GID) |

### 2.3 zip64

The tool writes zip64 fields only where APPNOTE requires them:

- An entry of 0xFFFFFFFF bytes or more: a zip64 field in its local header
  with both sizes (APPNOTE 4.5.3), and in its central record with both
  sizes.
- A local header offset of 0xFFFFFFFF or more: that offset in the central
  record's zip64 field, after any sizes.
- A central directory offset of 0xFFFFFFFF or more, or 65535 entries or
  more: the zip64 end record and locator. The end record then holds
  0xFFFFFFFF or 0xFFFF in the fields that overflow.

The rule depends only on sizes and offsets, so the output is the same
every time. The reader accepts the zip64 field whenever it is present and
checks that its values agree with the 32-bit fields that do not overflow.

### 2.4 Alignment

The local header's extra field ends with Android's alignment record
(APPNOTE extra field list: 0xD935, "Android ZIP Alignment Extra Field"):

| Bytes | Value |
|---|---|
| 2 | 0xD935 |
| 2 | 2 + p |
| 2 | 4096, the alignment |
| p | zeros |

p is the smallest value that puts the data at a multiple of 4096 from the
zip start. The record is at least 6 bytes, so p can be 0 and is at most
4095. The central directory carries no padding.

Why 4096 holds in memory too: the reader maps the whole file (2.10). A
mapping starts on a page boundary, so data that is 4096-aligned in the
file is 4096-aligned in memory. Apple silicon and some Linux arm64
kernels have 16 KB or 64 KB pages; whole-file mapping makes that
irrelevant. Unbuffered I/O (512 or 4096-byte sectors) works on entry
boundaries.

### 2.5 The private central directory record (0x7379)

Each central directory record carries this extra field after any zip64
field. 0x7379 is not in APPNOTE 6.3.10's list of header IDs. Zip tools
skip it.

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | 0x7379 |
| 2 | 2 | 28, the data size (the record is 32 bytes) |
| 4 | 1 | record version, 1 |
| 5 | 1 | 0 |
| 6 | 2 | kind (2.11) |
| 8 | 4 | flags: bit 0 STREAM (read through a cursor, verified per chunk); other bits 0 |
| 12 | 8 | data offset from the zip start |
| 20 | 8 | entry hash (2.8) |
| 28 | 4 | index of the entry's first hash in `ysp/chunks`, or 0xFFFFFFFF for an entry of at most one chunk |

The data offset lets a browser fetch an entry with one range request
from the central directory alone. The reader checks it against the local
header (30 + name + extra) when it first reads the entry.

### 2.6 The comment

The end record's comment is ASCII, one line, no line end:

```
ysp-pack/1 manifest=sha256:<64 hex> cd=xxh64:<16 hex>
```

- `1` is the format version, or `2` for a pack that holds color glyphs
  (5.6; the tool writes the lowest version that holds the pack).
  The reader refuses any other value: "pack format 3; this reader
  (ysp/pack.h VERSION) reads formats 1 to 2; update the player or rebuild
  the pack".
- `manifest=` is the pack ID (2.8).
- `cd=` is the XXH64 (seed 0) of the central directory bytes. A zip tool
  that changes the pack keeps the comment and changes the directory, so
  the reader then refuses the pack: "the central directory does not match
  its hash; was the pack changed by another zip tool? Rebuild it with
  ypak".

### 2.7 Names

Reader rule (what any pack may contain): valid UTF-8 (no overlong forms,
no surrogates), 1 to 1024 bytes, no byte below 0x20, no 0x7F, no `\`, no
`/` at the start or end, no empty component, no `.` or `..` component.
The tool's `extract` applies the writer rule to every name before it
writes a file.

Writer rule (what the tool writes): components of `A`-`Z`,
`a`-`z`, `0`-`9`, `.`, `_`, `-`, joined by `/`; a component does not
start with `.` and does not end with `.`; a component is not a Windows
device name (CON, PRN, AUX, NUL, COM1 to COM9, LPT1 to LPT9, with or
without an extension); each component at most 255 bytes; no two names
equal after ASCII case folding.

Lookup is exact, byte for byte, and case-sensitive. When a lookup fails,
the reader's message names a case-insensitive match if one exists.

Reserved: names that start with `ysp/` are the format's own entries
(`ysp/manifest.json`, `ysp/chunks`). The tool refuses them in a source
description.

The extension of a name states its canonical form (2.11), for example
`faces/f01.ysptex`, not `faces/f01.png`. The manifest records the source
path, so a script that names the source can be resolved.

### 2.8 Hashes and the pack ID

| Hash | Over | Where | Checked by |
|---|---|---|---|
| CRC-32 (zip) | each entry's data | both zip headers | `ypak verify`, any zip tool (`unzip -t`) |
| XXH64 chunk hashes | each 1 MiB chunk of an entry, seed 0 | `ysp/chunks` (entries of two or more chunks) | the reader, per chunk, on first read |
| Entry hash | XXH64, seed = entry size, over the entry's chunk hashes as little-endian u64 | 0x7379 record; manifest | the reader, per entry |
| SHA-256 | each entry's data; each source file | manifest | `ypak verify`, `ypak rebuild`, `sha256sum` on extracted files |
| Pack ID | SHA-256 of the bytes of `ysp/manifest.json` | comment; printed by `ypak info`; logged by the player | the reader at open |
| Directory hash | XXH64 of the central directory | comment | the reader at open |

- An entry of k chunks has chunk hashes c_0 to c_(k-1), where k =
  max(1, ceil(size / 2^20)) and an empty entry has one empty chunk. The
  entry hash is the same function for every size, so one code path checks
  a whole entry and a streamed one.
- The manifest lists the SHA-256 of every other entry, so the pack ID
  commits to every byte of every entry. The container bytes follow from
  the entries (2.2), and `ypak verify` checks that the container is the
  canonical one.
- None of these hashes is a signature. They find corruption, not
  forgery, as in ysp/table.h. A pack from another lab is checked for
  memory safety, not for authenticity (rig_spec 6, sandbox).

`ysp/chunks`, kind CHUNKS:

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPCHNK1" |
| 8 | 4 | version, 1 |
| 12 | 4 | log2 of the chunk size, 20 |
| 16 | 8 | n, the number of hashes |
| 24 | 8 | 0 |
| 32 | 8 n | chunk hashes, little-endian, entry by entry in pack order |

The reader verifies `ysp/chunks` and the manifest whole at open; their
records have no chunk index, whatever their size. A chunk list for the
manifest would be circular for a manifest past 1 MiB, about 2500
entries, because the manifest lists the chunk table's hash. A 7.2 GB
film adds 55 KB to `ysp/chunks`.

### 2.9 Limits

| Limit | Value | Why |
|---|---|---|
| Entries | 1 to 1,048,576 | The index is 32 bytes an entry (32 MB at the limit). |
| Name | 1024 bytes, 255 a component | Portable path limits. |
| Central directory | 256 MiB | Bounds the reader's one allocation. |
| Entry and pack size | below 2^62 bytes | Offsets plus sizes never overflow int64. |
| Comment | the line of 2.6, at most 255 bytes | |

### 2.10 Hostile input

The player opens packs from other labs. The reader treats every byte as
hostile:

- The end record is searched for in the last 65,557 bytes only (22 bytes
  plus the largest comment). The zip64 locator and end record must agree
  with it.
- Every offset and size is checked in 64-bit arithmetic with overflow
  checks before use. Every extra field is walked with its length bounded
  by the record.
- Entry count, central directory size and offset agree between the end
  record, the zip64 record and the walk.
- Every rule of 2.2 to 2.7 is checked: method, flags, version needed,
  sizes, names, order (strictly ascending after entry 0, which also
  refuses duplicates), contiguity, alignment, the 0x7379 record, the
  comment.
- On first access to an entry, the reader checks its local header
  against the central record (signature, name bytes, CRC, sizes, method,
  flags, extra length) and that the padding is zeros (libzip's
  consistency check does the first part).
- Every kind's header (section 4) is bounds-checked by its view function
  before a pointer leaves the reader. The deep checks of a form stay with
  its owner (`ytb_open_view()`, `ygfx_cset_check()`, `ycol_cal` checks,
  ysp/audio.h's WAV parser, `yvid` index checks).
- `tests/fuzz/pack_fuzz.c` (libFuzzer, as `table_fuzz.c`): its input is a
  pack in memory; it opens it, looks up every name and random ones, reads
  every entry whole and through a cursor, runs every view, and repeats the
  open through the incremental path (2.12) with the bytes in pieces. The
  test also flips every bit of a small pack and truncates it at every
  length: each result is refused or reads correct data.

### 2.11 Kinds

| Id | Kind | Extension | Canonical form | Built |
|---|---|---|---|---|
| 1 | MANIFEST | `ysp/manifest.json` | section 3 | yes |
| 2 | CHUNKS | `ysp/chunks` | 2.8 | yes |
| 3 | EXPERIMENT | any | opaque bytes; the manifest names the media type | yes |
| 4 | FILE | any | opaque bytes (a license, a readme, data a script reads) | yes |
| 5 | TABLE | `.pstb` | ysp/table.h's PSTB block | yes |
| 6 | CALIBRATION | `.yspcal` | ysp/color.h's `ycol_cal`, 62528 bytes | yes, see open question 1 |
| 7 | FONT | `.ttf`, `.otf`, `.ttc` | the font file, unchanged | yes |
| 8 | CURVESET | `.yspcset` | curve set format v1 (docs/gfx.md) in a container | yes |
| 9 | GLYPHRUNS | `.ysprun` | laid-out text blocks | yes |
| 10 | ARTWORK | `.yspart` | layers over a curve set | yes |
| 11 | AUDIO | `.wav` | WAV at the project rate | yes |
| 12 | SHADER | `.yspshd` | the fragment body, mode and reflection | yes |
| 13 | TEXTURE | `.ysptex` | ysp/gfx.h planes, raw or QOI | yes |
| 14 | VIDEO | `.mpg`, `.mp4` | the media file, CFR, closed GOPs, no B-frames | yes |
| 15 | VIDEO_INDEX | `.yspvi` | ysp/video.h's index | yes |
| 16 | FRAMESEQ | `.yspvseq` | ysp/video.h's frame sequence | yes |
| 17 | ALPHA | `.yspalpha` | exact alpha coverage at stated sizes | no (4.11) |
| 18 | SCRIPT | | reserved (Luau source and bytecode) | no |
| 19 | EXTENSION | | reserved (native modules by hash, rig_spec 12) | no |

The reader refuses a kind it does not know (principle 4). Adding a kind
raises the format version.

### 2.12 Reader API: `include/ysp/pack.h` (`ypak_`, `YPAK_`)

A single header in the house style: C99 floor (it builds as C99, C11 and
C++17), no dependency, private XXH64, SHA-256 and CRC-32, nothing
allocated after open. The header's manual is the reference; in short:

| Call | What it does |
|---|---|
| `ypak_open(&pk, &desc)` | Opens from `desc.path` (mapped whole), `desc.data` (memory, 8-byte aligned), `desc.reader` (bytes by range) or `desc.tail` (incremental). Returns `bool`: true when open, or for `desc.tail` when it wants bytes (`pk.need_len > 0`); false with the message in `ypak_error()` and the code in `pk.error_code` |
| `ypak_feed(&pk, bytes, n)` | Incremental open: exactly the range `pk.need_off`, `pk.need_len` asked for; `YPAK_NEED` again or 0 |
| `ypak_find`, `ypak_find_n`, `ypak_at`, `ypak_first_of` | Lookup by name (binary search), by index, by kind (the EXPERIMENT) |
| `ypak_data(&pk, &e)` | The entry's bytes, zero-copy, checked and verified by the policy; NULL without a mapping or memory |
| `ypak_check(&pk, &e, bytes, n)` | Checks bytes the caller fetched: exactly `[header_off, data_off + size)` |
| `ypak_cursor_init`, `ypak_cursor_read` | A stream: `ypak_cursor_read` has the signature of `yau_reader.read` and `yvid_reader.read`; verifies each 1 MiB chunk on its first read |
| `ypak_verify_all` | Every entry at once (a preflight) |
| `ypak_verify_entry(&pk, &e)` | One entry at once, whatever the policy; `YPAK_ERR_ARG` for an incremental pack |
| `ypak_id`, `ypak_describe` | `sha256:<hex>`, and one log line that names the policy |
| `ypak_xxh64*`, `ypak_entry_hash`, `ypak_sha256*`, `ypak_crc32` | The hashes, for the tool and for callers |
| `ypak_cset_view`, `ypak_art_view`, `ypak_runs_view` (`ypak_runs_find`, `ypak_runs_str`), `ypak_shader_view`, `ypak_texture_view`, `ypak_qoi_decode`, `ypak_qoi_encode` | The pack's own forms (section 4): bounds of their headers only |
| `ypak_name_ok` | The reader's name rule (2.7) |

- **A path** (`YPAK_FILE`, on unless `YPAK_NO_FILE`): one read-only
  mapping of the whole file (`CreateFileMappingW` and `MapViewOfFile` at
  offset 0, the path converted from UTF-8; `mmap` on POSIX). Windows maps
  views only at 64 KB offsets, so per-entry views are not used. On macOS,
  as on Linux, the mapping is a plain `mmap(PROT_READ, MAP_PRIVATE)`: no
  `madvise()` and no `F_NOCACHE`. Neither has been measured on any
  platform; add one only if a cold-open measurement shows a gain. Apple
  silicon maps 16 KB pages, so a mapped base is 16 KB aligned and every
  entry keeps its 4096 alignment (checked on the Mac mini,
  [Platforms](#platforms)).
- **Memory**: the whole pack, 8-byte aligned; entry data is then at least
  8-byte aligned, and 4096-aligned when the base is.
- **A range reader**: the reader copies the central directory and the
  chunk table at open. A cursor needs scratch of `min(size, 1 MiB)` and
  reads whole chunks into it.
- **Incremental** (the browser): open with the file's last bytes (64 KB
  or more); the call asks for the central directory if the tail lacks it,
  then the manifest's range, then the chunk table's. The reader does no
  I/O. A tail of the whole file opens in one call.
- **Memory use**: at open, 56 bytes an entry for the index and one flag
  byte per entry and per chunk, plus the central directory and the chunk
  table without a mapping: from `desc.arena`, or one `YPAK_MALLOC` each.
  With an arena that is too small, open returns `YPAK_ERR_FULL` with
  `pk.need`. Nothing after open (the bench counts 0).
- **Threads**: after open, any number of threads may call the lookups,
  `ypak_data()`, `ypak_check()` and their own cursors. Verified flags are
  bytes set with release semantics. `ypak_error()` holds the last failure
  of any thread.
- **Frame budget**: nothing in the reader runs on the frame thread after
  load except lookups (0.06 to 0.14 us measured, [Reader
  costs](#reader-costs)). The player calls `ypak_data()` at load. A cursor
  verifies on the thread that reads, a decode or producer thread; one
  chunk costs 0.27 ms there.
- **Not built**: finding the pack before an Authenticode certificate
  table (open question 10). A pack must end at its file's end.
## 3. Reference: the manifest

`ysp/manifest.json`, kind MANIFEST, entry 0, with no chunk list (it is
hashed whole at open). UTF-8 JSON (RFC 8259) in one fixed form (section
7): keys in bytewise order at every level. ysp/json.h reads every
description and manifest and writes this form (its YJS_WRITE_PRETTY,
docs/json.md). It is the source description
(section 5) plus what the build computed. An abridged example from the
test corpus:

```json
{
  "audio": {
    "channels": 2,
    "rate": 48000
  },
  "entries": [
    {
      "crc32": "...",
      "derivation": {
        "allow_empty": false,
        "by": "ysp/table.h 0.1.0",
        "delimiter": ",",
        "op": "csv",
        "types": {
          "word": "string"
        }
      },
      "kind": "table",
      "name": "conditions.pstb",
      "sha256": "...",
      "size": 400,
      "sources": [
        {
          "path": "conditions.csv",
          "sha256": "..."
        }
      ],
      "xxh64": "..."
    }
  ],
  "experiment": {
    "entry": "experiment/main.json",
    "media_type": "application/vnd.ysp.experiment"
  },
  "format": "ysp-pack",
  "tool": {
    "libraries": {
      "layout": "ylay 0.1.0 skribidi dee63d6ba76aeddd49dea6d1b2508cf9aa391f46 sha256:ff058faa...,sha256:36ce7aec... harfbuzz 14.6.0 sheenbidi ... libunibreak ... budouxc ...",
      "lodepng": "e584a8490db1b76b81bf298c11c09d3b55d9c270",
      "ysp/audio.h": "0.2.1",
      "ysp/color.h": "0.1.0",
      "ysp/gfx.h": "0.10.5",
      "ysp/json.h": "0.1.0",
      "ysp/outline.h": "0.2.1",
      "ysp/pack.h": "0.1.0",
      "ysp/table.h": "0.1.0"
    },
    "name": "ypak",
    "version": "0.3.0"
  },
  "version": 1
}
```

Rules:

- `version` equals the comment's version. The reader checks the comment;
  `ypak verify` checks both.
- `tool.libraries`: the version of each library the tool built with.
  `layout` is there only when the pack has a GLYPHRUNS entry, so the core
  and the full tool give one pack ID for a pack both can build (5.1).
- `entries` lists every entry except the manifest, in pack order, with
  `ysp/chunks` included. `size`, `sha256`, `xxh64`, `crc32` and `stream`
  equal the container's (`ypak verify`).
- `sources`: each input file, by its path relative to the source
  description, `/` separators, and its SHA-256. For a definition, the
  SHA-256 of its canonical bytes, which is the entry's too (4.12).
  `from`: entries of this
  pack that the entry is made from (a curve set's font, glyph runs' fonts;
  for the experiment's glyph runs also the experiment entry and the
  tables whose levels gave texts, 4.5).
- `derivation`: `op` (the step), `by` (the library and version that did
  it; for glyph runs, `ylay_stamp()`'s line with every font's SHA-256), and
  the parameters: the resource's keys from the source description plus the
  defaults the tool applied, so the record is complete without the tool's
  documentation. Some values are records only and are not taken back by a
  rebuild: `faces` and `fs_type` (font), `role` (calibration), `resolve`
  and `backward` (curve set), `contract` and `validated` (shader),
  `convert` (audio), `formulas` and `text_columns` (a table from a
  workbook), `icc` (texture), `command` (video), `experiment` and
  `derived` (the experiment's glyph runs: a rebuild derives them again),
  every key of a frame sequence's and a video index's derivation. A VIDEO_INDEX entry is not a
  resource of the description: its video makes it again.
- Numbers are integers. A real-valued parameter is a JSON string with the
  decimal text the tool parsed (`"1e-4"`), read by ysp/table.h's
  locale-free, correctly rounded parser. The tool refuses a JSON number
  with a fraction or an exponent and says to write a string.
- Durations, where any appear, are in seconds.
- No time, date, host name, user name, absolute path, or compiler. These
  differ between builds of the same pack; leaving the compiler out keeps
  the pack ID the same for every build of one tool version whose entries
  agree (they do: [The same bytes from every
  compiler](#the-same-bytes-from-every-compiler)).
- `experiment`: the entry the player interprets and its media type
  (opaque, rig_spec 6). At most one entry has kind EXPERIMENT.
- `audio`: the project rate and channel count.
- `private: true`: the source description marked the pack private (open
  question 7).
- `license`: per entry, the SPDX expression the source description gives.

## 4. Reference: the kinds

Fields are little-endian; offsets are from the entry's start. The new
forms start with an 8-byte magic, a u32 version (1) and a u32 header size;
every section starts at a multiple of 16 and the entry's size is a
multiple of 16. "Pool" is a region of UTF-8 strings, each followed by a
NUL, named by offset and length. The views check exactly these fields;
the deep checks stay with each form's owner.

### 4.1 TABLE

The PSTB block (docs/table.md, format 1), unchanged; `ytb_open_view()` reads
it in place. Source: CSV or TSV through `ytb_open_csv()`. Parameters:
`delimiter` (`","`, `";"` or `"\t"`; default `","`), `types` (column name
to `"integer"`, `"number"` or `"string"`), `allow_empty` (default false).

Source `.xlsx` or `.xlsm` (`op` `"xlsx"`): one worksheet
becomes CSV text (`ypt_xlsx_read()`, `pack/import.c`), and
`ytb_open_csv()` reads that text, so a workbook and the CSV that Excel
would write give the same table, with full precision. Parameter `sheet`:
the sheet's name; the first sheet when not given. The manifest records
the sheet read. The rules:

- Row 1 names the columns; its cells must be text. A column without a
  name in row 1 must be empty: a value there is refused by its cell
  reference (PsychoPy drops such a column without a word).
- A number keeps the text the workbook stores (`0.25`,
  `1.0000000000000001E-2`); ysp/table.h's parser reads it. A boolean is
  `TRUE` or `FALSE`. A formula gives its saved value; the manifest counts
  them (`formulas`). A formula with no saved value is refused: the tool
  computes no formula.
- A column whose every value is a text cell is `"string"`, so `007` keeps
  its zeros as the workbook shows it; the manifest lists these columns
  (`text_columns`). `types` in the description comes first.
- Refused by cell reference: a date or a time (a cell format with day,
  month, year, hour or second, or a built-in date format), an error value
  (`#N/A`), a cell type the reader does not know. A date in a conditions
  file is a datetime in PsychoPy and a serial number in the file; a table
  holds numbers and text, so the author picks one.
- Refused by name: a password-protected workbook (an OLE file, not a
  zip), an old `.xls`, zip64, a part that inflates past 64 MiB, a part
  whose CRC-32 or size does not match, a DOCTYPE, an entity other than
  XML's five.
- Shared strings with rich text are joined; phonetic guides (`rPh`) are
  left out; `_xHHHH_` escapes (ECMA-376) are decoded.

Measured on PsychoPy's 23 demo workbooks ([Readers against other
readers](#readers-against-other-readers)): every one reads, and every
cell equals openpyxl's value.

### 4.2 CALIBRATION

The `.yspcal` file (62528 bytes), unchanged, loaded with
`ycol_cal_load()` before it is stored. The derivation records
`"role": "preview"`: a calibration in a pack is for preview and
simulation; the player never applies it on a rig (open question 1). One
function in the tool (`calibration_role()`) decides this.

### 4.3 FONT

The font file, unchanged: TrueType, CFF OpenType, or a collection of up
to 16 faces. A font whose color glyphs are CBDT, sbix or SVG and that has
no COLR is refused; a COLR font with them is stored without them (`"op":
"drop_tables"`, 5.6). Every face is opened with `yol_font_view()`. The
license rule is open question 7. The tool reads
each face's OS/2 `fsType` and refuses a face marked restricted license
embedding (bits 0 to 3 equal 2) unless the source description sets
`"private": true`. One function in the tool (`font_license_ok()`) decides
this. The derivation records `faces` and face 0's `fs_type` (-1: no OS/2).

### 4.4 CURVESET

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPCSET1" |
| 8 | 4 | version 1 |
| 12 | 4 | header size 64 |
| 16 | 4 | units: 0 em (a font), 1 user units (artwork) |
| 20 | 4 | G, the glyph table size, below 2^24 |
| 24 | 4 | flags: bit 0, every glyph of the face is built; bit 1 (pack format 2), color: paint records first, layer glyphs past the font's (5.6) |
| 28 | 4 | face |
| 32 | 8 | n_texels |
| 40 | 8 | n_words, a multiple of 4 |
| 48 | 8 | texels offset, 64 |
| 56 | 8 | words offset, 64 + 16 n_texels |
| 64 | | texels (4 f32 each), then words (u32): curve set format v1 (docs/gfx.md), the words starting 0x43505359, 1, G |

Parameters: `from` (the FONT entry), `face` (default 0), `glyphs`
(`"all"`, the default, or `"used"`: .notdef and the glyphs the pack's
glyph runs use from that face), `tol` (the CFF cubic tolerance in em,
default `"1e-4"`). Built resolved, with backward lists (as `pack/layout`
builds its sets), checked with `ygfx_cset_check()`. The view gives
pointers for `ygfx_cset_desc`; nothing is copied. Note that "YSPC", the
words' magic, is also the start of a `.yspcal` file; the kind, not the
bytes, says what an entry is.

### 4.5 GLYPHRUNS

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPGRUN1" |
| 8 | 4, 4 | version 1, header size 112 |
| 16 | 5 x 4 | n_fonts (at most 64), n_blocks, n_runs, n_items, n_lines |
| 36 | 4 | 0 |
| 40 | 8 x 8 | offsets of fonts, blocks, runs, items, clusters, lines, the pool; the pool's size |
| 104 | 8 | 0 |

Each section follows the one before at the next multiple of 16. Records:

- font, 16 bytes: the CURVESET entry's name and the FONT entry's name
  (pool offset and length each).
- block, 96 bytes: key, text, language (pool offset and length each);
  size, width, line height, color (f32); direction and alignment as given,
  the resolved direction (i32); n_missing (u32, always 0: the tool refuses
  text that a font lacks); w, h (f32); first run, run count, first item,
  item count, first line, line count (u32); 8 bytes 0. Blocks are sorted
  by key, keys unique.
- run, 16 bytes: font index, size (f32), first item (from the block's
  first item), count. Version 2 (pack format 2, 5.6): the font
  index is 16 bits and the 16 above it are flags, bit 0 a run of color
  glyph layers (`YPAK_RUN_PAINT`); version 1 has them 0.
- item, 32 bytes: `ygfx_citem` as ysp/gfx.h takes it.
- cluster, 4 bytes per item: the codepoint offset where its cluster starts.
- line, 32 bytes: x, baseline, width, ascent, descent (f32), text start,
  text end (u32), 0.

Parameters: `fonts` (FONT entry names in fallback order, or
`{"font", "face"}`; each needs a CURVESET entry made from it), `blocks`
(`key`, `text`, `size` required; `width`, `line_height`, `color`, as
decimal strings, default `"0"`; `dir` `auto`, `ltr` or `rtl`; `align`
`start`, `end` or `center`; `lang`, BCP 47). Spans are not built.

#### The experiment's glyph runs

When the experiment entry is a definition (JSON with `"format":
"ysp-experiment"`, experiment_format.md), the tool lays out every text
its `text` stimuli can show. Nothing in the description asks for it.

- Entry: one GLYPHRUNS entry, the experiment entry's name with
  `.ysprun` for its extension: `experiment/main.json` gives
  `experiment/main.ysprun`. No entry when no stimulus is a text.
- Block key: the text and its style (D14), built by `ypak_runs_key()`
  in ysp/pack.h, which the tool and the player both call (below). Two
  stimuli of one style that show one text share one block.
- Style: the stimulus's `font` (face 0), `size`, `width`,
  `line_height`, `align`, `dir` and `lang`; defaults as for a listed
  block; color 0. These are every input of a block's layout that can
  differ between blocks of one entry. Not in the key: the entry's
  fallback fonts (one list for the whole entry), color (the palette
  position, 0 in every derived block), and the draw properties (`x`,
  `y`, `layer`, the color the stimulus draws in).
- Texts: a literal string (`"$$..."` is the literal `"$..."`); the
  levels of a string column of every table any node's
  `timeline_variables` names (`"$word"`); a node's `vars` value or each
  of its `choice` items; every value of a lookup's `map`, whichever keys
  the trials can reach. Each recursively, at most 8 variables deep.
- Fonts: each stimulus's font needs a FONT entry and a CURVESET entry
  made from it. Each derived text is laid out with its stimulus's font
  first, so two stimuli in two fonts are each shaped in their own.
- A GLYPHRUNS resource with the entry's name adds to it: its `blocks`
  are laid out with its `fonts`, and its `fonts` are fallbacks after
  each stimulus's font (a font for characters the stimulus's font
  lacks). Its `fonts` and `blocks` may then be empty. A listed block
  may not take a derived key. The entry's fonts are the listed fonts in
  order, then the stimuli's by name.
- `derivation`: `fonts` and `blocks` as listed (a rebuild takes them
  back), `experiment`, and `derived`, each derived block with its
  `stimuli` (every stimulus that shows it, sorted) and `font` (records:
  a rebuild derives them again and the byte comparison checks them).
- A text that the tool cannot know is refused, with the stimulus's
  name (5.5 lists each form and its message). A definition of
  another version is refused; bytes that are not JSON, or JSON of
  another format, stay opaque, but bytes that name `"ysp-experiment"`
  and do not parse are refused with the line and column.

##### The block key

`ypak_runs_key(&style, text, n, buf, cap)` in ysp/pack.h gives
the key's bytes; this is their exact format, so a player in another
language (the web) can build the same bytes:

```
FONT#FACE|SIZE|WIDTH|LINE_HEIGHT|ALIGN|DIR|LANG|TEXT
```

| Field | Bytes |
|---|---|
| FONT | the FONT entry's name, as in the pack (writer rule, 2.7); it has no `#` and no `|` |
| FACE | the face in decimal, no sign, no leading zeros (`0`) |
| SIZE, WIDTH, LINE_HEIGHT | the double's shortest decimal that reads back to it, as `yjs_format_double()` writes it (json.md, Canonical numbers): `72`, `0.8`, `0.30000000000000004`; plain from 10^-18 to below 10^21, else `d.ddde+E` or `d.ddde-E`; `-0` and `0` are `0`. WIDTH and LINE_HEIGHT are `0` when the stimulus omits them |
| ALIGN | `start`, `end` or `center` |
| DIR | `auto`, `ltr` or `rtl` |
| LANG | the BCP 47 tag as written (`A`-`Z`, `a`-`z`, `0`-`9`, `-`), or empty |
| TEXT | the text's UTF-8 bytes, unchanged, to the end of the key (no NUL); it may hold `|` and `#`, since every field before it is free of them |

The separators are `#` (0x23) after FONT and `|` (0x7C) after every
other field but TEXT. A loader reads the numbers as doubles (ysp/json.h
`yjs_double()`), so `72`, `72.0` and `7.2e1` give one key. Example, the
Stroop word RED: `fonts/NotoSans-Regular.ttf#0|72|1000|0|start|auto||RED`.
Blocks are in bytewise order of their keys, so `ypak_runs_find()` finds
one by binary search.

### 4.6 ARTWORK

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPARTW1" |
| 8 | 4, 4 | version 1, header size 80 |
| 16 | 4 | n_layers |
| 20 | 4 | 0 |
| 24 | 4 x 8 | the viewBox: x, y, width, height (f64) |
| 56 | 8 | layers offset, 80 |
| 64 | 8 | curve set offset, 80 + 16 n_layers |
| 72 | 8 | curve set size; the entry ends with it |

A layer, 16 bytes: glyph id in the set, rgba (the file's sRGB color and
opacity, unconverted), source (1 fill, 2 stroke), element index. The
curve set is a CURVESET body with units 1. Parameter: `tol` (viewBox
units; `"0"`, the default, is 1e-4 of the viewBox's larger side).

### 4.7 AUDIO

A WAV file as ysp/audio.h reads it (RIFF, RF64 or BW64; 16-bit, 24-bit,
24 in 32, or 32-bit float; 1 channel or the project's count), at the
project rate. The tool parses it with `yau_wav_probe()` (ysp/audio.h)
and refuses a float sample that is not a number. Exact
conversions, recorded as `"convert"`: unsigned 8-bit to 16-bit, 32-bit
integers whose low byte is 0 to 24 in 32, 64-bit floats that are exact in
32-bit float to 32-bit float; the result is a canonical WAV (fmt and data
only). Anything else, and any rate other than the project's, is refused
with a message that says what to export. Parameter: `stream` (flag
STREAM).

Parameter `resample` (open question 4): `"sinc_best"`
resamples a file at another rate to the project rate with libsamplerate
0.2.2's best sinc converter (`SRC_SINC_BEST_QUALITY`; BSD-2-Clause,
pinned, `tools/vendor_pack.py`), offline, so the player still never
resamples. The samples are widened to float exactly first, as ysp/audio.h
does at load, and the result is a 32-bit float WAV (`op` `"resample"`).
The derivation records `from_rate` and `clipped`, the count of samples
past full scale (a resampled peak can pass it; float holds it, and the
author sees the count). Without `resample`, a rate other than the
project's is refused, and the message names the parameter.
libsamplerate is compiled without FMA contraction (`-ffp-contract=off`),
so every compiler gives the same samples (the test corpus pins a
resampled file). Measured ([Resampling](#resampling)): a 997 Hz sine at
44.1 kHz comes out at 48 kHz within 5.2e-8 of the ideal sine, 140 dB
below its amplitude, away from the file's first and last 200 samples.

### 4.8 SHADER

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPSHAD1" |
| 8 | 4, 4 | version 1, header size 64 |
| 16 | 4 | mode: 0 modulation, 1 color, 2 add (`ygfx_shader_mode`) |
| 20 | 4 | flags: bit 0 reads `ysp_time`, bit 1 reads `ysp_seed`, bit 2 validated by glslang (never set: glslang is not linked, open question 5) |
| 24 | 4 | params: bit k for `ysp_param(k)` with a literal k; all ones when a k is not a literal |
| 28 | 4 | textures: bits for `ysp_tex0` to `ysp_tex2`, `ysp_utex0` |
| 32 | 4 | `YGFX_SHADER_CONTRACT` at build (open question 11) |
| 36 | 4 | 0 |
| 40 | 8 | XXH64 of `ygfx_shader_wrap()`'s output at build |
| 48 | 4, 4 | body offset (64), body length |
| 56 | 4, 4 | name offset (right after the body's NUL), name length |

The body and the entry's name follow, each with a NUL. The player wraps
the body itself (`ygfx_pipeline()`); it refuses another contract version
and logs a different wrap hash. Parameter: `mode` (required).

### 4.9 TEXTURE

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | "YSPTEXR1" |
| 8 | 4, 4 | version 1, header size 64 |
| 16 | 4, 4 | w, h (1 to 65536) |
| 24 | 4 | format: `ygfx_format`'s value (R8 1, RG8 2, RGBA8 3, R16F 4, RGBA16F 5, R32F 6, RGBA32F 7, R16UI 8) |
| 28 | 8 | `ygfx_encoding`'s bytes as `ygfx_texture()` takes them: matrix, range, transfer, primaries, siting, chroma_nearest, 0, 0 (see the table below) |
| 36 | 4 | compression: 0 raw, 1 QOI (RGBA8 only) |
| 40 | 8 | stored bytes |
| 48 | 8 | raw bytes (w h texel size) |
| 56 | 8 | XXH64 of the raw rows, tight, row 0 at the top |
| 64 | | the data |

R16F and RGBA16F are stored as f32 (what ysp/gfx.h takes). Source: PNG,
decoded by lodepng (pinned, `tools/vendor_pack.py`). Defaults by PNG
type: 8-bit gray to R8, gray and alpha to RG8, RGB, RGBA and palette to
RGBA8 (RGB gets alpha 255), 16-bit gray to R16UI (little-endian); 16-bit
color needs `"format": "rgba32f"` (k / 65535 as f32). A `format` that
would drop or round values is refused. `encoding`: `srgb` (the default
for 8-bit), `linear` or `device`; a 16-bit PNG has no default. A `gAMA`
other than 45455 and a `cHRM` other than sRGB's are refused by name.
`compression`: `raw` (default) or `qoi`; the reader's
`ypak_qoi_decode()` checks the raw hash.

An ICC profile (a PNG's `iCCP`, a JPEG's `APP2` chunks) is accepted when
it is sRGB's and refused otherwise (`ypt_icc_srgb()`): an RGB
matrix-and-curves profile whose colorants are within 0.002 of sRGB's D50
values and whose three curves are within half a code of 255 of sRGB's at
every code. The manifest records `"icc": "srgb"`. 3 of the 4 profiles in
PsychoPy's demo photographs are sRGB's (two `sRGB IEC61966-2.1`, one
compact `c2`), so a rule that refused every profile would refuse most
photographs; the fourth, a laptop panel's profile (`Color LCD`,
colorants 0.04 off, a gamma of 1.8), is refused. The tool converts no
color: an sRGB profile says what `"encoding": "srgb"` says.

Source JPEG (`op` `"jpeg"`): decoded by stb_image 2.30
(pinned, `tools/vendor_pack.py`), after `ypt_jpeg_read()` checks the
frame and the segments. Gray to R8, color to RGBA8 (alpha 255); `rgba8`
for gray and `rgba32f` (k / 255, as an 8-bit PNG gives) widen exactly;
`r8` from color, `rg8` and `r16ui` are refused. `encoding` defaults to
`srgb`, so color needs `primaries` as an RGB PNG does. Refused by name:
an EXIF orientation other than 1 (programs disagree on whether to turn
the picture: save it turned, with orientation 1), CMYK, 12-bit samples,
lossless, hierarchical and arithmetic coding, two frame headers, ICC
chunks out of order or missing, a profile that is not sRGB's, a file
with no end marker, and a file too short for its frame (every 8x8 block
costs at least one bit): stb_image would decode a cut file with zeros in
place of the missing data. The fuzzer found the second case: 1,450 bytes
that claimed 512 x 62977 and decoded. JPEG decoders do not agree to the bit: on
PsychoPy's photographs stb_image and libjpeg-turbo differ by at most 3
codes, except the second-to-last column of an image with horizontally
halved chroma (up to 20 codes; [Readers against other
readers](#readers-against-other-readers)). The texture holds
stb_image's bytes, and the manifest names the decoder.

The encoding bytes are the `enc` of `ygfx_texture_desc` (ysp/gfx.h),
copied unchanged: the tool refuses at build every texture that
`ygfx_texture()` would refuse at load for its encoding, so the player
guesses nothing. `primaries` (`bt709` or `device`) is given only where the
table asks for it; elsewhere it is refused.

| Format | `encoding` | `primaries` | Bytes 28 to 31 | At load |
|---|---|---|---|---|
| any | `linear` | refused | 0, 0, 0, 0 | Linear values: every use (color, modulation, add, coverage, a shader's texture) |
| r8, rg8 | `srgb`, `device` | refused | RGB 1, full 2, the transfer (sRGB 3, device 1), device 1 | A color image; gray is the display's white at each level |
| rgba8, rgba32f | `device` | refused | 1, 2, 1, 1 | A color image; the codes go through the display's own transfer |
| rgba8, rgba32f | `srgb` | required | 1, 2, 3, then BT.709 2 or device 1 | A color image. `bt709`: converted through the rig's calibration, which must have chromaticities (`ygfx_texture()` refuses without one). `device`: the transfer decoded, the RGB shown as the display's |
| r16ui | `linear` only | refused | 0, 0, 0, 0 | Linear values; ysp/gfx.h decodes no transfer on R16UI: use `"format": "rgba32f"` for sRGB or device codes |

Why `primaries` is required for sRGB codes in RGB and has no default: an
untagged PNG does not say whether its RGB is BT.709's or the display's,
and an `sRGB` chunk says BT.709 while most laboratories show images as
the display's RGB. Either default would be a guess that changes the light;
the build stops and names both choices. Gray needs no choice: it has no
chromaticity of its own. The tool does not linearize 8-bit sRGB codes:
in 8 bits that merges the dark codes (the 256 sRGB codes become 183 linear
codes; codes 0 to 6 all become 0, and 7 to 17 all 1), so ysp/gfx.h
decodes the transfer per pixel instead. An
encoded texture draws as a color image only; a coverage, mask, modulation
or shader texture is built `linear`.

### 4.10 VIDEO, VIDEO_INDEX, FRAMESEQ

A VIDEO entry is the media file, unchanged, with flag STREAM; its
VIDEO_INDEX entry is the `.yspvi` index from `yvid_index_make()`; a
FRAMESEQ entry is a `YSPVSEQ1` file, unchanged, with flag STREAM. The
manifest records ffmpeg's argument vector and version. The reader reads
them as it reads any entry: a cursor feeds `yvid_desc.reader`, and the
index entry is `yvid_desc.index`.

A `video` resource makes two entries: the media file, named by `name`
(it ends in `.mp4` or `.mpg`, and the bytes must be that form), and
`name` + `.yspvi`, the index, as ysp/video.h finds an index beside a
file. Parameters:

- `source`: the media file, or ffmpeg's input.
- `ffmpeg`: the arguments between the input and the output. With it, the
  tool runs `ffmpeg -nostdin -hide_banner -loglevel error -y
  [ffmpeg_input] -i SOURCE [ffmpeg] -threads N OUTPUT` (no shell; each
  argument as given) and stores the output. The tool sets the encode's
  thread count N ([The ffmpeg step: threads and the
  CPU](#the-ffmpeg-step-threads-and-the-cpu)): `-threads
  N` before the output, and for libx265 `pools=N:frame-threads=F`
  appended to the author's `-x265-params` (or added as `-x265-params`
  when there is none), where F is x265's own rule for a pool of N
  threads (1 below 4, 2 from 4, 3 from 8, 4 from 16, 5 from 32). Every
  encoder measured gives other bytes with another thread count, and the
  same bytes with the same count under any CPU affinity, on Windows and
  on Linux ([ffmpeg: a fixed thread count on other
  machines](#ffmpeg-a-fixed-thread-count-on-other-machines)). So the
  count is recorded like any other
  parameter, and a rebuild runs ffmpeg with the recorded count. A thread
  setting of the author's (`-threads`, or `threads=`, `pools=`,
  `frame-threads=`, `lookahead-threads=` in `-x264-params`,
  `-x265-params` or `-x264opts`) is refused by name: `threads` is the
  only way to set the count.

  The tool also adds the flags that keep an encoder's bytes the same on
  another CPU and another build of the same ffmpeg version (open
  question 12): `info=0` in libx265's `-x265-params`
  (x265's info message names the build's OS and compiler and the CPU
  flags it found), and `-flags +bitexact -dct int -idct simple` for
  mpeg1video and mpeg2video (their SIMD DCTs give other bytes than the C
  ones). `+bitexact` is appended to the author's `-flags` when there is
  one. The encoder is the last `-c:v` (or `-vcodec`, `-codec:v`, `-c`,
  `-codec`); without one, ffmpeg's default for the form: mpeg1video for
  `.mpg`. The author's `info` in `-x265-params`, and `-dct`, `-idct` or a
  `-flags` value with `-bitexact` for an MPEG encoder, are refused by
  name. The command records the flags. mpeg2video is refused before the
  encode runs: the video index (pl_mpeg) reads MPEG-1 only and misreads
  mpeg2video's output ("GOP length changes"), so the step would fail
  after the encode. Use mpeg1video for `.mpg`, or libx264 or libx265 for
  `.mp4`.

  **libx264 has no such flag.** A libx264 entry rebuilds byte for byte
  only on a CPU on which x264 takes the same instruction-set path: its
  AVX2 code and its AVX code gave different bytes ([ffmpeg: a fixed
  thread count on other
  machines](#ffmpeg-a-fixed-thread-count-on-other-machines)), at
  every thread count, and no x264 option removes the difference. A
  rebuild on another CPU fails and names the first entry that differs.
  An author who needs a pack that any machine rebuilds encodes with
  mpeg1video (an `.mpg` entry) or libx265 (an `.mp4` entry).

  Input options in `ffmpeg_input` are not touched: decoding gives the
  same frames on any thread count. `ffmpeg_input`: input options, before
  `-i` (a raw source: `-f rawvideo -pix_fmt gray -s 64x48 -framerate
  30`). The derivation's `by` is the first line of `ffmpeg -version`, and
  `command` is the vector with `{source}` and `{output}` for the paths, so
  the manifest names no path of the machine. The same text is the index's
  note. A first line (without its copyright) of 256 bytes or more is not
  cut: the tool takes it as an ffmpeg that does not run, so a build stops
  and a rebuild takes the pack's output (5.3). A cut line could equal
  another version's. `ypak --ffmpeg PATH` names the program; the default
  is `ffmpeg` on the PATH.
- `threads`: the encode's thread count N, an integer from 1
  to 64, with `ffmpeg` only. Default: the building machine's logical
  processors (`GetActiveProcessorCount()`, `sysconf(_SC_NPROCESSORS_ONLN)`),
  at most 64. The derivation records the count
  used, so a pack built without `threads` rebuilds with the count of the
  machine that built it. Two machines with other counts build two packs
  with two IDs from one description; give `threads` when the pack ID must
  not depend on the machine that builds it first.
- `color`: `matrix`, `range`, `transfer`, `primaries`, `siting`, by
  ysp/video.h's names (`bt709`, `limited`, `bt1886`, `bt709`, `left`).
  What the stream states wins; a field that contradicts it is refused
  (`yvid_index_make()`). MPEG-1 defaults to BT.601, limited, BT.1886,
  BT.709, center.

The index is made by decoding every frame: MPEG-1 with pl_mpeg (pinned,
`tools/vendor_pack.py`), on every platform; H.264 and HEVC in MP4 with
Media Foundation's software decoder, on Windows only (H.264 decoding is
exact by the standard, so every decoder gives the index's hashes,
docs/video.md). ysp/video.h refuses what is not canonical, by name: a
variable rate, B-frames, a GOP that changes, an edit list, 10-bit, and
the rest of its CANONICAL FORM. The index's derivation records codec,
size, rate, frames, GOP and color.

`frameseq`: the file from `yvid_seq_open()`, unchanged, after every byte
is checked: the header and its hash, the canonical color (RGB formats as
device values, YUV formats with every field stated), each frame's header
against the index, its data against its XXH64 (QOI frames decoded), the
zero padding, and the index at the file's end. Only a frame header's
capture fields (times, trial, event) are free. The derivation records
frames, size, format, compression and rate.

### 4.11 ALPHA (not built)

Exact alpha coverage at stated sizes; the form follows the first
experiment that needs it. No experiment has needed it, so the tool
refuses `"kind": "alpha"` with that reason.

### 4.12 EXPERIMENT and FILE

A FILE entry holds its source's bytes, unchanged. The experiment comes
from the description's top-level `"experiment": {"entry", "source",
"media_type"}`. When the source is a definition (JSON with `"format":
"ysp-experiment"`, experiment_format.md), the entry holds its canonical
bytes: the canonical form of ysp/experiment.h, with every
key at its default left out, and one LF after it, with the derivation
`{"op": "canonical", "by": "ysp/experiment.h VERSION"}`. The entry's
SHA-256 is then the experiment ID (D2). Other experiment bytes stay as they
are (`"op": "copy"`). A definition also gives the experiment's glyph runs
(4.5), and the loader checks it first (5.4).

## 5. Reference: the tool

### 5.1 Library and CLI

`pack/ysp/pack_tool.h`, `pack/pack_tool.c`, `pack/tool_impl.c` and
`pack/pack_impl.c` (prefix `ypt_`), a C11 library in the pack tool's tree
beside `pack/layout`. The two implementation files compile the
implementations of ysp/pack.h, ysp/json.h, ysp/table.h, ysp/outline.h,
ysp/gfx.h (without SDL: the shader wrapper and the curve set check),
ysp/color.h, ysp/audio.h (without miniaudio: the WAV probe), ysp/video.h
(`yvid_index_make()` with pl_mpeg, and Media Foundation on Windows),
ysp/experiment.h and ysp/trials.h (the definition's loader, 5.4),
ysp/timeline.h and ysp/rt.h once, so a program that links the library
defines none of them. `pack/import.c` holds the readers of other formats
(`.xlsx`, JPEG, ICC), and `pack/derive.c` lists the definition's texts
(4.5).

The CMake target `ysp_pack_tool` is the library; ypak and the tests link
it. It has two parts:

| Target | Files | What |
|---|---|---|
| `ysp_pack_tool_code` | `pack_tool.c`, `import.c`, `derive.c`, `tool_impl.c` | The tool, and the implementations of the headers that only the tool uses: ysp/video.h and ysp/outline.h |
| `ysp_pack_impl` | `pack_impl.c` | The implementations of the headers that the tool shares with the player, without SDL and miniaudio |

A program that also links the player (the designer) links
`ysp_pack_tool_code` and the player's `ysp_player_impl`, and not
`ysp_pack_impl`: one implementation of each header, with SDL and
miniaudio ([designer.md](designer.md), "Decisions of step 3"). Each
header in `pack_impl.c` must also be in `player/impl.c`; put a header that
the player does not implement in `tool_impl.c`.
It also links lodepng and stb_image (each compiled as C from the fetched
file, its warnings off) and, in the full tool only, `pack/layout`
(Skribidi and HarfBuzz). It builds with MSVC, MinGW, Linux gcc and emcc,
so the designer can run the same code in the browser. The tool test has
passed under node only on a build that had no video, frame sequences,
workbooks, JPEG textures or resampling; the tool with them has not run
there, and the ffmpeg step cannot run in a browser.

Third-party code, each fetched at a commit and checked by SHA-256
(`tools/vendor_pack.py`), none committed. The manifest names each
(`tool.libraries`), with `,tree-differs` when the fetched file is not the
pinned one:

| Code | License | Pin | Use |
|---|---|---|---|
| lodepng | zlib | `e584a8490db1b76b81bf298c11c09d3b55d9c270` | PNG (open question 8) |
| stb_image.h 2.30 | public domain or MIT | nothings/stb `2c980bb`, `stb_image.h` SHA-256 `594c2fe3...` | JPEG |
| pl_mpeg.h | MIT | phoboslab/pl_mpeg `c871f2b`, SHA-256 `3a8cb30c...` (the top-level `YSP_FETCH_PL_MPEG` pin) | MPEG-1 indexes |
| libsamplerate 0.2.2 | BSD-2-Clause | libsndfile/libsamplerate `c96f5e3` (tag 0.2.2), 10 files, `src_sinc.c` SHA-256 `8e59137d...` | resampling |

Two builds of one tool. The CLI, the library's calls and the pack format
are the same in both:

| Build | CMake | Fetch once | Kinds |
|---|---|---|---|
| Core | `YSP_BUILD_PACK=ON` | `tools/vendor_pack.py --write` (lodepng, stb_image, pl_mpeg) | every kind but GLYPHRUNS: tables, calibrations, fonts, curve sets, artwork, audio, shaders, textures, video, frame sequences, files, the experiment; and verify, list, info, extract, cat, rebuild, append |
| Full | `YSP_BUILD_PACK=ON` and `YSP_BUILD_LAYOUT=ON` | also `tools/vendor_layout.py --write` | all, GLYPHRUNS too |

Configure stops with the fetch command when a file set is missing. The
core build compiles the library with `YPT_NO_LAYOUT` (a public definition
of the `ysp_pack_tool_code` target) and links no layout code. It refuses a
GLYPHRUNS resource by name ("glyph runs need the layout library; this
ypak was built without it"), so `ypak rebuild` of a pack with glyph runs
also fails there. It also refuses a definition with
text stimuli, whose glyph runs it would derive ("the experiment's texts
need glyph runs, and glyph runs need the layout library"); a definition
without text stimuli builds. `ypak` with no arguments prints "core build" on its
second line.

The manifest names the layout library (`tool.libraries.layout`) only when
the pack has a GLYPHRUNS entry. So for a pack without
glyph runs the two builds write the same bytes and the same pack ID, and
each `ypak` verifies and rebuilds the other's pack. CI checks this: the
tool test of each build writes `core.ysppak` from one description, and the
two files must be identical. A CURVESET with `"glyphs": "used"` takes its
glyphs from the pack's glyph runs; without glyph runs it holds .notdef only,
in both builds.

Sizes and build times: [The core and the full tool: size and build
time](#the-core-and-the-full-tool-size-and-build-time).

`ypak`, the CLI (`pack/ypak.c`):

| Command | What it does |
|---|---|
| `ypak build SRC.json -o OUT.ysppak [--ffmpeg PATH]` | Builds a pack from a source description. Warnings (`warning: ...`) go to standard error and do not stop the build |
| `ypak verify PACK` | Every check: structure, canonical container, CRC-32, XXH64 tree, SHA-256 per entry against the manifest, the manifest against the 0x7379 records, the pack ID. Exit 0 only when all pass |
| `ypak list PACK` | Name, kind, size, data offset, flags |
| `ypak info PACK` | Pack ID, format, tool, experiment, project audio |
| `ypak extract PACK [NAME...] -C DIR` | Writes entries, applying the writer's name rule; does not overwrite without `--force` |
| `ypak cat PACK NAME` | One entry to standard output |
| `ypak rebuild PACK --sources DIR [-o OUT] [--ffmpeg PATH]` | 5.3; a pack appended to a program is refused (rebuild the pack it was made from) |
| `ypak append PLAYER PACK -o OUT` | Pads the player to 4096, appends the pack with absolute offsets, rewrites the comment's directory hash. The pack ID does not change. A pack already appended is refused |

Exit codes: 0, 1 with the message on standard error, 2 for a usage
error. Every write goes to a temporary file that is renamed at the end,
so a failed build leaves no pack.

### 5.2 The source description

JSON in the manifest's form, without the computed fields (`size`,
`sha256`, `xxh64`, `crc32`, `sources[].sha256`, `tool`). A resource
gives its parameters as its own keys; the manifest moves them under
`derivation`, adds `op`, `by` and the defaults, and `ypak rebuild` moves
them back. The designer
writes it; a person can too. Names default to the source path with the
kind's extension.

```json
{
  "format": "ysp-pack-source",
  "version": 1,
  "experiment": { "entry": "experiment/main.json", "source": "main.json",
                  "media_type": "application/vnd.ysp.experiment" },
  "audio": { "rate": 48000, "channels": 2 },
  "resources": [
    { "name": "conditions.pstb", "kind": "table", "source": "conditions.csv",
      "csv": { "delimiter": ",", "types": { "contrast": "number" } } },
    { "name": "fonts/NotoSans-Regular.ttf", "kind": "font", "source": "fonts/NotoSans-Regular.ttf",
      "license": "OFL-1.1" },
    { "name": "fonts/NotoSans-Regular.yspcset", "kind": "curveset",
      "from": "fonts/NotoSans-Regular.ttf", "glyphs": "all" },
    { "name": "text/pages.ysprun", "kind": "glyphruns", "fonts": ["fonts/NotoSans-Regular.ttf"],
      "blocks": [ { "key": "intro", "text": "Press a key to start.", "size": "32", "width": "800", "lang": "en" } ] },
    { "name": "art/fixation.yspart", "kind": "artwork", "source": "art/fixation.svg" },
    { "name": "audio/beep.wav", "kind": "audio", "source": "audio/beep.wav" },
    { "name": "shaders/plaid.yspshd", "kind": "shader", "source": "shaders/plaid.glsl", "mode": "modulation" },
    { "name": "faces/f01.ysptex", "kind": "texture", "source": "faces/f01.png", "compression": "qoi" },
    { "name": "faces/f02.ysptex", "kind": "texture", "source": "faces/f02.jpg", "primaries": "device" },
    { "name": "blocks.pstb", "kind": "table", "source": "blocks.xlsx", "sheet": "Conditions" },
    { "name": "video/intro.mp4", "kind": "video", "source": "raw/intro.mov",
      "ffmpeg": ["-an", "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", "-bf", "0", "-g", "30",
                 "-keyint_min", "30", "-sc_threshold", "0", "-x264-params", "open-gop=0:scenecut=0",
                 "-video_track_timescale", "30000"] },
    { "name": "video/gratings.yspvseq", "kind": "frameseq", "source": "video/gratings.yspvseq" }
  ]
}
```

The JSON reader is strict (RFC 8259, depth and size bounds, duplicate keys
refused, unknown keys refused by name) and is fuzzed like the reader.

### 5.3 The rebuild check

A methods section cites the pack ID. A reader of the paper checks it:

1. Get the sources and the `ypak` release that the manifest names
   (`tool.version`, `tool.build`).
2. `ypak rebuild PACK --sources DIR`. The tool reads the manifest, checks
   the SHA-256 of each source (of a definition: of its canonical bytes,
   5.4) and names the first that differs, runs every
   derivation again, writes a new pack, and compares it with the original
   byte for byte. It prints `identical` or the first entry and offset that
   differ, and exits 0 only on `identical`.
3. An `exec` step (ffmpeg) runs again only when the same program version
   is present; otherwise the tool says so, checks the recorded output by
   its hash, and rebuilds everything downstream of it. When `ffmpeg
   -version` gives another first line than the
   derivation's `by`, or ffmpeg does not run, the video entry's bytes come
   from the pack (read through ysp/pack.h, so checked by their hashes),
   the report prints a `note:` line, and the index is made again from
   them. An index that cannot be made here (an MP4 index off Windows) is
   taken from the pack the same way. The source's SHA-256 is checked in
   either case. With the same version, the step runs with the
   derivation's `threads`, whatever this machine's count.

CI builds the test corpus pack on Windows and on Linux and compares every
entry with `tests/pack/corpus.sha256`, so each OS and compiler must make
the same bytes (open question 2).

### 5.4 The experiment definition at build

When the experiment entry is a definition (JSON whose `format` is
`"ysp-experiment"`, experiment_format.md), the tool loads it with
`yexp_load()` and stores `yexp_canonical()`'s bytes and one LF (4.12), in
`ypak build` and `ypak rebuild`. Other experiment bytes are copied
(`"op": "copy"`). A definition that the loader refuses stops the build
with the loader's first message and its line and column. The experiment
is built after the tables and every other entry that the loader asks
about, and before the glyph runs.

| The loader's check | At build |
|---|---|
| `entry()` | The tool's entries, by kind |
| `column()`, `level()` | The tool's tables, by `ytb_open_view()`; a number's level is its canonical text |
| `rules()` | `ytr_rules()` on the leaf's table. Not a dry open: an open needs the track objects and the display's rate, which the player has |
| `role()`, `sigrole()`, `param()`, `check_ops()` | Skipped: the tool has no rig, and does not check values against the headers' tables |

The tool links ysp/trials.h for `ytr_rules()` and does not need SDL. It
stores definitions of format versions 1 and 2 the same way; version 2
adds no key to a `text` stimulus, so `ypt_derive_texts()` finds the texts
of both the same way (4.5). A definition of a version the loader does not
read is refused by its version.

- **The source's SHA-256** in the manifest is that of its canonical
  bytes, as the entry's is. `ypak rebuild` hashes the canonical bytes of a
  source whose entry has `"op": "canonical"`, and its message says so. So
  `sha256sum` of the source file matches the manifest only when the
  source is canonical, as the designer writes it (experiment_format.md
  2.12).
- **Lookups.** The loader checks, per leaf, that a lookup's map has a key
  for every level its `by` can take (experiment_format.md 2.2), and
  warns about a key that no level reaches. `ypt_check_lookups()` in
  `pack/derive.c` does the same check for version 1 definitions, with a
  work bound of 5,000,000 steps; it stays, with its test and mutants, but
  the build does not call it, so a warning is not given twice. The rules are in [The definition's
  canonical bytes and its lookups](#the-definitions-canonical-bytes-and-its-lookups).
- **Warnings** go one line each to `ypt_options.warn` (NULL: quiet);
  `ypak build` and `ypak rebuild` give standard error. An error is the
  build's message, as every refusal is.

| Case | Message (after `ypak: experiment 'NAME': `) |
|---|---|
| A level without a key (error) | `stimulus 'word': 'text': the lookup's map has no key for "blue", which '$word' can take in node 'main'; a lookup needs a key for every level of its 'by'` (at most 8 levels, then `and N more`) |
| A key no level reaches (warning) | `warning: experiment 'experiment/stroop.json': stimulus 'word': 'text': no level of '$word' reaches the map's key "purple"; a typo, or a level the trials no longer have?` |

The place is `stimulus 'S'`, `template 'T'` or `node 'a/b'`, and the
key is its path inside (`text`, `columns.feedback`,
`response.trigger.code`, `events[1].props.x`, `x.map.false` for a lookup
inside a map). A control byte in a name, key or level prints as `?`, so
a message stays one line.

### 5.5 What the tool refuses in the experiment's texts

Each is an error; the build stops and leaves no pack. The message
starts `ypak: experiment 'NAME': stimulus 'S':`.

| Form | Example | Message (after the prefix) |
|---|---|---|
| A built-in variable used directly | `"text": "$outcome"`, `"$trial_index"`, `"$rt_s"` | `'$outcome' is a built-in variable, whose text is not known at pack build; give each text with a lookup: {"by": "$outcome", "map": {...}}` |
| A session field | `"$participant"`, a field of `session.fields` | `'$group' is a session field, given at session start; its text cannot be laid out at pack build` |
| A name that is nothing (a jitter, a typo, a column of no table a node names) | `"$soa_s"` | `'$soa_s' names no table column, 'vars' entry or built-in variable (a jitter is a duration, not a text)` |
| A number or integer column | `"$weight"` | `'$weight' is a column of 'stroop.pstb' of type integer; a text comes from a string column ("types": {"weight": "string"} in the table's resource) or from a lookup` |
| Text from a script | `{"lua": "..."}` | `text from a script ({"lua": ...}) is laid out by the player at run time, and version 1 has no scripts (D6)` |
| A value that is not a text | a number, a bool, an array, `linspace` | `a text is a string, a "$variable" or a lookup {"by": ..., "map": {...}}; this value is none of them` |
| A layout key from a variable or a lookup | `"size": "$size"` | `'size' must be a number: glyph runs are laid out at pack build (D14), so a text's font, size, width, line_height, align, dir and lang are literal values` |
| A layout key out of range | `"size": 0`, `"width": -1`, `"align": "middle"` | `'size' is 0; it is above 0 and at most 1e9`; `'align' is "middle"; it is start, end or center` |
| vars that name each other | `"a": "$b", "b": "$a"` | `'$a': variables nest more than 8 deep; is there a loop?` |
| A node's table that is not in the pack | `"timeline_variables": "x.pstb"` | `node 'main': 'timeline_variables' is 'x.pstb', which is not a table entry of this pack` (only when a text reads it) |
| A character no font has | `"mail@example"` in a font without `@` | `'exp/x.ysprun' block 's/mail@example': no font in the list maps 1 character (script Latn: '@' U+0040); add a font that has it (a fallback in 'fonts' of a glyphruns resource of this name)`. The characters come grouped by their runs' scripts (ISO 15924), in text order, at most 8, then `and N more`. Only characters that no font of the block's list maps are named (`ylay_missing_chars()`) |
| A glyph 0 for a character a font in the list maps | none known | `'exp/x.ysprun' block 'k': N glyphs are 0 though a font in the list maps their characters (script Hebr: '1' U+0031, ...); the font's cmap points them at glyph 0 or its shaping gave glyph 0`: another font would not help, so the message does not ask for one |
| A stimulus's font that is not in the pack | | `font 'fonts/x.ttf' is not a font entry of this pack` (or `no curveset entry is made from 'fonts/x.ttf' face 0; add one`) |

The core tool refuses a definition with text stimuli by name, and
builds one without.

### 5.6 Color glyphs: the forms and the refusals

Emoji from COLR fonts (versions 0 and 1) are stored in extended forms
(the reasons: [Color glyphs](#color-glyphs)):

- **Pack format 2** (2.6): the comment `ysp-pack/2 manifest=...` and the
  manifest's `"version": 2`. ysp/pack.h opens formats 1 and 2
  (`YPAK_FORMAT_MIN`, `YPAK_FORMAT`) and refuses others: "pack format 3;
  this reader (ysp/pack.h VERSION) reads formats 1 to 2; update the player
  or rebuild the pack". `ypak verify` checks that the manifest's version
  equals the comment's.
- **CURVESET** (4.4), flag bit 1 `YPAK_CSET_COLOR`, em units only: texels
  0 to P - 1 are paint records (ysp/gfx.h, PAINT RECORDS), the curves
  follow; the glyph table holds the font's glyphs and then the layer
  glyphs (a glyph under a baked transform, or cut by its clip box), G =
  font glyphs + layer glyphs. The curve set format is version 1. The
  derivation records `"color": {"color_glyphs", "refused", "layers",
  "layer_glyphs", "paint_texels", "colr_version"}` (a record; a rebuild
  computes it again). `"glyphs": "used"` keeps the layer glyphs the
  pack's runs use.
- **GLYPHRUNS** version 2 (4.5): a run's first field is the font index
  (16 bits) and flags (16 bits above it); `YPAK_RUN_PAINT` marks a run of
  color glyph layers. Draw it with `YGFX_I_PAINT`: an item's `color` is
  then the texel index of its paint record. Each emoji is its layers in
  order, consecutive, at the emoji's pen position, with the cluster of
  the emoji. Written only when a block has a paint run.
- **FONT** (4.3): a font whose color glyphs are CBDT, sbix or SVG and
  that has no COLR is refused. A COLR font that also has them is stored
  without them: derivation `"op": "drop_tables"`, `"dropped": ["CBDT",
  "CBLC", "SVG"]`; the directory is written again (kept tables in
  directory order, 4-byte aligned, checksums and head's
  checkSumAdjustment computed again). A collection with such a face is
  refused ("give the face as a font file of its own"). The source's
  SHA-256 in the manifest is the file's; the entry's is the stored bytes'.
- The core tool (no layout library) refuses a CURVESET of a COLR font:
  "flattening them needs the layout library: build the pack with the full
  tool (YSP_BUILD_LAYOUT)". It cannot build glyph runs either.

The tool refuses a color glyph that the layers cannot draw exactly. It
names it per glyph, when a block's text uses it, with the block, the font, the
cluster's codepoints and the glyph; for example:

```
'text/emoji.ysprun' block 'k1': ysp_layout: fonts/Noto-COLRv1.ttf: U+1F1FA U+1F1F8 (glyph 3830):
composite mode SOFT_LIGHT needs an offscreen group, which is not built; use Noto's build without
flags (Noto-COLRv1-noflags.ttf) or Twemoji
```

| Feature | The message's feature part |
|---|---|
| Sweep gradient | a sweep gradient (PaintSweepGradient) is not drawn |
| Extend repeat or reflect | a gradient with extend repeat (reflect) is not drawn (pad only) |
| The foreground color | the foreground color (palette index 0xFFFF) is not drawn |
| Variable COLR | variable COLR (a PaintVar format or variation data) is not drawn |
| PaintColrGlyph | PaintColrGlyph (glyph N) is not drawn |
| Nested glyph clips | a fill under two glyph clips is not drawn |
| A composite mode other than SRC_OVER (SOFT_LIGHT in Noto's flags) | composite mode M needs an offscreen group, which is not built |
| SRC_IN that is not group opacity (a mask) | composite mode SRC_IN as a mask (not a group opacity) needs an offscreen group, which is not built |
| Group opacity over layers that overlap | group opacity over layers that overlap needs an offscreen group, which is not built |
| HarfBuzz's silent limits | its paint graph reaches HarfBuzz's limits (64 levels, 16,384 edges), past which HarfBuzz stops without an error |
| An image paint | an image paint is not drawn |
| A clip rectangle under a turn | a clip rectangle under a turn is not drawn |
| A radial with a start radius above 0 | a radial gradient with a start radius above 0 is not drawn |
| A two-point radial whose focal point is not inside | a two-point radial gradient whose start circle is not inside its end circle is not drawn |
| 0 or more than 16 stops | a color line of N stops is not drawn (1 to 16) |
| A gradient record whose values are not finite (a damaged font) | a gradient whose values are not finite is not drawn |
| A fill with no glyph clip and no clip box | a fill with no glyph clip and no clip box is not drawn |
| A layer glyph past the font's glyphs (a damaged font) | a layer's glyph N is past the font's glyphs (a damaged font) |

Not refused, because COLR defines them: an ill-formed linear gradient
(p1 or p2 at p0, or p0p2 parallel to p0p1, within 1e-6 of the sine), a
gradient flattened by a singular transform, and a radial with both radii
0 "must not be rendered" (OpenType 1.9.1, COLR), so their layer draws
nothing and the glyph's other layers draw. Fluent Color has 9 such glyphs
(p2 equal to p0).

Each ends with what to do: "use Noto's build without flags
(Noto-COLRv1-noflags.ttf) or Twemoji" for SOFT_LIGHT, else "use a font
without it, such as Twemoji (docs/layout.md, Color glyphs)". Palettes:
the tool always uses palette 0, and nothing in a description asks for
another, so nothing reaches another palette.

Per font: "its color glyphs are CBDT bitmaps (sbix bitmaps, SVG
documents) and it has no COLR table; ysp draws COLR color fonts only: use
Twemoji (Mozilla's COLR build) or another COLR font". A COLR table that
HarfBuzz rejects (its sanitizer refuses, for example, a chain of more
than 64 paints) makes the font refused by the layout library: "its COLR
table is malformed or holds no color glyph (HarfBuzz reads none)".

## 6. Reference: where each kind goes at load

| Kind | Player call | Copy at load |
|---|---|---|
| TABLE | `ytb_open_view(data, size)` | none |
| CALIBRATION | `memcpy` into a `ycol_cal`, then its check | 62528 bytes |
| FONT | `ylay_add_font(data, size, ...)`, `yol` | none |
| CURVESET, ARTWORK | view, `ygfx_cset_check()`, `ygfx_cset_make()` | GPU upload only |
| GLYPHRUNS | view; one `ygfx_crun()` per run, items from the entry | none |
| AUDIO | `yau_wav_load()` from data, or `yau_wav_open()` with a cursor | widened to float (load) or streamed |
| SHADER | view, `ygfx_pipeline()` | none |
| TEXTURE | view, `ygfx_texture()` with the stored `enc` bytes unchanged (4.9); QOI decoded first | none raw; one buffer for QOI |
| VIDEO | `yvid_desc.reader` = cursor, `.index` = the VIDEO_INDEX entry (`name.yspvi`) | streamed |
| FRAMESEQ | `yvid_desc.reader` = cursor (no index entry: the file holds its own) | streamed |

## 7. Determinism

The same sources, source description and tool version give the same
bytes; for an ffmpeg step without `threads`, so does the same logical
processor count (4.10). What makes it so:

- **Order**: entry 0 is the manifest; the rest are in bytewise name
  order; `ysp/chunks` lists hashes in that order. Work can run on many
  threads; output order does not depend on them.
- **Container**: every field of 2.2 is fixed; zip64 follows 2.3; padding
  follows 2.4; the comment follows 2.6. No timestamps.
- **Manifest text**: keys in bytewise order at every level (not a
  documented order: sorting needs no list to keep); two-space
  indentation, one member per line, an array of scalars on one line; LF
  line ends and a final LF; strings escaped only where JSON requires
  (`"`, `\`, and bytes below 0x20 as `\u00xx` in lowercase hex); other
  text as UTF-8 bytes; hex digests in lowercase; integers in decimal; no
  floats (reals are strings, section 3).
- **Paths**: relative to the source description, `/` separators; no
  absolute path enters the pack.
- **Derived glyph runs**: the blocks are sorted by key,
  each key once; the entry's fonts are the listed ones in order, then
  the stimuli's by name; numbers take their canonical spelling. So the
  order of the description's resources and the whitespace and number
  spelling of the definition do not change the entry (tested by the
  tool test), nor does the order of the definition's members (ysp/json.h
  sorts each object when it parses it).
- **The definition**: stored as its canonical bytes, and
  its source's SHA-256 in the manifest is the canonical bytes'. So the
  whitespace, key order, number spelling and string escapes of the source
  change neither the entry, nor the experiment ID, nor (for one source
  path) the pack ID ([Canonical bytes](#canonical-bytes)).
- **Numbers in, bits out**: decimal text is parsed by ysp/table.h's
  correctly rounded parser, never `strtod` (locale) or `printf("%f")`.
- **Pinned code**: the manifest records every library version, the
  Skribidi commit and patch hashes (packs with glyph runs only), and the lodepng commit (with
  `,tree-differs` when the fetched file is not the pinned one). It does
  not record the compiler: the builds agree, and a
  compiler in the manifest would give one pack a different ID per
  platform. A different tool version may give different bytes; `ypak
  rebuild` says so before it starts.
- **Floating point across compilers**: integer and IEEE basic operations
  (+, -, *, /, sqrt) give the same bits under MSVC, gcc and emcc when the
  build does not contract to FMA (`-ffp-contract=off`, MSVC's default
  `/fp:precise`). ysp/outline.h also calls `sin`, `cos`, `tan`, `atan2`,
  `acos`, `cbrt` and `pow` (arcs, strokes, transforms, the SVG number
  parser), whose last bit differs between C runtimes. Fonts without
  strokes use none of them in the output path except `cbrt` inside a
  `ceil`. Measured ([The same bytes from every
  compiler](#the-same-bytes-from-every-compiler)): MSVC, MinGW, emcc
  (musl) and Linux gcc (glibc) builds of the tool give the same bytes on
  a corpus with
  arcs, strokes, skews, CFF cubics, a TrueType collection and glyph runs
  in four scripts. Open question 2 stays open only for platforms not run
  (macOS, ARM).
- **Decoders**: stb_image's JPEG path is integer
  arithmetic, and its SSE2 code gives the scalar code's bytes (measured:
  the 15 PsychoPy photographs, MinGW gcc 16.1 with and without
  `STBI_NO_SIMD`, 15 of 15 identical; [Readers against other
  readers](#readers-against-other-readers)). pl_mpeg's MPEG-1 decode and Media
  Foundation's H.264 decode give one index per file; H.264 is exact by the
  standard (docs/video.md). The xlsx reader is integer and text only.
- **ffmpeg**: its output is the same bytes for the same ffmpeg build,
  arguments and input ([ffmpeg: bytes and the thread
  count](#ffmpeg-bytes-and-the-thread-count)). The encoders'
  output also depends on their thread count, so the tool sets the count
  (the description's `threads`, or the machine's logical processors),
  passes it to ffmpeg and records it; a rebuild uses the recorded count
  (4.10). With a fixed count, the bytes did not change
  with the CPU affinity or between Windows and Linux builds of one ffmpeg
  version ([ffmpeg: a fixed thread count on other
  machines](#ffmpeg-a-fixed-thread-count-on-other-machines)). They can
  change with the CPU's instruction
  set, at any thread count, one included. The tool adds `info=0` for
  libx265 and `-flags +bitexact -dct int -idct simple` for mpeg1video
  (4.10; mpeg2video is refused), and with them the tool's output was the same at
  every SIMD level and on Windows and Linux ([ffmpeg: the tool's output
  with the forced flags](#ffmpeg-the-tools-output-with-the-forced-flags)). libx264
  has no such flag: its AVX2 and AVX code gave other bytes, so a libx264
  entry rebuilds the same only on a CPU with the same instruction-set
  path (4.10). A rebuild with another ffmpeg takes the recorded output
  (5.3).

## How to check a rebuild on another machine

This hand test (`tests/pack/rebuild_threads/`) answers one question:
does a pack built on the Windows laptop with 16 threads rebuild byte for
byte on the AMD rig, with the same ffmpeg version? It also shows whether
libx264 takes the same instruction-set path on that rig's CPU (4.10).

1. Get one BtbN FFmpeg-Builds release (github.com/BtbN/FFmpeg-Builds,
   one `autobuild-...` tag): its `win64-gpl` build for Windows and its
   `linux64-gpl` build of the same version for the rig. The two must
   print the same first line of `ffmpeg -version`. Measured with
   `ffmpeg-n9.0.2-28-g669f5ab083-{win64,linux64}-gpl-9.0` from
   `autobuild-2026-10-19-13-06`.
2. On Windows, build `ypak` (`YSP_BUILD_PACK=ON`), then in Git Bash:

   ```sh
   sh tests/pack/rebuild_threads/run.sh build build/pk/pack/Release/ypak.exe \
       /path/to/win64/bin/ffmpeg.exe \
       /path/to/psychopy/demos/coder/stimuli/jwpIntro.mp4 /c/tmp/threads-pack
   ```

   It writes `mpeg1.ysppak`, `x264.ysppak` and `x265.ysppak` (each
   records `"threads": 16`), their descriptions and the movie.
3. Copy `/c/tmp/threads-pack` to the rig.
4. On the rig, fetch the sources (`tools/vendor_pack.py --write`), build
   `ypak` (`cmake -S . -B build/pk -DYSP_BUILD_PACK=ON
   -DCMAKE_BUILD_TYPE=Release`, then `cmake --build build/pk --target
   ypak`), and run:

   ```sh
   sh tests/pack/rebuild_threads/run.sh rebuild build/pk/pack/ypak \
       /path/to/linux64/bin/ffmpeg /path/to/threads-pack
   ```

5. Expected: `identical` three times, and exit 0. The MP4 indexes come
   from the packs (a `note:` line says so): there is no MP4 index off
   Windows. `mpeg1` and `x265` must be `identical` on any x86-64 CPU
   (the tool's flags, 4.10). `x264` is `identical` only when x264 takes
   the same instruction-set path as on the laptop (AVX2, no AVX-512); if
   it differs and the script prints `AVX-512: yes`, that is the libx264
   limit of 4.10, not the thread count. Record the outcome and the CPU
   line under [Measurements](#measurements).

## Why zip64 only where needed

Two hours of 1080p H.264 at 8 Mbit/s is 7.2 GB; MPEG-1 for pl_mpeg needs
several times that rate; a frame sequence of raw frames is larger still.
So zip64 is required. Writing it only where a value overflows keeps the
plain form for the common pack, which every reader handles, and the rule
is a function of the sizes, so it is deterministic.

## Why padding in the extra field, and why 0xD935

A zip reader that walks local headers from the start (Java's
`ZipInputStream`, bsdtar from a pipe) needs each header right after the
previous entry's data. Padding inside the extra field keeps that true;
padding between entries would not. zipalign used anonymous zero padding
first, which is not a valid extra field; Android's later tools write the
0xD935 record, which APPNOTE lists. Apache Commons Compress has its own
(0xA11E); 0xD935 was chosen because Android's tools made it common.

## Why absolute offsets in the appended copy

Measured ([Zip readers](#zip-readers)): both .NET readers refuse a zip whose offsets are relative
to its own start when bytes precede it, and Info-ZIP warns with exit
code 1. With absolute offsets (Info-ZIP's `zip -A`), every reader that
can read a prefixed zip at all reads it, with no warning. Only the central
directory and the end records change; the entries and the manifest do
not, so the pack ID stays. The reader accepts both forms: it computes the
zip start as (end record position - directory size - directory offset),
as Python's `zipfile` and Java's `ZipFile` do.

## Why XXH64, SHA-256 and CRC-32, each for one job

- CRC-32 is in the zip format and lets any zip tool test the pack. Fast
  CRC-32 needs carry-less multiply per architecture and has no
  WebAssembly path (1.5 to 1.8 GB/s there), so the runtime does not use it.
- SHA-256 is the hash that anyone can compute with `sha256sum`, that
  `third_party/MANIFEST.sha256` and `ylay_font_info` already use, and
  that resists deliberate collisions, which matters for a citation. At
  0.31 to 0.38 GB/s in portable C it is a build-time and verify-time
  hash. The tool may use the SHA extensions where present (CNG: 1.96 to
  2.31 GB/s); the result is the same by definition.
- XXH64 is the run-time check. It runs at 10 to 12 GB/s natively and in
  WebAssembly, above the SSD (4.0 GB/s) and the page-fault rate of a
  mapped first touch (2.2 to 2.6 GB/s), so verification costs little
  beyond the read that load does anyway. XXH3 is 10 to 12 % faster on
  those paths, but its fast paths are per instruction set (SSE2, AVX2,
  NEON, WebAssembly SIMD) and several hundred lines more to fuzz;
  ysp/video.h already chose XXH64 for its container and index. A future
  format version can change the function; the version field is there for
  that.
- The tree over 1 MiB chunks lets a cursor verify a streamed film chunk
  by chunk (0.1 ms a chunk at 10 GB/s, about 0.3 ms cold), the way a
  browser fetches it, while one entry hash still covers the whole entry.
  Unreal's IoStore and Android's APK Signature Scheme v4 (fs-verity) hash
  chunks for the same reason.

## Why a JSON manifest and a binary directory record

The manifest is for people and tools: a person reads it in a text
editor, Python and the browser parse it with no ysp code, and the designer
writes it. The reader header must stay small, dependency-free and safe
on hostile bytes, and it only needs per entry a kind, an offset, a hash
and a chunk index. Those go in the central directory, which the reader
parses anyway and which a browser fetches first. PSTB was considered for
the manifest and not taken: derivations are nested records, not a table,
and PSTB holds at most 32767 rows (16-bit row and level numbers) and sizes only as doubles.

The manifest has no floats because float formatting is where
deterministic JSON writers differ (RFC 8785 needs a whole algorithm for
it). Writing reals as the decimal text that the tool parsed avoids the
problem and records the exact input.

## Why the reader checks everything at open but hashes lazily

Structure checks cost microseconds an entry and protect every later
pointer, so they run at open. Hashing a 7 GB film at open would cost
about 2 s cold and is wasted when the session plays one minute of it, so
streamed entries are hashed per chunk as they are read, on the decode
thread. Whole entries are hashed when first used, which is at load, when
their bytes are touched anyway. `YPAK_VERIFY_OPEN` gives a full check
before a session; `YPAK_VERIFY_NONE` exists for a pack checked at
install, and the log says that it was not checked.

### One entry on demand

Under `YPAK_VERIFY_NONE`, `ypak_data()` checks the local header and
skips the hash, and `ypak_check()` returns 0 after the header.
`ypak_verify_all()` hashes under that policy, but it hashes every entry.
`ypak_verify_entry(pk, e)` hashes one: the local header against the
central record, each chunk against the chunk table, and the entry hash,
from the mapping, the memory or the range reader. An incremental pack has
no bytes of its own, so there it returns `YPAK_ERR_ARG` and names
`ypak_check()`. An entry already hashed in this open pack returns 0
without a second hash, as `ypak_verify_all()` does: the verified flag is
set only on success, so a damaged entry is refused at every call.

Threads (THREADS AND COST in the header): several threads may call it on
one pack. Two threads that verify one entry may both hash it and both
store the same flag; a failure writes the message under the claim.

## The open's result and the message claim

The reader follows the repository's conventions (README.md, Conventions)
for its open and its message:

- **`ypak_open()` returns `bool`.** Open fills a handle from a desc, so it
  returns true or false like every other open. The incremental source
  needs a third answer, "fetch these bytes"; it is true with
  `pk.need_len > 0`, because the handle is valid and waiting, not failed.
  `ypak_feed()` keeps its int: `YPAK_NEED`, 0 or a negative code.
- **`pk.error_code`.** A bool loses the code that the tool's exit status and
  `ypt_verify()` report (`YPAK_ERR_CORRUPT` for a damaged entry at a
  verifying open). The pack keeps the code of its last failure beside the
  message, and `ypak_strerror()` names it.
- **The message claim.** Lookups, `ypak_data()`, `ypak_check()` and
  cursors may run on several threads at once, and each failure writes the
  pack's message, so two such writes could interleave. A failure
  takes an atomic claim before it writes (GCC and Clang builtins,
  `_InterlockedExchange` on MSVC) and releases it after; a failure that
  finds the claim taken returns its code and leaves the other text whole.
  No lock is held on the success path, and a failure costs one atomic
  exchange more. README.md names this as the one exception to "the
  message belongs to the last failure": here it is the last failure of
  some thread.

## The ffmpeg step: threads and the CPU

A rebuild must give the same bytes, so everything that changes an
encoder's output must be in the manifest. Two things do, beyond the
ffmpeg build, the arguments and the input
([Measurements](#ffmpeg-bytes-and-the-thread-count)):

- **The thread count.** Every encoder measured gives the same bytes run
  to run, and other bytes with another thread count.
- **The instruction set.** With the count and the ffmpeg build fixed,
  the bytes can still change with the SIMD code that the encoder runs,
  at one thread too.

The thread count had three answers: one thread for every encode, a
fixed count, or a count that the tool records. One thread makes every
machine give the same bytes without the author asking, but at 1080p it
costs 3.9 times the encode time of 16 threads for libx264 and 3.1 times
for libx265 on the laptop. A fixed count N adds no dependence on the
machine: with N fixed, no encoder changed its bytes with the processors
it ran on, or between Windows and Linux, at any N, and where a
configuration differed, it differed at N = 1 too. So one thread buys
nothing that N threads lose. The tool records N (the description's
`threads`, or the building machine's logical processors) and a rebuild
uses it (4.10). Two machines with other counts build two packs with two
IDs from one description; an author who needs one pack ID gives
`threads`.

The instruction set, per encoder:

- **libx264** depends on it at every N. Its AVX2 code gives other bytes
  than its AVX code. The decoded frames differ too, so it is the coding,
  not a header. x264 has no option that makes its output independent of
  the CPU. A one-thread probe on the movie located it: the masks with and
  without FMA3 at the AVX level gave one file, and the AVX2 mask (with
  BMI2) another; SSE4.2 equaled AVX, and SSE2 equaled no SIMD. AVX-512
  (AMD Zen 4 and 5) could not be run on the laptop.
- **libx265's coded pictures** do not depend on it (the same bytes with
  every SIMD path off), but its info message (an SEI) holds
  `[Windows][GCC 16.2.0]` and `cpuid=1111039`. So the file differs with
  the build's OS and the CPU unless the info message is off.
- **mpeg1video and mpeg2video** gave one file from SSE2 up to AVX2 (the
  levels x86-64 CPUs have) and another with every SIMD path off: the SIMD
  forward DCT and IDCT are not the C ones. `-flags +bitexact -dct int
  -idct simple` gave one file at every level, 0 included.

Three answers again (open question 12): (a) leave the author's
arguments alone and document the limit; (b) the tool adds `info=0` for
libx265 and the three MPEG flags itself, refuses the author's contrary
settings, and records them in the command; (c) also limit libx264's
`asm=` to one level that every rig has. The tool does (b). (c) costs
speed and is not proven: x264's AVX-512 code (AMD Zen 4 and 5, recent
Intel Xeons) and differences between vendors could not be measured on
the laptop. So a libx264 entry rebuilds the same only on a CPU with the
same instruction-set path, and [How to check a rebuild on another
machine](#how-to-check-a-rebuild-on-another-machine) shows whether a rig
is one. The flags cost at most 0.4 s on 10 s of 1080p film; `info=0`
costs nothing (it drops one SEI).

A rebuild with another ffmpeg version does not run the step: it takes
the recorded output from the pack, checked by its hashes (5.3).

## Sources from other programs

The tool reads the formats that PsychoPy's demos use (rig_spec 15.4):
workbooks, JPEG photographs and MP4 movies. Each refusal names what to
do. The reasons:

- **Workbooks** (4.1). A date or a time is refused: a date in a
  conditions file is a datetime in PsychoPy and a serial number in the
  file, and a table holds numbers and text, so the author picks one. A
  value in a column without a name is refused, because PsychoPy drops
  such a column without a word. A column of text cells stays text, so
  `007` keeps its zeros. Booleans are `TRUE` and `FALSE` as text.
- **ICC profiles** (4.9). A profile is accepted in PNG and JPEG only when
  its content identifies it as sRGB's, never by its name: an RGB
  matrix-and-curves profile whose three colorants (rXYZ, gXYZ, bXYZ) are
  each within 0.002 of sRGB's D50 values and whose three curves (rTRC,
  gTRC, bTRC, a table or a parametric curve) are each within half a code
  of 255 of sRGB's curve at all 256 codes. Any other profile is refused.
- **EXIF orientation** (4.9). Anything but 1 is refused, not applied:
  browsers apply it and PIL does not, so either choice would surprise
  someone.
- **JPEG decoders** do not agree to the bit, so the texture holds
  stb_image's bytes and the manifest names the decoder. A file too short
  for its frame is refused, because stb_image would decode a cut file
  with zeros in place of the missing data.
- **MP4 indexes** are made on Windows only (Media Foundation), MPEG-1
  indexes on every platform; ysp/video.h has no FFmpeg or AVFoundation
  backend. A rebuild elsewhere takes the recorded index (5.3).
- **Resampling** is opt-in (`"resample": "sinc_best"`, 4.7); a file at
  another rate is refused by default, so the author decides that a file
  is resampled, and the manifest says so (open question 4).

## Why the tool lays out the experiment's texts

When glyph-run blocks are listed by hand in the source description, the
Stroop definition's 9 texts must be copied, with their sizes, into the
description, and a text the author forgets is found by the player in the
middle of a session (gap G9 of experiment_format.md). D14 decided that
the pack tool lays out every text a text stimulus can show. 4.5 ("The
experiment's glyph runs") is the reference.

- **No switch.** The tool lays out the texts of every definition with
  text stimuli. The player needs the runs whenever a stimulus is a text,
  so a switch could only be set wrong.
- **One entry,** named after the experiment entry
  (`experiment/main.ysprun`), so the player finds it by a rule, with no
  list. One layout library per fallback list keeps each stimulus in its
  own font.
- **The key is the text and its style** (D14). Two stimuli of one style
  that show one text share one block. One function builds the key,
  `ypak_runs_key()` in ysp/pack.h, for the tool and the player; its
  numbers come from `yjs_format_double()`, so ysp/pack.h requires
  ysp/json.h.
- **Listed blocks add to the derived ones,** and may not take a derived
  key, so neither can replace the other unseen.
- **What would stop a session in its middle is refused at build** (5.5):
  a text that the tool cannot know, a layout key from a variable, and
  definition bytes that name `"ysp-experiment"` and do not parse.

The rows, with the options that were not taken, are in [Decisions: the
experiment's glyph runs](#decisions-the-experiments-glyph-runs).

## The definition's canonical bytes and its lookups

A copy of the definition's bytes would give two definitions that differ
only in layout two experiment IDs and two pack IDs, against D2. So the
pack stores the canonical bytes (4.12, 5.4), and the manifest gives the
canonical bytes' SHA-256 for the source too: with the file's hash, a
reformatted source would give another manifest, so another pack ID.

The canonical form loses no value. JSON has no comments (D1: ysp/json.h
refuses them, and `note` is a value, which the form keeps), object order
has no meaning (D3), and the writer keeps each number's exact value and
each string's code points (json.md). What it drops is layout, key order,
number spelling, escapes and every key at its default. The author's text
stays in the sources folder, which `ypak rebuild` reads; a diff of
canonical bytes (one member per line, keys in a fixed order) shows
changes of value only. The entry ends with one LF, as the manifest, the
rig profile (`yrig_write()`) and `session.json` end.

A lookup whose map lacks a key for a level its `by` can take would stop
the session that meets that level, with no value to draw
(experiment_format.md 2.2). So the build refuses it, as it refuses
everything that would stop a session in its middle. A key that no level
reaches is a warning: the key is never read, and it can be there on
purpose. The levels come from each leaf's own scope, and a boolean
built-in needs a key only for the values that the leaf's rules can make.
The loader does this check per leaf (5.4). The rows are in [Decisions:
the definition and its lookups](#decisions-the-definition-and-its-lookups).

## Font fallback past the script

Digits and punctuation take the script of the text around them. A
layout that took a script run's fonts only from the fonts that support
its script would refuse a Hebrew text stimulus with numbers, "שלום 123"
in Noto Sans Hebrew with Noto Sans as the listed fallback (or the other
way round), though Noto Sans has the digits. The layout library (Skribidi
patch 0003) takes a character that none of the script's fonts maps from
the first font of the list that maps its grapheme cluster, and the run's
font keeps everything it has. docs/layout.md, "Patch 0003", has the rule
and the decisions.

The message for what is still missing is true by construction: it lists
only characters that no font of the block's list maps
(`ylay_missing_chars()`), with their runs' scripts, the character and its
codepoint, at most 8, then `and N more`. A count of glyph 0s would also
count characters that a font of the list has. A glyph 0 for a character
a font maps gets its own message (5.5), which asks for no font: another
font would not help.

## Color glyphs

Emoji from COLR fonts (versions 0 and 1) go end to end. The scope is set
in [emoji_colr_survey.md](emoji_colr_survey.md), "Decisions". The layout
library flattens each color glyph ([layout.md](layout.md#color-glyphs));
the pack stores the result (5.6); ysp/gfx.h draws the layers (gfx.md,
"Paint records").

- **Extended forms, not a new kind.** A color glyph is glyphs of the
  font's set and paint records, and the records are texels of the same
  set, so a curve set made from a font holds its paints and the player
  makes one texture pair per set, as for text.
- **Layers are expanded at layout, in the tool.** The player parses no
  font table and does no per-glyph work: one `ygfx_crun()` per run.
- **Pack format 2 only for a pack that holds color glyphs.** An older
  reader refuses such a pack at open, not at the first text stimulus.
  Every other pack keeps format 1, its bytes and its ID.
- **COLR is what is drawn.** The CBDT, CBLC, sbix and SVG tables beside
  it are dropped: Fluent Color's FONT entry is 7.9 MB of its 87.8 MB.
- A `"used"` set keeps every paint record of the font, so that the indexes
  the glyph runs name hold in it: 10.2 MB of Fluent Color's 11.2 MB, 0.7
  MB of Noto's. Renumbering the records per pack would shrink it; not
  built (the runs and the set would then depend on each other's build).


## Bindings

`ysp-pack` (Python, `import ysp.pack`) and the MEX function `ysp_pack`
bind the reader for an analysis or lab script: open a pack, list it, read
an entry, read the manifest and the experiment definition, verify the pack
or one entry. Both compile ysp/pack.h and the
ysp/json.h it requires; neither needs a library.

### What is bound

| Need | Python | MATLAB and Octave |
|---|---|---|
| Open | `Pack(path, verify=Verify.USE)`, `Pack.from_bytes(data)` | `ysp_pack('open', path_or_uint8 [, verify])` |
| List | `entries()`, `names()`, `entry(name)`, `len`, `in` | `'list'`, `'entry'`, `'has'` |
| Read | `read(name, offset=0, size=-1)`, `pk[name]` | `'read', h, name [, offset, n]` |
| Manifest, definition | `manifest()` (a dict), `definition()`, `experiment` | `'manifest'`, `'definition'` (char), `'info'` |
| Verify | `verify()`, `verify(name)` | `'verify', h [, name]`, raising or `[ok, msg]` |
| Describe | `id`, `describe()`, `policy`, `hashed_bytes`, ... | `'info'` |
| Hashes | `xxh64()`, `entry_hash()` | `'xxh64'`, `'entry_hash'` |

The whole entry goes through `ypak_data()`, so the policy hashes it on
first use; a range goes through a cursor, which hashes only the 1 MiB
chunks it touches. `verify()` is `ypak_verify_all()`. `verify(name)` is
`ypak_verify_entry()`, which hashes the entry under every policy,
`Verify.NONE` included; `ypak_data()` does not hash under `"none"`.

### Enums

Python takes and gives the members of two `IntEnum` classes only (a string,
a bare int, `None` or another class's member raises `TypeError` that names
the class); MEX takes and gives their lower-case names, matched without
case, and refuses a number with `ysp_pack:arg` (docs/bindings.md, "One way:
enums").

| Class | Members | Python | MEX |
|---|---|---|---|
| `Verify` (`ypak_verify`) | `USE`, `OPEN`, `NONE` | `verify=`, the `policy` property | `'open'`'s `verify`, `'info'`'s `policy` |
| `Kind` (`YPAK_KIND_*`) | `MANIFEST` (1) to `ALPHA` (17), 17 members | `Entry.kind` | `'list'`'s and `'entry'`'s `kind` |

The tables are in `bindings/python/ysp_pack/ysp_pack_bind.h`, which the
MEX file reads too. A kind's lower-case name is `ypak_kind_name()`'s, the
manifest's `"kind"`; the module checks the two lists against each other at
import. The open refuses an entry whose kind the header does not know, so
`Entry.kind` is always a member. There is no flags field and no flag
constant: the format has one entry flag, and `stream` says it. The wheel
ships the stub
`ysp-stubs/pack.pyi`.

### Copies and lifetime

Both bindings return copies: Python `bytes`, MATLAB a `uint8` column. The
copy is one `memcpy` from the mapping into the new object, and the result
outlives `close`. A zero-copy `memoryview` of the mapping was rejected:
the Limited API before CPython 3.11 had no buffer export that keeps the
`Pack` alive, and `memoryview.release()` does not reach a slice or a
NumPy array made from the view, which would then read unmapped memory
after `close`. The bindings' floor is 3.11, so a type with a buffer slot
is possible, but none is made.
`Pack.from_bytes()` keeps a `bytes` object (copying it once only when its
data is not 8-byte aligned, which the header needs); a `bytearray` or a
`memoryview` is copied once. The MEX `'open'` of a `uint8` array copies it
once, because a MEX function cannot keep the caller's array.

### Threads

The Python calls that hash or copy entry data (open, `read`, `verify`,
`definition`, `manifest`, the hashes) release the GIL; the header lets
several threads read one pack. A `close()` while such a call runs on
another thread marks the pack closed, and the last running call unmaps
it. An error's text is the header's message when `pk.error_code` is this
failure's code; when another thread's failure holds the message claim, it
is the code's name (`ypak_strerror()`). The MEX function is one thread.

### Not bound, and why

- The range-reader and incremental sources: a browser's (the designer's
  WebAssembly build reads the header directly). A script reads files.
- The views of the pack's own forms (curve sets, artwork, glyph runs,
  shaders, textures, QOI) and `ypak_runs_key()`: the player's and the
  tool's. `read()` gives their bytes.
- SHA-256 and CRC-32: `hashlib` and `zlib` have them; MATLAB scripts that
  need SHA-256 have Java's `MessageDigest`. XXH64 and the entry hash are
  bound, because the manifest's `"xxh64"` needs them and the standard
  libraries do not have them.
- The arena (`desc.arena`): open allocates once, and a script does not
  care where.
- A file-like stream over an entry: `read(name, offset, size)` covers it.

## Prior art

| Format or tool | What this design takes | What it does not take |
|---|---|---|
| APPNOTE 6.3.10 | zip64 rules, the UTF-8 flag, extra field rules, the 0xD935 entry | encryption, data descriptors, compression methods |
| Android zipalign and apksigner | data alignment by an extra field; 0xD935 | the APK signing block between entries and the directory |
| APK Signature Scheme v4, fs-verity | per-chunk hashes for lazy verification | the Merkle tree depth; signatures |
| Unreal .pak and IoStore | index at the end, per-chunk hashes, compression per block or resource | encryption, its own container |
| Godot .pck | a pack embedded in the executable, found from the end | its own container and MD5 |
| PhysFS | zip as the archive, self-extracting archives found by the end record, path sanitizing | case-insensitive lookup |
| Info-ZIP `zip -A` | absolute offsets in a prefixed archive | |
| miniz, libzip | the central-record-against-local-header consistency check (libzip `ZIP_CHECKCONS`) | the libraries: the reader is ours, bounded and fuzzed |
| Reproducible builds (reproducible-builds.org; `jar --date`) | fixed timestamps, sorted entries, no host data | `SOURCE_DATE_EPOCH`: a pack has no date at all |
| Web Bundles (WICG) | one file of many resources with an index | the format: CBOR, little browser support, no range-first design |

## Open questions

Each question has an answer in force: a decision, or a default that
stands until a measurement or a need changes it. Code and other docs
cite them by number.

1. **Calibration in the pack. Decided: the rig's.** rig_spec 5.2 lists
   Calibration as a pack resource; devices_spec 11.2 says the display
   calibration is a file on the rig, beside the rig profile. The rig's
   calibration comes from the rig profile; a `.yspcal` in a pack is for
   preview and simulation only, and the player never applies it on a rig.
   The tool records `"role": "preview"` (`calibration_role()` in
   `pack/pack_tool.c`). The reason: a calibration must be independent of
   the other resources. rig_spec 5.2's row says so.
2. **Byte-equal rebuild across compilers. Measured: no difference.**
   ysp/outline.h calls `sin`, `cos`, `atan2`, `tan`, `acos`, `cbrt` and
   `pow`, whose last bit can differ between C runtimes. MSVC, MinGW, emcc
   and Linux gcc builds of the tool gave the same bytes on the test corpus
   and on a 208 MB system-font corpus ([The same bytes from every
   compiler](#the-same-bytes-from-every-compiler)). So there is no
   CORE-MATH and no change to ysp/outline.h. Not run: macOS (Apple's
   libm), ARM, and an x87 build. CI keeps the corpus comparison (5.3).
3. **Names beyond ASCII. Default: ASCII.** The writer allows the portable
   ASCII set; the reader accepts UTF-8, so a later tool can widen the set
   (NFC, the tool normalizing names) with no format change.
4. **Audio resampling. Default: refuse.** The refusal names the rate and
   the project rate. Resampling is opt-in, with libsamplerate 0.2.2
   (BSD-2-Clause) at `SRC_SINC_BEST_QUALITY` to 32-bit float
   (`"resample": "sinc_best"`, 4.7). The default stays refuse: the author
   decides that a file is resampled, and the manifest says so.
5. **glslang. Default: optional, not linked.** The shader entry records
   `"validated": false` and flag bit 2 stays 0; ANGLE compiles at load and
   names the body's lines.
6. **Texture compression. Default: raw and QOI.** LZ4 and deflate are
   not built. On PsychoPy's 14 demo photographs QOI stores 45 % of the raw
   bytes and builds no slower than raw ([The tool's throughput per
   kind](#the-tools-throughput-per-kind)). Its decode rate at load is not
   measured.
7. **Font licenses. Decided.** The tool refuses a face whose OS/2
   `fsType` says restricted license embedding (bits 0 to 3 equal 2)
   unless the description sets `"private": true`, which the manifest
   records (`font_license_ok()` in `pack/pack_tool.c`). A font with no
   OS/2 table passes. Editable (8) and installable (0) embedding pass.
8. **PNG decoder. Default: lodepng.** Pinned at
   `e584a8490db1b76b81bf298c11c09d3b55d9c270` with SHA-256 per file and
   fetched by `tools/vendor_pack.py` (not committed; `.gitignore` ignores
   `third_party/*/`). The layout option does not need it.
9. **Source description syntax. Default: JSON.** Strict: unknown keys,
   duplicate keys and numbers with a fraction are refused by name.
10. **Signed Windows players. Not built.** The reader requires the end
    record at the end of the file, so a player signed after the pack was
    appended does not open its pack. Not measured.
11. **Shader contract version. Built.** Each SHADER entry records
    `YGFX_SHADER_CONTRACT` (2), and the player refuses another contract
    version. Contract 2 binds `stim.tex` as `ysp_tex0`; a body that
    samples it would read garbage on a contract 1 player (docs/gfx.md,
    "The shader contract version").
12. **ffmpeg's bytes on another CPU. Decided: option (b), and libx264
    documented.** With the thread count and the ffmpeg build fixed, the
    bytes can still change with the instruction set that the encoder
    uses. The tool adds `info=0` for libx265 and `-flags +bitexact -dct
    int -idct simple` for the MPEG encoders, and a libx264 entry rebuilds
    the same only on a CPU with the same instruction-set path (4.10). The
    options and the reasons: [The ffmpeg step: threads and the
    CPU](#the-ffmpeg-step-threads-and-the-cpu).

## Not built

- **The format and the reader**: finding the pack before an Authenticode
  certificate table (open question 10); the ALPHA kind, until an
  experiment needs it (4.11); LZ4 or deflate textures (open question 6).
  A pack file that another process truncates while it is mapped is not
  tested: by POSIX mmap rules a read of a lost page raises SIGBUS, in C
  as in the bindings.
- **Sources**: MP3 sources, ELAN and Praat imports, BIDS `n/a` cells,
  spans in glyph runs, glslang validation of shaders (open question 5).
  MP4 indexes off Windows: ysp/video.h has no FFmpeg or AVFoundation
  backend.
- **Video in memory**: a video source is read whole into memory, hashed
  and copied, so a two-hour film needs its size in memory. Streaming the
  copy and the hashes is not built.
- **Image sequences**: the ffmpeg step takes one source file; an image
  sequence (`frames/%04d.png`) as ffmpeg's input is not taken, because
  the manifest hashes one source file.
- **The experiment's texts**: a layout key from a variable (`"size":
  "$size"`) is refused, not laid out. Text that a script shows, when the
  script layer exists, is the player's to lay out at run time (D14); the
  tool will then skip a script's text instead of refusing it.
- **The definition's checks at build**: `ytl_check_ops()` and the
  parameter-table checks. `$response` on a timeout, a session field and
  the other built-ins are not checked; the player has their values at
  run time only. A lookup in a stimulus that no template names is not
  checked (no leaf reaches it). D2's open case: two texts of one double
  past its 17th digit still give two experiment IDs; that is the
  loader's choice, not the tool's.
- **Color glyphs**: renumbering the paint records per pack, which would
  shrink a `"used"` set ([Color glyphs](#color-glyphs)).
- **Platforms not run**: the hand test on the AMD rig ([How to check a
  rebuild on another
  machine](#how-to-check-a-rebuild-on-another-machine)); the ffmpeg flags
  on an ARM CPU (they were measured with every x86 SIMD path off as the
  proxy); the tool on macOS; the tool with video, workbooks, JPEG and
  resampling under emcc; the bindings on macOS (CI builds the abi3
  wheels). The reader's test ran on the Mac mini ([Platforms](#platforms)).
- **The cold SSD in the bench**: `pack_bench` measures the mapped first
  touch; the cold read from the SSD comes from the checksum probe
  ([Checksums](#checksums)).

## Decisions

Each row gives the option, the number that decided it (with the machine
and the conditions), and the decision. The laptop is the i7-1360P
(intro).

### Decisions: the container and the reader

| Option | Measured | Decision |
|---|---|---|
| zip64 | Six zip readers read a 4.4 GB stored zip64 entry (laptop, 2026-10-08, [Zip readers](#zip-readers)) | Yes, only where a value does not fit 32 bits (APPNOTE 4.3.9.2): a two-hour film is 7.2 GB at 8 Mbit/s. The rule depends only on sizes and offsets, so it is deterministic |
| Alignment by Android's extra field (0xD935) | Six readers accept it (laptop, 2026-10-08) | The local header's 0xD935 record pads each entry's data to 4096. No gaps between entries, so streaming readers work |
| Offsets in a copy appended to an executable | .NET Framework 4.8 and .NET 10 refuse offsets relative to the zip start, and Info-ZIP warns with exit code 1; every reader accepts absolute ones (laptop, 2026-10-08) | The tool pads the executable to 4096 and writes absolute offsets in the copy |
| Entry order | Not measured: a rule of the format | `ysp/manifest.json` first, then every other entry in bytewise name order. A streaming reader sees the manifest first. Sorted names give lookup by binary search and a duplicate check in one pass |
| Names | Not measured: portability rules | The reader accepts safe UTF-8. The tool writes a portable ASCII set, unique without regard to case. Extraction is safe on every file system; a later tool can widen the set and old readers still open its packs |
| Runtime checksum | XXH64 runs at 10 to 12 GB/s natively and in WebAssembly; on the cold and mapped paths XXH3 is only 10 to 12 % faster (laptop, 2026-10-08, [Checksums](#checksums)) | XXH64 over 1 MiB chunks, then over the list of chunk hashes. ysp/video.h already uses XXH64. XXH3's fast paths are per instruction set and several hundred lines more to fuzz |
| Citable hashes | Not measured: standard tools compute SHA-256 | SHA-256 of every entry and every source, in the manifest. The pack ID is the SHA-256 of the manifest, so it is the same for the pack alone and for its appended copy |
| zip CRC-32 at run time | Slice-by-8 runs at 2.5 to 3.0 GB/s natively and 1.5 to 1.8 GB/s in WebAssembly (laptop, 2026-10-08) | Written (zip requires it), checked by `ypak verify`, not checked at run time |
| Manifest | Not measured: who reads it, and determinism | JSON, first entry, keys sorted, integers only, reals as decimal strings, no compiler named. People, Python and the browser read it without ysp code. The reader header does not parse it. One fixed form makes the bytes deterministic |
| Manifest keys in a documented order | Not measured: a rule of the writer | Replaced by bytewise order at every level: sorting needs no list to keep |
| PSTB for the manifest | Not measured: a limit of the form | Not taken: derivations are nested records, not a table, and PSTB holds at most 32767 rows (16-bit row and level numbers) and sizes only as doubles |
| What the reader needs | Not measured: a rule of the format | A 32-byte private extra field (0x7379) in each central directory record: kind, flags, data offset, XXH64, chunk index. The reader gets everything from the central directory, which a browser fetches in one or two requests |
| Format version | Not measured: a rule of the format | In the zip comment and in the manifest; they must agree. The reader finds it without JSON |
| A chunk list for the manifest | Not measured: it is circular | None: the manifest lists the chunk table's hash, so a chunk list for a manifest past 1 MiB (about 2500 entries) would be circular. The reader verifies `ysp/chunks` and the manifest whole at open |
| When the reader hashes | An unbuffered read plus XXH64 runs at 3.22 GB/s, so a 7 GB film hashed at open costs about 2 s cold. SHA-256 in portable C runs at 0.31 to 0.38 GB/s (laptop, 2026-10-08) | Structure checks at open; an entry hashed at its first use, a streamed entry chunk by chunk as a cursor reads it. The reader checks the manifest's SHA-256 only |
| `madvise()` or `F_NOCACHE` on the mapping | Not measured on any platform | Neither: a plain `mmap(PROT_READ, MAP_PRIVATE)`. Add one only if a cold-open measurement shows a gain |
| MSVC's 64-bit load | XXH64 with the byte-by-byte load ran at 5.1 to 6.8 GB/s under MSVC against gcc's 11.5 to 18; a `memcpy` load under `_MSC_VER` gave 11.6 GB/s, and a `_rotl64` rotate changed nothing (laptop, MSVC 19.44, 2026-10-08) | A `memcpy` load under `_MSC_VER`: MSVC compiles the byte-by-byte load as eight loads |
| Reader header | Not measured: its dependencies | `include/ysp/pack.h`, prefix `ypak_`, in the `ysp::core` group. It needs no SDL and no GL; file mapping is the OS's |
| `ypak_open()`'s result | Not measured: a convention | `bool`, as every open that fills a handle from a desc. The incremental source's third answer, "fetch these bytes", is true with `pk.need_len > 0`. `pk.error_code` keeps the code that a bool loses |
| The message under several threads | Checked, not timed: two threads that each failed 20,000 lookups left one whole message, with the claim released (laptop, MSVC 19.44 and MinGW-w64 gcc, 2026-10-10) | An atomic claim before a failure writes the message; a failure that finds it taken returns its code. No lock on the success path; a failure costs one atomic exchange more |
| One entry hashed under `YPAK_VERIFY_NONE` | Not measured: no call hashed one entry under that policy | `ypak_verify_entry()` hashes one entry under every policy; `YPAK_ERR_ARG` for an incremental pack, which has no bytes of its own |

### Decisions: the tool

| Option | Measured | Decision |
|---|---|---|
| Tool | Not measured: the house layout | Library `pack/ysp/pack_tool.h` (prefix `ypt_`), CLI `ypak` |
| Source description | Not measured: one format for both | JSON. The manifest is the source description plus the results, so `ypak rebuild` uses the manifest as its input |
| Rebuild check | MSVC, MinGW, emcc and Linux gcc builds of the tool gave the same bytes on 213 MB of corpus (laptop, [The same bytes from every compiler](#the-same-bytes-from-every-compiler)) | Check every source's SHA-256, rebuild, then compare byte for byte. The same inputs and tool version give the same bytes (section 7) |
| The compiler in the manifest | The same 213 MB corpus: 0 bytes differ between the four builds (the laptop, 2026-10-08) | Not recorded: a compiler in the manifest would give one pack a different ID per platform |
| A core and a full tool | Core `ypak.exe` 446,976 bytes and 7.2 to 17.8 s to build; full 1,853,440 bytes and 35.7 to 44.8 s (MSVC 19.44 Release, laptop, 2026-10-10) | Two builds with one CLI, one set of calls and one format. The manifest names the layout library only for a pack with glyph runs, so both give one pack ID for a pack both can build |
| Writing a 4.3 GB file in one call | One `fwrite` of 4.3 GB under MinGW's msvcrt ran for minutes and wrote 5 MB (laptop, MinGW gcc 16.1, 2026-10-08) | The tool reads and writes in 16 MiB pieces |
| Calibration in a pack (open question 1) | Not measured: a calibration must be independent of the other resources | Preview and simulation only (`"role": "preview"`); the rig's calibration comes from the rig profile |
| Restricted-license fonts (open question 7) | Not measured: a license rule | Refused unless the description sets `"private": true` |
| `primaries` for sRGB codes in RGB | Not measured: an untagged PNG does not say whether its RGB is BT.709's or the display's, and an `sRGB` chunk says BT.709 while most laboratories show images as the display's RGB | Required, with no default: either default would be a guess that changes the light. Gray needs no choice |
| Linearize 8-bit sRGB codes at build | Computed: the 256 sRGB codes become 183 linear 8-bit codes; codes 0 to 6 all become 0, and 7 to 17 all 1 | Not done: ysp/gfx.h decodes the transfer per pixel |
| Texture compression (open question 6) | QOI stores 45 % of the raw bytes of PsychoPy's 14 demo photographs and builds no slower (laptop, 2026-10-13, [The tool's throughput per kind](#the-tools-throughput-per-kind)) | Raw and QOI. LZ4 and deflate are not built |
| Audio resampling (open question 4) | `sinc_best` puts a 997 Hz sine within 5.2e-8 of the ideal sine, 140 dB below its amplitude (MSVC 19.44, laptop, 2026-10-13, [Resampling](#resampling)) | Opt-in (`"resample": "sinc_best"`); a file at another rate is refused by default, so the author decides, and the manifest says so |
| ALPHA | Not measured: no experiment has needed it | Not built; the tool refuses `"kind": "alpha"` with that reason |

### Decisions: sources from other programs

| Option | Measured | Decision |
|---|---|---|
| ICC profiles in PNG and JPEG | 3 of the 4 profiles in PsychoPy's demo photographs are sRGB's: two `sRGB IEC61966-2.1` (a 1024-entry curve, 0.00 codes from sRGB's) and one compact `c2` (26 entries, 0.11 codes). The fourth, `Color LCD`, has colorants 0.04 off and a gamma of 1.8 (laptop, 2026-10-13) | Accepted when its content identifies it as sRGB's, never by its name; refused otherwise. This replaces a rule that refused every `iCCP`, which would refuse most photographs |
| EXIF orientation | Not measured: browsers apply it and PIL does not, so either choice would surprise someone | Anything but 1 is refused, not applied |
| Workbook dates, unnamed columns, text columns | All 23 PsychoPy demo workbooks read, and 2,305 cells equal openpyxl's values (laptop, 2026-10-13) | Dates and times refused; a value in a column without a name refused (PsychoPy drops the column); a column of text cells stays text; booleans are `TRUE` and `FALSE` as text |
| A JPEG file too short for its frame | The fuzzer found 1,450 bytes whose frame claimed 512 x 62977, which the reader passed and stb_image decoded: 0.3 s without sanitizers, 13 s under them (MSVC 19.51 libFuzzer with ASan, laptop) | Refused: every 8x8 block costs at least one bit, and stb_image would decode a cut file with zeros in place of the missing data. The fuzz target decodes frames up to 4 megapixels only |
| The JPEG decoder | stb_image and libjpeg-turbo (Pillow 12.3) differ by at most 3 codes on 13 of PsychoPy's photographs, and by up to 20 codes in the second-to-last column of one with horizontally halved chroma (laptop, 2026-10-13) | stb_image 2.30; the texture holds its bytes and the manifest names the decoder |
| MP4 indexes off Windows | Not measured: ysp/video.h has no FFmpeg or AVFoundation backend | MP4 indexes on Windows only (Media Foundation); MPEG-1 on every platform. A rebuild elsewhere takes the recorded index |

### Decisions: the ffmpeg step

| Option | Measured | Decision |
|---|---|---|
| One thread for every encode (`-threads 1`; libx265 `pools=1:frame-threads=1`) | Every encoder gave other bytes with another thread count and the same bytes run to run (ffmpeg N-122953, laptop, 2026-10-14). One thread cost 1.4 to 1.9 times ffmpeg's own thread count on the 640 x 480 movie, and 10.2 (libx264) and 5.5 (libx265) times at 1080p (laptop, 2026-10-14). With N fixed, no encoder's bytes changed with the CPU affinity or between Windows and Linux, at any N, and one thread costs 3.9 (libx264) and 3.1 (libx265) times 16 threads at 1080p (ffmpeg n9.0.2-28-g669f5ab083, laptop, 2026-10-20) | Reversed: one thread bought nothing that N threads lose. The tool records a thread count instead (next row) |
| The thread count: one thread, a fixed count, or a recorded count | The runs above (the laptop, 2026-10-20): 936 encodes, [ffmpeg: a fixed thread count on other machines](#ffmpeg-a-fixed-thread-count-on-other-machines) | A recorded count: the description's `threads` or the building machine's logical processors (at most 64), passed as `-threads N` (libx265: `pools=N:frame-threads=F`), recorded in the derivation, and used by a rebuild. The author's own thread settings are refused: `threads` is the only way to set the count |
| ffmpeg's bytes on another CPU (open question 12): (a) leave the arguments alone; (b) the tool adds `info=0` for libx265 and `-flags +bitexact -dct int -idct simple` for the MPEG encoders; (c) also limit libx264's `asm=` | libx265's info SEI holds the build's OS, compiler and CPU flags; the MPEG encoders gave other bytes with every SIMD path off unless the three flags were set; with the flags, the tool's entries were the same with SIMD off and in a WSL2 rebuild. The flags cost at most 0.4 s on 10 s of 1080p film, `info=0` nothing (laptop, 2026-10-20) | (b). The author's contrary settings are refused, and the command records the flags. (c) costs speed and is not proven: x264's AVX-512 code and differences between vendors could not be measured on the laptop |
| libx264 | Its AVX2 and AVX code gave different bytes at every N, and no x264 option removes the difference (laptop, 2026-10-20) | Documented: a libx264 entry rebuilds byte for byte only on a CPU with the same instruction-set path. For a pack that any machine rebuilds, use mpeg1video or libx265 |
| mpeg2video | Its output, packed with the forced flags, could not be indexed: pl_mpeg reads MPEG-1 only and misread it ("GOP length changes") (laptop, 2026-10-20) | Refused before the encode runs, so the step does not fail after the encode |
| A rebuild where ffmpeg is another version or does not run: (a) stop; (b) run the step anyway; (c) take the recorded output | Not measured: with (a), a pack with an ffmpeg entry rebuilds only where the same ffmpeg version is installed; (b) would compare bytes from an ffmpeg the manifest does not name | (c). The video entry's bytes come from the pack, checked by their hashes; the report prints a `note:` line; the index and everything made from the entry are made again. The step runs again only when `ffmpeg -version`'s first line equals the derivation's `by` |
| ffmpeg's version line past 255 bytes: (a) cut it; (b) refuse it | Not measured: a cut line could equal another version's, and a rebuild would then run the step with another ffmpeg | (b). The tool takes such a program as an ffmpeg that does not run (4.10) |

### Decisions: the experiment's glyph runs

| Option | Measured | Decision |
|---|---|---|
| How a description asks for the runs: (a) a `"derive": true` resource; (b) always, for a definition with text stimuli | Not measured: the player needs the runs whenever a stimulus is a text | (b): a switch could only be set wrong. A description without a definition (the test corpus's opaque `main.json`) is unchanged |
| Where they go: (a) one entry per font; (b) one entry, its name from the experiment entry's | Not measured: how the player finds them | (b): `experiment/main.ysprun`. The player finds it by a rule, with no list. One ylay library per fallback list keeps each stimulus in its own font (4.5); a run's font index is the entry's |
| The block key: (a) text and style, as D14 says; (b) `<stimulus>/<text>` | Not measured: both lay out the same texts | (a). Two stimuli of one style and one text share one block. One function builds the key, `ypak_runs_key()` in ysp/pack.h, for the tool and the player; its numbers come from `yjs_format_double()`, so ysp/pack.h requires ysp/json.h. The byte format is in 4.5 |
| Listed blocks: (a) union with the derived ones; (b) an explicit override that turns derivation off | Not measured: a rule of the description | (a). A GLYPHRUNS resource with the derived entry's name adds blocks (for example a text a future script shows) and fallback fonts; a listed block may not take a derived key, so neither can replace the other unseen. Listed GLYPHRUNS resources of other names are unchanged |
| A text the tool cannot know: (a) a warning, and the player lays it out at run time; (b) an error at build | Not measured: D14 | (b). D14: the player lays out text at run time only for a script, and version 1 has no scripts. A warning would let a pack build that stops at load or mid-session; every refusal names the stimulus and the way out |
| A layout key from a variable (`"size": "$size"`): (a) lay out the cross product of its values and the texts; (b) refuse | Not measured: no worked example needs it | (b): the key would have to carry the style. Open |
| Definition bytes that do not parse: (a) opaque, as any experiment; (b) refuse | Not measured: a typo would drop every run silently | (b) when the bytes contain `"ysp-experiment"`, with the line and column; (a) otherwise |
| The message for a character that the block's fonts lack: (a) a count of glyph 0s; (b) the characters that no font of the list maps | Not measured: (a) also counts characters that a font of the list has, so its message can ask for a font that would not help | (b), by `ylay_missing_chars()`: the characters grouped by their runs' scripts, with codepoints, at most 8, then a count. A glyph 0 for a character that a font maps gets its own message, which asks for no font ([Font fallback past the script](#font-fallback-past-the-script)) |

### Decisions: the definition and its lookups

| Option | Measured | Decision |
|---|---|---|
| Who checks a definition at build: (a) the tool's own checks; (b) ysp/experiment.h's loader (`yexp_load()`) | Not measured: the player loads the same entry with `yexp_load()` | (b). A definition that the loader refuses stops the build with the loader's message, line and column; the entry is `yexp_canonical()`'s bytes. The tool gives the loader its entries, its tables' columns and levels and `ytr_rules()`; the rig's roles, the parameter tables and `ytl_check_ops()` are skipped: the tool has no rig (5.4) |
| What the pack stores: (a) the source's bytes; (b) the canonical bytes; (c) both, the source text in a second entry | A respelled Stroop source (compact, keys in another order, `7.2e1` for `72`, `\u0052ED` for `RED`) at the same path gave the same pack file (the laptop, 2026-10-22; [Canonical bytes](#canonical-bytes)) | (b). D2: "The pack tool writes the canonical bytes into the pack and records `"op": "canonical"` in the entry's derivation, so the entry's SHA-256 in the manifest is the experiment ID." (c) puts the source's hash in the manifest, so the pack ID depends on the layout again. The canonical form loses no value (D1, D3, json.md); it drops layout, key order, number spelling and escapes. The author's text stays in the sources folder, which `ypak rebuild` reads; a diff of canonical bytes (one member per line, keys in a fixed order) shows changes of value only |
| The last byte: none (`yjs_write()`'s output) or one LF | Not measured: a convention | One LF, as the manifest, the rig profile (`yrig_write()`) and `session.json` end. The experiment ID covers it; a loader that hashes `yjs_write()`'s output adds the LF |
| The source's SHA-256 in the manifest: (a) the file's; (b) its canonical bytes' | Not measured: (a) gives a reformatted source another manifest | (b). With (a) a reformatted source gives another manifest, so another pack ID, which D2 rules out. The cost: `sha256sum` of the source file matches the manifest only when the source is canonical, as the designer writes it (experiment_format.md 2.12). `ypak rebuild` hashes the canonical bytes of a source whose entry has `"op": "canonical"`, and its message says so |
| Which experiment bytes: (a) every experiment entry; (b) definitions only | Not measured: other media types are opaque (rig_spec 6) | (b): JSON whose `format` is `"ysp-experiment"`, any version the loader reads. Other media types stay opaque, so the test corpus's `main.json` and its pin do not change |
| A key at its default (D2: "left out"): (a) left out; (b) kept | The Stroop example's entry is 3548 bytes with `"required": true` on its role left out, 3572 with it kept (machine not recorded, 2026-11-09) | (a), by the loader's `yexp_canonical()`. Keeping it held only while the tool had no table of the format's defaults per version; the loader has that table. A pack whose definition writes a default does not rebuild byte for byte with a tool that kept it, and the rebuild's note names the tool version |
| A level without a key: (a) a warning; (b) an error | Not measured: experiment_format.md 2.2 | (b). 2.2: "The loader checks that `map` has every level that `by` can take"; what would stop a session in its middle is refused at build. The player meets the level with no value to draw |
| A key no level reaches: (a) nothing; (b) a warning; (c) an error | Not measured: the session runs | (b). The key is never read, so the session runs, and a key can be there on purpose: one map pasted into two stimuli of different tables, or a level a pilot's table dropped. But it is often a typo (`"gren"`); then the error names the level (`"green"`) and the warning the key, so the author sees both halves |
| Where the levels come from: (a) every table any node names, as for the texts (4.5); (b) each leaf's own scope | Not measured: (a) would refuse a valid definition | (b). Per leaf node: its tables and `vars` and its ancestors' (the nearest first), its template's response, the leaf's `tracks`; checked in its template, the stimuli that template names (steps, also inside `if`; the response's `from`; `record`), and the `vars` and `data` of its nodes. (a) would refuse a definition whose two leaves share a column name but not its levels. The texts stay wide: an extra block costs bytes, a refused build costs the author |
| Which `by` has known levels | Not measured: a rule of the check | `"$name"` of a table column, a number as its canonical text (`0.50` is the key `"0.5"`, `007` is `"7"`, as a `vars` choice's values, 2.4); a `vars` value or choice, through variables and lookups; the boolean built-ins (`"false"`, and `"true"` when the leaf can make it: next row); `outcome` (`"correct"`, `"wrong"`, and `"timeout"` when the response has a `duration_s` that is not 0); `response` (each choice's `key`, 2.3); `method` (the leaf's tracks); a literal. Not checked: a session field, a jitter, another built-in, a name that is nothing (the loader's to refuse); their values exist only at run time |
| A boolean built-in: (a) `"false"` and `"true"` always; (b) the values the leaf's rules can make | Not measured: a key is required only for a value some trial can take | (b). A key for a value the rules never make is a key no level reaches (a warning). From the leaf's own `rules` (the leaf opens the `ytr_trials`), read as `ytr_rules()` splits them (blanks and tabs, `#` comments, quotes, several lines in one element), per trials.h BLOCKS, BREAKS, PRACTICE, WARMUP: `practice` is true only with `practice N`, N above 0; `warmup` only with `warmup N`, N above 0; `after_break` only with `block_size N`, N above 0, or `groups COLUMN blocked`. Without them each is `"false"` only. Rules this cannot read (not an array of strings, a count that is not digits, `groups` without its mode) keep both values. `first_in_block` (true on every first trial; false needs a block of two trials, which the tool does not count), `responded` and `correct` keep both |
| Where a warning goes | Not measured: a convention | One line per lookup on `ypt_options.warn` (NULL: quiet); `ypak build` and `ypak rebuild` give standard error. The error is the build's message, as every refusal |
| Who runs the lookup check: the tool's `ypt_check_lookups()` or the loader | Not measured: two checks would warn twice | The loader, per leaf, in `yexp_load()`. `ypt_check_lookups()` stays, with its test and mutants, but the build does not call it |

### Decisions: color glyphs

| Option | Measured | Decision |
|---|---|---|
| A new kind, or extended forms | Not measured: a new kind would hold the same arrays in a third place | Extended forms: CURVESET and GLYPHRUNS. A color glyph is glyphs of the font's set and paint records. The records are texels of the same set (`yol_cset_add_texels()`), so a curve set made from a font holds its paints; the player makes one texture pair per set, as for text. A new kind would also need a third upload |
| Where layers are expanded | Not measured: where the work is | At layout, in the pack tool. GLYPHRUNS items are the layers: glyph a set glyph, color a paint record's texel index. The player parses no font table and does no per-glyph work: one `ygfx_crun()` per run |
| The pack format version | Not measured: when an older reader fails | 2, written only for a pack that holds color glyphs. An older reader then refuses the pack at open with "pack format 2; ... update the player", not at the first text stimulus. A pack without color glyphs is still format 1: its bytes and its ID do not change, and older players read it |
| A run's flag | Not measured: the record's size | GLYPHRUNS version 2: the 32-bit font index is a 16-bit index (at most 64 fonts) and 16 bits of flags. The record stays 16 bytes; a version 1 entry has the same bytes, flags 0 |
| Fonts with CBDT or SVG beside COLR | Fluent Color's FONT entry is 7.9 MB of its 87.8 MB (Linux desktop, 2026-11-18) | Stored without CBDT, CBLC, sbix and SVG. The Fluent builds carry all three; COLR is what is drawn |
| Ill-formed gradients that COLR defines (p1 or p2 at p0, p0p2 parallel to p0p1, a singular transform, a radial with both radii 0) | Fluent Color has 9 such glyphs, p2 equal to p0 (Linux desktop, 2026-11-18) | Not refused: COLR says they "must not be rendered" (OpenType 1.9.1), so their layer draws nothing and the glyph's other layers draw |
| Renumbering the paint records per pack | A `"used"` set keeps 10.2 MB of paint records in Fluent Color's 11.2 MB, 0.7 MB in Noto's (Linux desktop, 2026-11-18) | Not built: the runs and the set would then depend on each other's build |

### Decisions: the bindings

| Option | Measured | Decision |
|---|---|---|
| A copy or a zero-copy `memoryview` of the mapping | The copy costs about a third of a first read of a 256 MiB entry: 220 ms for the first read, 75 ms for a read that only copies (laptop, CPython 3.14.3, [Bindings: reading a 256 MiB entry](#bindings-reading-a-256-mib-entry)) | Copies: a script reads at load time, so the copy stays. A view would read unmapped memory after `close` through a slice or a NumPy array that `memoryview.release()` does not reach |

## Measurements

Each subsection names its machine, its conditions and the date of the
run. A tool version in the conditions (`ypak 0.6.0`) names the build
that ran.

### Reader costs

`examples/pack/bench.c` (`pack_bench`), 2026-10-09, the laptop
(i7-1360P), AC, under the measurement lock (load 6 % at the start),
MinGW gcc 16.1 `-O2` and MSVC 19.44 `/O2`, medians of 9 rounds (5 for the
1 GiB pack), each in a fresh open. Packs built by `ypak` from files: 100
entries of 1 to 4000 bytes (476,598 bytes), 10,000 such entries
(46,744,114 bytes, a 4.8 MB manifest), and one 1 GiB entry.

| What | Target | gcc | MSVC | Met |
|---|---|---|---|---|
| `ypak_open()`, mapped, 100 entries | at most 0.5 ms | 0.234 ms | 0.254 ms | yes |
| `ypak_open()`, mapped, 10,000 entries | at most 20 ms | 14.7 ms | 15.6 ms | yes; most of it is the manifest's SHA-256 (4.8 MB at the probe's 0.31 to 0.38 GB/s is 13 to 16 ms) |
| `ypak_open()`, mapped, 1 GiB pack | | 0.163 ms | 0.148 ms | |
| Central directory walk and checks | at most 0.2 us an entry | not timed apart | | the 10,000-entry open less its SHA-256 leaves at most about 2 ms |
| `ypak_find()`, shuffled names | median at most 1 us | 0.06 to 0.14 us | 0.06 to 0.14 us | yes |
| Entry hash, memory already touched | at least 10 GB/s | 11.7 to 17.1 GB/s | 11.6 to 16.5 GB/s | yes (MSVC with the `memcpy` load, [Decisions: the container and the reader](#decisions-the-container-and-the-reader)) |
| `ypak_verify_all()`, mapped first touch, 1 GiB | at least 2 GB/s | 3.45 GB/s | 3.65 GB/s | yes |
| The same, 10,000 small entries | at least 2 GB/s | 1.51 GB/s | 1.20 GB/s | no: about 2 KB an entry, so a page fault and a header check per entry dominate; 16 to 21 ms for the whole pack |
| The same, 100 small entries | | 1.84 GB/s | 1.26 GB/s | 0.14 to 0.20 ms |
| From the SSD, cold | at least 3 GB/s | not run by the bench | | the checksum probe ([Checksums](#checksums)): 3.22 GB/s read and XXH64 on one thread |
| One 1 MiB chunk through a cursor over a range reader (`fread`, OS cache) | at most 0.5 ms | 0.277 ms | 0.270 ms | yes |
| Browser open, central directory in the 64 KB tail | 2 range requests at most for the directory | 0 for the directory | | the incremental test: the tail, then the manifest's range, then the chunk table's (3 requests in all) |
| Size overhead | at most 4096 + 128 bytes an entry, plus 8 bytes a MiB | 2,182 to 2,190 bytes an entry | | yes |
| Fuzzing | 1 hour of libFuzzer with ASan, no finding | 28,706,212 inputs in 3,601 s, no finding (MSVC 19.44, 2026-10-08) | | yes |
| Allocations after open | 0 | 0 | 0 | yes |

Frame budget: after load, a lookup (0.06 to 0.14 us) is the only reader
call a frame needs. Verifying a whole entry happens at load; a chunk
through a cursor costs 0.27 ms on the decode or producer thread.

### The core and the full tool: size and build time

2026-10-10, the same laptop (i7-1360P, 16 logical processors), AC, under
the measurement lock (load 12 % at the start). Each round configures a
new build folder and builds the `ypak` target alone (examples and tests
off), Release, `--parallel 16`; 3 rounds, core and full alternating. The
fetched sources were already on disk, so no time is download time.

| | Core (`YSP_BUILD_PACK`) | Full (`YSP_BUILD_PACK`, `YSP_BUILD_LAYOUT`) |
|---|---|---|
| Sources fetched | lodepng, 3 files (0.4 MB) | also the layout trees (about 8 MB) |
| MSVC 19.44, configure | 10.2 to 13.6 s | 10.1 to 20.7 s |
| MSVC 19.44, build `ypak` | 7.2 to 17.8 s | 35.7 to 44.8 s |
| MSVC 19.44, configure and build | 18.2 to 28.0 s | 45.8 to 65.5 s |
| `ypak.exe`, MSVC Release | 446,976 bytes | 1,853,440 bytes |
| `ypak.exe`, MinGW gcc 16.1 Release (`-O3`), not stripped | 1,135,016 bytes | 3,399,699 bytes |

The core `ypak` from MSVC and from MinGW and the full `ypak` from
both compilers wrote the same `core.ysppak` (the tool test's description
without glyph runs), byte for byte.

### The tool's throughput per kind

`tests/pack/throughput.py`, 2026-10-13, the same laptop (i7-1360P), AC,
under the measurement lock (load 17 % at the start, 16 % at the end),
`ypak.exe` MSVC 19.44 Release, core build. Each row is one `ypak build` of
every file of that kind, so it includes the process start, the source's
SHA-256, the derivation, the entry hashes and the write; median of 5
rounds (3 for the panorama), min to max in brackets. The corpus is
realistic: PsychoPy's demo workbooks and photographs ([Readers against
other readers](#readers-against-other-readers)), their sheets saved as
CSV by the tool's reader, the photographs saved
as PNG by Pillow, two H.264 clips made as `tests/media/make_video_clips.sh`
makes them (1280 x 720 and 1920 x 1080, 300 frames each, 30 fps) and one
MPEG-1 clip (1280 x 720, 300 frames), two 1920 x 1080 frame sequences of
60 frames (RGBA8 as QOI, 5.9 MB; I420 raw, 186.8 MB), and two WAV files at
48 kHz (60 s of 16-bit stereo, 10 s of float stereo).

| Kind | Files | Source | Pack | Time | Source rate | Per file |
|---|---|---|---|---|---|---|
| TABLE from `.xlsx` | 23 | 0.6 MB | 0.1 MB | 0.051 s (0.047 to 0.053) | 12.2 MB/s | 2.2 ms |
| TABLE from CSV (the same sheets) | 23 | 0.02 MB | 0.1 MB | 0.044 s (0.035 to 0.047) | | 1.9 ms |
| TEXTURE from JPEG | 14 | 2.6 MB | 30.1 MB | 0.270 s (0.245 to 0.311) | 9.7 MB/s; 111 MB/s of texels | 19.3 ms |
| TEXTURE from PNG (the same photographs) | 14 | 11.4 MB | 30.1 MB | 0.415 s (0.354 to 0.429) | 27.6 MB/s | 29.6 ms |
| TEXTURE from JPEG, the 10240 x 5120 panorama | 1 | 14.1 MB | 209.7 MB | 1.228 s (1.208 to 1.453) | 11.5 MB/s; 171 MB/s of texels | |
| TEXTURE from PNG, the same panorama | 1 | 77.6 MB | 209.7 MB | 2.615 s (2.601 to 2.634) | 29.7 MB/s | |
| VIDEO and its index (copy; every frame decoded) | 3 | 31.7 MB | 31.7 MB | 3.342 s (3.296 to 3.519) | 9.5 MB/s | 3.7 ms a frame |
| FRAMESEQ (every frame checked) | 2 | 192.7 MB | 192.7 MB | 1.741 s (1.410 to 1.747) | 110.7 MB/s | |
| AUDIO (copy) | 2 | 15.4 MB | 15.4 MB | 0.159 s (0.153 to 0.171) | 96.5 MB/s | |
| TEXTURE from PNG as QOI (the 14 photographs; second session) | 14 | 11.4 MB | 13.6 MB (45 % of raw) | 0.331 s (0.324 to 0.333); raw 0.354 s (0.343 to 0.410) in the same session | | |
| AUDIO resampled 44.1 to 48 kHz, 60 s of 16-bit stereo (second session) | 1 | 10.6 MB | 23.1 MB | 2.043 s (2.023 to 2.061); a 48 kHz copy 0.107 s | 1.3 million frames a second, 29 times real time | |
| VIDEO through the ffmpeg step: PsychoPy's demo movie, 640 x 480, 173 frames, x264 on one thread, then its index (second session, 3 rounds) | 1 | 0.8 MB | 0.5 MB | 1.651 s (1.615 to 1.812) | | |

The second session (QOI, resampling, ffmpeg) ran later the same night
under the lock, with the full build's `ypak.exe`; its load was not
recorded. Its ffmpeg row ran on the tool's one-thread rule of that time
(x264 on one thread). On these photographs QOI stores 45 % of the raw
bytes and builds no slower (open question 6); its decode at load was not
timed.

What this shows: a conditions workbook costs 2.2 ms, 0.3 ms more than its
CSV; neither matters beside the process start. A JPEG photograph builds
1.5 times faster than the same photograph as PNG; the PNG is 4.4 times
larger to read, hash and inflate (the parts were not timed apart). The
index dominates video: it decodes every frame on one thread to hash it,
3.7 ms a frame over the three clips. Frame sequences and copies are bound
by the two SHA-256 passes (the source's and the entry's) in portable C at
0.31 to 0.38 GB/s ([Checksums](#checksums)): for the 193 MB of frame sequences that is about
1.1 s of the 1.7 s, for the 15 MB of audio about half of the 0.16 s.

### Checksums

A probe, 2026-10-08, the laptop, AC, under the measurement lock (load
6 % and 10 % at the start), 5 rounds, GB/s median (min to max). Native:
MinGW gcc 16.1 `-O2`, xxHash 0.8.3 (`xxhash.h`) for XXH64 and XXH3, a
portable SHA-256, Windows CNG for SHA-256 with the SHA extensions.
WebAssembly: emcc 6.0.10 `-O2`, node 24.19, 256 MiB. Python 3.14.3
(zlib-ng 1.3.1) for the vectorized CRC-32.

| Hash | Native, 1 GiB in memory | WebAssembly | WebAssembly `-msimd128` |
|---|---|---|---|
| reading the bytes (a sum of u64) | 14.2 to 18.5 | | |
| CRC-32, byte table | 0.53 to 0.60 | | |
| CRC-32, slice-by-8 | 2.49 to 3.03 | 1.50 (1.13 to 2.33) | 1.81 (1.81 to 1.89) |
| CRC-32, zlib-ng (carry-less multiply) | 13.82 (12.09 to 14.53) | | |
| XXH64 | 10.2 to 11.7 | 8.77 (3.78 to 9.73) | 11.74 (3.85 to 12.11) |
| XXH3-64, SSE2 | 13.07 to 15.08 | 7.71 (4.39 to 9.85) | 12.72 (5.09 to 13.33) |
| XXH3-64, AVX2 | 15.90 (13.24 to 20.32) | | |
| XXH3-64 over 1 MiB chunks, then the list | 12.9 to 16.2 | | |
| SHA-256, portable C | 0.31 to 0.38 | 0.21 (0.04 to 0.27) | 0.27 (0.06 to 0.27) |
| SHA-256, Windows CNG | 1.96 to 2.31 | | |
| SHA-256, Python hashlib (OpenSSL) | 2.27 (2.09 to 2.36) | | |

Native rows that show a range give the medians of the separate runs.

| From the file, 1 GiB, native | GB/s median (min to max) |
|---|---|
| unbuffered read, 4 MiB blocks | 3.80 to 4.05 |
| unbuffered read, then XXH3 on the same thread | 3.36 to 3.83; 3.62 (3.57 to 3.65) in the XXH64 run |
| unbuffered read, then XXH64 on the same thread | 3.22 (2.93 to 3.34) |
| in the cache, mapped, XXH3 at first touch | 2.41 to 2.57 |
| in the cache, mapped, XXH64 at first touch | 2.20 (1.88 to 2.75) |

What this shows: SHA-256 in portable C is 10 times slower than the SSD,
so it cannot run at load on large entries. XXH64 and XXH3 are both above
the SSD and the page-fault rate; in the same run, XXH3's lead shrinks to
12 % on the cold path (3.62 against 3.22) and 10 % on the mapped path
(2.41 against 2.20). CRC-32 is fast only with carry-less
multiply, which needs per-architecture code and has none in WebAssembly.

### Zip readers

2026-10-08, the laptop. Packs written by a probe with the layout of
section 2: six entries (14 bytes to 100 KB, one empty, one with a
non-ASCII name), each aligned by 0xD935, the 0x7379 record in the
central directory, zero DOS time, the comment of 2.6. Every reader got
the same names, sizes and SHA-256 values as the input.

| Reader | Plain | zip64 on every entry | 4.4 GB zip64 entry | Appended, relative offsets | Appended, absolute offsets |
|---|---|---|---|---|---|
| Python 3.14 `zipfile` (with `testzip`) | ok | ok | ok | ok | ok |
| Info-ZIP UnZip 6.00 `-t` | ok | ok | ok | ok, warning, exit 1 | ok |
| bsdtar 3.8.8 (Windows `tar.exe`), list | ok | ok | ok | ok | ok |
| bsdtar 3.8.8, from a pipe | | | ok | | |
| Java 17 `ZipFile` | ok | ok | ok | ok | ok |
| Java 17 `ZipInputStream` (streaming) | ok | ok | ok | no entries (expected) | no entries (expected) |
| .NET Framework 4.8 `ZipFile` | ok | ok | ok | refused | ok |
| .NET 10 `ZipFile` | ok | ok | ok | refused ("Number of entries expected in End Of Central Directory ...") | ok |

The 4.4 GB pack also needed the zip64 end record and locator (its
central directory starts past 4 GiB).

Packs that the tool built, 2026-10-08, the laptop:
`tests/pack/compat.py`, the six readers of the table above, every
entry's SHA-256 against the
manifest: the test corpus (22 entries), a small pack, its copy appended
to a program (absolute offsets), and a 4,300,046,978-byte pack of a
4.3 GB entry followed by a small one (zip64 by size, by local header
offset and by directory offset). Every reader agreed on every pack, Java's
streaming reader excepted on the appended copy (it cannot start inside a
program). `ypak verify` of the 4.3 GB pack: 18 s, every check passed.

### The same bytes from every compiler

2026-10-08, the laptop. The tool built with MSVC 19.44 (UCRT), MinGW gcc
16.1 (msvcrt), emcc 6.0.10 (musl, run under node 24.19) and Linux gcc
11.4 (glibc, WSL2) gave the same bytes on two corpora; 0 bytes differ:

- the test corpus: 5,249,243 bytes, 22 entries: SVG arcs and strokes, a
  font, glyph runs in Latin and Hebrew, textures, WAV conversions;
- a system-font corpus: 208,223,010 bytes: Segoe UI, Source Han Sans JP
  (CFF, cubics), Microsoft YaHei (a collection), all glyphs; glyph runs
  in Latin with kerning and ligatures, Arabic, Japanese and Chinese; an
  SVG with elliptical arcs, cubic and quadratic smooth curves, skews,
  rotations, round, miter and bevel joins, and a tolerance of 1e-6.

Later runs on the laptop kept this: on 2026-10-13 the Linux gcc 11.4
build (WSL2, under ASan and UBSan) wrote the corpus pack with video,
workbooks and JPEG textures (30 entries), manifest included, byte for
byte as the MSVC core build did, and on 2026-10-22 MSVC and Linux gcc
(Release and ASan) gave the same files for five packs with derived glyph
runs.

### Readers against other readers

2026-10-13, the laptop, on PsychoPy's demo files (`psychopy/psychopy` branch
`release` at `051482a`: 23 workbooks, 16 JPEG files, one MP4).

- Workbooks: all 23 read. Every cell of each first sheet's named columns
  (2,305 cells) equals openpyxl 3.1's value with `data_only=True`: text
  equal, numbers equal as doubles, booleans `TRUE` or `FALSE`, no row
  more or less.
- JPEG: 14 of the 15 distinct photographs decode; the 15th
  (`stimuli/beach.jpg`) carries a laptop panel's ICC profile (`Color LCD`,
  rXYZ 0.3949 0.2251 0.0296, a gamma of 1.8) and is refused. Against
  Pillow 12.3 (libjpeg-turbo): at most 3 codes apart on 13 files, 0.005 to
  0.14 codes on average; on `canal.jpg` (progressive, chroma halved across
  only) up to 20 codes, all in the second-to-last column (224 of 786,432
  texels above 3 codes): the two decoders treat the right edge of
  horizontally halved chroma differently. 3 of the 4 profiles in the set
  are sRGB's: two `sRGB IEC61966-2.1` (a 1024-entry curve, 0.00 codes from
  sRGB's), one compact `c2` (26 entries, 0.11 codes).
- stb_image's SSE2 code against `STBI_NO_SIMD` (MinGW gcc 16.1 `-O2`):
  the same bytes on all 15 files.
- The MP4 (`stimuli/jwpIntro.mp4`, 173 frames at 2997/100 fps, no color
  stated) is refused as given: its frame times fit no constant rate.
  Through the ffmpeg step (x264, `-vf fps=30000/1001`, stated BT.601
  color, one thread) it builds in 1.65 s ([The tool's throughput per
  kind](#the-tools-throughput-per-kind)), and its index reads 173
  frames at 30000/1001.

### Resampling

2026-10-13, the laptop, MSVC 19.44. A 997 Hz sine at 44.1 kHz (float,
amplitude 0.5) through `"resample": "sinc_best"` to 48 kHz: 48,000
frames, the largest difference from the ideal sine 5.2e-8 (140 dB below
the amplitude) between frame 200 and the last 200 frames. The Linux gcc
11.4 build (WSL2) gave the same resampled file and the same error.

### ffmpeg: bytes and the thread count

2026-10-13, the laptop, ffmpeg N-122953-g7b15039cdb-20260223 (gcc 15.2),
PsychoPy's demo movie through libx264 `-preset medium -crf 18`,
twice for each thread count: each count gives the same bytes run to run;
`threads=1`, `threads=4`, `threads=8` and the default (16 logical
processors here) give four different files.

2026-10-14, the same ffmpeg, the encoders the tool is likely to be asked
for, 120 frames of the same movie, twice each with the default threads
and with `-threads 1`, `-threads 4`, `-threads 8`:

| Encoder | Run to run | Thread counts | With `-threads 1` |
|---|---|---|---|
| libx264 | same | default, 4 and 8 all differ | same run to run; equal to `-x264-params threads=1` |
| libx265 | same | default, 1 and 8 differ (4 happened to equal the default) | depends still on x265's own pool: `pools=1`, `pools=4` and the default pool give three files; `pools=1:frame-threads=1` is pinned, `lookahead-threads` changes nothing |
| mpeg1video | same | default, 1, 4 and 8 all differ | same run to run |
| mpeg2video | same | default, 1, 4 and 8 all differ | same run to run |

So the thread count must be fixed for a rebuild: one count for libx264
and the MPEG encoders, and the pool and the frame threads for libx265.

### ffmpeg: one thread against ffmpeg's own count

2026-10-14, the laptop, under the measurement lock (load 41 % when it
ended; other jobs on the machine started after it), ffmpeg N-122953, median of
3 encodes (min to max), the encode alone. "Default threads" is ffmpeg's
own choice (libx264 picks 1.5 times the logical processors itself):

| Source | Encoder | Default threads | One thread | Ratio |
|---|---|---|---|---|
| PsychoPy's demo movie, 640 x 480, 173 frames | libx264 medium, crf 18 | 0.76 s (0.73 to 0.92) | 1.34 s (1.19 to 1.56) | 1.8 |
| the same | libx265 medium, crf 20 | 1.69 s (1.52 to 1.79) | 3.14 s (2.42 to 3.59) | 1.9 |
| the same | mpeg1video, q 3 | 0.23 s (0.22 to 0.25) | 0.33 s (0.32 to 0.57) | 1.4 |
| testsrc2, 1920 x 1080, 300 frames (10 s) | libx264 medium, crf 18 | 2.89 s (2.89 to 3.45) | 29.43 s (24.23 to 31.23) | 10.2 |
| the same | libx265 medium, crf 20 | 13.45 s (11.48 to 16.59) | 73.80 s (66.66 to 81.92) | 5.5 |
| the same | mpeg1video, q 3 | 0.83 s (0.81 to 0.89) | 1.36 s (1.31 to 1.43) | 1.6 |

What one thread costs: short clips at stimulus sizes pay under a factor
of 2; 1080p H.264 pays 10 times, about 3 s of encode a second of film
here, so a two-hour 1080p film would take about 6 hours to pack once on
one thread. With the cost of the next two sections, this is why the tool
records a thread count instead of using one thread ([Decisions: the
ffmpeg step](#decisions-the-ffmpeg-step)). The encode runs once per
pack; a rebuild with another ffmpeg takes the recorded output instead. A
faster `-preset` is the author's lever, and it is recorded like any
argument.

### ffmpeg: a fixed thread count on other machines

2026-10-20, the laptop. Does an encode with N threads give the same
bytes whatever machine runs it? BtbN's static builds of ffmpeg
n9.0.2-28-g669f5ab083 (2026-10-19; libx264 core 165, x265 4.3+49), the
Windows and the Linux build of one commit. Sources: PsychoPy's demo movie through `-vf
fps=30000/1001` (640 x 480, 173 frames), and `testsrc2` at 1920 x 1080,
300 frames. Encoders as the tool runs them: libx264 `-preset medium -crf
18`, libx265 `-preset medium -crf 20` with `pools=N:frame-threads=F`
(4.10), mpeg1video and mpeg2video `-q:v 3`; `-threads N` for every one.
N = 1, 4, 8, 16. Each configuration 3 times, the SHA-256 of the output
file compared: 936 encodes, every one under the build guard.

| Configuration | What it stands for | libx264 | libx265 (`info=0`) | libx265 (its default info message) | mpeg1video, mpeg2video | the same with `-flags +bitexact -dct int -idct simple` |
|---|---|---|---|---|---|---|
| Affinity 2 logical processors (one P-core), set before the process runs | a smaller machine | same | same | same | same | same |
| Affinity 4 E-cores | a slower machine | same | same | same | same | same |
| WSL2, the Linux build, 8 logical processors | another OS, compiler and C library | same | same | differs at every N | same | same |
| x264 limited to AVX (no FMA3, BMI2, AVX2), x265 `asm=avx`, ffmpeg's flags to AVX | a CPU without AVX2 | differs at N = 1, 4, 8 on the movie and at N = 16 at 1080p; same in the other 4 | same | differs at every N | same | same |
| x264 `asm=0`, x265 `asm=0`, ffmpeg `-cpuflags 0` | a CPU whose code paths differ (another architecture) | differs at every N | same | differs at every N | differs at every N | same |

"Same": all 3 repeats equal the unrestricted Windows encode with the same
N, for both sources (x265 with its info message: the movie only). Every
configuration gave the same bytes in all 3 repeats, and the 4 values of N
gave 4 different files for every encoder but libx265, whose N = 4, 8 and
16 gave one file (frame threads 2, 3 and 4 code alike on these clips).

What this shows: with N fixed, no encoder changed its bytes with the
processors it ran on or between Windows and Linux, at any N; where a
configuration differed, it differed at N = 1 too. libx264 depends on the
instruction set at every N; libx265's coded pictures do not, but its
info message does; the MPEG encoders depend on it unless the three flags
are set. [The ffmpeg step: threads and the
CPU](#the-ffmpeg-step-threads-and-the-cpu) has the probe that located
libx264's difference and what the tool does with each result.

### ffmpeg: the tool's output with the forced flags

2026-10-20, the laptop, ypak 0.5.0, the same ffmpeg builds and sources
(the 1080p source as a lossless FFV1 file). `ypak build` of mpeg1video
(`-q:v 3 -g 15 -bf 0`) and libx265
(`-preset medium -crf 20`, no B-frames, a fixed GOP) entries with
`"threads"` 4 and 16, each 3 times; the same with every SIMD path off
(`"-cpuflags", "0"` in `ffmpeg_input`, and `asm=0` in libx265's
parameters), whose video entry (`ypak cat`) was compared with the
first's; then `ypak rebuild` of each first pack 3 times on WSL2 with the
Linux builds of ypak (gcc 11.4) and ffmpeg, 8 logical processors against
the recorded 4 and 16:

| Entry | N | Windows, 3 builds | SIMD off, 3 builds | WSL2 rebuild, 3 times |
|---|---|---|---|---|
| mpeg1video, the movie | 4, 16 | one file per N | the same files | `identical` |
| mpeg1video, 1080p | 4, 16 | one file per N | the same files | `identical` |
| libx265, the movie | 4, 16 | one file (N = 4 and 16 code alike) | the same file | `identical` |
| libx265, 1080p | 4, 16 | one file (likewise) | the same file | `identical` |

mpeg2video could not be packed: its output is not MPEG-1, and the
index (pl_mpeg) misreads it ("GOP length changes"); the tool refuses it
before the encode (4.10). Its flags stand on the ffmpeg-level
measurement above (one file at every SIMD level and on WSL2, at every
N). The hand test ([How to check a rebuild on another
machine](#how-to-check-a-rebuild-on-another-machine)), with WSL2 (the
Linux build of ypak at gcc 11.4, 8 logical processors, the packs'
recorded 16) standing in for the second machine, gave `identical` for
its MPEG-1, libx264 and libx265 packs, with these flags.

### ffmpeg: the cost of the thread count and the flags

2026-10-20, the laptop on AC, under the measurement lock (load 14 % at
the start), ffmpeg
n9.0.2-28-g669f5ab083 (Windows), the encode alone as the tool runs it
(`-threads N`; libx265 `pools=N:frame-threads=F`), median of 3 rounds
(min to max), the counts interleaved in each round:

| Source | Encoder | 1 thread | 8 threads | 16 threads (this machine's default) | 1 thread / 16 |
|---|---|---|---|---|---|
| PsychoPy's demo movie, 640 x 480, 173 frames | libx264 medium, crf 18 | 1.17 s (1.14 to 1.47) | 0.51 s (0.51 to 0.63) | 0.48 s (0.47 to 0.58) | 2.4 |
| the same | libx265 medium, crf 20 | 2.31 s (2.18 to 3.10) | 1.17 s (1.05 to 1.45) | 1.32 s (1.09 to 1.43) | 1.7 |
| the same | mpeg1video, q 3 | 0.25 s (0.24 to 0.27) | 0.19 s (0.17 to 0.19) | 0.21 s (0.17 to 0.21) | 1.2 |
| the same | mpeg2video, q 3 | 0.24 s (0.24 to 0.27) | 0.19 s (0.18 to 0.21) | 0.20 s (0.18 to 0.20) | 1.2 |
| testsrc2, 1920 x 1080, 300 frames | libx264 medium, crf 18 | 17.39 s (12.02 to 25.04) | 4.51 s (4.17 to 8.13) | 4.50 s (3.53 to 5.07) | 3.9 |
| the same | libx265 medium, crf 20 | 28.89 s (28.08 to 31.74) | 9.55 s (9.38 to 20.71) | 9.41 s (8.63 to 23.40) | 3.1 |
| the same | mpeg1video, q 3 | 1.21 s (1.18 to 1.59) | 0.80 s (0.78 to 0.85) | 0.68 s (0.61 to 0.77) | 1.8 |
| the same | mpeg2video, q 3 | 1.18 s (1.16 to 1.20) | 0.66 s (0.64 to 0.67) | 0.59 s (0.56 to 0.60) | 2.0 |
| the hand test's `x264.json`, the whole `ypak build` (encode, index, hashes, write) | libx264 | 1.60 s (1.50 to 1.62) | | 0.94 s (0.89 to 1.03) | 1.7 |

The forced flags of mpeg1video and mpeg2video (`-flags +bitexact -dct
int -idct simple`) in the same session, against the default flags:

| Source | Encoder | 1 thread | 16 threads |
|---|---|---|---|
| the movie | mpeg1video | 0.32 s against 0.25 s (1.3 times) | 0.23 s against 0.21 s (1.1 times) |
| the movie | mpeg2video | 0.38 s against 0.24 s (1.6 times) | 0.24 s against 0.20 s (1.2 times) |
| 1080p | mpeg1video | 1.59 s against 1.21 s (1.3 times) | 0.74 s against 0.68 s (1.1 times) |
| 1080p | mpeg2video | 1.77 s against 1.18 s (1.5 times) | 0.98 s against 0.59 s (1.7 times) |

At most 0.4 s on 10 s of 1080p film here; `info=0` costs nothing (it
drops one SEI).

The ranges are wide at 1080p (libx264 on one thread 12 to 25 s; one round
of libx265 on 8 and on 16 threads 2.2 times its median): this laptop
changes its clock with temperature, and the medians are the numbers to
use. The 2026-10-14 table ([ffmpeg: one thread against ffmpeg's own
count](#ffmpeg-one-thread-against-ffmpegs-own-count)) measured another
ffmpeg build and ffmpeg's default threads (libx264 picks 1.5 times the
logical processors itself), so its ratios of 10.2 and 5.5 are not this
table's 3.9 and 3.1.
At 1080p, 16 threads cut the encode to a quarter (libx264) or a third
(libx265); 8 threads did as well as 16 on this machine of 4 P-cores.

### Derived glyph runs: cost

2026-10-21, the laptop, MSVC builds, under the measurement lock (load
0 % at its start, AC). The whole `ypak build` of the Stroop description
(`examples/pack/stroop/`) with Arial (1 MB) as the font, ypak 0.6.0
(which derives the glyph runs) and ypak 0.5.1 (which does not)
interleaved, 21 rounds:

| ypak | Median | Min to max | Entries | Glyph runs | Curve set (`"used"`) |
|---|---|---|---|---|---|
| 0.6.0 | 61.8 ms | 56.6 to 96.1 ms | 7 | `experiment/stroop.ysprun`, 9 blocks, 7072 bytes | the texts' glyphs, 8704 bytes |
| 0.5.1 | 52.9 ms | 49.5 to 70.2 ms | 6 | none | .notdef only, 752 bytes |

The 9 ms buys the derivation, the 9 layouts and the glyphs they use. The
0.6.0 build keyed blocks as `<stimulus>/<text>`; the key by text and
style lays out the same 9 texts. Build time is never on the frame path:
the player looks the blocks up.

### Canonical bytes

The Stroop example's definition (`examples/pack/stroop/stroop.json`,
2729 bytes as written) is stored as 3548 bytes of canonical bytes, with
`"required": true` on its role left out as a key at its default (machine
not recorded, 2026-11-09).

2026-10-22, the laptop, ypak 0.7.0: the Stroop entry was the tool test's
own canonical bytes of the source, and its SHA-256 was the entry's and
the source's in the manifest. A respelled source at the same path
(compact, keys in another order, `7.2e1` for `72`, `\u0052ED` for `RED`)
gave the same pack file, so the same pack ID, and `ypak rebuild` from it
said `identical`; a source with another value was refused, the message
naming its canonical bytes.

### Color glyphs: the fonts

The Linux desktop (i5-14500, Debian 12, gcc 12.2 `-O3`, the Release
tool), one job under `/tmp/psy-measure.lock`, load average 0.09 to 0.30,
2026-11-18. The fonts are the survey's, fetched into a scratch folder and
checked against its SHA-256 values (Noto's build without flags:
`2D/fonts/Noto-COLRv1-noflags.ttf` at commit `1ffdd21`, 3,038,756 bytes,
`741815c198323b067670a1cfe6660ad8463ffcb8733314af30868eab9c4eb18b`).

What the layout library does with each font (`emoji_bench --info`;
"set" is every glyph built as the pack tool builds it):

| Font | Flatten at add, ms | Color glyphs | Refused | Layers | Layer glyphs | Paint texels | Set build, ms | Set, MB |
|---|---|---|---|---|---|---|---|---|
| Twemoji Mozilla v0.7.0 | 18 | 3,689 | 0 | 33,179 | 0 | 2,126 | 166 | 11.1 |
| OpenMoji 17.0.0, COLRv1 | 38 | 4,495 | 0 | 62,304 | 7,366 | 72 | 298 | 22.1 |
| Noto Color Emoji COLRv1, no flags | 84 | 3,727 | 18 | 88,807 | 5,331 | 42,909 | 337 | 26.6 |
| Noto Color Emoji COLRv1 | 93 | 4,012 | 277 | 88,833 | 5,334 | 42,911 | 601 | 41.4 |
| Fluent Emoji Color v0.8.5 | 373 | 3,145 | 8 | 174,506 | 35,258 | 634,802 | 519 | 55.4 |

- Refused: Noto without flags, 15 glyphs of group opacity over layers that
  overlap and 3 of SOFT_LIGHT (its build without flags keeps 3 tag-sequence
  flags, glyphs 3737 to 3739); Noto, the same 15 and the 262 flags;
  Fluent Color, 8 of overlapping group opacity. The survey's box test
  bounded these at 32 and 8 glyphs; the exact test finds 15 and 8.
- Twemoji's layers equal its COLR layer records (33,179); its paint texels
  are its 1,063 palette colors, 2 each, and no layer needs a glyph of its
  own (no transform, no clip box).

### Color glyphs: packs

A pack of one font, its CURVESET and a GLYPHRUNS block of 100 emoji
(U+1F600 to U+1F64F and U+1F300 to U+1F313, 48 px), `ypak build`, median
of 3:

| Font | Curve set | Build, s | Pack, MB | FONT entry, MB | CURVESET, MB | GLYPHRUNS, KB |
|---|---|---|---|---|---|---|
| Twemoji Mozilla | all | 0.28 | 12.6 | 1.47 | 11.1 | 16.6 |
| | used | 0.06 | 2.0 | 1.47 | 0.53 | 16.6 |
| OpenMoji COLRv1 | all | 0.51 | 24.6 | 2.40 | 22.1 | 42.7 |
| | used | 0.12 | 3.4 | 2.40 | 0.89 | 42.7 |
| Noto COLRv1, no flags | all | 0.68 | 29.7 | 3.04 | 26.6 | 56.7 |
| | used | 0.22 | 5.0 | 3.04 | 1.85 | 56.7 |
| Fluent Emoji Color | all | 1.43 | 63.4 | 7.91 | 55.4 | 97.6 |
| | used | 0.69 | 19.2 | 7.91 | 11.2 | 97.6 |

### Bindings: reading a 256 MiB entry

2026-10-25. One 256 MiB entry in a file in the page cache, `ysp.pack` on CPython
3.14.3 (MSVC 14.51 build), Windows 11, i7-1360P laptop on AC, through
the measurement guard (`psy-guard.sh time`), 7 runs each, median (min to
max). Each read allocates a new `bytes` object, so its page faults are in
the number.

| Call | Time | Rate |
|---|---|---|
| `Pack(path)` (5 entries) | 0.36 ms (0.30 to 0.85) | |
| `read(name, 100 MiB, 1 MiB)`, first | 0.86 ms (0.75 to 1.40) | 1.22 GB/s (one chunk hashed and copied) |
| `read(name)`, first | 220 ms (167 to 280) | 1.22 GB/s (hash and copy) |
| `read(name)`, again | 75 ms (61 to 97) | 3.58 GB/s (copy only) |
| `verify()`, first | 125 ms (105 to 190) | 2.15 GB/s (hash only) |

The copy costs about a third of a first read. A script reads at load
time, so the copy stays; a range read of a long entry costs only its
chunks.

### Platforms

- **macOS**: the reader's test (`tests/adapt/pack_test.c`) passes on the
  Mac mini, macOS 27.0.1, Release and under ASan and UBSan (2026-11-04).
  Apple silicon maps 16 KB pages, and every entry keeps its 4096
  alignment. Nothing else of the pack ran there.
- **Windows and Linux**: the reader's test passes with MSVC 19.44,
  MinGW-w64 gcc 16.1, and gcc 11.4 on WSL2 under ASan and UBSan
  (2026-10-26). The tool's test passes on the Linux desktop (gcc 12.2,
  Release, 2026-11-18).
- **WebAssembly**: the reader's test passes under emcc 6.0.10 and node
  24.19 without the file source, which node does not have (2026-10-08).
- **The bindings**: `ysp-pack` on CPython 3.14.3 and 3.9.25 (Windows 11,
  MSVC 14.51) and 3.12.14 (WSL2, gcc 11.4); `ysp_pack` in MATLAB R2023a
  (MSVC 2022) and Octave 10.1 (its MinGW) on Windows 11.

