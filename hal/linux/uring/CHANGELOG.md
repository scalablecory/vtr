# Changelog: uring

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Faster: one submission of a `tcp_receive_stream` brings many arrivals where the kernel
  bounds them (Linux 6.17) and tells their end, which a trial of some 40 us finds out once
  in a process; less than two buffers' bytes may come before a wait. `receive_buffers` has
  `largest_arrival` and `flows` for it. New hazard: "A kernel can lose the end of a
  multishot receive".
  Usage guide unchanged: no guide's program receives by this stream yet.
- Added: `tcp_receive_stream` and `tcp6_receive_stream` (`receive.hpp`), a TCP socket that
  receives by `wait`, `data`, `consume` and `take` (`io::receive_stream`) into buffers
  that the kernel picks when data is there (`receive_buffers`, a `buffer_ring` with a line
  for who found none); who waits holds none. New hazard: "`consume()` opens no window by
  itself".
  Usage guide unchanged: the guide's programs read with `read(lease)` until the protocols
  above are converted.
- Fix: a connection that a reset or a time-out ended could look like one that its peer had
  ended, when a write heard of it first: the next read of a `tcp_stream`, a `tcp6_stream`
  or a `tcp_exchange_stream` gave 0 bytes, and a body that ends with the connection was
  taken for whole. Such a read throws `connection_failure` now, each time. Every program
  on the ring has 224 bytes of code more for it (`uring_udp`), one that reads TCP 400
  (`hello_web`); and one with a `buffer_ring` about 100 besides, since taking a buffer
  from the pool and giving it to the kernel are two functions now.
  Usage guide unchanged: its programs catch a failed read already.
- Changed: a `buffer_ring` ends the program when there is no memory for its records of
  buffers (decision 0295), where a read ended with `no_buffer_space`. It has `headroom()`.
  Usage guide unchanged: no program of the guide has one.
- Added: the UDP sockets have `never_fragment()` (`io::whole_datagram_socket`), and
  `uring::never_fragment(fd)` is the same for others' descriptors.
  Usage guide unchanged: who looks for larger datagrams asks for it, and no program of the
  guide does.
- Added: `has_room(frames)` of both TAP devices (`io::bounded_packet_device`): whether the next
  sends find a place, asked before a packet is made.
Usage guide unchanged: the network asks, and a program does not.
- The UDP sockets say that several sends at once cost less (`io::together_datagram_socket`):
  the ring's next poll hands all of them to the kernel in one call.
  Usage guide unchanged: its programs send one datagram at a time.
- Changed: `wait()` submits what is queued in the system call that it sleeps in, and the
  first `poll()` after a `wait()` leaves new operations for that; the next `poll()`
  submits them. A program whose loop calls `poll()` and `wait()` changes nothing. What is
  left when a loop ends goes when its descriptor is closed or the ring ends. `ring_counts`
  has one reason fewer (`before`).
- Fix: a TAP that was destroyed right after a transmit lost the frame: its descriptor was
  closed before the ring had submitted the write. `close_fd` submits first.
- A write of no bytes on a `tcp_stream` that doesn't end the output completes in the call,
  without a system call: what went before it is with the kernel already.
  Usage guide unchanged: none of its programs writes nothing.
- New: `vtr/uring/ring_counts.hpp`. A program that compiles `src/ring.cpp` itself with
  `VTR_URING_COUNTS` counts each `io_uring_enter` by its reason and the operations by
  kind. The library is built without it and has the same code as before.

  Usage guide unchanged: this is for looking into a program, not for writing one.

- Changed: a stream's write with `io::flush` is with the kernel before the call returns,
  and takes along what else the ring holds. It costs a system call for each, so a program
  that flushed where nobody waits says `io::write` (decision 0293). The README's hazard
  "An `io::flush` can still wait" has the exceptions.
- Changed: a write says `io::more`, `io::write`, `io::flush` and `io::end` as every stream
  does (async-io's CHANGELOG has the old names). Two
  known hazards have new names with it: "A write with `io::end` that failed once submitted
  leaves the stream refusing writes" and "A peer that resets while a write with `io::end`
  is in flight can make it throw `state_conflict` (`not_connected`)".
- New: `udp_options::reuse_port` and `udp6_options::reuse_port` (`SO_REUSEPORT`): a UDP
  socket for each core at one port, among which the kernel divides the senders.
  Usage guide unchanged: its UDP program is on one core.
- New: `receive_waiting` of the UDP sockets (`waiting.hpp`): what has already come, up to
  16 datagrams for one system call, without a wait.
  Usage guide unchanged: it is for a server with thousands of clients at one socket.
- Fixed: a multishot listener whose queue held the last descriptors told `no_descriptors`
  after its queued connections had been taken and closed, so a server waited for a close
  that had already happened and answered nobody until another connection ended. The accept
  after them asks the kernel again.
  Usage guide unchanged: a program's accept loop is the same.
- New: `doorbell_for(ring)`, by which a `sync::mailbox` or `sync::workers` finds the ring's
  doorbell (decision 0283).
  Usage guide unchanged: a program gives the ring to the box and never calls it.
- New: `hold_datagrams` (`hold_datagrams.hpp`), for a server with one UDP socket for all
  its clients: how much the kernel holds while the program is busy. A kernel that allows
  less cuts the request without a word; this returns a line that names the setting. A
  socket that holds more than the kernel allows to ask for keeps it.
  Usage guide unchanged: its UDP program has one peer at a time, and the default suffices.
- `block_file::medium_stays`: its medium cannot be taken out, so a `fat::drive` takes it
  without `find_medium()` (decision 0262).
  Usage guide unchanged: a program sees no difference.
- Documented: a multishot listener's queue holds descriptors, `limit` and one for the
  overflow it closes; `uring_multishot_test` "a queue of `limit` connections needs `limit`
  descriptors, and one more for the connection it closes as overflow, or the kernel ends
  the request". Usage guide unchanged: no interface changed.

- Added: a usage guide (`USAGE.md`) and its examples, each checked against its output:
  `uring_first` (200 echo visitors on one thread), `uring_udp` (a question with a time
  limit, a taken port), `uring_disk` (a note kept only in an image that carries its mark).
  `uring_udp` is the footprint gate's consumer now.
- Removed: the examples `tcp_echo` and `udp_echo` and their test `uring_echo_examples`
  (the contract suites cover what they did; `tcp_echo` accepted again at once after a
  refusal, a spin at the descriptor limit).
- README: in the common shape (the ratchet's headings and names-line entries removed),
  per-test detail in `tests/README.md`; accept's values corrected (`no_descriptors` is a
  value, not `io_failure`); new hazard: a peer that resets while a
  `flush_and_shutdown_write` is in flight can make it throw `state_conflict`
  (`not_connected`).
- Added: `multishot_listener` (`multishot.hpp`), multishot accept
  (`IORING_ACCEPT_MULTISHOT`) over `tcp_listener` or `tcp6_listener`: one request,
  rearmed after the kernel ends it, its slot pending across completions; connections no
  accept waits for are queued up to the given limit, and past it, or with the queue's
  memory refused, closed and counted at once (`multishot_stats`).
- Added: `ring::descriptor_freed()`, fired at each close the ring makes (also the
  deferred one), and `descriptor_freed()` on `tcp_listener` and `tcp6_listener`, so
  `io::accept_loop`'s wait for a free descriptor wakes when one is free. `ring::pages()`;
  `fd()` and `owner()` on both listeners. `op_payload::multishot`.

- Changed (decision 0124): the ring's op table grows (`io::growing_op_table`, chunks
  from `alloc::pages` or the `io::op_page_source` given to `ring(pages)`); an operation
  that cannot get a slot's memory fails `no_buffer_space` at once. `init(entries,
  operations)` sizes the completion queue for the operations expected in flight.
  `ring::sq_entries()` is new; `block_file`'s `queue_depth` is the submission queue's.
- Removed: `sized_ring<MaxOps>` and the ring's inline table of a fixed size: construct a
  `ring`, and pass `init` the operations expected in flight.
- Changed: each descriptor keeps a list of its operations in the kernel, so `close_fd`
  cancels only its own and the deferred close happens at the last one's terminal
  completion in O(1), instead of scanning the table.
- Changed (decision 0124): a `buffer_ring`'s `entries` bound only the buffers waiting in
  the kernel's ring; readers may hold up to `max_ids` besides, and a receive ends
  `no_buffer_space` only when the pool gives none. `buffer_ring::ids()` is new. Its
  directory of id blocks doubles as ids are used instead of being sized from `entries`.
- Changed (decision 0124): `from_errno` maps EMFILE and ENFILE to `no_descriptors`, which
  a listener's accept returns as a value (`io::is_accept_outcome`) instead of throwing
  `io_failure`.
- Fix: the persistent-submission-error case's expected panic goes to a pipe its parent
  checks, so a run of the whole binary no longer prints `io_uring_enter failed: errno 9`.
- Changed (decision 0124): a `tcp_exchange_stream` read whose receive finds the buffer
  ring empty, with the ring unable to grow (every slot holds a buffer, or the pool gives
  none), ends `no_buffer_space` at once instead of waiting for a buffer to come back; the
  data stays in the socket for the next read. `buffer_ring::refill(seen)` replaces
  `wait_for_buffer`; `exchange_stats::no_buffer` replaces `buffer_waits`, and
  `buffer_ring_stats::refusals` replaces `waits`.
- Removed (decision 0124): `buffer_waiter`, `buffer_ring::wait_for_buffer`,
  `wait_for_release` and `stop_waiting`, the selected-source exchange stream
  (`selected_exchange.hpp`, `source_tcp_exchange_stream`, `selected_buffer_ring`) with
  its capacity recovery (`recover_source`, `recover_capacity`,
  `retry_selected_capacity`), and their tests. The known hazard "a read canceled while it
  waits for a buffer" goes with them.
- Fix: closing a socket with operations in flight no longer releases its descriptor
  number before they end. `ring::cancel_fd` (then `::close` by the caller) is replaced by
  `ring::close_fd`, which closes the descriptor at once when nothing names it, else at the
  last of its operations' terminal completions. On kernels that resolve a linked
  `IORING_OP_SHUTDOWN`'s descriptor when an io-wq worker issues it (6.14), a stream
  closed right after a `flush_and_shutdown_write` (the HTTPS host's TLS close) shut down
  the sending side of the next accepted connection, which took the same number: its
  client saw the server's FIN before sending its ClientHello.

- Selected provided-buffer bindings are blocking event sources that automatically
  recover previously buffer-starved reads and queued terminal NOPs when native slots
  or SQEs return. Native capacity inspection never acquires source storage; empty
  active readers and custom native waiters remain waiting for buffer publication.

- Add selected typed provided-buffer rings and TCP exchange handles with queued
  original-source release/recovery, constructor exhaustion back-pressure and bounded
  native waiter retries; preserve ordinary concrete types and operation paths.

- Verify the optional source-bound byte-stream adapter over real kernel TCP with
  shared release, cancellation, close and completed-data discard cases.

- Ordinary exchange SEND submissions cap each chunk at the kernel's signed length
  limit. A zero-byte SEND completion fails the write and its queued followers with
  `io_failure`, rather than submitting the same bytes again.

- `buffer_ring` takes buffers from its pool as receives need them, not all when made:
  `buffer_ring_config::spare` (2 by default) are kept in the kernel's ring ahead of
  receives, a receive that finds it empty takes one more from the pool, and a released
  buffer goes back to the pool once the ring holds twice `spare`. `entries` is now the
  most buffers the ring holds (its registered slots). New counts `acquired`, `returned`,
  `published` and `ready`, and `held()`; `wait_for_buffer`'s `seen` is
  `stats().published`, and `wait_for_release` waits for the next release alone. The
  constructor's `out_of_space` is for `spare` buffers, not `entries`.

- `tcp_exchange_stream` (`vtr/uring/exchange.hpp`): a TCP socket under decision 0054's
  stream contract (`io::stream`, `io::abortable`), made from a connected `tcp_stream`,
  receiving through a `buffer_ring` (`vtr/uring/buffer_ring.hpp`,
  `IORING_REGISTER_PBUF_RING`): an idle connection's receive holds no buffer, a received
  buffer is the reader's lease and goes back into the kernel's ring when dropped, a
  receive that finds the ring empty waits for a buffer to come back. Writes are sent from
  the writer's bytes, one send at a time in issue order. `uring_exchange_test` runs
  async-io's `stream_exchange_contract` over loopback. The library now depends on `pools`.
  New hazards:
  - An exchange stream's operation that must end from an event waits for a ring slot.
  - An exchange stream's write cut partway breaks its output.
- `ring::register_resource` (io_uring_register for the backend's own resources);
  `op_payload::on_terminal` runs with the slot's `flags` holding the CQE's;
  `fd_handle::release` and `tcp_stream::release` give the socket up without closing it.

- `udp6_socket_source` and `tcp6_stream_source` (`net6.hpp`, and their legacy forms): a
  dual-stack resolver's sockets and a dual-stack `dns::connector`'s connections, as the
  native stack's; `uring_ipv6_test` runs the socket and stream source contracts over ::1
  and over IPv4 through them.

- IPv6 (`vtr/uring/net6.hpp`): `tcp6_stream`, `tcp6_listener`, `connect` to an
  `io::ipv6_endpoint` and `udp6_socket`, dual-stack as the native stack's sockets
  (`IPV6_V6ONLY` off whatever `net.ipv6.bindv6only` says; IPv4 peers seen mapped; a
  datagram's destination from `IPV6_PKTINFO`), converted (decision 0096); their legacy
  forms in `legacy.hpp`. Each slot's address room is a `sockaddr_in6`. `uring_ipv6_test`
  runs the stream and datagram contracts over ::1 and over IPv4 through them.
- The TAP devices throw (decision 0096, 13j E8 Packet devices; README, Errors): receive
  `io_failure` for a failed read (the interface deleted), `state_conflict` (`closed`)
  after the descriptor's close; `try_transmit` `invalid_argument` for a refused frame
  (the segmenting TAP's were `message_too_long` and `invalid_argument` values) and
  `io_failure` once a read or write found the interface gone. The plain TAP now refuses a
  frame over the MTU itself; both send an 802.1Q-tagged frame of the MTU (`frame_fits`).
  `detail::closed_not_canceled` is `raising`'s closed mapping, shared with the TAP's read.
  The packet contract's converted cases run on both TAPs.
- `block_file` throws (decision 0096, 13j E8 Block devices; README, Errors): `open`
  returns the file and throws `invalid_argument` or `raise_failure`'s kind for the errno;
  read, write and flush throw through `io::raise_block_failure`. A write to a file opened
  read-only is `state_conflict` (`read_only`), was `unsupported`.

- The UDP socket throws (decision 0096, 13j E8 Datagrams; README, Errors):
  `udp_socket::bind` and `udp_socket_source::open()` return the socket and throw
  `state_conflict`, `invalid_argument` or `io_failure`; receive and send keep
  `io::is_datagram_outcome`'s values and throw `state_conflict` (`closed`),
  `invalid_argument` (`message_too_long`) and `io_failure`; `set_ttl` returns nothing and
  throws. `uring::legacy` gains `udp_socket`, `udp_socket_source` and `bind`;
  examples/udp_echo.cpp (since removed) uses the converted form. `uring_test`'s datagram fixture
  declares `throws_failures` and runs `icmp_error_is_value` (a socket with `IP_RECVERR`
  sending to a closed port).

- The TCP stream, listener and `connect` throw (decision 0096, 13j E8 Streams; README,
  Errors): `tcp_listener::listen` returns the listener, `connect` an `io::outcome`,
  `shutdown_write()` nothing; a write after the shutdown is `state_conflict` (`closed`),
  which was `invalid_argument`; a read into a full lease throws `invalid_argument` (it
  read 0 bytes, as end of stream); an operation pending at `close()` completes `closed`,
  not `canceled` (`op_payload::fd_closed`); an owned, gather or shutting-down send cut
  short by a requested cancel is `canceled`, which was `io_failure`
  (`op_payload::cancel_asked`). `vtr/uring/legacy.hpp` keeps the old form.
  `uring_test`'s fixtures declare `throws_failures`; the stream suite's
  `closed_end_throws` and `misuse_throws` run there.

- `tcp_stream::abort()` (`io::abortable_stream`): `SO_LINGER` with a zero timeout, then
  close, so the peer gets a reset; the stream contract's abort cases in `uring_test`
  (mutation: `tests/mutations.json`).

- `block_file`: an `io::block_device` over a file or a block device (decision 0051),
  passing the block contract in `uring_block_test`. A short write (the file size limit
  reached mid-write) is tested to fail with `io_failure` (review P12S-34).
- `tcp_stream_source`: kernel TCP connections for a DNS resolver's TCP retry
  (`dns::stream_source`, RFC 7766); it passes the stream source contract (`uring_test`
  "stream source contract: ...").
- `udp_socket_source`: fresh kernel UDP sockets on random ephemeral ports, a DNS resolver's
  `socket_source` (review P9R-8); it passes the socket source contract
  (`vtr/io/testing/socket_source_contract.hpp`) in `uring_test`.
- `segmenting_tap_device` (review P9R-3): a TAP with `IFF_VNET_HDR`, the Linux
  `io::segmenting_packet_device` (TCP segmentation and checksum offload toward the
  kernel); passes the shared segmentation contract with virtio-net and the simulator.
- `tcp_stream::write_gather` (`io::gather_write_stream`): one `IORING_OP_SENDMSG` per
  gather table.
- Known hazard, new: **a zero-copy send's lease outlives its completion** (README "Known
  hazards").
- A zero-copy send completes its caller at the send's own completion; the ring keeps the
  lease until the kernel's notification (a send canceled while the peer does not read
  no longer waits for it). After such a send fails, the caller's lease comes back empty.
- A `flush_and_shutdown_write` that failed before it was submitted leaves the stream
  writable (it refused writes from then on). Known hazard: "A `flush_and_shutdown_write`
  that failed once submitted leaves the stream refusing writes".
- Known hazard: "Destroying a ring (or a TAP device) with operations pending resumes their
  coroutines inside the destructor".

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): kernel failures are not injected in tests; a full submission queue delays cancels; a failed `write_owned` may have sent part of its lease; a `flush_and_shutdown_write` that failed leaves the stream refusing writes; on the `COOP_TASKRUN` fallback completions wait for the next enter; a zero-copy send cannot be canceled while the peer does not read.

- `tcp_stream::set_zero_copy`: owned writes as `IORING_OP_SEND_ZC` (completing with the kernel's notification), off by default; `ring_stats::zero_copy_sends`.
- `uring::doorbell` (eventfd read on the owner's ring, rung from any thread) for cross-core wakeups, and `tcp_options::reuse_port` (SO_REUSEPORT), for multicore compositions (decision 0029).
- Write options on `tcp_stream` (decision 0027): `flush_and_shutdown_write` links `IORING_OP_SHUTDOWN` after a whole-region send; the reaper records a linked pair's first CQE and completes the slot with the second. `ring::reserve_sqes`. A write after a shutdown fails with `invalid_argument` (was the kernel's `EPIPE`).
- `tcp_stream`, `tcp_listener` and `udp_socket` declare `endpoint_type` (decision 0026); `udp_socket::receive_from` completes with `datagram_info<>`.
- Fix: closing a socket canceled its operations by descriptor number; if that cancel was not submitted at once (EBUSY or EAGAIN on enter), the kernel resolved the number later, possibly against a new socket, and the old operations stayed live. Each is now canceled by its own key. `udp_socket::fd()` added.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `poll()` enters the kernel only when completions wait for it (`IORING_SETUP_TASKRUN_FLAG`), not on every pass with anything in flight; submissions also run deferred task work (`GETEVENTS` with no minimum). Against the baseline: linux-tap discard +5%, linux-sockets chargen +8%, the rest within noise. Without the second part linux-tap chargen lost 7%.
- `tcp_options` for `tcp_listener::listen` and `connect`: Nagle is on unless `nodelay` (it was always off, unlike the kernel's and the native stack's default). Accepted streams inherit it; accept no longer makes a `setsockopt` call.
- `tap_device` reports the interface's MTU (at most 1500); it always reported 1500.

- `udp_socket::set_ttl`: IP TTL for unicast and multicast datagrams; 0 restores the kernel's defaults.

- Breaking: construct a `sized_ring<max_ops>` (default 1024, at most 32768); `ring` is its base. Every ring used to have room for exactly 1024 operations. A ring with fewer operations than submission entries still sets up: the completion queue is at least the submission queue's size, which the kernel requires.
- Fix: `flush()` retried a persistent `io_uring_enter` error forever, and reaped (resuming coroutines) from inside `sqe()`. It no longer reaps; `EAGAIN`/`EBUSY` leave the SQEs for the next poll, other errors panic.
- Fix: a cancel was dropped when the submission queue was full, leaking an operation that never completes on its own; it is now retried by `poll()` and `wait()`.
- Fix: `wait()` returned at once with nothing in flight and no deadline, so a loop around it spun; it now blocks until a signal.
- Fix: a failed ring mapping left `MAP_FAILED` for the destructor to unmap.
- Fix: `udp_socket::local_endpoint` reported 127.0.0.1 for a wildcard bind; it now reports INADDR_ANY. Socket option failures were ignored; they now fail the bind, accept or connect.
- `ring::set_enter_hook` (test seam), `ring_stats::submits_deferred` and `cancels_deferred`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- `tcp_stream::write_owned` (`MSG_WAITALL`).
- errno mapping covered by tests.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
