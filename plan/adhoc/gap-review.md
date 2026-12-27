# gap-review: Protocols and features that fit but are not planned

- Status: merged (48a07336)
- Started: 2026-12-11, from f15353ac
- Worktree: ~/.worktrees/vtr/gap-review

## Request
The owner, 2026-12-11: "I want you to review the project's collection of libraries. are
there any protocols or features that are a natural fit but not in the plan yet?" Then:
"create a git-cow worktree. lets create a review document with this. try to organize your
thoughts well in it." Then: "add to it: Thread, Bluetooth, Meshtastic, MeshCore".

## Scope
A review, `plan/reviews/2026-12-11-gaps/` (start at its `README.md`; it was one file,
`plan/reviews/2026-12-11-gaps.md`, until it was split on 2026-12-11, and the log
below names sections A to L of that file: A to E are now `01-protocols.md`, F
`02-radio.md`, G `03-io-uring.md`, H `04-io-backends.md`, I `05-buffers.md`, J
`06-streams.md`, K and L `07-parsing.md`): what the open phases, the
architecture proposal and the library READMEs imply or promise that no phase carries,
with evidence, dependencies, a suggested home and an order. No code, one decision
record (0053, proposed, added when the owner agreed with its shape), no edits to `PLAN.md` or the phase files: every finding is a proposal for the
owner to place, start as its own branch, or rule out.

Roadmap items the findings touch (none is changed here): phase 10's `tls` state machines
and `crypto` (GAP-1, GAP-6, GAP-8), phase 11's WebSockets, negotiation and pooling
(GAP-3, GAP-4, GAP-16), phase 12's `web` and operability lines (GAP-10, GAP-18, GAP-19),
phase 13 (GAP-1, GAP-2), phase 13b's gadget mode and GEM timestamps (GAP-2, GAP-15), phase 15's Bluetooth transport and device firmware record (GAP-22,
GAP-23).

## Work items
- [x] The review document, GAP-1 to GAP-20 (2026-12-11). Document-level only: plan
      files, architecture sections 5, 8, 10.6 and 12, READMEs; no source read.
- [x] Section F, radio networks, GAP-21 to GAP-25 (2026-12-11): shared foundations,
      Bluetooth LE, Thread, MeshCore; Meshtastic (GAP-24) ruled out by the owner as
      unfriendly to interoperability.
- [x] Section G, the io_uring backend and an I/O buffer pool, GAP-26 to GAP-29
      (2026-12-11), from the source: buffer rings (required by the owner), nine other
      performance candidates, the stream-contract design, hosted sockets IPv4 only.
- [ ] untested: every performance candidate in GAP-27 (reasoned from the code, not
      measured).
- [x] GAP-28 as a decision record amending 0011 and 0012: decision 0053, proposed
      (2026-12-11), with GAP-30's additions.
- [x] Section H, one I/O model over more backends, GAP-30 to GAP-34 (2026-12-11):
      what the concepts need, epoll, IOCP, Registered I/O, Windows I/O rings.
- [ ] untested: section H's description of the Windows interfaces (from memory).
- [x] Section I, registered buffers and slicing (2026-12-11): analysis across io_uring,
      Registered I/O, Windows I/O rings, native drivers and AF_XDP for streams,
      datagrams and block devices; slicing as windows, views and counted parts.
      Added to decision 0053.
- [x] Section J, the stream contract from first principles (2026-12-11): decision
      0054, proposed.
- [ ] untested: sections I and J. No code, no measurement; the operating systems'
      rules are from memory (section I lists what to verify).
- [ ] The prototype that decides decision 0054 (its own branch, if the owner wants
      the direction).
- [x] Before merging: renumber this branch's decisions. Main gained its own
      `http1-pipelining-and-gather-writes` record after the branch point; found
      2026-12-11. Done at the merge (2026-12-11): buffer sources is decision 0053 and the
      stream contract 0054, every mention in the review and this file updated.
- [ ] The owner's acceptance of decision 0053 as written.
- [ ] untested: section F's protocol facts, licences and trademarks (from memory; each
      finding lists what to verify before it becomes a plan item).
- [ ] untested: GAP-6's claim that ML-KEM's TLS code points are settled (from memory;
      check IANA and the draft before acting on it).
- [ ] The owner's disposition of each finding (the review's "Questions for the owner").
- [ ] Per the disposition: items added to phases at the close, or branches started.

## Decisions
- 0053, buffer sources in the I/O contracts: proposed. The owner agreed with the read
  capability's shape; the additions made for the Windows and epoll backends are not
  yet seen. No code follows it on this branch.

- 0054, the stream contract (stream-owned operations; buffers given on receive, bytes
  lent on send, the write half as the owner specified): proposed, to be accepted
  or dropped on a prototype's numbers. Would replace `io::byte_stream` and the stream
  parts of 0053.

Not written: GAP-9 (a compression library's area), GAP-13 (interface model) and GAP-19
(image signing) would each need a record before work starts.

## Changes to shared rules
None.

## Open questions
The five in the review document's last section: phase 10 additions now (GAP-1, GAP-8);
PTP in phase 13 (GAP-2); compression and JSON as phase items or branches (GAP-9,
GAP-10); multiple interfaces before phase 15 (GAP-13); MQTT, CoAP and microVMs in scope
(GAP-17, GAP-20); which radio networks are in scope and in what order (section F);
whether third-party co-processor firmware and test peers are acceptable for them.

## Log
- 2026-12-11: review written from the plan, the architecture proposal and the READMEs.
  Twenty findings in five groups; the two with consequences for work in progress are
  NTS's needs from `tls` and `crypto` (exporters, AES-SIV) and QUIC's need for a TLS
  handshake that is not tied to the record layer.
- 2026-12-11: section F added at the owner's request. The four radio networks share
  foundations (a packet-radio contract, a simulated radio medium, AES-CCM, CMAC and
  CTR, 6LoWPAN, a protobuf codec, an SX126x driver), written as GAP-21 so they are
  counted once. Thread makes CoAP and multiple interfaces prerequisites and is the
  only finding that needs DTLS.
- 2026-12-11: the owner: "skip Meshtastic. Put a note that it is deemed unfriendly to
  interop." GAP-24 is now an out-of-scope record, listed in the review's "Excluded"
  table; the protobuf codec and AES-CTR it alone needed left GAP-21.
- 2026-12-11: the owner set a first goal for Bluetooth: "Debug UART over Bluetooth,
  and a hosted page over HTTP that returns a page that uses WebBLE. the idea is a
  client will go to the website, open the page, and connect to the device over BLE,
  and see a debug log." Written under GAP-22 with the stack slice it needs, the order
  of targets and work items. Found while writing it: Web Bluetooth needs a secure
  context, so a page served by the device over plain HTTP on the LAN cannot use it;
  `localhost`, HTTPS or a public host of the static page can. Asked as question 8.
- 2026-12-11: the owner answered: "the device is serving the page. this means it also
  establishes itself via ethernet/dhcp/mdns. unpaired, unencrypted is what i want."
  The goal's section now describes that composition (the M1 bring-up plus a BLE
  peripheral, as a new example) and records no pairing as chosen. The secure-context
  rule therefore applies to the chosen setup; the section lists the routes (a browser
  setting on plain HTTP now, HTTPS after M4) and recommends the first. What remains
  of question 8 is whether that browser setting is acceptable.
- 2026-12-11: the owner: "move to HTTPS with a self-signed cert." Recorded as decided,
  over the review's recommendation of the browser flag. The goal now depends on M4
  (TLS server, HTTPS integration) and on a source for the certificate, which no phase
  plans; the first work item is a browser check that a self-signed page is offered
  Web Bluetooth at all.
- 2026-12-11: the owner asked whether the io_uring backend avoids liburing and uses
  registered buffer rings. It avoids liburing; it uses no buffer rings (the only
  register call is the opcode probe). The owner: "buffer rings is absolutely required.
  add that to the doc. additionally, look over the uring implementation -- if this gap
  exists, i wonder if other performance is left on the table. additionally, take a
  look at the stream API and devise a clean way to expose an 'I/O buffer pool'
  concept. the stream API needs to work for all platforms this project targets."
  Section G written from the source. Findings: the README's reason for declining
  provided buffers (ownership) does not hold, since a lease already carries its
  release path and `packet_device::receive` already returns different storage; the
  measurement behind it missed memory per idle connection, which is the larger
  effect (the HTTP server pins one buffer per open connection). The design (GAP-28)
  adds a `buffer_source` concept and a `buffered_read_stream` capability with the
  pool bound by the composition root; on the native stack the same call can hand
  over the receive frame without a copy.
- 2026-12-11: the owner on GAP-28: "this sounds right. also: i want to support Windows
  IOCP, Registered I/O, and IO Rings. i want the I/O concepts in this project to be
  general, so that things built on top can be built in just one way. but, i want them
  to extract maximum performance and not pay for what they don't need. we should also
  add a linux epoll backend." Section H written and decision 0053 proposed. The
  backends decide the design between them: Registered I/O takes only registered
  memory, epoll and IOCP take any, so the stream names its buffer source and code
  above draws from it, resolved at compile time. Scope of the review now includes a
  decision record, which its first scope statement excluded.
- 2026-12-11: the owner on the Windows toolchain and host: "i believe clang works on
  windows and is even supported by vc++. i can run a windows VM on this laptop for
  you to test with." GAP-32 now records clang with Microsoft's standard library
  (the review had suggested MinGW-w64 to keep libstdc++) and the VM as the test host,
  with what the VM needs. Consequence noted: the portable libraries meet a second
  standard library for the first time.
- 2026-12-11: the owner: "Wine should be used for development when Windows is not
  avaliable." Recorded in GAP-32: Wine (9.0, installed, with `clang-cl-20` and
  `lld-link-20`) for the development loop, the VM as the authority. It makes
  cross-compiling from Linux the first step, and its coverage is partial (completion
  ports yes; Registered I/O and I/O rings very likely not), so those tests skip
  under Wine and are not counted as passing.
- 2026-12-11: the owner asked for analysis: "stream, datagram, block device apis with
  registered buffers. how each OS wants to use and restrict registered buffers use
  might be a little different. the user should be able to slice these buffers easy.
  slicing shouldn't cost shared_ptr reference counting." Section I. The finding the
  design rests on: every system lets an operation name a sub-range and recycles whole
  buffers, so only splitting ownership needs a count, and a move-only part counted in
  the pool's existing state byte pays once per split, not per hand-off.
- 2026-12-11: while that was being written the owner added: "think outside the box.
  what is a truly best-in-class API for this. it doesn't need to look like an
  existing API, even the APIs that already exist in the project, but it should learn
  from them. i want our http client to work against one stream api and get maximum
  performance. i want TLS to be able to implement the stream api. and QUIC streams.
  TCP sockets." Section J and decision 0054: a stream as two queues of owned buffers,
  the stream owning the operations. It supersedes the stream parts of 0053 if
  accepted, and is to be decided on a prototype, since it replaces the contract M1
  to M3 were declared on.
- 2026-12-11: the owner on writes: "when i write a buffer to a stream, i'd like to
  continue owning the stream [the buffer]. basically, it is my responsibility to keep
  it alive until the write is done. when the await is done, it means the buffer is
  reusable. i'd like to be able to have multiple outstanding writes at once on a
  single stream. i'd like buffers to be sliceable -- imagine holding onto a very
  large buffer treating it as a ring buffer, and issuing writes as they come in,
  slicing off of it." Section J's write half and decision 0054 rewritten to that:
  `write(span)` lends bytes, completion means reusable, writes are issued when
  called and complete in order, pending writes are their own awaiters. Effects
  recorded: slices to write are plain spans with no counting (section I's parts are
  for the receive side only); TLS and QUIC seal out of the caller's bytes instead of
  in place; CLAUDE.md's rule that the operation owns I/O buffers changes for writes
  if the record is accepted.
- 2026-12-11: the owner confirmed that a write is issued at the call, not at the
  await ("i'm fine with write issuing it, not the await"). The rule for a write whose
  awaiting coroutine is destroyed before it completes is still open: the owner asked
  what "abandoned" means, and it was explained with the two candidate rules (bytes
  must outlive `closed()`, or destroying such a coroutine is a detected contract
  violation).
- 2026-12-11: the owner: "i think this should be a usage error for a write to be
  abandoned." Decision 0054 and section J now say so: the awaiter's destructor
  detects it and panics; early stop is cancel, then await. `closed()` left the
  concept, since nothing needs it any more.
- 2026-12-11: the owner: "i think concurrent reads shouldn't be supported for
  streams. for block devices and datagram streams, concurrent reads is fine."
  Written into decision 0054 (a second stream read while one is outstanding is a
  usage error).
- 2026-12-11: the owner, on `read_into` taking a lent span: "yes, abandoning an I/O
  should be a usage error in general." Decision 0054 and section J: `read_into(span)`
  lends the span until completion; abandoning any issued operation panics, for every
  I/O contract, which replaces the abandon rule in `concepts.hpp`.
- 2026-12-11: the owner asked for research on parsing over a sequence of buffers:
  "with templates and some helper types, we could allow one to write a parser once
  and adapt it, as good as hand-written code". Section K: atoms (plain functions over
  a contiguous cursor with compile-time slop), framers, and drivers that stitch the
  one atom that straddles a boundary. untested: no code, no numbers. Sources read:
  upb `eps_copy_input_stream.h` and protobuf `parse_context.h` (slop 16, patch 32);
  picohttpparser `is_complete` (`last_len`); winnow's "Parsing Partial Input" topic;
  learn.microsoft.com/dotnet/standard/io/buffers; github.com/scalablecory/parsecore
  (span 2.2 s, sequence 16.8 s, reader 19.0 s). The coroutine-parser row and
  Kestrel's two paths are from memory.
- 2026-12-11: the owner's idea: "what if the buffers have a 'pre' and 'post' area
  reserved that is the maximum size needed to make progress in parsing? ... no
  separate buffer is needed." Adopted in section K as the main mechanism: a straddle
  is closed by copying the smaller side into the next buffer's headroom or the
  current one's tailroom. The stitch buffer stays as the fallback for atoms larger
  than the reserve and for leases without margins (parts of shared buffers).
- 2026-12-11: the owner corrected the granularity: "an entire header line isn't what
  i'd use. HTTP's requirement might be very small, like 4 bytes to parse `\r\n\r\n`.
  it would return header key and value in chunks." Section K: the atom is the
  grammar's lookahead (about 16 bytes of reserve covers HTTP/1.1, HTTP/2, QUIC and
  TLS framing), tokens are delivered as chunks, the stitch buffer and its fallback
  are gone, and assembling a straddled token is a consumer-side helper.
- 2026-12-11: the owner: "i'd expect a low-level HTTP message API to return a full
  header name at once, but chunking header values could be argued for. so the HTTP
  code would have a little bit of potential atom stitching to do". Section K: which
  tokens are whole is each protocol library's choice; `http` assembles a straddling
  field name itself and delivers values in chunks (the latter not yet settled).
- 2026-12-11: the owner asked for the read, buffer and parse APIs to be thought
  through together, "Use the HTTP CRLFCRLF as an example." Section L: one rule (the
  reader's window is contiguous; refilling carries the unconsumed tail into the next
  buffer's headroom, or just grows the window when the buffers are adjacent), the
  stream's `read_headroom` and `read_slop` constants, scanners with `whole` and
  `chunks` drivers, held buffers for the consumer's views, and the split table for
  CRLF CRLF. It replaces section K's stitch buffer. untested. Sources read: NetBSD
  mbuf(9) (`m_pullup`), nginx `ngx_http_alloc_large_header_buffer` history,
  learn.microsoft.com `PipeReader.AdvanceTo`, the `IOU_PBUF_RING_INC` patches and
  io_uring_provided_buffers(7).
- 2026-12-11: the owner on System.IO.Pipelines: aligned with ring-style I/O but
  "very challenging to use efficiently. It is simple to use a simple sequential
  buffer to read into, and you can get very excellent performance ... I would look
  at it for both what works an[d] what doesn't." Section L gained that analysis and
  three adjustments: whole tokens by default (pieces opt-in), the reader's refill
  as a policy (carry, append into one sequential buffer, adjacent), and no sequence
  type in any public API. Sources read: learn.microsoft.com/dotnet/standard/io/buffers
  and /pipelines, Kestrel `HttpParser.cs` on source.dot.net; several points are from
  memory and marked (m) in the section.
- 2026-12-11: the owner: "we can have an iterator-based or range-based parsing
  kernel ... the wrapper could see the 'need more' result, see there is another
  buffer available, and call the parser with a shim that both understands seams and
  exits as soon as it has a complete token." Section L: adopted as the main
  mechanism (a synchronous event kernel templated on the iterator; pointers on the
  fast path, a seam iterator for the one token at a seam), replacing the carry rule
  and the headroom contract. A scratch probe (not committed) confirmed the mechanism
  on 990 three-buffer splits of a field block; no performance measured.
- 2026-12-11: the owner: "we aren't even limited to one approach. the wrapper type
  could be a copy-to-sequential-and-recall. it can be parses-with-a-special-iterator-
  and-copy-the-minimum-atom-to-sequential". Section L: the seam strategy is a
  template argument of the wrapper (copy and recall, seam iterator, carry, or a
  refill policy with no seams); the kernel's contract is the only fixed part.
- 2026-12-11: the owner on the "minimum atom": "the special seam-crossing iterator
  will probably be VERY slow. so, the parser kernel should also have a mode where it
  returns immediately upon finding the minimum atom it can parse ... it can be a
  trait of the iterator, even." Section L corrected: the kernel runs on through
  atoms with a fast iterator and returns after one with a slow one, selected by
  `parse::stop_after_atom<It>` at compile time. My earlier text had one event per
  call as the only behaviour.
- 2026-12-11: the owner on terms: "i'm using 'atom' to describe a token being
  returned." Section L says so; section K's and early section L's other uses of the
  word are to be read as "contiguous unit" and "lookahead".
- 2026-12-11: the owner: "i haven't fully thought about it ... i'm trying to make
  sure the seam-aware iterator is used only as [little] as possible, then switches
  over to the sequential, SIMD-enabled iterator". Section L: the kernel pauses inside
  a token (emitting decided bytes as a piece), so the seam iterator is used only when
  a decision straddles the seam, and a `parse::yield_now(pos)` hook makes the kernel
  leave once past it; whole tokens are joined by the wrapper. Second scratch probe
  (not committed): 3828 splits agree; 10.7% of seams used the seam iterator, 2
  increments each.
- 2026-12-11: the owner asked whether a coroutine could be used for the kernel;
  after the analysis (one iterator type per frame rules out the seam shim; frame and
  inlining costs): "lets skip the coroutine then." Recorded in section L.
- 2026-12-11: the owner: "your review doc is very long, and we've discussed a lot. i
  would split it into multiple files with a README.md at its root to navigate them.
  the review is now done, so lets organize your thoughts and write it well. cohesive,
  organized, navigable, readable." Done: `plan/reviews/2026-12-11-gaps/` with a
  README and eight files. Sections A to H were moved verbatim (checked by diff; one
  cross-reference and two reading notes added). Sections I to L were rewritten as
  three files that state where the discussion ended, with what was superseded
  listed under "Considered and not chosen". Corrected in the rewrite: the second
  probe's input was 89 bytes, not 99 as section L and my report had said, and the
  first probe's 43.
- 2026-12-11: asked what angles the review missed, I listed holes in the I/O design
  (encoders, file to socket, non-stream contracts, multicore, memory pressure, the
  constrained profile) and perspectives not taken (source reading, a user's first
  hour, interoperability, security, peers, breaking-change policy). The owner: "as
  part of the plan there should be a review of tests used by other projects. we can
  fill in tests to match the totality of all of them. we can also bring in known
  good test/torture suites. we should have things tested against real peers like
  curl." Added `09-testing.md` (GAP-35 to GAP-37). `PLAN.md` is not changed here:
  the items go into the plan when this branch closes, where the owner says.
- 2026-12-11: the owner corrected that: "this isn't being put in the plan, it's
  just being put in the review. another agent orchestrating larger development will
  add it to the plan. you can suggest where you think things belong, if you want, in
  your review." So this branch carries nothing into `PLAN.md` or a phase file, at
  its close either; the review suggests homes (`08-next-steps.md`, and a table in
  `09-testing.md`).
- 2026-12-11: merged as 48a07336 (tools/adhoc.py close). The orchestrating session
  placed every finding in the plan under the delegation. The list is in
  `plan/decisions-and-risks.md`, "The gap review's findings placed in the plan". The open
  items went to these places:
  - **Phase 11b** (`plan/done/phase-11b-io-model.md`):
    - the prototype that decides 0054;
    - the verdict on 0053 and 0054, which still need the owner's acceptance as records;
    - the GAP-27 candidates, each measured first;
    - the Windows facts, checked on the owner's VM;
    - sections I and J, built and measured.
  - **Phase 13c**: section F's protocol facts. They are verified first, before each item
    starts.
  - **Phase 10**: GAP-6's code point, checked against IANA before ML-KEM work.
  - **The owner's disposition**: answered by Claude under the delegation, in the same
    list in `decisions-and-risks.md`.
