# Gap review: the io_uring backend

Part of the [gap review of 2026-12-11](README.md).

How to read this file: GAP-26 (buffer rings, required by the owner), GAP-27 (other
performance) and GAP-29 stand as written. GAP-28 was the first answer to the buffer
question and became decision 0053: it adds a `read_buffer` capability beside the
existing stream calls. The later discussion went further and redesigned the stream
contract ([06-streams.md](06-streams.md), decision 0054). If that is accepted, read
GAP-28 for its analysis of the pools and platforms, not for its API; if it is not,
GAP-28 is the design.

## G. The io_uring backend and an I/O buffer pool

Added at the owner's request (2026-12-11), after confirming that `hal/linux/uring`
uses no liburing (true: three raw syscalls, the kernel's `<linux/io_uring.h>` only) but
also no buffer rings. The owner: "buffer rings is absolutely required", then asked for
a look at what other performance is left, and for "a clean way to expose an 'I/O
buffer pool' concept" in a stream API that "needs to work for all platforms this
project targets".

Unlike sections A to F ([protocols](01-protocols.md), [radio](02-radio.md)), this one is from the source. Read in full:
`hal/linux/uring/include/vtr/uring/ring.hpp`, `net.hpp`, `tap.hpp`, `src/ring.cpp`,
`src/net.cpp`; `libraries/io/async-io/include/vtr/io/concepts.hpp`,
`slot_awaiter.hpp`; `libraries/core/buffer/include/vtr/buffer/lease.hpp`;
`libraries/core/pools/include/vtr/pools/buffer_pool.hpp`. Sampled: `src/tap.cpp`,
`src/block.cpp`, the `uring`, `tcp` and `netstack` READMEs, `http/server.hpp`'s
connection setup, the simulator's `devices.hpp` outline. Not read: `op_table.hpp`,
the stream contract suite, the native stack's read path beyond its README, the
benchmarks. Nothing was measured: every performance item below is a candidate with a
reason, to be confirmed with `tools/perf/ab.py` and `ring_stats` before it is claimed.

### What the backend already does well

So the list that follows is read in proportion:

- Ring setup prefers `SINGLE_ISSUER | DEFER_TASKRUN | TASKRUN_FLAG`, falls back to
  `COOP_TASKRUN`, and enters the kernel from `poll()` only when the kernel says
  completions wait.
- Submissions are batched: SQEs prepared in a loop pass go in one `io_uring_enter`.
- Waiting uses the extended-argument timeout, so a deadline costs no timer SQE.
- Opcodes are probed at init; completions carry generation-checked ids; a linked
  send and shutdown ride under one slot; gather writes are one `sendmsg`; zero-copy
  sends are opt-in with the lease parked until the kernel's notification.

### GAP-26: provided buffer rings and multishot receive (required by the owner)

- **Evidence.** The only `io_uring_register` call is the opcode probe
  (`src/ring.cpp:157`). Every stream read is one `IORING_OP_RECV` into the caller's
  lease (`recv_ops::submit`, `src/ring.cpp:406`). The README lists "Registered buffers
  and files, multishot receives, SQPOLL" as not supported. Phase 2 said multishot,
  provided and registered buffers "are added in phase 7"; they were not, and the only
  open item is phase 14's measurement of registered buffers on a real NIC.
- **Why it was not adopted, and why that reasoning is incomplete.** The README
  measured about 4% per 64-byte ping-pong message on loopback and noted that
  "provided buffers are the ring's, not the caller's lease, which the stream contract
  would have to allow". Two things that measurement does not weigh:
  - **Memory per idle connection.** A reader today must hand over a buffer before data
    exists. `http::connection::run` takes its buffer from `conn_pool` when the
    connection starts and keeps it for the connection's life, so ten thousand idle
    keep-alive connections pin ten thousand buffers. With a buffer ring the kernel
    picks a buffer when bytes arrive: memory follows active connections, not open
    ones. This is the main reason buffer rings exist, and it is a capacity limit, not
    a percentage.
  - **The ownership objection is weaker than stated.** A `vtr::lease` already carries
    a release function and context (`lease.hpp`), so a buffer the kernel picked can
    be handed to the caller as an ordinary lease whose release puts it back on the
    ring. And the contract already allows a backend to return different storage:
    `io::packet_device::receive` says "The returned lease may be different storage
    from the one passed in (devices with posted receive buffers swap them)". GAP-28
    builds on both.
- **What it consists of.**
  1. `IORING_REGISTER_PBUF_RING` with ring memory the pool owns, one buffer group per
     pool; buffers published with headroom (the address given to the kernel is the
     storage plus the headroom, so the lease that comes back can still take a header
     in front).
  2. Receives with `IOSQE_BUFFER_SELECT`: the completion's flags name the buffer; the
     stream wraps it in a lease. Single-shot first: it already brings the memory
     benefit and fits the existing one-completion slot.
  3. Multishot receive (`IORING_RECV_MULTISHOT`) as the second step. It needs what the
     README called "a multi-completion slot kind": completions arrive with no reader
     waiting, so the stream holds a bounded queue of leases, stops re-arming when it
     is full, and re-arms when the kernel ends the multishot for want of buffers
     (`ENOBUFS`).
  4. An abandoned or canceled receive that was given a buffer returns it to the ring
     in the terminal hook, as `accept_ops` closes a descriptor nobody claimed.
  5. Later, behind probes: receive bundles (several buffers in one completion) and
     incremental consumption of large buffers. The installed kernel headers do not
     define either constant, so the project would carry its own definitions, as it
     must for anything newer than the distribution's headers.
- **Rules it must meet.** Exhaustion is a failure, not a timeout: a receive that ends
  with no buffer suspends until one is released (the pool needs a waiter list), never
  retries in a loop. A lease is released on the core that owns the ring (the ring is
  single-issuer; decision 0029 keeps per-core state unshared), checked in debug
  builds. A pool outlives its leases, as `~buffer_pool` already asserts.
- **Size.** M, with GAP-28's contract change decided first.

### GAP-27: other performance left in the io_uring backend

Ranked by expected effect. "Evidence" is where the code shows it; none is measured
here.

| # | Candidate | Evidence | Expected effect | Size |
|---|---|---|---|---|
| 1 | **Multishot accept.** | `accept_ops` is single-shot. The README measured it: 14.2 to 14.7 µs per connection against 17.6 to 18.4 (about 20%), and declined it as under 0.1% of request cost at 1000 requests per connection. | Large for short-lived connections (no keep-alive, health checks, proxies' upstream churn). It needs the same multi-completion slot as GAP-26 step 3, so its cost drops once that exists. | S after GAP-26 |
| 2 | **Registered buffers** (`IORING_REGISTER_BUFFERS`) for zero-copy sends and for `block_file`. | `SEND_ZC` is issued with an ordinary address (`submit_send`), so the kernel pins the pages on every send. `block_file` opens `O_DIRECT` and uses plain reads and writes, which pin per request too. | Removes per-operation page pinning: the precondition for zero-copy sends paying off, and a direct gain for `O_DIRECT` storage. With GAP-28 the pool registers its memory once and the ring recognises its leases by address, so no caller changes. | M |
| 3 | **UDP segmentation and receive offload** (`UDP_SEGMENT`, `UDP_GRO`) and multishot `recvmsg`. | `udp_socket` does one `RECVMSG` and one `SENDMSG` per datagram, each with a `msghdr` and control buffer. | Decisive for QUIC and HTTP/3 on Linux (phase 11): hosted QUIC stacks get most of their throughput from sending and receiving many datagrams per system call. Not in the plan. | M |
| 4 | **One enter instead of two when a loop pass both submits and sleeps.** | `ring::wait` calls `flush()` (an enter when SQEs are queued) and then enters again to wait. One `io_uring_enter(to_submit, min_complete = 1)` does both. | Up to one system call saved per pass that submits and then finds nothing ready, which is the common case for a receive on an idle connection. `ring_stats::enters` already counts it, so the gain is easy to measure. | S |
| 5 | **Direct descriptors** (registered files, accept and socket straight into the table, `IORING_OP_CLOSE`). | Every operation carries a plain descriptor. Closing is `cancel_fd` (a scan of live slots and a flush) and then `close(2)`; `shutdown_write()` and `socket()` are synchronous calls too. | Saves the descriptor lookup per operation and two system calls per connection teardown. The README measured "no difference" for a registered descriptor on loopback ping-pong, so this is worth it only for connection churn; keep it below items 1 to 4. | M |
| 6 | **A registered ring descriptor** (`IORING_REGISTER_RING_FDS`, `IORING_ENTER_REGISTERED_RING`). | `enter()` passes the ring's ordinary descriptor every time. | Small and nearly free: one registration at init removes a descriptor lookup from every enter. | S |
| 7 | **The TAP path, one read and one write per frame.** | `tap_device::receive` is one `IORING_OP_READ` per frame; transmit one `WRITE` or `WRITEV`; receive offload is off (`TUNSETOFFLOAD` none). | The native stack on Linux pays a full operation per packet. Provided buffers with a multishot read would help; receiving coalesced frames would help more; AF_XDP (GAP-7) is the real answer for a NIC. Matters only if the Linux native-stack composition is to be more than a debugging vehicle. | M |
| 8 | **Slot payload size.** | `op_payload` holds a `msghdr`, an `iovec`, a `sockaddr_in` and 64 bytes of control data for every operation, though a stream receive or send uses none of them. | Cache footprint of the hot slots and memory per `sized_ring`; a per-operation-kind payload would shrink the common case. Minor; measure before touching. | S |
| 9 | **Busy polling on real NICs** (`IORING_REGISTER_NAPI`) and receive hints (`IORING_RECVSEND_POLL_FIRST`, the socket-not-empty completion flag). | None used. | Latency on a real NIC only; nothing to gain on loopback. Belongs with phase 14's real-NIC measurements. | S |

Considered and not recommended: SQPOLL (a second thread contradicts the single-issuer,
deferred-task-run design and the one-core-per-executor model); `MSG_RING` for
cross-core wakeups (measured and declined in the README for a stated reason);
batching the completion-queue head update (a plain store on x86-64 and AArch64).

One functional gap found on the way, not a performance item:

- **GAP-29: the hosted sockets are IPv4 only.** `net.hpp` uses `sockaddr_in` and
  `io::ipv4_endpoint` throughout; the README lists "IPv6 sockets, Unix sockets" as not
  supported. Phase 9 gave the native stack IPv6, so the Linux composition of the web
  application now lags the no-OS one, and the "three implementations per abstraction"
  rule is unmet for IPv6 streams and datagrams. Size: S to M.

### GAP-28: an I/O buffer pool in the stream contract

**The problem in one sentence.** Today the reader supplies the buffer
(`read(lease)` appends into the lease's spare region), but the fast paths on every
platform want the *backend* to supply it: the kernel picks from a buffer ring, a NIC
driver hands over the frame it posted, a registered region is the only memory a
zero-copy operation may use.

**What already exists to build on.**

- `vtr::lease` is a unique owner with a release function and context. Any owner can
  hand one out and get the storage back; nothing about a lease says where it came
  from. It is already the single currency of every I/O contract.
- `vtr::buffer_pool` hands out leases (`try_acquire(headroom)`), but it is a concrete
  class that code names directly (`http::serve` takes `buffer_pool&`).
- The contracts already grow by optional capability concepts beside `byte_stream`:
  `owned_write_stream`, `gather_write_stream`, `segmenting_packet_device`. A stream
  that lacks one is served by a helper (`write_all_gather`).
- `packet_device::receive` may already return different storage, and the native UDP
  socket keeps the receive frame's lease until it is read.

**The design: three small pieces, no new buffer type.**

1. **A pool concept**, so library code stops naming the concrete class:

   ```cpp
   // Something that hands out leases of one size. Exhaustion is an empty lease.
   template <class P>
   concept buffer_source = requires(P& p, std::uint32_t headroom) {
     { p.try_acquire(headroom) } -> std::same_as<vtr::lease>;
     { p.buffer_size() } -> std::convertible_to<std::uint32_t>;
   };
   ```

   `vtr::buffer_pool` satisfies it unchanged. A backend's pool does too: a region
   registered with the ring, DMA-capable memory for a driver, a static array on a
   microcontroller.

2. **A read capability where the stream supplies the buffer**, beside the existing
   ones:

   ```cpp
   // A stream that brings its own buffers for reads.
   //  read_buffer(token): completes with a lease whose active region is the bytes
   //    received (status: their count); an empty lease and 0 mean the peer finished.
   //    The lease is the caller's until it is destroyed, which returns the storage to
   //    wherever the stream took it from. It has the headroom the pool was set up
   //    with. With no buffer available the read waits; it does not fail or spin.
   template <class S>
   concept buffered_read_stream = byte_stream<S> && requires(S& s, cancel_token t) {
     { s.read_buffer(t) } -> awaiter_of<completion<std::size_t>>;
   };
   ```

   The completion type is the one every operation already returns (a status and a
   lease), so awaiting code, cancellation and abandonment rules do not change.

3. **The pool is bound where the stream is made, by the composition root**, not passed
   by the protocol code: a listener is opened with its read pool and the streams it
   accepts inherit it; a connected stream is given one. Protocol libraries call
   `read_buffer` and never see the pool's type, which keeps `http` free of any
   backend (the dependency rule) and lets each platform use the pool type it needs.

And one helper that makes it universal:

- `io::read_buffer(stream, pool, token)`: for a stream that is only a `byte_stream`,
  acquire from the pool and call `read(lease)`; for a `buffered_read_stream`, call
  it directly. Code written once against the helper runs on every stream; the
  capable ones are faster.

**What each platform does with it.**

| Platform | Pool | `read_buffer` | Gain |
|---|---|---|---|
| Linux, kernel sockets (`uring::tcp_stream`) | a `uring` pool registered as a buffer ring (GAP-26) and, for sends, as fixed buffers (GAP-27 item 2) | a receive with buffer selection; later multishot | idle connections hold no buffer; fewer submissions |
| Native stack (`net::tcp_stream`), on virtio or any driver | the stack's frame pool | in-order data that arrived in one segment is returned as the receive frame's own lease, trimmed to the payload: no copy. Otherwise a pool buffer filled from the receive ring, as now | a zero-copy receive path on bare metal, which the lease-in API cannot express |
| Simulator (`sim::stream`) | `vtr::buffer_pool` | from the pool, with fault injection for exhaustion and late release | the contract's third implementation, and the way to test starvation deterministically |
| Constrained profile (Cortex-M, RV32) | `fixed_buffer_pool` in static storage | as the native stack | nothing new required: no heap, no atomics |
| Windows `iocp` (phase 14) | a registered-I/O buffer region | the same shape | the contract does not need revisiting for it |
| TLS over any of them (phase 10) | its transport's | records opened in place in the transport's lease, returned trimmed to the plaintext | decryption without a copy; a reason to settle this before the TLS stream adapter is written |

The same pool serves the write side with no new call: `write_owned(lease)` already
transfers ownership, and a ring that registered a pool's memory can recognise the
lease by its address and use the registered-buffer form of the operation.

**The one real consequence for callers: bytes no longer accumulate in one buffer.**
`read(lease)` appends, so a parser sees a request head grow in place. `read_buffer`
returns a fresh lease each time. For `http`:

- The common case, a whole request head in one read, parses in place in the buffer
  the stream returned. No copy, and no buffer held while idle.
- A head split across reads takes the slow path: acquire a connection buffer (as
  today), copy the first part in, and continue with `read(lease)` appending to it.
  This is exactly today's behaviour, entered only when needed.
- Bodies and streamed uploads pass leases through as they come.

`vtr::chain` (a bounded sequence of slices with a parsing cursor) exists for the
alternative of parsing across buffers; the copy-on-split path is simpler and should
be measured first.

**Hazards to write into the contract.**

- **Held leases are held resources.** On Linux a lease the application keeps is a
  buffer the kernel cannot receive into; on the native stack it is a receive frame the
  device cannot refill, so it must count against the TCP receive window as the
  receive ring does. A slow consumer must therefore be bounded by the pool, with
  counters for exhaustion.
- **Release on the owning core.** As in GAP-26.
- **Buffer size is the pool's, not the reader's.** A reader that needs N contiguous
  bytes cannot ask for them; it assembles them (the slow path above).
- **Cancellation.** A canceled `read_buffer` that already received bytes reports
  them, as `read` does; one that received none returns an empty lease and the buffer
  is back in the pool before the completion is delivered.

**What changes, in order.**

1. A decision record amending decisions 0011 (I/O contracts) and 0012 (leases and
   pools): the two concepts, the binding rule, the hazards. Written as decision 0053
   (proposed) after the owner agreed with this shape, and extended there by GAP-30
   (`buffers()` on the stream, the rule for foreign leases, inline completion).
2. `buffer_source` and `buffered_read_stream` in `async-io`, the `io::read_buffer`
   helper, and cases in `io/testing/stream_contract.hpp`: end of stream, cancellation
   with and without data, an abandoned read, pool exhaustion and recovery, release
   after the stream is closed.
3. The three implementations, so the abstraction is settled by the project's own
   rule: the simulator (first, with exhaustion faults), `uring` (GAP-26), the native
   stack (frame handoff).
4. `http` on the helper, with the split-head slow path; then the datagram analogue
   (`receive_buffer` on `datagram_socket`), which the native UDP socket nearly has.
5. Numbers: memory per idle connection and per-request cost before and after, on the
   kernel-socket and native compositions (`tools/perf/ab.py`).

Size: M for the contract, helper, simulator and contract cases; M for `uring`
(GAP-26); M for the native stack's handoff; S for `http`.
