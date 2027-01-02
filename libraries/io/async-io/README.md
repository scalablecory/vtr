# async-io

Status: preview (0.4.0). Freestanding, header-only. Contracts only: no backend, no
scheduler. Decision 0011.

Names: target `vtr::async-io`, include `<vtr/io/...>`, namespace `vtr::io` (decision 0035).

The vocabulary that every I/O backend shares and every protocol is written against:
streams, listeners, datagram sockets, packet and block devices as concepts, with their
errors, cancellation and time limits. A protocol written for `io::byte_stream` runs on
io_uring, on the native stack with no operating system and in the simulator. It has no
sockets, devices or scheduler of its own. [USAGE.md](USAGE.md) shows it in use.

- The I/O concepts, each with what throws and what stays a value (decision 0096 item 4).
- `io::more`, `io::write` and `io::flush`: whether the layer below may hold a write's bytes,
  passes them on, or sends them to the wire now; `io::end` marks the last (decision 0293).
- `write_all`, `send_owned` and `write_all_gather` over any stream.
- `cancel_source` and `cancel_token`; `within`, a limit for any call that takes a token,
  whose `canceled` at the limit is `timed_out` (decision 0243).
- `pause_until`, the wait after a failure; `accept_loop` and `accept_gate`, the one accept
  loop every server runs.
- MAC, IPv4 and IPv6 addresses and endpoints, with their text forms.
- Operation tables with generation IDs for completion-based backends.
- Contract suites in `vtr/io/testing/`, which every implementation's tests run, and
  test doubles (`scripted_stream`, `failing.hpp`).
- The `stream` prototype of decision 0054 (owned-lease reads, `reader`) and
  adapters between it and `byte_stream`; no library uses it yet.

API: start at `vtr/io/concepts.hpp` (the stream, listener, datagram, packet-device,
block-device and event-source concepts) and `vtr/io/error.hpp` (`io::error`,
`outcome<T>`); `vtr/io/stream_util.hpp`, `vtr/io/within.hpp`, `vtr/io/cancel.hpp` and
`vtr/io/address.hpp` are what a protocol calls.

Untrusted input: none
Footprint gate: `async-io_footprint`

## Files

Every header is in `include/vtr/io/`; the library is header-only.

- `concepts.hpp`: the I/O concepts (streams, listeners, datagram sockets, packet and
  block devices, event sources).
- `write_mode.hpp`: `io::more`, `io::write`, `io::flush` and `io::end`, what a write says
  to the stream, and `write_mode`, the byte that carries it.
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
- `waiting.hpp`: `waiting_datagram_socket`, a datagram socket that also hands out what has
  already come, many datagrams for one call and without a wait (`receive_waiting`).
- `sends_together.hpp`: `together_datagram_socket`, a datagram socket whose sends cost
  less when several are on their way at once.
- `whole_datagrams.hpp`: `whole_datagram_socket`, a datagram socket that can be told never
  to cut a datagram into fragments, for who looks for the largest one that a path takes.
- `rounds.hpp`: `gives_rounds`, timers that let the tasks that are ready run once, so that
  a server of many streams waits for what they write before it sends a short packet.
- `receive_window.hpp`: `receive_window`, how much a peer may send ahead of its reader,
  for a protocol with a window of its own (decision 0297): 44 bytes, no I/O.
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
- `receive_stream.hpp`: `receive_stream`, the concept of receiving by `wait`, `data`,
  `consume` and `take`, with `arrival`, what a wait says; `read_by_lease`, which makes a
  byte stream's `read` of them (decision 0297); and `drop_received`, for who closes.
- `received_pieces.hpp`: `received_pieces`, the filled buffers of a stream that its reader
  has not consumed, for a `receive_stream` over a system's sockets: each buffer carries
  its own link and its count of holders, and a join makes a block with room behind it, or
  moves a short rest in front of what came next.
- `receive_wait.hpp`: `receiving` and its awaiter `receive_wait`, the waiting half of such
  a stream, which the two of Windows share: who waits for how much, and what resumes them.
- `stream_adapters.hpp` (bodies in `detail/stream_adapters_impl.hpp`):
  `byte_stream_as_stream` and `stream_as_byte_stream`, each concept over the other.
- `timer.hpp`: the timer service protocol clients need, and `pause_until`.
- `within.hpp`: `within`, a limit for any call that takes a token, whose `canceled` at the
  limit is `timed_out` (decision 0243).
- `no.hpp`: which results are a "no" (`is_answer`, `can_say_no`), for a limit and a race;
  `outcome_of`, where a result keeps its code (decision 0252).
- `must.hpp`: `must`, a request whose failure ends the task: every code is thrown, also
  those that a plain await returns, and `finished<T>` is what comes back (decision 0265).
- `link_change.hpp`: `link_change`, which waits until a network card's cable is plugged in
  or pulled out, for any `link_device` (decision 0246).
- `testing/report.hpp`: result reporting for the contract suites and
  `VTR_CONTRACT_THROWS`.
- `testing/stream_contract.hpp`, `testing/datagram_contract.hpp`,
  `testing/packet_contract.hpp`, `testing/segmentation_contract.hpp`,
  `testing/block_contract.hpp`, `testing/clock_contract.hpp`: the contract suites every
  implementation's tests run (the stream's cases about a token are in
  `testing/detail/stream_cancel_cases.hpp`, those about refused calls in
  `testing/detail/stream_misuse_cases.hpp`, the one about a read that waits through many
  writes in `testing/detail/stream_waiting_read_cases.hpp`).
- `testing/receive_contract.hpp` (cases in `testing/detail/receive_cases.hpp`): the suite
  of `receive_stream`, run over the simulator's stream, the native TCP, io_uring, and
  Windows' completion ports and Registered I/O. A fixture over Windows says
  `drops_at_a_reset`: that system drops at a reset what nobody has received yet.
- `testing/write_level_contract.hpp`: the suite of the write levels (`io::more`,
  `io::write`, `io::flush`) and of the end, for byte streams.
- `testing/socket_source_contract.hpp`, `testing/stream_source_contract.hpp`: the suites
  for sources of fresh datagram sockets and of TCP connections.
- `testing/listener_contract.hpp`: the suite of a listener's queue (connections no accept
  waits for kept and taken in order; a canceled accept losing none), run over the native
  stack's listener and uring's plain and multishot ones.
- `testing/stream_exchange_contract.hpp` (cases in `testing/detail/stream_exchange_cases.hpp`):
  the contract suite of `stream`, with its panic cases.
- `testing/send_ring.hpp`: `io::send_ring`, one lease used as a ring of slices lent to
  outstanding writes, for that suite.
- `testing/scripted_stream.hpp`: a byte-stream test double driven one operation at a time.
- `testing/keeping_stream.hpp`: a stream that keeps the lease of an operation whose task
  was destroyed, as io_uring does, until the test gives it back.
- `testing/failing.hpp`: I/O objects whose every operation fails at once, to test that a
  retry loop suspends on failure (`failing_block_device` and `failing_packet_device`
  among them).
- `testing/thrown.hpp`: `thrown`, `kind_of` and `name_of`, a caught failure's kind as a
  value a test records in its handler and checks (or prints) after it.

## Ownership, cancellation, allocation

An operation owns the lease passed to it until terminal completion and returns it in the
completion. Destroying a suspended awaiter abandons the operation; the backend keeps the
buffer until it is really done with it. Late completions for a freed and reused slot are
detected by generation and ignored.

- Listeners and datagram sockets name their endpoints as `endpoint_type` (decision
  0026), so the concepts and the contract suites hold for any address family.
- The block device's durability model (decision 0051) is in the concept's comment.
- `abortable_stream` refines `byte_stream` with `abort() noexcept`: the peer's reads fail
  with `connection_reset`, never end of stream (TCP's reset; decision 0096 item 19, for
  the HTTP server's cut response that only the close would end). Native TCP, io_uring's
  TCP socket and the simulated stream have it; the contract's `abort_resets_peer` and
  `abort_before_read` cases are no-ops for a stream without it.
- `testing/scripted_stream.hpp` is a test double, not an implementation of the
  contract.
- The `stream` prototype (decision 0054, phase 11b): the simulator's `exchange_stream`
  implements it natively and passes `testing/stream_exchange_contract.hpp`; the suite
  also passes on `sim::stream` through `byte_stream_as_stream`, and the byte-stream
  suite on `exchange_stream` through `stream_as_byte_stream` (`simulation_exchange_test`).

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
`converted_stream` is the concept that refuses it. The simulated devices are converted;
`simulation`'s `legacy::stream` and `legacy::datagram_socket` keep the old form for callers
not yet converted. `legacy.hpp` is the streams' and datagram sockets' conversion boundary
until their callers convert (13j's E9): `legacy_stream<S>`, `legacy_listener<L>`,
`legacy_stream_source<Src>`, `legacy_datagram_socket<S>` and `legacy_socket_source<Src>`
derive from a converted stream, listener, socket or source and catch each thrown
`vtr::failure` at `await_resume`, returning its code; a failed operation's lease comes back
empty (the converted operation released it while throwing), and a write after the shutdown
reports `closed`. `legacy_open` and `legacy_connect` do the same for opening (`legacy_open`
of a socket gives its legacy form). A legacy socket's `set_ttl`, where `S` has one, returns
a refusal's code rather than throwing it. Packet devices need no legacy form:
`try_transmit` was already `io::outcome<void>`, and netstack's `attach_device` and receive
loops are their callers' conversion boundary.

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

### Cancellation

A `cancel_token` request makes the operation finish early with `error::canceled`; callbacks
only ask the backend to stop, they never resume coroutines. Cancellation is not reclamation.
`within` cancels at a limit, and ends when the call has ended: a call that ignores its
token makes it wait.

### Concurrency

Single core; no atomics.

### Implementations

| Interface | Linux | No OS | Simulated |
|---|---|---|---|
| Stream | `uring` TCP | native TCP (`netstack`) | `simulation` stream |
| Datagram | `uring` UDP | native UDP (`netstack`) | `simulation` datagram |
| Packet device | `uring` TAP | `virtio` net | `simulation` port |
| Clock | `uring` monotonic clock | x86-64 TSC (platform) | `simulation` virtual clock |
| Memory provider | `allocators-hosted` | x86-64 UEFI (platform) | `simulation` faulty provider |
| Block device | `uring` `block_file` | `virtio` blk | `block` `memory_device` |

The contract suites in `vtr/io/testing/` are run by every implementation's tests; the
segmentation suite by virtio-net, `uring::segmenting_tap_device` and netstack's test
`offload_port`; the socket and stream source suites by `dns_test` (native stack) and
`uring_test` (kernel sockets).

### Timers: arming cannot fail

`timer_service` (`vtr/io/timer.hpp`) is `now()`, `sleep_until(at, token)` and a
`deadline(service, source, at)` that cancels `source` at `at`. Since decision 0093 a
service arms every timer it is given (the executor's heap is intrusive, its links in the
sleeping frame or the deadline object): a sleep always waits until `at` or its token,
and a deadline always bounds what it guards.

`pause_until(service, at, token)` is the wait after a failure: every retry loop
(accept, receive, send, acquire, a periodic poll) suspends there on each failure, so a
failure never turns into a spin on the single core. It ends at `at` or on cancellation
with no result; the caller checks its token. It is a thin awaiter over the service's
sleep, with no frame of its own.

The callers of the wait after a failure in `libraries/`, `hal/` and `examples/` (tests
are not listed). Each wait ends at its instant or its token; what the table records is
what the loop does next.

| Caller | What the wait paces |
|---|---|
| HTTP/1.1 and HTTP/2 servers' accept backoff | a failed accept classed `back_off` (`accept_backoff`), until stop |
| web-app's HTTPS and bulk accept loops | the same, until stop |
| mDNS responder | the pool-empty wait (at most 1 s at a time) and the wait after a receive error, until stop |
| DHCPv4 and DHCPv6 `wait_out` | every wait: after a failure, retransmission, T1/T2, probe, initial delay; until stop. The virtio twin checks at most two renewals across a shortage of timers |
| DNS resolver `wait_out` | the receive wait of an attempt; a lookup is `attempts` rounds over the servers |
| NTP client `run`/`run_named`, `full_client` | the poll interval; a canceled token ends the run |
| NTP client's receive `wait_out` | the receive wait of an attempt |
| NTP server's and QUIC adapter's `back_off` | socket errors, doubling to 1 s, until stop |
| SD card's busy poll (CMD13 after a write) and power-up poll (ACMD41) | each poll period, bounded by `write_limit` and the init limit |
| `ecm_device`, `hid_keyboard`, LAN95xx's reader | the notification or report period after a failed read, until stop |
| `usb::recovery` supervisor | its check period and `retry_period` after a failure, until stop |
| LAN95xx PHY and register reset polls | each poll, bounded by the reset limit |
| `examples/https` and `hq` serve-until polls (20 ms), `examples/https`' sim poll | until done |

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
  else the default pool). Over `uring::tcp_stream`, the guide's `greet` is a frame of 528
  bytes with GCC 14 and `write_all` one of 640; Clang 20 folds `greet` into its caller (312
  bytes) and gives `write_all` 328.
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

## Known hazards

- A limit is as good as the call's answer to its token: `within` and a deadline ask, and
  a call that does not pass its token to each operation runs to its end.
- An unconverted stream (`legacy_stream`, the simulator's `legacy::stream`) satisfies
  `byte_stream` and returns every failure as a value: code written for a converted stream
  that reads each non-`canceled` code as `no_buffer_space` misnames a reset there.
  `converted_stream` refuses it.
- A converted stream also throws `state_conflict` (`not_connected`) for a peer that reset
  before the end of the stream went out (io_uring's linked shutdown): a service loop that
  catches only `connection_failure` lets it escape. Catch `vtr::failure`.
- `io::format` of an address returns its length and writes no terminating NUL: print the
  buffer with `%.*s`, or use `io::text`, whose `c_str()` ends with one.
- A completion delayed across 2^32 reuses of its slot would match a new operation
  (above).

## Not supported

- Discard (TRIM), write zeroes and zoned block devices.
- IPv6 zones (`fe80::1%eth0`): one interface, so a link-local address needs none.
- Cross-core cancellation or completion: multicore (phase 7) gives each
  core its own I/O backend and keeps tasks on one core, so an operation is started,
  canceled and completed on the same core.
- A line reader over a `byte_stream`: `reader` works over the `stream` prototype, which a
  `byte_stream` becomes only through `byte_stream_as_stream` and a buffer source.

## Verification

- `async_io_test` (one executable of eleven sources): cancellation, op tables and
  generations, the slot awaiter, addresses, `pause_until`, the kinds of every code, the
  growing table (7 cases), the accept gate (8 cases), `within` (17 cases), `link_change`
  (3 cases), `must` (5 cases), the legacy forms, the `stream` prototype and the adapters
  (26 cases).
- `async_io_within_refused_0` to `_3`: what `within` cannot limit does not compile.
- `async_io_adapter_allocation_test` (1 case): what the adapter takes for its state and
  frames goes back.
- `async_io_received_pieces_test` (12 cases): the list of received buffers, also at random
  beside a plain string.
- `async_io_receive_window_test` (26 cases): the window's calculation, also at random beside
  a plain model.
- `async_io_receive_window_trial` (5 cases): uploads in virtual time beside fixed windows;
  its tables are in `tests/README.md`.
- The contract suites run against every implementation, in its own tests.
- The guide's examples: `async_io_first_runs`, `async_io_rude_runs`,
  `async_io_alarm_runs`, `async_io_greet_test_runs`.
- Per-test detail: `tests/README.md`. Mutations: `tests/mutations.json`, each killed but
  three defensive lines that keep their mutants with the reason.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py async_io_bench`.

| Benchmark | ns/op |
|---|---|
| op slot allocate, abandon, complete | 10.9 |
| cancel register and unregister | 4.9 |
