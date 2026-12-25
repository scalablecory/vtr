# xhci

Status: experimental (0.1.0). Decisions 0091, 0246.

Names: target `vtr::xhci`, include `<vtr/xhci/...>`, namespace `vtr::xhci`.

A driver for USB host controllers that follow the eXtensible Host Controller Interface
1.2: QEMU's `qemu-xhci`, and on hardware the Pi 4's VL805 and the Pi 5's RP1 controllers
(phase 15). `xhci::host<Bus, Dma, Allocator>` is a `usb::host_controller`; each root port
is a `usb::root_hub` through `port_view` (`host.root_port(n)`), so the USB core's
enumeration, hub driver, class drivers and the ECM supervisor
(`libraries/platform/usb`) run over it unchanged. It takes the pages it needs, as the
controller asks and devices come, from the allocator (the page heap by default).
[USAGE.md](USAGE.md) shows it in use.

- Bring-up: the legacy support handoff from firmware, halt, HCRST and CNR, each wait
  bounded; DCBAA, scratchpad buffers, the command ring, interrupter 0 with one event
  ring segment and interrupt moderation, ports powered where the controller switches
  them.
- Root ports from the supported protocol capabilities (USB 2 and USB 3), their speeds
  from the PSIs (or the default speed IDs); a USB 3 port enables itself, a USB 2 port by
  its reset; port changes acknowledged.
- The USB core's addressing mapped onto slots: the first transfer to address 0 after a
  port's reset is Enable Slot and Address Device with BSR=1, SET_ADDRESS is Address
  Device with BSR=0, and the core's address then names the slot. One device is at address 0
  at a time: a reset of another port takes the slot of one that got no address, and
  disables its root port if that is a USB 2 one.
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

`controller` is a `host` with its PCI function, memory and interrupt as one object that
starts in one call, over a `pci::host` (decision 0246).

API: `vtr/xhci/controller.hpp` (`controller`), `vtr/xhci/xhci.hpp` (`host`, `port_view`)
and `vtr/xhci/spec.hpp` (the register and data-structure layouts); the contracts are in
the headers' comments. Over `host` the composition binds the controller's MSI-X, MSI or
INTx and calls `poll()` when it fires (a level-triggered line is re-armed after); `poll()`
alone works without an interrupt.

Examples: `examples/xhci_first.cpp` (what is plugged in), `examples/xhci_watch.cpp` (what
comes and goes), `examples/xhci_stick.cpp` (a stick read), `examples/xhci_drawer.cpp`
(devices that fail, and the next one), `examples/xhci_faults.cpp` (a controller that does
not start, or stops), and the board's side, booted on QEMU: `examples/xhci_pc.cpp` (a PC)
and `examples/xhci_board.cpp` (64-bit Arm), over `examples/xhci_board.hpp`.

Untrusted input: what the controller writes into the event ring (transfer events with their pointers, codes and residues, command completions, port changes), fuzzed by `xhci_event_fuzz`, and its capability registers and extended capability list (where its register sets are), fuzzed by `xhci_caps_fuzz`.
Footprint gate: `kernel_xhci_footprint`.

## Files

- `include/vtr/xhci/spec.hpp`: register offsets and bits, TRB types and fields,
  completion codes, slot and endpoint context fields, the event parser.
- `include/vtr/xhci/controller.hpp`: `controller`, `controller_options`,
  `controller_error` and `is_controller`; `include/vtr/xhci/detail/controller_impl.hpp`
  has its bodies.
- `include/vtr/xhci/xhci.hpp`: `host`, `port_view`, `host_stats`, `init_error` with its
  words (`describe`), declared with their contracts.
- `include/vtr/xhci/detail/xhci_impl.hpp`: the bodies of `host`'s bring-up, port, ring,
  slot, command and TD functions.
- `include/vtr/xhci/detail/xhci_events.hpp`: the bodies of the event ring's reader, the
  event handlers and the teardown.
- `include/vtr/xhci/testing/sim_xhci.hpp`, for this library's tests and a program's own
  (bodies in `include/vtr/xhci/testing/detail/sim_xhci_impl.hpp`): the register model over
  host memory with `usb::testing` functions on its ports and behind `hub_model`s.
- `include/vtr/xhci/testing/host_dma.hpp`: its coherent DMA domain, which gives each
  mapping a bus address of its own and checks every controller access against live
  mappings.
- `include/vtr/xhci/testing/sim_pc.hpp`: `sim_pc`, a PC with such controllers in its slots,
  over the simulated PC that it is given (`pci::testing::sim_pc`).
- `include/vtr/xhci/testing/late_start.hpp`: its fault of an endpoint that starts later
  than its doorbell, written from Linux's description.
- `tests/caps_model.hpp`: a register window whose layout the test or the fuzzer writes,
  counting accesses outside it.

## Ownership, cancellation, allocation

A transfer's lease is mapped when its TD is queued and unmapped when the TD ended (its
event, or the stop of a canceled TD, or the slot's Disable Slot); the completion (from
`poll()`) hands it back. A canceled TD completes after Stop Endpoint, when the
controller no longer touches its buffer; one whose event came first delivers its data.
`usb::transfer::untouched` of a failed OUT comes from the residue of its Stopped or Stall
event: a packet whose ACK was lost just before a stop counts as not taken.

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
back once the controller has halted; until then `init()` refuses with `halt_timeout`,
after it `init()` brings the controller up again and the devices are enumerated anew.
Destroying a wedged driver leaks its pages and leases, so what the leases came from and
the class drivers that lend their own members (`usb::cdc::ecm_device`,
`usb::hid::keyboard`) need static storage; the `host` object does not, since the
controller sees none of it. The header's comment has the contract ("Quarantine").

A `controller` is not wedged for long: it ends the DMA of such a chip at its PCI function
(`host::dma_ended()` then gives everything back), and lets a chip master the bus only after
its reset. Its `start()` throws, and holds nothing then: `io_failure` (`not_connected`,
`timed_out`), `invalid_argument` (`unsupported`), `out_of_space` (`no_space`).

Everything the controller sees is in pages from the allocator, mapped with `map_static`:

| When | Pages of 4 KiB | What for | Given back |
|---|---|---|---|
| `init()` | 2 | event ring (256 TRBs), command ring (32), ERST, DCBAA, input context | once the controller has halted |
| `init()`, a controller that asks for N scratchpads | N, and 2 | the scratchpads and their list | the same |
| A device's first transfer to address 0 | 4 | its context, transfer rings for 6 endpoints (64 TRBs each), the driver's record of it | once its Disable Slot has completed, or the controller has halted |
| Each 4 endpoints past the first 6 | 1 | their rings | with the device's |

A page refused by the allocator or the domain fails `init()` with `no_memory`, or the one
transfer that needed it with `no_buffer_space`. What was taken for it goes back, other
devices go on, and a later attempt may succeed.

## Limits and frames

- The driver sets no limit on devices, endpoints, scratchpads or root ports: there are as
  many devices as the controller has slots, at most the 127 of USB's addresses, and every
  root port works (a controller has at most 255). A device past them, or one that finds no
  pages, fails its transfer with `no_buffer_space`, counted in `no_slot`; an endpoint that
  finds none, in `no_ring`.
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
- A USB 2 port left with a device at address 0 is disabled by writing PED. QEMU ignores
  that write (its devices answer by slot, so nothing is mixed up there): that a real port
  goes off has the model only.
- A TD canceled while the controller does not answer the stop holds its lease until the
  command limit halts the controller (5 s), then completes with `closed`.
- A controller that never halts keeps its buffers and pages for good: a pool is short by
  up to one buffer per endpoint, the page heap by the pages above, and only a reset of the
  machine or the device brings USB back.
- A controller's scratchpads are one run of pages, mapped as one span: many (the most is
  1023) on a fragmented heap can fail `init()` though as many single pages are free.
- Which completion codes prove that DMA stopped is the driver's cautious reading, not a
  quotation: any code the list above does not name halts the controller, at the price of
  every device on it. The section numbers are those of xHCI 1.2; the codes were checked
  against QEMU's model (Slot Not Enabled for a Disable Slot of a disabled slot), and a
  comparison with the sections' text and with hardware is open (phase 15).
- A SET_CONFIGURATION, SET_INTERFACE or cleared halt waits until the endpoints it resets
  have stopped, on a controller that starts late up to `stop_limit`. A transfer that had
  moved part of its data then ends with `io_failure`; the others go on after the request
  (counted in `set_aside`).
- That a Configure Endpoint command that failed changed nothing is the driver's reading,
  not a quotation: the endpoint then keeps its ring and is dropped before it is added.
- The driver parses the control traffic it carries (configuration and hub descriptors,
  setup packets) to follow the device's state; a device whose configuration descriptor
  does not parse makes SET_INTERFACE reconfigure every endpoint (correct, slower).

## Not supported

Isochronous endpoints, streams, USB 3 hubs (SuperSpeed hub fields and the hub driver's
side), link power management, suspend and remote wakeup, more than one interrupter or
event ring segment, a non-coherent domain, an IOMMU, the VL805's firmware load (phase 15).

## Verification
- `xhci_test`: 119 cases, 109 of them over the register model `sim_xhci`, which records
  every violation of xHCI 1.2 by the driver: bring-up, every speed, hubs, errors,
  cancellation races, forged events, refused pages and a controller that does not halt.
- `xhci_next_port_test`: 13 cases of an enumeration that ends early, in every way, and
  what the next port gives: root ports, a hub's, and one after the other.
- `xhci_shared_bus_test`: 4 cases of two hubs and a root port on one `usb::shared_bus`.
- `xhci_root_watch_test`: 6 cases of `usb::root_watcher` on three ports, two of them a pair.
- `xhci_sockets_test`: 2 cases of `usb::sockets` and `usb::stick`: their contract, and a hub
  of USB 3.
- `xhci_controller_test`: 12 cases of `controller` over `sim_pc`: MSI-X, MSI and polled, a
  line that never fires or fires for another, a start that fails, pulled out, stopped.
- `xhci_storage_test`: 3 cases of a USB stick (`usb::msc::disk`) over the same model.
- `xhci_event_fuzz` and `xhci_caps_fuzz`: hostile events, and hostile capabilities.
- QEMU's `qemu-xhci` on `virt` (`-p qemu-aarch64-kernel`): the `kernel_xhci_*virt_qemu`
  tests, with a network function, a keyboard, a hub, hot-plug and sticks, and
  `kernel_guides_virt_qemu`, which boots `examples/xhci_board.cpp`. On `q35` (`-p
  kvm-x86_64`): `guides_qemu`, which boots `examples/xhci_pc.cpp`.

Per-test evidence is in `tests/README.md`, the mutations in `tests/mutations.json`.

## Benchmarks

`xhci_bench`: a 1514-byte frame out and in, and a zero-length OUT TD, over the register
model (driver plus model, a ceiling, not a board's number).

First numbers (2026-12-13, linux-clang, Intel Core i7-4810MQ, not pinned, load average
20: other sessions were building, so these are upper bounds; rerun through
`tools/perf/lock.py` on a quiet machine): a 1514-byte frame out and in, 20.3 µs;
a zero-length OUT TD, 3.4 µs. Most of it is the model (it walks the rings and copies
packet by packet).
