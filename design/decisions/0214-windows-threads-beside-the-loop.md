# 0214: Threads beside the loop on Windows

- Status: proposed (decided by Claude under the owner's delegation of 2026-12-13)
- Date: 2026-12-23
- Phase: 13g
- Governs: `hal/windows/iocp/`

## Context

A Windows web host needs help from outside its loop's thread. Another thread must be able
to wake a loop asleep on its completion port (decision 0029's targeted wakeup; on Linux an
eventfd read through the ring).

## Alternatives

For the doorbell:

1. `PostQueuedCompletionStatus` for each ring. Simple and a little cheaper, but each ring is
   a packet of its own, and a post can fail for want of memory where the thread that rings
   has nobody to tell.
2. An event tied to the port by a wait completion packet, all of it made at open. Rings
   before one wake make one packet, and a ring allocates nothing. Chosen.

## Decision

### The doorbell

- **1. A ring adds to a count, then sets the event.** Any thread, any time; it cannot fail
  and allocates nothing. Opening throws what Windows refuses.
- **2. The event is auto-reset and tied only while a wait is pending.** It stays set until a
  tie or a packet takes it. So a ring at any moment is either in the count that is read
  next, or has left the event set for the next tie, whichever of the two the owner does
  first. A packet may therefore find a count that was read already; the wait goes on.
- **3. It uses the wait completion packet functions that the port's timer uses.** ntdll
  exports them. Microsoft documents them in its developer notes, which say that no header
  or import library declares them; the page of `NtAssociateWaitCompletionPacket` names no
  oldest Windows. The phnt headers guard them with Windows 8.
- **4. The packet names the doorbell's state, which can outlive the doorbell.** Close
  cancels the tie and removes a queued packet. But the port takes up to 64 packets at once,
  so a coroutine resumed by one of them can destroy a doorbell whose own packet is among
  the others. Then the cancel finds nothing, and the state frees itself when the port
  reaches it (as decision 0213 item 10's).
- **5. Close it only when no thread can still ring it,** as on Linux.
- **6. A program without a doorbell pays nothing:** it is one more `packet_source`, in a
  header and a source file of its own.

## Consequences

- A doorbell that nobody waits on does not wake the port. Its rings are counted for the
  next wait.

## Evidence

Probes on the owner's PC (Windows 11 build 26300), 2026-12-23, machine not quiet.

- **1. The tie.** An event set three times before it: one packet. Set again before that
  packet was taken: one more at the next tie. Set while not tied: none until the tie.
- **2. The close.** Packet queued: the cancel with removal answers 0 and none is left;
  closing the packet's handle takes it away too. Packet already taken: STATUS_CANCELLED.
- **3. No lost ring.** 200,000 rounds of two threads that wake each other lost none. Of
  1,000,000 rings by four threads all were counted, in 118,880 wakes.
- **4. Cost,** one run: a ring on an event already set 282 ns; tie, set and take 990;
  post and take 606.
