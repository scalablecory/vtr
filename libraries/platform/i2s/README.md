# i2s

Status: experimental (0.1.0). Decisions 0088, 0274, 0278.

Names: target `vtr::i2s`, include `<vtr/i2s/...>`, namespace `vtr::i2s`.

I²S and TDM audio streams as an asynchronous interface: a controller opens one port with
its frame rate, channels, sample and slot width, frame format and clock role stated
explicitly. The port plays buffers of whole frames back to back and captures into buffers,
and tells the caller when the stream had a gap (an underrun played silence, an overrun
dropped frames). The in-flight operation owns the lease (`async-io` op slots). The
controllers are in `hal/` (`hal/bcm2835`'s PCM block, `hal/designware`, RP1's among them,
and `hal/rp2350`'s, which only plays) and pass this library's contract suite on their
register models. [USAGE.md](USAGE.md) shows it in use.

- `play(port, memory, fill)`, `record(port, memory, look)`: sound as a function that fills
  or looks at frames of two numbers, until something ends it; `bytes_for(length, config)`.
- `stream_config{frame_rate, channels, sample_bits, slot_bits, format, role}`: formats
  `i2s`, `left_justified`, `right_justified`, `dsp_a`, `dsp_b` (TDM with more than two
  channels); the port as clock `controller` or `target`.
- `port`: `write(lease)`, `read(lease, frames)`, `config()`, `frame_rate()` (what the
  divider reached), `stop()`.
- `completion{status, transferred, discontinuity, buffer}`.
- `sample_bytes`, `frame_bytes`, `slot_bits`, `check_config`, `check_write`,
  `check_read`, `load_sample`, `store_sample` (little-endian, sign-extended to the
  storage width).
- `transmitter`, `receiver`, `output`, `input`, `port` and `controller` concepts. `play`
  takes any `output`, and `record` any `input`: a port may have one direction only.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::controller<Depth>` with a far end (`sim::sink`, `sim::source`), virtual time and
  faults.
- `testing::run_case`: the contract suite and its `wire` far end.

Untrusted input: none (samples are data to the caller; nothing here parses them).
Footprint gate: `i2s_footprint`.

## Files
- `include/vtr/i2s/i2s.hpp`: errors, the configuration, sample helpers, the checks, the
  completion, the concepts.
- `include/vtr/i2s/stream.hpp`: `play`, `record`, their blocks of frames, `bytes_for`.
- `include/vtr/i2s/sim.hpp`: the simulated controller, its sink and source interfaces,
  options and counters.
- `include/vtr/i2s/testing/contract.hpp`: the contract suite.

### Streams
How writes play back to back, how a gap is reported (`discontinuity`), what `stop()`
does and the cancellation rules are in the comment at the top of `vtr/i2s/i2s.hpp`. Beyond
it: a read appends `frames` frames after what the lease already held; the operations
`stop()` ends complete from `poll()`, never inside `stop()`; closing the port (destroying
it) stops it.

`open` refuses a configuration that is not one (`invalid_argument`: no frame rate, I²S
or justified formats with other than two channels, a sample width outside 8 to 32 bits,
a slot narrower than its sample) and one the controller cannot run (`unsupported`: the
format, the target role, the rate), and a second open (`in_use`). A write that is empty
or not whole frames, and a read of no frames or into a lease without room, are refused at
once (`invalid_argument`), the lease back unchanged.

## Ownership, cancellation, allocation
Only `play` and `record` allocate, their coroutine frames; the memory for the sound is the
program's. The controller holds a fixed `op_table` of `Depth` slots, and a full table
refuses at once with `no_buffer_space`. The lease belongs to the operation until its
completion returns it. A cancel of a queued operation completes it with nothing moved and
the operations around it continue in order; a cancel of the one on the wire stops it at
the next frame boundary and reports the bytes moved, and the next starts after it with no
gap. An abandoned operation (its task destroyed) is canceled as above and keeps its slot
and lease until that terminal completion.

### Errors
Outcomes and failures are values: a completion's `status`, and what `play` and `record`
return. These two throw what the program's function throws, once the port is stopped, and
`out_of_space` (`no_space`) without memory for their frames, before anything is played.

## Limits and frames
`Depth` operations (default 8); up to 16 channels a frame in the simulator. In the
target role with no bit clock, an operation fails with `timeout` at
`options::bound` (100 ms) past its expected end: a missing clock never hangs a task. A
`write` or `read` has no coroutine frame of its own. `play` and `record` have five each,
made once at the start: about 600 bytes on a Cortex-M33 and at most 1.3 KB on a 64-bit
computer (`tests/frames.json` has their budgets).

## Known hazards
- **Latency is the queue.** What is queued plays before anything written later; a caller
  that needs low latency keeps the queue short (two buffers). With `play` it is the whole
  of its memory.
- **A function of `play` or `record` holds up a controller without DMA.** Its `poll()`
  cannot run meanwhile, and the driver's own limit counts, not half of the memory: 0.98 ms
  on a Raspberry Pi 3 with 16 bits. A longer call is a gap each time, and is told as one.

## Not supported
- Sample formats other than linear PCM in little-endian containers (no float, no
  compressed or DSD streams); per-channel masks; changing the configuration of an open
  port (close and reopen).
- `play` and `record` for a port whose channels are not two (`unsupported`): `write` and
  `read` serve it.
- Linux's own sound devices (ALSA): the controllers are for programs without an operating
  system.

## Verification
- `i2s_test`: the simulated controller passes the contract suite (open checks; play;
  back to back; underrun; capture; overrun; 24-bit samples in 32-bit slots; four-slot TDM;
  invalid requests; stop; cancel before and of a queued write; injected failures) with
  every format and with a narrow controller. It also tests frame timing, writes queued
  together, gap counters, a cancel mid-buffer, closing with operations pending, an
  abandoned write, a full queue, no clock in the target role and the sample helpers.
- `i2s_stream_test`: `play` and `record` over it: each frame once and in order in every
  width, gaps, silence, a second loop over a block, what is refused, and each end: a
  failure, a stop and a throw from the first call on, and both on one port, begun again or
  destroyed; `i2s_stream_frames` holds their frames to `tests/frames.json`.
- `i2s_pico2_test` (6 cases): the guide's tone and its timer for tea on the simulated Pico
  2, heard at the amplifier's pins: the tone's 440 Hz and its level, the lamp and the
  presses, a double one too, a bell that rings again after its sound failed, and that
  never jumps and never passes 18 dB below full scale.
- The mutation specs, killed by these tests, are in `tests/mutations.json`.
- The examples of the usage guide run as tests, but for `examples/i2s_pi.cpp`, which is
  only compiled.

## Benchmarks
See `i2s_bench`: the per-buffer cost of the machinery through the simulated controller,
and the sample helpers. First numbers: not yet taken on a quiet machine (load 30 to 35
from other sessions when the library landed, 2026-12-13).
