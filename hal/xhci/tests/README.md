# xhci tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/xhci/tests/mutations.json`).

## xhci_test

118 cases. `tests/xhci_test.cpp`, `tests/xhci_error_test.cpp`,
`tests/xhci_pages_test.cpp`, `tests/xhci_hub_loss_test.cpp`,
`tests/xhci_configure_test.cpp`, `tests/xhci_quarantine_test.cpp` and
`tests/xhci_restart_test.cpp`: 109 over the register model
`vtr/xhci/testing/sim_xhci.hpp`, which checks the driver's rings, contexts, commands and
data toggles against its own reading of xHCI 1.2 and records every violation. A fixture,
`tests/fixture.hpp`, fails on any, and on a page still held once the driver is gone.

- Bring-up and its refusals and bounded waits; USB 2 and 3 enumeration at every speed and
  with PSIs; 64-byte contexts; the legacy handoff.
- The CDC-ECM packet contract at super, high and full speed; frames of every size; ring
  wrap; TRBs across 64 KiB lines; short packets in multi-TRB TDs.
- Reconfiguration, also under a waiting read; Evaluate Context; hubs one and two deep with
  TTs; a HID keyboard.
- In `xhci_error_test.cpp`: stalls, babble, transaction and buffer errors, cancellation
  races, stray and forged events, event ring wrap, failed commands, the command limit,
  HSE, DMA refusal and detach mid-transfer; whether a failed OUT was taken in part.
- In `xhci_pages_test.cpp`: a device's pages come back over 200 arrivals, and only after
  its Disable Slot completed (a failed one: after the halt); a device refused by the
  allocator, by the domain and by an address out of the controller's reach, with others
  going on and a later one accepted; an endpoint refused alone; rings for all 31 endpoints
  of a device; a controller's slots used up; 127 devices; a device on each of 255 root
  ports; 0, 1, 31 and 1023 scratchpads; `init` without pages at each step; a controller of
  32 address bits at 4 GiB.
- In `xhci_hub_loss_test.cpp`: a hub that leaves between its port's reset and the first
  transfer to the device behind it, with its record free, taken by that device, or not yet
  released.
- In `xhci_configure_test.cpp`: a transfer that ends, or starts, while SET_CONFIGURATION's
  drop is under way; a drop and a reconfiguration that fail; after each, every endpoint
  with a ring of its own. A read that waits, is submitted, is canceled or has part of its
  data when a request resets its toggle; such a request refused or canceled. And one
  Disable Slot, not two, once the driver is wedged.
- In `xhci_quarantine_test.cpp`: a controller that does not halt (after `shutdown()`, a
  host error, the command limit, a failed command, the destructor) and writes late into
  memory that is still its own; the look that finds it halted, `init()` before and after,
  and enumeration anew; each completion code for Disable Slot and Stop Endpoint that does
  or does not prove that DMA stopped.
- In `xhci_restart_test.cpp`: Stop Endpoint answered with Context State. An endpoint that
  starts after its doorbell (`vtr/xhci/testing/late_start.hpp`, from Linux's description
  of real controllers, not from the driver), seen as Stopped and as Running, with data and
  without; one that never settles, at its bound; each endpoint state; events of this
  transfer, of the one before it, and Stopped events; another device, a disconnect, a
  shutdown and a lost completion in the meantime.
- `tests/xhci_caps_test.cpp`: nine over `tests/caps_model.hpp`: a controller that starts
  after `init` gave up, a status of all ones, and seven for a register window that counts
  accesses outside it: doorbells, interrupter 0 and the ports ending at the window's end
  (accepted) and one dword past it (`no_device`), offsets whose end would wrap 32 bits, an
  unaligned CAPLENGTH, a window without the capability registers, and extended
  capabilities and speed IDs cut by the window's end.

## xhci_next_port_test

`tests/xhci_next_port_test.cpp`, 13 cases over the same model.

- `usb`'s next-port contract (`vtr/usb/testing/next_port.hpp`) for two USB 2 root ports,
  two USB 3 ones, two ports of a hub, and a root and a hub port in both orders. The first
  enumeration ends at each request by a stall, an error, silence or a lost answer, of the
  device or the hub, and at each turn by a device pulled out or exchanged for another, a
  cancel or a refused frame; then the other port and the same one give their own devices,
  on USB 2 with one device at address 0 at a time. After a refused frame behind a hub, or
  a hub that breaks, one may stay there while a root port's is enumerated: these programs
  have no `usb::shared_bus`.
- A device exchanged for another at super and high speed, before and after the driver has
  looked: a bulk OUT and a control request to the old one end in `not_connected` and the
  new one gets nothing. The model delivers by port and address, as a bus does.
- A port that the controller turned off while its device is still plugged in.
- A slot that the memory or the controller refuses.
- A root port whose reset another port's overtakes, or whose own second one does as its
  device gets its address; a USB 3 port, which is left alone.
- A hub's port reset that fails, or is out of reach (a sixth tier): nothing at address 0.

The model answers a device's silence like a controller: it asks again. It takes PED=1 as
the disable of a USB 2 port; QEMU's ignores that write.

## xhci_shared_bus_test

`tests/xhci_shared_bus_test.cpp`: two high-speed hubs on root ports, brought up at once,
and a third root port, on one `usb::shared_bus`. The next-port contract from one hub to
the other, from a hub to the root port and back, here with one device at address 0 at a
time in every case; and a device on each of the three, enumerated at once.

## xhci_root_watch_test

`tests/xhci_root_watch_test.cpp`: `usb::root_watcher`'s contract
(`vtr/usb/testing/root_watch.hpp`) on two USB 2 ports and a USB 3 one, which is the other
half of the first's socket, with one `run()` and with two. A USB 3 device exchanged
between two looks, which its port does not show, is told as gone and the new one as
connected. A stick that moves from the USB 2 half to the USB 3 one is gone before it is
connected. A second try whose device has its address goes on beside another `run()`'s try.
A hub on the watcher's bus takes turns with the root ports. The mutation entries,
`host::has`'s among them, are in `libraries/platform/usb/tests/root_watch_mutations.json`.

## xhci_sockets_test

`tests/xhci_sockets_test.cpp`: the contract of `usb::sockets` and `usb::stick`
(`vtr/usb/testing/sockets.hpp`) on a USB 2 port, and a hub of USB 3 at both halves of a
socket: the half of USB 2 works, and the other is told as unsupported. The mutation
entries are in `libraries/platform/usb/tests/sockets_mutations.json`.

## xhci_controller_test

`tests/xhci_controller_test.cpp`, 12 cases: `controller` over
`vtr/xhci/testing/sim_pc.hpp`, the same model in the slots of a simulated PC. A stick and a
keyboard at work by MSI-X, by MSI and polled; a line that never fires, and one that fires
for another device; nobody there, and a start that fails at each step, after which the
next one works; pulled out while a read waits, and back; an error of the chip's own; a
chip that does not halt, whose DMA is ended at its PCI function; a shutdown with a read
waiting. Each case checks that the pages and mappings came back.

## xhci_storage_test

`tests/xhci_storage_test.cpp`: a USB stick (`usb::msc::disk` over `usb`'s stick model) on
the register model: the block contract at super and high speed, a stick pulled out during
a read, and a status that never comes, with the recovery after it.

## Fuzz targets

- `xhci_event_fuzz`: hostile transfer, command and port events against a driver with
  transfers in flight (seed corpus in `fuzz/corpus/`).
- `xhci_caps_fuzz`: the register window's size and contents from the input; any access
  outside the window or off a dword boundary aborts (`fuzz/caps_corpus/`).

## QEMU

`qemu-xhci` on `virt` (`-p qemu-aarch64-kernel`):

- `kernel_xhci_net_virt_qemu`: usb-storage at super speed with a 512-byte EP0, usb-net
  at full speed, ARP to 10.0.2.2;
- `kernel_xhci_kbd_virt_qemu`: usb-kbd, keys typed through the monitor;
- `kernel_xhci_hub_virt_qemu`: usb-net behind usb-hub;
- `kernel_xhci_hotplug_virt_qemu`: devices added to and removed from usb-hub's ports
  through the monitor, seen on its status-change endpoint; a usb-net put in a removed
  keyboard's place, at its address, answers ARP;
- `kernel_xhci_watch_virt_qemu`: `usb::root_watcher` on the root ports; a stick is plugged
  in through the monitor and read, and a keyboard pulled out;
- `kernel_xhci_storage_virt_qemu` and six more (`4k`, `3tib`, `readonly`, `empty`,
  `units`, `pull`): usb-storage as a block device with FAT and exFAT on it
  (`libraries/platform/usb/tests/README.md`);
- the footprint checks `kernel_xhci_footprint` (the PCI demo has no xHCI code),
  `kernel_xhci_dwc2_footprint` and `kernel_xhci_demo_footprint`.

## Mutations

Every entry of `mutations.json` is killed, by `xhci_test`, by `xhci_next_port_test` for
address 0, and one by `xhci_caps_fuzz_replay`.
