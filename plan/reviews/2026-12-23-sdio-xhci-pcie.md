# SDIO, xHCI device pages and PCIe enumeration: adversarial review

Index: ids `SXP-`. Subject: the SDIO bus and `sdio_slot`, xHCI's tables as pages, PCIe enumeration.

Reviewed at e5c23825e by a session that wrote none of it. Nothing was fixed. The repros
are in `2026-12-23-sdio-xhci-pcie.patch`: nine test cases that fail now and pass once
fixed, and one fault for the simulated card (`still_ready_polls`). Run on `linux-gcc`:
`tools/check.py test xhci_test,pci_test,sdio_bus_test -p linux-gcc`, 4, 1 and 4 failures,
all of them the new cases.

SDIO was checked against the SDIO Simplified Specification 3.00, downloaded for this
review ("the specification" below), not against the tests. xHCI, PCI and SD host
controller statements without a clause are from memory of those specifications.

## Findings, by severity

## SXP-01 — confirmed: a device behind a hub that has left crashes the driver

`hal/xhci/include/vtr/xhci/detail/xhci_impl.hpp:541`, high. A regression of 9c268ca5c.

- After SET_FEATURE(PORT_RESET) to a hub, `expect_behind` (`xhci_events.hpp:255`) keeps
  the hub's record index in `pending_.where`, for the next transfer to address 0.
  `release()` clears that index in the hub's children only, not in `pending_`.
- When the hub leaves before that transfer, the new slot takes a parent index whose
  record is gone. `doom()` then reads `slots_[parent]->doomed` through a null pointer, at
  the next port change, port reset or arrival. Before 9c268ca5c the records were an array
  in the driver, so the same stale index was harmless there.
- Input: unplugging a hub while a device behind it is being enumerated. In an image this
  is a fault in the one address space.
- When another device has taken the index, the new slot has that device as its parent:
  it is doomed with it, and its slot context names the wrong hub (reasoned only).
- Repro: `xhci: a hub that leaves after its port's reset leaves no path to its record`
  (SIGSEGV at line 541, seen in gdb; the case runs in a child).

## SXP-02 — confirmed: an endpoint the controller still runs loses its ring

`xhci_events.hpp:490-503` with `xhci_impl.hpp:727-738`, medium. Older than 9c268ca5c.

- After SET_CONFIGURATION the driver drops the endpoints that have no transfer. The set
  is computed when the command is issued, and computed again when it completes.
- An endpoint whose transfer ends in between was not in the command, but is marked
  unconfigured and its ring is freed. The controller's context still points at that ring,
  and the next endpoint of the device gets it: two endpoints share one ring.
- The other direction (reasoned only): an endpoint that was dropped and got a transfer
  before the completion stays `configured`, with no context in the controller.
- Repro: `xhci: an endpoint not dropped by SET_CONFIGURATION keeps its ring`.
- What the controller does with the old context rests on this review and on Linux's
  behaviour, not on the specification: its PDF forbids text extraction, and it was not
  read for this.

## SXP-03 — confirmed: a refused reconfiguration frees a ring in use

`xhci_events.hpp:510-511`, medium to low. Older than 9c268ca5c.

- A Configure Endpoint that fails (Bandwidth, Resource) leaves the endpoint as it was.
  The driver marks a stale endpoint unconfigured and frees its ring, with the result of
  SXP-02. Its next use adds the endpoint without dropping it.
- Repro: `xhci: an endpoint whose reconfiguration is refused keeps its ring`.
- That a refused command leaves the endpoint as it was rests on the same two sources as
  SXP-02, not on the specification.

## SXP-04 — confirmed: an interrupt mask whose write failed is not written again

`libraries/storage/sdio/include/vtr/sdio/detail/bus_impl.hpp:542-549`, medium.

- `interrupt_enable_` changes only when the write succeeds. If the card carried the write
  out and its answers were lost until the repeats ran out, the card holds the new mask
  and the bus believes the old one.
- The caller sees `io_failure`, and the card is not lost. The next
  `wait_interrupt(old mask)` skips the write and waits forever: that function's interrupt
  is off in the card.
- Repro: `an interrupt's mask is written again after a write of it that failed`.

## SXP-05 — confirmed: enable() right after disable() may take the old ready bit

`bus_impl.hpp:324-384`, medium.

- Table 6-2 (02h, IOEx) gives the way to reset one function: clear IOEx, wait until IORx
  is 0, then set IOEx. `disable()` does not wait, and `enable()` takes the first IORx of
  1. On a card slow to clear the bit, a function is reported ready while it is still
  going down, and may never have been reset.
- A driver that recovers a hung function this way is the case in scope.
- Repro: `a function enabled right after a disable is ready anew, not still`. It needs
  the patch's card fault; no real card was seen to do this.

## SXP-06 — confirmed: a CIS pointer's unused bits refuse the card

`bus_impl.hpp:222-225`, medium. Table 6-4 calls a function's CIS pointer a "24-bit pointer
(only the lower 17 bits are used)". `read_cis` uses all 24. A card with anything in the
upper seven is refused by `start()` as unsupported.
Repro: `only the lower 17 bits of a function's CIS pointer are used`.

## SXP-07 — confirmed: a bridge without an address for its own BAR still decodes

`libraries/platform/pci/include/vtr/pci/topology.hpp:216-275`, medium to low.

- `program()` turns a bridge's memory decoding on when any of its windows is open. If the
  bridge's own BAR did not fit, that BAR keeps its old value, and the bridge claims that
  range too: in the repro 0 to 1 GiB, which contains the whole aperture.
- The contract (lines 557-560) promises such a function no address and no decoding.
- The I/O half is the same code (reasoned only). `assign_result` does count the BAR.
- Repro: `pci topology: a bridge whose own BAR got no address does not decode it`.

## SXP-08 — confirmed: two enable() calls of one function both succeed

`bus_impl.hpp:324-371`, low. `ready_` is set only at the end, and the turn is given up
between polls, so the second call passes the `exists` check, replaces the block size and
succeeds. Canceling one also disables the function under the other (reasoned only).
Repro: `a function that another enable is setting up cannot be enabled`.

## SXP-09 — confirmed: a wedged controller is still given commands

`xhci_impl.hpp:166-172`, low. When `read_events()` halts the controller and the halt does
not take, `poll()` goes on to `service()`, which writes the next Disable Slot and rings
the doorbell of a controller the driver has given up. The pages stay quarantined, so no
memory is reused. Repro: `xhci: a driver that is wedged sends no more commands`.

## SXP-10 — plausible: an enable() that throws leaves the function enabled

`bus_impl.hpp:352-358`, low, reasoned only. If the write of I/O Enable or a read of I/O
Ready throws, the bit stays set in `io_enable_` and perhaps in the card. The caller holds
a failed `enable()` and a running function, and each later enable of another function
writes the bit again. The timeout path does disable it.

## SXP-11 — hazard: one device's huge BAR takes its siblings' addresses

`topology.hpp`, low. A BAR too large for the aperture makes the shared bridge's window
too large, and every device below that bridge is left without an address. It is counted,
and an existing test fixes the behaviour (`a window too large for the aperture takes
everything below it out`), so it is a choice; a hostile device can use it to disable the
others behind its bridge.

Accepted, a documented hazard (`libraries/platform/pci/README.md`): without an IOMMU such
a device can do worse by DMA, and a share for each device would refuse a legitimate large
BAR. To be looked at again if an IOMMU is supported.

## SXP-12 — hazard: what an SDIO caller is not told

Low, reasoned only.

- After a data error, R5's ERROR may belong to the function's previous command (6.12), so
  the next operation can fail for the last one's fault. Decision 0219 item 5 says so for
  writes; `function_ref`'s comments should say it for a failed transfer.
- Removing the card while the bus is idle does not end an interrupt's waiter: nothing
  asks the card anything. A card driver whose only wait is that one never learns of it.

## Checked and found sound

- **SDIO, against the specification:** CMD5, 52 and 53 arguments, R4, R5 and R6 fields;
  CCCR and FBR addresses; CIS tuples, FUNCE offsets and TRAN_SPEED; the reset and start
  sequence; byte and block limits; the time limits. The retry verdict repeats only what
  the card says it did not carry out, or what is safe twice.
- **SDIO lifetime:** a lease in flight on cancel, timeout and throw; the interrupt's
  waiter on loss, start and shutdown; old function references after a new start; the
  turn's hand-over. `sdio_slot`: partial words, a response kept with a data error, arming.
- **xHCI:** a Disable Slot that fails or never completes halts the controller, and pages
  go back only after a completed disable or a halt. A halt that fails quarantines them.
  Controller values that size an allocation are bounded (scratchpads, slots, contexts,
  the ring array). Each allocation's failure path gives back what it took. Stale slot
  IDs and event pointers are checked.
- **PCIe:** bus-number exhaustion closes the bridge; depth, capacity and capability loops
  are bounded; size arithmetic saturates; waits have limits.

## Close-out questions

1. **Unwritten contracts.** That `slots_[where.parent]` must be a live record whenever
   `parent >= 0`, `pending_` included (SXP-01). That one task at a time may enable a
   function (SXP-08). That the endpoints dropped are those named by the command (SXP-02).
2. **Contracts without cases.** `disable()` followed by `enable()` on a slow card; the
   "with decoding off" sentence for a bridge's own BAR; `poll()` after a halt that sticks,
   with a second doomed slot. Only these were compared, not every sentence of each header.
3. **Callers that repeat an old belief.** None found; callers outside the three components
   were not searched beyond the ones named here.
4. **Rows that cite a dispatcher.** Not checked: no compliance row was read.
5. **Comments checked and found wrong.**

| path:line | says | code does |
|---|---|---|
| `hal/xhci/include/vtr/xhci/detail/xhci_impl.hpp:166` | an event that halts the controller leaves nothing below to do | issues the next doomed slot's Disable Slot when wedged (SXP-09) |
| `libraries/platform/pci/include/vtr/pci/topology.hpp:559` | what did not fit is left with decoding off | a bridge with an open window decodes its unassigned BAR (SXP-07) |
| `libraries/storage/sdio/include/vtr/sdio/bus.hpp:219` | `lost()`: no start() has succeeded since | a start() that fails clears it too |

Checked and correct: the rest of `bus.hpp`'s `start()` and `wait_interrupt()` comments, and
`xhci.hpp`'s paragraph on failed commands that were to stop DMA.

## What was read, and what was not

- **Read in full:** the SDIO public headers, `bus_impl.hpp` and the simulated card;
  `sdhci.hpp` and `sdhci_impl.hpp`; `xhci.hpp`, `xhci_impl.hpp` and `xhci_events.hpp`;
  `pcie.hpp` and `topology.hpp`; the specification's chapters 3 to 6 and 16.
- **Sampled:** decision 0219's context, `pci.hpp`, every test file, `sim_xhci.hpp`,
  `sim_config.hpp`, the SD Host Controller specification (abort and card interrupt only).
- **Not checked:** the fuzz targets and whether they reach these paths, READMEs,
  benchmarks, `spec.hpp` of xhci, callers in `platforms/`, compliance rows. No mutation
  spec was run, so how strong the existing tests are is unknown. Only `linux-gcc` was
  built: no sanitizer, no Clang, no QEMU, no hardware.

## For the owner

- `plan/phase-13f-peripheral-drivers.md`, the SDIO item: `partial` until SXP-04 to SXP-06
  and SXP-08 are fixed.
- The same file's xHCI pages item: `partial` until SXP-01 is fixed. It should not ship
  with hubs selected before that. SXP-02 and SXP-03 are older and need items of their own.
- The PCIe enumeration item: SXP-07 as an open sub-item.
