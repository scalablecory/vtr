# spi

Status: experimental (0.1.0). Decisions 0088, 0243.

Names: target `vtr::spi`, include `<vtr/spi/...>`, namespace `vtr::spi`.

SPI as an asynchronous, transaction-level interface: a controller binds a device to a
chip select with everything that varies between devices stated explicitly, and a
transaction moves one lease through up to four segments with the chip select held
between them. The in-flight operation owns the lease (`async-io` op slots). The controllers
are in `hal/` and pass this library's contract suite on their register models: BCM SPI0 and
the AUX SPIs (`hal/bcm2835`, decision 0094), the DesignWare block (`hal/designware`), RP1's
among them (`hal/rp1`), and `hal/sifive`'s. The synchronous `serial-bus` library stays the
profile for drivers that block on a bus (decision 0036); `immediate` takes such a
controller, the RP2350's among them, for a program's tasks. [USAGE.md](USAGE.md) shows it
in use.

- `chip_at(bus, buffers, config)`: a chip that takes its buffers from a pool. With it,
  `command<N>(chip, byte)` sends a command and reads N bytes, `command(chip, byte, data)`
  sends one with its data, and `silent(bytes)` tells an answer that no chip sent.
- `immediate(driver)`: a controller out of a driver that waits for its bus. It holds the
  core for each transaction.
- `device_config`: chip select, `mode` (CPOL/CPHA), `bit_order`, word size (4 to 32
  bits, stored in 1, 2 or 4 little-endian bytes), full or half `duplex`, chip-select
  polarity, maximum clock, the fill word sent while reading, chip-select setup, hold and
  idle times.
- `message`: `write`, `read` and `exchange` segments over one lease
  (`write_read(cmd, n)` for a command and its reply).
- `completion{status, transferred, buffer}`: the bytes moved, all of them on success.
- `device` and `controller` concepts; `check_config` and `check`, the request checks
  every controller makes; `load_word`, `store_word`.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::controller<ChipSelects, Depth>` with targets, virtual time and faults.
- `testing::run_case`: the contract suite.

Untrusted input: none (the bytes a device returns are data to the caller).
Footprint gate: `spi_footprint`.

## Files
- `include/vtr/spi/spi.hpp`: errors, the configuration enums and `device_config`,
  segments, `message`, `completion`, the checks, word helpers, the concepts.
- `include/vtr/spi/chip.hpp`: `chip_at` and the calls that take a chip.
- `include/vtr/spi/immediate.hpp`: `immediate`, and the shape of the driver it takes.
- `include/vtr/spi/sim.hpp`: the simulated controller, the `sim::target` a test device
  implements, its options and faults.
- `include/vtr/spi/testing/contract.hpp`: the contract suite and its `recorder` target.

### Transactions
The buffer layout of a message's segments, the chip-select timing (`cs_setup_ns`,
`cs_hold_ns`, `cs_idle_ns`), the clock rate and the cancellation rules are in the comment
at the top of `vtr/spi/spi.hpp`. Two things it leaves implicit: another chip select does
not wait out this one's `cs_idle_ns`, and the controller runs transactions in submission
order.

`attach` refuses a configuration that is not one (`invalid_argument`: no clock, a word
size of 0 or past 32, a chip select past the count), one the controller cannot run
(`unsupported`: the mode, word size, bit order, duplex, polarity, or a clock below its
slowest) and a chip select already bound (`in_use`). `transfer` refuses a message that is
empty, has more than four or empty segments, segments that are not whole words, or does
not cover the lease's active bytes exactly (`invalid_argument`, at once, the lease back
unchanged). `command` is also `no_buffer_space` when its pool is empty, and
`invalid_argument` when its bytes do not fit into a buffer; neither sends anything.

## Ownership, cancellation, allocation
Nothing is allocated: the controller holds a fixed `op_table` of `Depth` slots, and a
full table refuses at once with `no_buffer_space`. The lease belongs to the operation from
`transfer` until its completion, which returns it. A cancel of a queued transaction
completes it with nothing moved; a cancel of the transaction on the bus stops it at the
next word boundary and reports the bytes moved (`transferred`), with the chip select
released properly; a controller that cannot stop a transfer lets it finish (the
simulator's `cancel_finishes`). An abandoned transaction (its task destroyed) keeps its
slot and lease until it ends on the bus. A device binding is move-only, and destroying it
frees the chip select; transactions it started still finish. `immediate` has no table: a
transaction lives in the frame of the task that waits, and one whose task goes away before
its turn is never sent. A cancel counts until its turn.

## Limits and frames
`Depth` operations per controller (default 8), any number in `immediate`, which makes one
transaction in each `poll()` and bounds it as its driver does; four segments per message;
words of 4 to 32 bits. A transaction that has not ended within `options::bound` (100 ms) of its start
fails with `timeout`: a stalled controller never hangs a task. No coroutine frames of
its own: `transfer` and `command` return an awaiter in the caller's frame. A command takes
one buffer of the pool until its transaction has ended.

## Known hazards
- **The bytes moved before a fault went out.** A failed or canceled write has changed the
  device for the bytes in `transferred`; a retry from the start may repeat them.

## Not supported
- Dual, quad and octal SPI, memory-mapped flash modes, DMA descriptors (driver concerns).
- Transfers longer than one lease, or a chip select held across transactions.
- In `command`: a command of several bytes, words of more than 8 bits, or an answer that
  comes while the command goes out. `transfer` does all three.
- In `immediate`: an exchange, a message of more than a write and a read, words of another
  size than 8 bits, bits in another order, half duplex, a chip select that is high while
  it is on, pauses around it, a fill byte other than 0, and the count of bytes that went
  before a failure.
- Linux's own SPI devices (spidev): the controllers are for programs without an operating
  system.

## Verification
- The examples of the usage guide run as tests; `kernel_guides_raspi3b_qemu`
  (`platforms/aarch64-kernel`) boots `examples/spi_pi.cpp` with QEMU's flash chip.
- `spi_test`: the simulated controller passes the contract suite (attach checks; write,
  read, write-then-read and exchange; LSB first; 4- to 32-bit words; all four modes; half
  duplex; invalid messages; two devices; cancel before and in flight; injected failures)
  with a full and a narrow controller (mode 0, 8-bit, MSB first, full duplex only).
  It also tests: unsupported configurations; the divider; chip-select setup, hold and
  idle timing, and another chip select not waiting; FIFO order; a full queue; a cancel
  mid-word; a controller that cannot cancel; an abandoned lease kept until the end; a
  stall timing out; a stuck MISO and no target; a fault after some bytes; the word
  helpers.
- `spi_chip_test`: `chip.hpp` on the simulated controller: what goes over the wire; the
  buffer's way back after success, each failure, a stop and a limit; an empty pool; a full
  buffer and one byte more; two chips at once; a missing chip, and `silent`.
- `spi_immediate_test`: `immediate` over a scripted driver: the contract suite but for the
  exchange and the fill of ones, which a driver's call cannot express; what it refuses;
  each failure's name; turns, a stop, a task that goes away.
- The mutation specs, killed by the three tests, are in `tests/mutations.json`.

## Benchmarks
See `spi_bench`: the per-transaction cost of the machinery (slot, queue, completion)
through the simulated controller, and the word helpers. First numbers: not yet taken on a
quiet machine (load 30 to 35 from other sessions when the library landed, 2026-12-13).
