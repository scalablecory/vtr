# 0212: Files on Windows I/O rings

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/windows/iocp/`, `hal/windows/ioring/`

## Context

GAP-34: files on Windows under `io::block_device`. The completion port can read and write
files too, one system call for each transfer. An I/O ring takes a batch in one call, and
has its own completion queue in shared memory. It has no sockets, so a program with both
needs one wait over two mechanisms.

The hard part is the end. `CloseIoRing` returns at once, and a read that was under way
later wrote into its buffer (seen in a probe). Memory given back after the close is still
Windows'.

## Alternatives

1. Files on the completion port with `ReadFile` and `WriteFile`: no second mechanism, a
   system call per transfer.
2. A ring with a loop of its own: it cannot wait for sockets, so a program with both polls
   one of them.
3. A ring served by the port's loop. The one chosen.

For flush: the ring's own operation, `FILE_FLUSH_DATA`, or `FlushFileBuffers` on another
thread.

## Decision

- **1. The port serves the ring through a hook,** `iocp::packet_source`. Each pass of the
  port first lets the ring submit what was queued, in one call, and deliver what has
  ended. Before the port sleeps, the ring asks for one packet on it, through a wait
  completion packet tied to the event Windows sets for new completions. A program without
  a ring pays one test for null per pass. Registered I/O is to use the same hook.
- **2. Nothing is freed before Windows is done.** The lease is in the ring's slot until
  the terminal completion. `~ring` cancels everything, collects every completion, and
  closes only then. It blocks for that long.
- **3. Each transfer holds two places in the completion queue,** its own and one for its
  cancel. Without the second, a full ring has no room for the requests that would end it,
  and its destructor waits for good on a read that never ends (a test found it).
- **4. Exhaustion is answered at once** (decision 0124): a transfer beyond the queues, or
  one Windows has no memory for, is `no_buffer_space`. A submission that fails for a
  passing shortage stays queued and is tried again, after a sleep of 1 ms when nothing
  else is to do.
- **5. A file's handle closes after its last operation,** unlike a socket's in
  decision 0211. A queued request names the handle by number, and another file could have
  that number by the time it is submitted.
- **6. A flush is `FlushFileBuffers` on a thread of Windows' pool.** The ring's flush runs
  inside the submit call and held the port's thread for 1.4 to 53 ms. `FILE_FLUSH_DATA`
  returned in 24 to 81 microseconds, too soon to have waited for the disk, so it cannot
  back a promise of durability. The pool's thread runs none of the program's code: it
  hands the slot back over a lock-free list and sets the ring's event.
- **7. A durable write is written through on an unbuffered file and flushed after on a
  cached one,** where Windows refuses write-through through a ring.
- **8. Rings that cannot write are refused when the ring is made.** Interface versions 1
  and 2 read only. The functions are looked up at run time, so a program starts on a
  Windows without them.
- **9. Memory is registered, files are not** (2026-12-23; `INTENT.md`, "One concept over
  many ways of doing I/O"). `ring::register_memory` names memory, any pool's, and a
  transfer finds by its buffer's address whether it is there. So `block_file`, its leases
  and the code above do not change, and a refusal by Windows costs speed, not a transfer.
  Regions are only added: Windows drops a region by waiting, inside the submit call, for
  the transfers under way in it (item 4 of the evidence).

What the ring promises, and what ends each promise (cases of
`hal/windows/ioring/tests/ioring_ring_test.cpp`, and of
`hal/windows/ioring/tests/ioring_block_test.cpp` where the name starts with "block_file"):

| Promise | Ends with | Test case |
|---|---|---|
| A transfer's buffer stays while Windows may use it | its terminal completion, even with the coroutine gone | "an abandoned read keeps its buffer until Windows lets go" |
| Windows writes nothing after the ring is gone | the ring's destructor, which waits for the last | "a ring destroyed with a read under way ends it before the buffer is free" |
| A flush's slot stays while the pool's thread has it | the destructor, which waits for the thread too | "a ring destroyed with a flush under way waits for it" |
| A full ring can still be ended | the cancels, whose places are kept | "a full ring destroyed cancels everything in it", "closing a file cancels its operations in a full ring" |
| A request's handle is the file it was made for | the file's last operation | "closing a file ends its reads as closed, and its handle after the last" |
| An operation can be canceled wherever its file moved | the file's close | "a file moved with reads under way takes them along" |
| A coroutine is resumed only by the port | the operation's delivery | "a canceled read ends as canceled, and only from the port" |
| The port gets no packet of a ring that is gone | the ring's destructor | "a port goes on after a ring that waited on it is gone" |
| A durable write is on the disk when it says so | its completion | "block_file: a durable write is flushed when cached and written through when unbuffered" (the calls made; no power was cut) |
| A sleeping loop learns that a flush ended | the ring's event | "block_file: a flush that ends while the loop sleeps wakes it" |

## Consequences

- A program with a disk that hangs hangs in `~ring`: Windows offers no way to take a
  buffer back from it.
- A flush uses a thread, the only one in the backend. Unbuffered transfers of the same
  file wait for it in Windows.
- Half of the completion queue is kept for cancels that rarely come: a ring carries half
  the transfers that its queue could.
- A program on Windows 11 21H2 or older has no files through this backend. The completion
  port could serve them, behind the same `block_device`, if one is needed.

## Evidence

Probes on the owner's PC, Windows 11 (build 26300, ring version 400), 2026-12-22:

- **1. The API.** Versions 1 and 2 make a ring without a write; 300 has write and flush.
  The SDK's header ties version 3 to Windows 11 22H2: read, not run. A submission that the
  completion queue has no room for is refused, so completions are never lost. A cancel of
  a pipe's read works; of 200 cancels of disk reads 188 found theirs and none was granted.
- **2. Numbers.** The backend on the quiet machine, `ioring_bench`, median of 5 runs,
  nanoseconds for 4 KiB, completion port against ring: unbuffered reads, 32 under way,
  7,607 against 7,450; unbuffered writes 9,879 against 9,246; cached reads 4,143 against
  3,806; unbuffered reads one at a time 81,165 against 83,262. So it saves 2 to 8% with
  many under way and costs 3% with one (`hal/windows/ioring/README.md` has the ranges).
  **Registered buffers and files were measured only in a rehearsal,** by the probe, with a
  load of about 5: ring, and with both registered, 5,931 and 5,446 for unbuffered reads,
  8,631 and 7,211 for unbuffered writes.
- **3. Flushes.** On the pool, a flush was started in 9 to 34 microseconds. Cached reads
  of the file went on beside it (26 microseconds at worst); unbuffered ones waited about
  2.5 ms.
- **4. Registered memory** (2026-12-23). A request replaces Windows' whole table. One that
  keeps the regions there are and adds one went through beside a read under way, and took 7
  microseconds for a region already registered; a new one took 14 for 1 MiB and 3,686 for
  1 GiB. A request without a region that a pipe's read was using held the submit call until
  the read ended, and so did a refused one, which leaves no table at all. A process that
  waited there could not be ended. 70,000 regions were taken.
