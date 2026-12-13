# xhci tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/xhci/tests/mutations.json`).

## xhci_test

`tests/xhci_test.cpp` and `tests/xhci_error_test.cpp`: 50 cases over the register model
`tests/sim_xhci.hpp`, which checks the driver's rings, contexts, commands and data
toggles against its own reading of xHCI 1.2 and records every violation (a fixture,
`tests/fixture.hpp`, fails on any).

- Bring-up and its refusals and bounded waits; USB 2 and 3 enumeration at every speed and
  with PSIs; 64-byte contexts; scratchpads; the legacy handoff.
- The CDC-ECM packet contract at super, high and full speed; frames of every size; ring
  wrap; TRBs across 64 KiB lines; short packets in multi-TRB TDs.
- Reconfiguration; Evaluate Context; hubs one and two deep with TTs; a HID keyboard.
- In `xhci_error_test.cpp`: stalls, babble, transaction and buffer errors, cancellation
  races, stray and forged events, event ring wrap, failed commands, the command limit,
  HSE, slot and ring exhaustion, DMA refusal and detach mid-transfer.

## xhci_event_fuzz

Hostile transfer, command and port events against a driver with transfers in flight
(seed corpus in `fuzz/corpus/`).

## QEMU

`qemu-xhci` on `virt` (`-p qemu-aarch64-kernel`):

- `kernel_xhci_net_virt_qemu`: usb-storage at super speed with a 512-byte EP0, usb-net
  at full speed, ARP to 10.0.2.2;
- `kernel_xhci_kbd_virt_qemu`: usb-kbd, keys typed through the monitor;
- `kernel_xhci_hub_virt_qemu`: usb-net behind usb-hub;
- the footprint checks `kernel_xhci_footprint` (the PCI demo has no xHCI code),
  `kernel_xhci_dwc2_footprint` and `kernel_xhci_demo_footprint`.

## Mutations

The README listed 27 mutations, all killed by `xhci_test`; its prose names 26 distinct
ones, which are the 26 entries of `mutations.json`.
