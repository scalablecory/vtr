# sdhci tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/sdhci/tests/mutations.json`; its last entry
runs a QEMU test through `qemu-aarch64-kernel`).

## sdhci_test

`tests/sdhci_test.cpp` (linux-gcc, linux-clang, linux-asan): every case runs over the
register model (`tests/sim_sdhci.hpp`) and fails on any register access the core would
refuse or any controller or card rule broken.

- Initialization and its failures; both clock dividers.
- The block contract suite for SDHC and SDSC cards over the controller; multi-block
  transfers.
- High speed: raised and taken back with the SD clock stopped, by the capabilities or a
  given clock, the block contract at 50 MHz; refused before init and after shutdown.
- Every error mapping (command and data timeouts, CRC errors, removal); cancellation.
- A stuck inhibit failed at `inhibit_limit` (not before); the interrupt line.
- Shutdown and the requests after it (closed at once, also through `sd::card`).
- Stale status before a command; an early Transfer Complete (the model's
  `end_transfer_after`); the DAT line reset after a canceled read (the model's
  `dat_busy()`).

## sdhci_sdio_test

`tests/sdhci_sdio_test.cpp`: `sdio::bus` over the driver with its SDIO option, over the
same register model with the simulated SDIO card in its slot. The model gives the spare
bytes of a block's last word a value no card sent, does not let a write clear the card
interrupt, and has the interrupt in 4-bit mode only with the clock on and no data moving.

## sdhci_status_fuzz

Raises hostile status bits while requests run.

## QEMU

On QEMU raspi3b: `rpi_3b_sd_qemu` and `rpi_3b_no_card_qemu`.
