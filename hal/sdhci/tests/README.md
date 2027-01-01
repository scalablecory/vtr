# sdhci tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/sdhci/tests/mutations.json`; its last entry
runs a QEMU test through `qemu-aarch64-kernel`).

## sdhci_test

`tests/sdhci_test.cpp` (linux-gcc, linux-clang, linux-asan): every case runs over the
register model (`vtr/sdhci/testing/sim_sdhci.hpp`) and fails on any register access the
core would refuse or any controller or card rule broken. The fixture runs the loop of the
programs, `exec::event_loop`, with the model as one more source: a wait that nothing ends
lasts here as long as it does there.

- Initialization and its failures; both clock dividers.
- The time between two writes to Host Control or Clock Control: the model counts register
  accesses between them in every case, and one case has a running clock.
- The block contract suite for SDHC and SDSC cards over the controller; multi-block
  transfers.
- High speed: raised and taken back with the SD clock stopped, by the capabilities or a
  given clock, the block contract at 50 MHz; refused before init and after shutdown.
- Every error mapping (command and data timeouts, CRC errors, removal); cancellation.
- A stuck inhibit failed at `inhibit_limit` (not before); a card that lets go after 300
  µs, which nothing tells, seen within a `busy_period`, and reads of a free card that wait
  for no timer; the interrupt line.
- Shutdown and the requests after it (closed at once, also through `sd::card`); a program
  that starts the host again, or submits, when the shutdown tells it.
- Stale status before a command; an early Transfer Complete (the model's
  `end_transfer_after`); the DAT line reset after a canceled read (the model's
  `dat_busy()`).

## sdhci_sdio_test

`tests/sdhci_sdio_test.cpp`: `sdio::bus` over the driver with its SDIO option, over the
same register model with the simulated SDIO card in its slot. The model gives the spare
bytes of a block's last word a value no card sent, does not let a write clear the card
interrupt, and has the interrupt in 4-bit mode only with the clock on and no data moving.

## sdhci_adma2_test

`tests/sdhci_adma2_test.cpp`: the driver with `adma2`, over the same model. Its controller
sees only the copies that `bounce_dma` makes when memory is mapped, so a buffer
or a table that is written after its map, read before its unmap or used outside its
mapping shows; it checks a store barrier before each command that starts DMA; and the
fixture checks at its end that nothing is left mapped.

- The block contract with no block through the port; 128 blocks by two descriptors; a read
  after bytes the lease holds.
- Through the port instead: no ADMA2, an address or a length off 4 bytes, a short table, a
  domain without a mapping left (for the data, for the table), an address past 4 GiB (the
  same two), a read that shares a cache line with bytes outside its lease.
- A table the controller refuses; a Transfer Complete with blocks left; cancellation and
  shutdown while data moves, each stopped before the lease goes back.
- A reset that never finishes: the lease is kept until `init()`, and never released by a
  host destroyed first.
- An SDIO card: 8 bytes by DMA, 7 through the port.

## sdhci_status_fuzz

Raises hostile status bits while requests run, and lets the controller misbehave: resets
that stick, a broken table, an early end. Four drivers play each input: a memory card's
and an SDIO card's (7, 24 and 2 x 64 bytes, the card interrupt armed), by the port and by
ADMA2.

## QEMU

On QEMU raspi3b: `rpi_3b_sd_qemu` and `rpi_3b_no_card_qemu`. On virt with an `sdhci-pci`:
`kernel_sd_pci_virt_qemu` (`platforms/aarch64-kernel/demo/sd_pci_demo.cpp`), which reads
and writes 341 blocks in 29 card requests by ADMA2, checks them against the card image's
pattern, and fails if a request went through the data port.
