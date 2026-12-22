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
- **Give memory back when the guest stops waiting for it**, or at a rescind. The host may
  still write to it: only its answer to a teardown says that it will not.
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
  the teardown, refused the memory, or answered the unload. A rescind, a timeout and a
  cancellation change nothing about that. `withheld_pages()` counts what no caller waits for
  any more. If the host never answers, the memory is never used again: a bus destroyed with
  memory still at the host drops those leases without releasing them.
- **5. Order at the end of a channel:** CLOSE, then the teardown of its rings, then, if it
  was rescinded, RELID_RELEASED once no shared memory names the channel. The CLOSE goes out
  after a rescind too. An OPEN the caller gave up on waits for the host's answer: a late yes
  is followed by a CLOSE, and the rings are not torn down before.
- **6. A contact or unload that was never answered leaves the bus unusable,** as a late
  answer could be taken for another's. After an unload that comes late the bus works again.
- **7. Every wait on the host has a bound:** 10 s for an answer, 100 s for an unload (a host
  may flush storage first). The exceptions are the caller's to bound: a wait for an offer or
  for a packet, which may properly never come.
- **8. An offer has a serial number of the guest's own.** Hosts use channel ids again after a
  release; an offer kept from before then opens nothing.
- **9. The guest's own indices are private.** Each end keeps the index it writes and never
  reads it back. The host's index is checked for range and alignment; a packet's header is copied before it is checked, and the packet
  before anyone sees it. What cannot be true makes the ring corrupt for good.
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

## Consequences

- An image pays for VMBus only if it names it: `hello_web` on kvm-x86_64 is the same to the
  byte with and without this work.
- The caller's slots bound what the bus remembers: one per offer, one per piece of shared
  memory. Offers beyond them are dropped and counted.
- A host that stops answering costs the guest the memory it held, a bounded loss that the
  README states.
- Every signal is a hypercall: the monitor pages, by which a guest batches them on old hosts,
  are not used.
- The simulated host and the driver come from one reading of the sources, as decision 0200
  says. QEMU has contradicted neither for version 4.0; for 5.x and 6.0 only a real host can.
- Revisit item 1 when a device needs address space from the VMBus's ACPI node.

## Evidence

- `hyperv_vmbus_qemu` and `hyperv_vmbus_smp_qemu` go through every message QEMU's bus
  implements, against its balloon device, on one core and with the channel on another.
- In `hyperv_vmbus_test` an open and a close are canceled, and the channel rescinded, at each
  of 60 moments a microsecond apart: no page is left at the host, or taken back early.
- KVM reports the end of a message to one route per interrupt source, and QEMU makes a route
  per open channel on the bus's source. That could have lost messages for a guest slow to
  take them. It does not: with a channel open, three answers at once while the guest looked
  away for a millisecond all came, ten times in each of four channels' lives.
