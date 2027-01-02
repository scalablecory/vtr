# simulation tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/io/simulation/tests/mutations.json`),
those of the search and its story in `search_mutations.json`; each killed. `doorbell.hpp`
is tested by sync's `sync_machines_test`, and its mutations are in
`libraries/core/sync/tests/mutations.json`.

- `simulation_search_test.cpp` (`simulation_search_test`, 28 cases): a good search's
  counts; the first bad seed, and it again; whole stories, short and cut; the rules that
  hold unasked (stuck, spinning, late, a task that ignores `closing()`, `run()` twice,
  late or never); `after`, `when` and `always`; the harness's checks in a run and after
  it; what a panic, an exception and a pool destroyed too early say; `VTR_SEED`; what a
  search leaves; the weather's bounds; `buffers`.
- `simulation_asked_test.cpp` (`simulation_asked_test`, 35 cases): nothing that a test
  asks for is left out in silence. A search that asks for nothing; `always()` and `when()`
  at the first thing that happens and at the last, under a loop of the test's own, and
  after `run()`; a search without a seed; a `VTR_SEED` that is none; a `VTR_SEEDS` that is
  no range, a good range, one with four broken seeds, with too many, with one whose repeat
  does not end, up to the last number, and with a panic in it; a static that makes a
  seed another run, or keeps its repeat from ending; a task that `try_run()` leaves, and
  `run()` ends; a handler of `SIGABRT` with three arguments (not on Windows); what a
  report says of runs that it cannot compare; the story before a leak's panic (not on
  Windows); checks in a child process of a run.
- `simulation_refused.cpp` (`simulation_refused_0` to `_6`): what the compiler refuses: a
  test that returns something or is a coroutine, a coroutine in `after()` or `when()`, and
  weather that is chosen and not used.
- `simulation_story_test.cpp` (`simulation_story_test`, 12 cases): TCP, UDP, ICMP, ARP and
  other frames in words, over IPv4 and IPv6; a frame for one card and for all; a message
  that is dropped where it comes, was never sent, is for nobody or is still on its way; a
  connection older than the story; two copies and one between them; a world that the test
  brought; and `fixed_traces.hpp`'s twelve hashes, watched and not.
- `contracts_test.cpp` (`simulation_contracts_test`): the stream (ideal and with chunked
  deliveries and partial writes; a stream whose waiting read is ended by many writes
  beside it is found, by one case alone), datagram (IPv4 and mapped IPv6 endpoints),
  packet, clock (standing still, and moving at each reading), memory-provider and entropy
  contracts, every fixture converted (the thrown kinds and the leases back in the pool);
  `stream::abort()` read by the peer before and after the reset arrived; a port
  unreachable (`refuse_unbound`) a value on the next receive, once; `faulty_provider`
  against the paging contract, its huge pages granted and refused, and its refused
  decommit; `faulty_allocator`'s refusals after a count, beyond its page limit and by a
  seeded probability, and its recovery.
- `simulation_pipe_test.cpp` (`simulation_pipe_test`, 21 cases): the stream contract with
  a bounded pipe; the write levels' contract with `io::more` held, in a bounded pipe too,
  and not held, its refusal of a stale list and of a flush that waits; what lets held
  bytes go, and that a full pipe does; the panic of a stream closed or destroyed with a
  promise open, and each way that owes nothing, a write that the peer's end refused before
  that end arrived among them; writes that wait for room, are stopped
  there, or fail when an end closes; a cable that is pulled out, plugged in in the moment
  that something arrives, and pulled out again before anything passed.
- `simulation_receive_test.cpp` (`simulation_receive_test`, 4 cases): the receive contract
  with whole and cut deliveries, in a pipe without a bound, a small and a large one; the
  stream contract over it by `io::read_by_lease`; what was consumed overwritten; and the
  panics.
- `lifetime_test.cpp` (`simulation_lifetime_test`): completion inline and during
  suspension, abandonment, late completions; the same seed
  gives the same trace and another seed differs, and a stream's trace does not depend on
  what ran earlier in the process.
- `simulation_exchange_test.cpp` (`simulation_exchange_test`, 20 cases): async-io's
  `stream` contract suite and its panic cases on `exchange_stream`, also with writes cut
  at random under a queue of 3; the suite on `stream` through `byte_stream_as_stream`, and
  the byte-stream suite on `exchange_stream` through `stream_as_byte_stream`; the queue
  bound stopping a writer, replay from a seed, and
  `io::reader` finding a head's end across buffers cut at random;
  `exchange_config::valid`.
- `simulation_stop_sweep_test.cpp` (`simulation_stop_sweep_test`, 8 cases): the sweeps
  find each fault of a toy run, at its moment.
- `simulation_stall_test.cpp` (`simulation_stall_test`, 5 cases): `exec::run` over a world
  in which nothing can happen panics with the seed, the time and what waits; also when no
  device is involved, and beside a stack without a deadline, but not beside a source that
  tells none. `who_waits` has a line for each kind of device's operation, until it ends or
  its backend goes.
