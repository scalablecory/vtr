# nmea tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/time/nmea/tests/mutations.json`),
each killed by `nmea_test`, `nmea_gnu_test` or `nmea_receiver_test`.

## nmea_receiver_test

`tests/nmea_receiver_test.cpp`: each reason for no answer; what is in `within_metres` and
`good_to`; a week count that wrapped once and twice; a leap second that the table knows
and one that it does not; one wrong sentence, ten that agree, and ninety that do not; the
pulse, a missing one and a false one. The last two cases count how often the truth was
within the figure: six hours of a made-up receiver in each of eight situations (sentences
only, with the pulse, a machine's clock as wrong as it may be, silence, a wrong time for a
while, leap seconds unknown), 100% in each run; and 2000 places at each of three HDOPs,
over 95%.

`nmea_receiver_fuzz` (`fuzz/receiver_fuzz.cpp`) gives sentences right checksums, moves the
clock and sends pulses between them; every answer is a place on the earth and a figure
that is finite and above zero.

## nmea_test

`tests/framer_test.cpp`, `tests/fields_test.cpp`, `tests/sentences_test.cpp`,
`tests/nmea_more_sentences_test.cpp` and `tests/pstm_writer_test.cpp`.

Sample sources (data only): the examples of the Quectel LC29T(AA)&LC99T(IA) GNSS Protocol
Specification V1.0 ([PS]: RMC, GGA, GSV, GSA, ZDA, every PSTM message and command, whose
command examples the writer reproduces byte for byte); Dale DePriest's NMEA reference
(gpsinformation.org: GGA, RMC, GSA, GSV); NovAtel OEM7 reference (ZDA, GNS); a published
GBS example; an AIVDM example. Constructed lines are marked in the tests.

External test evidence (ideas, not code): a survey of minmea's tests (checksum case,
strict and lax checksums, trailing characters after the checksum, text before '$',
doubled '$', non-ASCII bytes, malformed numbers like "12..45" and "-3. 33", rescaling
rounding of negatives, leap second 60, fraction digits, truncated dates and times,
two-digit year pivots, empty-field sentences, GSV padding and fewer than four satellites,
negative ZDA zones and GBS errors) and of gpsd's traps (LF-only lines, binary bytes
between sentences, NMEA 4.10 signal and system IDs, satellite counts above 12, the RMC
century). Each has a test here; the checklist with the test for each:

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

## nmea_stream_fuzz

`fuzz/stream_fuzz.cpp` frames a stream split at a data-derived point, runs every decoder
on each accepted sentence, and rebuilds each through the writer and a second framer,
which must give back the same body; the counters must match the events.
