# timebase

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::timebase`, include `<vtr/timebase/...>`, namespace `vtr::timebase`.

Exact time representation for the GPSDO and its NTP and PTP servers: device time,
timescales, protocol formats and the maps between clock domains. Header-only; the
arithmetic is exact, and a conversion that cannot be rounds to nearest and says so.

- device time: TAI as Q64.64 seconds, with civil dates;
- UTC with leap seconds, and GPS, Galileo and BeiDou time;
- the fixed-point and wrapped pieces NTP and PTP formats are built from;
- maps between clock domains: counter extension, counts to TAI, rate maps and slews;
- a moment as a date, a time of day and a text, in UTC or at a fixed offset from it;
- four units for programs that deal with clocks, in which the direction of an error is
  always a word: `ahead(ms(40))`, `slow(per_million(20))`.

Conversions that cannot be exact round to nearest (ties away from zero) and say so in
the header comments; the error bounds are tested.

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/timebase_first.cpp` (a GPS week
and second to a UTC date, over a leap second), `timebase_wall.cpp` (a moment as text),
`timebase_counter.cpp` (a clock from a wrapping timer), `timebase_slew.cpp` (an offset
removed without a step), `timebase_trouble.cpp` (a truncated week, a stale leap table) and
`timebase_check.cpp` (tests at compile time and around each leap second).

`leap_table::add` refuses an announced leap second that is malformed or out of order; to
parse the message that announces one is another library's work.

Untrusted input: none (values, not bytes).
Footprint gate: `timebase_footprint`.

## Files

- `include/vtr/timebase/instant.hpp`: `instant` (TAI as signed Q64.64 seconds since
  1970-01-01, the PTP epoch; 2^-64 s resolution) and `duration`; civil dates
  (`days_from_civil`, `civil_from_days`).
- `include/vtr/timebase/timescale.hpp`: `leap_table` (built in through 2017-01-01,
  TAI - UTC = 37 s; later changes from GNSS or the IERS list with `add`, validated), UTC
  as POSIX seconds with a flag for 23:59:60, `to_utc` / `to_tai`, `pending_at` (a leap
  second at the end of the current UTC day: NTP's leap indicator, PTP's leap61/leap59);
  GPS, Galileo and BeiDou week and time of week; `time_error` and its text, `describe`.
- `include/vtr/timebase/fixed.hpp`: the generic pieces protocol formats are built from
  (the formats themselves belong to the protocol libraries): binary fixed point of any
  width (`to_binary_fixed<F>`: NTP's 32.32 and 16.16 are F = 32 and 16 of seconds since
  its epoch), decimal units with a binary remainder (`split_decimal`, `join_decimal`:
  PTP's nanoseconds plus 2^-16 ns correction), scaled counts (`to_scaled`: PTP's
  TimeInterval), and `unwrap` for truncated values about a pivot (NTP eras, GNSS week
  rollovers).
- `include/vtr/timebase/clock_map.hpp`: `counter_extender<Bits>` for wrapping hardware
  counters; `counter_map` (counts to TAI with a Q0.128 period, inverse for scheduling,
  period changes that keep time continuous: the NCO model); `rate_map` (TAI to TAI with a
  fractional frequency offset, composable and invertible); `slew` (removing an offset at
  a bounded rate, never stepping or going backwards).
- `include/vtr/timebase/text.hpp`: `civil` (the date and the time of day of a UTC time),
  `format` and `format_tai` (a moment as text, in the returned object), and `format` of an
  `offset` ("1.250 s behind").
- `include/vtr/timebase/units.hpp`: `fine_duration` (`s`, `ms`, `us`, `ns`, `ps`, or a
  `time::duration`), `offset` (`ahead`, `behind`), `parts` (`per_million`,
  `per_billion`) and `rate` (`fast`, `slow`); `required<T>`, a value that a
  configuration has to be given.

## Ownership, cancellation, allocation
Values only; no allocation. A `leap_table` is 1 KiB (64 entries).

## Limits and frames
- `instant` range +/- 2.9e11 years.
- `split_decimal` needs units_per_second * 2^sub_bits below 2^63 (1e9 * 2^16 fits);
  `unwrap` takes 1 to 62 bits.
- `counter_extender` is correct while consecutive readings differ by less than half a
  wrap (a 32-bit counter at 240 MHz: 8.9 s).
- `counter_map` period below 1 s per count (counters of 1 Hz and faster); its rounding
  error is 2^-128 s per count plus 2^-65 s per conversion.
- `leap_table` holds 64 changes.

## Known hazards
- **A stale leap table** gives UTC off by a second after an unannounced change. The table
  must be fed from GNSS UTC parameters (which announce changes months ahead) or the IERS
  list; nothing in it says how old it is.
- **`unwrap` needs a pivot within half a wrap** of the true value (68 years for 32-bit
  NTP seconds, 512 weeks for 10-bit GPS weeks): use a recent time (GNSS time, the
  build date), never a default of zero.
- **`counter_extender` goes back when it is not fed**: a reading more than half a wrap
  after the last one is taken for one before it, and nothing reports it.

## Not supported
UTC before 1972 (non-integer TAI - UTC); the rules of time zones (`civil` and `format` take
the minutes east of UTC that hold at the moment); reading a text; GLONASS time; the
PTP Announce `currentUtcOffset` logic and NTP packet handling (protocols are out of scope
here); smeared leap seconds (a `slew` can implement one).

## Verification
- `timebase_test` (`tests/timebase_test.cpp`): civil dates against glibc `timegm`; UTC
  round trips within 3 s of every leap second, a negative one too; the epochs and week
  rollovers of GPS, Galileo and BeiDou; `unwrap` at every width from 1 to 40 bits; binary
  and decimal fixed point with their ties and carries; counter extension through 100,000
  random steps; the counter map against exact rational arithmetic (within 2^-64 s), its
  inverse and its period changes; rate maps and slews.
- `timebase_units_test` (`tests/timebase_units_test.cpp`): each unit's scale and direction
  and what does not convert; texts against the C library's calendar over 20,000 moments
  and offsets, the inserted second in other zones, cut digits, the longest text, and
  an offset's direction and its limits.
- Mutations of both: `tests/mutations.json`.

## Benchmarks
`benchmarks/timebase_bench.cpp` (`timebase_bench`). 2026-12-09, Intel Core i7-4810MQ
(Haswell, 2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs,
not pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| counter_map apply (count to TAI) | 88.4 |
| counter_map inverse (TAI to count) | 249.5 |
| split into ns and 2^-16 ns (a PTP-style timestamp) | 147.9 |
| TAI to UTC to 32.32 binary fixed (an NTP-style timestamp) | 154.8 |

Divisions by a power of two are shifts since those times, which have no newer run. In
instructions per operation (`tools/perf/insn.py`, linux-clang, 2,000 iterations):

| Operation | By division | By shift |
|---|---|---|
| counter_map apply | 520.6 | 98.6 |
| counter_map inverse | 1,433.1 | 653.1 |
| split into ns and 2^-16 ns | 817.6 | 458.6 |
| TAI to UTC to 32.32 binary fixed | 939.6 | 701.6 |
