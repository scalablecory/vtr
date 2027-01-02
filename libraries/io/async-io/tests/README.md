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
- `async_io_adapters_test.cpp` (26 cases): `byte_stream_as_stream` over
  `testing/scripted_stream.hpp` (order, short writes, a write failed partway or whole, a
  write taking nothing, cancel, the panics, including pending reads
  dropped before awaiting, and completed unawaited reader-slot reuse) and
  `stream_as_byte_stream` (leftover, early throws, lent writes, terminal shutdown
  ownership through close/abort/moves/destruction, native handle retention, synchronous
  completion, native issue exceptions, consume-once shutdown failure observation, native
  error/EOF precedence, retained input and postclose results).

`async_io_adapter_allocation_test.cpp` (1 case) is an executable of its own: it counts one
stable allocation freed after the final native awaiter, plus two shutdown frames allocated
and freed through `default_pool`. Its replacement global allocation functions affect only
that executable.

`async_io_received_pieces_test.cpp` (8 cases): who gives a filled buffer back and when,
with parts taken and blocks that an operation still writes to; and 300 random orders of
calls beside a plain string.

## The receive window

`async_io_receive_window_test.cpp` (26 cases): growth to twice what is consumed in a round
trip, and none for a sender that isn't held back, a slow reader or a rare one; the steps
down, the quiet time, a program's largest window; what is worth a packet; the ends of
TCP's and QUIC's numbers; what counts as a round trip; bytes behind a gap; a peer beyond
the edge; and 300 random lives, each call compared with the same calculation in numbers
that never wrap, on a clock that does.

`async_io_receive_window_trial.cpp` (5 cases) prints uploads of 100 MB in virtual time.
`upload_model.hpp` is a model of a TCP sender, not vtr's TCP: slow start and Reno's
halving, every segment acknowledged by its number, a queue without a limit at the sender,
no lost ACKs. "1 %" loses every hundredth segment at random; "goes on" is a sender that
doesn't slow down for that, as BBR wouldn't. MB/s, and MB for what lay unread; the best
fixed window is the smallest of 64 KiB, 256 KiB, ... 64 MiB within 1 % of the fastest.
Seed 1, 2027-01-01, the same on every preset.

A reader that keeps up (what lies unread there waits for a lost segment):

| Line | Round trip | Lost | Fixed 16 KiB | Follows | Best fixed | Unread, follows | Unread, best |
|---|---|---|---|---|---|---|---|
| 100 Mbit/s | 1 ms | none | 12.50 | 12.50 | 12.50 (64 KiB) | 0.00 | 0.00 |
| 100 Mbit/s | 1 ms | 1 % | 9.29 | 11.51 | 11.51 (64 KiB) | 0.04 | 0.04 |
| 100 Mbit/s | 1 ms | 1 %, goes on | 10.14 | 12.38 | 12.38 (64 KiB) | 0.04 | 0.04 |
| 100 Mbit/s | 20 ms | none | 0.73 | 12.36 | 12.38 (256 KiB) | 0.00 | 0.00 |
| 100 Mbit/s | 20 ms | 1 % | 0.62 | 1.06 | 1.06 (64 KiB) | 0.11 | 0.06 |
| 100 Mbit/s | 20 ms | 1 %, goes on | 0.67 | 12.17 | 12.25 (1 MiB) | 0.51 | 0.51 |
| 100 Mbit/s | 150 ms | none | 0.10 | 10.57 | 11.14 (4 MiB) | 0.00 | 0.00 |
| 100 Mbit/s | 150 ms | 1 % | 0.09 | 0.14 | 0.14 (64 KiB) | 0.11 | 0.06 |
| 100 Mbit/s | 150 ms | 1 %, goes on | 0.10 | 9.77 | 10.86 (16 MiB) | 3.71 | 3.71 |
| 1 Gbit/s | 1 ms | none | 14.43 | 124.54 | 124.56 (256 KiB) | 0.00 | 0.00 |
| 1 Gbit/s | 1 ms | 1 % | 10.79 | 21.05 | 20.95 (64 KiB) | 0.11 | 0.06 |
| 1 Gbit/s | 1 ms | 1 %, goes on | 11.84 | 123.10 | 122.58 (256 KiB) | 0.26 | 0.26 |
| 1 Gbit/s | 20 ms | none | 0.73 | 98.73 | 106.34 (4 MiB) | 0.00 | 0.00 |
| 1 Gbit/s | 20 ms | 1 % | 0.63 | 1.07 | 1.07 (64 KiB) | 0.11 | 0.06 |
| 1 Gbit/s | 20 ms | 1 %, goes on | 0.68 | 88.41 | 103.32 (16 MiB) | 4.95 | 4.95 |
| 1 Gbit/s | 150 ms | none | 0.10 | 30.75 | 43.74 (64 MiB) | 0.00 | 0.00 |
| 1 Gbit/s | 150 ms | 1 % | 0.09 | 0.14 | 0.14 (64 KiB) | 0.11 | 0.06 |
| 1 Gbit/s | 150 ms | 1 %, goes on | 0.10 | 21.77 | 39.44 (64 MiB) | 26.04 | 37.01 |

The other readers. With "1 %" both are as fast as the best fixed window to 0.01 MB/s from
20 ms on: there the losses are the limit, not the window. The best window for a reader
that stops takes in all that comes meanwhile; the one that follows loses that second.

| Line | Round trip | Lost | 5 MB/s: follows | Best fixed | Unread, follows | Unread, best | Stops 1 s: follows | Best fixed | Unread, follows | Unread, best |
|---|---|---|---|---|---|---|---|---|---|---|
| 100 Mbit/s | 1 ms | none | 5.00 | 5.00 (64 KiB) | 0.07 | 0.07 | 11.12 | 12.50 (16 MiB) | 0.13 | 12.50 |
| 100 Mbit/s | 20 ms | none | 4.99 | 4.99 (256 KiB) | 0.10 | 0.16 | 11.03 | 12.38 (16 MiB) | 0.50 | 12.50 |
| 100 Mbit/s | 20 ms | 1 %, goes on | 4.63 | 4.96 (256 KiB) | 0.21 | 0.24 | 10.92 | 12.25 (16 MiB) | 1.04 | 12.39 |
| 100 Mbit/s | 150 ms | none | 4.71 | 4.81 (1 MiB) | 0.75 | 0.58 | 9.70 | 11.14 (16 MiB) | 3.75 | 12.50 |
| 100 Mbit/s | 150 ms | 1 %, goes on | 4.21 | 4.78 (4 MiB) | 1.76 | 3.45 | 9.03 | 10.86 (16 MiB) | 5.75 | 14.23 |
| 1 Gbit/s | 1 ms | none | 5.00 | 5.00 (64 KiB) | 0.07 | 0.07 | 55.50 | 71.28 (64 MiB) | 0.25 | 50.00 |
| 1 Gbit/s | 20 ms | none | 4.98 | 4.99 (256 KiB) | 0.08 | 0.16 | 50.18 | 64.92 (64 MiB) | 5.00 | 50.00 |
| 1 Gbit/s | 20 ms | 1 %, goes on | 4.50 | 4.98 (256 KiB) | 0.21 | 0.25 | 47.40 | 63.83 (64 MiB) | 7.59 | 49.74 |
| 1 Gbit/s | 150 ms | none | 4.66 | 4.81 (1 MiB) | 0.69 | 0.58 | 23.96 | 34.65 (64 MiB) | 26.35 | 50.00 |
| 1 Gbit/s | 150 ms | 1 %, goes on | 4.01 | 4.78 (4 MiB) | 1.59 | 3.46 | 18.24 | 32.79 (64 MiB) | 25.70 | 49.60 |

A peer on 1 Gbit/s at 1 ms that answers late, and so looks far away:

| Reader | Answers after | MB/s | Largest window, MB | Most unread, MB |
|---|---|---|---|---|
| keeps up | at once | 124.54 | 0.25 | 0.00 |
| keeps up | 100 ms | 44.62 | 25.27 | 0.00 |
| keeps up | 500 ms | 10.24 | 36.62 | 0.00 |
| 5 MB/s | at once | 5.00 | 0.07 | 0.07 |
| 5 MB/s | 100 ms | 4.83 | 0.94 | 0.45 |
| 5 MB/s | 500 ms | 3.85 | 4.94 | 2.45 |
| stops 1 s | at once | 55.50 | 0.25 | 0.25 |
| stops 1 s | 100 ms | 31.85 | 25.27 | 25.27 |
| stops 1 s | 500 ms | 9.38 | 59.97 | 18.30 |

A sender that pauses by itself: what the window takes for the round trip, over the true
one (1.00 is right, and it is never less), and the largest window, beside that of a window
that was told the true one. On 100 Mbit/s at 1 ms, where 64 KiB take 5 ms to come, a
steady sender too is measured at 5.09, with a window of 127 KB; the other rows there are
much like these (at most 1.45 from 100 KB on).

| 1 Gbit/s, round trip | Writes | Pauses, on average | Measured / true | Largest window, KB | Told, KB |
|---|---|---|---|---|---|
| 1 ms | 10 KB | 1 ms | 5.43 | 155 | 66 |
| 1 ms | 10 KB | 5 ms | 22.71 | 156 | 66 |
| 1 ms | 100 KB | 5 ms | 1.70 | 386 | 247 |
| 1 ms | 1 MB | 5 ms | 1.01 | 253 | 250 |
| 20 ms | 10 KB | 20 ms | 5.14 | 193 | 66 |
| 20 ms | 10 KB | 100 ms | 22.30 | 157 | 66 |
| 20 ms | 100 KB | 100 ms | 1.11 | 294 | 365 |
| 20 ms | 1 MB | 100 ms | 1.00 | 2654 | 2651 |
| 150 ms | 10 KB | 150 ms | 4.88 | 145 | 66 |
| 150 ms | 10 KB | 750 ms | 10.72 | 131 | 66 |
| 150 ms | 100 KB | 750 ms | 1.00 | 317 | 317 |
| 150 ms | 1 MB | 750 ms | 1.00 | 3857 | 3857 |
| 1, 20, 150 ms | without end | none | 1.00 to 1.01 | 253, 5003, 37503 | 250, 5000, 37500 |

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
