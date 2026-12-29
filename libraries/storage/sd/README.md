# sd

Status: experimental (0.1.0). Decision 0080.

Names: target `vtr::sd`, include `<vtr/sd/...>`, namespace `vtr::sd`.

SD memory cards as block devices: the card's initialization, identification and data
transfer commands (SD Physical Layer Simplified Specification 9.10), and
`sd::card<Host, Timers>`, an `io::block_device` over any SD host controller. The
controllers are drivers in `hal/` (`hal/sdhci`, `hal/bcm2835`'s `sdhost.hpp`); this
library names no register. It is not an SDIO, MMC or eMMC driver. `sd::card` runs a card
at default speed; `sd::high_speed_card`, a type of its own, raises it to 50 MHz.
[USAGE.md](USAGE.md) shows it in use.

- Command set, response types, R1 card status bits and states, OCR bits.
- CSD versions 1 and 2 (capacity, maximum transfer rate) and CID parsing.
- Initialization of version 1 and version 2 cards, SDSC and SDHC/SDXC, at 400 kHz, then
  a 4-bit bus at the clock the CSD allows (at most 25 MHz).
- Single and multi-block reads and writes, CMD12 after multi-block transfers, the busy
  wait after writes, recovery of the card after a failed or canceled transfer.
- High speed by CMD6 where the card and the controller have it, with a fall-back to
  default speed for a card or a slot that does not carry it.
- The card's lock switch, for a slot whose owner says that it has the wire
  (`sd::obeys_lock<Host>`): a locked card is read-only.
- The `io::block_device` contract; every command under a time limit.
- `sd::testing::sim_card` and `sim_host`: a card model with faults and a host that runs
  it, for the library's tests and the controllers'.

Entry points: `sd::card(host, timers)`, `init(cancel)` (also as `find_medium(cancel)`, the
name under which a `fat::drive` looks for a card), `geometry()`, `read_blocks`,
`write_blocks`, `flush`, `exchanged()`, `info()`, `stats()`, and `medium_sign()` over a
controller that has `card_sign()` (`sd::detecting_host`), for a drive's `changed()`;
`medium_finds()`, how often a card was found, by which a drive knows that it was away;
`sd::high_speed_card`, the
same with `high_speed()` and `speed_stats()`; for controllers, the `sd::host_controller`
and `sd::high_speed_host` concepts, `sd::request` and `sd::submit`.

Untrusted input: a card's responses and byte counts, fuzzed by `sd_response_fuzz`.

Footprint gate: `sd_footprint`.

## Files

- `include/vtr/sd/sd.hpp`: commands, response types, status and OCR bits, CSD and CID
  parsing, `request`, the `host_controller`, `high_speed_host` and `lock_switch_host`
  concepts, `obeys_lock`, `submit`.
- `include/vtr/sd/card.hpp`: `card`, `card_info`, `card_stats`, the time limits.
- `include/vtr/sd/detail/card_impl.hpp`: the bodies of `card`'s operations (init and
  identification, block reads and writes, flush, the commands under them).
- `include/vtr/sd/high_speed.hpp`: `high_speed_card`, `high_speed_stats`, the switch
  status (`parse_switch_status`); its bodies are in `detail/high_speed_impl.hpp`.
- `include/vtr/sd/legacy.hpp`: `legacy::card`, the card in the old form (every failure
  a code) for callers not yet converted.
- `include/vtr/sd/testing/sim_card.hpp`: `sim_card` (the card's state machine with
  faults) and `sim_host` (a host controller that runs it, one command per poll);
  `testing/detail/sim_card_impl.hpp` holds the bodies of `sim_card`'s commands, data
  blocks and registers and of `sim_host`'s poll and shutdown.

## Ownership, cancellation, allocation

A request's lease is the caller's until `read_blocks` or `write_blocks` takes it; the
host controller holds it while the request runs and gives it back with the completion.
A read appends exactly the requested bytes to it (a controller that reports another count
fails the request with `io_failure`); a canceled read gives the lease back as it came,
the blocks that did arrive trimmed off. Cancellation asks the controller to stop the
request (it completes with `canceled` once the controller let go of the buffer), then
the card is brought back to the transfer state with CMD13 and CMD12. Destroying the
coroutine that waits for a request panics while the request runs, since the controller
still has its address: cancel it, then await it. So does destroying the card then. Nothing
but the coroutine frames is allocated.

### Errors

`read_blocks`, `write_blocks` and `flush` are converted (decision 0096;
`io::block_device`'s comment): each throws from inside its task, after the card is back in
the transfer state (best effort) and with the lease released: `io_failure` for every
failure of the card or the controller, the code kept (`io_failure` for CRC, status error
bits, lost data and a block that the card cannot correct, `timed_out` for a card that
stays busy or a command past `command_limit`, `not_connected` for a removed card,
`not_found` for an exchanged one: there is another card in the slot, or none, not a
missing file); `state_conflict` (`closed`) before `init()` succeeded or over a shut-down
controller; `invalid_argument` (`invalid_argument`) for a request the checks refuse. A
failure leaves the card usable (a lost card is identified again by the next request), but
for an exchange, which lasts until `init()` ("Status errors and lost cards").
`out_of_space` when a coroutine frame is refused, from `init()` too; after one within a
transfer the next request identifies the card again. Values: the bytes moved, `canceled`,
and `no_buffer_space` while another request runs. `init()` keeps its `io::result<void>`
until 13j's E9. `legacy::card` (`legacy.hpp`) gives the old form.

## Limits and frames

- Queue depth one: a second request while one runs completes with `no_buffer_space`.
- At most 128 blocks (64 KiB) per request; blocks are 512 bytes.
- Time limits: 1 s per command, 1 s for power-up (ACMD41 every 10 ms), 500 ms of busy
  after a write (CMD13 every 1 ms).
- Coroutine frames, from the default frame allocator: a request's own, and under it at
  most three at once (the cleanup after a transfer, its command, the request to the
  controller), or five while a lost card is identified again. `high_speed_card` adds one.
  Clang puts them in one frame a request, but for the search for a lost card, which takes
  its own. The most memory that frames hold at once, and how many are taken, over the
  simulated host (x86-64; linux-clang, linux-gcc; the caller's own two included with
  Clang):

  | operation | `card`, Clang | `card`, GCC | `high_speed_card`, Clang | `high_speed_card`, GCC |
  |---|---|---|---|---|
  | read of 8 blocks | 1,944 bytes, 3 | 1,336, 7 | 2,168, 3 | 1,704, 8 |
  | write of 8 blocks | 1,920, 3 | 1,328, 13 | 2,136, 3 | 1,688, 14 |
  | flush | 584, 3 | 872, 6 | 664, 3 | 1,016, 7 |
  | read that identifies the card again | 5,848, 4 | 2,008, 49 | 6,536, 4 | 2,248, 55 |

  `tests/frames.json` holds the frames to their sizes (`sd_frames`).
- At high speed: 50 MHz at most; three requests in a row that fail with a transfer error
  or no answer (`errors_before_fall_back`) take the card back to default speed.

## Known hazards

- A card that keeps answering ACMD41 busy is retried for 1 s; one that answers with
  power-up done but a malformed register fails init with `io_failure` and is not
  retried.
- Recovery after a failure is best effort: a card that does not come back to the
  transfer state fails the next request.
- A failed switch to high speed is undone by CMD0, where the specification (4.3.10) asks
  for a power cycle: no controller here can switch the card's power. A card that CMD0 does
  not reset fails `init()`.
- The requests that find out that high speed does not work are lost: up to three fail with
  `io_failure` before the card goes back to default speed.
- **A locked card is written** where the host is not an `sd::obeys_lock`: the card itself
  does not know of its lock.
- **A card changed elsewhere and put back is not noticed.** The card is known by its CID
  alone. Taken out, written by another machine and put back before the driver looks for
  it, it goes on, and a mounted file system writes over it from what it remembers.
- **Two cards with one CID are one card.** The CID holds a serial number, so no two cards
  should share one; copies of a card, and some cheap ones, do.
- What an exchanged card had not been sent is lost. A volume mounted on it cannot be
  unmounted (`io`): destroy it, call `init()`, and mount another volume object.
- The command time limit relies on the host completing a request once polled (hal/sdhci
  completes with `closed` after shutdown); a host that is never polled hangs a request.

### Status errors and lost cards

- A data command, CMD6 and a flush's CMD13 succeed only if the response gives the card's
  state as `tran`, the one state they are taken in (4.8). Some controllers (the BCM2835's
  SDHOST) report no error for an empty slot, whose response then reads as 0: without the
  check its zeros would be the card's blocks. Such a request fails with `io_failure` and
  marks the card lost.
- OUT_OF_RANGE in CMD12's answer after a read that ends at the card's last block is no
  failure: the card may have gone on to a block that does not exist (4.3.3).
- A write succeeds only if no CMD13 after it, in `prg` or back in `tran`, reported an
  error bit (the bits are clear-on-read, so each response is checked as it comes).
- CMD55's answer must have APP_CMD; ILLEGAL_COMMAND and COM_CRC_ERROR there are the
  previous command's (a version 1 card's unanswered CMD8) and do not fail init; other
  error bits do. CMD3's R6 status bits (COM_CRC_ERROR, ILLEGAL_COMMAND, ERROR) fail init.
- A request that timed out, or found the card gone, marks the card lost; the next
  request first asks the card for its status at the old address and, unless it answers
  in `tran`, identifies the card in the slot again. The same card, by its whole CID, goes
  on (`card_stats::reidentified`). `init()` refused while a request runs changes nothing.
- An exchanged card: another CID, one that cannot be read, or an empty slot when the card
  is looked for ends its use (`exchanged()`, `card_stats::exchanged`). That request and
  every later one fails with `not_found` and sends nothing, until `init()`. A card put in
  has been reset and answers no data command, so an exchange is found at the first request
  after it, which fails, also where the slot has no card detect.

## Not supported

UHS modes (1.8 V signalling, tuning), CMD6's other function groups, SDIO, MMC and eMMC,
the card's cache and command queue (4.17, 4.18), erase and discard, password locking, the
write-protect commands, SPI mode, card removal events (a removed card is found by the next
request, and looked for by the one after).

## Verification

`sd_test` (linux-gcc, linux-clang, linux-asan): CSD and CID parsing, initialization of
each card kind and each init failure, the block contract suite for SDHC and SDSC cards,
every error path (timeouts, CRC, status error bits, busy, removal, a controller that never
completes, cancellation), programming errors, and a card pulled and put back; and in
`sd_high_speed_test.cpp` the switch, its refusals and failures, the contract at 50 MHz and
the fall-back; in `sd_exchange_test.cpp` a card exchanged while idle, within the switch,
within a write, and at any block of ten pages (500 seeds). `sd_refused_test`: requests
whose coroutine frames are refused; `sd_frames`: the frames' sizes. `sd_volume_test`: a
FAT volume over either card, through `io::legacy_block_device`, one whose card is
exchanged within a sync, a `fat::drive` that looks for either card by itself and tells the
next one that is put in, and a locked card, which only a slot that obeys the switch
refuses to write. `sd_table_test`: FAT and exFAT in a partition of an MBR or a GPT, and
their files when the card cannot read a block of the volume. `sdhci_test` runs the same
card driver behind the SDHCI register model, and `rpi_3b_sd_qemu` against QEMU's card on
raspi3b. `sd_response_fuzz` feeds hostile answers. Per-test evidence: `tests/README.md`;
mutation specs, each killed by the test it names: `tests/mutations.json`.

## Benchmarks

`sd_bench`: a 4 KiB read through the card driver over `sim_host` (the driver's own cost
per request): 669 ns for the read (CMD18, 8 blocks, CMD12), 66.3 ns for `parse_csd` and
`parse_cid`. 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned),
linux-clang (clang 20, optimized), under the measurement lock on a quiet machine
(1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5 sd_bench`,
fastest median of five.
