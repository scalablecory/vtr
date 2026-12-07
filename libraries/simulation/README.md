# simulation

Status: experimental (0.1.0). Hosted-only: portable code, but uses the standard library
heap and containers.

Deterministic simulation for tests:
- `vtr/sim/world.hpp`: `world` (virtual clock, seeded `rng`, events ordered by time then
  insertion, trace hash for replay checks, `run(task)`), `virtual_clock`. A world is an
  `io::blocking_event_source`, so an executor can be driven by it.
- `vtr/sim/devices.hpp`: simulated `stream` pairs (latency, chunking, partial writes),
  `datagram_network`/`datagram_socket` (latency, jitter, loss, duplication),
  `ethernet_segment`/`packet_port` (latency, jitter, loss, duplication, corruption,
  bounded queues). All operations go through one `io_backend` op table, exactly like the
  io_uring backend.
- `vtr/sim/memory.hpp`: `faulty_provider` (allocation failure injection).

Determinism: the same seed and inputs produce the same trace hash
(`tests/lifetime_test.cpp`). The cancellation and lifetime suite also lives in
`tests/lifetime_test.cpp`.
