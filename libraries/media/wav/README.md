# wav

Status: experimental (0.1.0).

Names: target `vtr::wav`, include `<vtr/wav/...>`, namespace `vtr::wav`.

The RIFF/WAVE container: an incremental, checking reader of the chunks around the sound,
and a writer of the header. Portable, header-only and without allocation. It is not a
codec and does no I/O: `audio-sample` converts the samples, and the caller moves the
bytes. [USAGE.md](USAGE.md) shows it in use.

- PCM of 8, 16, 24 and 32 bits and IEEE float of 32 and 64, little-endian, in the classic
  `fmt ` chunk or WAVEFORMATEXTENSIBLE (valid bits equal to the container's, PCM or float
  GUID).
- Reading in pieces of any size, a stream or a whole file; unknown chunks skipped in
  bounded windows, before and after the sound.
- Every extent checked: RIFF and chunk sizes, padding, channels, rate, byte rate, block
  alignment, channel mask, a duplicate `fmt ` or `data`, whole frames.
- Files other programs write loosely are read: a float `fmt ` of 16 bytes, a missing
  `fact`. The writer emits the full forms: `fact` and an extended `fmt ` for float,
  extensible for more than two channels, PCM above 16 bits or a channel mask.

API: `vtr/wav/wav.hpp` (`description`, `validate`, `header_bytes`, `write_header`,
`reader`), which includes `vtr/wav/error.hpp` (`error` and its text, `describe`).

- Reading: `reader::window` and `feed` until `ready`; `info` and `data_bytes`; the caller
  reads exactly that payload; then, to check the rest of the file, `resume_after_data`
  and `feed` until `complete`, and `finish` at the end of the input. `feed` is what
  completes a reader, so call it once even when `window` is 0, as it is after the sound of
  a file that ends there.
- Writing: `write_header` takes the number of frames; the caller writes the payload, and
  one pad byte when its size is odd.

Examples: `examples/wav_chime.cpp` (a sound to a file), `examples/wav_record.cpp` (a
stream whose length is not known in advance), `examples/wav_meter.cpp` (a file read in
bounded memory), `examples/wav_picture.cpp` (the guide's picture).

Untrusted input: the file's header and chunks; fuzzed by `wav_fuzz`.
Footprint gate: `wav_footprint`.

## Ownership, cancellation, allocation

Synchronous; views are not retained after a call, and all storage is the caller's: a
`reader` is the only object, and holds one header or `fmt ` body (at most 40 bytes).
Nothing allocates or throws. Every call is bounded and leaves nothing in flight, so there
is nothing to cancel.

### Errors

Every failure is a value, since a file is a peer's input: `feed`, `finish`,
`resume_after_data`, `validate` and `write_header` return `error`. A reader's failure is
sticky: each later `feed` and `finish` returns it, except that `resume_after_data` before
`ready` refuses and changes nothing. `write_header` writes nothing when it refuses.

## Limits and frames

- Classic RIFF: 32-bit lengths, so a file under 4 GiB (`size_overflow` when writing).
- `window` asks for at most 40 bytes of a header and 4096 of a chunk being skipped.
- A frame of at most 65535 bytes, a byte rate that fits 32 bits.
- No coroutine frames.

## Known hazards

- **The payload is the caller's.** The reader checks the container, not whether the
  payload was there: read exactly `data_bytes` before `resume_after_data`, and check for
  bytes after the RIFF body yourself.
- **The writer needs the frame count first.** A stream of unknown length writes the
  header twice (`examples/wav_record.cpp`): its size depends on the format only.
- **An odd payload needs a pad byte**, which the caller writes. The header's sizes count
  it already.

## Not supported

Compressed formats, RIFX, RF64 and BW64, `wavl`, fewer valid bits than the container
holds, more than one `data` chunk, keeping or writing metadata, sample-rate conversion.

Two kinds of file that other programs accept are refused with `chunk_bounds`: one with
a length of 0xFFFFFFFF, which programs that write to a pipe leave, and one whose last
chunk is odd and whose RIFF length leaves out its pad byte.

## Verification

`wav_test` covers every header split and independently derived trailer combinations.
Mutations are in the spec of the composition that uses it
(`examples/contour-wav/mutations.json`); `tests/README.md` has the evidence per test.

## Benchmarks

`benchmarks/bench.cpp` (`wav_bench`). No numbers recorded yet: the first baseline needs a
quiet machine.
