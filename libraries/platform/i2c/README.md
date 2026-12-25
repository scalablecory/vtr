# i2c

Status: experimental (0.1.0). Decisions 0088, 0243.

Names: target `vtr::i2c`, include `<vtr/i2c/...>`, namespace `vtr::i2c`.

I²C as an asynchronous, transaction-level interface: a controller binds a device to one
7- or 10-bit address with its clock limit, and a transaction moves one lease through up
to four segments joined by repeated STARTs. Every bus condition a driver has to tell
apart has its own error: NACK of the address and of a data byte, arbitration loss, clock
stretching past the bound, and a stuck bus. The in-flight operation owns the lease
(`async-io` op slots). The controllers are in `hal/` and pass this library's contract
suite on their register models: the BCM BSC (`hal/bcm2835`, `bsc.hpp`, decision 0094),
which also ran on QEMU raspi3b, and the DesignWare block (`hal/designware`), RP1's among
them (`hal/rp1`). The synchronous `serial-bus` library stays the profile for drivers that
block on a bus (decision 0036); `immediate` takes such a controller, the RP2350's among
them, for a program's tasks. [USAGE.md](USAGE.md) shows it in use.

- `chip_at(bus, buffers, address, max_hz)`: a chip that takes its buffers from a pool. With
  it, `read_register<N>(chip, reg)` and `write_register(chip, reg, bytes)`, one transaction
  each, and `when_ready(time, limit, ask)`, which asks again while the address is refused.
- `immediate(driver)`: a controller out of a driver that waits for its bus. It holds the
  core for each transaction.
- `address`: `seven(a)` (0x08 to 0x77) or `ten(a)`; `valid()`.
- `device_config{address, max_hz}`.
- `message`: `write` and `read` segments; `write_read(cmd, n)` for a register read, and
  `probe()` (one empty write: START, the address, STOP).
- `completion{status, transferred, buffer}`: the data bytes moved before an error.
- `device` and `controller` concepts; `check_config` and `check`.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::controller<Targets, Depth>` with targets (register models), virtual time and
  faults.
- `testing::run_case`: the contract suite.

Untrusted input: none (the bytes a target returns are data to the caller).
Footprint gate: `i2c_footprint`.

## Files
- `include/vtr/i2c/i2c.hpp`: errors, `address`, `device_config`, segments, `message`,
  `completion`, the checks, the concepts; the wire sequence and the meaning of each error
  are at its top.
- `include/vtr/i2c/chip.hpp`: `chip_at` and the calls that take a chip.
- `include/vtr/i2c/immediate.hpp`: `immediate`, and the shape of the driver it takes.
- `include/vtr/i2c/sim.hpp`: the simulated controller and the `sim::target` a test
  device implements.
- `include/vtr/i2c/testing/contract.hpp`: the contract suite and its `recorder` target.

### Errors
What each transaction error means, and whether a STOP was sent, is in the comment at the
top of `vtr/i2c/i2c.hpp`. `attach` refuses an invalid address or no clock
(`invalid_argument`), a 10-bit address or a clock the controller cannot run
(`unsupported`) and an address already bound (`in_use`). The device runs at the lower of
its own and the controller's highest clock. A call of `chip.hpp` is also `no_buffer_space`
when its pool is empty, and `invalid_argument` when its bytes do not fit into a buffer;
neither sends anything.

## Ownership, cancellation, allocation
As in `spi`: nothing is allocated, a full queue refuses at once with
`no_buffer_space`, the lease belongs to the operation until its completion returns it, an
abandoned transaction keeps its slot and lease until it ends, and a device binding is
move-only and frees its address when destroyed. A cancel of a queued transaction
completes it with nothing sent. A cancel of a transaction on the bus may let it finish
(the contract allows either; the simulator does), because stopping I²C mid-byte leaves the
target holding SDA.

`immediate` has no table: a transaction lives in the frame of the task that waits, and one
whose task goes away before its turn is never sent. A cancel counts until its turn.

## Limits and frames
`Depth` operations per controller (default 8), any number in `immediate`, which makes one
transaction in each `poll()` and bounds it as its driver does; four segments per message; `Targets`
target models in the simulator. A transaction that has not ended within
`options::bound` (100 ms) fails with `timeout`; clock stretching is bounded separately
(`stretch_bound`, 25 ms, the SMBus figure). `when_ready` is a coroutine with a frame until
it returns; nothing else has one. A register's reading or writing takes one buffer of the
pool until its transaction has ended.

## Known hazards
- **A write NACKed mid-message has changed the device** for the bytes in `transferred`.
- **arbitration_lost leaves the transaction undone or partly done** as the other
  controller left it; only the caller knows if a retry is safe.

## Not supported
- Target (slave) mode, SMBus PEC, alerts and host notify, general call, high-speed mode
  (3.4 MHz), multi-controller beyond reporting arbitration loss.
- In `immediate`: a probe, a message of more than a write and a read, 10-bit addresses, a
  chip slower than the bus, and the count of bytes that went before a failure.
- Linux's own I²C devices (i2c-dev): the controllers are for programs without an operating
  system.

## Verification
- The examples of the usage guide run as tests; `kernel_guides_raspi3b_qemu`
  (`platforms/aarch64-kernel`) boots `examples/i2c_pi.cpp` with QEMU's EEPROM.
- `i2c_test`: the simulated controller passes the contract suite (attach checks; write;
  read; repeated START; probe; NACK of address and data; invalid messages; two devices;
  cancel before and in flight; 10-bit addressing; arbitration loss; stretch timeout; a
  stuck bus; injected failures) with a full controller and a plain one (7-bit only,
  400 kHz). It also tests: rate selection; bus timing; stretching inside and past the
  bound; arbitration lost on the address and mid-data; a stuck bus freed by the recovery
  and one it cannot free; a stall; a full queue and an abandoned transaction; the address
  and check rules (the reserved 7-bit addresses at compile time).
- `i2c_chip_test`: `chip.hpp` on the simulated controller: what goes over the wire; the
  buffer's way back after success, each failure, a stop and a limit; an empty pool; a full
  buffer and one byte more; two chips at once; `when_ready`'s pace, limit, last try, stop
  and other failures.
- `i2c_immediate_test`: `immediate` over a scripted driver: the contract suite but for four
  cases that a driver's call cannot express (three segments, a probe, the bytes before a
  NACK or a lost bus); what it refuses; each failure's name; turns, a stop, a task that
  goes away.
- The mutation specs, killed by the three tests, are in `tests/mutations.json`.

## Benchmarks
See `i2c_bench`: the per-transaction cost of the machinery through the simulated
controller. In instructions (`tools/perf/insn.py`, which the machine's load does not
change): a register of two bytes 943 with Clang 20 and 1600 with GCC 14, and with
`read_register` 1117 and 1929. Times: not yet taken on a quiet machine.
