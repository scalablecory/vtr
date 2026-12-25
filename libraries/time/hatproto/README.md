# hatproto

Status: experimental (0.1.0). The protocol is `design/hardware/gpsdo-hat-protocol.md`.

Names: target `vtr::hatproto`, include `<vtr/hatproto/...>`, namespace `vtr::hatproto`.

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
  with the NMEA checksum; `text_reader` reads all four back from the serial line.
- Values in units beside the wire's integers: `epoch::good_to()`, `gnss_pulse()`,
  `time()`.

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/hatproto_read.cpp` (a second's
record from an SPI transfer), `hatproto_watch.cpp` and `hatproto_say.cpp` (programs for
the Pi: what the serial line says, and a command for it), `hatproto_command.cpp` (a
`$PVTRC` line, both ends) and `hatproto_noise.cpp` (ten thousand frames over a link that
damages bytes).

Untrusted input: frames from the SPI link (`hatproto_frame_fuzz`), `$PVTRC` lines (`hatproto_command_fuzz`) and the UART as the Pi hears it (`hatproto_text_fuzz`).
Footprint gate: `hatproto_footprint`.

API: `vtr/hatproto/frame.hpp` (`encode_frame`, `seal_frame`, `frame_decoder`,
`frame_view::as`), `vtr/hatproto/payloads.hpp` (each payload type's `encode`, `decode` and
`check`), `vtr/hatproto/config.hpp` (`config_frame`, `config_writer`, `config_values`,
`apply`), `vtr/hatproto/text.hpp` (`format_sentence`, `format_command`, `parse_command`),
`vtr/hatproto/text_reader.hpp` (`text_reader`), `vtr/hatproto/crc32c.hpp`; errors are
`hatproto::error` (`vtr/hatproto/error.hpp`) in `std::expected`. Each header's comments
give the contracts.

## Files
- `include/vtr/hatproto/crc32c.hpp`: CRC-32C, slice-by-8 and byte at a time.
- `include/vtr/hatproto/error.hpp`: the error codes and result types.
- `include/vtr/hatproto/frame.hpp`: frame constants and types, the encoder, the decoder.
- `include/vtr/hatproto/payloads.hpp`: units, the payload structures and their codecs,
  whose bodies are in `include/vtr/hatproto/detail/payloads_impl.hpp`.
- `include/vtr/hatproto/config.hpp`: the `config` frame, its writer and the known keys.
- `include/vtr/hatproto/text.hpp`: the `$PVTR` sentences and the `$PVTRC` parser.
- `include/vtr/hatproto/text_reader.hpp`: `text_reader`, for the Pi's side of the UART.
- `include/vtr/hatproto/detail/cursor.hpp`: bounded little-endian readers and writers.

## Ownership, cancellation, allocation
No allocation, exceptions or I/O; every function is `noexcept`. Encoders write into a
caller buffer and refuse one that is too small (`no_room`) without writing past it.
`frame_view::payload`, `fw_chunk::data` after `decode`, `config_entry::value` and
`command`'s views borrow the decoder's buffer, the payload or the line: valid until the
next `next()` or `reset()`, or as long as the input. What `text_reader::as()` points to
lives in the reader until the next line begins.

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
- `text_reader` takes a Pi clock's count of up to 18 digits.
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
- Parsing the receiver's NMEA (`nmea` does; the sentences pass by `text_reader`).
- `$PVTRC` without a checksum (`examples/hatproto_say.cpp` appends it).
- The meaning of `$PVTRC` commands: the parser returns the name and arguments; the
  command set is in the protocol document.

## Verification
- `hatproto_test`: CRC-32C against the RFC 3720 vectors and an independent
  implementation; the decoder whole, byte by byte, in random chunks with noise, under
  every single-bit corruption, at the length limits and with other versions; every
  payload type's round trip and every rejection; `config` writing, decoding and
  applying; the sentences and `$PVTRC` round trips and refusals.
- `hatproto_words_test`: a record asked for by its kind, the units, and the serial line
  read back: every value, and each way in which a line can be wrong.
- `hatproto_frame_fuzz`: the decoder whole against chunked, and every payload decoder
  canonical; `hatproto_command_fuzz`: parse, format and parse again; `hatproto_text_fuzz`:
  a line that is taken is, written again, the same line.
- Per-test evidence: `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks

2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), under the measurement lock on a quiet machine (1-minute load
0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5 hatproto_bench`, fastest
median of five:

| Benchmark | ns/op |
|---|---|
| crc32c slice-by-8, 1024 bytes | 731.0 |
| crc32c byte at a time, 1024 bytes | 2,960 |
| decode 16 frames of 347 bytes with idle between | 4,701 (294 a frame) |
| decode 16 frames of 1024 bytes with idle between | 12,876 (805 a frame) |
| encode an epoch frame (4 members) | 182.8 |
| decode an epoch payload (4 members) | 28.8 |

The frame decoder costs about the CRC plus one copy: about 1 ns a byte here, far
below the 10 MHz SPI link's 800 ns a byte.
