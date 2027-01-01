# Changelog: sdhci

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Fixed: a request that waited for a busy card could stand until something else woke the
  program, since no interrupt tells that the card let go. `host::next_deadline()` has the
  loop look each `host::busy_period` (1 ms) while `waits_for_card()`. The model can hold
  a card busy until a time (`sim_sdhci::hold_busy`).
  Usage guide unchanged: the loops in it ask for the deadline themselves.
- `host::card_sign()`: another number for each card that is put in, by which a drive's
  `changed()` tells it (`sd::detecting_host`; decision 0262).
  Usage guide unchanged: a program asks its drive, and the guides of `drive` and
  `any-drive` show it.
- `describe(init_error)`: why the slot does not start, in words for the person who runs the
  program. Its codes can be thrown (`to_errc`, `domain_of`), which `raspberry-pi`'s
  `card_slot` does.
- `host::has_requests()` and `host::waits_for_card()`, for a program that decides when to
  poll next.
- The register model is public, for a program's own tests:
  `vtr/sdhci/testing/sim_sdhci.hpp`.
- `USAGE.md`, a usage guide whose examples run in the tests: `sdhci_first`,
  `sdhci_blocks`, `sdhci_log`, `sdhci_faults`, and `sdhci_pi` and `sdhci_log_pi`, booted on
  QEMU's Pi 3. They replace `sdhci_example`. Files are kept with `fat::drive`.
- Fixed: the BCM2835's block could lose a write to Host Control or Clock Control that
  followed another one at once, and with it the bus power or the SD clock. A
  `host<bcm2835_emmc<Bus>>` waits for four SD clocks after each, at least 10 µs. A program
  for a Pi has to name it; a `host<Bus>` is as before. Hazard: lost writes on the BCM2835,
  not tried on hardware.
- Fixed: `shutdown()` told the running request before the host's state was final, so a
  program that called `init` or submitted from there had its new start undone, or its new
  request ended. It ends what was submitted before it, and nothing else.
- New: `host::write_protected()`, the card's lock switch, which the card driver asks for
  only in a slot declared `sd::obeys_lock<host<...>>`.
- Fixed: over a domain that is not coherent, an ADMA2 read whose first or last cache line
  also holds bytes outside its lease could lose received bytes behind a success. It goes
  through the data port now (`adma2_stats::by_port`).
- `adma2` (`adma2.hpp`): ADMA2 with 32-bit descriptors, over a `machine::dma_domain`,
  selected by the host's bus type; `host::dma_stats()`. A host without it is unchanged.
  Hazard: ADMA2 is not tried on hardware.
- `host` is an `sd::high_speed_host`: `has_high_speed()` and `set_high_speed()`. Hazard:
  High Speed Enable on the BCM2835 is not tried on hardware.
- `sdio_slot` (decision 0219): the card interrupt, blocks of any size and a CMD53 that
  ends at a refusing R5, for `sdio::bus`. A host without it is unchanged.
- The bodies of `host` move to `detail/sdhci_impl.hpp` (a pure move: `sdhci.hpp` keeps
  the declarations and their contracts).
- 13j E8 Block devices: the tests and the example take `sd::card`'s thrown failures
  (decision 0096); the controller's own interface is unchanged.

## 0.1.0

- First version (phase 13b, decision 0080): an SD Host Controller (versions 2 and 3) as
  an `sd::host_controller`, programmed I/O, 32-bit register accesses only (the BCM2835's
  Arasan block): reset, power, clock divider, bus width, commands with every response
  type, block reads and writes through the data port, error mapping with CMD and DAT
  line resets, cancellation, card detect or none; a register model for tests.
- Review 2026-12-12 (P13BS-4, 8, 17): `init` takes a clock and the inhibit wait is
  bounded in time (`inhibit_limit`, 750 ms) instead of polls; requests submitted after
  `shutdown()` complete with `closed` at the next `poll()`; the model holds the DAT line
  until it is reset, can end a transfer early, and the tests cover stale status, an early
  Transfer Complete and the line reset after a cancel.
