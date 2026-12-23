# rpi-3b tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json`; their tests are QEMU tests, so each entry names the board's preset
(`qemu-aarch64-kernel`): `tools/mutate.py --spec platforms/rpi-3b/tests/mutations.json`.

## On QEMU raspi3b

- `m1_rpi_3b`, `m1_rpi_3b_shipped` (netns, QEMU raspi3b, usb-hub and usb-net on a tap):
  DHCP, mDNS, HTTP, ping, as `m1_rpi_zero_2w`; with a 4 MiB patterned card in the slot,
  the image's line with the card's size and the digest of its first 8 blocks, computed by
  the test from the card image. Without the SD phase, or with the card pins left where
  QEMU gives the card to SDHOST, it fails.
- `rpi_3b_no_function_qemu`, `rpi_3b_empty_hub_qemu`: without a hub, or with a hub and
  nothing on it, the image reports that no function was found and stops (the first also
  checks the firmware powered the USB domain).
- `rpi_3b_sd_qemu` (a 4 MiB patterned card from `qemu_run.py --sd-pattern`): an SDSC v2
  card of 8192 blocks at 25 MHz on a 4-bit bus, 337 blocks read one, eight and 128 at a
  time and checked, two written and read back; `rpi_3b_no_card_qemu`: without a card the
  image says so and stops. With the pins at ALT0 QEMU gives the card to SDHOST and the
  test fails.
- `rpi_3b_sdhost_qemu`: the same checks with the card on SDHOST, its pins at ALT0. It is
  the one check of that driver's register layout by something other than its own model;
  QEMU ends each command at once and has no clock, no CRC and no late FIFO.

## In the USB library's tests

- The port loop (`hub_device::enumerate_port`, a failed device's port disabled so it
  cannot hide the next one) is `usb_test` "a device failing enumeration does not hide the
  next port".
- Recovery after a USB loss: `usb_test` "a function behind a hub comes back after port and
  hub losses" and "a loss with nothing in flight" run the composition's `hub_path` and
  supervisor. Not on QEMU: unplugging usb-net (`device_del`) makes QEMU 11.1.4's DWC2
  model assert (`usb_ep_get`, a channel still retried after a NAK).

## Footprint gates

- `rpi_3b_footprint`: the hub driver and the SD card's drivers present; no GEM, virtio,
  Intel NIC or LAN95xx code.
- `rpi_3b_lan_footprint`: the LAN9514 build holds the LAN95xx driver, the hub and the SD
  card driver; no CDC-ECM, GEM, virtio or Intel NIC code.

## Simulated twins

- `m1_sim_rpi_3b` (`examples/web-app/sim/board_rpi.hpp`, defined in
  `examples/web-app/CMakeLists.txt` beside the other twins): the image's composition
  (`rpi_app.hpp`, `rpi_usb.hpp`) over the DWC2 register model, a four-port hub model
  between it and the function, the LAN9514's own Ethernet function (hal/lan95xx's model)
  on its first port, which the image passes over as it must on a board, and the ECM
  function on its third. `m1_sim_rpi_3b_usb` (the bring-up), the fault matrix
  (`m1_sim_rpi_3b` and `_<row>`, a cable pull reported by ECM), `_stats`, `_idle`,
  `_long` and the driver-path shortages (`examples/web-app/README.md`, the boards'
  twins); `_usb_loss`: the function unplugged from the hub's port and plugged back,
  recovered by the supervisor (and in `m1_sim_rpi_3b_lan_usb_loss` the LAN9514 build's).
  The SD slot is the SDHCI and card models: `_usb` checks the boot read's line and digest
  against the model's blocks, `_stats` the `sd` group, `_no_card` an empty slot
  (reported, the image up all the same). It does not cover the pin routing or the
  interrupt binding (`m1_rpi_3b` does).
- `m1_sim_rpi_3b_lan` (and its `_<row>`, `_stats`, `_idle`, `_long`, `_usb` and
  shortages): the LAN9514 build's twin, the function model on the hub's port 1, the
  cable pulled through the PHY's interrupt.
- `rpi_3b_sd_sim`: the twin of the `rpi_3b_sd` and `rpi_3b_sdhost` images; the demo's
  checks (`platforms/aarch64-kernel/demo/sd_check.hpp`, compiled by both) over the SDHCI
  and the SDHOST register models and an SDSC card model of the QEMU test's shape, with and
  without a card, and a card without the test pattern, which is read twice and not written
  (no QEMU test has one). It does not cover the GPIO routing or the interrupt binding (the
  QEMU test does).
