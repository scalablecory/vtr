# Gap review, 2026-12-11

Index: ids `GAP-`. Subject: Gaps: protocols, radio, io_uring, I/O backends, buffers, streams, parsing, testing.

A review of the project's libraries for protocols and features that fit them
naturally but are not in the plan, started at f15353ac at the owner's request:
"review the project's collection of libraries. are there any protocols or features
that are a natural fit but not in the plan yet?"

It grew, through the owner's follow-up questions, into two things:

1. **Findings** (`GAP-1` to `GAP-37`): what is missing from the plan, with evidence,
   size and a suggested home.
2. **An I/O design**: a stream contract, the buffer layer under it and a way to
   write parsers above it, worked out in discussion with the owner.

Everything here is a proposal. Nothing changes `PLAN.md` or a phase file; scope is
the owner's, and the agent orchestrating development is the one that adds findings
to the plan. Each finding suggests a home to make that easier. The branch's plan document, `plan/adhoc/gap-review.md`, has the dated
log of the discussion with the owner's words.

Two cautions for a reader who will act on it:

- **Names in files 05 to 07 are proposed, not existing.** `io::stream`,
  `io::reader`, `io::send_ring`, `io::acquire_region`, `read_into`, `drained`,
  `lease::split_front`, everything under `parse::` and the rest do not exist in the
  tree. What exists today is `io::byte_stream` and its neighbours in
  `libraries/io/async-io/include/vtr/io/concepts.hpp`.
- **Statements about how each stream would implement the contract are intentions.**
  The tables in file 06 say what each implementer is expected to do; none was
  checked against that implementer's code beyond what file 03 read of `uring`.

## Where to start

| If you want | Read |
|---|---|
| What to do next, and what is waiting on the owner | [08-next-steps.md](08-next-steps.md) |
| The proposed stream API | [06-streams.md](06-streams.md) |
| How parsers are written once and still handle buffer boundaries | [07-parsing.md](07-parsing.md) |
| What is missing in protocols and device operation | [01-protocols.md](01-protocols.md) |
| A specific finding | the index of findings below |

## The files

| File | What it holds | Status |
|---|---|---|
| [01-protocols.md](01-protocols.md) | Exclusions, then findings in sections A to E: promises with no plan item, prerequisites of planned work, local-network behaviour, constrained-profile protocols, operating a device with no OS | document-level comparison |
| [02-radio.md](02-radio.md) | Section F: Bluetooth LE (with the owner's first goal), Thread, MeshCore; Meshtastic ruled out | from memory of the specifications; to verify |
| [03-io-uring.md](03-io-uring.md) | Section G: the io_uring backend read from the source; buffer rings; other performance left; the first buffer-pool proposal | read from source; nothing measured |
| [04-io-backends.md](04-io-backends.md) | Section H: epoll, IOCP, Registered I/O, Windows I/O rings; the Windows toolchain | Windows facts from memory; to verify |
| [05-buffers.md](05-buffers.md) | What each system means by a registered buffer; slicing without reference counting; datagrams and block devices | analysis |
| [06-streams.md](06-streams.md) | The stream contract: buffers given on receive, bytes lent on send, the stream owning the operations | design; decision 0054, proposed |
| [07-parsing.md](07-parsing.md) | Parsing kernels written once, seams, wrapper strategies, the CRLF CRLF example, prior art | design; two correctness probes |
| [08-next-steps.md](08-next-steps.md) | The prototype, recommended order, the owner's decisions so far, open questions, records to write | |
| [09-testing.md](09-testing.md) | Testing against other projects' tests, known conformance and torture suites, and real peers (added last, at the owner's direction) | suite facts from memory; to verify |
| [10-prototype.md](10-prototype.md) | The I/O prototype's write-up, step by step: what landed, the numbers, the design questions found and what was chosen | step 1 |

Files 01 to 04 are the review as first written, kept as it was. Files 05 to 07 were
rewritten at the end to state where the discussion ended, not how it got there.

## Summary

**The plan covers transports and devices thoroughly. The gaps are around them.**

- **Promises without an item.** Other plan text, a README or the architecture
  proposal assumes these exist, and no open phase carries them. NTS and PTP are the
  clearest: phase 13 is the phase both are attributed to, and it lists neither.
- **Prerequisites of planned work.** WebSockets, HTTP/3 negotiation and the `web`
  framework are planned; several things they cannot work without are not
  (compression, JSON, Alt-Svc and SVCB, the TLS interface QUIC needs).
- **The layer between the protocols and an application.** Name lookup on the local
  link, address fallback, more than one interface. Each is small beside TCP or TLS,
  and each is what a user of the libraries meets first.
- **Operating a device with no OS.** Phase 12 names outcomes (image update, secret
  provisioning, diagnostics) without the protocols that deliver them.
- **Radio.** Bluetooth LE, Thread and MeshCore share foundations (a simulated radio
  medium, a packet-radio contract) and are the only network the constrained
  profile's chips have. Only Bluetooth's HCI transport is planned.

**The io_uring backend uses no liburing, and no buffer rings either**, which the
owner requires. It also uses no registered buffers or files and no multishot
operations, and its sockets are IPv4 only.

**The owner wants one I/O model over more backends**: epoll, IOCP, Registered I/O
and Windows I/O rings, with everything above written once. Registered I/O accepts
only registered memory, which forces the question of who supplies buffers.

**The I/O design answers that question in three layers:**

- *Buffers* ([05](05-buffers.md)). Every system lets an operation name a sub-range
  of registered memory and recycles whole buffers. So a slice is free at the system
  boundary; only splitting ownership of a received buffer needs a count, and that
  count is one non-atomic byte the pool already has.
- *Streams* ([06](06-streams.md)). Whoever knows the size and the moment owns the
  memory. `read()` returns a buffer the stream supplies. `write()` lends the
  caller's bytes until its await completes, with any number of writes outstanding.
  The stream, not the awaiting coroutine, owns the operations underneath. One
  contract for TCP on every backend, TLS, QUIC streams and HTTP/2 streams.
- *Parsing* ([07](07-parsing.md)). A parser is written once as a synchronous kernel
  templated on its iterator. Over raw pointers it is the hand-written contiguous
  parser. At a buffer boundary a wrapper handles the seam, by calling the same
  kernel with a slow seam-aware iterator for the few undecided bytes, by copying, or
  by keeping the data sequential in the first place.

**External evidence is uneven** ([09](09-testing.md)). h2spec, Wycheproof,
x509-limbo, curl, OpenSSL and nghttp2 are used; nothing comparable exists for TCP,
IPv6, the TLS protocol, WebSockets or QUIC. The owner wants other projects' tests
surveyed and matched, known torture suites brought in, and every protocol tested
against real peers.

The I/O design replaces the stream contract three milestones were declared on, so it is to be
judged on a prototype's numbers before anything is accepted
([08](08-next-steps.md)).

## Index of findings

| Id | Finding | File |
|---|---|---|
| GAP-1 | NTS (RFC 8915) for NTP | [01](01-protocols.md) |
| GAP-2 | PTP (IEEE 1588-2019, gPTP) | [01](01-protocols.md) |
| GAP-3 | What WebSockets need underneath | [01](01-protocols.md) |
| GAP-4 | Discovering HTTP/3 (Alt-Svc, SVCB/HTTPS records) | [01](01-protocols.md) |
| GAP-5 | The architecture's DNS row | [01](01-protocols.md) |
| GAP-6 | Post-quantum hybrid key exchange | [01](01-protocols.md) |
| GAP-7 | Architecture libraries with no phase | [01](01-protocols.md) |
| GAP-8 | QUIC's needs from `tls` and `crypto` | [01](01-protocols.md) |
| GAP-9 | Compression | [01](01-protocols.md) |
| GAP-10 | What `web` needs | [01](01-protocols.md) |
| GAP-11 | mDNS querying and DNS-SD browsing | [01](01-protocols.md) |
| GAP-12 | IPv4 link-local addresses | [01](01-protocols.md) |
| GAP-13 | More than one interface | [01](01-protocols.md) |
| GAP-14 | IGMPv3 | [01](01-protocols.md) |
| GAP-15 | A small DHCP server, and router advertisements | [01](01-protocols.md) |
| GAP-16 | Happy Eyeballs | [01](01-protocols.md) |
| GAP-17 | MQTT and CoAP | [01](01-protocols.md) |
| GAP-18 | Getting diagnostics out | [01](01-protocols.md) |
| GAP-19 | Getting images, configuration and certificates in | [01](01-protocols.md) |
| GAP-20 | MicroVM targets | [01](01-protocols.md) |
| GAP-21 | Shared foundations for the radio stacks | [02](02-radio.md) |
| GAP-22 | Bluetooth LE host stack | [02](02-radio.md) |
| GAP-23 | Thread | [02](02-radio.md) |
| GAP-24 | Meshtastic (out of scope) | [02](02-radio.md) |
| GAP-25 | MeshCore | [02](02-radio.md) |
| GAP-26 | Provided buffer rings and multishot receive (required) | [03](03-io-uring.md) |
| GAP-27 | Other performance left in the io_uring backend | [03](03-io-uring.md) |
| GAP-28 | An I/O buffer pool in the stream contract | [03](03-io-uring.md), then [06](06-streams.md) |
| GAP-29 | Hosted sockets are IPv4 only | [03](03-io-uring.md) |
| GAP-30 | What the I/O concepts need so upper layers are written once | [04](04-io-backends.md), then [05](05-buffers.md) to [07](07-parsing.md) |
| GAP-31 | A Linux epoll backend | [04](04-io-backends.md) |
| GAP-32 | Windows I/O completion ports | [04](04-io-backends.md) |
| GAP-33 | Windows Registered I/O | [04](04-io-backends.md) |
| GAP-34 | Windows I/O rings | [04](04-io-backends.md) |
| GAP-35 | A survey of other projects' tests, per library | [09](09-testing.md) |
| GAP-36 | Known conformance and torture suites | [09](09-testing.md) |
| GAP-37 | Real peers for every protocol and role | [09](09-testing.md) |

Decision records written on this branch, both proposed: 0053 (buffer sources in the
I/O contracts) and 0054 (the stream contract).

## Method and limits

Three sources were compared for the findings:

- the open phase files (`plan/phase-09` to `phase-15`), `PLAN.md`,
  `plan/milestones.md` and `plan/decisions-and-risks.md`: item headings in full,
  phases 10 and 12 and the phase 9 `dns` item and phase 11 QUIC items read in full;
- `design/architecture.md` sections 5 (library table), 8 (networking capabilities),
  10.6 (storage) and 12 (operability);
- the "Not supported", "Limits" and "Known hazards" sections of every `net`,
  `security` and `storage` library README, `telemetry` and `hal/virtio`.

A candidate counts as "not in the plan" when a word search of the open phase files
finds no item for it. The searches are listed with each finding's evidence.

What limits the review:

- **Files 01 and 02 are a document-level comparison.** No library source was read
  for them, so "absent from the code" means "the README says not supported" or "no
  file mentions it".
- **File 03 was read from the source** and lists what was read. Nothing in it was
  measured.
- **Nothing in files 05 to 07 is built or measured.** The only code run was two
  scratch probes of the parsing mechanism, for correctness.
- **Much about other systems is from memory**: Thread, Bluetooth and MeshCore in
  file 02; Windows IOCP, Registered I/O and I/O rings in files 04 to 06; the ML-KEM
  code points in GAP-6. Each file lists what to verify. Where a source was read for
  the parsing research, file 07 links it.
- The `core`, `io`, `time`, `media` and `platform` areas were checked only against
  the architecture's library table, not feature by feature.
- Sizes are rough judgements (S: days of a session, M: a library of the size of
  `dns`, L: of the size of `tcp` or `tls`), not estimates from a design.
