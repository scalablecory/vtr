# sdhci

Status: experimental (0.1.0). Decision 0080.

A driver for an SD Host Controller (SD Host Controller Simplified Specification 4.20) as
an `sd::host_controller` (`libraries/storage/sd`): the Arasan controller of the
BCM2835/6/7 (the "EMMC" block of the Raspberry Pi 1 to 3, Zero and Zero 2 W), QEMU's
`raspi3b`, and QEMU's `sdhci-pci`. `sd::card` runs over it as a block device. It uses
programmed I/O through the buffer data port; it is not an SDMA or ADMA driver and does
not do SDIO or UHS signalling.

- Software reset, 3.3 V bus power, the version 3 10-bit and version 2 power-of-two clock
  dividers, 1- and 4-bit bus; every wait bounded.
- Commands with no response, R1, R1b (busy through Transfer Complete), R2 (shifted to
  the register's numbering), R3, R6 and R7.
- Single and multi-block reads and writes, one block per Buffer Read or Write Ready.
- Command and data errors mapped (timeout, CRC, end bit, index), each followed by a reset
  of the CMD and DAT lines; cancellation the same way.
- Only 32-bit register accesses (the BCM2835 drops narrower writes); card detect, or a
  slot without it.

Entry points: `init(bus, clock, options)`, `submit(sd::request&)`, `poll()`, `card_present()`,
`set_clock(hz)`, `set_bus_width(bits)`, `shutdown()`, `stats()`. The composition binds the
controller's interrupt and calls `poll()` when it fires (all status enables and signal
enables are on, so a level line asserts while anything is pending).

Untrusted input: the controller's interrupt status while a request runs, fuzzed by `sdhci_status_fuzz`
Footprint gate: `sdhci_footprint`

## Files

- `include/vtr/sdhci/sdhci.hpp`: register words and bits, `host`, `options`,
  `host_stats`, `init_error`.
- `tests/sim_sdhci.hpp`: the register model over `regs::sim_space` with an
  `sd::testing::sim_card` in its slot; it checks the controller's rules (no command while
  inhibited, no data port access without buffer ready, 32-bit accesses, resets).

## Ownership, cancellation, allocation

A request's lease is held by the driver from `submit` to its completion (from `poll()`);
reads append to it a block at a time, writes take blocks from its active region. A
canceled request is completed at once with `canceled` after the CMD and DAT lines are
reset (the controller holds no reference to memory: programmed I/O). `submit` only
queues; completions run from `poll()` or `shutdown()`, never inline. Nothing allocates.

## Limits and frames

- One request at a time on the bus; the rest wait in an intrusive queue.
- A block size of at most 2048 bytes and 65535 blocks per request (the register fields);
  `sd::card` asks for 512-byte blocks, at most 128.
- Resets and the clock's stability poll at most `reset_polls` (100000) times; a command
  waits for the inhibit bits at most `inhibit_limit` (750 ms by the clock `init` is
  given, longer than an SDXC erase's 500 ms busy), then the lines are reset and it fails
  with `io_failure`.
- Before a command the completion, buffer and error status bits are cleared, so status
  left from an earlier request cannot end it; a Transfer Complete before every block moved
  fails the request (`io_failure`) after a DAT line reset.
- After `shutdown()` (or before `init`), every request submitted is completed with
  `closed` at the next `poll()`, canceled or not: `sd::card`'s `command_limit` relies on
  the host completing its requests, and this one always does while polled.
- No coroutine frames: the driver is callback-driven; `sd::submit` is an awaiter.

## Known hazards

- With `card_detect_broken` (the BCM2835), a removed card is found only as a command
  timeout (`timed_out`), not as `not_connected`.
- The register model encodes the same reading of the specification as the driver; QEMU
  (`rpi_3b_sd_qemu`) is the independent check, a Pi in phase 15.

## Not supported

SDMA and ADMA2, high-speed and UHS modes (1.8 V signalling, tuning, the preset values),
SDIO interrupts, auto CMD12 and CMD23, the version 4 register set (64-bit addressing,
host version 4 enable), eMMC boot partitions, more than one slot.

## Verification

`sdhci_test` (linux-gcc, linux-clang, linux-asan): every case runs over the register
model and fails on any register access the core would refuse or any controller or card
rule broken. Initialization and its failures, both clock dividers, the block contract
suite for SDHC and SDSC cards over the controller, multi-block transfers, every error
mapping (command and data timeouts, CRC errors, removal), cancellation, a stuck
inhibit failed at `inhibit_limit` (not before), the interrupt line, shutdown and the
requests after it (closed at once, also through `sd::card`), stale status before a
command, an early Transfer Complete (the model's `end_transfer_after`), the DAT line
reset after a canceled read (the model's `dat_busy()`). `sdhci_status_fuzz` raises hostile status bits
while requests run. On QEMU raspi3b: `rpi_3b_sd_qemu` and `rpi_3b_no_card_qemu`.

Mutations (`tools/mutate.py` on `include/vtr/sdhci/sdhci.hpp`, each `[killed]` by
`sdhci_test` with the filter given):
- R2 not shifted to the register's numbering (`SDHC card initializes`);
- errors completed as success (`command timeout`);
- `card_detect_broken` ignored (`card detect broken`);
- requests after shutdown never completed (`request after shutdown`, `shut-down host
  fails at once`); the inhibit wait unbounded, or ended at half the limit
  (`inhibit_limit`); no line reset on cancel (`canceled read resets the DAT line`);
  stale status not cleared (`stale completion status`); an early Transfer Complete
  accepted (`Transfer Complete before every block`);
- in `platforms/aarch64-kernel/demo/sd_demo.cpp`, the card pins at ALT0 instead of ALT3
  (QEMU then gives the card to SDHOST): `rpi_3b_sd_qemu` fails.

## Benchmarks

`sdhci_bench`: a 4 KiB read (eight blocks through the data port) and a CMD13 over the
register model (driver plus model, a ceiling, not a board's number). Numbers to be
recorded on a quiet machine.
