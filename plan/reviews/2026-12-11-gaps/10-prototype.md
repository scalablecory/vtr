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

## Step 2: the parse library and the request head as a kernel

### What landed

- `libraries/core/parse` (header-only): `kernel.hpp` (the vocabulary a kernel is written
  in: `status`, `yield_now`, `available`, `peek`, `distance`, `span_of`, and `find` over
  byte classes, 16-byte SSE2 or NEON blocks over pointers), `seam.hpp` (`seam_iterator`
  and `run_segments`, the wrapper), `testing/check_splits.hpp`, and `testing/lines.hpp`, a
  CR LF line kernel for its own tests, example and benchmark.
- In `http`, beside `head_parser` (file 07 does not say where the HTTP kernel lives):
  `vtr/http/request_parser.hpp` with `request_kernel` (the grammar),
  `request_builder` (the sink that makes a `request_head`) and `request_parser` (the two
  together). The server still parses with `head_parser`.
- The builder follows the owner's directions: a token cut by a seam is copied into the
  request's arena (no `max_head` scratch span), one in a buffer stays a view, and the
  arena is the one `alloc::arena`.
- Equality with `head_parser`: `http_request_parser_test` (14 cases) runs well-formed
  heads, each refusal, the order of refusals, the entries' room and the 435 files of the
  parser fuzz corpus through both, whole and in every two-way split (three-way for the
  short ones) and a byte per buffer, comparing every field of the result and every
  refusal's status and reason. `http_request_parser_fuzz` does the same on fuzzed input
  (whole, two hash-derived cuts, a byte per buffer).
- Adapted from the I/O prototype's ad-hoc branch (`io-prototype`, steps 2 and 4), which
  had built the same and been measured against an older `head_parser`.

### Numbers

`http_bench`, linux-clang (clang 20, optimized), recorded 2026-12-18 on an Intel Core
i7-4810MQ. The head is the benchmark's browser head: 456 bytes, not the 480 its case's
name says. Split: cut in two at each offset in turn, the mean over all 457 offsets.
`head_parser` is fed the first part and then the whole, as a connection buffer grows;
`request_parser` gets two buffers that are not adjacent in memory, a seam. Instructions
from `tools/perf/insn.py` (callgrind, 4,570 iterations: ten passes over the offsets);
wall time the fastest of three runs of `--iterations 457000 --repeat 5` (median of five
each) under the measurement lock at a 1-minute load of 0.86 to 0.87.

| Case | `head_parser` | `request_parser` | change |
|---|---|---|---|
| whole, instructions | 5,713.3 | 5,620.3 | -1.6% |
| split at each offset, instructions | 5,828.8 | 6,039.7 | +3.6% |
| whole, ns | 634.2 | 574.8 | -9.4% |
| split at each offset, ns | 700.6 | 672.5 | -4.0% |

- **Within noise, or better, in wall time**, whole and split. The plan's 763 ns is from
  2026-12-07; today's `head_parser` takes 634.2 ns on the same head.
- **Split, the kernel takes 3.6% more instructions** than `head_parser` split the same
  way, while taking 4.0% less time. `head_parser`'s second call rescans three bytes; the
  kernel's split costs 419 instructions over its whole parse: `run_segments` (96), the
  second `run()` call (62), the value and name steps ending at a buffer's end (74 and 16),
  and the copy of the cut token into the arena (`join_copy` 62, `memcpy`). The seam
  iterator's instantiation runs for 13.
- Against the prototype branch's measurement (an older `head_parser`, 7,627
  instructions), today's `head_parser` is 25% cheaper; the kernel kept pace because its
  entries now grow in place (`arena::extend`) from a first block of at least eight.
- `hello_web` (kvm-x86_64) against main: +0 in every section, 0 symbols differ
  (`footprint.py diff --symbols`): the image parses with `head_parser` and links none of
  the kernel.
- Not measured: the worst single offset (only the mean over every offset).

### Design questions found, and what was chosen

1. **Where the kernel lives.** File 07 says only that `http` joins a split field name. The
   kernel is in `http` (`request_parser.hpp`) over `http`'s own `request_head`, `field`
   and `limits`; `parse` holds no protocol.
2. **The order of refusals.** One pass meets faults in input order; `head_parser`
   refuses by its own order (too large first, then a request-line error, then the entry
   budget, then a field error, then the whole head's checks).
   - Chosen: the kernel records the first error, finishes the head in a per-byte skip
     state and refuses by that order, so the results are equal.
   - Open: whether the replacement keeps that order or refuses at the first error, which
     is simpler and cheaper on bad input but answers some heads with several faults with
     another status. To settle when step 3 replaces `head_parser`.
3. **Field entries.** `head_parser` counts the field lines first and takes one run of
   exactly that many entries; a single pass cannot.
   - Chosen: blocks that double, the first sized from the bytes after the request line
     (between 8 and 16 entries), grown in place with `arena::extend` while they are the
     arena's newest allocation, and by one entry when the doubled block does not fit. A
     whole head under a tight arena needs exactly the room `head_parser` needs.
   - Consequence: a split head's copies come from the same arena, so it needs more room
     than a whole one; under an arena that cannot grow, a split head can be refused (431)
     where `head_parser` would not be. With an arena that takes pages (every server
     composition) this does not arise.
4. **The copies of split tokens.** A token whose pieces are adjacent in memory (a buffer
   fed as it grows) stays a view; otherwise it is copied into the arena, in a run that
   doubles and grows in place while it is the newest allocation. A head within `max_head`
   copies at most four times its bytes.
5. **No slop.** The kernel's scans stop at the end of their buffer (a byte loop for the
   last part block); `head_parser`'s value scan reads into the rest of the head with a
   masked load. File 08's question 4 is not needed for speed here: the kernel is as fast
   whole without it.
6. **`fields_ahead`.** The first entry block's size is a hint the kernel gives only over
   pointers (the bytes after the request line in its buffer); over the seam iterator it
   gives none, and the block takes the smallest size.
7. **Two ways to feed it.** `feed(span, consumed)` for one contiguous buffer that may grow
   (the server's connection buffer today) and `feed(buffers, at)` for a list of buffers
   (a reader's held leases, step 3). `rebase` moves every view when a caller moves the
   bytes (a window carried into the next buffer, or the head copied into the arena).
8. **The benchmark's head is 456 bytes**, not the 480 its name and the plan say.

### Not built in this step

- The kernel over `io::reader` and held leases; the server on it (step 3).
- Kernels for an HTTP/2 frame header and a QUIC integer (file 08's "later").
- The copy-and-recall and carry-into-headroom strategies (the owner chose the seam
  iterator, 2026-12-16).

## Step 3: the io_uring stream on the contract, and the server on it through the adapter

### What landed

- In `uring` (`hal/linux/uring`), beside the byte-stream sockets, which are unchanged:
  - `buffer_ring.hpp`: `buffer_ring`, a provided-buffer ring
    (`IORING_REGISTER_PBUF_RING`). It takes its buffers from a `buffer_pool` once and
    lends a filled one to the reader as a lease, whose release puts it back into the
    kernel's ring under the same id ("recycle on release": the ring holds every buffer no
    reader holds). A receive that finds the ring empty waits for one to come back.
  - `exchange.hpp`: `tcp_exchange_stream`, `io::stream` and `io::abortable`, made from a
    connected `tcp_stream`. A read with nothing queued submits one single-shot
    `IORING_OP_RECV` with `IOSQE_BUFFER_SELECT`; writes are sent from the writer's bytes,
    one `IORING_OP_SEND` at a time in issue order. Its policies use `stream_ops.hpp`'s
    awaiters unchanged.
  - `uring_exchange_test` (17 cases): step 1's `stream_exchange_contract` (13 cases and
    the 3 panics) over loopback, then an idle read holding no buffer, a read waiting on
    an empty ring and served when a buffer comes back, a read canceled while it waits,
    close ending a receive in the kernel, the ring's refusals and its panic when
    destroyed with a lease out. 14 mutation entries, 13 killed, one expected survivor.
- In `http`: `examples/hello_exchange.cpp` and `examples/exchange_listener.hpp`, the
  server unchanged on `tcp_exchange_stream` through `io::stream_as_byte_stream`. curl,
  Python's client, raw pipelining and the smuggling attempt (`http_interop_exchange`) and
  the pipelined client's test (`http_pipeline_interop_exchange`) pass against it.
  `benchmarks/uring_server_bench.cpp` (`http_uring_bench`) runs the server end to end on
  either stream.
- `hello_web` (kvm-x86_64) is unchanged against main (`footprint.py diff --symbols`): no
  image links `uring`.

### Numbers

`http_uring_bench`, linux-clang, recorded 2026-12-18 on an Intel Core i7-4810MQ. One
operation is one keep-alive `GET /` and its 115-byte response, one at a time, the client
(a plain `uring::tcp_stream`) in the same ring and loop: its cost is in both counts. Wall
time: median of 5 under the machine lock, three runs, 1-minute load 0.62 to 0.65.
Instructions: `tools/perf/insn.py`, 5,000 requests, load 0.68. System calls: the ring's
own counts per request (`ring_stats`), both ends.

| Server's stream | ns per request | instructions | `io_uring_enter` | SQEs | CQEs |
|---|---|---|---|---|---|
| `tcp_stream` (today) | 12,937 to 13,038 | 6,246.2 | 2.000 | 4.000 | 4.000 |
| `tcp_exchange_stream` through the adapter | 13,462 to 13,778 | 6,700.2 | 2.000 | 4.000 | 4.000 |

- **Through the adapter: +7.3% instructions, +3.5% to +6.0% time.** The adapter copies
  each received lease into the server's connection buffer, and the exchange stream adds
  its completion handlers; by function the extra is spread (`write_all` through the
  adapter 190, `op_table::complete` 190, the copy). The verdict's "no regression in cost
  per request" is for the server native on the contract, which is not built yet.
- **System calls: unchanged**, 2 enters and 4 SQEs per request for client and server
  together: the single-shot receive with a buffer ring is one SQE as the receive into a
  lease was, and sends stay one each.
- **Memory per idle connection** (32 keep-alive connections waiting in their first read,
  `VTR_HTTP_IDLE=1`): both hold one 16 KiB connection buffer and one ring slot; the
  exchange stream adds its 208-byte state (heap) and holds no buffer-ring buffer. Through
  the adapter the server still reads into its own buffer, so the drop (16 KiB to about
  208 bytes) needs the server native.

### Design questions found, and what was chosen

1. **When a buffer goes back to the kernel.** Decision 0053 says the source refills; it
   does not say when. Chosen: the ring's own lease release puts the buffer back at once,
   under the same id, so the ring never touches the pool after it is made and a waiting
   stream is told then. The cost: a ring's buffers are fixed at its size (entries), taken
   from the pool up front, where the owner's direction is pools that take pages on
   demand; growing it would mean registering a second ring (another group).
2. **Several sends in flight.** Two sends on one socket can be reordered by the kernel
   when the first must wait for room. Chosen: one send at a time, the next submitted from
   the previous one's completion. Linked SQEs would keep the order with several in
   flight, at the cost of a broken chain on a short send.
3. **Ending an operation from an event.** The contract forbids resuming a coroutine
   inside the call that issued or canceled an operation. A read canceled while it waits
   for a buffer, a queued write canceled, and operations pending at close have no
   completion of their own: the stream submits an `IORING_OP_NOP` and ends them from its
   completion. With every slot of the ring taken none can be submitted; the read then ends
   at the next returned buffer (a hazard in the README).
4. **A canceled write the kernel sent whole.** On loopback a send completes before the
   cancel reaches it. Chosen: a write whose token was canceled before the call sends
   nothing (checked at issue); a write canceled later that the kernel took whole is a
   success.
5. **A receive's buffer after close.** A receive that completes with data after close
   puts its buffer straight back; the stream state outlives the handle until its last
   operation in the kernel ended (`new`/`delete`, 208 bytes).
6. **A stream from a connected socket.** `tcp_exchange_stream` takes the descriptor of a
   `tcp_stream` (`release()`), so accept and connect are today's. A listener of its own
   (multishot accept) waits for "accept, connect, listeners ... under the new shape".

### Not built in this step

- The server native on the contract, parsing with `request_parser` over the reader's held
  leases, and with it the reader refill policies (carry, append, adjacent) and the idle
  memory drop.
- Incremental buffer rings (`IOU_PBUF_RING_INC`, the "adjacent" refill; the installed
  kernel header lacks the flag) and multishot receive.
- `seam_iterator`'s pointer fast path for step 2's +3.6% split cost.

## The buffer ring's growth

### What landed

`uring::buffer_ring` takes its buffers from the pool on demand, not all when made (the
owner's direction: pools take pages on demand, limits elsewhere).

- **What the kernel's interface allows.** A provided-buffer ring is registered with a
  number of slots (16 bytes each, up to 32,768), and nothing requires a slot to hold a
  buffer: the kernel picks from the entries between its head and the tail we publish, and
  a buffer id is any 16-bit number. So the ring registers `entries` slots once (the most
  buffers it can hold) and publishes buffers into them as it takes them from the pool. A
  second buffer group is not needed below 32,768 buffers; it would cost a submission
  switching groups and a receive that finds its group empty while the other has buffers.
- **When it takes a buffer.** It keeps `spare` (2 by default) in the kernel's ring: made,
  it takes `spare`; a take that leaves fewer takes one more; a receive that finds the
  ring empty anyway (ENOBUFS, a burst) takes one more and is submitted again. A receive
  waits only when the pool gives none or every slot holds a buffer.
- **When it gives one back.** A released buffer goes back into the kernel's ring while it
  holds fewer than twice `spare`, or while a stream waits; otherwise to the pool, its id
  freed for the next growth. An idle ring holds at most twice `spare` buffers, and a
  steady load takes nothing from the pool per receive (the hysteresis between `spare` and
  twice `spare`).
- Buffer ids' records come in blocks of 64, allocated when the first id of a block is
  used; the table of blocks is one pointer per 64 slots.
- `uring_exchange_test` gained 4 cases (growth and give-back, no spare, a dry pool, ids
  past one block); 12 mutation entries, all killed.

### Numbers

`http_uring_bench`, linux-clang, 2026-12-18, Intel Core i7-4810MQ, 1-minute load 1.31 to
1.50. Base: main at 84242a2b, built in a scratch worktree.

| Server's stream | instructions, base | instructions, now | buffer-ring buffers from the pool, idle |
|---|---|---|---|
| `tcp_stream` | 6,246.2 | 6,246.2 (+0.0%) | none |
| `tcp_exchange_stream` through the adapter | 6,700.2 | 6,723.2 (+0.3%) | 64 (256 KiB) before; 3 (12 KiB) now |

- **+23 instructions a request** on the exchange path: the top-up check in `take()` and
  the counts. Wall time is within noise: 14,479 to 15,114 ns now against 14,386 to
  17,915 ns at base, three alternating runs of `--repeat 5` each under the machine lock
  (`tools/perf/insn.py --iterations 5000` for the instructions).
- **System calls unchanged**: 2 `io_uring_enter`, 4 SQEs and 4 CQEs a request, both ends.
- **Idle**: with 32 idle keep-alive connections the ring holds 3 buffers of 4 KiB from
  its pool, where it held all 64 from the start. Each connection still holds the server's
  16 KiB connection buffer through the adapter, and its 208-byte stream state.
- `hello_web` (kvm-x86_64) against main: no image links `uring`.

## Next

The server native on the contract, with `request_parser`, measured against both rows
above; then the TLS record adapter (file 08's step 5).
