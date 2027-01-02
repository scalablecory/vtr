# Changelog: simulation

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `sim::stream` is an `io::receive_stream` (`wait`, `data`, `consume`, `take`). Each
  delivery is a piece of its own, and what was consumed is overwritten.
  `io_backend::received_held()` says how many bytes of buffers hold what arrived.
  Usage guide unchanged: its examples read by lease.
- Changed: a reset that comes after the peer's end leaves the reader that end, as over
  TCP; the next write fails as before.
  Usage guide unchanged: no example resets after an end.
- Changed: `tcp_rx_buffer` of `net::testing::sim_network` is `tcp_largest_window`: a
  simulated host holds received bytes in buffers of a pool (decision 0297).
  Usage guide unchanged: no example sets it.
- Added: `net::testing::full_card`, a network card with few places in front of a simulated
  host's, which refuses frames with `no_buffer_space`. The simulated ports say whether they
  have room (`io::bounded_packet_device`).
  Usage guide unchanged: its tests need no full card.
- Changed: `sim::test_bench` and `net::testing::sim_network` sleep as `exec::event_loop`
  does now: after the first pass in which no source had anything and no task is ready
  (decision 0016, amendment).
  Usage guide unchanged: a test sees the same times.
- Fixed: a `stream` that closed after a write was refused with `connection_reset` panicked
  over an earlier `io::more` when the peer's end had not arrived yet. Such a write ends
  the promise, as the peer's end does.
- Fixed: a write with `io::end` on a `sim::exchange_stream` whose token was requested
  before the call ended the output, though it was `canceled`.
- Changed: `write_options()`, `peer_write_options()` and `option_counts` are
  `write_modes()`, `peer_write_modes()` and `mode_counts`, which counts `more`, `write`,
  `flush` and `ended` (decision 0293).
  Usage guide unchanged: its tests count no writes.
- **Changed: a `stream` that is closed or destroyed while bytes written with `io::more`
  wait for a write without it panics** and says how many (decision 0293). Until then they
  stand in `world::who_waits()` and in the panic of a world where nothing can happen. New
  hazard: "A `stream` closed with bytes written as `io::more` and nothing after them
  panics".
- New: `stream_config::holds_more`: such bytes stay at the writer's end until a write
  without `io::more`, an end or a full pipe lets them go.
  Usage guide unchanged: it is for a test of who writes with `io::more`.
- New: `packet_port::tx_places` and `tx_in_flight`, as the network cards have them that
  the cores of a machine share.
  Usage guide unchanged: a network under test calls them, no test does.
- New: `datagram_socket::receive_waiting`, as the sockets of Linux have it
  (`io::waiting_datagram_socket`).
  Usage guide unchanged: a server under test calls it, no test does.
- New: `sim::doorbell` (`doorbell.hpp`), with which a program that has a `sync::mailbox` or
  `sync::workers` runs in a simulated world (decision 0283).
  Usage guide unchanged: sync's guide shows such a program and its test.
- `sim::search(seeds, test)`: a test names what must be true (`must`, `always`, or the
  harness's `CHECK`), and gets the first seed that breaks it, with the story of its run.
  `VTR_SEED=n` runs that seed alone and tells its whole story. `sim::test_bench` is a
  world with a clock, a network and an executor in it, and the loop that turns them;
  `sim::trial` the same without the world, for a test that has one (decision 0275).
- `VTR_SEEDS=301-30000` runs a search over those seeds, on past the ones that break a
  rule: three stories, and the list of the broken seeds.
- `sim::buffers`: a pool that a test can make refuse.
- `datagram_network::config()`: the weather can change while a test runs.
- `world::watch`: a `watcher` hears of each message that the world's networks carry, and
  what became of it where it came. No draw and no trace depends on it.
- Known hazards (README): A search says nothing of the seeds that it did not run.
- Known hazards (README): What a test's function refers to outlives a broken run.
- Known hazards (README): A static or a global makes the same seed another run.
- Known hazards (README): A panic ends the program, not the run.
- Known hazards (README): A pool that a test destroys while its tasks still hold leases
  panics as a leak.
- `stream_config::capacity`: a write to a peer that does not read waits, as a socket's
  does. `stream_config::through` and `sim::cable`: a cable that a test pulls out, and
  while it is out nothing arrives. Without either a stream is as it was, its trace too.
  Usage guide unchanged: a test of a program with sockets takes both from the network that
  it runs on.
- `virtual_clock::move_at_each_reading(step)`: each reading is `step` later than the time that
  passed, as a real clock is, for a test of code that reads the time twice; `readings()`
  counts them, so a loop that spins shows. Off unless called.
- Known hazards (README): The clock stands still while code runs.
- `USAGE.md`, a guide with four programs that ctest runs: a search that finds the bad
  evening, the repaired shop, one without memory, and a connection in pieces.
  `simulation_example` is gone, and `simulation_pizza` takes its place in the footprint
  gate.
- `exec::run` over a world in which nothing can happen any more panics, where it ran for
  ever. The message has the seed, the time, the spawned tasks still alive, each device
  operation that waits and since when, and the last trace record. `world::who_waits()`
  gives the operations alone, `world::stalled()` is what the loop calls.
- `world::run` and `sim_network::run` throw `out_of_space` when there is no memory to
  start their task. `world::run` returned false, as for a deadlock.
- Known hazards (README): A loop of your own over `world::wait` can spin.
- Known hazards (README): `who_waits` knows the devices, not the tasks.
- Known hazards (README): A receive given an empty lease does not fail.
- Added: `vtr/net/testing/stop_sweep.hpp`, sweeps that stop a protocol's `run`, or let
  something happen to it, at every moment of a scenario on `sim_network`. A timer that a
  stopped run leaves armed fails the sweep.

- `sim::faulty_provider` over a `paging_provider` is one too (decision 0205 item 11): it
  refuses huge pages with a seeded probability (the run comes in the smallest pages) and,
  on request, every decommit, and counts both. Its draws for `allocate` are unchanged.

- Removed (decision 0124): the selected typed exchange ends (`selected_exchange.hpp`,
  `detail/selected_exchange_impl.hpp`) and their tests, and the source-bound adapter
  cases over `sim::stream`.

- `sim::exchange_stream` (`exchange_stream.hpp`, `make_exchange_pair`): the simulator's
  stream under decision 0054's contract (phase 11b's prototype), its receive queue bound
  and receive buffers from a source of each end's own. `sim::stream` is unchanged.
- `sim::faulty_allocator<A>` (decision 0113 item 11): an allocator of the family over `A`
  that refuses runs with a seeded probability, after a count or beyond a page limit until
  `recover()`, and counts the runs and pages it holds. A simulated host's frame and
  receive pools are `paged_buffer_pool`s (they were `fixed_buffer_pool<2048, 256>`s) and,
  with its TCP pools, take slabs from the host's own `faulty_allocator`
  (`basic_sim_host::pages`); `basic_sim_network::page_limit` sets each new host's limit.
  New hazard: a simulated host's pools grow until memory runs out.

- A simulated host's stack leases its connections' buffers from two `paged_buffer_pool`s
  (`basic_sim_host::tcp_rx`, `tcp_tx`) of its configured sizes, where it held a
  `tcp_memory` vector (netstack's `tcp_pools`, decision 0113 item 8).
- `vtr/net/testing/sim_network.hpp` (simulated hosts on the native stack) moves here from
  netstack's tests, so tests and twins of other components include it; simulation now
  depends on netstack and executor.

- `datagram_socket` is one class, converted only; `legacy::datagram_socket` derives from
  `io::legacy_datagram_socket<datagram_socket>` (13j E8 Datagrams).
  `datagram_config::refuse_unbound` (default off): a datagram to an endpoint nobody bound
  gives its sender `connection_refused` on its next receive, once, so the datagram
  suite's `icmp_error_is_value` runs here and the `datagram_values` mutation is killed.

- `stream` is one class again (no `basic_stream<bool>`), converted only; `legacy::stream`
  is `io::legacy_stream<stream>` and `legacy::make_stream_pair` wraps the pair (13j E8
  Streams). A read into a lease with no spare room throws `invalid_argument` (it waited,
  then read nothing); a write after the shutdown throws `state_conflict` (`closed`),
  which was `invalid_argument`.

- Breaking: the devices throw their failures (decision 0096 item 4, as async-io's
  `concepts.hpp` states it). `stream` (now `basic_stream<true>`, in `stream.hpp`):
  `connection_failure` for a reset, `state_conflict` (`closed`) on a closed end and for a
  write after the shutdown, `shutdown_write()` returns `void`. `datagram_socket`
  (`basic_datagram_socket<true>`): `bind` returns the socket and throws `state_conflict`
  (`address_in_use`); a closed socket's operations throw `state_conflict`. `packet_port`:
  `fail()`, after which receives and transmits throw `io_failure`; `try_transmit` throws
  `invalid_argument` for an empty frame or one over the MTU. `legacy::stream`,
  `legacy::make_stream_pair` and `legacy::datagram_socket` keep the old form for callers
  not yet converted. `close()` is `noexcept`.
- `io_backend`, `op_payload`, `encode` and `decode` moved to `backend.hpp`, with
  `raising_ops`; `devices.hpp` still includes everything.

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
