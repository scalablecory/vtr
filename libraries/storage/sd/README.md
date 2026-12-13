# sd

Status: experimental (0.1.0). Decision 0080.

SD memory cards as block devices: the card's initialization, identification and data
transfer commands (SD Physical Layer Simplified Specification 9.10), and
`sd::card<Host, Timers>`, an `io::block_device` over any SD host controller. The
controllers are drivers in `hal/` (`hal/sdhci`); this library names no register. It is
not an SDIO, MMC or eMMC driver and runs cards at default speed only.

- Command set, response types, R1 card status bits and states, OCR bits.
- CSD versions 1 and 2 (capacity, maximum transfer rate) and CID parsing.
- Initialization of version 1 and version 2 cards, SDSC and SDHC/SDXC, at 400 kHz, then
  a 4-bit bus at the clock the CSD allows (at most 25 MHz).
- Single and multi-block reads and writes, CMD12 after multi-block transfers, the busy
  wait after writes, recovery of the card after a failed or canceled transfer.
- The `io::block_device` contract; every command under a time limit.
- `sd::testing::sim_card` and `sim_host`: a card model with faults and a host that runs
  it, for the library's tests and the controllers'.

Entry points: `sd::card(host, timers)`, `init(cancel)`, `geometry()`, `read_blocks`,
`write_blocks`, `flush`, `info()`, `stats()`; for controllers, the `sd::host_controller`
concept, `sd::request` and `sd::submit`.

Untrusted input: card responses (R1, R2, R3, R6, R7 words) and the bytes a controller reports moved, fuzzed by `sd_response_fuzz`
Footprint gate: `sd_footprint`

## Files

- `include/vtr/sd/sd.hpp`: commands, response types, status and OCR bits, CSD and CID
  parsing, `request`, the `host_controller` concept, `submit`.
- `include/vtr/sd/card.hpp`: `card`, `card_info`, `card_stats`, the time limits.
- `include/vtr/sd/testing/sim_card.hpp`: `sim_card` (the card's state machine with
  faults) and `sim_host` (a host controller that runs it, one command per poll).

## Ownership, cancellation, allocation

A request's lease is the caller's until `read_blocks` or `write_blocks` takes it; the
host controller holds it while the request runs and gives it back with the completion.
A read appends exactly the requested bytes to it (a controller that reports another count
fails the request with `io_failure`); a failed read gives the lease back as it came, the
blocks that did arrive trimmed off. Cancellation asks the controller to stop the
request (it completes with `canceled` once the controller let go of the buffer), then
the card is brought back to the transfer state with CMD13 and CMD12. Nothing allocates.

## Limits and frames

- Queue depth one: a second request while one runs completes with `no_buffer_space`.
- At most 128 blocks (64 KiB) per request; blocks are 512 bytes.
- Time limits: 1 s per command, 1 s for power-up (ACMD41 every 10 ms), 500 ms of busy
  after a write (CMD13 every 1 ms).
- Coroutine frames: one task per operation plus one per command it sends (at most two
  live at once), from the default frame allocator.

## Known hazards

- A card that keeps answering ACMD41 busy is retried for 1 s; one that answers with
  power-up done but a malformed register fails init with `io_failure` and is not
  retried.
- Recovery after a failure is best effort: a card that does not come back to the
  transfer state fails the next request.
- The command time limit relies on the host completing a request once polled (hal/sdhci
  completes with `closed` after shutdown); a host that is never polled hangs a request.

## Status errors and lost cards

- A write succeeds only if no CMD13 after it, in `prg` or back in `tran`, reported an
  error bit (the bits are clear-on-read, so each response is checked as it comes).
- CMD55's answer must have APP_CMD; ILLEGAL_COMMAND and COM_CRC_ERROR there are the
  previous command's (a version 1 card's unanswered CMD8) and do not fail init; other
  error bits do. CMD3's R6 status bits (COM_CRC_ERROR, ILLEGAL_COMMAND, ERROR) fail init.
- A request that timed out, or found the card gone, marks the card lost; the next
  request first asks the card for its status at the old address and, unless it answers
  in `tran`, identifies the card in the slot again (`card_stats::reidentified`). `init()`
  refused while a request runs changes nothing.

## Not supported

High-speed and UHS modes (CMD6, 1.8 V signalling, tuning), SDIO, MMC and eMMC, the
card's cache and command queue (4.17, 4.18), erase and discard, password locking, the
write-protect commands, SPI mode, card removal events (a removed card is found by the
next request, and a card put back is identified by the one after).

## Verification

`sd_test` (linux-gcc, linux-clang, linux-asan): CSD and CID parsing, initialization of
each card kind and each init failure, the block contract suite for SDHC and SDSC cards,
and every error path (command timeout, response and data CRC, status error bits, busy
timeout, removal, a controller that never completes, cancellation), error bits in a
CMD13 during and after programming, CMD55 without APP_CMD and a version 1 card's
ILLEGAL_COMMAND, R6 status bits, a refused init, a failed read's lease, and a card
pulled and put back with and without card detect. `sdhci_test` runs
the same card driver behind the SDHCI register model, and `rpi_3b_sd_qemu` against
QEMU's card on raspi3b. `sd_response_fuzz` feeds hostile answers.

Mutations (`tools/mutate.py` on `include/vtr/sd/card.hpp`, each `[killed]` by `sd_test`
with the filter given):
- ACMD41 without HCS (`SDHC card is identified`);
- CMD13 instead of CMD12 after a multi-block transfer (`multi-block`);
- no busy wait after a write (`programming state`);
- CMD12 after any failure, also to a card back in tran (`not sent CMD12`);
- no second CMD3 for a relative address of 0 (`relative address of 0`);
- a short read not caught (`loses a block`);
- requests before init not refused (`before init`);
- only the final CMD13 after a write checked, or the errors seen in `prg` not kept
  (`while the card is in prg`, `during programming`); no CMD13 checked (`back in tran`);
- CMD55 without APP_CMD accepted (`CMD55 the card does not take`); ILLEGAL_COMMAND on
  CMD55 failing init (`version 1 card reporting CMD8`); R6 status ignored (`R6`);
- a refused `init()` marking the card not ready (`init refused`); a failed read's
  partial blocks left in the lease (`failed read returns the lease`);
- a lost card never checked (`pulled and put back`, `slot reports`); one still in `tran`
  identified again (`only timed out once`).

## Benchmarks

`sd_bench`: a 4 KiB read through the card driver over `sim_host` (the driver's own cost
per request). Numbers to be recorded on a quiet machine.
