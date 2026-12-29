# Memory, limits and bodies: what holds in every library

A part of [rules.md](rules.md), with the same rank, moved out of it word for word on
2026-12-28.

## Resource policies

One policy each, so that components do not choose locally.

- **Exhaustion, by layer.** A pool or allocator that is empty returns its empty form (an
  empty lease, `nullptr`); a memory provider returns `std::expected` with its error; an
  I/O operation completes with `io::error::no_buffer_space`; a bounded container's
  `push`/`add` returns `false`. These stay values because the caller can wait or retry;
  where it cannot (a full volume, a table that must hold what was loaded) the operation
  throws `out_of_space`, and 13i's `operator new` throws `std::bad_alloc` (decision 0096
  item 4; it does not, until 13j's E8). Panic only where the bound is a sizing error the
  tests find (coroutine frame storage), or a throw that has neither memory nor an
  exception slot. The caller counts each exhaustion it absorbs and, if it retries,
  suspends first.
- **Timers** (decision 0093): arming cannot fail. `arm()` returns nothing, a deadline
  always arms, and a sleep completes with success or `canceled`, so the wait after a
  failure (`io::pause_until`) always waits. Code does not test for, count or recover
  from a refused timer. A timer is armed and disarmed only by its own executor, on that
  executor's core; another core asks the owner, through a cancel source or a posted
  message.

## The owner's directions

- **Per-request arenas** (the owner, 2026-12-13): every request or response has an arena,
  specified by the caller, for any allocation made for it, so the caller controls the
  lifetime of what it holds. `http` first (13h's caller-specified arenas item), then every
  protocol and application library that allocates per request or response. Arenas are not
  type-erased (the owner, 2026-12-16): "bumping a pointer is too cheap to introduce extra
  overhead. the inlining potential is too great to miss out on." And there is one: "an
  arena should be a single type. an arena itself does not need a template parameter. and
  similarly, whatever uses an arena should really only use the single arena type. there
  doesn't need to be more than one. the arena should pull from the buffer pool when it can
  allocate pages of a specific length, otherwise it should allocate from the
  general-purpose heap allocator if it needs something even larger. ... the arena should
  be designed so its fast path is 100% inlinable while its slow path (allocating a new
  page) is in a .cpp, ideally."
- **Coroutine frames** (the owner, 2026-12-13): a frame carries no byte buffers or large
  tables; those come from the buffer pool or an arena. Large frames are not encouraged.
- **Pools do not limit; protocol limits do** (the owner, 2026-12-15): object pools,
  buffer pools and arenas have no ceiling of their own. Where a growing allocator exists
  they grow until the system runs out of memory; memory use is bounded at a different
  layer, by the limits that govern the work (concurrent connections, concurrent streams,
  maximum header size, body size, flow-control windows), which are configured and
  enforced by the protocol and server code. No per-protocol fixed cache sized to a guess
  (HTTP/2's frame cache, 12g (c)).
- **Resources grow; exhaustion fails at once** (the owner, 2026-12-21; decision 0124): no
  part of the library waits for a free buffer, slot or frame. Operation tables, buffer
  rings and per-load tables grow from the page provider like pools; nothing has a ceiling
  or compile-time size of its own that load can reach. Out of memory is answered at once,
  for the one operation that met it: a refusal, a 503, `no_buffer_space`, RST_STREAM; a
  frame that cannot be allocated fails its spawn, not the process. Review every design
  against this, not only its cost: a wait, a retry loop or a compile-time size is a red
  flag to trace to its cap, and a fix for one cap must not build another.
- **Pools take pages on demand** (the owner, 2026-12-16): buffer pools, object pools and
  arena sources get their memory dynamically from a page-level provider, "akin to
  VirtualAlloc" (reserve and commit; `mmap` hosted, the platform's memory provider with
  no OS), not from a general-purpose heap and not from backing arrays sized at compile
  time. An idle image holds what it uses, not its peak; the system page heap grows from
  the provider rather than a fixed carve at boot. Pages go back to the provider when a
  pool can return them. The work is 12g's "Pools draw pages on demand".
- **Between embedded and general purpose; machine-dependent sizes at run time** (the
  owner, 2026-12-16): an image discovers the RAM it has and fills it (a Raspberry Pi
  image is the example) as its load asks, so sizes that depend on the machine or the
  deployment, the TCP connection table among them, are run-time values, not compile-time
  `Limits`; a build may still fix one. A general page heap is a base feature beside the
  specific pools. Weigh later decisions by this: strict pay-for-use stays, but "sized at
  compile time" is not by itself a goal. Counts a server scales by (connections first)
  have no fixed ceiling in their types: "16,384 connections is very small for a modern
  server. We must support any number of connections with a runtime configured limit"
  (the owner, 2026-12-16). And of QUIC's endpoint, which looks through every connection
  for each datagram: "wow that is incredibly inefficient. the server code in vtr needs to
  be ready to support tens of thousands of concurrent connections. that does not meet the
  enthusiast-grade intent requirement at all!" (the owner, 2026-12-28). Claude's reading:
  no work for one packet, timer, accept or close grows with the number of connections, in
  every protocol and on every host, and a README's "fine for tens" is an open defect, not
  a known hazard. Limits are configured, never a share of memory: "total
  connection count, and total request size, are the two limiting factors. there will be
  no 'connections take half of system memory' type limit: that is entirely unscalable
  with regard to balancing the entire system" (the owner, 2026-12-16), and the second
  factor is the request head: "the limit is 'total request headers (including request
  line) size'. the 'total request size' (content-wise) doesn't make sense to restrict
  because we should generally not be buffering content unbounded, but processing it
  streaming-wise". Pools grow on demand to what those limits ask.
- **Bodies stream; buffering is the handler's choice** (the owner, 2026-12-15): a
  request or response body is never bounded by a buffer's size. The server hands a body
  to the handler as it arrives, with the protocol's own back-pressure (TCP's window,
  HTTP/2's and HTTP/3's stream flow control) holding the sender while the handler is
  slow; whole-body buffering happens only where a handler asks for it (a typed body
  parameter read into the request arena), bounded by the configured body limit.

- **The heap on no-OS** (the owner, 2026-12-13): no-OS code may use 13i's heap where a
  heap fits; pools and arenas stay preferred where performance calls for them.
