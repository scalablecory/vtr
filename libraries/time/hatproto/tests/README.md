# hatproto tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/time/hatproto/tests/mutations.json`),
killed by `hatproto_test` and `hatproto_words_test`. Swapping two slice-by-8 tables is not a mutant: it does
not compile, because the `static_assert` on the check value refuses it.

## hatproto_test

`tests/hatproto_test.cpp`:

- CRC-32C against the RFC 3720 B.4 vectors and the check value (and slice-by-8 against
  byte at a time at every length and alignment); the frame against a CRC from an
  independent bitwise implementation.
- The decoder fed whole, byte by byte, in random chunks with idle bytes and noise (20
  seeds, 40 frames each), every single-bit corruption of every byte of a frame (that
  frame alone dropped, under the right counter), payload lengths 0, 1024, 1025 and
  0xFFFF, other versions, a false sync before a real frame, and reset.
- Every payload type's round trip (encode, decode, encode gives the same bytes; every
  proper prefix and one extra byte refused) at count 0, 1 and the maximum, and every
  decoder rejection.
- `config` writing, decoding, applying (unknown keys skipped, all or nothing).
- The sentences against checksums from an independent implementation, rounding at exact
  halves, the 82-character bound reached exactly, the fraction's carry; `$PVTRC` round
  trips and refusals.

## hatproto_words_test

`tests/hatproto_words_test.cpp`: `frame_view::as` for the right kind, another one and a
record cut short; an epoch's figures in units; all four sentences written by the formatters
and read back among a receiver's; every 997th millionth of a cycle and thousandths of a
nanosecond at both ends of the range there and back; 26 lines that must be refused, each
broken in one way.

`good_to()` is counted in the firmware's twin (`gpsdo_hat_twin_test`): for four hours in
lock, what the board tells its host against the simulated truth.

## hatproto_frame_fuzz

`fuzz/frame_fuzz.cpp`: the decoder whole against chunked (same frames, same counters,
every byte accounted for) and every payload decoder canonical (decode then encode gives
the input).

## hatproto_command_fuzz

`fuzz/command_fuzz.cpp`: parse, format and parse again; the formatters' output always a
valid sentence of at most 82 characters.
