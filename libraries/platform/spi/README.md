# spi

Status: experimental (0.1.0). Decision 0088.

Names: target `vtr::spi`, include `<vtr/spi/...>`, namespace `vtr::spi`.

SPI as an asynchronous, transaction-level interface: a controller binds a device to a
chip select with everything that varies between devices stated explicitly, and a
transaction moves one lease through up to four segments with the chip select held
between them. The in-flight operation owns the lease (`async-io` op slots). The no-OS
controllers come with the phase 13f drivers and pass this library's contract suite: BCM
SPI0 and the AUX SPIs (`hal/bcm2835`, `spi0.hpp` and `aux_spi.hpp`, decision 0094) do,
over their register models; RP1's DesignWare SPI is to come. The synchronous `serial-bus` library stays the
profile for drivers that block on a bus (decision 0036).

- `device_config`: chip select, `mode` (CPOL/CPHA), `bit_order`, word size (4 to 32
  bits, stored in 1, 2 or 4 little-endian bytes), full or half `duplex`, chip-select
  polarity, maximum clock, the fill word sent while reading, chip-select setup, hold and
  idle times.
- `message`: `write`, `read` and `exchange` segments over one lease
  (`write_read(cmd, n)` for a command and its reply).
- `completion{status, transferred, buffer}`: the bytes moved, all of them on success.
- `device` and `controller` concepts; `check_config` and `check`, the request checks
  every controller makes; `load_word`, `store_word`.
- `sim::controller<ChipSelects, Depth>` with targets, virtual time and faults.
- `testing::run_case`: the contract suite.

Untrusted input: none (the bytes a device returns are data to the caller; nothing here
parses them)
Footprint gate: `spi_footprint`

## Files
- `include/vtr/spi/spi.hpp`: errors, the configuration enums and `device_config`,
  segments, `message`, `completion`, the checks, word helpers, the concepts.
- `include/vtr/spi/sim.hpp`: the simulated controller, the `sim::target` a test device
  implements, its options and faults.
- `include/vtr/spi/testing/contract.hpp`: the contract suite and its `recorder` target.

## Transactions
A transaction asserts the chip select, waits `cs_setup_ns`, moves every segment's words,
waits `cs_hold_ns` and releases it; the same chip select stays released at least
`cs_idle_ns` before its next transaction (another chip select does not wait). Write
segments keep their bytes; read segments are overwritten with what was clocked in while
`fill` went out; exchange segments do both. A half-duplex device has no exchange. With
`bit_order::lsb_first` each word goes out least significant bit first; the buffer always
holds words in their natural value. The controller runs a device at the fastest rate its
divider reaches at or below `max_hz` (`clock_hz()`), and serializes transactions in
submission order.

`attach` refuses a configuration that is not one (`invalid_argument`: no clock, a word
size of 0 or past 32, a chip select past the count), one the controller cannot run
(`unsupported`: the mode, word size, bit order, duplex, polarity, or a clock below its
slowest) and a chip select already bound (`in_use`). `transfer` refuses a message that is
empty, has more than four or empty segments, segments that are not whole words, or does
not cover the lease's active bytes exactly (`invalid_argument`, at once, the lease back
unchanged).

## Ownership, cancellation, allocation
Nothing is allocated: the controller holds a fixed `op_table` of `Depth` slots, and a
full table refuses at once with `no_buffer_space`. The lease belongs to the operation from
`transfer` until its completion, which returns it. A cancel of a queued transaction
completes it with nothing moved; a cancel of the transaction on the bus stops it at the
next word boundary and reports the bytes moved (`transferred`), with the chip select
released properly; a controller that cannot stop a transfer lets it finish (the
simulator's `cancel_finishes`). An abandoned transaction (its task destroyed) keeps its
slot and lease until it ends on the bus. A device binding is move-only, and destroying it
frees the chip select; transactions it started still finish.

## Limits and frames
`Depth` operations per controller (default 8); four segments per message; words of 4 to
32 bits. A transaction that has not ended within `options::bound` (100 ms) of its start
fails with `timeout`: a stalled controller never hangs a task. No coroutine frames of
its own: `transfer` returns an awaiter in the caller's frame.

## Known hazards
- **The bytes moved before a fault went out.** A failed or canceled write has changed the
  device for the bytes in `transferred`; a retry from the start may repeat them.

## Not supported
- Dual, quad and octal SPI, memory-mapped flash modes, DMA descriptors (driver concerns).
- Transfers longer than one lease, or a chip select held across transactions.
- Linux spidev and the no-OS controllers: those are the phase 13f drivers (decision
  0088; BCM SPI0 and the AUX SPIs are `hal/bcm2835`, decision 0094).

## Verification
- `spi_test`: the simulated controller passes the contract suite (attach checks; write,
  read, write-then-read and exchange; LSB first; 4- to 32-bit words; all four modes; half
  duplex; invalid messages; two devices; cancel before and in flight; injected failures)
  with a full and a narrow controller (mode 0, 8-bit, MSB first, full duplex only).
  It also tests: unsupported configurations; the divider; chip-select setup, hold and
  idle timing, and another chip select not waiting; FIFO order; a full queue; a cancel
  mid-word; a controller that cannot cancel; an abandoned lease kept until the end; a
  stall timing out; a stuck MISO and no target; a fault after some bytes; the word
  helpers.
- Mutations (`tools/mutate.py`, 2026-12-13), each killed by `spi_test`: no bit reversal
  for LSB first; a second device on a chip select; the clock rounded above `max_hz`; no
  idle time; no setup or hold time; zeros instead of the fill word; write segments
  overwritten; a cancel never stopping a transfer; half duplex accepted where unsupported; an exchange allowed on a
  half-duplex device; partial words allowed; a message not covering the lease allowed.

## Benchmarks
See `spi_bench`: the per-transaction cost of the machinery (slot, queue, completion)
through the simulated controller, and the word helpers. First numbers: not yet taken on a
quiet machine (load 30 to 35 from other sessions when the library landed, 2026-12-13).
