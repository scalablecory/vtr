# 0201: The VMBus guest: who talks to the host, whose shared memory is, and how a device uses a channel

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-22)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/hyperv/`, `platforms/x86_64-uefi/`

## Context

VMBus is how a Hyper-V guest reaches its paravirtual devices: channel messages through the
SynIC to agree on a version, take offers, share memory (GPADLs) and open channels, and then
a pair of rings per channel. Decision 0200 settles where the code lives, what it is written
from, and that the host is untrusted and simulated in the tests. It leaves open the shape:
how a guest without an ACPI interpreter finds the bus, which operations wait and what
giving up on one means, who may touch shared memory when, and what a network or block
driver gets to work with. No specification covers any of it.

## Alternatives

- **Find the bus through ACPI**, as Linux does (`_HID` "VMBus" in the DSDT). That needs an
  AML interpreter; `libraries/platform` reads tables only. What the ACPI node adds is the
  address space for devices with their own memory, which none planned here has.
- **Each operation posts its message and waits for its answer in one coroutine.** Short to
  write. But a coroutine that is destroyed or canceled between its message and the answer
  leaves the host with memory that nobody remembers.
- **Give memory back when the guest stops waiting for it.** The host may still write to it:
  only its answer to a teardown says that it will not.
- **Wait for that answer after a rescind too.** Hyper-V may never send it (item 4). Each
  withdrawal of a device would then cost its shared memory and an offer slot for good, and
  the host would never offer the device again, as its channel id was not released.
- **A `vmbus` template over the hypercall port and register access**, like the SynIC. Every
  image and test would compile it again, for an indirect call saved per hypercall, which
  itself costs a VM exit.
- **A receive callback per channel**, as Linux has. It runs the driver from the interrupt
  path; the packet and block devices here are polled or awaited by their executor.

## Decision

- **1. Contact is the discovery.** On a hypervisor with the "Hv#1" interface, the guest
  proposes a version. If the hypervisor knows no such connection for every version tried,
  there is no VMBus: `no_vmbus`. This is the same on Generation 1 and 2 machines.
- **2. Versions 6.0, 5.3, 5.2, 5.1, 5.0, 4.1 and 4.0, newest first.** From 5.0 the contact
  goes to connection 4 and later messages to the connection the host's answer names; before,
  all go to connection 1. The caller can narrow the list. Older versions belong to hosts out
  of support.
- **3. Only `vmbus::poll()` speaks to the host.** Callers set state and wait for it to
  change; poll posts what the state calls for and takes in what the host says. An operation
  canceled, timed out or destroyed at any point is therefore finished or undone by poll, not
  forgotten. Posts the host has no buffer for are tried again after 1 ms, doubling to 256,
  at most 100 times.
- **4. Shared memory is a lease the bus holds until the host has let go of it:** it answered
  the teardown, refused the memory, answered the unload, or rescinded the channel. A timeout
  and a cancellation change nothing about that. `withheld_pages()` counts what no caller
  waits for any more. If the host neither answers nor rescinds, the memory is never used
  again: a bus destroyed with memory still at the host drops those leases without releasing
  them.

  After a rescind the bus posts nothing more about the channel's memory and returns it one
  second later (`rescind_linger`), however far its sharing or teardown had got. The basis is
  the rescind. Linux's Hyper-V maintainers write that the host answers no request on a
  rescinded channel (commits ccb61f8a99e6, 6f3d791f3006 and 7fa32e5ec28b) and no longer
  accesses its rings (17978524a636, and `hv_pci_bus_exit` in pci-hyperv.c). So Linux posts
  no teardown then and frees the memory (5e030d5ce9d9). FreeBSD says of a revoked channel's
  GPADL that it "will not be touched anymore".

  The second is a margin, not a proof. OpenVMM sends the rescind before it closes the device,
  which may touch the rings for a moment more. Its server does answer a teardown then, but
  without asking the device, so no answer closes that window. An answer to a teardown posted
  before the rescind still ends the wait at once.

  A real host (build 26300, below) did better than the maintainers' word: it answered every
  teardown posted 0.2 s or more after the rescind. The bus still posts none, because older
  hosts are said to stay silent. Whether an answer proves that the device is done is not
  known for Hyper-V either.
- **5. Order at the end of a channel:** CLOSE, then the teardown of its rings. After a rescind:
  CLOSE if the channel was open or its OPEN was posted, no teardown, and RELID_RELEASED once
  no shared memory names the channel. Linux and FreeBSD post that CLOSE too; OpenVMM ignores
  it. The memory does not wait for it. Until RELID_RELEASED the host does not offer the device
  again (Linux commit 34c6801e3310). An OPEN the caller gave up on waits for the host's
  answer or a rescind: a late yes is followed by a CLOSE, and the rings are not torn down
  before. If a CLOSE cannot be posted, the offer is refused (`channel_in_use`) until a
  rescind or a disconnect: the host still has the channel open.
- **6. A contact or unload that was never answered leaves the bus unusable,** as a late
  answer could be taken for another's. After an unload that comes late the bus works again.
- **7. Every wait on the host has a bound:** 10 s for an answer, 100 s for an unload (a host
  may flush storage first). The exceptions are the caller's to bound: a wait for an offer or
  for a packet, which may properly never come.
- **8. An offer has a serial number of the guest's own.** Hosts use channel ids again after a
  release; an offer kept from before then opens nothing.
- **9. The guest's own indices are private.** Each end keeps the index it writes and never
  reads it back. The host's index is checked for range and alignment; a packet's header is
  copied before it is checked, and the packet before anyone sees it. What cannot be true
  makes the ring corrupt for good.
- **10. Signals.** The guest signals the host when it finds the out ring empty and the host
  has not masked signals. It also signals after a read that gives the host the space it asked
  for, which is not in decision 0200's item but in every source read: a host that waits for
  space would otherwise wait for good. A request of the guest's own asks for 8 bytes more than
  the packet, as hosts differ on whether the 8 that are never written count as free.
- **11. A channel belongs to one core,** the one whose virtual processor it was opened for.
  That core's `vmbus_interrupts` routes its event flags. The bus's core reaches it in one case
  only, the end of the channel, through an atomic flag and a wake function the caller gives.
- **12. The channel's interface serves both kinds of device.** `try_send` and `try_receive`
  never wait, for a packet device's `poll()`; `readable` and `writable` are awaited, and look
  at the ring before they suspend. Page lists of a GPA-direct packet are its descriptor
  bytes. A completion with no request outstanding is dropped and counted; which request it
  answers is for the device to check, by looking the transaction id up in its `io::op_table`,
  which refuses an id it has not given out or has already retired.

The sources read, with their revisions, are in decision 0200's list.

### What ends each promise

Each end is one that the simulated host brings about, in a case of `hal/hyperv`'s VMBus
tests.

| Promise | Ended by | The case |
|---|---|---|
| Shared memory is not used again before the host lets go | the answer to its teardown | "memory given up is torn down by nobody waiting, and released when the host lets go" |
| | a rescind, after the margin | "a rescinded channel's memory comes back after the margin, with no teardown posted" |
| | the unload's answer | "memory the host never lets go of is withheld until the bus is disconnected" |
| A channel is open | `close()` | "an open tells the host where the rings are, and a close gives the memory back" |
| | a rescind | "a rescind wakes who waits on the channel, and what they do next throws" |
| | a disconnect | "a disconnect ends every channel, and a new connection knows nothing of them" |
| | a ring that cannot be true | "a write index that cannot be corrupts the ring for good" |
| An offer can be opened | its rescind | "an offer nobody uses is released when it is rescinded, and its slot used again" |
| The bus is connected | a disconnect; a contact never answered | "a contact never answered ends at its bound, and the bus is not used again" |

## Consequences

- An image pays for VMBus only if it names it: `hello_web` on kvm-x86_64 is the same to the
  byte with and without this work.
- The caller's slots bound what the bus remembers: one per offer, one per piece of shared
  memory. Offers beyond them are dropped and counted.
- A host that stops answering costs the guest the memory it held, a bounded loss that the
  README states. A rescind costs nothing but the second: neither memory, nor a slot, nor the
  channel id.
- A device on OpenVMM that is still writing a second after its rescind would write to memory
  the guest uses again.
- Every signal is a hypercall: the monitor pages, by which a guest batches them on old hosts,
  are not used.
- The simulated host and the driver come from one reading of the sources, as decision 0200
  says. QEMU has contradicted neither for version 4.0, nor a real host for 6.0; 4.1 and 5.x
  have run on neither.
- Revisit item 1 when a device needs address space from the VMBus's ACPI node.

## Evidence

- On a real host (Windows build 26300, a Ryzen 9 5950X, a Generation 2 VM with one core,
  2026-12-22) `hyperv_vmbus_demo` ends well with version 6.0: 1 and 100 pages shared and
  taken back, answers held up, an unload and a reconnect. The channel, to Dynamic Memory,
  had two differences from QEMU's: its answers hold transaction id 0, not the request's,
  and capabilities of none are answered with 0, not 7 (why is not known). The simulated
  device answers either way (`hyperv_vmbus_channel_test`).
- There, a network adapter was removed while it sent as fast as it could, three times. A
  probe, not kept, posted GPADL_TEARDOWN 0.2 s and 0.6 s after the rescind, for the receive
  buffer and for the rings, and got each GPADL_TORNDOWN within about 2 ms. Compared every
  0.5 ms for 12 s from the moment the guest saw the end, neither the rings nor the receive
  buffer changed, with 60 frames in flight. A write between the rescind and that moment
  would not have been seen.
- `hyperv_vmbus_qemu` and `hyperv_vmbus_smp_qemu` go through every message QEMU's bus
  implements, against its balloon device, on one core and with the channel on another.
- In `hyperv_vmbus_test` an open and a close are canceled, and the channel rescinded, at each
  of 60 moments a microsecond apart: no page is left at the host, or taken back early.
- The same test withdraws a device and offers it again ten times, on a host that answers
  nothing after a rescind and on one that does: one offer slot, two for memory and one
  channel id are enough throughout. A device that writes to the rings 900 ms after the
  rescind writes to memory the bus still keeps.
- KVM reports the end of a message to one route per interrupt source, and QEMU makes a route
  per open channel on the bus's source. That could have lost messages for a guest slow to
  take them. It does not: with a channel open, three answers at once while the guest looked
  away for a millisecond all came, ten times in each of four channels' lives.
