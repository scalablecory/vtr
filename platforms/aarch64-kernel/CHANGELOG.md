# Changelog: aarch64-kernel

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `raspberry_pi_start_up` (`vtr/platform/raspberry_pi.hpp`): a program on a Raspberry Pi 3
  that is this platform's image includes its start-up (decision 0273).
- Every image names the frames of its panics and of `print_trace()` itself, from its
  function-name table (decision 0107 item 10), unless it says `NO_TRACE_NAMES`:
  `tools/image-builder/kernel_names.py` appends the table to the `.img` after the bss and
  counts it in the header's image size, which `entry.cpp` now takes as the image's end.
- An exception that nobody catches is printed, `uncaught TYPE: TEXT`, before the panic
  (decision 0257 item 20).
- `print_trace()`, and a crash's trace with the function that failed and its callers, as
  on `aarch64-uefi` (decision 0257 items 12 to 15).
- `bind_irq` also takes a source with a gate of the program's own over `rearm_irq`.
- `kernel_guides_desk_qemu` boots `raspberry-pi`'s example: its card slot and USB port.
- `kernel_guides_library_qemu` boots its example with the network: an address by DHCP and
  web requests over QEMU's USB adapter, typed on a keyboard on the same hub.
- `kernel_guides_card_log_qemu`, `kernel_guides_strange_card_qemu` and
  `kernel_guides_note_qemu` boot the files of the guides of `sdhci` and `usb`.
- `pci_devices.hpp`: `pci_devices()`, the machine's PCI as a `pci::host` (decision 0246).
- Breaking: `bind_irq` and `pci_bind_intx` take the program's `platform::interrupt_source`
  first, new, whose `wait` unmasks its line on the GIC and on the Pi's controller (decision
  0237). A driver no longer calls `rearm_irq` before it waits.
- The two bus demos set `restart_may_become_stop_start`, which QEMU's I2C controller needs
  and most real boards should not have.
- The board code of the libraries' usage guides, booted as it is:
  `kernel_guides_virt_qemu` (`devicetree`, `pci`, `regs`, `xhci`, `arm`, `aarch64`) and
  `kernel_guides_raspi3b_qemu` (`i2c`, `spi`, `gpio`, `usb`, `bcm2835`).
- USB sticks (decision 0232): `kernel_usb_storage_demo` and `kernel_xhci_storage_demo`,
  with `demo/storage_check.hpp`, which writes only to a stick that its owner marked with a
  text at its start; `kernel_xhci_storage_pull_demo`; their 13 QEMU tests, and two
  footprint gates.
- For a Pi 3B (13k's check sheet): `kernel_usb_kbd_demo` has the firmware power the USB
  block, looks for the keyboard on every port of the hub, and prints its split counts;
  `kernel_usb_hotplug_demo` with `kernel_usb_hotplug_raspi3b_qemu` watches the hub's ports;
  the SD card demo reads a card without the test pattern twice and does not write it; the
  bus demos wait out a real EEPROM's write.
- `demo/sd_pci_demo.cpp` with `kernel_sd_pci_virt_qemu` and `kernel_sd_pci_footprint`: an
  SD card behind `sdhci-pci`, by ADMA2. `qemu_run.py --sd-pattern` gives virt the card as
  the drive `sd0`.
- `demo/bus_irq_demo.cpp` with `kernel_bus_irq_raspi3b_qemu`: the interrupt lines of
  the BCM2835's BSC and a DMA channel, and SPI0 with a flash (decision 0215).
- `mapped_page_sizes`, as on `x86_64-uefi`; `kernel_paging_*_qemu` checks it against the
  page tables on all four machines.
- The GEM, USB and xHCI demos catch what their packet device throws (decision 0096,
  `demo/catching.hpp`): the kind and code are printed and the image fails. Their QEMU
  tests check a refused frame and a refused receive (and on the GEM, a receive after
  `shutdown()`) are caught.
- PCI Express (phase 13f, decision 0090): `board::find_pci_host` and `src/pci.cpp`
  (`pci_host`, `pci_config` with the ECAM mapped on first use, `pci_bridge`,
  `pci_resources`, `pci_bind_intx`, `pci_dma`); `boot_info` loses its ECAM fields.
  `demo/pci_demo.cpp` with `kernel_pci_virt_qemu`, `kernel_pci_aer_virt_qemu` and
  `kernel_pci_footprint`; `kernel_validate` enumerates and lists each port's link.
  `qemu_run.py --monitor` multiplexes the console with QEMU's monitor.

- GEM review fixes (`plan/reviews/2026-12-12-p13b-gem-phy.md`): `board::find_gem` (the
  first enabled GEM, its `phy-handle` and `pclk`) for the GEM demo and the web app
  (P13BG-3); `board::rng_seed` refuses one byte repeated and `board::wipe_seed` is
  tested (P13BG-11); `zcu102.dts` says QEMU fills the rng-seed placeholder and gives the
  GEMs a pclk (P13BG-2, 8).
- 13b review fixes: `/memreserve/` and `/reserved-memory` kept out of the memory provider
  (`board::each_free`, P13B-3); spin-table release addresses checked and cpu nodes
  listed twice started once (`board::startable_cores`, P13B-11); a DSB orders the
  doorbell's mailbox clear (P13B-5); `bind_irq` marks a line only once it is enabled.
- Phase 13b (decision 0059): every core (`cores`, `start_cores`, `interrupt_core`) by
  the tree's enable-method, spin table on the Pis and PSCI on virt and xlnx-zcu102; the
  inter-core doorbell (SGI 0, the BCM2836 mailbox on raspi3b); `bind_irq` and
  `rearm_irq` for GIC SPIs (raspi4b, virt, xlnx-zcu102). Demos: the coherent-memory test
  on four cores, the PL011 console as an interrupt-driven byte stream.

- First version (decision 0050): an arm64 Image entered as the Raspberry Pi firmware
  enters `kernel8.img`, on QEMU raspi3b, raspi4b, virt and xlnx-zcu102; the board
  validation image; the BCM2835 drivers (`hal/bcm2835`) and the Cadence UART
  (`hal/cadence`) composed from the device tree.
