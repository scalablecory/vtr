# simulation

Status: preview (0.4.0). Hosted-only: portable code, but uses the standard library
heap and containers.

Names: target `vtr::simulation`, include `<vtr/sim/...>`, namespace `vtr::sim` (decision
0035).

**[How to use it](USAGE.md)**: search a thousand seeds for the run that goes wrong, repeat
it, take the memory away, and cut a connection into pieces.

Deterministic simulation for tests: a virtual clock, seeded randomness and simulated
devices with latency and faults. The same seed and inputs produce the same event trace,
so a failure reproduces exactly. The devices implement the async-io contracts through
the same op-table ownership machinery as the io_uring backend.

- a search over seeds: a test names what must be true, and gets the first seed that breaks
  it, with the story of that run, message by message;
- a world of totally ordered events with a replayable trace hash, and its clock, which
  stands still between events or moves on at each reading;
- simulated byte streams (their pipe of any size, their cable in or out), datagram
  networks and Ethernet segments;
- allocation failure injection for memory providers, and a page source that refuses on a
  schedule for a twin's pools.

## Files

- `include/vtr/sim/search.hpp`, `src/search.cpp`: `search`, which gives a test its runs,
  one for each seed, on a thread of its own, and says what it found.
- `include/vtr/sim/test_bench.hpp`, `src/test_bench.cpp`: `test_bench`, a run's world with
  a clock, devices, a network, an executor and the loop that turns them.
- `include/vtr/sim/trial.hpp`, `src/trial.cpp`: `trial`, a run's seed, rules and story,
  for a test that has a world of its own, such as `sim_network`'s.
- `include/vtr/sim/buffers.hpp`: `buffers`, a pool that can be out.
- `include/vtr/sim/world.hpp`: `world`, `rng`, `virtual_clock`, and `watcher`, who hears
  of each message.
- `src/world.cpp`: scheduling and running due events, waiting (the blocking source),
  `run(task, limit)` and the trace hash.
- `include/vtr/sim/doorbell.hpp`: `doorbell`, which wakes a task at an event of the world,
  for `sync::mailbox` and `sync::workers` in a simulation.
- `include/vtr/sim/backend.hpp`: `io_backend` (the op table), the slot result encoding,
  and `raising_ops` (a device policy in the form whose failures throw).
- `include/vtr/sim/stream.hpp`: stream pairs, `stream` and `legacy::stream`, and `cable`,
  which a test pulls out.
- `include/vtr/sim/exchange_stream.hpp`: `exchange_stream` and `make_exchange_pair`,
  connected ends under decision 0054's `stream` (async-io's `stream.hpp`): reads take
  the end's own buffers, writes are sent from the writer's lent bytes, each end's receive
  queue bounded (`exchange_config`).
- `src/exchange_stream.cpp`: the exchange ends' state, delivery, cancel and close.
- `include/vtr/sim/devices.hpp`: datagram networks and sockets (`datagram_socket`,
  `legacy::datagram_socket`), Ethernet segments and packet ports; includes the two above.
- `src/devices.cpp`: the simulated devices' operations, delivery and faults.
- `include/vtr/sim/memory.hpp`: `faulty_provider` and `faulty_allocator`.
- `include/vtr/net/testing/sim_network.hpp`: `net::testing::sim_network`, simulated hosts
  each running `netstack`'s stack on one Ethernet segment, driven by one executor (it
  links netstack and executor, so it lives here, in the hosted component, rather than in
  netstack). Each host's frame, receive and TCP pools are `paged_buffer_pool`s over its
  own `faulty_allocator` (`basic_sim_host::pages`), so a test refuses a host pages, and
  `basic_sim_network::page_limit` starts new hosts with a page limit. With its second
  parameter, `After`, each host's receive loop calls the network's `input_hook` after each
  frame (`net::receive_loop`'s `after`); by default there is no member and no call.
- `include/vtr/net/testing/stop_sweep.hpp`: `sweep_stops` and `sweep_events`, which stop a
  protocol's `run`, or let something happen to it, at every moment of a scenario on
  `sim_network`, and look at what it leaves and whether it runs again.

API: `vtr/sim/search.hpp` (`search`, with `test_bench` or `trial` for the test's
parameter), `vtr/sim/world.hpp` (`world`, an `io::blocking_event_source` an executor can
be driven by; `rng`; `virtual_clock`), `vtr/sim/devices.hpp` (`stream` pairs,
`datagram_network`, `ethernet_segment` and their ports, each fault a field of its config)
and `vtr/sim/memory.hpp` (`faulty_provider`, which over a `paging_provider` also refuses
huge pages and decommits; `faulty_allocator`, an allocator of the family that refuses runs
with a seeded probability, after a count or beyond a page limit until `recover()`,
counting the runs and pages it holds: decision 0113 item 11). Each header's comments are
the reference.

Untrusted input: none
Footprint gate: `simulation_footprint`

## Ownership, cancellation, allocation

A test-only library, hosted, and it allocates freely. The world owns its event queue
(`std::function` callbacks on the heap); devices own their queued frames and messages.
Operations go through the same op table design as the real backends, so an operation owns
its lease until terminal completion, an abandoned read keeps its buffer, and a late
completion for a reused slot is ignored, exactly as with io_uring and virtio (the lifetime
suite checks it). A run is single-threaded and deterministic: no wall clock and no OS
randomness. `search` makes one thread and does all its runs there, one after another,
while its caller waits. When a run breaks a rule, that thread stops where it is and sleeps
until the program ends, with everything that the run holds: nothing is unwound below tasks
that still wait. A search in which every run was good leaves nothing.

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
| `world::run`, `sim_network::run` | `out_of_space` (`no_space`) when the frame that starts the task is refused; the task is destroyed unstarted |
| `packet_port` receive, `try_transmit` | `io_failure` after `fail()`; `try_transmit`: `invalid_argument` for an empty frame or one over the MTU and header |

The guarantee is basic: a stream or socket stays closeable, and `close()`, `abort()` and
destruction are `noexcept`. `legacy::stream`, `legacy::make_stream_pair` and
`legacy::datagram_socket` are the same devices in the form from before the decision (every
code a value, `bind` and `shutdown_write()` returning `io::result`); `legacy::stream` is
`io::legacy_stream<stream>` and `legacy::datagram_socket` derives from
`io::legacy_datagram_socket<datagram_socket>` (async-io's `legacy.hpp`: a failure's lease
comes back empty, a write after the shutdown is `closed`): the callers' tests that use
them (http, http2, ntp, quic) move to the converted form as phase 13j's E8 and E9 items
convert those libraries, and the legacy form goes with the last.

## Limits and frames

None of its sizes is fixed: the event queue's callbacks, stream buffers and the objects
`make` creates come from the heap. Its operations are awaiters over its op table and take
no coroutine frames (`world::run` drives the task it is given; it is not a coroutine).

## Known hazards

- **A search says nothing of the seeds that it did not run,** and its runs are only as
  different as the test makes them: read "N of them differ" and in how many each event
  came. With `VTR_SEED` set it runs that seed alone, and with `VTR_SEEDS=301-30000` those
  instead of its own, and says so. A search in which no run reached a `must()` or turned
  the loop fails; a `CHECK` that holds is not seen.
- **What a test's function refers to outlives a broken run.** The run stays where it
  stopped, so a search is given copies, or objects that live as long as the program. A
  pool is made in the test's function: one that is outside and lent to it panics as a leak
  when it goes, after the story is printed.
- **A static or a global makes the same seed another run.** A search runs a broken seed
  once more and says so when it does something else, or does not end (it waits 3 s and 20
  times what the first took); a seed that holds is run once.
- **A panic ends the program, not the run.** It says the seed (a handler of `SIGABRT`, for
  as long as the search lasts; one from before is not called meanwhile). AddressSanitizer
  ends a program without that signal: with `ASAN_OPTIONS=abort_on_error=1` its report has
  the seed too. A crash says no seed.
- **A pool that a test destroys while its tasks still hold leases panics as a leak.**
  Until `run()` has ended the tasks, that is the test's order and no leak; the text says
  so. The same after `try_run()` has left a task, which `run()` ends too.
- **A loop of your own over `world::wait` can spin:** `wait` with no event and no deadline
  returns at once. `exec::run` panics there and says what waits (`world::stalled`), and
  `world::run` returns false; a hand-written loop checks `pending_events()`.
- **The clock stands still while code runs:** code that reads it twice and needs both
  readings to agree passes here and fails or spins on a machine. A test of such code calls
  `virtual_clock::move_at_each_reading`; then its checks of times leave room for the steps.
- **`who_waits` knows the devices, not the tasks.** Tasks that wait for each other, for an
  event, a queue or a `when_all`, are only counted, and only those of
  `executor::spawn`. Beside a source that tells no `next_deadline()` nothing is
  concluded, and a world in which nothing can happen still spins.
- **A receive given an empty lease does not fail:** it waits, takes the next datagram,
  truncated to nothing, and the datagram is lost. Check each lease from a pool first.
- An `ethernet_segment` is a hub: every frame visits every port (each filters by MAC),
  O(ports) per frame.
- A `stream` has no backpressure unless `stream_config::capacity` gives it one: a write
  completes at once and its bytes wait in the peer's receive buffer, which grows without
  bound, and a read erases from its front (O(buffered bytes)). A test that writes much more
  than it reads grows memory and slows.
- **A `stream` closed with bytes written as `io::more` and nothing after them panics**,
  by `close()` or its destructor, and says how many: on a real stream they could stay
  behind. End with a write that has another level, with `io::end` or with
  `shutdown_write()`; a test that breaks off between two writes calls `abort()`. Nothing
  is owed after a write that was stopped, while one waits for room, to an other end that
  is gone, or when an exception takes the stream along. `exchange_stream` does not look.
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

## Not supported

- Freestanding builds (it uses the hosted heap and containers; it is a test library).
- Modelling CPU time: virtual time only advances while every task waits, so code runs in
  zero virtual time.
- Wall-clock pacing (a simulation runs as fast as the host does).

## Verification

Each device passes async-io's contract suite for its concept, ideal and with its faults,
and `faulty_provider` and `faulty_allocator` theirs. The same seed gives the same trace.
Abandoned operations, late completions and exhausted pools have cases of their own, and
the stop sweeps find each fault of a toy run at its moment. A world in which nothing can
happen names each operation that waits, for every kind of device. A search stops at the
first bad seed, and its story is compared whole; that the story changes no draw is checked
by the hashes of twelve traces. The examples' outputs
are tests too, and every network test in the repository runs on this library, the
simulated M1 composition (`m1_sim*`) included. What each file covers and where its
mutations are is in `tests/README.md`.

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
