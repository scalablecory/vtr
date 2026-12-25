# Changelog: xhci

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `vtr/xhci/controller.hpp` (decision 0246): `controller`, a PC's USB controller that starts
  in one call over a `pci::host`, throws in words, sleeps until the controller interrupts,
  and has its memory back though the chip does not halt or was pulled out.
  `vtr/xhci/testing/sim_pc.hpp` is a simulated PC for programs over it.
- `host::init` takes a callable that it calls when the controller was reset, and
  `host::dma_ended()` gives back what a controller that did not halt had kept.
- `describe(init_error)`: why the controller does not start, in words for the person who
  runs the program.
- The register model is public, for a program's own tests:
  `vtr/xhci/testing/sim_xhci.hpp`.
- `host::has(address)`: whether the device that was enumerated at this address is still
  the one there, also after an exchange that its port does not show. `usb::root_watcher`
  asks it, and the usage guide watches the ports with that one.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API:
  what is plugged in, what comes and goes, a stick, devices that fail, a controller that
  stops, and the board's side, which QEMU boots as a PC and as an Arm machine. It says
  first on which machines the driver works today. The README has a `Names:` line.
- Fixed: a USB 3 device exchanged for another between two polls kept its slot, because the
  port was on again when the driver looked. A request to the old device ended in
  `io_failure`. It now ends in `not_connected`, as on a USB 2 port.
- Fixed: a device whose enumeration failed before it had an address answered for the next
  port's. Its slot stayed the one of address 0, so the enumeration of another root port,
  or of a hub's port, read and addressed that device and reported it as the other's. A
  port's reset now ends the older device's turn: its slot is disabled, and its root port,
  if a USB 2 one, until that is reset again. A hub's port reset that fails, or is out of
  reach, leaves nothing at address 0 (`not_connected`).
- A failed OUT says whether the device may have taken a packet of it
  (`usb::transfer::untouched`), from the residue of its last event.
- Fixed: an IN into a lease that holds bytes already is mapped both ways. A domain with
  bounce buffers lost those bytes.
- Fixed: a hub that left between its port's reset and the first transfer to the device
  behind it left the driver with the index of a record that was gone. The next port
  change then crashed the driver or, when the device had taken that record itself, found
  it as its own parent. Such a transfer now fails with `not_connected`.
- Fixed: two endpoints of a device could share a transfer ring. The driver took the ring
  of an endpoint whose transfer ended while SET_CONFIGURATION's drop was under way, and of
  one whose reconfiguration the controller refused; the controller still had both. A
  transfer for an endpoint that was being dropped could wait for good on the old ring.
- Fixed: a driver that an event left `wedged()` sent one more command.
- Fixed: a transfer that waited through a SET_CONFIGURATION, SET_INTERFACE or cleared halt
  of its endpoint and then moved data cost the endpoint's next packet. Such a request now
  waits until the endpoints it resets have stopped, and their transfers go on after it;
  one that had part of its data ends with `io_failure`. New: `host_stats::set_aside`.
  Hazard: the request can take `stop_limit` longer.
- Breaking: `limits` and `max_ports` are gone. `host<Bus, Dma, Allocator>` takes its
  memory from a page allocator (`alloc::pages` by default) as the controller and the
  devices ask: as many scratchpads as it wants (up to 1023), every root port (255; 32
  before), a device for each slot (127; 32 before), all 31 endpoints of each. A device's
  pages go back once the controller has disabled its slot. The `host` object, about 104
  KiB with `limits<8, 24, 8>`, is about 3 KiB, and need not be in static storage any more.
  Hazard: a controller's scratchpads are one run of pages.
- Stop Endpoint answered with Context State while the endpoint may still start (some
  controllers start it milliseconds after the doorbell) is sent again every
  `stop_recheck`, for at most `stop_limit`, and then the controller is halted; the
  transfer keeps its buffer meanwhile. An endpoint that said Stopped used to give the
  buffer back at once, and one that said Running to halt the controller. `next_due()` also
  names the next stop. New: `stop_recheck`, `stop_limit`, `host_stats::stop_retries`,
  `stop_timeouts`. Hazard: canceling a transfer on such a controller can take
  `stop_limit`.
- A controller that does not halt within `halt_limit` no longer gets its buffers taken
  away: the driver is `wedged()`, transfers complete as `closed` without their leases, and
  the leases, rings and contexts stay mapped until `poll()` sees the controller halted;
  `init()` refuses (`halt_timeout`) until then and works after. The destructor leaks what
  is still out, so what the leases came from needs static storage. A Disable
  Slot or Stop Endpoint that fails with a code that does not prove DMA stopped now halts
  the controller; both used to hand the buffer back. New: `wedged()`, `next_due()`,
  `wedged_recheck`. Hazards: a controller that never halts keeps its buffers for good;
  which completion codes prove that DMA stopped is the driver's cautious reading.
- Breaking: `init` takes the size of the register window after the bus (the BAR's size).
  The controller's CAPLENGTH, RTSOFF, DBOFF, port count and extended capability pointers
  were followed wherever they led; now a register set outside the window, or a CAPLENGTH
  that is not a multiple of 4, is `no_device`, and an extended capability outside it is
  not read. New fuzz target `xhci_caps_fuzz`.
- `xhci.hpp` keeps the declarations and their contracts; the member functions' bodies
  moved, unchanged, into `detail/xhci_impl.hpp` and `detail/xhci_events.hpp`, which it
  includes. No change in behaviour or API.
- DMA ordering through `hal/barrier` (decision 0095): the C++ fences (`dmb ish*` on
  AArch64) become outer-shareable `dma_wmb`/`dma_rmb`; the events read before ERDP and
  an IN buffer read before it is queued again are now ordered. The model checks a
  `dma_wmb` before each doorbell.

## 0.1.0

- First version (phase 13f, decision 0091): an xHCI 1.2 host controller driver, a
  `usb::host_controller` with a `usb::root_hub` per root port (`port_view`), under the
  USB core unchanged: bring-up with bounded waits (legacy handoff, CNR, HCRST, HCH),
  DCBAA, scratchpads, 32- and 64-byte contexts, the command ring, interrupter 0 with one
  event ring segment; ports and speeds from the supported protocol capabilities (PSIs);
  the USB core's addressing mapped onto Enable Slot and Address Device (BSR=1, then
  BSR=0 for SET_ADDRESS); endpoints configured on first use and again when the device
  reset their toggles (SET_CONFIGURATION, SET_INTERFACE, CLEAR_FEATURE(ENDPOINT_HALT));
  Evaluate Context; hubs (route strings, hub slot fields, TT fields); control, bulk and
  interrupt transfers on rings with link TRBs, split at 64 KiB lines; short packets,
  stalls (Reset Endpoint), babble and transaction errors (TSP), other errors (Stop
  Endpoint), each followed by Set TR Dequeue Pointer; cancellation by Stop Endpoint;
  port loss (Disable Slot); a command timeout and host errors halt the controller. A
  register model of the controller for tests, an event-ring fuzz target, and QEMU `virt`
  tests with `qemu-xhci` (usb-net, usb-storage, usb-kbd, usb-hub).
