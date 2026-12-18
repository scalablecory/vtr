# The I/O prototype: write-up

The prototype of [08-next-steps.md](08-next-steps.md), "The I/O prototype", step by step:
what was built, what was measured, and where the design in files 05 to 07 and decision
0054 was unclear or could not be built as written. Each section is one step of the
table there.

## Step 1: the contract, the reader, the send ring, the adapters

### What landed

In `libraries/io/async-io/include/vtr/io/`, beside `byte_stream` (which is unchanged):

- `stream.hpp`: the `stream`, `buffer_source` and `abortable` concepts, the contract in
  the header comment.
- `stream_ops.hpp`: `lent_write`, `lease_read` and the read and write awaiters. An
  implementation supplies a policy (`issue`, `cancel`); the awaiters keep the rules once:
  issue at the call, the cancel token, the abandon panic.
- `reader.hpp`, `send_ring.hpp`, `stream_adapters.hpp`, and the rewritten contract suite
  `testing/stream_exchange_contract.hpp`.

In `libraries/io/simulation/`: `sim::exchange_stream`, the contract-native simulated
stream. `sim::stream` (the byte stream every network test uses) is unchanged.

The suite has 13 cases and 3 panic cases. It passes on `exchange_stream` (also with writes
cut into random pieces under a receive queue of 3) and on `sim::stream` through
`byte_stream_as_stream`. The old byte-stream suite passes on `exchange_stream` through
`stream_as_byte_stream`. The equivalence holds in both directions.

The two cases file 08 names:

- **No byte touched after completion** (`untouched_after_completion`). Two writes are
  outstanding together. Each buffer is overwritten as soon as its write completes, while
  the reader runs. The reader must still see the original bytes.
- **An abandoned operation panics** (`abandoned_write`, `abandoned_read`; and
  `second_read`). An operation counts as outstanding until its coroutine has resumed,
  not only until the stream ended it. Destroying one that ended but was not yet resumed
  panics too (async-io's "an abandoned operation panics, ended or not").

### Numbers

`tools/perf/insn.py` (callgrind instructions per operation, 2,000 iterations, the load
not counted) on `simulation_bench`, linux-clang. Recorded 2026-12-18 on an Intel Core
i7-4810MQ, 1-minute load average 0.80. One operation is one 1 KiB transfer: a write
awaited on one end, then reads of it on the other, through one simulator event. Both
forms lend the writer's bytes without copying them into a pool buffer: the byte stream a
borrowed lease, the stream a span. The reader is given pool buffers.

| Benchmark (`simulation stream: 1 KiB transfer, ...`) | instructions per operation |
|---|---|
| `sim::stream native` (the old byte stream) | 3280.7 |
| `exchange_stream native` (the new contract) | 1332.2 |
| `sim::stream through byte_stream_as_stream` | 3762.4 |
| `exchange_stream through stream_as_byte_stream` | 1687.2 |

- **Old against new natively: 59 % fewer instructions.** Most of the difference is in
  the old simulated stream itself, not in the contract.
  - `sim::stream` copies each write into a `std::deque<std::byte>` and out again, and
    allocates and frees per transfer (`malloc`, `free`, `_int_free`: 522 instructions).
  - `exchange_stream` copies the lent bytes once, straight into the reader's buffer.
  - So the old-against-new figure measures the simulators more than the contracts. A
    native TCP stream (step 3) is where the contract's cost is measured.
- **The write adapter costs 481.7 instructions a transfer (+14.7 %).**
  - The pump coroutine runs `pump` and `issue` (119 and 92 instructions).
  - Its frame is allocated per run of queued writes: one per transfer here, since each
    write is awaited before the next.
- **The read adapter costs 355.0 (+26.6 %).** That is the copy from the stream's lease
  into the caller's lease, and its awaiter.
- **Read and write separately.** The brief asked for each separately; they were not
  measured separately. Each transfer is one write and its read, joined by one simulator
  event, and a write-only loop is not possible on either stream:
  - `exchange_stream` stops a writer at its receive queue's bound;
  - `sim::stream` only queues.
  The by-function split (`--by-function`) attributes the adapters' cost above. The
  per-operation figures are for the pair.
- Wall time (`--quick`, the same machine) is not the claim: 610, 282, 614 and 337 ns.

### Design questions found, and what was chosen

1. **When a read is issued.** Decision 0054 places writes at the call. It does not say
   when a read is issued.
   - Chosen: reads are issued at the call too, so one awaiter type serves both.
   - Consequence: a read that completes and is then dropped unawaited loses its data.
     Dropping an outstanding operation panics, but a completed one does not.
   - Open: whether a completed, unawaited read should panic as well. That needs the
     awaiter to know whether it was ever awaited.
2. **A read with no buffer.** Decision 0053 says a read with no buffer available waits
   for one; it does not fail.
   - `exchange_stream` does that: delivery retries a latency later, counted in
     `no_buffer`.
   - `byte_stream_as_stream` cannot: it takes the buffer at the call, from a source with
     no wait operation (`buffer_source` has only `try_acquire`). It completes the read
     with `no_buffer_space`, a value.
   - Open: an awaitable acquire on `buffer_source` (file 05's `io::acquire`), or the
     adapter polling.
3. **The adapter's writes.**
   - A byte stream takes one write at a time. `byte_stream_as_stream` therefore queues
     writes and drives them from one detached coroutine frame per run of writes.
   - A write cut partway (cancel or failure after some bytes left) breaks the output.
     The writes behind it end with `connection_aborted`, and so do later ones, since
     what follows would not join the cut bytes.
   - `exchange_stream` does the same and shows it to the peer as a reset after the bytes
     it received.
   - Decision 0054 says a canceled write is "canceled with nothing sent or sent whole".
     A cut write is neither, and the record does not say what follows one.
4. **The reader's window is at most one buffer.**
   - `need()` and `until()` refuse a size over the stream's buffer size with
     `invalid_argument`.
   - File 07 leaves growth past a buffer to the arena (the owner's direction: arenas grow
     beyond their buffer through the heap). The reader has no arena yet, so a head
     longer than a buffer cannot be parsed through it.
5. **`take()` copies a part.** Handing out part of the window without a copy needs
   0053's counted parts (`lease::split_front`, step 6). Until then a partial `take()`
   copies into a buffer of the source, counted in `reader_stats::taken_copies`.
6. **The `stream` concept does not require movability.**
   - `exchange_stream` is movable, being a handle to backend-owned state.
   - `byte_stream_as_stream` is movable only while idle.
   - A stream whose operations link into it cannot move while one is outstanding. The
     concept leaves that to each type.
7. **`lent_write::stream_word`.** The simulator needs a per-write arrival time. Rather than
   a template parameter on `lent_write`, it has one word the stream may use. A native
   stream (TCP's sequence number of the write's end) would use it too; to be confirmed in
   step 3.
8. **`stream_as_byte_stream` changes when operations start.** Through it a byte-stream
   read or write is issued at the call, not at the await. Dropping one before awaiting it
   therefore panics, where a byte stream allows it. The old suite never does that, so it
   passes, but a byte-stream caller that does would not.

### Not built in this step

- From files 05 and 06: `io::acquire`, `acquire_region`, `any_stream`, `read_into`,
  `drained` and `abort(code)`.
- `send_ring` has one producer. Several writers (a hole file 08 lists) are not handled.

## Next

Step 2: the `parse` library (kernel helpers, the seam iterator, `check_splits`) with the
HTTP/1.1 request head as a kernel, measured against today's parser.
