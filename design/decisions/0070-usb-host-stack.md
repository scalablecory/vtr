# 0070: The USB host stack: a portable core with a callback transfer, DWC2 in `hal/`, CDC-ECM as a packet device

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-12
- Phase: 13b
- Governs: `examples/web-app/`, `hal/dwc2/`, `hal/lan95xx/`, `hal/xhci/`,
  `libraries/platform/usb/`, `platforms/aarch64-kernel/`, `platforms/rpi-3b/`,
  `platforms/rpi-zero-2w/`

## Context
The Raspberry Pi path of M5 (`platforms/rpi-3b`, `platforms/rpi-zero-2w`) puts the M1 web
application on a USB network function: the BCM283x has no Ethernet MAC of its own (the
Pi 3B's LAN9514 and the gadget-mode Zero 2 W are both USB), and QEMU's `raspi3b` models
the SoC's Synopsys DWC2 controller with `-device usb-net` (an RNDIS and CDC-ECM function)
behind it. Phase 13b lists a USB core, a DWC2 host driver and a CDC-ECM class driver.
Constraints: decision 0025 (drivers in `hal/` over explicit bus and DMA interfaces),
decision 0039 (DMA domains; the BCM2837 is not DMA-coherent and reaches memory through
`dma-ranges`), the `io::packet_device` contract, pay-for-use, freestanding profiles (no
heap, no exceptions), and the fuzzing rule (descriptors and notifications are device
input).

Read for this record: USB 2.0 chapter 5 (transfers, toggles, zero-length packets) and
chapter 9 (requests, descriptors, enumeration timing), CDC 1.2 and ECM 1.2 (functional
descriptors, SET_ETHERNET_PACKET_FILTER, notifications), the DWC2 host-mode programming
model as described by the BCM2835 peripherals documentation and QEMU 11.1.4's
`hw/usb/hcd-dwc2.c` and `hw/usb/dev-network.c` (behaviour reference only, no code taken).
What QEMU does that shapes the design: buffer DMA only; bulk and control NAKs retried by
the core, an interrupt NAK halts the channel; HCTSIZ's PID is not updated; CHDIS sets
CHHLTD at once; usb-net ends an OUT frame at a short packet or a zero-length one and
sends a zero-length packet after an IN frame that is a multiple of the packet size.

## Alternatives
Transfer interface between class drivers and a controller:
1. **Awaitable per controller** (each controller's `submit` returns its own awaiter). Class
   drivers templated on the controller anyway; every controller reimplements queueing,
   per-pipe order, cancellation registration and the awaiter.
2. **A callback request (`usb::transfer`) plus a shared `transfer_queue`** that every
   controller uses for its pending list, per-pipe order and cancellation bookkeeping, with
   one awaiter adapter (`usb::submit`) over any controller. Class drivers that keep a
   transfer in flight (ECM's receive, its notification poll) can resubmit from the
   completion without a coroutine frame per packet.
3. **A port of an existing host stack's URB model** (Linux, TinyUSB): against "from
   scratch", and both assume allocation per request.

Where the class driver sits: as an `io::packet_device` (ECM's receive and transmit map
one frame to one bulk transfer) or behind a separate "netdev" layer. The packet device is
what the stack and the contract suite already take.

DMA buffers of the controller: the caller's lease directly (aligned case), always a
bounce copy, or the lease with a per-channel bounce buffer only when the address is not
4-byte aligned (a frame after an odd headroom).

## Decision
- **1.** `libraries/platform/usb` (portable, header-only): chapter 9 types and parsers, the
  `transfer` request, `transfer_queue`, the `host_controller` and `root_hub` concepts, the
  awaiter adapter, root-port reset and enumeration (`enumerate`, `read_configuration`,
  `read_string`), and `usb::cdc::ecm_device<Host, Timers, Slots>`, an `io::packet_device`.
  A simulated host and functions (`vtr/usb/testing/sim_host.hpp`) are the simulated
  implementation for tests.
- **2.** `hal/dwc2` (driver): `dwc2::host<Bus, Dma>`, a `host_controller` and `root_hub` in buffer
  DMA mode, one transfer per channel, toggles tracked from the packets each stage moved
  (PKTCNT counts down; QEMU leaves the PID alone), the caller's lease mapped per stage,
  and a per-channel bounce buffer only for unaligned stages. A cancellation halts the
  channel and completes at the halt; the channel is then pointed at nothing (size 0) so
  a core that still services the stale request moves no data.
- **3.** Errors: STALL is `unsupported`, an interrupt endpoint's NAK `timed_out`, babble
  `message_too_long`, transaction and AHB errors `io_failure`, no device or a lost port
  `not_connected`, a refused mapping `no_buffer_space`. A control IN's data stage is
  reported as at most wLength (a device that sends past it inside the last packet is cut).
- **4.** Halted endpoints are the class driver's: the controller reports the STALL; the class
  driver sends CLEAR_FEATURE(ENDPOINT_HALT) and sets the pipe's toggle back to DATA0
  (9.4.5). `ecm_device` does it for its bulk endpoints (once per receive; a stalled send
  clears the OUT endpoint) and its notification endpoint.
- **5.** Port loss: the controller fails running transfers with `not_connected`; DWC2 does not
  wait past a bounded number of reads for a channel's halt once the port is gone. The
  root port's connect is waited for (up to 2 s, then the 100 ms attach debounce) before
  the reset, since a device connects some time after the port is powered.
- **6.** Hubs: `usb::hub_device<Host, Timers, Pool>` (`hub.hpp`) configures a hub, powers
  its ports and resets one port at a time; `enumerate_port` enumerates the function behind
  a port and disables the port of one that fails, so it cannot answer at address 0 beside
  the next (addresses are the composition's to hand out). Each status read has a buffer of
  its own from the pool. Hot-plug on every port is a class of its own, `usb::hub_watcher`
  (`hub_watch.hpp`), so a composition that does not use it links none of it: it reads the
  status-change endpoint and tells the composition's sink what came and went, and falls
  back to polling the ports when the endpoint keeps failing. The Pi 3B composition links
  it (the board's LAN9514 hub; `usb-hub` on QEMU); the Zero 2 W composition does not, and
  its footprint gate checks that.
- **7.** Split transactions, isochronous transfers and other classes are not in this decision:
  QEMU's raspi3b runs the bus at full speed, so a hub there needs no split transactions;
  a high-speed hub with a full- or low-speed function is refused with `unsupported`. On
  a Pi 3B the LAN9514's hub is high speed, so the board path needs a high-speed function
  behind it (or split transactions, not designed here).
- **8.** Transmit deadline (review P13BU-12): each ECM send arms a deadline (`tx_limit`, 2 s)
  on its slot's own cancel source; at the deadline the transfer is canceled like any
  other (the controller halts the channel), and the slot and its lease are free only at
  the terminal completion. Alternatives were one watchdog on the OUT pipe (a periodic
  task, recurring work even when idle) and a deadline on the running transfer only
  (queued sends would then wait for each other's deadlines in turn: 32 slots, a minute).
  (A send whose deadline could not be armed was refused; since decision 0093 arming
  cannot fail.)
- **9.** Recovery after a loss (review P13BU-11): the class driver tears down and restarts
  (`ecm_device::detach`, which cancels everything in flight and returns when it has
  completed; `start` again), and a supervisor (`cdc::ecm_supervisor`, `recovery.hpp`)
  decides when, from the driver's `gone()` (a transfer failed with `not_connected`) and a
  path's `present()` polled every 250 ms (`root_path`: the root port; `hub_path`: the
  function's hub port status). Every recovery re-enumerates from the root port's reset (a
  hub and everything behind it included) rather than resetting only the lost hub port: one
  path for all three losses, and no device keeps an address across it. The supervisor does
  not read the hub's status-change endpoint (polling the one port is enough for one
  function). A function that comes back with another MAC address or segment size is
  refused (the stack's address and MTU are fixed at its creation); the image waits for the
  original. While detached, sends and receives fail with `not_connected` (not `closed`,
  which ends `net::receive_loop`), and the link is reported down, then up
  (`link_changed()` keeps a short outage visible to a caller that looks less often).
- **10.** Not decided yet (why this record stays proposed): halt recovery on silicon and the
  bounded wait for a channel halted by a cancellation with the port up (P13BU-4 and 9
  are fixed on QEMU and the model; the board is phase 15), and an owner's review of the
  recovery design above.
- **11.** QEMU chains a `usb-hub` in front of a device that would take the bus's last free port
  unless the device names its port; the Zero 2 W tests put usb-net on `port=1`, the 3B
  tests put a `usb-hub` on port 1 and usb-net on `port=1.1`.

## Consequences
- A second controller (xHCI, EHCI on a PC; DWC3) reuses the queue and the class drivers
  and writes only its channel or ring logic.
- ECM keeps one bulk IN in flight per `receive()`; a frame that arrives with no receive
  waiting stays in the function (USB is host-driven, so nothing is dropped by the host).
  Throughput is bounded by one IN at a time: acceptable for M5's web application, revisit
  for bulk throughput (several receives in flight need the packet device to accept them,
  which the contract allows).
- The register model in `hal/dwc2/tests` encodes the same reading of the core as the
  driver; QEMU's raspi3b and, in phase 15, a Pi are the independent checks.

## Evidence
- QEMU 11.1.4 raspi3b with `-device usb-net` (2026-12-12): GSNPSID 0x4f54294a, eight host
  channels, the function at 12 Mb/s on the root port (and behind `-device usb-hub`).
- `usb_test`, `dwc2_test` and their mutation checks (each library's README,
  "Verification").
- The adversarial review `plan/reviews/2026-12-12-p13b-usb-rpi.md` and its fixes (the
  halt, connect, port-disable, wLength and cache-line rules above), each with a test that
  fails without it. P13BU-11 and 12 (the transmit deadline, teardown and recovery):
  `usb_test`'s recovery_test.cpp and `dwc2_test`'s "review P13BU-11/12" cases, with
  fifteen mutations each killed (the usb README, "Verification").
