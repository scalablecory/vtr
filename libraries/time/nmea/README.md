# nmea

Status: experimental (0.1.0). Target `vtr::nmea`, include `<vtr/nmea/...>`, namespace
`vtr::nmea`.

The GNSS receiver protocol: NMEA 0183 sentences and ST Teseo's proprietary `$PSTM...`
sentences as the Quectel LC99T (the GPSDO HAT's receiver) sends and accepts them. It turns
a UART byte stream into checked sentences, decodes the ones a timing receiver needs into
exact integer and decimal values, and writes sentences and receiver commands. It does no
I/O, keeps no state between sentences, and is not a position solver or a receiver
configuration manager.

- Framer: sentences found in chunks split anywhere, checksum and length checked, garbage,
  overlong lines and interrupted sentences dropped and counted.
- Fields: address (talker and type, or proprietary manufacturer), empty fields kept.
- Exact values: decimals as units and scale, times with their fraction digits, latitude
  and longitude as degrees and decimal minutes; no floating point anywhere.
- Standard sentences: RMC, GGA, ZDA, GSA, GSV, GNS, GBS, any talker.
- ST sentences: `$PSTMPPSDATA` (with the PPS quantization error), `$PSTMUTC`,
  `$PSTMPOSHOLD`, `$PSTMPPSOK` and `$PSTMPPSERROR`; any other `$P` sentence generically.
- Writer: any sentence with its checksum, and the `$PSTMPPS`, `$PSTMSETPAR`,
  `$PSTMSAVEPAR` and `$PSTMRESTOREPAR` commands.

## API

```cpp
vtr::nmea::basic_framer<256> f;                 // 82 for standard sentences only
auto r = f.feed(bytes);                         // {consumed, need_more | sentence | rejected}
auto p = vtr::nmea::parse(f.current());         // address, talker, type, fields
auto rmc = vtr::nmea::decode_rmc(*p);           // std::expected<rmc, decode_error>
auto pps = vtr::nmea::decode_pstm_ppsdata(*p);
vtr::nmea::writer w(buffer);                    // std::span<char>
w.address("PVTRS").field(42u).field(decimal{-1234, 3});
auto line = w.finish();                         // "$PVTRS,42,-1.234*hh\r\n"
```

- `basic_framer<Max>::feed` consumes up to the end of one sentence or rejection and
  returns how much it used; `feed_all(bytes, callback)` loops. `counters()` holds
  accepted, unchecked and per-reason rejected sentences, garbage bytes and bare line
  ends. `reset()` drops a partial sentence (after a UART error).
- `parse(sentence)` splits the address; `fields_view` indexes fields, `field_cursor` and
  `field_reader` read them in order (the reader keeps the first error and its field).
- Value parsers: `parse_decimal`, `parse_scientific`, `parse_uint`, `parse_uint64`,
  `parse_int`, `parse_hex_digit`, `parse_char`, `parse_time`, `parse_short_date`,
  `parse_long_date`, `parse_coordinate`. Each returns an error, no value (empty field), or
  the value.
- Decoders: `decode_rmc`, `decode_gga`, `decode_zda`, `decode_gsa`, `decode_gsv`,
  `decode_gns`, `decode_gbs`, `decode_pstm_ppsdata`, `decode_pstm_utc`,
  `decode_pstm_poshold`, `decode_pstm_pps_reply`, `as_proprietary`. A decoder given
  another type returns `wrong_sentence`.
- Writers: `writer` (fields of text, integers, `decimal`, `utc_time`, `hex_field`,
  characters), `write_pstm_pps_set`, `write_pstm_pps_get`, `write_pstm_savepar`,
  `write_pstm_restorepar`, `write_pstm_setpar`, `write_pstm_output`.

Adding a proprietary decoder: a function of `const parsed&` that checks
`is_proprietary(p, "STM", "TYPE")` and reads `p.fields` with a `field_reader` in the
order a cited document gives (`proprietary.hpp` says how; `pstm.hpp` has three).

Example: `examples/nmea_example.cpp` (a UART stream in 7-byte reads, decoded, and a
sentence of the GPSDO's own written).

Untrusted input: the receiver's byte stream, fuzzed by `nmea_stream_fuzz`.
Footprint gate: `nmea_footprint`

## Files

- `include/vtr/nmea/framer.hpp`: the framer, checksum, character classes, counters.
- `include/vtr/nmea/fields.hpp`: address parsing, field views and readers, value types
  (`decimal`, `utc_time`, `short_date`, `civil_date`, `coordinate`) and their parsers.
- `include/vtr/nmea/sentences.hpp`: RMC, GGA, ZDA, GSA, GSV, GNS and GBS.
- `include/vtr/nmea/proprietary.hpp`: the generic proprietary view and the extension point.
- `include/vtr/nmea/pstm.hpp`: ST's PSTM messages and commands as the LC99T documents them.
- `include/vtr/nmea/writer.hpp`: the sentence writer.
- `include/vtr/nmea/nmea.hpp`: all of the above.

## Behaviour and choices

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
  places it. February 29 is accepted in any year divisible by four there. ZDA,
  `$PSTMUTC` and `in_century_from` give full years checked against the calendar.
- **`$PSTMPPSDATA`.** Every field is optional (the receiver's behaviour before a fix is
  not documented). `ref_second` is kept as sent: receivers skip seconds (RefSec jumps by
  2 when a message is lost, Quectel forum thread 55938), so a consumer must not assume
  consecutive seconds, and nothing here does. The quantization error's sign convention and
  the pulse it applies to are not documented [PS 2.3.8].
- **`$PSTMUTC` time stamp.** The specification's example shows it counts the UTC clock
  reading in seconds from 1980-01-06 (no leap seconds added): 2022-06-25 04:02:42 is
  1340164962.
- **`$PSTMSETPAR`.** Its fields are not documented ("contact Quectel"); `write_pstm_output`
  writes exactly the enable and disable lines the specification shows for each message,
  and `write_pstm_setpar` writes fields as given.

## Ownership, cancellation, allocation

No allocation, no exceptions, no I/O, no coroutines. A framed `sentence` and everything
decoded from it (`parsed`, string views in decoded structs) borrow the framer's buffer
and are valid until the next `feed` or `reset`. The writer borrows the caller's buffer.

## Limits and frames

- Framer: `Max - 2` bytes of buffer (80 for the standard framer, 254 for
  `basic_framer<256>`), a few bytes of state and ten 64-bit counters; `Max >= 8`. At
  115200 baud a 64-bit counter cannot wrap in the device's life, so counters are plain
  increments.
- Decimals: at most 18 digits and a scale of at most 18 (both checked: 19 digits is
  `out_of_range`). Times: at most 9 fraction digits. Plain integers: at most 9 digits
  (`parse_uint64`: 18).
- GSA holds 12 satellite IDs, GSV 4 entries per sentence (the formats' maxima).
- Frames: none.

## Known hazards

- **The century of RMC dates.** The decoder cannot know it; a composition that turns RMC
  dates into time must choose `in_century_from` from a known year (the firmware build
  date, ZDA or `$PSTMUTC`).
- **Week-number rollover and receiver dates in general** are the receiver's: a receiver
  that reports a date 1024 weeks off is decoded as sent.

## Not supported

NMEA 4.x tag blocks (`\...\` before a sentence; rejected as bad characters), `^hh`
escapes (fields are kept raw), AIS payloads (framed only), query sentences and the other
standard types (VTG, GLL, GST, TXT and so on; readable through `fields`), `$PSTMTG`,
`$PSTMTS`, `$PSTMTRAIM*`, `$PSTMCPU`, `$PSTMSBAS` and `$PSTMPPS` GET replies (laid out in
[PS] but read generically for now).

## Verification

Tests: `tests/framer_test.cpp`, `tests/fields_test.cpp`, `tests/sentences_test.cpp`,
`tests/pstm_writer_test.cpp` (`nmea_test`). Fuzz: `fuzz/stream_fuzz.cpp`
(`nmea_stream_fuzz`) frames a stream split at a data-derived point, runs every decoder on
each accepted sentence, and rebuilds each through the writer and a second framer, which
must give back the same body; the counters must match the events.

Sample sources (data only): the examples of the Quectel LC29T(AA)&LC99T(IA) GNSS Protocol
Specification V1.0 ([PS]: RMC, GGA, GSV, GSA, ZDA, every PSTM message and command, whose
command examples the writer reproduces byte for byte); Dale DePriest's NMEA reference
(gpsinformation.org: GGA, RMC, GSA, GSV); NovAtel OEM7 reference (ZDA, GNS); a published
GBS example; an AIVDM example. Constructed lines are marked in the tests.

External test evidence (ideas, not code): a survey of minmea's tests (checksum case, strict
and lax checksums, trailing characters after the checksum, text before '$', doubled '$',
non-ASCII bytes, malformed numbers like "12..45" and "-3. 33", rescaling rounding of
negatives, leap second 60, fraction digits, truncated dates and times, two-digit year
pivots, empty-field sentences, GSV padding and fewer than four satellites, negative ZDA
zones and GBS errors) and of gpsd's traps (LF-only lines, binary bytes between sentences,
NMEA 4.10 signal and system IDs, satellite counts above 12, the RMC century). Each has a
test here; the checklist with the test for each:

| Behaviour | Test |
|---|---|
| Lower-case checksum digits | framer: a lower-case checksum is accepted |
| Missing, short, long, non-hex checksum; trailing space | framer: a checksum not exactly two hex digits ... |
| Strict and lax checksum requirement | framer: a sentence without a checksum is rejected unless allowed |
| LF, CR, CR LF line ends; blank lines | framer: LF alone or CR alone ends a sentence, and is counted |
| Split anywhere, byte at a time | framer: the same sentences come out however the stream is split |
| 82-character limit at 82 and 83 | framer: the 82-character limit is exact, counting CR LF |
| Text before '$', binary between sentences | framer: bytes outside sentences are counted as garbage |
| Doubled '$', '$' inside a sentence | framer: a start delimiter inside a sentence interrupts it |
| Non-ASCII and control bytes | framer: control, non-ASCII and reserved characters ... |
| Malformed decimals, 18/19 digits | decimal: malformed numbers ...; decimal: 18 digits fit ... |
| Rounding of negatives | decimal: rescaling is exact upward and rounds half away ... |
| Leap second, fraction digits | time: a leap second is second 60; time: hhmmss with 0 to 9 ... |
| Two-digit year | date: ddmmyy, checked against the month, century left open |
| Empty-field RMC, mode and status | RMC: no fix, every optional field empty; RMC: status A with mode N ... |
| GSV with no entries, padding, signal ID | GSV: no satellite entries ...; GSV: the LC99T's pair ... |
| Negative ZDA zone | ZDA: a negative zone and an empty date |
| Negative GBS errors | GBS: negative error values |
| Satellites above 12 | GGA: the reference example ... and the LC99T's |

Mutations (`tools/mutate.py ... nmea_test`, 2026-12-12, all 25 killed): framer checksum
comparison removed; the '*hh' length check one short; `require_checksum` ignored; the LF
after a CR at a feed boundary not swallowed; a delimiter inside a sentence not
`interrupted`; '\\' allowed; garbage not counted; lower-case hex refused; `at_scale`
rounding half toward zero; second 60 refused; the pole and antimeridian bounds and the
coordinate digit counts unchecked; the 18-digit decimal limit raised to 19; nanodegrees
truncated; a negative exponent ignored; the GSV field-count check and its entry-without-ID
check removed; ZDA's month lengths unchecked; RMC west variation not negated; mode E taken
as a fix; ',' allowed in a writer field; the writer one byte over its buffer; decimal
fractions without leading zeros; `$PSTMUTC`'s enable in group 3; `$PSTMPPSDATA` accepted
with 26 fields.

## Benchmarks

Not yet measured on a quiet machine (the first numbers are below when taken).
