# xhci

Status: experimental (0.1.0). Decision 0091.

A driver for USB host controllers that follow the eXtensible Host Controller Interface
1.2: QEMU's `qemu-xhci`, and on hardware the Pi 4's VL805 and the Pi 5's RP1 controllers
(phase 15). `xhci::host<Bus, Dma, limits<Slots, Rings, Scratchpads>>` is a
`usb::host_controller`; each root port is a `usb::root_hub` through `port_view`
(`host.root_port(n)`), so the USB core's enumeration, hub driver, class drivers (CDC-ECM,
HID keyboard) and the ECM supervisor (`libraries/platform/usb`) run over it unchanged.

- Bring-up: the legacy support handoff from firmware, halt, HCRST and CNR, each wait
  bounded; DCBAA, scratchpad buffers, the command ring, interrupter 0 with one event
  ring segment and interrupt moderation, ports powered where the controller switches
  them.
- Root ports from the supported protocol capabilities (USB 2 and USB 3), their speeds
  from the PSIs (or the default speed IDs); a USB 3 port enables itself, a USB 2 port by
  its reset; port changes acknowledged.
- The USB core's addressing mapped onto slots: the first transfer to address 0 after a
  port's reset is Enable Slot and Address Device with BSR=1, SET_ADDRESS is Address
  Device with BSR=0, and the core's address then names the slot.
- Endpoints configured on first use (Configure Endpoint), and dropped and added when the
  device reset their data toggles (SET_CONFIGURATION, SET_INTERFACE,
  CLEAR_FEATURE(ENDPOINT_HALT)) or the pipe changed; EP0's packet size by Evaluate
  Context; SET_CONFIGURATION drops the old configuration's endpoints.
- Hubs: route strings five tiers deep, the hub's slot marked a hub (ports, TT think time,
  MTT) when its hub descriptor is read, the TT of a high-speed hub named for full- and
  low-speed devices behind it; a hub port's reset or disable takes the devices behind it.
- Control, bulk and interrupt transfers as TDs on rings with link TRBs and cycle bits,
  TRBs split at 64 KiB lines, short packets with their residue.
- Errors: STALL (`unsupported`; Reset Endpoint), babble (`message_too_long`) and
  transaction errors (`io_failure`; Reset Endpoint with TSP), other completion codes
  (Stop Endpoint), each followed by Set TR Dequeue Pointer before the transfer
  completes; a recovery command that fails leaves the endpoint to be dropped and added.
- Cancellation by Stop Endpoint; port loss by Disable Slot (`not_connected`); a command
  that never completes or a host error halts the controller (`closed`).

API: `vtr/xhci/xhci.hpp` (`host`, `limits`, `port_view`) and `vtr/xhci/spec.hpp` (the
register and data-structure layouts); the contracts are in the headers' comments. The
composition binds
the controller's MSI-X, MSI or INTx and calls `poll()` when it fires (a level-triggered
line is re-armed after); `poll()` alone works without an interrupt.

Untrusted input: what the controller writes into the event ring (transfer events with their pointers, codes and residues, command completions, port changes), fuzzed by `xhci_event_fuzz`, and its capability registers and extended capability list (where its register sets are), fuzzed by `xhci_caps_fuzz`
Footprint gate: `kernel_xhci_footprint`

## Files

- `include/vtr/xhci/spec.hpp`: register offsets and bits, TRB types and fields,
  completion codes, slot and endpoint context fields, the event parser.
- `include/vtr/xhci/xhci.hpp`: `host`, `port_view`, `limits`, `host_stats`,
  `init_error`, declared with their contracts.
- `include/vtr/xhci/detail/xhci_impl.hpp`: the bodies of `host`'s bring-up, port, ring,
  slot, command and TD functions.
- `include/vtr/xhci/detail/xhci_events.hpp`: the bodies of the event ring's reader, the
  event handlers and the teardown.
- `tests/sim_xhci.hpp`: the register model over host memory with `usb::testing`
  functions on its ports and behind `hub_model`s.
- `tests/host_dma.hpp`: its coherent DMA domain, which checks every controller access
  against live mappings.
- `tests/late_start.hpp`: its fault of an endpoint that starts later than its doorbell,
  written from Linux's description.
- `tests/caps_model.hpp`: a register window whose layout the test or the fuzzer writes,
  counting accesses outside it.

## Ownership, cancellation, allocation

A transfer's lease is mapped when its TD is queued and unmapped when the TD ended (its
event, or the stop of a canceled TD, or the slot's Disable Slot); the completion (from
`poll()`) hands it back. A canceled TD completes after Stop Endpoint, when the
controller no longer touches its buffer; one whose event came first delivers its data.

A buffer goes back only when the controller is done with it. What ends that:

| Who gives the buffer up | Proof | Anything else | Source |
|---|---|---|---|
| The TD's transfer event | an event naming one of the TD's TRBs that ends the TD (Stopped events do not count) | | S |
| Stop Endpoint (4.6.9) | Success; Slot Not Enabled or Endpoint Not Enabled (there is no such endpoint) | halts the controller, but for Context State below | S; the halt: C |
| ... Context State, the endpoint's context says Halted | that: Reset Endpoint follows | | S, L |
| ... Context State, it says Error | that: Set TR Dequeue Pointer follows | | S |
| ... Context State, it says Stopped | once an event has shown that the endpoint ran after this TD's doorbell | Stop Endpoint again | L: it may start later |
| ... Context State, it says Running | no | Stop Endpoint again | L: the stop came before the start |
| ... Context State, it says Disabled or a reserved value | no | Stop Endpoint again | C: contradicts what was configured |
| Disable Slot (4.6.4) | Success; Slot Not Enabled | halts the controller | S; the halt: C |
| Halting the controller (`shutdown()`, a host error, the command limit, `stop_limit`) | USBSTS.HCHalted reads 1 (a read of all ones is a device that left the bus, no proof) | the driver is `wedged()` | S; all ones: C |

Sources:
- **S**, the specification, xHCI 1.2, from memory: its text could not be read for this
  table.
- **L**, what Linux records of real controllers (`drivers/usb/host/xhci-ring.c`,
  `xhci_handle_cmd_stop_ep`; commits fd9d55d190c0 and 42b758137601), read as a reference
  and not copied. After a doorbell the context may say Stopped for some milliseconds, a
  Stop Endpoint fails meanwhile, and the endpoint then runs. The controllers named are
  NEC's uPD720200 and ASMedia's ASM3142; nothing was found on the VL805 or RP1.
- **C**, this driver's own caution.

"Again" is every `stop_recheck` (1 ms), through `poll()` and `next_due()`, for at most
`stop_limit` (100 ms) after the first failure; then the controller is halted. (Linux takes
an endpoint still Stopped by then as stopped.) Until then the transfer does not complete
and keeps its buffer, and other endpoints and commands go on. A disconnect ends the wait
by Disable Slot, `shutdown()` by the halt, and a lost completion falls under the command
limit.

A `wedged()` driver completes its transfers as `closed`; one whose buffer was mapped comes
back without its lease. The leases, the rings and the contexts stay as they are, mapped.
`poll()` looks again (`next_due()` says when: `wedged_recheck`, 1 ms) and gives everything
back once the controller has halted; until then `init()` refuses with `halt_timeout`, after
it `init()` brings the controller up again and the devices are enumerated anew. Destroying
a wedged driver leaks its leases, so what they came from, the class drivers that lend their
own members (`usb::cdc::ecm_device`, `usb::hid::keyboard`) and the `host` object, whose
members the rings and contexts are, need static storage. The header's comment has the
contract ("Quarantine").

Nothing allocates: the `host` object holds the controller's memory in one 4 KiB-aligned
block mapped once (`map_static`): the event ring (256 TRBs), DCBAA, ERST, the command ring
(32 TRBs), the input context, a device context per slot and a transfer ring of 64 TRBs per
endpoint in use (`limits<8, 24, 8>`: about 104 KiB with 8 scratchpad pages).

## Limits and frames

- `limits<Slots, Rings, Scratchpads>`: devices at once (1 to 32), endpoints in use at once
  (each device's EP0 included), and the scratchpad pages the controller may ask for
  (more fails `init` with `no_memory`). Past them a transfer fails with
  `no_buffer_space` (`no_slot`, `no_ring`).
- `max_ports` (32) root ports. A controller may have up to 255: those past the 32nd are
  not powered and a device on one is never seen; `ports_left_out()` counts them.
- A transfer of at most 1 MiB (16 TRBs of 64 KiB); a bulk or interrupt IN asks for whole
  packets of its lease's room up to that, an OUT longer fails with `invalid_argument`.
- One TD per endpoint and one command at a time; a command that does not complete within
  `command_limit` (5 s) is fatal.
- Init's waits at most `reset_limit` (1 s) each by the clock given to `init` (and
  `wait_polls` reads, for a clock that does not move); a halt `halt_limit` (100 ms), the
  destructor's too.
- Bounds no interrupt announces (`command_limit`, a wedged controller's next look) are
  seen by `poll()`; a composition that does not poll in its loop wakes at `next_due()`.
- An interrupt IN on xHCI waits until the device sends: it never completes with
  `timed_out` (the controller does not report NAKs); a reader cancels it.
- Registers: `init` takes the window's size (the BAR's) and accesses nothing past it. A
  controller that places its operational, port, runtime or doorbell registers outside is
  refused with `no_device`; an extended capability outside is not read.
- DMA: a coherent domain only (a non-coherent one does not compile); a controller
  without AC64 refuses a domain that maps above 4 GiB (`no_memory`).

## Known hazards

- The register model encodes the same reading of the specification as the driver;
  QEMU's `qemu-xhci` (`kernel_xhci_*_virt_qemu`) is the independent check, the Pi 4 and 5
  in phase 15. QEMU does not model scratchpads, 64-byte contexts, port power switching,
  legacy support or several event ring segments: those paths have the model only.
- A TD canceled while the controller does not answer the stop holds its lease until the
  command limit halts the controller (5 s), then completes with `closed`.
- A controller that never halts keeps its buffers for good: a pool is short by up to one
  buffer per endpoint, and only a reset of the machine or the device brings USB back.
- Which completion codes prove that DMA stopped is the driver's cautious reading, not a
  quotation: any code the list above does not name halts the controller, at the price of
  every device on it. The section numbers are those of xHCI 1.2; the codes were checked
  against QEMU's model (Slot Not Enabled for a Disable Slot of a disabled slot), and a
  comparison with the sections' text and with hardware is open (phase 15).
- The driver parses the control traffic it carries (configuration and hub descriptors,
  setup packets) to follow the device's state; a device whose configuration descriptor
  does not parse makes SET_INTERFACE reconfigure every endpoint (correct, slower).

## Not supported

Isochronous endpoints, streams, USB 3 hubs (SuperSpeed hub fields and the hub driver's
side), link power management, suspend and remote wakeup, more than one interrupter or
event ring segment, a non-coherent domain, an IOMMU, the VL805's firmware load (phase 15).

## Verification
- `xhci_test`: 89 cases, 80 of them over the register model `tests/sim_xhci.hpp`, which
  records every violation of xHCI 1.2 by the driver's rings, contexts, commands and
  toggles: bring-up and its refusals, enumeration at every speed, the CDC-ECM packet
  contract, ring wrap and TRB splitting, reconfiguration, hubs with TTs, a HID keyboard,
  and (in `xhci_error_test.cpp`) every error, cancellation race, forged event and
  exhaustion; `xhci_quarantine_test.cpp` has a controller that does not halt and writes
  late, and Disable Slot and Stop Endpoint failing; `xhci_restart_test.cpp` has an
  endpoint that starts late, or never, under Stop Endpoint; `xhci_caps_test.cpp` puts each
  register set and extended capability at and past the end of the register window.
- `xhci_event_fuzz`: hostile transfer, command and port events with transfers in flight.
- `xhci_caps_fuzz`: hostile capability registers and extended capabilities, through
  init, the port calls, a poll and shutdown: no access leaves the register window.
- QEMU `qemu-xhci` on `virt` (`-p qemu-aarch64-kernel`): `kernel_xhci_net_virt_qemu`,
  `kernel_xhci_kbd_virt_qemu`, `kernel_xhci_hub_virt_qemu` and the footprint checks.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed by
`xhci_test`, are in `tests/mutations.json`.

## Benchmarks

`xhci_bench`: a 1514-byte frame out and in, and a zero-length OUT TD, over the register
model (driver plus model, a ceiling, not a board's number).

First numbers (2026-12-13, linux-clang, Intel Core i7-4810MQ, not pinned, load average
20: other sessions were building, so these are upper bounds; rerun through
`tools/perf/lock.py` on a quiet machine): a 1514-byte frame out and in, 20.3 µs;
a zero-length OUT TD, 3.4 µs. Most of it is the model (it walks the rings and copies
packet by packet).
