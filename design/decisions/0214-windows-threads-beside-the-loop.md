# 0214: Threads beside the loop on Windows

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13g
- Governs: `hal/windows/iocp/`, `hal/windows/log-windows/`, `libraries/core/core/`

## Context

A Windows web host needs two things from outside its loop's thread. Another thread must be
able to wake a loop asleep on its completion port (decision 0029's targeted wakeup; on
Linux an eventfd read through the ring). And its log goes to a console.

A console's writes wait for the console. A user who selects text in its window, or a parent
that does not read, stops them. Linux writes such an output with O_NONBLOCK; a Windows
console has no such mode. `vtr::panic` prints before it aborts, so on a stuck console it
never aborts.

## Alternatives

For the doorbell:

1. `PostQueuedCompletionStatus` for each ring. Simple and a little cheaper, but each ring is
   a packet of its own, and a post can fail for want of memory where the thread that rings
   has nobody to tell.
2. An event tied to the port by a wait completion packet, all of it made at open. Rings
   before one wake make one packet, and a ring allocates nothing. Chosen.

For the log:

1. Write from the loop. A stuck console stops the server.
2. A thread that writes, fed through a ring of bytes. Chosen.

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

### A panic on a stuck console

- **7. `vtr/core/panic.hpp` has a hook, on Windows only:** one pointer, tested before the
  message is printed. Without one a panic is as before. The hook answers whether the panic
  is to print. If not, the panic goes straight to `abort()`, with its message copied to the
  panicking thread's stack, where a dump would show it.

### The console log

- **8. The loop copies whole lines into a ring of bytes; a thread writes them.** 64 KiB by
  default, set at run time. No lock: two indexes, and an event set only when the thread
  sleeps.
- **9. One producer:** the thread that writes the first line, asserted at every line.
- **10. A line that does not fit is dropped whole and counted.** The notice of how many goes
  in before the next line that fits, so it stands where the lines are missing. After the
  last line it waits for the next one, as on Linux, or for the end.
- **11. The end is bounded.** The destructor gives the thread a set time to empty the
  ring, then cancels its write, then leaves the thread, which owns the memory it uses. The
  thread also gives the console its mode back, since that call hangs like a write. A
  thread whose time is over asks before that call, and gets its answer between two
  cancels: a cancel waits for any call that the thread begins before it returns (evidence
  13).
- **12. A panic waits for the ring as long as the console moves,** up to 2 s. The message
  comes after the last lines. When the 2 s run out it comes in their place, since a console
  that moves can take it.
- **13. Nothing written for 250 ms means stuck, and then the panic does not print:** that
  print would hang. Its message goes to `OutputDebugStringA` only when a debugger is
  attached; otherwise that call may wait for a monitor program that listens to every
  process, which no test here can rule out without disturbing other programs.
- **14. A console may still stick in the panic's own print.** The writer thread leaves its
  write before that print, and calls `abort()` 5 s later. It calls that and not
  `TerminateProcess` so that a dump can be left.
- **15. The hook takes no lock, allocates nothing and prints the message itself.** The C
  runtime's first print takes memory from the heap, and any print takes the lock of its
  `stderr`; another thread may hold either for good.
- **16. Two panics at once** both run the hook, which reads the indexes and sets flags that
  may be set twice. The first `abort()` ends the process. Their messages may interleave.
- **17. A panic on the writer thread is not printed.** Nobody would be left to end a stuck
  print. It aborts at once.
- **18. A log to another output than standard error does not decide about the print,** since
  a stuck one says nothing about standard error. Item 14 still holds.

## Consequences

- A doorbell that nobody waits on does not wake the port. Its rings are counted for the
  next wait.
- **A Windows program without the console log still hangs when it panics on a stuck
  console.** It neither ends nor leaves a dump.
- A crash that is not a panic loses the lines still in the ring.
- The thread writes up to 1 KiB at a time, so a console slower than 4 KiB/s counts as stuck.
- `abort()` prints nothing itself with the release runtime, which vtr's toolchain selects.
  Microsoft's debug runtime prints a line to standard error first, and would hang there.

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
- **5. A stuck console,** a pseudoconsole whose output nobody read. After 3 writes of 1,000
  bytes, `WriteFile` and `WriteConsoleW` wait. `CancelSynchronousIo` ends either with 995.
  The next write waits again.
- **6. Ending the process there.** With writes stuck, on one thread or two, a return from
  `main`, `std::exit`, `_Exit`, `ExitProcess`, `abort` and `TerminateProcess` end it. But a
  thread started meanwhile hangs in the console before its first line. With one, a return
  from `main` and `_Exit` hang: the thread's stack and `_Exit`'s, which waits in
  `LdrLoadDll`, suggest the loader's lock. `abort` and `TerminateProcess` end it.
- **7. A panic,** two runs alike. The print as `vtr::panic` makes it: still there after 6 s.
  The same with `abort()` from another thread after 1 s: ended. No print and `abort()` at
  once: ended, with the other thread's write canceled or still stuck. `abort()` on the
  writing thread, and on both at the same moment: ended.
- **8. `OutputDebugStringA`.** 65 and 99 microseconds with no debugger; 49 to 85 with one,
  which received the text.
- **9. The heap.** With another thread holding the process heap's lock, a process's first
  print to `stderr` did not return; one that had printed before did.
- **10. Ctrl+C.** On a pseudoconsole nobody reads, Ctrl+C typed and the console closed did
  not end the process: no thread for the event had started in it after 4 s. The console's
  host is stuck itself, so nothing in the program can answer.
- **11. Text selected in a console's window** (hidden, select all sent to it) stops the
  writes and nothing else: threads start, and Ctrl+C, closing the window, `std::exit`,
  `_Exit` and a panic end the process.
- **12. `SetConsoleMode` on a pseudoconsole nobody reads** does not return.
- **13. `CancelSynchronousIo` waits** (2026-12-26). A thread read from an empty pipe, was
  cancelled, and read at once from a second one, which got its byte 1.5 s later: the
  cancel returned after 1,500 ms. When the thread waited for an event instead, or ended,
  it returned after 0 ms. To have the thread's second call come first, both ran on one
  processor, the one that cancels at a lower priority. An end that cancels a stuck write
  before `SetConsoleMode` hung so in 5 of 5 processes looked at with a debugger, the one
  thread in `CancelSynchronousIo` and the other in `SetConsoleMode`.

**Not verified: that `abort()` leaves a dump here,** which is the reason to prefer it to
`TerminateProcess`. The exit code was 0xC0000409, the one that Windows' error reporting
handles, but the probes turn that reporting off, and it stays off on the owner's PC.
