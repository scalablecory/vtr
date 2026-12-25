# aarch64-kernel tests

The evidence behind the Verification summary in `../README.md`. Mutations:
`mutations.json` (the demos' catches of a packet device's failures, and which USB sticks
are written); other mutation runs were not recorded.

## On QEMU 11.1.4 (TCG)

- `kernel_validate_{raspi3b,raspi4b,virt,zcu102}_qemu`: the validation image: CPU ID
  registers, the tree's description, PCI on virt enumerated with each port's link, SD and
  USB controller IDs, the firmware's answers on raspi3b, the entropy source; on zcu102
  also the PHY's ID and `entropy: rng-seed`.
- `kernel_bcm_raspi3b_qemu`. QEMU's raspi4b wires no BCM2835 GPU line (the system timer)
  to its GIC, so `kernel_bcm_*` runs on raspi3b only.
- `kernel_pci_virt_qemu` and `kernel_pci_aer_virt_qemu` (`demo/pci_demo.cpp`):
  assignment over root ports, bridges and a switch checked against the registers, INTx,
  MSI and MSI-X from an e1000e, a secondary bus reset and restore, an injected AER error.
- `kernel_sd_pci_virt_qemu` (`demo/sd_pci_demo.cpp`): an SD card behind `sdhci-pci`, read,
  checked and written by ADMA2, its interrupt by INTx.
- `kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
  `kernel_poweroff_raspi3b_qemu`, `kernel_runtime_bench_qemu`.
- Every core on all four machines: `kernel_smp_*_qemu`, `kernel_doorbell_*_qemu`,
  `kernel_coherence_*_qemu` (`demo/coherence_demo.cpp`: an atomic counter, a
  spinlock-protected counter and 300 barrier rounds over shared and per-core cache lines,
  no mismatch). With EL2 (`virtualization=on`): `kernel_smp_virt_el2_qemu` and
  `kernel_smp_zcu102_el2_qemu` (PSCI starts the cores at EL2).
- `kernel_paging_{raspi3b,raspi4b,virt,zcu102}_qemu`
  (`../../uefi-common/demo/paging_demo.cpp`): `memory()` and the system pages pass the
  provider and paging contracts, and every chunk left is mapped by an entry of at least
  2 MiB, read from the tables TTBR0_EL1 names.
- `kernel_gheap_{raspi3b,virt,zcu102}_qemu` (`../../uefi-common/demo/gheap_demo.cpp`):
  50,000 blocks of the general heap come and go undamaged, the mappings stay as large, and
  all the memory goes back. Not on raspi4b, where QEMU has no entropy source for its keys.
- `kernel_console_stall_zcu102_qemu` (`../../uefi-common/demo/console_stall_demo.cpp`):
  nobody reads the console, the Cadence UART, for 3 s; one write waits for 100 ms and the
  rest do not, then a line says what was lost, and a panic that nobody hears still ends the
  image. Not on the other machines: QEMU's PL011 and mini UART hold the CPU in the write.
- Wired interrupts through `bind_irq`: `kernel_uart_{raspi3b,raspi4b,virt}_qemu` (the
  console PL011 as an interrupt-driven byte stream in loopback, `demo/uart_demo.cpp`);
  `kernel_uart_input_{raspi3b,raspi4b,virt,zcu102}_qemu` (a line typed on the host,
  `qemu_run.py --input`, read through the receive interrupt);
  `kernel_uart_bulk_{raspi3b,raspi4b,virt}_qemu` (a 600-byte burst from the host fills
  the receive ring unread, then 2000 bytes go out by the transmit interrupt and the burst
  is read).
- `kernel_level_spi_virt_qemu` (`demo/level_spi_demo.cpp`): four alarms of virt's PL031, a
  level-sensitive SPI that the handler masks, each taken by a task that only waits on
  `aarch64::interrupt_source`; `kernel_bcm_raspi3b_qemu` shows the same of the Pi's controller.
- The Cadence GEM on xlnx-zcu102: `kernel_gem_zcu102_qemu` (`demo/gem_demo.cpp`: the
  packet contract with the PHY in loopback, frames by interrupt on GIC SPI 57, 67 frames
  around rings of 32, a frame over the MTU refused and a receive after `shutdown()`
  caught as `state_conflict` (`closed`)) and the M1 web app
  (`examples/web-app/kernel.cpp`, `m1_kernel_zcu102`).
- The demos that drive a packet device themselves (`gem_demo.cpp`, `usb_demo.cpp`,
  `xhci_demo.cpp`) do it through `demo/catching.hpp`, which catches what the device
  throws, prints its kind and code, and fails the image; `kernel_usb_raspi3b_qemu` and
  `kernel_xhci_{net,hub}_virt_qemu` show a refused frame and a refused receive caught
  before their ARP exchange.
- A USB boot keyboard typed on through QEMU's monitor (`demo/typing.hpp`): over the DWC2 on
  the root port and behind a hub (`kernel_usb_kbd_raspi3b_qemu`,
  `kernel_usb_kbd_hub_raspi3b_qemu`), over xHCI (`kernel_xhci_kbd_virt_qemu`). The DWC2
  image's driver has split transactions and makes none, since QEMU's hub is full speed.
  Behind the hub a tablet is on port 1 and the keyboard on port 3, so the ports are walked.
- `kernel_usb_hotplug_raspi3b_qemu`: the hub watcher over the DWC2 sees one keyboard plugged
  in and another pulled out, from the hub's status-change endpoint.
- The board examples of the libraries' usage guides, linked as they are:
  `kernel_guides_virt_qemu` (`demo/guides_demo.cpp`: `devicetree`, `pci`, `regs`, `xhci`,
  `arm` with barcodes that the test types, and `aarch64`, which ends the program in the
  report of a null pointer) and `kernel_guides_raspi3b_qemu` (`demo/guides_pi_demo.cpp`:
  the board and its heat from QEMU's firmware, a count in QEMU's EEPROM, its flash chip's
  identity, a lamp's pin and a button armed, a word typed on a USB keyboard). Three more,
  over a program's own gate on the interrupts: `kernel_guides_sd_qemu` and
  `kernel_guides_no_sd_qemu` (`sdhci`, with a card and without), `kernel_guides_usb_qemu`
  (`dwc2`) and `kernel_guides_desk_qemu` (`raspberry-pi`: the card in the slot, and a line
  typed on a keyboard behind a hub). `kernel_guides_cadence_qemu` is `cadence`'s, on the
  ZCU102. Two keep files with `fat::drive`, on a medium that carries the owner's mark and
  gets a file system first: `kernel_guides_card_log_qemu` (`sdhci`, two starts counted on
  one card) and `kernel_guides_note_qemu` (`usb`, a typed note kept on a stick behind a
  hub and read again, after a first start of the port that made the file system).
  `kernel_guides_strange_card_qemu`: a card without the mark is as before, every byte.
  `kernel_guides_library_qemu` (`raspberry-pi`): `pi::network_socket` with QEMU's
  `usb-net` adapter, not the chip of a real Pi, beside a keyboard on one hub. QEMU's DHCP
  server gives an address, and `tests/library_server.py` answers two web requests for the
  numbers that the test types: one page that it knows, and one that it does not.

## Footprint gates

- `kernel_footprint`: no UEFI, x86 or ACPI code in the image.
- `kernel_pci_footprint`: an image that does not use PCI links none of it.
- `kernel_sd_pci_footprint`: the SD card's image has ADMA2 and no other SD or USB
  controller; `rpi_3b_footprint` refuses ADMA2 in the Pi 3B's web app.

## On the host

- `aarch64_kernel_board_test` (`tests/board_test.cpp`): `describe` on the four machines'
  trees; reservations cut out of free memory; release addresses and duplicate cpu nodes.
- `dts2dtb_test`: the tree compiler's expressions and `/memreserve/`.
