# rpi-zero-2w

Status: experimental (0.1.0). Decision 0070. How far each function of the board has come:
[its support page](../support/rpi-zero-2w.md).

Names: images `web_app_rpi_zero_2w`, `web_app_rpi_zero_2w_test`, `rpi_zero_2w_bench`.

The Raspberry Pi Zero 2 W as a board composition: the M1 web application (DHCPv4, mDNS,
HTTP/1.1 with a greeting and uptime) as an arm64 kernel image on the aarch64-kernel
platform, its network a USB CDC-ECM function on the BCM2837's DWC2 OTG port, which the
image drives as a host with the function on it directly (no hub). It runs on QEMU's
`raspi3b` (the same SoC; QEMU has no Zero 2 W machine) with `usb-net` on the root port.
It is the same silicon as `platforms/rpi-3b` composed as another board: the difference
is the hub, which this image does not link.

- One source with the 3B: `examples/web-app/rpi.cpp` (`VTR_WEB_APP_BOARD_RPI_ZERO_2W`).
- `web_app_rpi_zero_2w`: the shipped image (the greeting only).
- `web_app_rpi_zero_2w_test`: with the test services (TCP discard, chargen, `/stats`).
- `rpi_zero_2w_bench`: ARP exchanges over the USB function, timed in the guest.

The controller's address, interrupt and DMA window come from the tree; the platform
(`platforms/aarch64-kernel`) does the rest. Build and run with the `qemu-aarch64-kernel`
preset (`tools/check.py test -p qemu-aarch64-kernel m1_rpi_zero_2w`). Each image carries
its function-name table (decision 0107 item 10, as `aarch64-kernel` says), so a panic
names its frames: 27,966 bytes in `web_app_rpi_zero_2w`.

Untrusted input: none of its own (the network and USB input is parsed by netstack, dhcp, mdns, http, usb and dwc2, each fuzzed by its own targets)
Footprint gate: `rpi_zero_2w_footprint`

## Ownership, interrupts, allocation

- Buffers are fixed pools in `.bss` (connections, responses, mDNS, DHCP, transmit,
  receive, reassembly, USB request scratch); coroutine frames come from the platform's
  default pool. Nothing else allocates.
- The DWC2 interrupt (BCM2835 bank 1 line 9) wakes the event loop; the driver is polled
  from it and the level-triggered line re-armed after. The ECM function's notification
  endpoint is read every 100 ms, and link changes reach DHCP and mDNS within 250 ms.
- DMA goes through a non-coherent domain over the tree's `dma-ranges` (RAM at bus address
  0xc0000000), with cache maintenance per stage.

## Known hazards

- **QEMU's usb-net reports no link changes.** The link handling (ECM notifications to
  DHCP and mDNS) is tested in `usb_test` only, not end to end.
- **The hardware has no USB host on its own.** On a real Zero 2 W the OTG port needs an
  OTG adapter and a powered function; the gadget-mode alternative (the Pi as the USB
  device) is not implemented.
- **Recovery after a USB loss**: the supervisor looks at the root port
  every 250 ms; after a disconnect or a port disable it tears the ECM device down and,
  every second, resets the port and enumerates until the function is up again (DHCP and
  mDNS see the link go down and come up). A function with another MAC address is not
  taken. Hazards: `libraries/platform/usb` README.
- **Sends have a 2 s deadline**: a function that never takes data
  does not keep the transmit slots (`ecm.tx_timeouts` in `/stats`).
- **Untested on the board** (phase 15): the USB power domain is switched on through the
  firmware mailbox before the controller is touched (QEMU answers the call); the device's
  connect is waited for up to 2 s after power-on (`root_connect_limit`) and debounced
  100 ms; a channel that never reports its halt after a port loss is given up after
  `halt_polls` reads (`hal/dwc2` README "Known hazards").

## Not supported

The board's Wi-Fi (CYW43438 over SDIO), the SD card, gadget mode on the OTG port, a
hub (see `platforms/rpi-3b`), TLS (no TLS image for this board yet), IPv6.

## Verification

- `m1_rpi_zero_2w`, `m1_rpi_zero_2w_shipped` (netns, QEMU raspi3b, usb-net on a tap):
  DHCP from dnsmasq, mDNS resolution, HTTP twice with the uptime advancing, a 404, 405
  and 501, ping; the shipped image serves no test service.
- `rpi_zero_2w_no_function_qemu`: without a USB function the image powers the USB domain
  through the firmware, waits for a connect, reports that none came and stops.
- Recovery after a USB loss: `usb_test` and `dwc2_test` run the composition's
  `root_path` and supervisor (not on QEMU, whose DWC2 model asserts when usb-net is
  unplugged).
- Footprint gate `rpi_zero_2w_footprint`.
- Simulated twin `m1_sim_rpi_zero_2w` (the image's composition over the DWC2 register
  model, with fixed seeds): bring-up, the fault matrix, `_stats`, `_idle`, `_long`, the
  driver-path shortages and `_usb_loss`.
- What each test checks, and how the twin differs from the image, is in
  `tests/README.md`.

## Benchmarks

`rpi_zero_2w_bench_qemu`: mean ARP round trip over usb-net with QEMU's user network
(TCG; a ceiling for the driver path, not a board's figure). No numbers yet: they go here,
with the machine and its load, once it runs on a quiet machine (the `measure` skill).
