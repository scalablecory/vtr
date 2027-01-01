# sdhci

Status: experimental (0.1.0). Decision 0080.

Names: target `vtr::sdhci`, include `<vtr/sdhci/...>`, namespace `vtr::sdhci`.

A driver for an SD Host Controller (SD Host Controller Simplified Specification 4.20) as
an `sd::host_controller` (`libraries/storage/sd`): the Arasan controller of the
BCM2835/6/7 (the "EMMC" block of the Raspberry Pi 1 to 3, Zero and Zero 2 W), QEMU's
`raspi3b`, and QEMU's `sdhci-pci`. `sd::card` runs over it as a block device, and with its
SDIO option `sdio::bus` (`libraries/storage/sdio`, decision 0219). It uses programmed I/O
through the buffer data port, or ADMA2 where the composition selects it; it is not an SDMA
driver and does not do UHS signalling. [USAGE.md](USAGE.md) shows it in use.

- Software reset, 3.3 V bus power, the version 3 10-bit and version 2 power-of-two clock
  dividers, 1- and 4-bit bus; every wait bounded.
- Commands with no response, R1, R1b (busy through Transfer Complete), R2 (shifted to
  the register's numbering), R3, R6 and R7.
- Single and multi-block reads and writes, one block per Buffer Read or Write Ready.
- Command and data errors mapped (timeout, CRC, end bit, index), each followed by a reset
  of the CMD and DAT lines; cancellation the same way.
- High speed timing (`sd::high_speed_card`), where the capabilities have it or the caller
  gives the clock because they say nothing.
- ADMA2, with `host<adma2<Bus, Domain>>`: the controller moves a request's data itself, by
  descriptors of up to 32 KiB. What it cannot take goes through the data port, counted. A
  `host<Bus>` has none of it, in code or in fields.
- Only 32-bit register accesses (the BCM2835 drops narrower writes); card detect, or a
  slot without it; the card's lock switch, for `sd::obeys_lock`.
- The BCM2835's own fault, a write lost right after another, is waited out with
  `host<bcm2835_emmc<Bus>>`. A `host<Bus>` has none of it, in code or in time.
- For an SDIO card, `host<sdio_slot<Bus>>`: the card's interrupt, blocks of any size, and
  a CMD53 the card refuses ended at its response. A `host<Bus>` has none of it, in code or
  in fields.

API: `vtr/sdhci/sdhci.hpp` (`host`, `bcm2835_emmc`, `sdio_slot`, `options`, `host_stats`,
`init_error`) and `vtr/sdhci/adma2.hpp` (`adma2`, `adma2_table_bytes`, `adma2_stats`); the
contracts are in their comments. The composition binds the controller's interrupt and
calls `poll()` when it fires (all status enables and signal enables are on, so a level
line asserts while anything is pending). Only the wait for a card that is still busy
raises no interrupt (`waits_for_card()`): `next_deadline()` has `exec::event_loop`,
`exec::run` and `exec::on_line` look each `busy_period` (1 ms) then, and a loop of your
own must do the same. A Raspberry Pi's slot, whole and started by one call, is `card_slot`
of [`raspberry-pi`](../raspberry-pi/README.md).

Untrusted input: the controller's interrupt status while a request runs, fuzzed by
`sdhci_status_fuzz`.

Footprint gate: `sdhci_footprint`

## Files

- `include/vtr/sdhci/sdhci.hpp`: register words and bits, `host`, `bcm2835_emmc`,
  `sdio_slot`, `options`, `host_stats`, `init_error` with its words (`describe`).
- `include/vtr/sdhci/adma2.hpp`: ADMA2 as an option of `host`: the bus wrapper `adma2`,
  the descriptor table, the DMA mappings, `adma2_stats`.
- `include/vtr/sdhci/detail/sdhci_impl.hpp`: the bodies of `host`'s operations (init,
  the clock and bus width, poll and its request steps, the line resets).
- `include/vtr/sdhci/testing/sim_sdhci.hpp`, for this library's tests and a program's own
  (bodies in `include/vtr/sdhci/testing/detail/sim_sdhci_impl.hpp`): the register model
  over `regs::sim_space` with an `sd::testing::sim_card` or an
  `sdio::testing::sim_io_card` in its slot; it checks the controller's rules (no command
  while inhibited, no data port access without buffer ready, 32-bit accesses, resets) and
  walks an ADMA2 table.
- `include/vtr/sdhci/testing/bounce_dma.hpp`: the DMA domain it reaches memory through: a
  copy of each mapping.
- `tests/harness.hpp`: the card driver over the driver over the model, as a fixture.

## Ownership, cancellation, allocation

A request's lease is held by the driver from `submit` to its completion (from `poll()`);
reads append to it a block at a time, writes take blocks from its active region. A
canceled request is completed at once with `canceled` after the CMD and DAT lines are
reset. `submit` only queues; completions run from `poll()` or `shutdown()`, never inline.
Nothing allocates.

With programmed I/O the controller holds no reference to memory. With `adma2` it writes to
a read's lease until it is done or its DAT line is reset, and the driver unmaps the lease
and gives it back only then. When that reset does not finish within `reset_polls`, the
driver keeps the lease, mapped: the request completes without it (its `buffer` is empty),
the host stops, and later requests complete with `closed`. The next `init()` that resets
the controller gives the lease back; a host destroyed before that never does. The
descriptor table is the caller's and lives as long as the host, or, after such a
destruction, for good.

With an `sdio_slot`, an armed interrupt function is called once, from `poll()`, or from
`shutdown()` and `init()`, which end a wait; its context must stay valid until the call or
until it is disarmed.

### Errors

The controller is not a block device: a request completes with its status as a value
(`sd::request::status`), from a `noexcept` callback, and nothing here throws. The block
device over it is `sd::card`, which throws its failures (decision 0096; the `sd`
README's Errors): a `closed` from a shut-down controller becomes `state_conflict`, its
`io_failure` and `timed_out` become `io_failure`.

## Limits and frames

- One request at a time on the bus; the rest wait in an intrusive queue.
- A block size of at most 2048 bytes and 65535 blocks per request (the register fields);
  `sd::card` asks for 512-byte blocks, at most 128.
- Resets and the clock's stability poll at most `reset_polls` (100000) times; a command
  waits for the inhibit bits at most `inhibit_limit` (750 ms by the clock `init` is
  given, longer than an SDXC erase's 500 ms busy), then the lines are reset and it fails
  with `io_failure`.
- With `bcm2835_emmc`, after each write to Host Control or Clock Control the driver holds
  the core for four SD clocks (`crossing_clocks`), at least 10 µs (`crossing_time`), or
  for `crossing_polls` (4000) reads when its clock stands still: `init` does so six times,
  `set_clock` three times, and a request that fails or is canceled once, for the line
  reset. A transfer that goes well does not.
- Before a command the completion, buffer and error status bits are cleared, so status
  left from an earlier request cannot end it; a Transfer Complete before every block moved
  fails the request (`io_failure`) after a DAT line reset.
- After `shutdown()` (or before `init`), every request submitted is completed with
  `closed` at the next `poll()`, canceled or not: `sd::card`'s `command_limit` relies on
  the host completing its requests, and this one always does while polled.
- ADMA2: 8 bytes of table for each 32 KiB of a request (16 for `sd::card`'s largest); data
  and table on 4-byte addresses below 4 GiB, lengths that are multiples of 4, one mapping
  each per request; over a domain that is not coherent, a read into whole cache lines of
  its lease (`machine::owns_dma_lines`). Any other request goes through the data port
  (`adma2_stats::by_port`). It made the image of `kernel_sd_pci_virt_qemu` 2.4 KiB larger
  than the same image with programmed I/O.
- No coroutine frames: the driver is callback-driven; `sd::submit` is an awaiter.

## Known hazards

- With `card_detect_broken` (the BCM2835), a removed card is found only as a command
  timeout (`timed_out`), not as `not_connected`.
- The register model encodes the same reading of the specification as the driver; QEMU
  (`rpi_3b_sd_qemu`) is the independent check, a Pi in phase 15. For the SDIO option there
  is none yet: QEMU has no SDIO card and never raises the card interrupt. For ADMA2 it is
  `kernel_sd_pci_virt_qemu`, in which no transfer fails or is canceled.
- High Speed Enable on the BCM2835 is not tried on hardware. From memory, not checked for
  this driver: Linux leaves the bit alone on this block and only raises the clock. If a
  board fails at 41.7 MHz, `sd::high_speed_card` goes back to default speed.
- Lost writes on the BCM2835: its block can lose the second of two writes to one register
  within two SD clocks (Linux's `drivers/mmc/host/sdhci-iproc.c`, 6.12). With
  `host<bcm2835_emmc<Bus>>` the driver waits after each write to Host Control and Clock
  Control, which it writes several times in a row. Nothing tells a program for a Pi that
  leaves `bcm2835_emmc` out: QEMU's block loses no write, so it works there. A second
  clear of the interrupt status can be lost too: the bit then stays set, and the next
  `poll()` clears it. Not tried on hardware.
- That the BCM2835's block drops the card interrupt with its status enable, and ignores
  the spare bytes of a block's last word, is assumed from the standard; its manual does
  not say so.
- ADMA2 is not tried on hardware. To verify there:
  - The block count is 0 after a multi-block transfer that ended well (2.2.3). The driver
    fails a transfer that ends with blocks left (`io_failure`), so a controller that
    leaves its count alone would fail every one.
  - The reset of the DAT line has ended the DMA when it reads as finished (2.2.12).
  - The ADMA Error Status names the state that failed (2.2.30).

## Not supported

SDMA, ADMA2 with 64-bit descriptors, ADMA3, UHS modes (1.8 V signalling, tuning, the
preset values), SDIO read wait and interrupts between blocks, auto CMD12 and CMD23, the
version 4 register set (64-bit addressing, host version 4 enable), eMMC boot partitions,
more than one slot.

The BCM2835's block (Pi 3B) has no SDMA or ADMA at all (BCM2835 ARM Peripherals, chapter
5: offset 0 is ARG2, and CONTROL0's DMA select bits are reserved). Its card and its SDIO
stay on programmed I/O.

## Verification

- `sdhci_test` (linux-gcc, linux-clang, linux-asan): every case runs over the register
  model, which fails on any access the core would refuse or any controller or card rule
  broken: both clock dividers, the block contract for SDHC and SDSC cards, every error
  mapping, cancellation, the bounded inhibit wait, a card that lets go without an
  interrupt, shutdown and the requests after it, and the sign of each card that is put in.
- `sdhci_adma2_test` (the same presets): the block contract by DMA through a domain that
  is not coherent, what goes by the port instead, ADMA errors, an early end, cancellation
  and shutdown while data moves, a controller that does not stop.
- `sdhci_sdio_test` (the same presets): the SDIO bus over the driver and the same model.
- `sdhci_status_fuzz`: hostile status bits and controller faults while requests run, for a
  memory card and an SDIO card, each by the data port and by ADMA2.
- QEMU: `rpi_3b_sd_qemu` and `rpi_3b_no_card_qemu` by programmed I/O, the guide's code by
  `kernel_guides_sd_qemu`, `kernel_guides_no_sd_qemu` and `kernel_guides_card_log_qemu`;
  `kernel_sd_pci_virt_qemu`, an `sdhci-pci`, by ADMA2.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed, are in
`tests/mutations.json`.

## Benchmarks

`sdhci_bench`: a 4 KiB read (eight blocks through the data port) and a CMD13 over the
register model (driver plus model, a ceiling, not a board's number): 13.7 µs for the read,
280 ns for CMD13. 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not
pinned), linux-clang (clang 20, optimized), under the measurement lock on a quiet machine
(1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5
sdhci_bench`, fastest median of five.
