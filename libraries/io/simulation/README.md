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
- allocation failure injection for memory providers.

## Files

- `include/vtr/sim/world.hpp`: `world`, `rng`, `virtual_clock`.
- `src/world.cpp`: scheduling and running due events, waiting (the blocking source),
  `run(task, limit)` and the trace hash.
- `include/vtr/sim/devices.hpp`: `io_backend` (the op table), stream pairs, datagram
  networks and sockets, Ethernet segments and packet ports.
- `src/devices.cpp`: the simulated devices' operations, delivery and faults.
- `include/vtr/sim/memory.hpp`: `faulty_provider`.

## API

- `vtr/sim/world.hpp`: `world` (virtual clock, seeded `rng`, events ordered by time then
  insertion, trace hash for replay checks, `run(task)`), `virtual_clock`. A world is an
  `io::blocking_event_source`, so an executor can be driven by it.
- `vtr/sim/devices.hpp`: simulated `stream` pairs (latency, chunking, partial writes; `write_owned`; `write_gather`;
  write options, counted per stream by `write_options()` for tests to assert on),
  `datagram_network`/`datagram_socket` (latency, jitter, loss, duplication),
  `ethernet_segment`/`packet_port` (latency, jitter, loss, duplication, corruption,
  bounded queues, a per-port egress delay for asymmetric paths). All operations go through one `io_backend` op table, exactly like the
  io_uring backend.
- `vtr/sim/memory.hpp`: `faulty_provider` (allocation failure injection).

Determinism: the same seed and inputs produce the same trace hash
(`tests/lifetime_test.cpp`). The cancellation and lifetime suite also lives in
`tests/lifetime_test.cpp`.

Example: `examples/simulation_example.cpp` (a day of jittered timers in virtual time, run
twice with one seed and compared).

Untrusted input: none
Footprint gate: `simulation_footprint`

## Ownership and lifetime

The world owns its event queue (`std::function` callbacks on the heap); devices own their
queued frames and messages. Operations go through the same op table design as the real
backends, so an operation owns its lease until terminal completion, an abandoned read
keeps its buffer, and a late completion for a reused slot is ignored, exactly as with
io_uring and virtio (the lifetime suite checks it). Everything is single-threaded and
deterministic: no wall clock, no OS randomness, no threads.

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

None of these limits the 1,000-client M1 composition (`m1_sim_week`, measured
2026-12-08: seven virtual days, 89,255 sessions, 10.5 s and 32 MiB resident, linux-clang).
Its clients run on the native stack over one segment of 13 ports, so it makes no stream
pairs and a fixed number of objects, and the hub costs 13 port visits per frame.

Limits, allocation and frames: a test-only library, hosted, and it allocates freely
(the event queue's callbacks, stream buffers, the objects `make` creates); none of its
sizes is fixed. Its operations are awaiters over its op table and take no coroutine
frames (`world::run` drives the task it is given; it is not a coroutine).

## Verification

- `tests/contracts_test.cpp` (`simulation_contracts_test`): the stream (ideal and with
  chunked deliveries and partial writes), datagram, packet, clock, memory-provider and
  entropy contracts.
- `tests/lifetime_test.cpp` (`simulation_lifetime_test`): completion inline and during
  suspension, abandonment, late completions, pool exhaustion as no-buffer; the same seed
  gives the same trace and another seed differs, and a stream's trace does not depend on
  what ran earlier in the process.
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
