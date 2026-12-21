# simulation

Status: preview (0.4.0). Hosted-only: portable code, but uses the standard library
heap and containers.

Names: target `vtr::simulation`, include `<vtr/sim/...>`, namespace `vtr::sim` (decision 0035).

Deterministic simulation for tests: a virtual clock, seeded randomness and simulated
devices with latency and faults. The same seed and inputs produce the same event trace,
so a failure reproduces exactly. The devices implement the async-io contracts through
the same op-table ownership machinery as the io_uring backend.

- a world of totally ordered events with a replayable trace hash;
- simulated byte streams, datagram networks and Ethernet segments;
- allocation failure injection for memory providers, and a page source that refuses on a
  schedule for a twin's pools.

## Files

- `include/vtr/sim/world.hpp`: `world`, `rng`, `virtual_clock`.
- `src/world.cpp`: scheduling and running due events, waiting (the blocking source),
  `run(task, limit)` and the trace hash.
- `include/vtr/sim/backend.hpp`: `io_backend` (the op table), the slot result encoding,
  and `raising_ops` (a device policy in the form whose failures throw).
- `include/vtr/sim/stream.hpp`: stream pairs, `stream` and `legacy::stream`.
- `include/vtr/sim/exchange_stream.hpp`: `exchange_stream` and `make_exchange_pair`,
  connected ends under decision 0054's `stream` (async-io's `stream.hpp`): reads take
  the end's own buffers, writes are sent from the writer's lent bytes, each end's receive
  queue bounded (`exchange_config`).
- `src/exchange_stream.cpp`: the exchange ends' state, delivery, cancel and close.
- `include/vtr/sim/selected_exchange.hpp`, `detail/selected_exchange_impl.hpp`:
  `selected_exchange_stream<Source>` and `make_selected_exchange_pair`, preserving
  typed receive sources and queued release/recovery without source retry timers.
- `include/vtr/sim/devices.hpp`: datagram networks and sockets (`datagram_socket`,
  `legacy::datagram_socket`), Ethernet segments and packet ports; includes the two above.
- `src/devices.cpp`: the simulated devices' operations, delivery and faults.
- `include/vtr/sim/memory.hpp`: `faulty_provider` and `faulty_allocator`.
- `include/vtr/net/testing/sim_network.hpp`: `net::testing::sim_network`, simulated hosts
  each running `netstack`'s stack on one Ethernet segment, driven by one executor (it
  links netstack and executor, so it lives here, in the hosted component, rather than in
  netstack). Each host's frame, receive and TCP pools are `paged_buffer_pool`s over its
  own `faulty_allocator` (`basic_sim_host::pages`), so a test refuses a host pages, and
  `basic_sim_network::page_limit` starts new hosts with a page limit.

API: `vtr/sim/world.hpp` (`world`, an `io::blocking_event_source` an executor can be
driven by; `rng`; `virtual_clock`), `vtr/sim/devices.hpp` (`stream` pairs,
`datagram_network`, `ethernet_segment` and their ports, each fault a field of its
config) and `vtr/sim/memory.hpp` (`faulty_provider`; `faulty_allocator`, an allocator of
the family that refuses runs with a seeded probability, after a count or beyond a page
limit until `recover()`, counting the runs and pages it holds: decision 0113 item 11).
Each header's comments are the reference.

Determinism: the same seed and inputs produce the same trace hash
(`tests/lifetime_test.cpp`). The cancellation and lifetime suite also lives in
`tests/lifetime_test.cpp`.

Example: `examples/simulation_example.cpp` (a day of jittered timers in virtual time, run
twice with one seed and compared).

Untrusted input: none
Footprint gate: `simulation_footprint`

## Ownership and lifetime

The selected exchange path (decision 0121) keeps typed receive sources in backend-owned
ends. Source, signal and queue outlive those ends and their delivered leases on one
owner core. Each end uses one owned default-pool observer frame; close removes a
suspended observer, and an active observer returns before registering again. Link
delivery latency remains; exhausted sources wait for publication rather than retrying
on a timer. Caller-kept borrowed WRITE bytes remain immutable through terminal completion.
Delivery allocation failure ends pending output with `io_failure`, aborts followers and
preserves already accepted peer data before reset. Close/cancel terminal-event allocation
failure takes an explicit panic, because those noexcept calls cannot resume another
coroutine inline or allocate a replacement event. Selected endpoint registration uses
`io_backend::make_selected` to delete a new object if owner-vector registration throws.
Ordinary `make` has no transactional registration guarantee on owner-vector failure.

The world owns its event queue (`std::function` callbacks on the heap); devices own their
queued frames and messages. Operations go through the same op table design as the real
backends, so an operation owns its lease until terminal completion, an abandoned read
keeps its buffer, and a late completion for a reused slot is ignored, exactly as with
io_uring and virtio (the lifetime suite checks it). Everything is single-threaded and
deterministic: no wall clock, no OS randomness, no threads.

### Errors

The devices follow decision 0096 as async-io's `concepts.hpp` states it per concept
(its README's `### Errors` has the table): a failure is thrown from the operation's
`await_resume` after its lease went back to the pool, and only `canceled`,
`no_buffer_space` and a datagram socket's ICMP codes stay values. A network made with
`datagram_config::refuse_unbound` models one of them: a datagram to an endpoint nobody
bound gives its sender `connection_refused` on its next receive, once (a port
unreachable); without it such a datagram is dropped silently.

| Operation | Throws |
|---|---|
| `stream` read | `connection_failure` (`connection_reset`) after the peer's `abort()`; `state_conflict` (`closed`) pending at `close()` or after it |
| `stream` write, `write_owned`, `write_gather` | `connection_failure` (`connection_reset`) once the peer closed; `state_conflict` (`closed`) on a closed end or after the write side shut down |
| `stream::shutdown_write()` | `state_conflict` (`closed`) on a closed end |
| `datagram_socket::bind` | `state_conflict` (`address_in_use`) |
| `datagram_socket` receive, send | `state_conflict` (`closed`) pending at `close()` or after it |
| `packet_port` receive, `try_transmit` | `io_failure` after `fail()`; `try_transmit`: `invalid_argument` for an empty frame or one over the MTU and header |

The guarantee is basic: a stream or socket stays closeable, and `close()`, `abort()` and
destruction are `noexcept`. `legacy::stream`, `legacy::make_stream_pair` and
`legacy::datagram_socket` are the same devices in the form from before the decision
(every code a value, `bind` and `shutdown_write()` returning `io::result`); `legacy::stream`
is `io::legacy_stream<stream>` and `legacy::datagram_socket` derives from
`io::legacy_datagram_socket<datagram_socket>` (async-io's `legacy.hpp`: a failure's lease
comes back empty, a write after the shutdown is `closed`): the callers' tests that use
them (http, http2, ntp, quic) move to the converted form as phase 13j's E8 and
E9 items convert those libraries, and the legacy form goes with the last.

## Not supported

- Freestanding builds (it uses the hosted heap and containers; it is a test library).
- Modelling CPU time: virtual time only advances while every task waits, so code runs in
  zero virtual time.
- Wall-clock pacing (a simulation runs as fast as the host does).

## Known hazards

- An `ethernet_segment` is a hub: every frame visits every port (each filters by MAC), O(ports)
  per frame.
- A `stream` has no backpressure: a write completes at once and its bytes wait in the
  peer's receive buffer, which grows without bound, and a read erases from its front
  (O(buffered bytes)). A test that writes much more than it reads grows memory and slows.
- Objects made with `io_backend::make` (stream ends, datagram endpoints, segments,
  ports) live until the backend is destroyed, so a test that opens a stream pair per
  session grows with the number of sessions.
- A simulated host's pools grow until the machine's memory runs out, as an image's do: a
  test that takes a host's buffers until `try_acquire` comes back empty never ends unless
  it first refuses the host pages (`pages.fail_after = 0`, then `pages.recover()`).
- `world::run(task, limit)` returning false (a stall, or the next event past the limit)
  leaves the task suspended and its frame not freed, with its completion hook on `run`'s
  stack: an event run later that finishes the task writes through a dangling pointer. A
  test that gets false fails there and does not run the world again.

None of these limits the 1,000-client M1 composition (`m1_sim_week`, measured
2026-12-08: seven virtual days, 89,255 sessions, 10.5 s and 32 MiB resident, linux-clang).
Its clients run on the native stack over one segment of 13 ports, so it makes no stream
pairs and a fixed number of objects, and the hub costs 13 port visits per frame.

Limits, allocation and frames: a test-only library, hosted, and it allocates freely
(the event queue's callbacks, stream buffers, the objects `make` creates); none of its
sizes is fixed. Its operations are awaiters over its op table and take no coroutine
frames (`world::run` drives the task it is given; it is not a coroutine).

## Verification

- `tests/simulation_selected_exchange_test.cpp` (7 cases): actual selected fixed/paged
  exhaustion with no recurring events/acquisitions; shared cancel/close/drop/reuse and
  multiple-waiter lifecycle; explicit zero-live allocator recovery; canceled-read
  admission until its event and cancel/close terminal precedence; an independent frame
  free counter proves close from a resumed read retains its active source observer.
- `tests/simulation_selected_allocation_test.cpp` (4 cases): isolated real allocation
  refusals during guarded ownership registration, resumed source delivery and initial
  write-event admission, with success controls; explicit cancel scheduler panic with
  unrelated termination/destructor paths excluded from the oracle.

- `tests/contracts_test.cpp` (`simulation_contracts_test`): the stream (ideal and with
  chunked deliveries and partial writes), datagram (IPv4 and mapped IPv6 endpoints),
  packet, clock, memory-provider and entropy contracts, every fixture converted (the
  thrown kinds and the leases back in the pool); `stream::abort()` read by the peer
  before and after the reset arrived; a port unreachable (`refuse_unbound`) a value on
  the next receive, once; `faulty_allocator`'s refusals after a count, beyond its page
  limit and by a seeded probability, its recovery, and a `paged_buffer_pool` over it
  refused a slab and growing after. Mutations: `tests/mutations.json`, each killed.
- `tests/lifetime_test.cpp` (`simulation_lifetime_test`): completion inline and during
  suspension, abandonment, late completions, pool exhaustion as no-buffer; the same seed
  gives the same trace and another seed differs, and a stream's trace does not depend on
  what ran earlier in the process.
- `tests/simulation_exchange_test.cpp` (`simulation_exchange_test`, 21 cases): async-io's
  `stream` contract suite and its panic cases on `exchange_stream`, also with writes cut
  at random under a queue of 3; the suite on `stream` through `byte_stream_as_stream`, and
  the byte-stream suite on `exchange_stream` through `stream_as_byte_stream`; the queue
  bound stopping a writer, an empty source holding deliveries, replay from a seed, and
  `io::reader` finding a head's end across buffers cut at random; `exchange_config::valid`.
- Every network test in the repository runs on it, including the simulated M1
  composition (`m1_sim*`).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py simulation_bench`.

| Benchmark | ns/op |
|---|---|
| schedule and run one event | 38.2 |
| rng next | 1.3 |

The stream benchmarks (one 1 KiB write and its read, through one event), in instructions
per operation: `tools/perf/insn.py`, 2,000 iterations, 2026-12-18, the same machine at a
load average of 0.80. Measured with linux-clang. The comparison is in
`plan/reviews/2026-12-11-gaps/10-prototype.md`.

| Benchmark (`simulation stream: 1 KiB transfer, ...`) | instructions |
|---|---|
| `sim::stream native` | 3280.7 |
| `exchange_stream native` | 1332.2 |
| `sim::stream through byte_stream_as_stream` | 3762.4 |
| `exchange_stream through stream_as_byte_stream` | 1687.2 |
