# rpi-3b

Status: experimental (0.1.0). Decision 0070.

Names: images `web_app_rpi_3b`, `web_app_rpi_3b_test`, `web_app_rpi_3b_lan`, `rpi_3b_bench`,
`rpi_3b_sd`.

The Raspberry Pi 3 Model B as a board composition: the M1 web application (DHCPv4,
mDNS, HTTP/1.1 with a greeting and uptime) as an arm64 kernel image on the aarch64-kernel
platform, its network a USB CDC-ECM function behind the hub on the BCM2837's DWC2 root
port. On the board the hub is the LAN9514's and the Ethernet is the LAN9514's own
(not CDC-ECM); QEMU's `raspi3b` models neither, so on QEMU a `usb-hub` with `usb-net` on
its first port stands in. The image enumerates the hub, powers its ports and brings up
the first CDC-ECM function it finds on them. It also reads its SD card at boot
(`examples/web-app/rpi_sd.hpp`: the Arasan SDHCI with the card pins at ALT3, the card
identified and its first 8 blocks read), prints the card's size and a digest of those
blocks, and reports them in the `sd` counter group; an empty slot is reported and the
image serves all the same.

- One source with the Zero 2 W: `examples/web-app/rpi.cpp` (`VTR_WEB_APP_BOARD_RPI_3B`).
- `web_app_rpi_3b`: the shipped image (the greeting only).
- `web_app_rpi_3b_test`: with the test services (TCP discard, chargen, `/stats`).
- `rpi_3b_bench`: ARP exchanges through the hub and the function, timed in the guest.
- `rpi_3b_sd`: the SD card through the Arasan SDHCI (`hal/sdhci`, `libraries/storage/sd`,
  decision 0080), the card pins (GPIO 48 to 53) set to ALT3 as the `mmc` overlay does;
  it identifies the card, reads and checks blocks, writes two and reads them back.

Build and run with the `qemu-aarch64-kernel` preset (`tools/check.py test -p
qemu-aarch64-kernel m1_rpi_3b`).

Untrusted input: none of its own (the network, USB and SD input is parsed by netstack, dhcp, mdns, http, usb, dwc2, sd and sdhci, each fuzzed by its own targets)
Footprint gate: `rpi_3b_footprint`, `rpi_3b_lan_footprint`

The board's own Ethernet build, `web_app_rpi_3b_lan` (`VTR_WEB_APP_NIC_LAN95XX`): the
same composition over the LAN9514's Ethernet function on the hub's port 1 (`hal/lan95xx`)
instead of CDC-ECM, its address from the tree's `usb424,ec00` node
(`local-mac-address`, as the firmware gives it; a board's chip has no EEPROM). QEMU has
no LAN95xx, so it is not booted: `rpi_3b_lan_footprint` checks it holds the LAN95xx
driver, the hub and the USB supervisor over the LAN95xx device, and none of CDC-ECM
(device or function finder) or another board's NIC, and its twin `m1_sim_rpi_3b_lan`
runs it over hal/lan95xx's function model. A USB loss is recovered from as in the
CDC-ECM build: the same supervisor (`usb::cdc::supervisor`) over the LAN95xx device,
its function found behind the hub by `lan95xx::function_finder`; the twin's `_usb_loss`
unplugs the function from the hub's port and plugs it back.

## Ownership, interrupts, allocation

As `platforms/rpi-zero-2w`: fixed pools in `.bss`, frames from the platform's default
pool, the DWC2 interrupt polled from the event loop and re-armed, DMA through a
non-coherent domain over the tree's `dma-ranges`. The hub's state and its device records
live for the image's lifetime.

## Known hazards

- **The QEMU image does not drive the board's Ethernet.** `web_app_rpi_3b` takes a
  CDC-ECM function (what QEMU has): on a real 3B it finds no network function unless a
  CDC-ECM adapter is plugged into the hub. `web_app_rpi_3b_lan` is the build for the
  board's LAN9514, not booted anywhere yet.
- **The SD card is read once, at boot.** Nothing in the application uses the card
  after; a card inserted later is not seen, and the card's interrupt task stays waiting.
- **Hub changes are watched on the function's port only.** A function first plugged in
  after start-up is not found (the image stops when the bring-up finds none); the hub's
  status-change endpoint is not read.
- **Recovery after a USB loss re-enumerates the whole bus** (review P13BU-11). The
  supervisor looks every 250 ms (the root port, and the function's hub port status);
  after a loss it tears the ECM device down and, every second, resets the root port and
  enumerates the hub and its ports until the function is up again; DHCP and mDNS see the
  link go down and come up. A function with another MAC address is not taken (the
  network stays down until the original is back). Hazards: `libraries/platform/usb`
  README.
- **Sends have a 2 s deadline** (review P13BU-12): a function that never takes data
  does not keep the transmit slots (`ecm.tx_timeouts` in `/stats`).
- **A full-speed function behind the LAN9514 is refused.** The board's hub is high
  speed and split transactions are not supported, so only a high-speed CDC-ECM adapter
  works there (QEMU's hub is full speed, which is why `usb-net` works on raspi3b).
- **Untested on the board** (phase 15): the USB power domain is switched on through the
  firmware mailbox before the controller is touched (QEMU answers the call); the device's
  connect is waited for up to 2 s after power-on (`root_connect_limit`) and debounced
  100 ms; a channel that never reports its halt after a port loss is given up after
  `halt_polls` reads (`hal/dwc2` README "Known hazards").
- **QEMU's usb-net reports no link changes** (as on the Zero 2 W).

## Not supported

Writes to the SD card or a file system on it in the web application (`rpi_3b_sd` writes), Wi-Fi
and Bluetooth, split transactions (a high-speed hub with a
full-speed function), more than one function behind the hub (a lost one is looked for
again on every port, the first ECM function taken), TLS, IPv6.

## Verification

- `m1_rpi_3b`, `m1_rpi_3b_shipped` (netns, QEMU raspi3b, usb-hub and usb-net on a tap):
  DHCP, mDNS, HTTP, ping, as `m1_rpi_zero_2w`; with a 4 MiB patterned card in the slot,
  the image's line with the card's size and the digest of its first 8 blocks, computed by
  the test from the card image. Without the SD phase, or with the card pins left where
  QEMU gives the card to SDHOST, it fails (`tools/mutate.py`).
- `rpi_3b_no_function_qemu`, `rpi_3b_empty_hub_qemu`: without a hub, or with a hub and
  nothing on it, the image reports that no function was found and stops (the first also
  checks the firmware powered the USB domain).
- The port loop (`hub_device::enumerate_port`, a failed device's port disabled so it
  cannot hide the next one) is `usb_test` "review P13BU-1".
- Recovery after a USB loss (review P13BU-11): `usb_test` "a function behind a hub comes
  back after port and hub losses" and "a loss with nothing in flight" run the
  composition's `hub_path` and supervisor. Not on QEMU: unplugging usb-net
  (`device_del`) makes QEMU 11.1.4's DWC2 model assert (`usb_ep_get`, a channel still
  retried after a NAK).
- `rpi_3b_footprint`: the hub driver and the SD card's drivers present; no GEM, virtio,
  Intel NIC or LAN95xx code.
- `rpi_3b_lan_footprint`: the LAN9514 build holds the LAN95xx driver, the hub and the SD
  card driver; no CDC-ECM, GEM, virtio or Intel NIC code.
- `m1_sim_rpi_3b_lan` (and its `_<row>`, `_stats`, `_idle`, `_long`, `_usb` and
  shortages): the LAN9514 build's twin, the function model on the hub's port 1, the
  cable pulled through the PHY's interrupt.
- `rpi_3b_sd_qemu` (QEMU raspi3b with a 4 MiB patterned card from `qemu_run.py
  --sd-pattern`): an SDSC v2 card of 8192 blocks at 25 MHz on a 4-bit bus, 337 blocks
  read one, eight and 128 at a time and checked, two written and read back;
  `rpi_3b_no_card_qemu`: without a card the image says so and stops. The pin routing is
  shown to matter: with the pins at ALT0 QEMU gives the card to SDHOST and the test
  fails (`tools/mutate.py`).
- Simulated twin `m1_sim_rpi_3b` (`examples/web-app/sim/board_rpi.hpp`, defined in
  `examples/web-app/CMakeLists.txt` beside the other twins): the image's composition
  (`rpi_app.hpp`, `rpi_usb.hpp`) over the DWC2 register model, a four-port hub model
  between it and the function, the LAN9514's own Ethernet function (hal/lan95xx's model)
  on its first port, which the image passes over as it must on a board, and the ECM
  function on its third. `m1_sim_rpi_3b_usb` (the bring-up), the fault matrix
  (`m1_sim_rpi_3b` and `_<row>`, a cable pull reported by ECM), `_stats`, `_idle`,
  `_long` and the driver-path shortages (`examples/web-app/README.md`, the boards'
  twins; the full-timer-heap one went with decision 0093); `_usb_loss`: the function unplugged
  from the hub's port and plugged back, recovered by the supervisor (and in
  `m1_sim_rpi_3b_lan_usb_loss` the LAN9514 build's). The SD slot is the SDHCI and card
  models: `_usb` checks the boot read's line and digest against the model's blocks,
  `_stats` the `sd` group, `_no_card` an empty slot (reported, the image up all the same).
  It does not cover the pin routing or the interrupt binding (`m1_rpi_3b` does).
- `rpi_3b_sd_sim`: the `rpi_3b_sd` image's twin; the demo's checks
  (`platforms/aarch64-kernel/demo/sd_check.hpp`, compiled by both) over the SDHCI register
  model and an SDSC card model of the QEMU test's shape, with and without a card. It does
  not cover the GPIO routing or the interrupt binding (the QEMU test does).

## Benchmarks

`rpi_3b_bench_qemu`: mean ARP round trip through usb-hub and usb-net (TCG; a ceiling,
not a board's figure). Numbers to be recorded on a quiet machine.
