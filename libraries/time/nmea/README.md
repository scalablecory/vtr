# nmea

Status: experimental (0.1.0).

Names: target `vtr::nmea`, include `<vtr/nmea/...>`, namespace `vtr::nmea`.

The GNSS receiver protocol: NMEA 0183 sentences and ST Teseo's proprietary `$PSTM...`
sentences as the Quectel LC99T (the GPSDO HAT's receiver) sends and accepts them. It turns
a UART byte stream into checked sentences, decodes the ones a timing receiver needs into
exact integer and decimal values, and writes sentences and receiver commands. On top of
that, the `receiver` object answers where it is and what time it is, each with how good
the answer is. It does no I/O, and is not a position solver or a receiver configuration
manager. [USAGE.md](USAGE.md) shows it in use.

- `receiver`: place and time from the bytes and the machine's clock, better with the
  receiver's pulse; says why there is none.
- Framer: sentences found in chunks split anywhere, checksum and length checked, garbage,
  overlong lines and interrupted sentences dropped and counted.
- Fields: address (talker and type, or proprietary manufacturer), empty fields kept.
- Exact values: decimals as units and scale, times with their fraction digits, latitude
  and longitude as degrees and decimal minutes; floating point only in `receiver.hpp` and
  `degrees.hpp`, which `nmea.hpp` does not include.
- Standard sentences: RMC, GGA, ZDA, GSA, GSV, GNS, GBS, VTG, GLL, GST, TXT, any talker.
- ST sentences: `$PSTMPPSDATA` (with the PPS quantization error), `$PSTMUTC`,
  `$PSTMPOSHOLD`, `$PSTMPPSOK` and `$PSTMPPSERROR`; any other `$P` sentence generically.
- Writer: any sentence with its checksum, and the `$PSTMPPS`, `$PSTMSETPAR`,
  `$PSTMSAVEPAR` and `$PSTMRESTOREPAR` commands.

```cpp
vtr::nmea::receiver gps({.released = {2026, 1, 1}});
if (gps.feed(bytes, now))                       // once for each second, for most receivers
  auto at = gps.position(now);                  // std::expected<place, no_answer>

vtr::nmea::basic_framer<256> f;                 // 82 for standard sentences only
auto r = f.feed(bytes);                         // {consumed, need_more | sentence | rejected}
auto fix = vtr::nmea::decode<vtr::nmea::rmc>(f.current()); // std::expected<rmc, decode_error>
auto p = vtr::nmea::parse(f.current());         // address, talker, type, fields
auto pps = vtr::nmea::decode_pstm_ppsdata(*p);
vtr::nmea::writer w(buffer);                    // std::span<char>
w.address("PVTRS").field(42u).field(decimal{-1234, 3});
auto line = w.finish();                         // "$PVTRS,42,-1.234*hh\r\n"
```

API: `vtr/nmea/receiver.hpp` has the object. `vtr/nmea/nmea.hpp` includes what is below
it: the framer (`basic_framer`, its counters), `decode<T>`, the fields and value parsers
(`parse`, `field_reader`, `parse_decimal` and the others; each returns an error, no value
for an empty field, or the value), the decoders (`decode_rmc` and the others; one given
another type returns `wrong_sentence`) and the writers (`writer`, `write_pstm_output` and
the other `$PSTM` commands). The `## Files` list says which header holds what; each
header's comments give the contracts.

Adding a proprietary decoder: a function of `const parsed&` that checks
`is_proprietary(p, "STM", "TYPE")` and reads `p.fields` with a `field_reader` in the
order a cited document gives (`proprietary.hpp` says how; `pstm.hpp` has four). As a
static function `from` of its struct, `decode<T>` finds it.

Examples: `examples/nmea_where.cpp` (positions from a serial port), `nmea_clock.cpp`,
`nmea_pulse.cpp` (the time to some microseconds), `nmea_sky.cpp` (a picture of the
satellites), `nmea_speed.cpp` (a decoder of one's own), `nmea_check.cpp` (why no position
arrives) and `nmea_write.cpp`.

Untrusted input: the receiver's byte stream, fuzzed by `nmea_stream_fuzz` and `nmea_receiver_fuzz`.
Footprint gate: `nmea_footprint`.

## Files

- `include/vtr/nmea/receiver.hpp`: `receiver`, its configuration and its answers (`place`,
  `moment`, `no_answer` and its text); `include/vtr/nmea/detail/receiver_impl.hpp` has
  its bodies.
- `include/vtr/nmea/decode.hpp`: `decode<T>`, a framed sentence as one kind in one step.
- `include/vtr/nmea/degrees.hpp`: a coordinate in degrees, as a `double`.
- `include/vtr/nmea/framer.hpp`: the framer, checksum, character classes, counters.
- `include/vtr/nmea/error.hpp`: `errc`, why a sentence could not be decoded, and its text,
  `describe`; `reject` and `write_error` have one beside them in the headers they are in.
- `include/vtr/nmea/fields.hpp`: address parsing, field views and readers, value types
  (`decimal`, `utc_time`, `short_date`, `civil_date`, `coordinate`) and their parsers.
- `include/vtr/nmea/sentences.hpp`: RMC, GGA, ZDA, GSA, GSV, GNS and GBS.
- `include/vtr/nmea/more_sentences.hpp`: VTG, GLL, GST and TXT.
- `include/vtr/nmea/proprietary.hpp`: the generic proprietary view and the extension
  point.
- `include/vtr/nmea/pstm.hpp`: ST's PSTM messages and commands as the LC99T documents them.
- `include/vtr/nmea/writer.hpp`: the sentence writer.
- `include/vtr/nmea/nmea.hpp`: all of the above but `receiver.hpp` and `degrees.hpp`.

## Ownership, cancellation, allocation

No allocation, no exceptions, no I/O, no coroutines. A framed `sentence` and everything
decoded from it (`parsed`, string views in decoded structs) borrow the framer's buffer
and are valid until the next `feed` or `reset`. The writer borrows the caller's buffer.

## Limits and frames

- `receiver`: 808 bytes on 64 bits, and a leap second table of 1 KiB in the constants.
- Framer: `Max - 2` bytes of buffer (80 for the standard framer, 254 for
  `basic_framer<256>`), a few bytes of state and ten 64-bit counters; `Max >= 8`. At
  115200 baud a 64-bit counter cannot wrap in the device's life, so counters are plain
  increments.
- Decimals: at most 18 digits and a scale of at most 18 (both checked: 19 digits is
  `out_of_range`). Times: at most 9 fraction digits. Plain integers: at most 9 digits
  (`parse_uint64`: 18).
- GSA holds 12 satellite IDs, GSV 4 entries per sentence (the formats' maxima).
- Frames: none.

### What is accepted

- **Line ends.** CR LF ends a sentence; LF alone or CR alone is accepted too and counted in
  `bare_terminators` (gpsd and minmea accept them). A CR at the end of one feed and an LF
  at the start of the next are one line end.
- **Length.** `Max` counts from the start delimiter through CR LF (82 is NMEA's limit); a
  sentence ended by LF alone gets the same limit on the characters before the line end.
  `$PSTMPPSDATA` is about 120 characters: frame the LC99T's output with
  `basic_framer<256>`.
- **Checksums.** Required by default (NMEA 0183 2.0 and later); either case of hex digit
  accepted; `framer_config::require_checksum = false` accepts sentences without one
  (counted in `unchecked`), but one that has a checksum is still checked.
- **Characters.** Inside a sentence only printable ASCII except `$ ! * \ ~`; '^' escapes are
  left as they are. A delimiter inside a sentence rejects it (`interrupted`) and starts
  the next; anything else invalid rejects it and the rest of the line is dropped.
- **Strict formats.** Latitude must have four integer digits and longitude five (a
  degrees-only "48.07" is refused, not misread); no '+', spaces or exponents in plain
  decimals; GSV SNR is an integer 0 to 99; time seconds up to 60 (a leap second).
- **Versions.** Fields added by NMEA 2.3 (RMC mode) and 4.10 (navigational status, GSA
  and GSV system and signal IDs, GBS IDs) are optional; fields beyond the last one known
  are ignored. An all-empty GSV satellite entry is padding and skipped.
- **Dates.** RMC's two-digit year stays two digits (`short_date`); `in_century_from(year)`
  places it. February 29 is accepted in any year divisible by four there, and
  `in_century_from` does not check it again: it can give 29 February 2100. ZDA and
  `$PSTMUTC` give full years checked against the calendar.
- **`$PSTMPPSDATA`.** Every field is optional (the receiver's behaviour before a fix is
  not documented). `ref_second` is kept as sent: receivers skip seconds (RefSec jumps by
  2 when a message is lost, Quectel forum thread 55938), so a consumer must not assume
  consecutive seconds, and nothing here does. The quantization error's sign convention and
  the pulse it applies to are not documented [PS 2.3.8].
- **`$PSTMUTC` time stamp.** The specification's example shows it counts the UTC clock
  reading in seconds from 1980-01-06 (no leap seconds added): 2022-06-25 04:02:42
  is 1340164962.
- **`$PSTMSETPAR`.** Its fields are not documented ("contact Quectel"); `write_pstm_output`
  writes exactly the enable and disable lines the specification shows for each message,
  and `write_pstm_setpar` writes fields as given.

## Known hazards

- **The century of RMC dates.** The decoder cannot know it; a composition that turns RMC
  dates into time itself must choose `in_century_from` from a known year (the firmware
  build date, ZDA or `$PSTMUTC`). `receiver` takes `released` for this, until 2079.
- **Week-number rollover and receiver dates in general** are the receiver's: a receiver
  that reports a date 1024 weeks off is decoded as sent. `receiver` corrects it.
- **A receiver that is wrong from the start.** One that is off by a second, or whose
  sentences come more than a second late, gives `receiver` a wrong time that it cannot
  see. Its figure does not cover that.

## Not supported

NMEA 4.x tag blocks (`\...\` before a sentence; rejected as bad characters), `^hh`
escapes (fields are kept raw), AIS payloads (framed only), query sentences and the other
standard types (GRS, HDT, DTM and so on; readable through `fields`), `$PSTMTG`,
`$PSTMTS`, `$PSTMTRAIM*`, `$PSTMCPU`, `$PSTMSBAS` and `$PSTMPPS` GET replies (laid out in
[PS] but read generically for now).

## Verification

- `nmea_test` (`tests/framer_test.cpp`, `fields_test.cpp`, `sentences_test.cpp`,
  `nmea_more_sentences_test.cpp`, `pstm_writer_test.cpp`): the framer, the parsers, every
  decoder and the writer, on published samples and a checklist of known traps.
- `nmea_receiver_test` (`tests/nmea_receiver_test.cpp`): `receiver`'s answers, and how
  often the truth was within them, in eight situations. `nmea_receiver_fuzz` feeds it any
  bytes.
- `nmea_stream_fuzz`: a stream framed, decoded and rebuilt through the writer and a
  second framer, which must give back the same body; the counters match the events.
- `nmea_gnu_test` and a case of `nmea_test`: with the compiler's extensions on and off, a
  field of `__int128`, `double`, `bool` or an enumeration is refused.
- The sample sources, the checklist with the test for each case, and per-test evidence:
  `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks

`nmea_bench`, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not
pinned), linux-clang (clang 20, optimized), under the measurement lock on a quiet machine
(1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5
nmea_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| frame one epoch (6 sentences, 374 bytes), per epoch | 1,252 |
| frame, parse and decode RMC | 589.2 |
| frame, parse and decode `$PSTMPPSDATA` | 1,072 |
| write a proprietary sentence with five fields | 194.7 |
