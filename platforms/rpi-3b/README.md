# rpi-3b

Status: experimental (0.1.0). Decision 0070. How far each function of the board has come:
[its support page](../support/rpi-3b.md).

Names: images `web_app_rpi_3b`, `web_app_rpi_3b_test`, `web_app_rpi_3b_lan`, `rpi_3b_bench`,
`rpi_3b_sd`, `rpi_3b_sdhost`.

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
- `web_app_rpi_3b`: the shipped image (the greeting only). Like every image here it
  carries its function-name table (decision 0107 item 10, as `aarch64-kernel` says), so a
  panic names its frames: 29,439 bytes.
- `web_app_rpi_3b_test`: with the test services (TCP discard, chargen, `/stats`).
- `rpi_3b_bench`: ARP exchanges through the hub and the function, timed in the guest.
- `rpi_3b_sd`: the SD card through the Arasan SDHCI (`hal/sdhci`, `libraries/storage/sd`,
  decision 0080), the card pins (GPIO 48 to 53) set to ALT3 as the `mmc` overlay does; it
  identifies the card, raises it to high speed (41.7 MHz of the 250 MHz clock), reads and
  checks blocks, writes two and reads them back.
- `rpi_3b_sdhost`: the same demo with the card on SDHOST (`hal/bcm2835`, the pins at ALT0),
  which leaves the Arasan controller free for the Wi-Fi chip. On a board it needs the core
  clock held still in config.txt (`hal/bcm2835/README.md`, "Known hazards").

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
- **Recovery after a USB loss re-enumerates the whole bus**. The
  supervisor looks every 250 ms (the root port, and the function's hub port status);
  after a loss it tears the ECM device down and, every second, resets the root port and
  enumerates the hub and its ports until the function is up again; DHCP and mDNS see the
  link go down and come up. A function with another MAC address is not taken (the
  network stays down until the original is back). Hazards: `libraries/platform/usb`
  README.
- **Sends have a 2 s deadline**: a function that never takes data
  does not keep the transmit slots (`ecm.tx_timeouts` in `/stats`).
- **A full-speed function behind the LAN9514 is refused.** The board's hub is high
  speed and the image does not select the driver's split transactions (`dwc2::splits`,
  decision 0231), so only a high-speed CDC-ECM adapter works there (QEMU's hub is full
  speed, which is why `usb-net` works on raspi3b).
- **Untested on the board** (phase 15): the USB power domain is switched on through the
  firmware mailbox before the controller is touched (QEMU answers the call); the device's
  connect is waited for up to 2 s after power-on (`root_connect_limit`) and debounced
  100 ms; a channel that never reports its halt after a port loss is given up after
  `halt_polls` reads (`hal/dwc2` README "Known hazards").
- **QEMU's usb-net reports no link changes** (as on the Zero 2 W).

## Not supported

Writes to the SD card or a file system on it in the web application (`rpi_3b_sd` writes),
Wi-Fi and Bluetooth, a full- or low-speed function behind the board's hub, more than one
function behind the hub (a lost one is looked for again on every port, the first ECM
function taken), TLS, IPv6.

## Verification

- On QEMU raspi3b: `m1_rpi_3b` and `m1_rpi_3b_shipped` (DHCP, mDNS, HTTP and ping over
  usb-net behind a usb-hub, and the boot read of a patterned SD card);
  `rpi_3b_no_function_qemu` and `rpi_3b_empty_hub_qemu` (no function found);
  `rpi_3b_sd_qemu` and `rpi_3b_no_card_qemu` (the SD card demo), `rpi_3b_sdhost_qemu`
  (the same on SDHOST).
- Footprint gates `rpi_3b_footprint` and `rpi_3b_lan_footprint`.
- Simulated twins: `m1_sim_rpi_3b` and its fault matrix, full transmit path and USB loss;
  `m1_sim_rpi_3b_lan` (the LAN9514 build); `rpi_3b_sd_sim` (the SD demo's, on
  each controller).
- USB recovery and the hub's port loop are `usb_test`'s (not on QEMU, whose DWC2 model
  asserts when usb-net is unplugged).
- What each test checks, and what the twins do not cover, is in `tests/README.md`; the
  mutation specs (the SD phase and the card pins' routing) are in `tests/mutations.json`.

## Benchmarks

`rpi_3b_bench_qemu`: mean ARP round trip through usb-hub and usb-net (TCG; a ceiling,
not a board's figure). Numbers to be recorded on a quiet machine.
