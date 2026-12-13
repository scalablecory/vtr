# hatproto

Status: experimental (0.1.0). Item L2 of `plan/adhoc/gpsdo-hat.md`; the protocol is
`design/hardware/gpsdo-hat-protocol.md`.

The host protocol of the GPSDO HAT, between its RP2350 and a Raspberry Pi: the binary
frames of the SPI link and the `$PVTR` text sentences of the UART. Both ends use it (the
HAT encodes records and decodes requests, the Pi tool the reverse). It is a sans-I/O
codec: it does no I/O, owns no link, and keeps no protocol state beyond a partial
frame; it does not parse the receiver's NMEA.

- CRC-32C (iSCSI's), slice-by-8 over tables built at compile time.
- Frame encoder into a caller buffer, and an incremental decoder for SPI transactions of
  any size: idle bytes, noise, frames split across transactions; resynchronizes on the
  sync bytes and counts each kind of drop.
- Payload encoders and decoders for every frame type, each validating every count against
  the remaining length and every field against its range.
- `config` frames as key, length, value lists; unknown keys are skipped.
- `$PVTRT`, `$PVTRS`, `$PVTRX` formatters and the `$PVTRC` command formatter and parser,
  with the NMEA checksum.

Example: `examples/round_trip.cpp`.

Untrusted input: frames from the SPI link (`hatproto_frame_fuzz`, the frame decoder and
every payload decoder) and `$PVTRC` lines from the UART (`hatproto_command_fuzz`).
Footprint gate: `hatproto_footprint`

## API
- `crc32c(bytes)`, `crc32c_update(state, bytes)`, `crc32c_final(state)`.
- `encode_frame(out, type, seq, payload)`, `seal_frame(out, type, seq, n)` (payload
  already at `out[8..]`), and `encode_frame(out, seq, message)` for any payload type.
- `frame_decoder::next(in)`: consumes from the front of `in` and returns the next frame
  (`frame_view`: type, sequence number, payload view valid until the next call);
  `counters()` (`frames`, `noise_bytes`, `bad_version`, `bad_length`, `bad_crc`),
  `buffered()`, `reset()`.
- Payload types `hello`, `epoch`, `cross`, `stability_request`, `stability_table`,
  `receiver`, `fw_begin`, `fw_chunk`, `fw_commit`, `fw_status_request`, `fw_status`,
  `gnss_bridge`, `ack`, `error_reply`, each with `encode(out, t)`, `decode(in, t)` and
  its `type`; `check(t)` validates one before encoding.
- `config_frame` (`decode`, `op()`, `count()`, `entries().next(e)`), `config_writer`
  (`add`, `add_key`, `finish`), `config_values` with `apply(frame, values)` and
  `write(writer, values)`.
- `format_sentence(out, pvtrt|pvtrs|pvtrx)`, `format_command(out, name, args)`,
  `parse_command(line)`.
- Errors are `hatproto::error` in `std::expected`: `no_room`, `too_long`, `truncated`,
  `trailing`, `bad_count`, `bad_value`, `bad_syntax`, `bad_checksum`.

## Files
- `include/vtr/hatproto/crc32c.hpp`: CRC-32C, slice-by-8 and byte at a time.
- `include/vtr/hatproto/error.hpp`: the error codes and result types.
- `include/vtr/hatproto/frame.hpp`: frame constants and types, the encoder, the decoder.
- `include/vtr/hatproto/payloads.hpp`: units, the payload structures and their codecs.
- `include/vtr/hatproto/config.hpp`: the `config` frame, its writer and the known keys.
- `include/vtr/hatproto/text.hpp`: the `$PVTR` sentences and the `$PVTRC` parser.
- `include/vtr/hatproto/detail/cursor.hpp`: bounded little-endian readers and writers.

## Ownership, cancellation, allocation
No allocation, exceptions or I/O; every function is `noexcept`. Encoders write into a
caller buffer and refuse one that is too small (`no_room`) without writing past it.
`frame_view::payload`, `fw_chunk::data` after `decode`, `config_entry::value` and
`command`'s views borrow the decoder's buffer, the payload or the line: valid until the
next `next()` or `reset()`, or as long as the input.

## Limits and frames
- A frame's payload is at most 1024 bytes (`max_payload`), a frame at most 1036
  (`max_frame`); the decoder holds one frame's worth (`sizeof(frame_decoder)` is about
  1.1 KiB) and nothing else.
- Lists: 8 ensemble members, 8 markers, 31 stability points, 48 characters of receiver
  firmware version, 255 config entries of up to 255 bytes, 1018 bytes of firmware per
  chunk; 8 `$PVTRC` arguments and a 16-character name; 82 characters a sentence.
- The CRC tables are 8 KiB of read-only data.
- Decoder work: each call does work in proportion to the bytes it consumes, plus at most
  one buffer's rescan (1036 bytes) per refused candidate; every refused candidate
  removes at least one byte, so a call always ends.
- No coroutines.

## Known hazards
- **A false sync holds frames behind it.** Noise that looks like a header with a long
  length makes the decoder wait for that many bytes (at most 1036) before the CRC
  refuses it and the frames behind it are found. On the SPI link, the Pi keeps clocking
  (idle bytes) while the attention line stays raised; the HAT's own decoder gets the
  Pi's frames, which follow each other closely. Counted in `bad_crc` when it resolves.
- **The text range is narrower than the binary one.** Nanosecond fields of the `$PVTR`
  sentences are empty from 10^7 ns (10 ms) on, so a warm-up offset of a second is not
  in the text; the binary `epoch` frame carries it.

## Not supported
- Hardware CRC instructions (SSE 4.2 `crc32`, ARMv8 CRC32C); the table version is used
  everywhere.
- Parsing the `$PVTRT`, `$PVTRS` and `$PVTRX` sentences (the Pi reads the binary link);
  parsing the receiver's NMEA (another library).
- `$PVTRC` without a checksum (a terminal user needs a tool to append it).
- The meaning of `$PVTRC` commands: the parser returns the name and arguments; the
  command set is in the protocol document.

## Verification
`tests/hatproto_test.cpp`: CRC-32C against the RFC 3720 B.4 vectors and the check value
(and slice-by-8 against byte at a time at every length and alignment); the frame against
a CRC from an independent bitwise implementation; the decoder fed whole, byte by byte, in
random chunks with idle bytes and noise (20 seeds, 40 frames each), every single-bit
corruption of every byte of a frame (that frame alone dropped, under the right counter),
payload lengths 0, 1024, 1025 and 0xFFFF, other versions, a false sync before a real
frame, and reset; every payload type's round trip (encode, decode, encode gives the same
bytes; every proper prefix and one extra byte refused) at count 0, 1 and the maximum,
and every decoder rejection; `config` writing, decoding, applying (unknown keys skipped,
all or nothing); the sentences against checksums from an independent implementation,
rounding at exact halves, the 82-character bound reached exactly, the fraction's carry;
`$PVTRC` round trips and refusals. `fuzz/frame_fuzz.cpp` (`hatproto_frame_fuzz`): the
decoder whole against chunked (same frames, same counters, every byte accounted for) and
every payload decoder canonical (decode then encode gives the input).
`fuzz/command_fuzz.cpp` (`hatproto_command_fuzz`): parse, format and parse again; the
formatters' output always a valid sentence of at most 82 characters.

Mutations (`tools/mutate.py` on `hatproto_test`, each killed): the decoder's CRC check
removed; its length bound raised to 1025; `seal_frame`'s bound raised to 1025; the
rescan after a bad CRC replaced by skipping the whole candidate; `bad_version` not
counted; the payload count checked against its maximum only, and against the remaining
length only; `config` decode without the entry-header and value bounds; `apply`
ignoring a known key of the wrong size; the `$PVTRC` checksum not compared; the text ns
range at `>` instead of `>=`. Swapping two slice-by-8 tables does not compile: the
`static_assert` on the check value refuses it.

## Benchmarks

2026-12-12, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), median of 5 runs, one binary run. The machine was not quiet:
load average 12.1 (1 min), 22.0 (5 min) with other sessions' builds running, so
`tools/bench/collect.py` refused the machine lock and the binary was run directly; take
the numbers as upper bounds. Reproduce with `tools/bench/collect.py hatproto_bench`.

| Benchmark | ns/op |
|---|---|
| crc32c slice-by-8, 1024 bytes | 1020 |
| crc32c byte at a time, 1024 bytes | 3719 |
| decode 16 frames of 347 bytes with idle between | 6107 (382 a frame) |
| decode 16 frames of 1024 bytes with idle between | 17005 (1063 a frame) |
| encode an epoch frame (4 members) | 280 |
| decode an epoch payload (4 members) | 67 |

The frame decoder costs about the CRC plus one copy: about 1 ns a byte here, far
below the 10 MHz SPI link's 800 ns a byte.
