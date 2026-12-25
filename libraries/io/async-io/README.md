# async-io

Status: preview (0.4.0). Freestanding, header-only. Contracts only: no backend, no
scheduler. Decision 0011.

Names: target `vtr::async-io`, include `<vtr/io/...>`, namespace `vtr::io` (decision 0035).

Untrusted input: none
Footprint gate: `async-io_footprint`

## Files

Every header is in `include/vtr/io/`; the library is header-only.

- `concepts.hpp`: the I/O concepts (streams, listeners, datagram sockets, packet and
  block devices, event sources).
- `address.hpp`: MAC, IPv4 and IPv6 addresses and endpoints, the `endpoint` concept,
  their text forms, into a buffer (`format`) or as an object (`text`).
- `block.hpp`: the block-device geometry, write option and shared argument checks;
  `raise_block_failure` and `block_failures`, a converted block device's kinds.
- `cancel.hpp`: `cancel_source`, `cancel_token`, `cancel_registration`.
- `completion.hpp`: `completion<T>`, an operation's status with its buffer, and
  `raise_failures`, a converted awaiter's last step.
- `error.hpp`: `io::error` (an alias of core's `vtr::errc`), `outcome<T>` and its old name
  `result<T>`, the value codes (`is_outcome`, `is_datagram_outcome`,
  `is_accept_outcome`), and `raise_failure` (a code's kind).
- `accept_gate.hpp`: `accept_gate`, what every server's accept loop does after a failed
  accept (`after_failed_accept`, `accept_action`): stop, retry at once, wait for one of
  the server's connections to end or for the listener's wake token (no descriptor free),
  or the counted back-off.
- `accept_loop.hpp`: `accept_loop`, the one accept loop every server runs, over an
  `accept_policy` (the server's admission: a task takes the stream, or it is closed, with
  a reply first for a `replying_policy`), `no_delay`, and `descriptor_wake` (a listener's
  `descriptor_freed()`, waited on for a free descriptor instead of a connection's end).
- `gather.hpp`: the `io::gather` table of a gather write.
- `packet.hpp`: the frame length a packet device sends (`frame_fits`, an 802.1Q or
  802.1ad tag 4 bytes more), a receive's values (`is_packet_outcome`), and
  `raise_packet_failure`, `packet_failures`, `packet_received`, `transmit_failed`: a
  converted packet device's kinds.
- `op_table.hpp`: operation slots with generation IDs for completion-based backends:
  the slot transitions (`detail::op_table_base`, `more` for a multishot operation's
  completions before its last) and the fixed `op_table<Payload, N>`, for a device's
  hardware queue.
- `growing_op_table.hpp`: `growing_op_table<Payload>`, the same transitions over slots in
  chunks from an `op_page_source` (stable addresses, a wholly free chunk given back), for
  a backend whose operations in flight grow with memory (decision 0124).
- `op_queue.hpp`: an `op_table` with its operations in submission order, for a driver
  that serializes them on one bus (the BCM2835 and DesignWare bus drivers).
- `slot_awaiter.hpp`: the awaiter over an `op_table` slot (ownership, cancellation,
  abandonment), and `raising_policy`, a policy whose failures throw.
- `legacy.hpp`: `legacy_stream`, `legacy_listener`, `legacy_stream_source`,
  `legacy_datagram_socket`, `legacy_socket_source`, `legacy_block_device` and their
  helpers: a converted stream, socket or block device in the old form, every failure a
  value, for callers not yet converted.
- `stream_util.hpp`: `write_all`, `send_owned` and `write_all_gather` over any stream.
- `stream.hpp`: decision 0054's `stream` (owned-lease reads, lent writes issued at the
  call and completed in order), `buffer_source` and `abortable`; a prototype beside
  `byte_stream`, which keeps working unchanged.
- `stream_ops.hpp`: `lent_write`, `lease_read`, `write_list` and the `read_awaiter` and
  `write_awaiter` a `stream` implementation builds on through an issue and cancel policy:
  issue at the call, the token, the abandon panic.
- `reader.hpp`: `io::reader`, the contiguous window a parser sits on over any `stream`
  (`fill`, `need`, `until`, `consume`, `take`), and `reader_stats`. The default `carry`
  policy uses received buffers; `reader<S, append>` retains a caller-supplied lease,
  allowing a bounded window larger than the stream's buffers. Append copies received
  bytes into that window and retains its storage across consumption and take operations;
  a take that exceeds the source's copy capacity returns `no_buffer_space`.
- `send_ring.hpp`: `io::send_ring`, one lease used as a ring of slices lent to
  outstanding writes.
- `stream_adapters.hpp` (bodies in `detail/stream_adapters_impl.hpp`):
  `byte_stream_as_stream` and `stream_as_byte_stream`, each concept over the other.
- `timer.hpp`: the timer service protocol clients need, and `pause_until`.
- `within.hpp`: `within`, a limit for any call that takes a token, whose `canceled` at the
  limit is `timed_out` (decision 0243).
- `no.hpp`: which results are a "no" (`is_answer`, `can_say_no`), for a limit and a race;
  `outcome_of`, where a result keeps its code (decision 0252).
- `link_change.hpp`: `link_change`, which waits until a network card's cable is plugged in
  or pulled out, for any `link_device` (decision 0246).
- `testing/report.hpp`: result reporting for the contract suites and
  `VTR_CONTRACT_THROWS`.
- `testing/stream_contract.hpp`, `testing/datagram_contract.hpp`,
  `testing/packet_contract.hpp`, `testing/segmentation_contract.hpp`,
  `testing/block_contract.hpp`, `testing/clock_contract.hpp`: the contract suites every
  implementation's tests run.
- `testing/socket_source_contract.hpp`, `testing/stream_source_contract.hpp`: the suites
  for sources of fresh datagram sockets and of TCP connections.
- `testing/listener_contract.hpp`: the suite of a listener's queue (connections no accept
  waits for kept and taken in order; a canceled accept losing none), run over the native
  stack's listener and uring's plain and multishot ones.
- `testing/stream_exchange_contract.hpp` (cases in `testing/detail/stream_exchange_cases.hpp`):
  the contract suite of `stream`, with its panic cases.
- `testing/scripted_stream.hpp`: a byte-stream test double driven one operation at a time.
- `testing/failing.hpp`: I/O objects whose every operation fails at once, to test that a
  retry loop suspends on failure (`failing_block_device` and `failing_packet_device`
  among them).
- `testing/thrown.hpp`: `thrown`, `kind_of` and `name_of`, a caught failure's kind as a
  value a test records in its handler and checks (or prints) after it.

## Public API
The headers in `## Files` state each contract; start at `vtr/io/concepts.hpp` (the
stream, listener, datagram, packet-device, block-device and event-source concepts, and
the write options of decision 0027) and `vtr/io/error.hpp` (`io::error`, `result<T>`).

- Listeners and datagram sockets name their endpoints as `endpoint_type` (decision
  0026), so the concepts and the contract suites hold for any address family.
- The block device's durability model (decision 0051) is in the concept's comment.
- `abortable_stream` refines `byte_stream` with `abort() noexcept`: the peer's reads fail
  with `connection_reset`, never end of stream (TCP's reset; decision 0096 item 19, for
  the HTTP server's response whose handler threw after its head). Native TCP, io_uring's
  TCP socket and the simulated stream have it; the contract's `abort_resets_peer` and
  `abort_before_read` cases are no-ops for a stream without it.
- The contract suites in `vtr/io/testing/` are run by every implementation's tests
  (the table under "Implementations"); the segmentation suite by virtio-net,
  `uring::segmenting_tap_device` and netstack's test `offload_port`; the socket and
  stream source suites by `dns_test` (native stack) and `uring_test` (kernel sockets).
- `testing/scripted_stream.hpp` is a test double, not an implementation of the
  contract.
- The `stream` prototype (decision 0054, phase 11b): the simulator's `exchange_stream`
  implements it natively and passes `testing/stream_exchange_contract.hpp`; the suite
  also passes on `sim::stream` through `byte_stream_as_stream`, and the byte-stream
  suite on `exchange_stream` through `stream_as_byte_stream` (`simulation_exchange_test`).
  No library uses it yet.
- Example: `examples/async_io_example.cpp`.

## Ownership and lifetime
An operation owns the lease passed to it until terminal completion and returns it in the
completion. Destroying a suspended awaiter abandons the operation; the backend keeps the
buffer until it is really done with it. Late completions for a freed and reused slot are
detected by generation and ignored.

### Errors

Decision 0096 item 4 decides, for each concept's operations, what throws a
`vtr/core/failure.hpp` kind and what stays a value; `concepts.hpp` states it at each
concept, with the class (4.n) behind each choice. In short:

| Concept | Values (in the completion or outcome) | Throws |
|---|---|---|
| every operation | `canceled` (4.5), `no_buffer_space` (4.4) | |
| `byte_stream` read, write, `write_owned`, `write_gather` | bytes; 0 at end of stream (4.2) | `connection_failure` (reset, aborted, timed out: 4.6); `state_conflict` (`closed`) pending at `close()`, after it, or a write after the shutdown (R10); `invalid_argument`; `io_failure` |
| `byte_stream::shutdown_write()` | returns `void` | `state_conflict` (`closed`) on a closed stream |
| `stream` read, write (`stream.hpp`) | a lease, empty at the end; a write's `outcome<void>` | as `byte_stream`'s; an abandoned or second outstanding read, or an operation abandoned while outstanding, panics |
| `reader` fill, need, until; take | `false`/0 at the end or at `max`; `take`'s `no_buffer_space` | `invalid_argument` for a size over the stream's buffer size or an empty delimiter; the stream's |
| `send_ring::room` | the room | `invalid_argument` for 0 or more than the ring |
| `byte_stream_as_stream` read, write | a read's `no_buffer_space` when the source is empty | B's kinds; `connection_failure` (`connection_aborted`) behind a write cut partway; `io_failure` when B's write takes nothing |
| `stream_as_byte_stream` construction; read, write | as `byte_stream`'s | construction: `std::bad_alloc` for stable state; operations: `invalid_argument` for a read lease with no room; `state_conflict` (`closed`); S's exceptions, including a cached shutdown exception |
| `stream_listener::accept` | the stream; `closed` (the listener's end, 4.2); `connection_aborted`, `connection_reset` (R3) | `io_failure` |
| `datagram_socket` receive, send | info, size; ICMP-derived `connection_refused`, `host_unreachable`, `network_unreachable` (4.3, forgeable) | `invalid_argument` (`message_too_long`); `state_conflict` (`closed`); `io_failure` |
| `packet_device` receive, `try_transmit` | size; a malformed frame is delivered (4.3); `message_too_long` for a frame longer than the lease (4.3) | `io_failure` once the device failed, the code kept (`not_connected` for a removed USB function); `state_conflict` (`closed`) once stopped; `invalid_argument` for a frame it cannot carry (`frame_fits`: an 802.1Q-tagged frame of the MTU fits) or a lease it cannot use (`raise_packet_failure`) |
| `block_device` read, write, flush | bytes | `invalid_argument` (`invalid_argument`: range, size, alignment; `unsupported`); `state_conflict` (`read_only`, `closed`); `io_failure` for every device fault, the code kept (`timed_out`, `not_connected`: `raise_block_failure`) |
| `timer_service`, clocks, memory providers | success or `canceled`; `now()` is `noexcept`; a provider's empty form (4.4) | nothing |
| opening (bind, listen, connect, a device's start) | | `state_conflict`, `invalid_argument`, `connection_failure`, `io_failure` |

A failure leaves the awaiter's `await_resume` after the operation's lease went back to its
pool: the guarantee is basic (the object stays valid; a stream or socket that failed is
closed by its owner, `close()` and destruction being `noexcept`). `raise_failure` gives a
code its kind (item 10), `raise_failures` applies a predicate to a completion, and a
`slot_awaiter` policy that declares `outcome` throws through them (`raising_policy`).

The transition: every implementation is converted, and the contract suites check the
thrown kinds of each. `byte_stream` still accepts `shutdown_write()` returning
`io::result<void>`, the form `legacy_stream<S>` gives its unconverted callers;
`converted_stream` is the concept that refuses it. The simulated devices are converted; `simulation`'s `legacy::stream` and `legacy::datagram_socket` keep the old form
for callers not yet converted. `legacy.hpp` is the streams' and datagram sockets'
conversion boundary until their callers convert (13j's E9): `legacy_stream<S>`,
`legacy_listener<L>`, `legacy_stream_source<Src>`, `legacy_datagram_socket<S>` and
`legacy_socket_source<Src>` derive from a converted stream, listener, socket or source and
catch each thrown `vtr::failure` at `await_resume`, returning its code; a failed
operation's lease comes back empty (the converted operation released it while throwing),
and a write after the shutdown reports `closed`. `legacy_open` and `legacy_connect` do the
same for opening (`legacy_open` of a socket gives its legacy form). A legacy socket's
`set_ttl`, where `S` has one, returns a refusal's code rather than throwing it. Packet
devices need no legacy form: `try_transmit` was already `io::outcome<void>`, and
netstack's `attach_device` and receive loops are their callers' conversion boundary.

Block devices are converted (memory, virtio-blk, NVMe, SD, io_uring's `block_file`): a
device's policy derives from `block_failures`, whose `raise` is `raise_block_failure`, so
a device's own codes (`timed_out`, `not_connected`, ...) are `io_failure` rather than the
network kinds `raise_failure` gives them. `check_block_range`, `check_block_read` and
`check_block_write` return the refusal's code rather than throw: they run inside a
`noexcept` `await_suspend`, and the awaiter raises it. `legacy_block_device<D>` is the
block devices' conversion boundary for FAT, exFAT and partitions until 13j's E9: it
derives from `D` (built in place, `D`'s constructors inherited) and returns a thrown
failure's code; a borrowed lease comes back as it went in (its storage, offset and size),
a pooled one empty. `converted()` gives the converted device, for the contract.

## Cancellation
A `cancel_token` request makes the operation finish early with `error::canceled`; callbacks
only ask the backend to stop, they never resume coroutines. Cancellation is not reclamation.
`within` cancels at a limit, and ends when the call has ended: a call that ignores its
token makes it wait.

## Concurrency
Single core; no atomics.

## Implementations
| Interface | Linux | No OS | Simulated |
|---|---|---|---|
| Stream | `uring` TCP | native TCP (`netstack`) | `simulation` stream |
| Datagram | `uring` UDP | native UDP (`netstack`) | `simulation` datagram |
| Packet device | `uring` TAP | `virtio` net | `simulation` port |
| Clock | `uring` monotonic clock | x86-64 TSC (platform) | `simulation` virtual clock |
| Memory provider | `allocators-hosted` | x86-64 UEFI (platform) | `simulation` faulty provider |
| Block device | `uring` `block_file` | `virtio` blk | `block` `memory_device` |

## Not supported

- Discard (TRIM), write zeroes and zoned block devices.
- IPv6 zones (`fe80::1%eth0`): one interface, so a link-local address needs none.
- Cross-core cancellation or completion: multicore (phase 7) gives each
  core its own I/O backend and keeps tasks on one core, so an operation is started,
  canceled and completed on the same core.

## Limits and frames
- Fixed limits: an `op_table<N>` holds N operations in flight (a device queue's depth); a
  backend refuses the next with `no_buffer_space`. A `growing_op_table` holds as many as
  its page source gives chunks for (up to 2^32 - 1 slots), refusing the next at once when
  the source gives none. Generations (32 bits per slot) detect stale completions; a
  completion delayed across 2^32 reuses of its slot would match, which no backend's
  completion latency comes near. A chunk given back and taken again starts its slots'
  generations above every one it handed out.
- Allocation: `op_table` none; `growing_op_table` takes 16 KiB chunks and a directory of
  them (doubled from four entries) from its page source as slots are needed, and gives a
  chunk back when it is wholly free, keeping one spare (never inside `for_each_live`).
  Operations own the caller's leases.
- Frames: operations are awaiters and take none; so is `pause_until` (the service's sleep
  awaiter), and so is `within`, which holds the call's awaiter, a deadline and a
  `cancel_source`; a task that is its call has the frame that a task has. `link_change` is
  a coroutine of one frame. `write_all` and `send_owned` are coroutines of one frame each
  (from the allocator passed as `std::allocator_arg, a`, its type a template argument,
  else the default pool).
- The `stream` prototype: `stream_ops.hpp`'s awaiters and `reader::fill` take no frame;
  `reader::need` and `reader::until` are a frame each (the default frame allocator);
  `byte_stream_as_stream` drives its writes from one detached frame per run of queued
  writes; `reader::take` of part of the window copies into a buffer of the stream's
  source. Logical writes larger than a lease use chunks; partial completions advance
  the logical span, and only the final region receives its flush/shutdown option. The
  default carry reader's window is at most one source buffer. Append
  retains a caller-supplied bounded buffer; it copies received bytes and every take,
  returning `no_buffer_space` if the source cannot provide a large enough copy.
- `stream_as_byte_stream` allocates stable state at construction. The presentation,
  each native read/write awaiter, and the internal shutdown driver retain it; native
  awaiters are destroyed before their references release S. Moves transfer the
  presentation. Close/abort/destruction can finish before native terminal events.
  The first shutdown uses a task and detached starter from the default frame pool;
  frame allocation failure follows that pool's panic policy. Constructor state
  allocation failure throws `std::bad_alloc`.
  A known shutdown failure transfers once into the first newly issued operation's
  completed result; completed-unawaited drop behavior is unchanged. In-flight operations
  consume their own native terminal result first. Native failure or EOF takes precedence
  and leaves the shutdown failure for a later operation or repeated `shutdown_write`.
  A successful read retains received bytes before observing a shutdown failure, so a
  subsequent read retrieves them. After close, native terminal results are preserved
  without observing shutdown failure; new operations fail with `closed`. Close and
  destruction never throw. An unobserved exception remains stored until the final
  state reference releases it, even after close prevents shared-cache observation.

## Timers: arming cannot fail
`timer_service` (`vtr/io/timer.hpp`) is `now()`, `sleep_until(at, token)` and a
`deadline(service, source, at)` that cancels `source` at `at`. Since decision 0093 a
service arms every timer it is given (the executor's heap is intrusive, its links in the
sleeping frame or the deadline object): a sleep always waits until `at` or its token,
and a deadline always bounds what it guards. The concept no longer has `deadline::active()`.

`pause_until(service, at, token)` is the wait after a failure: every retry loop
(accept, receive, send, acquire, a periodic poll) suspends there on each failure, so a
failure never turns into a spin on the single core. It ends at `at` or on cancellation
with no result; the caller checks its token. It is a thin awaiter over the service's
sleep, with no frame of its own. `backoff_until` and the `timer_room_service` concept
are gone: they existed only to wait for room in a full heap, and `pause_until`'s yield
when no timer could be armed went with them (decided 2026-12-13, decision 0093; one
name kept, `pause_until`, since the two are now the same wait).

Every caller of the wait after a failure in `libraries/`, `hal/` and `examples/`
(2026-12-13; tests are not listed). Each wait ends at its instant or its token; what
the table records is what the loop does next.

| Caller | What the wait paces |
|---|---|
| HTTP/1.1 and HTTP/2 servers' accept backoff | a failed accept classed `back_off` (`accept_backoff`), until stop |
| web-app's HTTPS and bulk accept loops | the same, until stop |
| mDNS responder | the pool-empty wait (at most 1 s at a time) and the wait after a receive error, until stop |
| DHCPv4 and DHCPv6 `wait_out` | every wait: after a failure, retransmission, T1/T2, probe, initial delay; until stop. A refused timer once made the wait for T1 return at once (2.3 million renewals in the virtio twin's two minutes of a full heap); the twin now checks at most two renewals across a shortage |
| DNS resolver `wait_out` | the receive wait of an attempt; a lookup is `attempts` rounds over the servers |
| NTP client `run`/`run_named`, `full_client` | the poll interval; a canceled token ends the run |
| NTP client's receive `wait_out` | the receive wait of an attempt |
| NTP server's and QUIC adapter's `back_off` | socket errors, doubling to 1 s, until stop |
| SD card's busy poll (CMD13 after a write) and power-up poll (ACMD41) | each poll period, bounded by `write_limit` and the init limit |
| `ecm_device`, `hid_keyboard`, LAN95xx's reader | the notification or report period after a failed read, until stop |
| `usb::recovery` supervisor | its check period and `retry_period` after a failure, until stop |
| LAN95xx PHY and register reset polls | each poll, bounded by the reset limit |
| `examples/https` and `hq` serve-until polls (20 ms), `examples/https`' sim poll | until done |

## Verification

- `tests/async_io_test.cpp`: cancel callbacks run once and in order; stale completions
  rejected by generation; an abandoned slot keeps its buffer until terminal completion; a
  multishot slot pending across its completions, a late one for a reused slot stale;
  the slot awaiter inline, deferred, canceled and abandoned; addresses; `pause_until`
  suspends on the service's sleep, passes its instant and token through and ends on expiry
  and cancellation alike, with no frame of its own ("pause_until is the service's sleep").
  `executor_test` runs it on the executor ("pause_until waits out every period").
  `raise_failure`'s kind for every code, the value codes of each operation,
  `raise_failures`, and a converted slot awaiter throwing a completion's and a submit's
  failure with the slot and lease released while canceled and the operation's own values
  stay values. `tests/async_io_growing_table_test.cpp` (7 cases, in `async_io_test`): the
  growing table holds nothing until used, grows past a chunk with stable slots, gives a
  wholly free chunk back keeping one spare, matches no stale id from a given-back chunk,
  refuses at once when its source gives none, defers give-back during a walk, and returns
  held leases at destruction. `tests/async_io_accept_gate_test.cpp` (8 cases, in
  `async_io_test`): the classification of failed accepts; a stop ending the loop
  uncounted; a peer's abort retried at once; no descriptor free waiting, with no timer,
  for a connection's end, which wakes every loop of the server, or for a wake token
  given instead, which a connection's end does not fire; memory and descriptors
  with none open pausing for the back-off; a stop during a wait. The mutation specs, each
  killed, are in `tests/mutations.json` (the executor's `tests/mutations.json` holds the
  `pause_until` one with `executor_test`).
- `tests/async_io_within_test.cpp` (17 cases, in `async_io_test`): `within` in time, at the
  limit and in spite of it; the program's token before, after and without the limit; a
  code in an `expected`, in its error, in a completion and beside a type; a `bool`, an
  optional and nothing; a task, its exception, a move-only result, `within` inside
  `within`, and a waiting task destroyed; and `no.hpp`'s rule for each kind of result.
  `async_io_within_refused_0` to `_3`: a result that cannot say no, or an error without
  `timed_out`, does not compile and says why.
- `tests/async_io_link_change_test.cpp` (3 cases, in `async_io_test`): `link_change` tells
  the next change, ends at its token, and throws for a card that is gone.
- The contract suites run against every implementation in the table above, in each
  implementation's own tests. The block contract (`vtr/io/testing/block_contract.hpp`)
  writes from a lease whose data starts 4 KiB into its storage (`write_offset`), and
  checks that flushed and FUA writes survive a power cut that loses every unflushed
  write (`flush_durable`) on fixtures that can cut the power (`lose_unflushed()`: the
  simulated device; elsewhere the case passes without checking). On a converted fixture
  a refused request must throw `invalid_argument` with the lease back in its pool and
  the device serving the next one, and a failed device (`fail_device()`) must throw
  `io_failure` (`failed_device_throws`). `async_io_legacy_test` covers
  `legacy_block_device` and `failing_block_device`.
- The `stream` prototype: `tests/async_io_stream_test.cpp` (over the
  test-driven `tests/queue_stream.hpp`) covers `stream_ops.hpp` (a write placed at the
  call, failure kinds against values, a token canceled before the call, local read
  cancel, close, the abandon panics pending and ended-unresumed), `send_ring` (wrap,
  `room()` waits and throws) and `reader` (the join policies, `until()` across a seam and
  at `max`, `need()`, `take()`, append storage retention, prefilled windows, held
  remainders and cancellation). `tests/async_io_adapters_test.cpp` (27 cases) covers
  `byte_stream_as_stream` over `testing/scripted_stream.hpp` (order, short writes, a
  write failed partway or whole, a write taking nothing, cancel, the empty source, the
  panics, including pending reads dropped before awaiting, and completed unawaited
  reader-slot reuse) and `stream_as_byte_stream` (leftover, early throws, lent writes,
  terminal shutdown ownership through close/abort/moves/destruction, native handle
  retention, synchronous completion, native issue exceptions, consume-once shutdown
  failure observation, native error/EOF precedence, retained input and postclose results).
  `tests/async_io_adapter_allocation_test.cpp` (2 cases, separate executable) injects
  scalar state-allocation refusal, checks retry and counts one stable allocation freed
  after the final native awaiter, plus two shutdown frames allocated and freed through
  `default_pool`. Its replacement global allocation functions affect only that executable.
  Their mutations are in `tests/mutations.json`; three defensive lines keep their
  mutants (`"expect": "survives"`, the reason in each `why`). The contract suite runs in
  `simulation_exchange_test`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py async_io_bench`.

| Benchmark | ns/op |
|---|---|
| op slot allocate, abandon, complete | 10.9 |
| cancel register and unregister | 4.9 |
