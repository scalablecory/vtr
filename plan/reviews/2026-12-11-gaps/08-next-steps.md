# Gap review: recommended order, the prototype, and open questions

Part of the [gap review of 2026-12-11](README.md).

This is a review, not a plan change. Nothing here edits `PLAN.md` or a phase file,
and this branch will not: the owner has said that the agent orchestrating
development adds findings to the plan. What this file offers that agent and the
owner is a suggested home and order for each finding, and the questions whose
answers would change them. Scope is the owner's: each finding ends up in a phase, on
an ad-hoc branch, or recorded as out of scope so it is not raised again.

## Contents

- [What comes first](#what-comes-first)
- [The I/O prototype](#the-io-prototype)
- [Order of the I/O work after the prototype](#order-of-the-io-work-after-the-prototype)
- [Order of the protocol findings](#order-of-the-protocol-findings)
- [Decisions the owner has made](#decisions-the-owner-has-made)
- [Questions for the owner](#questions-for-the-owner)
- [Records to write or change](#records-to-write-or-change)

## What comes first

The I/O design ([05-buffers.md](05-buffers.md), [06-streams.md](06-streams.md),
[07-parsing.md](07-parsing.md)) comes first, for one reason: phase 10's TLS stream
adapter and phase 11's QUIC are about to be written against the stream contract it
would replace. It is a design with no numbers, so its first step is a prototype that
either earns decision 0053 its acceptance or leaves decision 0052 as the smaller
change.

Second, the findings that constrain work already open: GAP-1 (TLS exporters and
AES-SIV, for NTS) and GAP-8 (the TLS interface QUIC needs) touch phase 10 now.

## The I/O prototype

A throwaway, on its own ad-hoc branch, measured against main with `tools/perf/ab.py`
on a quiet machine.

| Step | What | Answers |
|---|---|---|
| 1 | The `stream` concept, `io::reader`, `io::send_ring` and adapters to and from `byte_stream` in `async-io`; the simulator's stream on it; the contract suite rewritten, including "no byte touched after completion" and "an abandoned operation panics" | whether the contract can be stated and tested |
| 2 | A `parse` library (kernel helpers, the seam iterator, `check_splits`) and the HTTP/1.1 request head as a kernel; later an HTTP/2 frame header and a QUIC integer | whether a kernel written once matches the existing parser: 763 ns for a 480-byte head, unsplit and split at every offset |
| 3 | `uring::tcp_stream` on the contract with a buffer ring (GAP-26), single-shot first, then incremental | system calls per request, memory per idle connection |
| 4 | The `http` server on it, through the adapter first and then natively, with each reader refill policy (carry, append, adjacent) | per-request cost end to end; which policy wins on which backend |
| 5 | A TLS record adapter over it, using phase 10's record code | the receive path in place and the send path through TLS's own ring, before the TLS state machines are written against the old contract |
| 6 | The part count in `buffer_pool` and `lease::split_front`, with the `buffer` benchmark against `basic_slice` and `std::shared_ptr` | that splitting costs what [05-buffers.md](05-buffers.md) says |

Accept decision 0053 if steps 3 and 4 show no regression in per-request cost and the
expected drop in idle memory and system calls, and step 2 shows the kernel within
noise of the hand-written parser. Otherwise decision 0052 stands alone and the
parsing design is judged separately on step 2.

Things only a machine can settle are listed under "To verify" in each of the three
design files; the Windows ones wait for the VM.

## Order of the I/O work after the prototype

1. The contract, as accepted (decision 0053, or 0052 alone).
2. GAP-26: buffer rings and multishot receive in the io_uring backend (required by
   the owner), with the GAP-27 items that belong with it (1, 2 and 4).
3. GAP-29: IPv6 on the hosted sockets.
4. GAP-31: the epoll backend, which is also the proof that upper layers are written
   once.
5. GAP-32: the Windows toolchain and IOCP (clang with Microsoft's ABI; Wine for
   development; the owner's Windows VM is the authority for tests).
6. GAP-33 and GAP-34: Registered I/O and I/O rings, starting with the probe in
   [06-streams.md](06-streams.md#a-socket-into-a-file).

Detail for 2 and 3 is in [03-io-uring.md](03-io-uring.md); for 4 to 6 in
[04-io-backends.md](04-io-backends.md).

## Order of the protocol findings

Ranked by what blocks or constrains work already under way. Findings are in
[01-protocols.md](01-protocols.md).

| Order | Finding | Reason | Suggested home |
|---|---|---|---|
| 1 | GAP-1 (exporters, AES-SIV now; NTS later) | `tls` and `crypto` are open now | phase 10, then 13 |
| 2 | GAP-8 (TLS interface for QUIC) | constrains the open state-machine item | phase 10 |
| 3 | GAP-2 (PTP) | drivers are being asked for timestamps with no consumer | phase 13 |
| 4 | GAP-3, GAP-4 (WebSocket carriers, Alt-Svc, SVCB) | prerequisites of phase 11 items | phase 11 |
| 5 | GAP-9, GAP-10 (compression, JSON, static files) | prerequisites of `web` | phase 12, or ad-hoc branches |
| 6 | GAP-11, GAP-12 (mDNS querier, IPv4 link-local) | complete M1's zero-configuration premise | phase 12 |
| 7 | GAP-18, GAP-19 (diagnostics out, images in) | turn phase 12's operability line into items | phase 12 |
| 8 | GAP-7 (flash filesystem, histograms, AF_XDP) | storage for M3's targets; measurement | phase 12 |
| 9 | GAP-5, GAP-6 (DNS privacy and DNSSEC, post-quantum) | follow M4 | after phase 10 |
| 10 | GAP-13 (interfaces) | needed by 13b gadget mode, 14 or 15 | decision record first |
| 11 | GAP-14, GAP-15, GAP-16, GAP-20 | small, or tied to an optional item | with their neighbours |
| 12 | GAP-17 (MQTT, CoAP) | optional | owner's interest |

The radio findings have their own order, in "What to decide for section F" in
[02-radio.md](02-radio.md), since whether they are in scope at all is the first
question.

## Decisions the owner has made

All on 2026-12-11, during the review.

Scope:

- Meshtastic is out: "deemed unfriendly to interoperability" (GAP-24).
- Bluetooth's first goal (GAP-22): a debug UART over BLE, and a page using Web
  Bluetooth that the device itself serves, over HTTPS with a self-signed
  certificate; the device comes up on Ethernet with DHCP and mDNS; the BLE link is
  unpaired and unencrypted.
- Buffer rings in the io_uring backend are required (GAP-26).
- More backends are wanted: Linux epoll, Windows IOCP, Registered I/O and I/O
  rings, under I/O concepts general enough that what is built on top is "built in
  just one way", at maximum performance and paying only for what is used.
- Windows is built with clang and tested in a Windows VM the owner will run; Wine
  is used for development when Windows is not available.

Testing ([09-testing.md](09-testing.md)):

- the plan should include a review of the tests other projects use, with ours
  filled in to match all of them; known test and torture suites brought in; and
  testing against real peers such as curl.

The stream contract ([06-streams.md](06-streams.md)):

- a write lends the caller's bytes; its completion means they are reusable; many
  writes may be outstanding; a large buffer can be used as a ring and sliced freely;
- a write is issued at the call, not at the await;
- abandoning any I/O operation is a usage error;
- a stream supports one read at a time; datagram sockets and block devices support
  concurrent reads;
- `read_into` takes a lent span.

Parsing ([07-parsing.md](07-parsing.md)):

- a parser is written once as an iterator-based kernel, and a wrapper adapts it to
  seams; several wrapper strategies may exist over one kernel;
- the kernel leaves early when its iterator says it is slow, so the seam-aware
  iterator is used as little as possible;
- HTTP's low-level API returns a field name whole; values in pieces "could be argued
  for";
- no coroutine kernel.

## Questions for the owner

I/O design:

1. Is the read half of the stream contract right as proposed (the stream supplies
   the buffer and gives it away), and should the prototype above start, on its own
   ad-hoc branch?
2. Decision 0052 (buffer sources, binding, slicing by parts): accept it as the
   buffer layer under 0053? The counted parts are now needed on the receive side
   only.
3. HTTP field values at the lowest level: whole by default, or in pieces?
4. Slop: may vector code over-read stale bytes of the same buffer, with the slop
   zeroed on release, or not at all?
5. The backend order above (epoll, then the Windows toolchain and IOCP, then
   Registered I/O and I/O rings): right? Needed from the owner when the Windows work
   starts: the VM (Windows 11 or Server 2022 or later, build tools with clang, an
   SSH server).
6. GAP-27: which of the other io_uring candidates are wanted? Items 1, 2 and 4 are
   the ones to take with GAP-26; item 3 (UDP offloads) belongs with QUIC.

Protocols and scope:

7. GAP-1 and GAP-8 change phase 10 work that is in progress. Add them there now?
8. GAP-2: is PTP in scope for phase 13, or do the PTP timestamp mentions in 13b and
   15 come out?
9. GAP-9 and GAP-10: compression and JSON are independent libraries. Phase 12
   items, or ad-hoc branches now (nothing blocks them)?
10. GAP-13: multiple interfaces is an architectural change. Is it wanted before
    phase 15?
11. GAP-17 and GAP-20: in scope at all?
12. Radio: which of Bluetooth LE, Thread and MeshCore are in scope, and is the order
    in [02-radio.md](02-radio.md) right? Thread turns CoAP (GAP-17) and multiple
    interfaces (GAP-13) from optional into prerequisites, and is the only thing here
    that would need DTLS.
13. Radio: for Thread's radio co-processor and for an interoperability peer
    (OpenThread's simulation, or a virtual Bluetooth controller for GAP-22), is
    third-party firmware or a third-party test peer acceptable, as dnsmasq and Linux
    are for the IP stack?

Testing:

14. GAP-35 to GAP-37: suggested homes are in [09-testing.md](09-testing.md) (rules
    in `plan/rules.md`, items spread over phases 9 to 13 with the libraries they
    test). One of the suggested rules goes beyond what the owner asked: that a
    library is not "implemented" without this evidence. Wanted?
15. Third-party suites and peers each need a decision record. Is a headless browser
    acceptable as a test tool?

## What this review did not cover

Named at the end of the discussion and not pursued. The first three could change
the I/O design and are best looked at before or during the prototype.

Holes in the I/O design:

- **Multicore.** The design assumes a buffer is released on its source's core and a
  stream lives on one core. It was not checked against phase 7: per-core rings,
  moving a connection between cores, a send ring shared by writers.
- **Writing structured output.** Parsing was designed in depth; its mirror was not:
  encoders that serialize headers, frames and records straight into the send ring,
  written once across HTTP/1.1, HTTP/2 and QUIC.
- **Memory under pressure.** With streams choosing buffers and messages holding
  them there is no global budget: what happens when a pool is empty, who is
  starved, how a slow reader is kept from pinning memory.
- **File to socket.** Socket-to-file was covered; serving a file was not.
- **Everything that is not a stream.** Accept, connect, listeners, datagrams and
  timers keep the old contract; decision 0053 says they follow, and nothing says
  what they look like.
- **The constrained profile.** Pay-for-use was asserted and not sized: per-stream
  state on a Cortex-M, the second kernel instantiation's code size, 32-bit limits.

Perspectives not taken:

- **Source-level reading beyond `uring`.** Files 01 and 02 compare documents.
- **A user's first hour**: building a small application on the libraries and noting
  what is awkward or absent.
- **Security**: a threat model per library, side channels in the crypto, what lent
  buffers and slop over-reads do to the attack surface.
- **Comparison with peers** (Seastar, Zephyr's networking, lwIP, smoltcp, embassy):
  what their users expect that is absent here.
- **Breaking-change policy** for the four preview libraries the stream contract
  would break, beyond "adapters".

Interoperability and external test evidence were on this list and became
[09-testing.md](09-testing.md).

## Records to write or change

- **A number collision to fix at merge.** This branch started at f15353ac and
  numbered its records 0052 and 0053. Main has since gained its own
  `0052-http1-pipelining-and-gather-writes.md` (and records up to 0060; 0053 and
  0054 were unused on main when checked on 2026-12-11). Throughout this review
  "decision 0052" means this branch's `0052-io-buffer-sources.md`. Before the branch
  is merged both records need the next free numbers, and every mention here and in
  `plan/adhoc/gap-review.md` follows.
- **Main's 0052 should be read against file 06.** It concerns HTTP/1.1 pipelining
  and gather writes, and this review proposes a stream contract with no separate
  gather call. It was written after this branch started and was not read for this
  review.
- **Decision 0052** (proposed): its stream read and write bullets are superseded by
  0053 if that is accepted; `buffer_source`, binding, slicing and the block-device
  rule stay.
- **Decision 0053** (proposed): current with the stream contract as described here.
- **Not written:** a record for the parsing design; a record giving datagram sockets
  the stream contract's shape; the change to decision 0051 (proposed) so block reads
  and writes lend spans.
- **On acceptance of 0053:** CLAUDE.md's ownership rule ("the in-flight operation,
  not the caller's coroutine frame, owns I/O buffers") is reworded, and the abandon
  rule in `concepts.hpp` is replaced.
