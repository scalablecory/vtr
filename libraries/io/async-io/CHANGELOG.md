# Changelog: async-io

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `io::drop_received`, for who closes a stream and will read no more: the peer then
  sees an end and not a reset.
  Usage guide unchanged: `read` is what it shows.
- Added: `received_pieces::append_copy`, by which bytes that nobody asked for hold no
  buffer of a pool.
  Usage guide unchanged: it is for who writes a backend.
- Added: `io::receive_wait` and `io::receiving` (`receive_wait.hpp`), the wait of a
  `receive_stream` over a system's sockets; `received_pieces::settle`, by which a part
  that waits for its rest holds no buffer of a pool, and a join that moves a short rest in
  front of what came next; `growing_op_table::source`. The receive contract has the case
  `parts_stop_nobody`, and `drops_at_a_reset` for a fixture over Windows.
  Usage guide unchanged: these are for who writes such a backend.
- Added: `io::received_pieces` (`received_pieces.hpp`), the filled buffers that a stream
  has received and its reader has not consumed, for a backend whose system writes into
  buffers that it is given.
  Usage guide unchanged: it is for who writes such a backend.
- Added: `io::receive_stream` (`receive_stream.hpp`), what receives by `wait(beyond)`,
  `data()`, `consume(n)` and `take(n)`: a reader looks at the bytes where they lie, and one
  that waits holds no buffer (decision 0297). `io::read_by_lease` makes today's `read` of
  them. Its suite is `testing/receive_contract.hpp`.
  Usage guide unchanged: programs read as before until the protocols above are converted.
- Changed: a parameter of `io::receive_window` is `until`, not `end`, a name that programs
  have at global scope.
  Usage guide unchanged: callers pass it by place.
- Added: `io::receive_window` (`receive_window.hpp`), the calculation of a receive window
  that follows what its reader consumes in a round trip, for TCP, HTTP/2 and QUIC. tcp
  uses it. `tests/README.md` has what it is worth beside fixed windows.
  Usage guide unchanged: a protocol asks for it, no program does.
- Added: `io::whole_datagram_socket` (`whole_datagrams.hpp`), a datagram socket with
  `never_fragment()`: each datagram then goes whole or not at all. The datagram suite has
  the case `never_fragment` for those that have it.
  Usage guide unchanged: a protocol that looks for larger datagrams asks for it.
- Added: `io::bounded_packet_device`, a packet device that says with `has_room(frames)`
  whether its queue takes so many frames more, for who notes a packet as sent when it is made.
  The packet suite has the case `room_is_kept`, and asks a failed device too.
Usage guide unchanged: a network stack asks, and its programs use streams.
- Added: `io::gives_rounds` (`rounds.hpp`), timers that let the tasks that are ready run
  once: http2's concept, which http3 and quic ask for now too.
  Usage guide unchanged: a server asks for it, no handler does.
- Added: `io::together_datagram_socket` (`sends_together.hpp`), a datagram socket that
  gains when several sends are begun before the first has ended, and says so. The datagram
  suite has the case `sends_together` for those that do.
  Usage guide unchanged: a program awaits each of its sends.
- Both stream suites have the case `read_through_writes`: a read waits while its own end
  writes 96 times, at every level. It ends with what the peer sends after them, or at its
  cancellation, and never before.
  Usage guide unchanged: it is for contract suites.
- Added: `testing/keeping_stream.hpp`, a stream that keeps the lease of an operation whose
  task was destroyed until the test gives it back, as a system does.
  Usage guide unchanged: it is for tests.
- `testing/keeping_stream.hpp`: its peer can send while a read waits, close and reset, it
  counts reads and cancels, and a write that waits hears its token.
  Usage guide unchanged: a stream for tests has no place in it.
- The contract of both forms of stream says what a write does whose token was requested
  before it began: it is `canceled` and sends nothing, whatever its mode, and one without
  bytes neither flushes nor ends the output. The stream suite has the case
  `precanceled_write`, and the exchange suite's `precanceled` asks for more modes.
  Usage guide unchanged: its programs give no write a token that was requested.
- The write levels' suite asks more of a flush of no bytes: with a lease that has no
  memory, and through `write_owned`.
- Fixed: `write_all_gather` on a stream without `write_gather` gives every range but the
  last with `io::more`, not `io::write`: a chunk of HTTP/1.1 over TLS is one record, not
  three. After an error nothing more may be written to the stream.
  Usage guide unchanged: it doesn't show the call.
- Changed: `send_ring.hpp` is `testing/send_ring.hpp`, beside the stream's contract suite,
  its one user. Who writes a response into the server's own buffer takes a room
  (`vtr/http/room.hpp`, decision 0294).
  Usage guide unchanged: it doesn't name the ring.
- **Changed, every stream and every caller that names a write option:** `write_option` is
  `write_mode`, a level (`io::more`, `io::write`, `io::flush`) and whether the output ends
  after these bytes (`io::end`, beside a level with `|`). `write_option::none` is
  `io::write`, `write_option::flush` is `io::flush`, and `flush_and_shutdown_write` is
  `io::flush | io::end`; a stream asks `mode.level()` and `mode.ends()` (decision 0293).
  The contract case `write_options` is `write_modes`, and `pending_option()` and
  `lent_write::option()` are `pending_mode()` and `mode()`.
- `byte_stream` says what each level promises, asks and forbids (`concepts.hpp`; decision
  0293), and the guide has the section "Say whether more is coming". What was written with
  `io::more` arrives after a later write, `io::end` or `shutdown_write()`; `close()` doesn't
  promise it.
- Added: `testing/write_level_contract.hpp`, the suite of the levels. What a stream does
  not do yet is a list that its test passes, and a case of it that holds fails the test.
  Its case `empty_flush`: a flush of no bytes, as a TLS stream writes below its records,
  completes, lets go of what was promised and is no end.
- `io::testing::report` has what an unexpected failure said, its library and its number.
  Usage guide unchanged: it is for contract suites.
- Added: `waiting_datagram_socket` (`waiting.hpp`), what a socket can do whose waiting
  datagrams can be taken at once, and the contract case `waiting_at_once` for it.
  Usage guide unchanged: for a server whose one socket has thousands of clients.
- Added: `legacy_stream_source::connect(to, token, watch)`, the old form of a source's
  connect that takes a watch (netstack's `tcp_stream_source` and `net::tcp_watch`), for a
  source that has one.
Usage guide unchanged: a pass-through for a source's own overload.
- Added (decision 0265): `must(request)` (`must.hpp`), for a request whose failure ends
  the task. It throws `canceled` and `no_buffer_space` too, and gives a `finished<T>`,
  whose value and buffer are there.
  Usage guide unchanged: the guide of `virtio` shows it with a disk.

- The packet contract destroys a coroutine that waits for a receive (`abandoned_receive`).
  A fixture whose device panics there says so with `refuses_abandoned_receive`.
  Usage guide unchanged: no call of the library changes.

- Examples: the servers of `async_io_first` and `async_io_rude` end when the listener is
  closed too, so a visitor that cannot connect no longer leaves them waiting; a ring that
  cannot start says why.

- Usage guide (`USAGE.md`): a greeting written once for any `byte_stream` and served over
  io_uring (`async_io_first`), a limit for visitors who say nothing, leave or reset
  (`async_io_rude`), and its test over `scripted_stream` (`async_io_greet_test`, now the
  footprint gate's consumer). `async_io_example`, which the unit tests cover, is removed.
  The README takes the common shape; the per-test detail moved to `tests/README.md`; the
  hazard "`io::format` of an address writes no NUL" is named.
- `within` takes every call that can say no (decision 0252): a `bool` and a `std::optional`
  come as the call gave them, and a call that returns nothing gives a `bool`, true when it
  ended without being asked. An `int` still does not compile, and the message says what to
  return instead.
- `no.hpp`: `is_answer(result)` and `can_say_no<R>`, the one rule for a limit and a race of
  which results are a "no". `outcome_of` moved there from `within.hpp`, which includes it.
- Added: `make_legacy_block_op`, the old form of one block request, for a device that is
  only referred to (`legacy_block_device` derives from its).
- Added (decision 0246): `link_change(card, time, stop)` (`link_change.hpp`), the next change
  of a network card's cable, for any packet device that knows its cable (`link_device`).
- Added (decision 0248): `io::text(address)`, the text of an address, endpoint or MAC
  address as an object, with `c_str()` and a `std::string_view`; nothing is allocated.
- Added: `format` of a `mac_address`, six pairs of lower-case digits with colons.
- Added (decision 0243): `within(time, limit, call)` and `within(time, limit, stop, call)`
  (`within.hpp`), a limit for any call that takes a `cancel_token`: `canceled` at the limit
  is `timed_out`. `outcome_of(result&)`, found by argument-dependent lookup, says where a
  result that is no `std::expected` keeps its code.
- Added: `legacy_datagram_socket::send_from`, the wrapped socket's `send_from` (an
  explicit IP source) in the old form, where it has one.
- Added: `op_table_base::more(id)`, a multishot operation's completion before its last:
  the slot stays pending and the waiter registered then is resumed (and taken).
- Changed: `accept_gate::after` takes its wake token as a parameter (a listener's
  `descriptor_freed()`), with an overload that waits for `connection_ended()`
  (`connection_ends()`); `io::accept_loop` passes `descriptor_wake(listener, gate)`.

- Added (decision 0124): `growing_op_table<Payload>` and `op_page_source`
  (`growing_op_table.hpp`), an op table whose slots come in chunks from a page source
  and go back when a chunk is wholly free. `op_table`'s transitions move to
  `detail::op_table_base`, shared by both.
- Changed: `op_table<Payload, N>` is the fixed table only; its span-backed form
  (`N = std::dynamic_extent`) and its default N are removed.
- Added (decision 0124): `accept_gate` (`accept_gate.hpp`), the failure path every
  server's accept loop shares: stop, retry at once, wait for one of the server's
  connections to end (`wait_for_close`, for `no_descriptors` while it has some; no
  timer), or the counted back-off. `after_failed_accept(code, active)` and
  `accept_action` move there from `error.hpp`, taking the server's open connections.
- Changed: `is_accept_outcome` keeps `no_descriptors` (EMFILE, ENFILE) as a value;
  `raise_failure` throws it as `out_of_space`.
- Removed (decision 0124: exhaustion is answered at once, never waited out):
  `waitable_buffer_source`, `buffer_release_signal`, `source_bound_stream` and the
  contract suites `testing/source_bound_contract.hpp` and
  `testing/exchange_source_contract.hpp`, with `async_io_acquire_test`. The contract
  comments (`concepts.hpp`, `error.hpp`) now say `no_buffer_space` is answered at once.
  An accept loop still backs off on `no_buffer_space`: an accept has no peer to answer,
  so the loop pauses rather than spin (decision 0124 item 3).

- Verify successful completed unawaited read discard returns its storage and permits
  another read on the same stream, including a one-buffer exhausted source.

- `byte_stream_as_stream` chunks a logical borrowed write into representable leases.
  Partial writes retain their logical offset across chunks; flush/shutdown applies
  only to a submission covering the final bytes. No new payload size ceiling.

- `stream_as_byte_stream` retains stable allocated native state through shutdown and
  externally issued operations, including delayed terminal completion after close,
  abort, moves or destruction. Construction may now throw `std::bad_alloc`; moves
  transfer the presentation without relocating the native handle. Shutdown errors
  are observed once with native-terminal precedence and received bytes retained.
  An isolated allocation regression covers constructor refusal/retry, one stable state
  and the two shutdown frames through terminal and final-reference release.

- `byte_stream_as_stream` rejects dropping an issued pending read before awaiting;
  completed unawaited reads still release the reader slot.

- `reader<S, append>` retains caller-supplied window storage across fills, consumes
  and takes, with its capacity bounding `need` and `until`. The default carry reader
  remains unchanged. Direct `read_into` and automatic arena growth remain open.

- Phase 11b's prototype of decision 0054, beside `byte_stream` (nothing changes for its
  users): `stream.hpp` (`stream`, `buffer_source`, `abortable`), `stream_ops.hpp` (the
  operation awaiters an implementation builds on), `reader.hpp`, `send_ring.hpp`,
  `stream_adapters.hpp` (`byte_stream_as_stream`, `stream_as_byte_stream`), and
  `testing/stream_exchange_contract.hpp`, the contract suite with "no byte touched after
  completion" and the abandon panics.
- Breaking, 13j E8's sweep: every contract fixture is converted, so the suites lose their
  unconverted branches and `testing/report.hpp` its `converted_fixture` (a fixture's
  `throws_failures` means nothing now). The packet suite needs `fail_device()` unless the
  fixture declares `no_fault_switch` (a device QEMU cannot fail); the stream and block
  suites need `buffers_free()`. `byte_stream`'s `io::result<void>` `shutdown_write()`
  stays while `legacy_stream` has callers. `testing/thrown.hpp`'s `name_of`. The clock
  and memory-provider sentences of `timer.hpp` moved to `time::clock` and
  `memory_provider`, whose concepts now require `noexcept`; `clock_contract` relies on
  the concept for it.
- 13j E8 Packet devices: `packet.hpp` (`frame_fits`: an 802.1Q or 802.1ad tag adds 4
  bytes over the MTU and header; `is_packet_outcome`, `raise_packet_failure`,
  `packet_failures`, `packet_received`, `transmit_failed`). The packet suite's converted
  cases (`transmit_refuses`, `tagged_frame`, `failed_device_throws`, kinds only) run
  under `guarded` (moved to `testing/report.hpp`: a throw a case did not expect fails
  it); the segmentation suite takes a thrown refusal (`segmented_refuses`).
  `testing/failing.hpp`'s `failing_packet_device`; `testing/thrown.hpp`'s `caught` and
  `caught_from`; `packet_contract.hpp`'s `receive_caught` for implementations' tests.
- 13j E8 Block devices: `block.hpp`'s `raise_block_failure` and `block_failures` (a
  device's own codes are `io_failure`); `check_block_write` refuses a write to a read-only
  device with `read_only` (was `unsupported`), before its range. A `slot_awaiter` policy
  may declare `raise`. `legacy_block_device` gives a converted block device's callers the
  old form, a borrowed lease back as it went in. `testing/thrown.hpp` (`kind_of`);
  `testing/failing.hpp`'s `failing_block_device`. The block suite takes a converted
  fixture (`throws_failures`, `buffers_free()`): refusals throw `invalid_argument` with the
  lease back in its pool, and `failed_device_throws` (with `fail_device()`) expects
  `io_failure`; a stray failure fails the case rather than panicking.

- `legacy_datagram_socket::set_ttl` returns a refusal's code (mdns's responder calls it
  from a `noexcept` constructor); `failing_datagram_socket` refuses every `set_ttl`.

- `legacy.hpp` (13j E8 Datagrams): `legacy_datagram_socket` and `legacy_socket_source`
  give a converted datagram socket's callers the old form; `legacy_open` of a socket
  returns its legacy form. `testing/failing.hpp`'s datagram socket is converted (it throws
  `io_failure`; an ICMP-derived code stays a value). The datagram suite gains
  `icmp_error_is_value` (for a fixture with `refused_pair()`: a port unreachable is a
  value on the next receive, and the socket goes on); the socket source suite takes a
  converted source's `open()`, which returns the socket.

- `legacy.hpp` (13j E8 Streams): `legacy_stream`, `legacy_listener`,
  `legacy_stream_source`, `make_legacy_op`, `legacy_connect` and `legacy_open` give a
  converted stream's callers the old form, every failure a code (`async_io_legacy_test.cpp` in
  `async_io_test`). `testing/failing.hpp`'s stream and listener and
  `testing/scripted_stream.hpp` are converted (they throw; a write after the shutdown is
  `closed`). `write_all` leaves a failed operation's empty lease as it is. The stream suite
  gains `misuse_throws` (a read into a full lease, a write after the shutdown); the stream
  source suite's `refused` expects `connection_failure` from a fixture with
  `throws_failures`.

- Decision 0096 item 4 in the concepts: each concept's comment in `concepts.hpp` (and
  `timer.hpp`) states which codes of its operations stay values and which kinds they
  throw; the README's `### Errors` sums it up.
- `error.hpp`: `outcome<T>` (the value form; `result<T>` stays as its old name, the same
  type, for code not yet converted), `is_outcome`, `is_datagram_outcome`,
  `is_accept_outcome`, and `raise_failure(error)`, which throws a code as its kind.
- `completion.hpp`: the status is an `outcome<T>`; `raise_failures` releases a
  completion's lease and throws a code that is not a value.
- `slot_awaiter.hpp`: a policy that declares `outcome(error)` (`raising_policy`) makes
  `await_resume` throw every other code, after the slot and the lease are released; its
  `noexcept` follows.
- `concepts.hpp`: `byte_stream` takes `shutdown_write()` returning `void` (converted) or
  `result<void>`; `converted_stream` tells them apart.
- `testing/`: `VTR_CONTRACT_THROWS` and `converted_fixture`; the stream, datagram and
  packet suites expect the thrown kinds from a fixture with `throws_failures` and gain
  `closed_end_throws`, `bind_in_use`, `closed_socket_throws`, `transmit_refuses` and
  `failed_device_throws` (no-ops for an unconverted fixture); `clock_contract` requires
  a `noexcept` `now()`.

- `error.hpp`: `io::error` is now `vtr::errc` from core's `vtr/core/failure.hpp` (an alias,
  same values; decision 0096 item 9, R1), and `io::to_string` is core's. `errc` has more
  values than `io::error` had, so a `switch` over `io::error` without a `default` now
  names them.
- `concepts.hpp`: `abortable_stream`, a byte stream with `abort() noexcept` (a reset, not
  EOF, at the peer); `testing/stream_contract.hpp` gains `abort_resets_peer` and
  `abort_before_read`; `testing/scripted_stream.hpp` gains `abort()`, `aborted()` and
  `closed()`.

- `op_queue.hpp`: `op_queue<Payload, Depth>`, the submission queue the BCM2835 and
  DesignWare bus drivers had each copied, with `size()` and `any_canceled()`.
- `stream_util.hpp` includes `<tuple>` and `<utility>` in place of `<memory>`, which
  pulled `<ostream>` and `<format>` into each includer (breaking only for a file that used
  `<memory>` through it).
- `testing/stream_contract.hpp`: `stream_cases::fill`, never called, is replaced by
  `stream_cases::pattern_byte`, which every case's byte pattern now uses.

- Breaking (decision 0093): arming a timer cannot fail. `timer_service` no longer
  requires `deadline::active()`; `io::pause_until` returns the service's sleep awaiter
  with its result dropped (no frame, `void`), and its yield-once fallback is gone;
  `io::backoff_until` and `timer_room_service`, added earlier in this release for a full
  heap (finding P13B-C1), are removed. The README lists every caller.

- Block contract (storage review, 2026-12-11): `write_offset` writes from a lease whose
  data starts 4 KiB into its storage (P12S-8); `flush_durable` checks that flushed and
  FUA writes survive a power cut losing every unflushed write, on fixtures with
  `lose_unflushed()` (P12S-7).
- `vtr/io/testing/scripted_stream.hpp`: a scripted byte-stream double (writes completed,
  cut short or failed by the test; owned leases held until released; reads fed by hand),
  used by `http_pipeline_test` and `http_pipeline_fuzz`.
- `block_device` (decision 0051), replacing the reserved placeholder: `geometry()`,
  `read_blocks`, `write_blocks` with an optional FUA, `flush`; `vtr/io/block.hpp`
  (`block_geometry`, `block_write`, argument checks) and the contract suite
  `vtr/io/testing/block_contract.hpp`.
- `vtr/io/testing/stream_source_contract.hpp`: the contract of a source of TCP
  connections (a DNS resolver's TCP retry, RFC 7766): a connection carries bytes both
  ways, a port nobody listens on gives `connection_refused`, a canceled token `canceled`.
- `vtr/io/testing/socket_source_contract.hpp`: the contract of a source of fresh datagram
  sockets (review P9R-8): two at once on distinct ports, each reachable; successive ports
  with no stride.
- `segmenting_packet_device` and `packet_capabilities::tso_max_frame` (TCP segmentation
  offload); its shared contract suite `vtr/io/testing/segmentation_contract.hpp` (review
  P9R-3).
- `ipv6_address` and `ipv6_endpoint` (an `io::endpoint`, decision 0026; IPv4 held mapped
  for dual-stack use), RFC 5952 `format`, strict `parse_ipv4` and `parse_ipv6`, and
  `mac_address::for_ipv6_multicast` (RFC 2464 7). Fuzz target `address_text_fuzz`.
- `write_all_gather` on a stream without `write_gather` writes each range in place and
  advances the table by every partial write, so after an error it stands exactly past the
  bytes the stream took (M3 review M3N-7). Stream contract cases `gather_sends_plain` and
  `gather_shutdown_plain` run the gather cases through that path (`plain_stream`).
- `write_all_gather` with nothing left to send still writes once, empty, when its option
  is not none, so a flush or shutdown happens (as `write_all` does; M3 review M3N-4).
  Stream contract cases `gather_shutdown` (a gather larger than a send buffer ending in a
  shutdown: every byte, then EOF; M3N-6) and `gather_shutdown_empty`.
- `gather_write_stream` and `vtr/io/gather.hpp`: several ranges, copied or borrowed, in
  one write, the table kept in the lease the write owns; `write_all_gather` sends one on
  any stream (range by range without `write_gather`). The stream contract gains the
  `gather_sends` case.
- `op_table::complete_retained` and `finish_slot`: an operation's result can reach its
  waiter before the backend lets go of the buffer (zero-copy sends); `slot_awaiter`
  finishes slots through `finish_slot`. `owned_write_stream` allows an empty lease back
  on error when the stream still holds the bytes.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): `pause_until` with a full timer heap yields instead of sleeping.

- Breaking (decision 0027): `io::write_option` (`none`, `flush`, `flush_and_shutdown_write`); `byte_stream` requires `write(lease, token, option)` and `owned_write_stream` requires `write_owned(lease, token, option)` (the two-argument forms remain). `write_all` and `send_owned` take the option. The stream contract gains `write_options`, `shutdown_alone` and `owned_shutdown`: writes after a shutdown fail with `invalid_argument`.
- Breaking (decision 0026): the `io::endpoint` concept; `ipv4_endpoint` is a class with `address()` and `port()` (was two public fields; same layout) and `format(endpoint, out)`; `datagram_info<E = ipv4_endpoint>` (spell `datagram_info<>` for IPv4); `stream_listener` and `datagram_socket` require `endpoint_type` and use it for `local_endpoint()`, `send_to` and `receive_from`. Every backend declares `using endpoint_type = io::ipv4_endpoint;`.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `op_table<Payload>` (N = `std::dynamic_extent`, now the default): slots in storage the owner passes to the constructor, so the count can be a parameter of a class that is not a template. `capacity()` is no longer static.
- Fix: `slot_awaiter` destroyed after its slot completed but before its coroutine resumed (a backend that defers resumption) leaked the slot and its buffer; it now frees them.
- `write_all` and `send_owned` take `vtr::use_frames` first to allocate their frames from a resource.
- `io::after_failed_accept(error)`: what an accept loop does after a failure (stop, retry at once, back off).
- `vtr/io/testing/failing.hpp`: a datagram socket, stream and listener whose every operation fails, for testing that retry loops suspend on failure.
- `io::pause_until(timers, at, token)`: the wait after a failure; if no timer can be armed it yields (where the service can) instead of returning into a spin, and reports that it was not timed.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- `owned_write_stream` (`write_owned`) and `send_owned`: streams that take a lease and send it without a copy; `owned_sends` case in the stream contract.
- Error names covered by tests.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
