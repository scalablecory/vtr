# Gap review: one I/O model over more backends

Part of the [gap review of 2026-12-11](README.md).

How to read this file: the backend findings (GAP-31 to GAP-34) and the side-by-side
table stand as written. GAP-30's list of what the I/O concepts need was written
against the current stream contract; the contract proposed afterwards
([06-streams.md](06-streams.md)) answers its stream items differently, and
[05-buffers.md](05-buffers.md) carries the buffer analysis further.

## H. One I/O model over more backends

The owner (2026-12-11), agreeing with GAP-28's shape ("this sounds right"): "i want to
support Windows IOCP, Registered I/O, and IO Rings. i want the I/O concepts in this
project to be general, so that things built on top can be built in just one way. but,
i want them to extract maximum performance and not pay for what they don't need. we
should also add a linux epoll backend."

In the plan today: one line, phase 14's "`iocp` and hosted Windows support".
Registered I/O, Windows I/O rings and epoll appear nowhere. What follows about the
Windows interfaces is from memory of their documentation, not checked here; each
finding says what to verify.

### The backends side by side

What each one is decides what the concepts must allow.

| | io_uring | epoll | IOCP | Registered I/O | Windows I/O ring |
|---|---|---|---|---|---|
| Model | completion | readiness | completion | completion, queues polled in user mode | completion, after io_uring |
| Covers | sockets, files, TAP | sockets, TAP, eventfd; not regular files | sockets and files | sockets only (TCP and UDP) | files only, as far as I know |
| Who chooses a receive buffer | the kernel, from a buffer ring (GAP-26), or the caller | the caller, at the moment the socket is readable | the caller, at submission (a zero-byte receive first defers the choice) | the caller, at submission | the caller, at submission |
| Buffer restrictions | none; registered buffers optional and faster | none | none; buffers locked while pending | **every buffer must lie in a registered region** | registered buffers optional and faster |
| System calls on the hot path | one per loop pass | one per operation plus the wait | one per operation unless it completes inline | none to submit a batch or to reap | one per batch |
| Cancellation | by key | trivial: stop waiting | `CancelIoEx` | by closing the socket only | by operation |
| Why have it | the fast Linux path | runs where io_uring is disabled or absent: container sandboxes, hardened hosts, old kernels | the general Windows path | the fast Windows socket path | the fast Windows file path |

Three things follow.

1. **A caller-supplied buffer cannot be the only way to read or write.** Registered
   I/O accepts nothing outside its registered regions; io_uring's and the I/O ring's
   fast paths want registered memory too; a driver with an IOMMU wants DMA memory. If
   library code brings its own buffer, these backends must copy or refuse.
2. **A backend-supplied buffer cannot be the only way either.** epoll and IOCP have no
   pool of their own and work with any memory.
3. **So the one way must be: the stream says where its buffers come from.** Code above
   asks the stream for a buffer to write into and receives buffers from it when
   reading. On a backend with no requirements that pool is an ordinary one the
   composition supplied; on the others it is the registered region. The code is the
   same and is resolved at compile time.

### GAP-30: what the I/O concepts need so that upper layers are written once

This extends GAP-28 and is written up as decision 0053 (proposed, on this branch).

- **Every stream and socket exposes its buffer source.** `s.buffers()` returns a
  `buffer_source` (GAP-28). Reading is `read_buffer`; writing is "acquire from
  `s.buffers()`, fill, `write_owned`". For `http` this replaces the `conn_pool` and
  `resp_pool` arguments: the response buffer comes from the stream it will be sent
  on, so it is registered memory on Registered I/O and io_uring, has frame headroom
  on the native stack, and is plain memory elsewhere.
- **`read(lease)` and `write(lease)` with foreign memory stay, as the general
  fallback**, with a stated cost: a backend that requires registered memory copies
  through one of its own buffers (counted in its stats), so nothing built on the old
  calls breaks, and the cost is visible.
- **Capabilities stay compile-time concepts with helpers**, as today
  (`owned_write_stream`, `gather_write_stream`): the helper picks the best path with
  `if constexpr`, so a build for one backend contains none of the others' code and no
  run-time flags. A program that must choose a backend at run time (io_uring where
  allowed, epoll otherwise) uses a separate type-erasing adapter target and pays for
  it only there.
- **Completion may be inline.** Readiness backends and IOCP with skip-on-success
  finish most operations inside the call. `slot_awaiter` already allows an operation
  that "completed inline" not to suspend; the contract's sentence "completions are
  delivered from the backend's poll()" should say so, since on epoll the inline path
  is the common one and must not cost an operation slot.
- **Contracts the new backends show to be missing** (none exists today):
  - batched datagram send and receive (several datagrams, or one buffer cut into
    segments, per call): io_uring and epoll with UDP segmentation offload, Registered
    I/O's queues; needed by QUIC (GAP-27 item 3);
  - a byte-granular file (read and write at an offset) beside `block_device`, which
    the I/O ring and io_uring serve directly and static file serving needs (GAP-10);
  - sending a file range to a stream without copying (`sendfile`, `splice`,
    `TransmitFile`), as an optional capability;
  - a wake-from-another-thread contract: `uring::doorbell` is an eventfd today; IOCP
    posts a completion packet, epoll uses an eventfd too. Whether it is already a
    concept was not checked.
- **More than one completion source in a loop.** The contract has "exactly one
  blocking source drives an event loop; the others are polled". On Windows a
  composition can have three (the completion port, Registered I/O's completion
  queue, an I/O ring), so the secondary ones need to wake the blocking one when they
  have work (Registered I/O can notify through a completion port; the I/O ring
  signals an event). To be designed with the first Windows backend, not before.
- **The contract suites are what make "one way" true.** Each new backend passes
  `io/testing/stream_contract.hpp`, the datagram, packet, block and clock suites
  unchanged. Four more backends against the same suites is the strongest test the
  concepts will have had; expect it to find places where the suites assume
  io_uring's or the simulator's behaviour.

### GAP-31: a Linux epoll backend

- **Why.** io_uring is switched off in many places the hosted libraries would run:
  default container sandbox profiles and some hardened distributions and cloud hosts
  block its system calls. Today `uring::ring::init` fails there and there is no
  alternative, so the standalone HTTP library, the project's flagship hosted
  product, cannot run. This is a reach problem more than a speed one.
- **Shape.** `hal/linux/epoll`: an `io::blocking_event_source` over `epoll_pwait2`
  (nanosecond timeouts), edge-triggered; each operation tries its system call first
  and waits only on `EAGAIN`. The same stream, listener, datagram and TAP types as
  `uring`, passing the same contract suites.
- **Where it is better than it sounds.** `read_buffer` is natural here: the buffer
  is taken when the socket is readable, so idle connections hold none, with no
  kernel feature needed. Sends that the socket buffer accepts complete inline with
  no wait at all.
- **What it cannot do.** Regular files are not pollable: `block_file` stays on
  io_uring, or uses kernel AIO behind an eventfd (a decision for the record). No
  linked send and shutdown (two calls); zero-copy sends only through `MSG_ZEROCOPY`
  and the error queue, later if at all.
- **Size.** M. A benchmark against `uring` on the same workload belongs with it: it
  gives the io_uring numbers a meaningful baseline for the first time.

### GAP-32: Windows I/O completion ports

- **In the plan** as one line of phase 14. What that line contains:
  - the toolchain, settled in direction by the owner (2026-12-11): clang on Windows,
    which Visual C++ supports ("i believe clang works on windows and is even supported
    by vc++"). That is clang targeting the Microsoft ABI (`clang-cl`, or `clang++` with
    the `x86_64-pc-windows-msvc` triple) with Microsoft's standard library and the
    Windows SDK. What follows from it:
    - the portable libraries meet a second standard library for the first time. Every
      target so far uses libstdc++ (CLAUDE.md: the Windows triple cannot use its
      headers), so expect a round of fixes where code leans on libstdc++ or GCC
      behaviour; the hosted libraries become more portable for it. To verify: that
      the installed library has what the project uses from C++23 (`std::expected`
      above all);
    - `vtr_profile`'s flags (`-ffp-contract=off` and the warnings) need their
      `clang-cl` spellings, and the presets a `windows-clang` entry;
    - a decision record for the details (which driver, which library and SDK
      versions, native build in the VM or cross-compiling from the development
      machine with the SDK copied over). With Wine in the development loop (below)
      cross-compiling comes first, and the VM builds natively as the check on it;
  - where the tests run, also settled: a Windows VM on the development laptop, which
    the owner will provide. That keeps the work inside the "no hardware dependency"
    rule in the way QEMU does. What the VM needs:
    - Windows 11 or Server 2022 or later, since I/O rings (GAP-34) do not exist
      before them; Registered I/O and completion ports are older;
    - the Visual Studio Build Tools with the clang component (or LLVM and the
      Windows SDK), CMake and Ninja, git;
    - an OpenSSH server reachable from the development machine, so `tools/check.py`
      can build and run a preset there and report one line per step as it does for
      QEMU; the checkout reaches it by git over that connection or a shared folder;
    - loopback networking is enough for the stream, datagram and clock contract
      suites; nothing needs a second machine.
  - Wine for development when Windows is not available (the owner, 2026-12-11:
    "Wine should be used for development when Windows is not avaliable"). The VM
    stays the authority: a result counts as passing on Windows only from the VM.
    What Wine adds and requires:
    - it is already on the development machine (Wine 9.0), with `clang-cl-20` and
      `lld-link-20`, so the edit, build and run loop needs no VM;
    - it makes cross-compiling from Linux part of the first step, not a later
      refinement: the Microsoft library and SDK headers and import libraries must be
      on the development machine. To settle in the toolchain decision record: how
      they get there (copied from the VM's installation, or fetched by a tool) and
      what their licence allows;
    - a `windows-clang` preset whose tests run through Wine, as the AArch64 preset
      runs through qemu-user, and the same preset run in the VM;
    - coverage is partial. Completion ports are implemented in Wine; I believe
      Registered I/O is not, and I/O rings are not. A test that needs an interface
      Wine lacks calls `SKIP` with the reason, which the project reports as not
      passed, so nothing is taken as verified from Wine alone. To verify first: what
      Wine 9.0 actually implements of the three, and how faithful its overlapped
      socket behaviour is (cancellation, inline completion, `AcceptEx`);
    - a difference between Wine and the VM is recorded with the test that shows it,
      and the VM's behaviour is the one the code follows;
  - the backend: an event source over `GetQueuedCompletionStatusEx`, overlapped
    operations in the existing operation table (its ownership rules are exactly the
    overlapped model's: the operation owns the buffer until its completion),
    `AcceptEx` and `ConnectEx`, skip-on-success for inline completion, `CancelIoEx`;
  - `read_buffer` by a zero-byte receive that completes when data is ready, then a
    receive into a pool buffer, so idle connections pin nothing;
  - timers: the wait's timeout is in milliseconds; finer deadlines need a
    high-resolution waitable timer. The clock contract will show it.
- **Size.** L with the toolchain, the second standard library and the test
  environment; M for the backend alone.

### GAP-33: Windows Registered I/O

- **What it is.** A Winsock extension for high-rate sockets: memory is registered
  once, each socket has fixed-size request queues, and submitting and reaping
  completions are user-mode operations with no system call per packet.
- **How it fits.** It is the reason for GAP-30's rule. Its pool is a registered
  region satisfying `buffer_source`; `read_buffer` and `write_owned` of pool leases
  map onto it directly; a foreign lease is copied through a pool buffer. Its
  completion queue is a polled event source, notified through the completion port
  when the loop sleeps (GAP-30, more than one source).
- **Limits to state.** Sockets only. Queue sizes are fixed when the socket is
  created, so the stream's limits are compile-time or creation-time values, which
  matches the project's style. A receive names its buffer at submission, so an idle
  connection does pin one: the opposite trade from IOCP's zero-byte receive, and a
  reason a composition might choose either.
- **Verify first.** Cancellation semantics, on the Windows VM (GAP-32). Wine very
  likely cannot run this backend, so its development needs the VM from the start.
- **Size.** M, after GAP-32.

### GAP-34: Windows I/O rings

- **What it is.** The Windows counterpart of io_uring (Windows 11 and Server 2022
  on): submission and completion rings, registered files and buffers.
- **How it fits.** As far as I know it covers file operations only, not sockets, so
  it is the Windows implementation of `block_device` and of the file contract GAP-30
  asks for, beside IOCP or Registered I/O for the network. To verify: its current
  operation list.
- **Size.** S to M, after GAP-32, and only once a storage or file-serving
  composition is wanted on Windows.

### Order within section H

1. Decision 0053 (GAP-28 and GAP-30) accepted, and the contract change made with the
   simulator, `uring` (GAP-26) and the native stack.
2. epoll (GAP-31): the second Linux backend is the cheapest proof that the concepts
   are general, and it needs no new toolchain or host.
3. The Windows toolchain and test decision, then IOCP (GAP-32).
4. Registered I/O (GAP-33), then I/O rings (GAP-34).
