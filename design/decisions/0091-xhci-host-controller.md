# 0091: The xHCI host controller under the USB core

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/xhci/`, `libraries/platform/usb/`, `platforms/aarch64-kernel/`

May be renumbered at merge if another record takes 0091 first.

## Context
Phase 13f's xHCI item: QEMU's `qemu-xhci` now, the Pi 4's VL805 and the Pi 5's RP1
controllers on hardware. The USB core (decision 0070) was written over DWC2, a USB 2
controller the host drives packet by packet: it resets a port, talks to the new device
at address 0, sends SET_ADDRESS itself, and opens pipes as it pleases, with a
`host_controller` that takes transfers and a `root_hub` with one port. An xHC owns all of
that: it addresses devices itself (Address Device), keeps every endpoint's state and
data toggle in device contexts, schedules transfers from rings, and must be told about
every endpoint before it is used (Configure Endpoint) and about hubs (route strings, hub
slot fields, transaction translators). Super speed devices exist only on xHCI. The
enumeration, hub driver and class drivers (CDC-ECM, HID keyboard) must run over it
unchanged, and the DWC2 compositions must not pay for it.

## Alternatives
1. **A second, xHCI-shaped core** (device objects created by the controller, endpoints
   opened explicitly, the hub driver telling the controller about each port). The way
   Linux and most stacks go. Every class driver and the enumeration would need a second
   path or a rewrite; DWC2 would need an adapter the other way.
2. **Widen the concepts** (`open_device(path)`, `open_endpoint(desc)`, `set_hub(...)`)
   and make DWC2 implement no-ops. Touches every caller and every test of decision 0070
   for a controller the Pi 1 to 3 never have, and the core would have to know about
   route strings.
3. **Map the USB 2 conversation onto the xHC inside the driver (chosen).** The driver
   watches what the core does and turns it into commands: the core's port reset (root
   port, or a SET_FEATURE(PORT_RESET) it sees go to a hub) names where the next device at
   address 0 is; the first transfer to address 0 enables a slot and addresses it with
   BSR=1 (the Default state, EP0 usable); SET_ADDRESS(a) becomes Address Device BSR=0
   and USB address `a` names that slot from then on; a pipe's endpoint is configured the
   first time it is used. The concepts stay as they are; the core needs one change, super
   speed (`usb::speed::super`, a USB 3 device descriptor's 09h meaning 512 bytes).

## Decision
- **1.** `xhci::host<Bus, Dma, limits<Slots, Rings, Scratchpads>>` in `hal/xhci` is a
  `usb::host_controller`; each root port is a `usb::root_hub` through
  `port_view` (`host.root_port(n)`), so `reset_root_port`, `root_path`, `hub_path` and
  the supervisor run per port. Changed 2026-12-23: `limits` is gone; the third parameter
  is a page allocator (`alloc::pages`), from which the driver takes what the controller
  asks for at `init()` and what each device needs when it comes, given back once the
  controller has disabled the device's slot (decision 0113's pages on demand).
- **2.** Address mapping as in alternative 3. The controller's own SET_ADDRESS gives the device
  its slot ID as address, which never reaches the core: the core's addresses are names
  for slots. A transfer to an address with no slot fails `not_connected`.
- **3.** Endpoint state follows the device's: a successful SET_CONFIGURATION, SET_INTERFACE
  (the endpoints of that interface, from the configuration descriptors the device
  returned) or CLEAR_FEATURE(ENDPOINT_HALT) resets the device's data toggles, so the
  endpoints it named are marked stale and dropped and added (Configure Endpoint) before
  their next transfer, which puts the controller's sequence state back to DATA0. A pipe
  whose type, packet size or interval changed is configured again the same way;
  SET_CONFIGURATION also drops the old configuration's idle endpoints. EP0's packet
  size changed after addressing is Evaluate Context.
- **4.** Hubs: a successful class GET_DESCRIPTOR(hub) marks the slot a hub (Hub, Number of
  Ports, TT Think Time, MTT from the device's protocol) before the transfer completes,
  so the hub driver's next port reset can address a device behind it. A device behind a
  high-speed hub at full or low speed names that hub's TT (slot and port). Route strings
  carry five tiers; deeper fails `no_route`. The host declares
  `translates_transactions`, so the usb core's `hub_device` enumerates such devices
  instead of refusing them as it does over DWC2.
- **5.** Transfers: one TD per endpoint, matched to its events by TRB pointer, slot and
  endpoint; an event that names no TRB of the running TD is counted (`stray_events`) and
  ignored. Errors and recovery: a STALL is Reset Endpoint without TSP (the device restarts
  at DATA0 when its halt is cleared), babble and transaction errors with TSP (the device's
  toggle did not move), other codes Stop Endpoint; then Set TR Dequeue Pointer past the
  TD, then the transfer completes. A recovery command that fails leaves the endpoint
  stale (dropped and added before its next use).
- **6.** Cancellation is Stop Endpoint, then Set TR Dequeue Pointer; the transfer completes
  with `canceled` only after the stop, when the controller no longer touches its buffer.
  A TD that completed first delivers its data.
- **7.** Port loss (a root port that disconnects or is disabled, a root or hub port reset or
  disable) dooms every slot below it: Disable Slot, then their transfers complete with
  `not_connected`. A command that does not complete within 5 s, or a host system or
  controller error, halts the controller and fails everything with `closed`; `init`
  brings it up again. So does a Disable Slot or Stop Endpoint whose completion code does
  not prove that DMA stopped (the README lists the codes and the source of each). One is
  not final: Context State while the endpoint may still start, for which Stop Endpoint is
  sent again for a bounded time before the halt. A controller that does not halt
  is quarantined as decision 0215 item 4 does it for the BCM2835's DMA engine: the driver
  is `wedged()`, keeps the leases, rings and contexts mapped until USBSTS.HCHalted reads 1,
  looks again by itself, refuses `init` meanwhile, and leaks the leases when destroyed.
- **8.** Interrupts: interrupter 0, one event ring segment; the composition binds MSI-X, MSI or
  INTx and calls `poll()` (which also works with no interrupt at all).
- **9.** Deviation from the core's contract (decision 0070): an interrupt IN on xHCI waits
  until the device sends; it never completes with `timed_out` for a NAK, because the
  controller does not report NAKs. The HID keyboard reads with a cancel token and works
  either way.
- **10.** Hardware assumptions (recorded per CLAUDE.md): the DMA domain is coherent (a
  non-coherent one does not compile: the rings and contexts are shared without cache
  maintenance); the CPU is little-endian; a fence orders ring writes before a doorbell.
- **11.** Pay for use: the driver is a header-only `vtr::xhci` component; an image that does not
  name it links none of it, and the DWC2 images link none of it (footprint tests).

## Consequences
- The class drivers, the hub driver and the supervisor run over xHCI unchanged; a
  future USB 3 hub needs a hub driver change (the USB 3 hub descriptor and port status),
  which is not in this record.
- The driver parses the control traffic it carries (configuration descriptors, hub
  descriptors, the setup packets of the requests above): a device that returns a
  configuration descriptor that does not parse is still served, its SET_INTERFACE then
  marks every endpoint stale (correct, at the cost of reconfigurations).
- Not supported: isochronous endpoints, streams, USB 3 hubs (SuperSpeed hub fields and
  the hub driver's side), more than one interrupter or event ring segment, a
  non-coherent domain, an IOMMU, 32-bit-only controllers above 4 GiB (refused), link
  power management, suspend.
- Revisit when the Pi 4 and 5 compositions are built (VL805 firmware load and RP1 in
  phase 15) or when a USB 3 hub is needed.

## Evidence
- Host: `xhci_test` over a register model (`vtr/xhci/testing/sim_xhci.hpp`) that checks
  memory accesses against live mappings, TRBs, contexts and data toggles; the shared
  packet contract for CDC-ECM at super, high and full speed; `xhci_event_fuzz` (hostile
  event TRBs into the ring).
- QEMU 11.1.4 `virt` with `qemu-xhci`: `kernel_xhci_net_virt_qemu` (usb-net and
  usb-storage at super speed), `kernel_xhci_kbd_virt_qemu`, `kernel_xhci_hub_virt_qemu`,
  `kernel_xhci_hotplug_virt_qemu`.
- eXtensible Host Controller Interface for USB 1.2 (4.3 device slot initialization, 4.5
  device contexts, 4.6 commands, 4.8 and 4.9 rings, 4.10 transfers and errors, 4.11 TRBs,
  5 registers, 6 data structures, 7.1 legacy support, 7.2 protocol capability); USB 2.0
  chapter 11 (hubs, TT); USB 3.2 9.6.1 (bMaxPacketSize0 as an exponent).
