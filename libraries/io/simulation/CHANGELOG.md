# Changelog: simulation

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `stream::abort()` (`io::abortable_stream`): the peer reads the data written before it,
  then `connection_reset`, never EOF.

- `devices.hpp` no longer includes `<memory>`: `io_backend` keeps what `make()` created
  as `detail::owned_object`s (an object and its deleter) instead of `shared_ptr<void>`s
  (breaking only for a file that used `<memory>` through it).
- Removed `op_payload::kind`, which no device read or wrote.
- `stream::write_gather` (`io::gather_write_stream`): a gather table's ranges as one
  write, with the stream's chunking and partial writes.
- `packet_port::set_egress_delay`: extra latency on every frame a port sends, for paths
  whose two directions differ.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): none listed.

- Write options on `stream` (decision 0027), counted by `write_options()`; a write after a shutdown fails with `invalid_argument` (was `not_connected`).
- `datagram_socket::endpoint_type` (decision 0026). The contract tests also run the datagram contract over a second address family (IPv4-mapped IPv6 endpoints through an adapter).

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: stream trace tags came from a process-wide counter, so a world's trace hash depended on what ran before it in the process. Tags are now per backend (`io_backend::next_tag`).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Seeded entropy source; `stream::write_owned`.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
