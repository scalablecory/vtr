# Phase 12k: Speed, from the whole-repository review

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

**Accepted in M6 on 2026-12-23** (the owner; "The owner's answers" at the end). Proposed
the same day. The owner's words that
day: "in a background thread, have an agent do a read-only, static analysis only, review
of the entire repository as a high quality enthusiast high perf design. the review should
be conducted systematically, every file." The lead session then offered a phase document
for its speed findings, and reports that the owner said yes. Shown a summary of this one
and asked about it, the owner said "push the speed-plan branch". Claude's reading: that is
the document alone. The owner then accepted the phase, its milestone and the split of what
may start before M5. The order inside it, the limits, the stop conditions and the byte
budgets are Claude's estimates, which the lead may change with a reason. The owner, the
same day: "i don't know what size budget you think i accepted. i'm not tracking any size
budget. i'm not personally reviewing these plans." The budgets are check points: work that
goes over one asks the lead.

The review read code and measured nothing. So a finding here is a suspicion with a place
in the code, and each item starts with the measurement that can end it. Lines are those
of main at 9ccb666fb, checked again on the branches `hyperv`, `windows` and `pi` as they
were on 2026-12-23. The review is
[plan/reviews/2026-12-23-whole-repo/](reviews/2026-12-23-whole-repo/README.md); its ids
(`WR-`, an area's letter, a number) stand on the items below that answer them.

**Reached when** every item below is done or ended by its own measurement, the result is
in the README of the component it concerns, a gain that did not appear is recorded like
one that did, and the closing review has nothing open.

## First, what already waits

The largest gains known are measured, built and waiting for the Linux lead. They are not
items here, but they come first, because they change what every item below measures. They
are patches in `plan/briefs/windows-pc-patches/`, and phase 13g has their open items.

| Patch | Measured, large answers |
|---|---|
| web-host-crypto: TLS and QUIC use the CPU's AES | HTTPS on KVM 21 to 157 MB/s |
| linux-nodelay: no Nagle's algorithm on the Linux process | HTTP 97 to 155, then 469 to 488 MB/s |
| h3-send-ring: a long HTTP/3 answer borrows a 32 KiB ring | HTTP/3 on Hyper-V 3.5 to 14.1 MB/s |
| quic-ring-copy: QUIC's rings copied in one or two pieces (WR-N1) | CPU time of the same answers 210 to 310 ms, then 160 to 230 |

**The baseline for this phase is main with these four merged.** Without the first, item 2
would change code that no image runs.

## The order

By the gain to expect for hello-web, against work and risk. "PC" is the Windows PC's
session, "Linux" the lead's; the PC may not edit what `plan/briefs/windows-pc.md` lists.

| Item | What the expected gain rests on | Work | Who | Can start |
|---|---|---|---|---|
| 1. Measurements | Decides the rest | S | PC | Now |
| 2. AES-GCM kernels | Measured limit: HTTPS on KVM at most 157 to 221 MB/s | M | PC | Now |
| 3. Memory functions in images | Measured 3.5 ns a call; calls a request not counted | S | PC | After M5's last line |
| 4. Large answers from an image | Measured +16% on chargen from segmentation | S, M | PC (driver), Linux (host) | Driver now |
| 5. The idle timer write | Measured gap of 12 us a request; this part unknown | S | PC | Now |
| 6. Signing | Measured 422 us a signature; the change by counting | M | PC | Now |
| 7. TLS stream copies | Unknown; larger records gained nothing on KVM | S, M | Linux | After 2 |
| 8. TCP output | Counted instructions, a few percent of an ACK | S | PC | Now |
| 9. Huffman decoding | Measured 391 ns for 72 octets | S | PC | Now |
| 10. Small costs in HTTP and io_uring | Unknown | S | Linux | After 12h's baseline |
| 11. A link-time optimized build | Guess | S to try | PC | After 3 and M5's last line |
| 12. File systems | Moved to 13f (M8), 2026-12-23 | | | |
| 13. Close | | S | Either | Last |

S is under a day of a worker's time, M some days. **Two workers on the PC can start at
once:** one with item 1's crypto cases, then 2 and 6; the other with item 1's image cases,
then 5 and 4's driver part, and 3 once M5's last line has passed. The two share no
component. Measurements wait for a quiet machine, so the other one pauses for them. While
M5 lasts, the PC's second worker takes the tool requests (`plan/briefs/windows-pc-tools.md`)
instead, and 12k runs one worker.

## Items

*3 done: [in full](done/phase-12k-review-speed-findings.md).*

- [ ] 1. The missing measurements (WR-T1). Benchmarks and their README tables only, no
      product code.
  - **Defect:** the paths that the findings concern are not all timed. `virtio_bench`
    sends and receives one frame at a time
    (`hal/virtio/benchmarks/virtio_bench.cpp:64-78`); nothing counts what a request costs
    an image in device writes and timer writes.
  - [x] tls_bench: each AES suite with the CPU's instructions, a full handshake for each side, and a... (done: plan/done/phase-12k-review-speed-findings.md)
  - [ ] `quic_bench` with the CPU's AES: its `quic` directory is off the PC's limits, so
        the Linux lead takes this case.
  - [x] virtio_bench: (done: plan/done/phase-12k-review-speed-findings.md)
  - [x] An image under KVM with one connection and with a large answer: (done: plan/done/phase-12k-review-speed-findings.md)
  - [x] Calls of memcpy, memmove, memset and memcmp, per request (2026-12-28, the PC): (done: plan/done/phase-12k-review-speed-findings.md)
  - [x] bench::hide (tools/bench/include/vtr/bench/bench.hpp) hides an input from the compiler, which... (done: plan/done/phase-12k-review-speed-findings.md)
  - [ ] The other old cases with a constant input were not tried (WR-T5 names
        `hal/riscv/benchmarks/mtimer_bench.cpp` and
        `hal/cortex_m/benchmarks/time_base_bench.cpp`).
  - A data segment through the stack is missing too: 12h has that item ("`netstack_bench`
    has no benchmark of a data segment"). It is done and ticked there, before item 8.
  - **Regression guard:** each benchmark's own smoke test. **Budget:** nothing in an
    image. **Given up:** nothing.

- [x] 2. AES-GCM on the CPU's instructions hashes four blocks for each reduction, on x86-64 and... (done: plan/done/phase-12k-review-speed-findings.md)
  - [ ] HTTPS and HTTP/2 large answers on KVM, before and after: no image selects the
        CPU's AES until `web-host-crypto.patch` lands.
  - [ ] The AArch64 path has no number: it has run only under qemu-user. Take one with the
        first Arm board (its cipher still builds each counter block through memory).

- [ ] 4. Large answers from an image.
  - **Defect:** (a) a production image does not use segmentation offload, though the
    driver and the stack have it: only the bulk test services call `use_segmentation`
    (`platforms/web-host/uefi/include/vtr/web_host/host_test_services.hpp:22,40`). A
    response buffer of 4 KiB leaves as three frames. (b) The virtio driver decides about a
    notification after every frame, each with a full fence, and after every received frame
    (`net_impl.hpp:277,583-617`; `virtqueue.hpp:92`). The event index already spares some.
  - **Basis:** segmentation gave chargen +16%, 379.5 to 441.1 MB/s, and small answers
    nothing (`hal/virtio/README.md`, 2026-12-11). HTTP was not measured with it. HTTP on
    KVM gives about 221 MB/s; the Linux process over loopback, not a like comparison, 469
    to 488.
  - [ ] (a) For the Linux lead (`platforms/web-host/`): turn it on for hello-web on
        virtio. **Ends if** HTTP and HTTPS large answers both gain under 5%. **Budget:** 2
        KiB of `.text`, no memory at rest (the pool is paged), and the peak under load
        recorded. The boot report and `/metrics` show the pool (WR-H5).
  - [ ] (b) For the PC (`hal/virtio`): notify once for each pass. `poll()` runs in every
        pass, and the loop never idles right after a pass that did something
        (`event_loop.hpp:50-65`). So a transmit can leave its notification to the next
        `poll()`, and the packet-device contract does not change. **Ends if** item 1
        counts under 1.2 notifications for a burst of three frames. **Budget:** 200 bytes
        (WR-H1). **Counted** (2026-12-23, the PC): 1.002 for hello-web's `/dashboard.js`,
        whose answer is three frames, with one connection, and 0.049 with 24; chargen
        without segmentation has one for 9.5 frames. The event index already spares the
        rest. Not built; the PC's worker recommends dropping it, which is the owner's to
        say.
  - **Measured by** `ab.py run` and item 1's bursts, with latency at one connection: (b)
    may delay a lone frame by the rest of a pass, and is refused if the median grows by
    over 2%.
  - **Regression guard:** the packet-device contract suite; a driver test that counts
    notifications for bursts of 1, 8 and 64, and one that a frame sent just before the
    loop idles is notified.
  - **Given up:** (a) frames of up to 64 KiB while an answer goes out. (b) The rule that a
    frame is on its way when `try_transmit` returns. e1000 and NVMe ring for each item too
    (`hal/e1000/include/vtr/e1000/nic.hpp:386`,
    `hal/nvme/include/vtr/nvme/detail/nvme_impl.hpp:374`); they follow only if (b) gains.

- [x] 5. The x86-64 idle source writes its timer's register only for a deadline earlier than the tick... (done: plan/done/phase-12k-review-speed-findings.md)
  - [ ] Not measured: the write's time, and requests a second, on a KVM that is not nested
        (the i7 of the Basis). `runtime_bench`'s first rows time the write.
  - [ ] AArch64's idle source (`hal/aarch64/src/machine.cpp`) writes the compare and control
        registers at every idle, but its timer is level-triggered and stays pending past the
        deadline; whether the write leaves the guest there was not counted.

- [x] 6. A P-256 signature multiplies the generator by a table the compiler makes, and SHA-2 wipes its... (done: plan/done/phase-12k-review-speed-findings.md)
  - [ ] RSA-2048 verification takes 147.1 us (139.8 before, 5%). Its product is the same
        instructions, run as often, at another address, so where the linker put it is the
        likely cause; no build with the old alignment was timed.

- [ ] 7. Copies in the TLS stream. The PC's brief does not list `tls-stream`, but the
      lead's last TLS batch changed it, so it is the lead's unless they hand it over.
  - **Defect:** `drop_input`
    (`libraries/security/tls-stream/include/vtr/tls_stream/detail/stream_state.hpp:332`)
    moves the rest of the input down after every record. The peer picks the record's size:
    16 KiB of one-octet records are about 700 moves, some megabytes. Outgoing data is
    copied into `plain`, moved again after a short write, sealed, and copied by TCP
    (`:148`, `:364-374`).
  - **Basis:** the first is a bound on what a peer can make the server do, not a gain for
    a browser. For the second there is a warning: with records and buffers of 16 KiB,
    KVM's HTTPS went from 157 to 152 MB/s, and Hyper-V's from 142 to 184 (13g).
  - [ ] A read offset; the rest is moved only when room runs out. **Ends if** a benchmark
        of 16 KiB in one-octet records spends under 10% in the move (WR-S3).
  - [ ] Seal from the caller's buffer when `plain` is empty. **Ends if** the copy is under
        5% of sealing 4 KiB once item 2 is in. 12h's "TLS frames a gather into records" is
        the same code: do both or neither (WR-S2).
  - **Budget:** 150 bytes for the first, 300 for the second; one word a connection.
  - **Regression guard:** `tls-stream`'s tests with records of 1 octet and of the largest
    size, split at every offset; a test that counts the octets moved; its fuzz target.
  - **Given up:** the simple rule that input always starts at the buffer's front.

- [ ] 8. TCP output, from main at bb844ffd4 or later, which has the changes of `hyperv` and
      `windows` to `tcp` and `netstack`.
  - [ ] **Defect:** `flush_conn` (`libraries/net/netstack/src/stack_tcp.cpp:379-407`)
        takes a frame before it asks whether there is anything to send, so every call ends
        by giving one back. **Basis:** a pool's acquire and release take 65 instructions,
        a pure ACK 1,506 (12h). **Ends if** `insn.py` on the pure ACK gains under 2%.
        **Change:** ask first; the comment's reason, never to lose a segment, holds only
        when there is one. **Guard:** a simulated run compares the answer with
        `next_output`'s at each call: a false no would stall a connection. **Budget:** 100
        bytes. **Given up:** a second place that knows when output is due (WR-N3).
  - [ ] **Defect:** a SYN that arrives while eight accepted connections wait is dropped
        (`stack_protocols.cpp:400`), and the client tries again after about a second.
        Decision 0113 keeps the eight as a constant, since it bounds no connection count,
        and does not weigh this. **First:** a twin with 64 and 256 clients connecting at
        once. **Ends if** none is dropped for this reason. **Change:** answer the SYN and
        let the connection wait, as one that completes late already does (decision 0022,
        item 27), up to the connection limit. **Guard:** that twin. **Budget:** 0 bytes.
        **Given up:** early refusal; SYN cookies and the limit still hold (WR-N5).
  - **Evidence for 12h's item** on `tcp_bench`'s slower segments (from WR-N6, which that
    item does not cite): `rack_on_ack` copies up to 16 records to the stack and back for
    each ACK (`tcp_recovery.cpp:186`), and no path is kept for the next expected segment.
    Neither was timed.

- [ ] 10. Small costs in HTTP and io_uring, each counted before it is touched. All are in
      directories that are the Linux lead's. Each **ends if** it is under 3% of the round
      trip's instructions, by `insn.py --by-function`.
  - [ ] Each send arms a deadline and links a cancel source
        (`libraries/net/http/include/vtr/http/detail/server_response.hpp:593`), each read
        too. One timer a connection, moved only when it would fire too early. This is
        evidence for 12h's "The round trips are still 5 to 29% slower" (WR-N8).
  - [ ] An HTTP/2 handler that finishes later cancels the pending read to wake the loop,
        which asks for it again
        (`libraries/net/http2/include/vtr/http2/detail/server_tasks.hpp:71`). An event
        beside the read. Count how often hello-web does this first (WR-N9).
  - [ ] An operation's slot clears its whole payload, address and control room included,
        for a plain receive (`libraries/io/async-io/include/vtr/io/op_table.hpp:174`).
        Clear what was used. 12h's "slot payloads per operation kind" is the larger form
        (WR-I2).
  - [ ] A paged pool's release divides twice
        (`libraries/core/pools/include/vtr/pools/detail/paged_buffer_pool_impl.hpp:78-81`);
        `gheap` has the multiplication that replaces it. The check for a foreign pointer
        stays. Time decides, since a division is one instruction (WR-C1).
  - **Budget:** no growth of hello_web in total. **Regression guard:** the existing suites
    and mutation specs of each; for the timer, a twin whose peer stalls in the head, the
    body and the answer, each ended at its own limit. **Given up:** simple scopes that
    disarm themselves.

- [ ] 14. The UDP receive of `iocp` that waits. Not from the review: found on 2026-12-24
      while `rio`'s guide was written. `hal/windows/iocp` alone.
  - **Defect:** a receive that Windows holds when its datagram comes costs far more than one
    that finds the datagram there. Windows' calls without the library, cycles for a
    datagram of 1,200 bytes sent and received in bursts of 32, on a busy machine: `sendto`
    and `recvfrom` 19,448; `WSARecvMsg` after the burst 19,221, before it 27,522;
    `WSARecvFrom` 19,214 and 24,248. Waiting costs about 5,000, and `WSARecvMsg`, which
    `iocp` calls for the address that a datagram was sent to, some 3,300 more. Timer
    samples of uProf fit: of 9.3 µs with 32 receives waiting, 0.8 are in user mode
    (blocking calls: 0.3), 0.35 of them in the library.
  - **Who has it:** no program in the tree keeps more than one receive on a socket. The
    QUIC adapter (`libraries/net/quic/include/vtr/quic/adapter.hpp:260`), the NTP server
    (`libraries/net/ntp/include/vtr/ntp/server.hpp:319`), DNS, DHCP and mDNS each wait
    with one. By reading, 2026-12-24. So the QUIC listener of a Windows host pays once a
    burst; at a low rate, where packets come alone, it pays for each.
  - **What the backend could do.** A non-blocking receive before one is posted gains
    nothing: `WSARecvMsg` that finds its datagram ends at once and costs what `recvfrom`
    does. What may gain: (a) one receive with Windows for a socket, however many
    coroutines wait, the next asked for when it ends; (b) `WSARecvFrom` for a socket whose
    owner does not want the destination, 3,300 cycles for each receive that waits.
  - **Ends with no change if** (b) saves under 5% of a QUIC datagram's cycles on a Windows
    host. (a) helps nobody in the tree today.
  - **Budget:** no field more in a socket that asks for nothing. **Regression guard:** the
    datagram contract, and `rio_server_bench` with 1 and 32 coroutines.

- [ ] 13. Close: an adversarial review in a fresh session, READMEs and CHANGELOGs, and
      item 1's image measurements repeated beside the first ones.

### The I/O path (from phase 12h)

*1 done: [in full](done/phase-12k-review-speed-findings.md).*

- [ ] `net::stack::poll` constructs an `intrusive_list` on every call: about 5% of
  `m1_sim_week`'s time under ASan (`perf`, 2026-12-21; the sim-week self-review).
  Measure it on linux-clang before changing it.
- From phase 11b, After the verdict:
  - [ ] io_uring provided buffer rings and multishot receive (GAP-26):
    - `IORING_REGISTER_PBUF_RING` over the pool's memory, with headroom;
    - single-shot `IOSQE_BUFFER_SELECT` first, then multishot with a bounded queue that
      re-arms on `ENOBUFS`;
    - abandoned receives return their buffer;
    - exhaustion suspends rather than spinning;
    - leases are released on the owning core (checked in debug builds).

    With it, GAP-27's companion items:
    - multishot accept (1);
    - registered buffers for zero-copy sends and `block_file` (2);
    - one enter instead of two when a loop pass both submits and waits (4);
    - a registered ring descriptor (6).
  - [ ] Later, below the items above, each measured first:
    - direct descriptors and `IORING_OP_CLOSE` (GAP-27 item 5);
    - slot payloads per operation kind (item 8).

    Not recommended by the review, and not planned: SQPOLL and `MSG_RING` wakeups.
- From phase 11 (2026-12-17):
  - [ ] UDP segmentation and receive offload (`UDP_SEGMENT`, `UDP_GRO`) and multishot
        `recvmsg` in `uring::udp_socket`, measured with QUIC (GAP-27 item 3).
- From phase 11, "Gather writes in the stream contract" (ticked; its body in
  `plan/done/phase-11-http2-http3.md`):
  - [ ] TLS (phase 10) frames a gather into records without joining it first: its
        stream adapter does not exist yet.
  - [ ] The server's head (and buffered prefix) with a borrowed body still goes as its
        own send before the body's gather: putting it in the gather needs the gather
        table without a second response buffer while the prefix is held (M3 review
        M3N-11).
- From phase 11b, uring::tcp_stream on the contract with a buffer ring, then the http server on it (the owner, 2026-12-22):
  - [ ] Through the adapter a request costs more than on `tcp_stream`: 6,700.2 against
        6,246.2 instructions (+7.3%, `insn.py`, client included), 13,462 to 13,778
        against 12,937 to 13,038 ns; system calls are equal (2 `io_uring_enter`, 4 SQEs a
        request) and an idle connection still holds its 16 KiB buffer, plus 208 bytes.
  - [ ] Incremental buffer rings (`IOU_PBUF_RING_INC`, the adjacent refill: the installed
        kernel header lacks the flag) and multishot receive are not used.
    - [x] Reject completed off-main adjacent source adoption (decision 0119 item 6). (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] Reject adoption with the experiment's remaining boundaries (decision 0119): (done: plan/done/phase-12k-review-speed-findings.md)
- From phase 11b, buffer_ring takes its buffers from the pool on demand (the owner, 2026-12-22):
  - [ ] Through the adapter a request costs 23 instructions more with the growth:
        6,723.2 against 6,700.2 (+0.3%, `insn.py`; wall time within noise), the
        top-up check in `take()` and the counts.
  - [ ] Past the kernel's 32,768 slots a ring cannot grow; a second buffer group
        (receives switched to it) would lift that, and is not built.
- From phase 11b, L2. uring and the simulation backend grow their operation tables (the owner, 2026-12-22):
  - [ ] A buffer group holds at most `buffer_ring::max_ids` (65535) buffers out at once;
        past it a receive ends `no_buffer_space`. A second group would lift it; no test
        reaches it (its guard keeps an `expect: survives` entry).
  - [ ] The CQ size from `init`'s `operations` has no test that tells it from a smaller
        one: past it the kernel keeps completions (NODROP), so only speed differs.
- From phase 11b, A uring descriptor's operations are listed per descriptor, not found by a table scan (from the M5 host HTTPS self-review) (the owner, 2026-12-22):
  - [ ] The cancel walk stays one cancel per listed operation by key;
        `IORING_ASYNC_CANCEL_FD | ALL` was not adopted (the list makes the walk bounded
        by the descriptor's own operations already).
- From phase 11b, The prototype (the owner, 2026-12-22):
  - [ ] Parts counting in `buffer_pool` and `lease::split_front`, benchmarked against
        `basic_slice` and `std::shared_ptr`.
    - [x] Reject tested constructor/raw API migration at the verdict (decision 0119). (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] Reject the tested representation for failed strict unselected-cost criteria (decision 0119): (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] PRV-03 ownership-table documentation is inapplicable without table adoption
          (decision 0119 item 7). Current-main HTTP detach prose independently corrected:
          head storage is in the request arena; body retention does not retain the head.
- From phase 11b, The contract as accepted, across the simulator, uring and the native stack (GAP-28, GAP-30; decision 0119) (the owner, 2026-12-22):
  - [ ] Design and implement independent mutable receive parts across required sources,
    preserving strict zero inactive cost for plain leases. Reject only the tested
    representation; immutable local_slice and borrowed WRITE spans do not satisfy it.
    No new ownership/control representation is selected or proved by this verdict.
- From phase 11b, The stream concept, io::reader, io::send_ring, and adapters to and from byte_stream in async-io, beside byte_stream (the owner, 2026-12-22):
  - [ ] The default carry `io::reader` window is at most one source buffer:
        `need()` and `until()` refuse more
        with `invalid_argument`. The direction that arenas grow beyond their buffer
        through the heap is not built into the reader.
    - [x] A caller-supplied bounded append window (2026-12-19), compatible with main's token/outcome contract. (done: plan/done/phase-12k-review-speed-findings.md)
      - [ ] Optional direct `read_into` and automatic arena growth remain open;
        caller-supplied bounded storage does not implement either.
- From phase 11b, A native TCP read whose bytes went straight into the lease also takes those that reached the receive ring before it resumed, up to the lease's room (read_awaiter::await_resume, which IPv6 streams share) (the owner, 2026-12-22):
  - [ ] What that saves is not measured: the reads and window updates per response,
    and bulk receive, before and after.
- From phase 11b, IPv6 on the hosted sockets (the owner, 2026-12-22):
  - [ ] Multicast group joins and the hop limit on `udp6_socket` (the IPv4 socket's
        `multicast_group` and `set_ttl`): no Linux composition needs them until a Linux
        mDNS or DHCPv6 part.
  - [ ] IPv6 socket and stream sources for a resolver (`udp6_socket_source`,
        `tcp6_stream_source`), and a scope id for link-local peers.
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [ ] The chargen bulk sender divides for each octet (WR-H12, S): `(line + column) %
    95` in `fill` (`platforms/web-host/common/include/vtr/web_host/bulk.hpp`). Before
    the next bulk measurement, give the sender a number of its own and write it a line
    at a time, so that the sender is not what the measurement measures.
  - [ ] The packet device takes one frame at a time (WR-I5, M): `try_transmit(lease)`
    only (`libraries/io/async-io/include/vtr/io/concepts.hpp`). One notification for a
    burst is 12k's item 4, driver part, with no new interface; header and payload in
    separate buffers is the larger design left here, decided by a measurement of
    hello-web's large answers.
- From phase 11, The QUIC interop runner (decision 0221):
  - [ ] Dropped by name, over a minute here against both peers: handshakeloss (quic-go
        33.4 to 73.4 s, ngtcp2 59.5 to 69.1 s) and handshakecorruption (quic-go 46.9 to
        86.1 s, ngtcp2 121.4 s and more). Claude's reading: they come back when a run
        of each stays under the minute.
- From phase 11b, Multishot accept (IORING_ACCEPT_MULTISHOT):
  - [ ] No benchmark numbers for `multishot_listener` itself (the 20% per connection in
        the uring README is the earlier probe's). Suggested: a `uring_bench` case of N
        connect/accept/close rounds, plain `tcp_listener` against `multishot_listener`,
        in a measurement window.

### HTTP and routing (from phase 12h)

*1 done: [in full](done/phase-12k-review-speed-findings.md).*

- From phase 11, HTTP/1.1 pipelining and the shared send path:
  - [ ] **Benchmark.** `http_pipeline_bench` (sequential; pipelined with one and with
        eight coroutines; sends per request checked) and `http_bench` (server sends per
        eight pipelined responses) landed (their numbers moved to 13k, 2026-12-14); open:
        - [ ] contention, mixed streaming, bytes copied, executor hops and latency
              percentiles are not yet benchmarked; a single-buffer configuration needs a
              build option the client does not have (it always has two).

        Sequential, single-buffer pipelined and double-buffer pipelined
        configurations, measured at low load, under contention, and with mixed streaming:
        - requests per second;
        - sends per request;
        - bytes copied;
        - suspensions and executor hops;
        - latency percentiles.

        Numbers go in the `http` README. The note's "up to 2×" overlap is a bound to test,
        not a claim.
- From phase 11 (2026-12-17):
  - [ ] Verification that single-protocol builds carry none of the other protocols.
    - [x] HTTP/1.1 and HTTP/2: `http2_only_footprint`... (done: plan/done/phase-11-http2-http3.md)
    - [ ] HTTP/3 and QUIC, when they exist. QUIC's half: `http_hello_no_quic_footprint` and
          `http2_hello_no_quic_footprint`; check-deps forbids `http` and `http2` from
          depending on `quic`.
- From phase 12d (2026-12-17):
  - [x] web's routing as fast as hand-written dispatch (the owner, 2026-12-16): (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] The analysis: (done: plan/done/phase-12k-review-speed-findings.md)
      - [ ] Not measured (WRP-8):
        - [x] hello_web's kvm-x86_64 and qemu-aarch64 images: with WRP-1 to 4, -655 B
              (`.text` -752) and -396 B against main (`footprint.py diff --symbols`);
              hello_minimal, which routes with no predicate, unchanged on both;
        - [x] the query pass: `web_bench`'s `/search` requests (a `query_is` taking and
              refusing), 1,180 and 929 instructions generated against 1,084 and 848 for the
              twin with duties (Clang; GCC 1,126 / 888 against 1,061 / 869);
        - [x] the Host predicate: `/admin` with a Host taking and refusing, 980 and 667
              against 872 and 571 (Clang; GCC 912 / 651 against 807 / 579);
        - [x] wall time on a quiet machine: Clang, under the lock at load 0.97 to 1.00
              (2026-12-16), generated 107.8 ns a request against 98.9 for the twin with
              duties (1.09) and 84.6 bare (1.27), in the README.
          - [ ] GCC's wall time: linux-gcc is a debug preset, and the README's GCC
                instruction counts come from a one-file `-O2` build that has no target;
                an optimized GCC `web_bench` is needed first.
    - [x] The changes the owner picks from it, with web_bench instruction numbers. (done: plan/done/phase-12k-review-speed-findings.md)
      - [x] WRP-4: the prepared heads list the handlers' statuses first (head_code_set), so use_text_head... (done: plan/done/phase-12k-review-speed-findings.md)
        - [ ] The forced-inline folds are guarded by nothing a behaviour test sees (an
              instruction-count ratchet, `plan/tools.md`, would).
      - [ ] WRP-5: a single-pass Accept scanner on top of `match_accepts`: -11 / -14 a
            request, +555 / +198 bytes; for Accept-heavy tables only. Not picked (the owner,
            2026-12-16): left open, to be reconsidered if a table where Accept negotiation
            is the common path shows it in a measurement.
- From phase 12d, the routing core (L), after 13h's caller-specified arenas:
  - [ ] The generated dispatcher is not yet equivalent to the hand-written one in
    `web_bench`: 1.25 times its time on both compilers (provisional, load 9), 1.16
    times its instructions, and 1.9 (Clang) to 2.8 (GCC) times its code. The README
    says where it goes: the generic field pass with repeat tracking, split-Accept
    reading, the '%' scan, `Allow` built in the arena (a quarter of the gap), the
    counters, one function per node. Next, in this order (the router self-review):
    `Allow` strings for each trie leaf's method set as constants (about a quarter of
    the instruction gap, and no arena on a 405), a `switch` on field-name length with
    repeats tracked only for Accept, then one `take` per handler signature (the most
    bytes, but it may add an indirect call: measure it last); or give the twin the
    same duties and compare again. Instruction counts by callgrind give ratios a busy
    machine cannot spoil.
    - [x] Allow strings for each trie leaf's method set as constants (detail/allow.hpp); a table where one... (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] Its wall time on a quiet machine (web_bench, both dispatchers, before and after), for the... (done: plan/done/phase-12k-review-speed-findings.md)
    - Overlap (the cohesion review, 2026-12-17): "`web`'s routing as fast as
      hand-written dispatch" above took the router to 1.035 (Clang) and 1.026 (GCC) of
      the twin with the same duties, which this item's "give the twin the same duties
      and compare again" names as its alternative. What is left here is the gap to the
      bare twin and the code-size ratio; settle that, then tick this item or reword it.
- From phase 12d, web: the high-level framework (routing, middleware, service lifecycle):
  - [ ] Responses use prepared heads (the owner, 2026-12-15; decisions 0028 and 0048). Today
        neither `web` nor the web-host sets a prepared set, so every head is built per
        request (status digits by a `% 10` loop, the reason phrase looked up, `Server` and
        `Content-Type` written field by field), on HTTP/1.1 and HTTP/2 alike. The route
        table is a type and each handler's result type lists every outcome, so the heads
        are known at compile time:
    - [x] per (handler, outcome), a constexpr http::prepare_response image (status line, Content-Type... (done: plan/done/phase-12k-review-speed-findings.md)
      - [ ] `Server` and the host's always fields stay run-time fields: the server name
            is a run-time config string and always_fields a run-time view; a head with
            them needs the name as a type (a host template parameter).
      - [ ] a body type's own `Content-Type` (web-json's `application/json`, a
            `body_writer` specialization) and a handler that binds the response get no
            prepared head: their heads would come from the body type (web-json is
            another worker's component).
      - [ ] hello_minimal grows by 677 bytes on kvm-x86_64 (`.rodata` +448: six
            HTTP/1.1 images; `.data` +144: the head table; `.text` +96 net:
            `use_text_head`), which the brief asked not to happen: a program without
            HTTP/2 still pays for the HTTP/1.1 images it now sends. Smaller: drop the
            refusal heads, or keep the images and not the table.
    - [x] at run time only what varies: (done: plan/done/phase-12k-review-speed-findings.md)
      - [ ] `Date` is still formatted per response (`http::date_field`), not once a
            second and shared.
    - [ ] evidence: `http_bench`/`web` benchmark requests per second and bytes written
          per head before and after, on a quiet machine; `footprint.py diff --symbols` on
          hello_web and hello_web_https (the read-only images against the head-building
          code removed); the twin and curl tests unchanged byte for byte on the wire;
      - [x] footprint.py diff --symbols --base main on kvm-x86_64: (done: plan/done/phase-12k-review-speed-findings.md)
      - [x] prepared heads: (done: plan/done/phase-12k-review-speed-findings.md)
    - [x] after HTTPS and HTTP/2 are in hello.cpp (12g (f)), since it changes the same
          server paths.
- From phase 11b, A parse library (libraries/core/parse: kernel helpers, the seam iterator, run_segments, check_splits) with the HTTP/1.1 request head as a kernel (http::request_parser, beside head_parser; no coroutine kernel, as the owner decided) (the owner, 2026-12-22):
  - [ ] Split at every offset, the kernel takes more instructions than `head_parser`
        split the same way: 6,039.7 against 5,828.8 a head (+3.6%, `insn.py`, the mean
        over the 457 offsets of `http_bench`'s 456-byte head), though 4.0% less time
        (672.5 against 700.6 ns); whole it is 5,620.3 against 5,713.3 (-1.6%), 574.8
        against 634.2 ns.
- From phase 11, Prepared header sets for HTTP/2 and HTTP/3 (phase 7 concept):
  - [ ] QPACK images, with HTTP/3.
- From phase 11, HTTP/3 with QPACK:
  - [ ] QPACK images with HTTP/3 (the prepared-header item above).

### Benchmarks carried from 13k (from phase 12h)

- From phase 13k, Benchmark numbers for the phase 9 paths, on a quiet machine:
  - [ ] `tcp_bench`'s segment rows are 12 to 23% slower than the quiet run of
        2026-12-10 (747 against 605 ns end to end) while its congestion-control rows
        are unchanged: find what grew on the segment path.
  - [ ] `try_push_with` (`vtr/sync/rings.hpp`) has no benchmark case: `sync_bench`
        times push and drain, not it.
- From phase 13k, The parse regression recovered:
  - [ ] The round trips are still 5 to 29% slower than before both arenas (a
        minimal GET 3,352 instructions against 2,748, 477 ns against 383): the
        request's arena acquired, the head copied into it and the arena given back,
        238 instructions at d5389ca0, and 295 more from the commits after it (the
        handler boundary, awaited and pulling handlers, prepared heads). Find which
        of the later commits cost what, and recover what a request that uses none of
        them pays.
- From phase 12i, From the whole-repository review (placed by the lead, 2026-12-23):
  - [ ] JSON strings are read by the octet and keys one by one (WR-A3, S): `read_string`
        (`libraries/formats/json/include/vtr/json/detail/reader_impl.hpp`) tests each
        octet four times. Phase 12k left it out because these files change here first.
  - [ ] Live events are written in pieces, one awaited write a piece (WR-N14, S). Phase 12k
        left it out because this phase changes the file.

## Findings that other phases already have

They get evidence from the review, not an item. "Open" was checked on 2026-12-23. The
items over there do not cite these ids yet, so the review index counts them as not cited.

| Finding | Ids | Where it is |
|---|---|---|
| Two kernel entries when a pass submits and waits (`ring.cpp:466-497`) | WR-I1 | 12h, the I/O path; the review would take it before its neighbours, since each request at low load pays it |
| A UDP socket's queue of 8; HTTP/2's fixed storage; TLS slots | part of WR-N9 | 12h, R1 to R3 |
| `Date` formatted for each response | part of WR-N8 | 12h, prepared heads |
| No gate on instruction counts | WR-T10 | `plan/tools.md`, "an instruction-count ratchet per benchmark"; worth doing before item 10, to keep the gains |
| Larger response buffers; the cipher suite of a CPU without AES (17 times slower than ChaCha20) | WR-S7 | 13g, "What limits hello-web's large answers" |
| QUIC's driver visits every connection for each datagram | WR-N10 | 11's driver item; 11e if many connections become a goal |
| QPACK's static table searched in a line; no prepared heads in HTTP/3 | WR-N12 | 11, QPACK images |
| Three stream interfaces side by side | WR-I4 | 11b and 13j |
| `default_pool`'s walk of its free list | WR-C4 | 13i |
| Integers written a digit at a time | WR-C8 | 12j, item 2 |
| Percentiles of latency | WR-T2 | 12h, the showcase's numbers |
| FAT and exFAT by the sector | WR-A1 | 13f, item 12 of this phase, moved there |

Fixed since the review, in main at bb844ffd4: the DHCP client that renewed without end
when a server sent T1 = 0; `processor_ids` writing past its span; exFAT's repair deleting
a file whose length was too large; `edf_avar` dividing by zero; and the GPSDO HAT's SPI
bytes out of order.

Fixed: WR-N16, WR-H13, WR-A8, WR-A11, WR-H14; WR-N1 (the quic-ring-copy patch, applied
at 868971133: `libraries/net/quic/src/buffers.cpp` copies in one or two pieces).

## Left out, and why

- **`mfence` in `dma_mb`:** a guess of 10 to 20 cycles each, some 20 ns of a request's 6
  us or more.
- **TCP's copy and checksum in one pass, and checksum offload for IPv6:** 74 ns for a full
  segment (`ip`'s README), 1 to 2% of a 4 KiB write's time on KVM or Hyper-V.
- **Segmentation for NetVSC:** measured in 13g at 2 to 19% of a core that is not busy, and
  recommended against there.
- **A second parse of a pipelined head, and moving its octets:** browsers do not pipeline.
- **ChaCha20 in parallel:** useful on boards without AES, not for hello-web on x86-64.
- **Body routes matched twice, live events written in pieces, JSON strings by the octet:**
  a few hundred nanoseconds on rare requests. 12i changes these files first.
- **xHCI, the Arm vector saves, audio, text drawing, `sqrt`, the Windows clock, cross-core
  lines:** not on hello-web's path on the hosts measured. They stay in the review.
- **What is not speed:** duplicated controllers and runtimes, READMEs behind the code, and
  that no fuzz target reaches an open QUIC connection or checks that a repair keeps the
  data. The last two are gaps in tests, and worth an item in 11 and 13f.

## Risks

- **A measurement ends most of it.** That is a result; the phase is then short.
- **Two sessions on one path.** Items 4, 7 and 10 touch what M5 is changing. The table
  says who; nothing in the lead's directories starts before the lead says so.
- **Numbers from two machines.** The i7 of 2014 and the Ryzen 5950X differ most in fences,
  divisions and AES. Before and after are always from one machine, named with the load.
- **An exit's cost depends on the host.** The PC's KVM runs inside WSL2, itself a guest,
  where Claude expects exits to cost more. So the verdicts of items 4 and 5 are taken on
  the Linux machine, and the PC's numbers only show the direction.

## The owner's answers (2026-12-23)

The lead put two questions with its recommendations; the owner said "i'll go with your
recommendations for phase 12k. merge and edit as you see fit."

1. **Is this phase wanted, and in which milestone?** Yes, in M6 beside 12h, which
   measures the same showcase. Item 12 (FAT and exFAT in runs of sectors) moved to 13f,
   M8, with the drivers.
2. **May the PC start before M5 is declared?** Items 1 (benchmarks only), 2 (AES-GCM), 6
   (signing) and 9 (Huffman decoding) may start now, on a branch the lead merges: they
   touch nothing M5 is changing. Items 3 (memory functions in images) and 11 (a link-time
   optimized build) wait until M5's last-line run has passed: item 3 changes every
   image's code through the toolchain files and item 11 moves every footprint gate, so
   either would change the build that run validates. Item 3 lands with a decision record,
   since it changes the toolchain files. Items 4, 5, 7, 8 and 10 keep the "Can start"
   column's conditions; nothing in the lead's directories starts before the lead says so.
3. **The review's findings go into the tree:** the PC commits the review to
   `plan/reviews/` (plan files stand alone, the owner's rule), and this phase cites it
   there. Done the same day: `plan/reviews/2026-12-23-whole-repo/`.
