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

Entry points: `init(bus, dma, clock)`, `ports()`, `port_major(n)`, `port(n)`,
`set_port_reset(n, on)`, `root_port(n)`, `submit(transfer&)`, `poll()`, `running()`,
`slot_of(address)`, `interrupt_pending()`, `shutdown()`, `stats()`. The composition binds
the controller's MSI-X, MSI or INTx and calls `poll()` when it fires (a level-triggered
line is re-armed after); `poll()` alone works without an interrupt.

Untrusted input: what the controller writes into the event ring (transfer events with their pointers, codes and residues, command completions, port changes), fuzzed by `xhci_event_fuzz`
Footprint gate: `kernel_xhci_footprint`

## Files

- `include/vtr/xhci/spec.hpp`: register offsets and bits, TRB types and fields,
  completion codes, slot and endpoint context fields, the event parser.
- `include/vtr/xhci/xhci.hpp`: `host`, `port_view`, `limits`, `host_stats`,
  `init_error`.
- `tests/sim_xhci.hpp`: the register model over host memory with `usb::testing`
  functions on its ports and behind `hub_model`s, and `host_dma`, a coherent DMA domain
  that checks every controller access against live mappings.

## Ownership, cancellation, allocation

A transfer's lease is mapped when its TD is queued and unmapped when the TD ended (its
event, or the stop of a canceled TD, or the slot's Disable Slot); the completion (from
`poll()`) hands it back. A canceled TD completes after Stop Endpoint, when the
controller no longer touches its buffer; one whose event came first delivers its data.
Nothing allocates: the `host` object holds the controller's memory in one 4 KiB-aligned
block mapped once (`map_static`): the event ring (256 TRBs), DCBAA, ERST, the command ring
(32 TRBs), the input context, a device context per slot and a transfer ring of 64 TRBs per
endpoint in use (`limits<8, 24, 8>`: about 104 KiB with 8 scratchpad pages).

## Limits and frames

- `limits<Slots, Rings, Scratchpads>`: devices at once (1 to 32), endpoints in use at once
  (each device's EP0 included), and the scratchpad pages the controller may ask for
  (more fails `init` with `no_memory`). Past them a transfer fails with
  `no_buffer_space` (`no_slot`, `no_ring`).
- A transfer of at most 1 MiB (16 TRBs of 64 KiB); a bulk or interrupt IN asks for whole
  packets of its lease's room up to that, an OUT longer fails with `invalid_argument`.
- One TD per endpoint and one command at a time; a command that does not complete within
  `command_limit` (5 s) is fatal.
- Init's waits at most `reset_limit` (1 s) each by the clock given to `init` (and
  `wait_polls` reads, for a clock that does not move); the halt at shutdown `halt_limit`.
- An interrupt IN on xHCI waits until the device sends: it never completes with
  `timed_out` (the controller does not report NAKs); a reader cancels it.
- DMA: a coherent domain only (a non-coherent one does not compile); a controller
  without AC64 refuses a domain that maps above 4 GiB (`no_memory`).

## Known hazards

- The register model encodes the same reading of the specification as the driver;
  QEMU's `qemu-xhci` (`kernel_xhci_*_virt_qemu`) is the independent check, the Pi 4 and 5
  in phase 15. QEMU does not model scratchpads, 64-byte contexts, port power switching,
  legacy support or several event ring segments: those paths have the model only.
- A TD canceled while the controller does not answer the stop holds its lease until the
  command limit halts the controller (5 s), then completes with `closed`.
- The driver parses the control traffic it carries (configuration and hub descriptors,
  setup packets) to follow the device's state; a device whose configuration descriptor
  does not parse makes SET_INTERFACE reconfigure every endpoint (correct, slower).

## Not supported

Isochronous endpoints, streams, USB 3 hubs (SuperSpeed hub fields and the hub driver's
side), link power management, suspend and remote wakeup, more than one interrupter or
event ring segment, a non-coherent domain, an IOMMU, the VL805's firmware load (phase 15).

## Verification
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the DMA barriers).

- `xhci_test`: 50 cases over the register model `tests/sim_xhci.hpp`, which checks the
  driver's rings, contexts, commands and data toggles against its own reading of
  xHCI 1.2 and records every violation (a fixture fails on any). Bring-up and its
  refusals and bounded waits, USB 2 and 3 enumeration at every speed and with PSIs,
  64-byte contexts, scratchpads, legacy handoff, the CDC-ECM packet contract at super,
  high and full speed, frames of every size, ring wrap, TRBs across 64 KiB lines,
  short packets in multi-TRB TDs, reconfiguration, Evaluate Context, hubs one and two
  deep with TTs, a HID keyboard, and in `xhci_error_test.cpp` stalls, babble,
  transaction and buffer errors, cancellation races, stray and forged events, event
  ring wrap, failed commands, the command limit, HSE, slot and ring exhaustion, DMA
  refusal and detach mid-transfer.
- `xhci_event_fuzz`: hostile transfer, command and port events against a driver with
  transfers in flight (seed corpus in `fuzz/corpus/`).
- QEMU `qemu-xhci` on `virt` (`-p qemu-aarch64-kernel`): `kernel_xhci_net_virt_qemu`
  (usb-storage at super speed with a 512-byte EP0, usb-net at full speed, ARP to
  10.0.2.2), `kernel_xhci_kbd_virt_qemu` (usb-kbd, keys typed through the monitor),
  `kernel_xhci_hub_virt_qemu` (usb-net behind usb-hub), and the footprint checks
  `kernel_xhci_footprint` (the PCI demo has no xHCI code), `kernel_xhci_dwc2_footprint`
  and `kernel_xhci_demo_footprint`.

Mutations (`tools/mutate.py`; each makes `xhci_test` fail):

Reset Endpoint keeping the toggle after a STALL, or dropping it after a transaction
error; no Set TR Dequeue Pointer after a halt; SET_INTERFACE, SET_CONFIGURATION or
CLEAR_FEATURE(ENDPOINT_HALT) not reconfiguring their endpoints; the hub's slot not marked
a hub; no TT for a full-speed device behind a high-speed hub; the route string without
tiers; TRBs crossing 64 KiB lines; a link TRB inside a TD without its chain bit; the
residue of a short packet without the TRBs before it; a canceled TD completed before
the controller stopped; a stop sent for a TD that completed while it waited; an event
outside the running TD taken; port loss not ending the slot; no command limit; HSE
ignored; SET_ADDRESS on the ring instead of Address Device; no scratchpad array;
64-byte contexts ignored; PSIs ignored; no Evaluate Context; SMIs left on; in the usb
core, USB 3's 09h taken as 9 bytes, and a full-speed device behind a high-speed hub
refused over xHCI. 27 of 27 killed.

## Benchmarks

`xhci_bench`: a 1514-byte frame out and in, and a zero-length OUT TD, over the register
model (driver plus model, a ceiling, not a board's number).

First numbers (2026-12-13, linux-clang, Intel Core i7-4810MQ, not pinned, load average
20: other sessions were building, so these are upper bounds; rerun through
`tools/perf/lock.py` on a quiet machine): a 1514-byte frame out and in, 20.3 µs;
a zero-length OUT TD, 3.4 µs. Most of it is the model (it walks the rings and copies
packet by packet).
