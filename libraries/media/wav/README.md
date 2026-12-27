# wav

Status: experimental (0.1.0). Decision 0247 items 4 to 6 and 27.

Names: target `vtr::wav`, include `<vtr/wav/...>`, namespace `vtr::wav`.

WAV files, at three levels: a sound to a file and back in one call; a sound block by
block, from and to wherever the program has its bytes; and the RIFF/WAVE container alone,
without the sound. Portable and header-only. It knows no compressed format, and `audio`
changes the sound between reading and writing. [USAGE.md](USAGE.md) shows it in use.

- PCM of 8, 16, 24 and 32 bits and IEEE float of 32 and 64, little-endian, in the classic
  `fmt ` chunk or WAVEFORMATEXTENSIBLE (valid bits equal to the container's, PCM or float
  GUID).
- A file takes the old one's place when it is whole; until then it lies beside it, under
  its name with `.part` at the end.
- A sound that is cut off is given as far as it goes, and then an error says so.
- No sample is refused: what is no number is silence, what is too loud is cut, and both
  are counted. 8 and 16 bits get dither, unless every sample fits the format as it is.
- Reading in pieces of any size; unknown chunks skipped in bounded windows, before and
  after the sound.
- Every extent checked: RIFF and chunk sizes, padding, channels, rate, byte rate, block
  alignment, channel mask, a duplicate `fmt ` or `data`, whole frames.
- Files that other programs write loosely are read: a float `fmt ` of 16 bytes, a missing
  `fact`, a length of 0xFFFFFFFF (the sound goes to the end of the bytes), a last pad byte
  that is missing. The writer emits the full forms: `fact` and an extended `fmt ` for
  float, extensible for more than two channels, PCM above 16 bits or a channel mask.

API, from the highest level to the lowest:

- `vtr/wav/file.hpp`: `load`, at another rate too (`load_options`), `save`, `open` (an
  `input_file`), `create` (an `output_file`), and `replaces`, whether a file that is saved
  takes the place of one that was read. It needs an operating system.
- `vtr/wav/bytes.hpp`: `from_bytes`, `to_bytes`.
- `vtr/wav/input.hpp`: `input` over a `source` of the program's, `bytes_source`.
- `vtr/wav/output.hpp`: `output` over a `sink` of the program's, `save_options`, `saved`,
  and the formats by short names (`pcm16`).
- `vtr/wav/problem.hpp`: `problem`, why something was not read or written, and its text,
  `describe`.
- `vtr/wav/wav.hpp`: `description`, `validate`, `header_bytes`, `write_header`, `reader`,
  and `vtr/wav/error.hpp`: `error`. A `reader` is given bytes by `window` and `feed` until
  `ready`; the caller reads the `data_bytes` of the payload itself; then
  `resume_after_data` and `feed` until `complete`, and `finish` at the end of the input.
  `feed` is what completes a reader, so call it once even when `window` is 0.

Examples: `examples/wav_chime.cpp` (a sound to a file), `examples/wav_fade.cpp` (a file
loaded, changed and saved under another name), `examples/wav_record.cpp` (a
stream whose length is not known in advance), `examples/wav_meter.cpp` (a file read in
bounded memory), `examples/wav_flash.cpp` (a sound without files),
`examples/wav_picture.cpp` (the guide's picture).

Untrusted input: the file's header, chunks and samples; fuzzed by `wav_fuzz`.
Footprint gate: `wav_footprint`.

## Files

- `include/vtr/wav/wav.hpp`: the container: `reader`, `write_header`.
- `include/vtr/wav/error.hpp`: `error`, what can be wrong with a container.
- `include/vtr/wav/problem.hpp`: `problem`, an `error`, a file's error or a sample's.
- `include/vtr/wav/input.hpp`: `input`, the sound of a file from any source.
- `include/vtr/wav/output.hpp`: `output`, a sound into any sink.
- `include/vtr/wav/bytes.hpp`: a whole file in memory.
- `include/vtr/wav/file.hpp`: files by name.
- `include/vtr/wav/detail/at_rate.hpp`: a loaded sound at the rate that was asked for.

## Ownership, cancellation, allocation

Synchronous; views are not retained after a call, and nothing is left in flight, so there
is nothing to cancel. `input` and `output` own the source and the sink they are given;
what those refer to (the bytes of a `bytes_source`) is the caller's. `input_file` and
`output_file` own the open file; an `output_file` that is destroyed before `finish` leaves
its `.part`, and a `save` that fails removes it.

- `wav.hpp`, `input.hpp` and `output.hpp` allocate nothing.
- `load` and `from_bytes` return a `std::vector`, which grows with what was read, not with
  what the header claims. `to_bytes` returns one, and the calls for files need a block and
  the buffers of a `std::fstream`.

### Errors

Every failure is a value, since a file is a peer's input. Only `std::bad_alloc` is thrown,
and what the program's own function throws in `each_block` and `save`.

- `save` without a result has left the file that was there as it was.
- An `input` that has failed, and an `output` whose sink has, return the same `problem`
  from each later call. A block that is refused for the 4 GiB fails that call alone.
- `write` panics for a block that ends inside a frame.
- A `reader`'s failure is sticky: each later `feed` and `finish` returns it, except that
  `resume_after_data` before `ready` refuses and changes nothing. `write_header` writes
  nothing when it refuses.

## Limits and frames

- Classic RIFF: 32-bit lengths, so a file under 4 GiB (`size_overflow` when writing).
- A frame of at most 65535 bytes, a byte rate that fits 32 bits. The rate is a whole
  number.
- `reader::window` asks for at most 40 bytes of a header and 4096 of a chunk being
  skipped; `input` takes 1024 bytes at a time from its source.
- `load` at another rate: 1 to 4,000,000 samples a second, and at most 256 times or a
  256th of the file's (`file_error::rate`). Only a program that asks for it links the
  filter, 60 KB.
- No coroutine frames.

## Known hazards

- **Saving over a song loses its title.** Text, pictures and markers of a file are skipped
  when it is read. `save` also makes a new file: the old one's permissions, and a link to
  it, are not kept.
- **A recording that was stopped is `.part`.** It is not removed, and the next `create` of
  the same name writes over it.
- **The payload is the caller's**, with `reader` alone. It checks the container, not
  whether the payload was there: read exactly `data_bytes` before `resume_after_data`, and
  check for bytes after the RIFF body yourself. `input` does all this.
- **The header needs the frame count first**, with `write_header` alone, and an odd
  payload a pad byte, which the header's sizes count already. `output` does both.

## Not supported

Compressed formats, RIFX, RF64 and BW64, `wavl`, fewer valid bits than the container
holds, more than one `data` chunk, keeping or writing metadata, another sample rate
while saving (`audio`'s `to_rate`), writing on at the end of a file that exists.

## Verification

- `wav_test`: every header split and independently derived trailer combinations.
- `wav_blocks_test`: every format through bytes and back, in blocks and pieces of any
  size; a file cut off at every byte; a sink that is full at every write; the 4 GiB;
  claims of a length that ask for no memory.
- `wav_file_test`: what is in the way has its name; the old file stays when anything
  fails, on a full disk too; a file is not written while it is read; a sound at another
  rate.
- `wav_fuzz` reads any bytes at each level, and compares a round trip.

The mutation spec is `tests/mutations.json`, with some of the container's in
`examples/contour-wav/mutations.json`; `tests/README.md` has the evidence per test.

## Benchmarks

`benchmarks/bench.cpp` (`wav_bench`). No numbers recorded yet: the first baseline needs a
quiet machine.
