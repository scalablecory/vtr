# sd tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/storage/sd/tests/mutations.json`),
each killed by the test it names, with the filter given.

## sd_test

`tests/sd_test.cpp` (linux-gcc, linux-clang, linux-asan), against
`vtr/sd/testing/sim_card.hpp`:

- CSD and CID parsing; initialization of each card kind and each init failure.
- The block contract suite for SDHC and SDSC cards.
- Every error path: command timeout, response and data CRC, status error bits, busy
  timeout, removal, a controller that never completes, cancellation.
- A coroutine destroyed before, during and after its request: it panics during it alone.
  A card destroyed during one panics.
- A block that the card cannot correct: it sends nothing, the data times out, and the
  status after it (CARD_ECC_FAILED) makes that an `io_failure`; a write cures the block.
- Error bits in a CMD13 during and after programming; CMD55 without APP_CMD and a
  version 1 card's ILLEGAL_COMMAND; R6 status bits; a refused init; a failed read's
  lease; a card pulled and put back with and without card detect; OUT_OF_RANGE from CMD12
  after the last block, after any other, and with another error.

`tests/sd_exchange_test.cpp`, in the same binary, over both card classes: a card taken out
in use. The second card is full of one byte, and is read whole afterwards.

- Another card, put in while idle (seen by the slot, or not), after 3 blocks of an 8-block
  write, and while the first is switched to high speed again: `not_found` from then on, no
  command sent, no byte changed, and a working card after `init()`.
- An empty slot whose controller reports no error and reads zeros: every read, write and
  flush fails, and so does an `init()` whose card goes before the switch.
- An unreadable CID, and an empty slot when the card is looked for: the same.
- The same card, reset within a write: identified again, and the write repeated. A cancel,
  or a failure after the CID, leaves the identification to the next request.
- A search over 500 seeds for each class: ten pages are saved, and after a block that the
  seed chooses the card leaves the slot, and it or another one is put in. The same card has
  every page in the end, and another one is as it was.

`tests/sd_high_speed_test.cpp`, in the same binary, over `high_speed_card`. The simulated
card checks the controller's clock and timing against its own speed at every command:

- The switch; a card or a controller without high speed; a switch refused; each of the
  three switch statuses damaged; a switch without an answer, or whose status is lost.
- The block contract for SDHC and SDSC at 50 MHz.
- Three failures in a row and the fall-back; failures with a success between them.
- A card pulled, put back or exchanged, between requests and during the switch.
- Cancellation at each point of the switch, in `init()` and in a request; a second request
  and an `init()` while one runs.

## sd_refused_test

`tests/sd_refused_test.cpp`, over both card classes: `init()`, reads, writes and flushes,
of a card that is there and of one that was pulled and put back, each run again and again
with the default pool emptied one turn of the loop later, until it ends first, so every
coroutine frame taken on the way is refused once. The buffers are back, no command broke a
card rule, and the block written before reads as it did. A transfer takes one frame with
Clang.

`sd_frames` holds the frames of `sd_test` to `frames.json`.

## sd_volume_test

`tests/sd_volume_test.cpp`: a FAT volume on the simulated card, `legacy::card` and a
`high_speed_card` in the same old form: formatted, a file of 100,000 bytes written, mounted
again, read and checked. With the card gone, the volume fails as `io`, twice in a row, and
a read gives back the failure's code and the borrowed buffer. A card exchanged after the
first write of a sync: `sync` and `unmount` fail as `io` each time, the destroyed volume
leaves the second card as it was, and that card, opened and mounted over the same cache
memory, has its own files, takes another and passes `fat::check`. The same card, reset
there, takes the rest at the next sync. A locked card behind an `sd::obeys_lock` host, at
either speed, is mounted and read, and a write is refused with nothing sent; behind a plain
host it is written.

## sd_table_test

`tests/sd_table_test.cpp`: cards as they are sold, with an MBR or a GPT and one partition,
under a `fat::drive` and an `exfat::drive` over both kinds of card. Two drives after one
another append a line, a third reads all three, and no block outside the partition has
changed. Then the simulated card cannot read one block: an exFAT volume's first, whose
file is given after `open_from_copies()`, or the first of a FAT volume's table, which
needs no other call. Nothing is written until the program asks for a repair, and then the
card reads the block again and the drive takes a line.

## Other runs of the card driver

`sdhci_test` runs the same card driver behind the SDHCI register model, and
`rpi_3b_sd_qemu` against QEMU's card on raspi3b. `sd_response_fuzz` feeds hostile
answers.

## Mutations not in mutations.json

- "Requests before init not refused" (`before init`): `read_blocks` and `write_blocks`
  check `ready_` and then `enter()` checks it again, so neither check alone is a mutant
  the test kills; the test reads only, and `flush` (checked by `enter()` alone) has no
  before-init case.
