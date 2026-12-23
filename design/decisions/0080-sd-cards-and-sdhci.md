# 0080: SD cards: a portable card driver over a host-controller concept, the SDHCI first

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-12
- Phase: 13b
- Governs: `examples/web-app/`, `hal/bcm2835/`, `hal/sdhci/`, `libraries/storage/sd/`,
  `platforms/aarch64-kernel/`, `platforms/rpi-3b/`

## Context
Phase 13b lists "SDHOST and the Arasan SDHCI" for the Raspberry Pi boards and "the SD card
protocol under `block`, on sdhci-pci and on raspi3b". The BCM2837 has two SD controllers:
the Broadcom SDHOST (`brcm,bcm2835-sdhost`, at 0x7e202000) and an Arasan SD Host
Controller (`brcm,bcm2835-sdhci`, the "EMMC" block at 0x7e300000). The Linux Pi 3B tree
gives the card to SDHOST and the Arasan block to the Wi-Fi chip; the downstream `mmc`
overlay gives the card to the Arasan block instead (GPIO 48 to 53 at ALT3). QEMU 11.1.4's
`raspi3b` routes its one card by the GPIO function of those pins: to the SDHCI unless they
are set to ALT0, which selects SDHOST (`hw/gpio/bcm2835_gpio.c`).

Constraints: drivers in `hal/` over an explicit bus (decision 0025), the `io::block_device`
contract suite, freestanding profiles, pay-for-use, and the fuzzing rule (responses and
controller status are device input).

Read for this record: SD Physical Layer Simplified Specification 9.10 (initialization,
commands, R1 status, OCR, CSD versions 1 and 2, CID, the busy and stop rules), SD Host
Controller Simplified Specification 4.20 (register map, clock divider of versions 2 and
3, the command and data sequences, error recovery), the BCM2835 ARM Peripherals manual
(the EMMC block, GPIO function select), and QEMU 11.1.4's `hw/sd/sdhci.c`, `hw/sd/sd.c`,
`hw/sd/bcm2835_sdhost.c` and `hw/arm/bcm2835_peripherals.c` (behaviour reference only, no
code taken).

## Alternatives
Which controller serves the 3B's card:
1. **SDHOST.** What the stock Linux tree does. Its register interface is documented only
   by the Linux driver and QEMU's model; nothing else in the project's targets uses it.
2. **The Arasan SDHCI.** A standard SD Host Controller with a public specification: the
   same driver serves QEMU's `sdhci-pci` (x86-64 and AArch64 `virt`), the BCM2711's
   EMMC2, the ZynqMP's controllers and most SoCs. QEMU routes the card to it by default.
   Its BCM2835 quirks (32-bit accesses only, no card detect, no base clock in the
   capabilities) are a few options.
3. **Both now.** Twice the work before either is needed by a composition.

Where the card protocol lives:
1. **In each controller driver.** Duplicates the protocol (init, CSD, stop and busy rules)
   per controller.
2. **A portable `sd` library** with the protocol, the register parsers and the card as an
   `io::block_device`, generic over an `sd::host_controller` concept (submit a command
   with an optional block transfer, poll, clock, bus width, card present), with a
   simulated card and host for its tests; controllers in `hal/`.

## Decision
- `libraries/storage/sd` (`vtr::sd`, portable, header-only) holds the protocol and
  `sd::card<Host, Timers>`, an `io::block_device` with a queue depth of one, 512-byte
  blocks, no volatile cache and native FUA. Requests are callback-completed `sd::request`
  objects (an intrusive hook, no allocation); `sd::submit` awaits one.
- `hal/sdhci` (`vtr::sdhci`, driver, header-only) is the SD Host Controller, programmed
  I/O through the buffer data port, with only 32-bit register accesses so the BCM2835's
  block works unchanged; `options` carries the base clock (from the tree's clock on the
  BCM2835) and a broken card detect.
- The 3B's card is served by the Arasan SDHCI: the composition sets GPIO 48 to 53 to
  ALT3, as the `mmc` overlay does. SDHOST is not written now; the phase item stays
  `partial: SDHOST` until a board needs it (one whose card is only on SDHOST).
  Changed 2026-12-23: SDHOST is written (`hal/bcm2835`'s `sdhost.hpp`, a second
  `sd::host_controller`, programmed I/O), because an image that wants both the card and
  Wi-Fi needs the Arasan block for the Wi-Fi chip. The web application's card stays on the
  Arasan block.

## Consequences
- One controller driver covers raspi3b now and sdhci-pci, the Pi 4's EMMC2 and the
  ZynqMP later (each a composition, not a new driver).
- A 3B composition that wants Wi-Fi on the Arasan block (it never has, here) would need
  SDHOST for the card.
- Programmed I/O costs a CPU word access per 4 bytes; SDMA or ADMA2 is a later addition
  behind the same driver (an option, not a second driver).
  Changed 2026-12-23: ADMA2 is written, an option of the host's bus type
  (`hal/sdhci`'s `adma2.hpp`), so that a host without it stays as it was.
- High-speed and UHS modes (CMD6 switch, 1.8 V signalling, tuning) and SDIO are not
  covered; cards run at default speed (25 MHz, 4-bit).
  Changed 2026-12-23: SDIO is decision 0219. High speed (50 MHz by CMD6) is a type of its
  own, `sd::high_speed_card` over a controller that is an `sd::high_speed_host`, so that an
  image with `sd::card` has none of it. It falls back to default speed for a card that
  fails the switch or three requests in a row. `hal/sdhci` is such a controller; SDHOST is
  not yet. UHS stays out.

## Evidence
`sd_test` and `sdhci_test` (the block contract suite over the simulated card, alone and
behind the SDHCI register model); `rpi_3b_sd_qemu` (QEMU raspi3b reads and checks a
patterned card and writes two blocks back) and `rpi_3b_no_card_qemu`. High speed: the
`sd high speed` cases of `sd_test` and `sdhci_test`'s, and `rpi_3b_sd_qemu`, whose card
runs at 41.7 MHz.
