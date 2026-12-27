# async-io's tests

`async_io_test` is one executable of these sources:

- `async_io_test.cpp`: cancel callbacks run once and in order; stale completions rejected
  by generation; an abandoned slot keeps its buffer until terminal completion; a multishot
  slot pending across its completions, a late one for a reused slot stale; the slot
  awaiter inline, deferred, canceled and abandoned; addresses; `pause_until` suspends on
  the service's sleep, passes its instant and token through and ends on expiry and
  cancellation alike, with no frame of its own ("pause_until is the service's sleep").
  `executor_test` runs it on the executor ("pause_until waits out every period").
  `raise_failure`'s kind for every code, the value codes of each operation,
  `raise_failures`, and a converted slot awaiter throwing a completion's and a submit's
  failure with the slot and lease released while canceled and the operation's own values
  stay values.
- `async_io_growing_table_test.cpp` (7 cases): the growing table holds nothing until used,
  grows past a chunk with stable slots, gives a wholly free chunk back keeping one spare,
  matches no stale id from a given-back chunk, refuses at once when its source gives none,
  defers give-back during a walk, and returns held leases at destruction.
- `async_io_accept_gate_test.cpp` (8 cases): the classification of failed accepts; a stop
  ending the loop uncounted; a peer's abort retried at once; no descriptor free waiting,
  with no timer, for a connection's end, which wakes every loop of the server, or for a
  wake token given instead, which a connection's end does not fire; memory and
  descriptors with none open pausing for the back-off; a stop during a wait.
- `async_io_within_test.cpp` (17 cases): `within` in time, at the limit and in spite of
  it; the program's token before, after and without the limit; a code in an `expected`,
  in its error, in a completion and beside a type; a `bool`, an optional and nothing; a
  task, its exception, a move-only result, `within` inside `within`, and a waiting task
  destroyed; and `no.hpp`'s rule for each kind of result. `async_io_within_refused_0` to
  `_3`: a result that cannot say no, or an error without `timed_out`, does not compile and
  says why.
- `async_io_link_change_test.cpp` (3 cases): `link_change` tells the next change, ends at
  its token, and throws for a card that is gone.
- `async_io_must_test.cpp` (5 cases): `must` gives the value with its buffer, throws the
  codes that a plain await returns once the buffer went back, lets the request's own
  failure through, and waits as the request does, also for one that cannot be moved.
- `async_io_legacy_test.cpp`: `legacy_block_device` and `failing_block_device`.
- `async_io_stream_test.cpp`, over the test-driven `queue_stream.hpp`: the `stream`
  prototype's `stream_ops.hpp` (a write placed at the call, failure kinds against values,
  a token canceled before the call, local read cancel, close, the abandon panics pending
  and ended-unresumed), `send_ring` (wrap, `room()` waits and throws) and `reader` (the
  join policies, `until()` across a seam and at `max`, `need()`, `take()`, append storage
  retention, prefilled windows, held remainders and cancellation).
- `async_io_adapters_test.cpp` (27 cases): `byte_stream_as_stream` over
  `testing/scripted_stream.hpp` (order, short writes, a write failed partway or whole, a
  write taking nothing, cancel, the empty source, the panics, including pending reads
  dropped before awaiting, and completed unawaited reader-slot reuse) and
  `stream_as_byte_stream` (leftover, early throws, lent writes, terminal shutdown
  ownership through close/abort/moves/destruction, native handle retention, synchronous
  completion, native issue exceptions, consume-once shutdown failure observation, native
  error/EOF precedence, retained input and postclose results).

`async_io_adapter_allocation_test.cpp` (2 cases) is an executable of its own: it injects
scalar state-allocation refusal, checks retry and counts one stable allocation freed after
the final native awaiter, plus two shutdown frames allocated and freed through
`default_pool`. Its replacement global allocation functions affect only that executable.

The contract suites in `vtr/io/testing/` run against every implementation in the README's
table, in each implementation's own tests. The block contract writes from a lease whose
data starts 4 KiB into its storage (`write_offset`), and checks that flushed and FUA writes
survive a power cut that loses every unflushed write (`flush_durable`) on fixtures that can
cut the power (`lose_unflushed()`: the simulated device; elsewhere the case passes without
checking). On a converted fixture a refused request must throw `invalid_argument` with the
lease back in its pool and the device serving the next one, and a failed device
(`fail_device()`) must throw `io_failure` (`failed_device_throws`). The `stream` contract
suite runs in `simulation_exchange_test`.

The guide's examples are tests too: `async_io_first_runs`, `async_io_rude_runs` and
`async_io_greet_test_runs` compare what they print with their `.out` files, and
`async_io_greet_test` is the footprint gate's consumer (`async-io_footprint`).

The mutation specs, each killed, are in `mutations.json` (the executor's
`tests/mutations.json` holds the `pause_until` one with `executor_test`); three defensive
lines of the adapters keep their mutants (`"expect": "survives"`, the reason in each
`why`).
