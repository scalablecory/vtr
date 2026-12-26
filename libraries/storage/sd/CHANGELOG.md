# Changelog: sd

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `medium_finds()` of `card` and `high_speed_card`, how often a card was identified:
  by it a drive knows, in a slot without the wire, that the card was away (decision 0262).
- New: `medium_sign()` and `timers()` of `card` and `high_speed_card`, by which a drive's
  `changed()` tells a card that is put in, over a controller with `card_sign()`: the new
  concept `detecting_host`. `testing::sim_host` has one (`inserted`; decision 0262).
- Fixed: a coroutine destroyed while its request ran left the controller with the address
  of freed memory, which the completion then resumed. It panics now, and so does a card
  destroyed while a request of it runs.
  Usage guide unchanged: no call of it changes.
- New: `find_medium()` of `card` and of `high_speed_card`, another name for `init()`, by
  which a `fat::drive` looks for the card (decision 0245). Without it a drive says that no
  card is there: a run on QEMU found that `high_speed_card` had none.
- Usage guide unchanged: its station uses `find_medium()` through the drive already, and
  a `high_speed_card` fits there now as its `card` does.
- New: `sim_card::removed_after_writes`, a card that is pulled out behind so many blocks.
- The usage guide keeps its station's lines with a `fat::drive`: one call for a line, and
  the card may be another one the next time.
- Fixed: a block that the card cannot correct is `io_failure`, not `timed_out`. Such a
  card sends no data, and says CARD_ECC_FAILED in its next status, which the driver now
  reads. `sim_card::unreadable` has such blocks.
- Changed: `init()` returns `not_connected`, not `unsupported`, where nothing answers: an
  empty slot without card detect, or an MMC card, which is silent too. `unsupported` is
  left for a card that answers and cannot be used.
- New: `sd::obeys_lock<Host>`, for a slot that has the lock switch's wire: a locked card's
  geometry is read-only and its writes are refused. A plain host is unchanged. Hazard
  named: "A locked card is written".
- A usage guide, `USAGE.md`: what card it is, a weather station's file, and a card that
  comes and goes. Its examples replace `sd_example`.
- With Clang a read or write holds 1.9 KB of coroutine frames, not 5.9 KB (2.1 KB, not
  10.5 KB, with `high_speed_card`): the search for a lost card has a frame of its own,
  taken only then. Images grow by up to 4 KB.
- Fixed: a request that ended because a coroutine frame was refused left the card in use
  for good, so every later one was refused with `no_buffer_space`; one that ended within a
  transfer also left the card in a data state. It can be used again, and is identified
  again first.
- Fixed: a request to an empty slot no longer succeeds with zeros over a controller that
  reports no error for it (the BCM2835's SDHOST): a data command's response must say
  `tran`. A read that ends at the card's last block no longer fails for the OUT_OF_RANGE a
  card may report there. `sim_card` has the fault `empty_reads_zero`.
- Fixed: `card` and `high_speed_card` are `io::block_device`s, as was said and never
  checked. Their requests were tasks, which are not awaiters, so that no file system took
  them and `legacy::card` compiled for no controller; they are `task_awaiter`s now
  (`vtr/coro/task_awaiter.hpp`), and each class asserts the concept. Awaiting a request is
  written as before; a request is no longer a `task` to store or start.
- Fixed: another card is no longer used in the place of the first. A lost card found again
  is compared by its whole CID with the one `init()` identified; another card, an
  unreadable one or none ends the use of the card (`exchanged()`): every request fails with
  `io_failure` (`not_found`) until `init()`, where a card put back later was once taken up
  again. Hazards named: a card changed elsewhere and put back is not noticed; two cards
  with one CID are one card; what an exchanged card had not been sent is lost.
- `high_speed.hpp`: `high_speed_card`, a card raised to 50 MHz by CMD6 over a controller
  that is a `high_speed_host`. `card` is unchanged. Hazards: a failed switch is undone by
  CMD0, not by a power cycle; the requests that find out that high speed does not work are
  lost. The simulated card has CMD6 and checks the bus's clock and timing, and `sim_host`
  is a `high_speed_host`.
- A card gone from a slot without card detect fails every later request with `timed_out`
  (`io_failure`); from the second request on it was `unsupported`, thrown as an
  `invalid_argument`, because the slot answered as one with an MMC card in it.
- The bodies of `card` and of `testing::sim_card` and `sim_host` move to
  `detail/card_impl.hpp` and `testing/detail/sim_card_impl.hpp` (a pure move); with the
  room, `card.hpp`'s comment says again what its operations throw.
- 13j E8 Block devices (decision 0096): `card`'s read, write and flush throw their
  failures through `io::raise_block_failure` (README, Errors); a failed read's lease goes
  back to its pool. `legacy.hpp`'s `legacy::card` keeps the old form. The response
  fuzzer catches the documented kinds and checks every lease is back.

- Decision 0093 (arming a timer cannot fail): `stats().timer_failures` is removed; a
  command no longer fails for want of a deadline, and the busy and power-up polls wait
  with `io::pause_until`.

## 0.1.0

- First version (phase 13b, decision 0080): SD memory cards as an `io::block_device`
  over an `sd::host_controller`: initialization of version 1 and 2, SDSC and SDHC/SDXC
  cards, CSD and CID parsing, single and multi-block reads and writes with the stop and
  busy rules, recovery after failures and cancellation, time limits on every command; a
  simulated card and host for tests.
- Review 2026-12-12 (P13BS-1, 2, 3, 9, 14, 15, 16): every CMD13 after a write is checked
  for error bits, also in `prg`; CMD55 needs APP_CMD and ignores the previous command's
  ILLEGAL_COMMAND (version 1 cards); CMD3's R6 status bits fail init; a refused `init()`
  changes nothing; a failed read's lease comes back without partial blocks; a lost card
  is checked and identified again on the next request (`reidentified`). The card model
  gains programming errors, CMD55 without APP_CMD, R6 status and `power_cycle()`.
