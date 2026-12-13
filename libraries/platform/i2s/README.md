# i2s

Status: experimental (0.1.0). Decision 0088.

Names: target `vtr::i2s`, include `<vtr/i2s/...>`, namespace `vtr::i2s`.

I²S and TDM audio streams as an asynchronous interface: a controller opens one port with
its frame rate, channels, sample and slot width, frame format and clock role stated
explicitly. The port plays buffers of whole frames back to back and captures into
buffers, and tells the caller when the stream had a gap (an underrun played silence, an
overrun dropped frames). The in-flight operation owns the lease (`async-io` op slots).
The no-OS controllers (BCM2835 PCM, RP1 I²S) come with the phase 13f drivers and pass this
library's contract suite.

- `stream_config{frame_rate, channels, sample_bits, slot_bits, format, role}`: formats
  `i2s`, `left_justified`, `right_justified`, `dsp_a`, `dsp_b` (TDM with more than two
  channels); the port as clock `controller` or `target`.
- `port`: `write(lease)`, `read(lease, frames)`, `config()`, `frame_rate()` (what the
  divider reached), `stop()`.
- `completion{status, transferred, discontinuity, buffer}`.
- `sample_bytes`, `frame_bytes`, `slot_bits`, `check_config`, `check_write`,
  `check_read`, `load_sample`, `store_sample` (little-endian, sign-extended to the
  storage width).
- `transmitter`, `receiver`, `port` and `controller` concepts.
- `sim::controller<Depth>` with a far end (`sim::sink`, `sim::source`), virtual time and
  faults.
- `testing::run_case`: the contract suite and its `wire` far end.

Untrusted input: none (samples are data to the caller; nothing here parses them)
Footprint gate: `i2s_footprint`

## Files
- `include/vtr/i2s/i2s.hpp`: errors, the configuration, sample helpers, the checks, the
  completion, the concepts.
- `include/vtr/i2s/sim.hpp`: the simulated controller, its sink and source interfaces,
  options and counters.
- `include/vtr/i2s/testing/contract.hpp`: the contract suite.

## Streams
Writes queue in order and play back to back: a write that reaches the head while the
previous one is playing starts at the frame after its last. If the queue ran dry, the
frames in between were silence, and the next write completes with `discontinuity`. Reads
are the same for capture: frames that arrived with no read queued were dropped, and the
next read says so. A read appends `frames` frames after what the lease already held.
`stop()` stops the clocks; every pending operation completes with `stopped` (from
`poll()`, never inside `stop()`), and the next operation starts a fresh stream with no
discontinuity. Closing the port (destroying it) stops it.

`open` refuses a configuration that is not one (`invalid_argument`: no frame rate, I²S
or justified formats with other than two channels, a sample width outside 8 to 32 bits,
a slot narrower than its sample) and one the controller cannot run (`unsupported`: the
format, the target role, the rate), and a second open (`in_use`). A write that is empty
or not whole frames, and a read of no frames or into a lease without room, are refused at
once (`invalid_argument`), the lease back unchanged.

## Ownership, cancellation, allocation
Nothing is allocated; the controller holds a fixed `op_table` of `Depth` slots, and a full
table refuses at once with `no_buffer_space`. The lease belongs to the operation until its
completion returns it. A cancel of a queued operation completes it with nothing moved
and the operations around it continue in order; a cancel of the one on the wire stops it
at the next frame boundary and reports the bytes moved, and the next starts after it with
no gap. An abandoned operation (its task destroyed) is canceled as above and keeps its
slot and lease until that terminal completion.

## Limits and frames
`Depth` operations (default 8); up to 16 channels a frame in the simulator. In the
target role with no bit clock, an operation fails with `timeout` at
`options::bound` (100 ms) past its expected end: a missing clock never hangs a task. No
coroutine frames of its own.

## Known hazards
- **Latency is the queue.** What is queued plays before anything written later; a caller
  that needs low latency keeps the queue short (two buffers).

## Not supported
- Sample formats other than linear PCM in little-endian containers (no float, no
  compressed or DSD streams); per-channel masks; changing the configuration of an open
  port (close and reopen).
- Linux ALSA and the no-OS controllers: those are the phase 13f drivers (decision 0088).

## Verification
- `i2s_test`: the simulated controller passes the contract suite (open checks; play;
  back to back; underrun; capture; overrun; 24-bit samples in 32-bit slots; four-slot TDM;
  invalid requests; stop; cancel before and of a queued write; injected failures) with
  every format and with a narrow controller (I²S only, clock controller only). It also
  tests: the divided frame rate and frame timing; writes queued together never
  overlapping; gap counters; a cancel mid-buffer stopping at a frame with the next buffer
  following at once; closing the port with operations pending; an abandoned write
  canceled and its lease kept until it ends; a full queue; no clock in the target role;
  the sample helpers.
- Mutations (`tools/mutate.py`, 2026-12-13), each killed by `i2s_test`: gaps not
  reported; queued writes overlapping; stop not completing what is pending; a cancel
  playing the whole buffer; no timeout without a clock in the target role; partial
  frames accepted; no sign extension; I²S frames of other than two channels accepted.

## Benchmarks
See `i2s_bench`: the per-buffer cost of the machinery through the simulated controller,
and the sample helpers. First numbers: not yet taken on a quiet machine (load 30 to 35
from other sessions when the library landed, 2026-12-13).
