# ysp/table.h design notes

This note explains why `ysp/table.h` has its current form and records
what was measured. The header's manual says what it does. The design
comes first by topic, then the limits, the Decisions table and the
Measurements.

The numbers come from these machines:

- **The laptop**: an Intel i7-1360P with Iris Xe graphics, Windows 11, on
  AC power. The compilers are MinGW-w64 gcc 16.1 (msvcrt), MSVC 19.44
  (UCRT), and gcc 11.4 (glibc) under WSL2. "The lock" is the measurement
  lock that keeps timing runs on the laptop one at a time.
- **The Linux desktop**: an Intel i5-14500 with Debian 12 and gcc 12.2.

## Why a table header

Fixed trial lists and conditions files come from CSV, and need hard
bounds, typed columns, errors that name the row and column, and a number
syntax that the locale cannot change. The pack (rig_spec 5.2) has a
"Table" resource of typed binary columns. One in-memory form serves
both: the CSV parser writes the same block that the pack stores, and a
view reads either in place. ysp/trials.h takes its conditions from a
table (`desc.table`), and the pack tool reads and writes tables through
this header.

## The number parser

The syntax is stated in the manual: decimal digits, an optional point and
exponent, at most 19 significant digits, no `inf`, `nan`, hex, spaces or
separators. Three exact paths, the first that applies:

1. Clinger's fast path: the digits fit 2^53 and the power of ten is at
   most 22. One exact multiply or divide by an exact power of ten.
2. A two-word path for exponents of magnitude at most 27, where 5^|E| fits
   63 bits: a 128-bit product, or a 128-by-64-bit division for a quotient
   between 2^55 and 2^57, with the remainder as the sticky bit. The
   compiler's 128-bit type where it has one, else the same results from
   32-bit pieces (MSVC).
3. Big integers for the rest: M x 5^E rounded to 53 bits, or a restoring
   division of M x 2^s by 5^-E. Subnormals are rounded at their own bit.

The second path is there by measurement. With paths 1 and 3 only, a
column of pandas-style 17-digit numbers parsed at 17 MB/s, because every
such number needs path 3. With path 2 the same file parses at the rates
in [Cost](#cost).

Beyond the limits: a 20th significant digit is `YTB_NUM_DIGITS`
(trailing zeros after the point do not count); a value whose magnitude
rounds above the largest double, or a nonzero value that rounds to 0, is
`YTB_NUM_RANGE`. In a CSV both are errors that name the cell; the manual
says how to keep a code column as text.

## Opens, closes and negative reasons

The header follows the repository conventions (README.md, Conventions):

- **The parse and the view are opens.** They fill a handle and check what
  they read, so they take the open verb: `ytb_open_csv()`,
  `ytb_open_csv_file()` and `ytb_open_view()`. `ytb_close()` zeroes the
  handle. It releases nothing, because the block is in the caller's arena
  or in a pack, but every open has a close.
- **The number reasons are negative.** `YTB_NUM_SYNTAX`, `YTB_NUM_DIGITS`
  and `YTB_NUM_RANGE` are -1, -2 and -3, so `rc < 0` is a failure here as
  in every other header.

## 256 columns

- Problem: a trial row of the experiment definition
  ([experiment_format.md](experiment_format.md) 2.10, gap G10) has seven
  columns per recorded stimulus beside the session's, the response's and
  the template's, so a template with many recorded stimuli passes 64
  columns. ysp/trials.h's data writer keeps to this header's bound, so
  its files read back.
- Options: remove the bound (the parse's column state and the declared
  types into the arena, `types[]` a pointer); raise it.
- Decision: `YTB_MAX_COLUMNS` is 256. The block format stores the column
  count in 32 bits, so the bound changes no byte of a block, and a block
  of up to 64 columns has the same hash at either bound. What grows with
  the bound: `ytb_csv_desc.types[]` (1072 bytes at 64 columns, 4144 at
  256), the parse's stack (16 bytes a column, 1 to 4 KB) and ysp/trials.h's
  level pointers (8 bytes a column). Removing the bound would change the
  desc's API for every caller, and nothing asks for more than 256.

## The arena's fixed part

A small file's arena is mostly a fixed part: `trial_visuomotor`'s 34-byte,
8-row, 1-column conditions file needs 4560 bytes, and the program gives
it a static arena of 8 KB. The header's MEMORY AND COST states the parts.
From the parse's `need` sum (`ytb_open_csv()`, the line that sets
`tab->need`):

- Fixed, 4232 bytes: a field's scratch (`YTB_MAX_FIELD` + 8 = 4104),
  the 48-byte block header, the smallest hash table (16 slots of 4
  bytes) and 16 bytes of slack.
- Per cell, about 26 bytes: an 8-byte scan entry, a 16-byte level and a
  2-byte level number (the header's names are cells too).
- Per column 32 bytes, per row 8 to 16 (the hash table, 2 slots a row
  rounded up to a power of two, one column at a time), and the unquoted
  text twice (the scan's pool and the block's).

[Arena need](#arena-need) has the measured sizes.

## Limits and open items

- No big-endian host: parse and view refuse with a message. No supported
  platform is big-endian.
- No cost measured off x86-64. The tests run on an M2 Mac mini (arm64)
  and on CI's macOS.
- The hash finds corruption, not forgery; a pack from an untrusted source
  is checked for memory safety, not authenticity.
- No `n/a` or other missing-value tokens (BIDS writes `n/a`). The pack
  tool does not convert them either (docs/pack.md lists BIDS `n/a` cells
  as not built): write empty cells and set `allow_empty`.

## Decisions

| Option | Measured | Decision |
|---|---|---|
| A header of its own | Not measured | Yes. Two readers: ysp/trials.h and the pack tool. ysp/trials.h requires it, as ysp/gfx.h requires ysp/color.h |
| One block for CSV and pack | Not measured | Yes: position-independent, little-endian, 8-byte aligned sections, offsets not pointers. A pack entry is mapped and viewed with no copy; a parse result can be written to a pack unchanged |
| Every column categorical | Not measured | Yes: levels are the distinct values in order of first appearance; a cell stores a 16-bit level. Constraints, tallies and the rules text name any column; 2 bytes per cell |
| Numeric levels | Not measured | Equal values are one level; the level keeps its first text. "0.5" and "0.50" are one condition; data files show numbers as written |
| Type inference | Not measured | Declared types win; else INTEGER, NUMBER or STRING by the cells, and an out-of-range or too-long number still counts as a number. A typo in one cell is reported by row and column instead of turning the column into text |
| Number parser | Not measured | Own, correctly rounded, no locale. `strtod` follows LC_NUMERIC |
| File I/O | Not measured | Only with `YTB_STDIO`. Pure computation by default |
| Integers | Not measured | int32. Onsets in event files are numbers, not integers |
| The number parser without its two-word path (128-bit product or division for exponents up to 27) | Every 17-digit number took the big-integer path: 17 MB/s for a pandas-style column (an indicative run, not under the lock, machine not recorded). With the path, 170 MB/s (gcc 16.1) and 97 MB/s (MSVC 19.44), the laptop, under the lock, 2026-10-07 | Kept: the two-word path ([The number parser](#the-number-parser), [Cost](#cost)) |
| The view's hash by FNV-1a, and a `memchr` per text | 2.5 ms for the 2.1 MB strings block (an indicative run, not under the lock, machine not recorded); the kept form takes 0.21 to 0.26 ms (the laptop, under the lock, 2026-10-07) | Reversed: a four-lane multiply-xor hash and one UTF-8 pass over the pool ([Cost](#cost)) |
| The column bound | Not measured: a trial row with many recorded stimuli passes 64; 256 grows the desc by 3 KB (sizeof) and changes no block byte | 256 columns, not unbounded. No bound would move the declared types into the arena and change the desc for every caller ([256 columns](#256-columns)) |

## Measurements

### Numbers against strtod

The laptop, date not recorded. `tests/adapt/table_test.c` compares
`ytb_parse_number()` with `strtod()` in the C locale, bit for bit, after
checking the syntax independently: 84 fixed strings (halfway points
around 2^53, the subnormal and normal boundaries, the largest double and
its neighbours, the 19-digit limit, syntax errors) and a random corpus
built to hit the hard cases (exact halfway points (2a + 1) 2^k and their
neighbours, `%.13e` to `%.17e` round trips of random doubles and
subnormals, neighbours of the range ends, long zero runs).

| Run | Strings | Disagreements |
|---|---|---|
| gcc 16.1, MinGW (its strtod is mingw-w64's) | 10,000,084 | 0 |
| MSVC 19.44 (UCRT strtod) | 10,000,084 | 0 |
| Linux gcc 11.4 (glibc), sanitizers | 200,084 | 0 |
| Python binding against `float()` (CPython 3.14) | 5,000 | 0 |

After `setlocale(LC_ALL, "German")`, where `strtod` reads "0,5" as 0.5,
the parser still reads "0.5" as 0.5 and refuses "0,5". WSL2 had no
decimal-comma locale installed, so the locale check ran on Windows only.

### Cost

The laptop, under the lock, CPU load 16 % (gcc) and 0 % (MSVC) when the
lock was taken, 2026-10-07. `examples/trials/bench.c`, 21 rounds, MinGW gcc 16.1 -O2 and
MSVC 19.44 /O2. The inputs are 10,000 rows x 8 columns made from a fixed
seed: words of 3 to 12 letters (strings), `%.17g` doubles as pandas
writes them (numbers), and 30 % quoted fields with commas and line breaks
(quotes).

| Input | Bytes | gcc median ms (min to max) | gcc MB/s | MSVC median ms (min to max) | MSVC MB/s |
|---|---|---|---|---|---|
| strings | 680,867 | 3.77 (3.59 to 4.39) | 181 | 3.61 (3.41 to 4.16) | 188 |
| numbers | 1,511,152 | 8.89 (8.55 to 9.52) | 170 | 15.57 (15.34 to 17.39) | 97 |
| quotes | 1,097,264 | 5.49 (5.36 to 5.86) | 200 | 5.03 (4.78 to 5.65) | 218 |

| Block | Block bytes | Arena the parse needs | gcc view median ms (max) | MSVC view median ms (max) |
|---|---|---|---|---|
| strings | 2,116,104 | 3,577,304 | 0.261 (0.345) | 0.210 (0.291) |
| numbers | 2,951,456 | 5,237,864 | 0.379 (0.537) | 0.305 (0.492) |
| quotes | 2,439,328 | 4,219,496 | 0.293 (0.356) | 0.280 (0.454) |

The number column is where the compilers differ: 17 significant digits
with exponents up to 27 take the 128-bit path, which gcc does with
`__int128` and MSVC with 32-bit pieces. A conditions file of a few
hundred rows parses in well under a millisecond on either. The view is
the cost a pack pays at load: the hash, the UTF-8 check of the pool and
the structural checks, about 0.3 ms for 80,000 cells.

Two options were slower in indicative runs, not under the lock: the
number parser without its two-word path, which converted 17-digit
numbers twice (17 MB/s), and a view that hashed with FNV-1a and checked
every text with `memchr` (2.5 ms for the strings block). The Decisions
table has both.

### Arena need

The Linux desktop, gcc 12.2, 2026-11-06. `tab.need` with `arena` NULL,
then a parse at exactly `need` (passes) and at `need` - 1 (fails):

| Input | Bytes | `need` | Block |
|---|---|---|---|
| 1 row, 1 column | 4 | 4320 | 112 |
| 8 rows, 1 column (`trial_visuomotor`) | 34 | 4560 | 264 |
| 10 rows, 4 columns, 13 levels | 103 | 5720 | 1016 |
| 100 rows, 4 columns, 13 levels | 905 | 17576 | 1936 |
| 1000 rows, 8 columns, 13 levels | 17869 | 256424 | 18224 |
