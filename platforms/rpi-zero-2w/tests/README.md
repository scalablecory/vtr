# rpi-zero-2w tests

The evidence behind the Verification summary in `../README.md`. The composition's
mutation runs were not recorded; there is no `mutations.json` yet.

## On QEMU raspi3b

- `m1_rpi_zero_2w`, `m1_rpi_zero_2w_shipped` (netns, usb-net on a tap): DHCP from
  dnsmasq, mDNS resolution, HTTP twice with the uptime advancing, a 404, 405 and 501,
  ping; the shipped image serves no test service.
- `rpi_zero_2w_no_function_qemu`: without a USB function the image powers the USB domain
  through the firmware, waits for a connect, reports that none came and stops.

## In the USB and DWC2 tests

Recovery after a USB loss: `usb_test` (unplug mid-transfer, repeated flaps, a function
that comes back different) and `dwc2_test` over the register model run the composition's
`root_path` and supervisor. Not on QEMU: unplugging usb-net (`device_del`) makes QEMU
11.1.4's DWC2 model assert (`usb_ep_get`, a channel still retried after a NAK).

## Footprint gate

`rpi_zero_2w_footprint`: no hub driver, no GEM, virtio or Intel NIC code; the DWC2 host,
ECM and the stack present.

## Simulated twin

`m1_sim_rpi_zero_2w` (`examples/web-app/sim/board_rpi.hpp`, defined in
`examples/web-app/CMakeLists.txt` beside the other twins): the image's composition
(`examples/web-app/rpi_app.hpp`: pools, the ECM device and `ecm_supervisor`, the stack,
DHCP, the app, the link watch; and `rpi_usb.hpp`), compiled by the image and the twin
alike, over the DWC2 driver against its register model, on the simulated segment with
fixed seeds. `m1_sim_rpi_zero_2w_usb` (bring-up as the image does it), the fault matrix
(`m1_sim_rpi_zero_2w` and `_<row>`, a cable pull reported by ECM notifications),
`_stats`, `_idle`, `_long` and the driver-path shortages (`examples/web-app/README.md`,
the boards' twins). `_usb_loss` unplugs the function from the root port and plugs it back
(the supervisor recovers it).

What differs from the image: the twin services the controller every pass, DMA without
cache maintenance, heap coroutine frames, the counter dump to no serial line, no power
domain or tree (`sim/board_rpi.hpp`'s header).
