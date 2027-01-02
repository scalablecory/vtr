# uring

Status: preview (0.4.0). Linux only (hosted). Decision 0017.

Names: target `vtr::uring`, include `<vtr/uring/...>`, namespace `vtr::uring`.

From-scratch io_uring backend: raw syscalls, no liburing. It gives the portable libraries
Linux's TCP, UDP, files and TAP devices through `async-io`'s concepts, so the code written
for them runs here unchanged; it is not a general Linux system-call wrapper (no Unix
sockets, no byte-granular files). [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the kernel parses the network; completions come from the kernel)
Footprint gate: `uring_footprint`, `m1_footprint_linux`, `m1_footprint_tap`

- The ring (raw syscalls, mmapped queues), an `io::blocking_event_source` whose
  operations in flight grow with the memory it can get (decision 0124), and a monotonic
  clock.
- Kernel TCP streams and listeners, UDP sockets and the socket sources a DNS resolver
  takes, all data transfer through the ring.
- The same over IPv6, dual-stack as the native stack's: IPv4 peers seen as mapped
  addresses, a wildcard port taken in both families.
- A TCP stream under decision 0054's contract (`io::stream`), receiving through a
  provided-buffer ring (decision 0053), so an idle connection holds no buffer; beside the
  byte-stream sockets, which are unchanged.
- A TCP stream, in both families, that receives by wait, look and consume (decision 0297)
  through such a ring.
- A doorbell any thread rings to wake the core that owns a ring (decision 0029).
- A TAP as a packet device, plain or with the kernel's segmentation offload.
- A file or block device as an `io::block_device` (decision 0051).

API: `vtr/uring/ring.hpp` (`ring`, `monotonic_clock`), `vtr/uring/net.hpp`
(`tcp_stream`, `tcp_listener`, `connect`, `udp_socket`, `udp_socket_source`,
`tcp_stream_source`), `vtr/uring/net6.hpp` (`tcp6_stream`, `tcp6_listener`, `connect` to
an `io::ipv6_endpoint`, `udp6_socket`, `udp6_socket_source`, `tcp6_stream_source`),
`vtr/uring/multishot.hpp` (`multishot_listener`, one multishot accept request with a
queue bounded by the connection limit), `vtr/uring/buffer_ring.hpp` (`buffer_ring`),
`vtr/uring/exchange.hpp`
(`tcp_exchange_stream`), `vtr/uring/receive.hpp` (`tcp_receive_stream`,
`tcp6_receive_stream`), `vtr/uring/doorbell.hpp` (`doorbell`),
`vtr/uring/tap.hpp` (`tap_device`, `segmenting_tap_device`), `vtr/uring/block.hpp`
(`block_file`). Each header opens with its contract.

The plain `tap_device` has no offloads: the stack computes and checks every checksum. That
costs about 74 ns per full segment each way (ip README) against about 5 µs per segment of
linux-tap chargen, so checksum offload would gain about 3%; the gain worth the header
handling is segmentation offload. `segmenting_tap_device` offloads toward the kernel only,
so receiving stays the plain device's; it passes the packet contract and the shared
segmentation contract (`vtr/io/testing/segmentation_contract.hpp`), which virtio-net and
the simulator's offload port also pass. It has no benchmark numbers: no composition
selects it (the M1 TAP image keeps `tap_device`).

## Files

- `include/vtr/uring/ring.hpp`: `ring` (raw syscalls, mmapped queues),
  `monotonic_clock`, `from_errno`, and the base operation kinds (`transfer_ops`,
  `recv_ops`, `send_ops`, `send_all_ops`, `read_ops`, `gather_send_ops`).
- `include/vtr/uring/net.hpp`: kernel sockets over the ring: `tcp_stream`,
  `tcp_listener`, `connect`, `udp_socket`, their sources and `interface_address`.
- `include/vtr/uring/net6.hpp`: the dual-stack IPv6 sockets: `tcp6_stream`,
  `tcp6_listener`, `connect` to an IPv6 endpoint, `udp6_socket`, their sources (a
  dual-stack resolver's sockets and connector's connections), their operation kinds.
- `include/vtr/uring/multishot.hpp`: `multishot_listener` over `tcp_listener` or
  `tcp6_listener` (`IORING_ACCEPT_MULTISHOT`, rearmed when the kernel ends the request),
  its accept awaiter, `multishot_queue` (the connections no accept waits for) and
  `multishot_stats`; `src/multishot.cpp` the queue's submission, completions and memory.
- `include/vtr/uring/legacy.hpp`: the TCP types, `listen`, `connect`, the UDP socket, its
  source and `bind` (each in both families) in the form from before decision 0096
  (`uring::legacy`), for callers not yet converted.
- `include/vtr/uring/buffer_ring.hpp`: `buffer_ring`, a provided-buffer ring
  (`IORING_REGISTER_PBUF_RING`) over buffers taken from a pool as receives need them,
  refilled as readers release them, and its config and counts.
- `include/vtr/uring/exchange.hpp`: `tcp_exchange_stream`, a TCP socket under the
  `io::stream` contract, and its operation policies.
- `include/vtr/uring/receive.hpp`, `src/receive.cpp`: `tcp_receive_stream` and
  `tcp6_receive_stream`, a TCP socket as an `io::receive_stream` over `receive_buffers`,
  and its wait.
- `include/vtr/uring/receive_buffers.hpp`, `src/receive_buffers.cpp`: `receive_buffers`,
  the `buffer_ring` of those streams, which keeps the line of who found no buffer.
- `include/vtr/uring/detail/flow_trial.hpp`, `src/flow_trial.cpp`: the trial that says
  whether the kernel's receive for many arrivals has its bound and tells its end.
- `include/vtr/uring/tap.hpp`: `tap_device` and `segmenting_tap_device`, a TAP as a
  packet device.
- `include/vtr/uring/block.hpp`: `block_file`, a file or block device as an
  `io::block_device`, and its read, write and flush operations.
- `include/vtr/uring/doorbell.hpp`: `doorbell`, an eventfd any thread rings to wake the
  core that owns a ring.
- `include/vtr/uring/hold_datagrams.hpp`, `src/hold_datagrams.cpp`: `hold_datagrams`, how
  much a UDP socket holds while its program is busy, and the line for a person when the
  system allows less. Linked by who calls it; its tests are `net-linux`'s
  (`net_linux_descriptors_test`).
- `include/vtr/uring/waiting.hpp`, `src/waiting.cpp`: the UDP sockets' `receive_waiting`
  (`io::waiting_datagram_socket`), by recvmmsg(2): up to 16 datagrams for one system call.
- `include/vtr/uring/never_fragment.hpp`, `src/never_fragment.cpp`: the UDP sockets'
  `never_fragment` (`io::whole_datagram_socket`), for a descriptor.
- `include/vtr/uring/ring_counts.hpp`: `ring_counts`, the system calls by reason and the
  operations by kind, for a program that compiles `src/ring.cpp` itself with
  `VTR_URING_COUNTS` and defines `counts_of_this_thread()`. The library has none of it.
- `src/ring.cpp`: ring setup and teardown, submission, reaping, cancellation, `wait`
  and errno mapping.
- `src/net.cpp`: address conversion, the sockets' opening (both families), `connect` and
  `interface_address`.
- `src/tap.cpp`: attaching to a TAP (with or without the virtio-net header) and its
  receive and transmit paths.
- `src/block.cpp`: `block_file::open` (statx without glibc's wrapper) and the block
  operations.
- `src/doorbell.cpp`: opening and ringing the doorbell.
- `src/buffer_ring.cpp`: registering the buffer ring, taking buffers from the pool and
  giving the surplus back, handing a filled buffer out as a lease, putting it back on
  release, and refilling the ring after a receive found it empty.
- `src/exchange.cpp`: the exchange stream's state, its receive, send and NOP
  completions, close and abort.
- `src/exchange_state.hpp`: private exchange state, bounded SEND length and terminal
  completion seam.

## Ownership, cancellation, allocation

### Ownership and lifetime

Each operation owns its lease in a ring slot until the terminal CQE, even if the awaiting
coroutine is destroyed. Closing a socket cancels its operations, and the ring keeps its
descriptor open until the last of them has ended (`ring::close_fd`): the kernel resolves
some operations' descriptors by number only when it issues them (an SQE whose submission
was deferred; a linked `IORING_OP_SHUTDOWN`, which an io-wq worker issues after its send
on kernels such as 6.14), and a number released earlier could be a new socket's by then.
The ring must outlive its sockets; destroying the ring waits for outstanding operations.
`ring::descriptor_freed()` fires at each close the ring makes, at once or at the deferred
one, so a server's wait for a free descriptor (`io::accept_loop`) wakes when the number
is free rather than at the connection's end.

A `multishot_listener`'s request keeps one slot through all its completions; the
connections no accept waits for are the listener's (its queue) until an accept takes one,
and closing the listener closes them. Its queue state lives on the heap (`new`, so the
listener can move with the request in the kernel), freed by the listener's close, or by
the accept waiting then, once it resumes. A request no accept waits on when the listener
closes is abandoned: its last completion frees the slot and closes any connection it
brought. The queue holds descriptors: a process that keeps EMFILE from accept by its
RLIMIT_NOFILE counts `limit` of them for each multishot listener, and one more for the
connection it closes as overflow (the Linux web host's `descriptors_needed`).

A `tcp_exchange_stream`'s state is allocated with it and freed once the handle is gone
and its last operation in the kernel ended; a write's bytes stay the writer's and are sent
from where they are. A received buffer is the reader's lease and goes back into the
`buffer_ring` when dropped. The `buffer_ring` must outlive its streams, their operations
and its leases (destroying it with a lease out panics), and the ring the buffer ring.

A `tcp_receive_stream` keeps what it received until the reader consumes it, each buffer
with a count of its holders: the stream, the leases of `take()`, an operation that writes
behind its bytes. The last one gives it back. Its state lives until the kernel's last
operation has ended. The `receive_buffers` outlive the open stream and every lease (else
they panic); a closed stream's last operation may end after them.

### What lies where when a reader is slow

A wait for a first byte on a `tcp_receive_stream` begins one receive for many arrivals,
which spares a submission for each request. The kernel ends it once half a buffer's bytes
came, so less than two buffers' bytes come before somebody asks, and they are copied into
pages and hold no buffer. That needs a kernel that passes a trial (Linux 6.17, with a
repair: "Known hazards"), a buffer in the kernel's ring and a
`most_unread` of more than that; else a receive is in the kernel only while somebody
waits. All other bytes stay in the kernel's socket buffer, and a slow reader bounds what
we hold: `wait(beyond)` leaves at most `beyond` bytes and two buffers' more with the
stream, and never more than its `most_unread` (1 MiB unless the program says otherwise).
`full` says that `beyond` is as large as that. The memory follows the bytes and not the
segments in which they came: two buffers at most, or one block with room for as much again
as lies in it, or for 64 KiB where a fast sender fills what it is offered; twice that for
the moment in which a block is replaced. With the kernel's buffer (`net.ipv4.tcp_rmem`,
often up to 6 MiB, which Linux sizes itself) that is all that a peer can have sent and
nobody read.

The peer's window is the kernel's: it opens as bytes are received out of the socket
buffer, which a wait does. `consume()` gives the buffer back and opens nothing by itself.

### Cancellation

Token cancellation submits `ASYNC_CANCEL`; the operation completes with `error::canceled`
(or with data, if it won the race). A cancel that finds the submission queue full is kept
on its slot and sent by the next `poll()` or `wait()`.

### System calls

`flush()` enters to submit. `wait()` enters to block, and the same entry submits what is
queued. So the first `poll()` after a `wait()` that finds something new to submit leaves
it: a loop with nothing else to do sleeps next, in one entry instead of two. When the loop
goes round instead, the next `poll()` submits it; nothing waits longer than that one pass,
in which the loop runs 64 tasks at most unless told otherwise. A ring that is only ever
polled, because the loop sleeps in another source, submits in each `poll()`. `poll()` also
enters to run deferred completions, only when the kernel says some wait
(`IORING_SETUP_TASKRUN_FLAG`: it sets `IORING_SQ_TASKRUN`, or `IORING_SQ_CQ_OVERFLOW`;
`uring_test` "poll enters the kernel only when completions wait for it"), and takes along
what is new. `ring::stats()` counts the entries, SQEs and CQEs; why each entry was made, a
program built with `ring_counts.hpp` can say.

A stream's write with `io::more` or `io::write` goes with the others of the turn, those of
all connections in one entry. One with `io::flush` calls `flush()` itself: eight
connections that flush in one turn are eight entries, and eight that write are one
(`uring_levels_test`).

A loop that ends right after a `poll()` can leave a write on the ring that nobody awaits.
It is not lost: closing a descriptor and the ring's own end submit what is left first. A
program that keeps both open and does something else for long after its loop can send it
sooner with `ring::flush()`.

### Failures of the ring

`flush()` never reaps (it runs inside submissions, and reaping resumes coroutines). When
`io_uring_enter` reports `EAGAIN` or `EBUSY` (kernel resources, CQ overflow), the SQEs
stay published and are submitted by the next `poll()` or `wait()`, which then sleeps at
most 1 ms: a bounded retry, not a spin. Any other error from `io_uring_enter` panics with
its errno: operations already in the kernel may still write into their buffers, so they
cannot be failed and their buffers reused. `wait()` with nothing in flight and no deadline
blocks until a signal (returning would make the caller's loop spin). `set_enter_hook` is a
test seam that replaces `io_uring_enter` with injected results.

### Locality and concurrency

Single issuer: one thread per ring.

### Pay-for-use

Separate library; nothing else depends on it except Linux composition roots.

### Errors

The TCP stream, listener, `connect` and `tcp_stream_source` are converted (decision 0096,
async-io's README, Errors): reads and writes throw `connection_failure` (reset, aborted,
timed out), `state_conflict` (`not_connected`) for a write with `io::end` whose
linked shutdown finds the peer gone (`ENOTCONN`: under Known hazards),
`state_conflict` (`closed`) for an operation pending at `close()` (its
cancel is reported as `closed`, not `canceled`: `op_payload::fd_closed`), one started
after it, or a write after the shutdown, `invalid_argument` for a read into a lease with
no spare room (the kernel would complete it with 0, end of stream), and `io_failure` for
another errno; `canceled`, `no_buffer_space` (no slot or SQE) and end of stream stay
values; a whole-region send that a requested cancel cut short is `canceled` too
(`op_payload::cancel_asked`), not `io_failure`. The lease goes back to its pool before
the throw. `listen` throws
`state_conflict` (`address_in_use`), `invalid_argument` (`address_unavailable`) or
`io_failure`; `connect` throws `connection_failure` for a refusal, timeout or no route;
accept's values are `io::is_accept_outcome`'s (`closed`, `canceled`, `no_buffer_space`,
`connection_aborted` and `connection_reset` for a connection given up before it was taken,
`no_descriptors` at the process's or the system's descriptor limit); another errno throws
`io_failure`.
`shutdown_write()` throws `state_conflict` (`closed`) on a closed stream.

The UDP socket and `udp_socket_source` are converted too: `udp_socket::bind` (and the
source's `open()`) throws `state_conflict` (`address_in_use`), `invalid_argument`
(`address_unavailable`, an address not ours), `out_of_space` (`no_descriptors` at a
descriptor limit, `no_buffer_space` for the kernel's `ENOMEM` or `ENOBUFS`; `listen` and
`connect` throw the same for their socket) or `io_failure` (a socket option refused);
the socket is closed before the throw. Receive and send keep
`io::is_datagram_outcome`'s values (`canceled`, `no_buffer_space`, and the ICMP-derived
`connection_refused`, `host_unreachable`, `network_unreachable` the kernel reports on a
connected socket or one with `IP_RECVERR`) and throw `state_conflict` (`closed`, pending
at `close()` or after it), `invalid_argument` (`message_too_long`) and `io_failure`
(another errno: `EACCES` for a broadcast without `SO_BROADCAST`, `EPERM` from a firewall).
An unconnected socket without `IP_RECVERR` hears of no ICMP error. `set_ttl` throws
`state_conflict` (`closed`) on a closed socket and `io_failure` if the kernel refuses.

`block_file` is converted (`io::block_device`'s comment): `open` returns the file and
throws `invalid_argument` (`invalid_argument`: a bad block size or transfer limit, a
file under one block, a block size the DIO alignment does not divide; `unsupported`: not
a regular file or block device, or no `O_DIRECT` there) and what `raise_failure` gives
the errno of `open`, `fstat` or the size ioctls (a missing or forbidden path:
`io_failure`); the descriptor is closed before the throw. Read, write and flush throw
through `io::raise_block_failure`, the lease back in its pool first: `io_failure` for a
short transfer and every errno but these, its code kept; `invalid_argument` for a
refused request (and `EINVAL`, `EOPNOTSUPP`); `state_conflict` (`read_only`) for a write
to a file opened read-only, (`closed`) for `EBADF`. Values: the bytes moved, `canceled`,
and `no_buffer_space` (no slot or SQE, `ENOMEM`, `EAGAIN`).

The IPv6 sockets (`net6.hpp`) throw and keep as values what their IPv4 counterparts do,
with the same guarantees; a dual-stack `listen` or `bind` to the unspecified address also
throws `state_conflict` (`address_in_use`) when the port is taken in IPv4 alone.

`tcp_exchange_stream` throws and keeps as values what `vtr/io/stream.hpp` says: reads and
writes throw `connection_failure` (`connection_reset` from the peer's reset or a send to a
peer gone; `connection_aborted` for a write behind one cut partway), `state_conflict`
(`closed`) for an operation pending at `close()` or issued after it, or a write after the
shutdown write, and `io_failure` for another errno; `canceled`, `no_buffer_space` (no slot
or SQE: nothing sent; for a read, no buffer: the buffer ring empty and unable to grow) and
the end of the stream (an empty lease) stay values. A read never waits for a buffer
(decision 0124). A write that threw may have sent part of its bytes. Making one throws
`std::bad_alloc` (the `tcp_stream` keeps its socket) or `state_conflict` (`closed`) for a
closed `tcp_stream`. `buffer_ring`'s constructor throws `invalid_argument` (a bad config,
`unsupported` on a kernel without buffer rings), `out_of_space` (the pool cannot give
`spare` buffers), `state_conflict` (`exists`, the group id taken) or `io_failure`,
everything it took given back first.

The kernel tells a reset or a time-out to one operation only; when that was a write, a
receive after it would look like the peer's end. The ring keeps it (`ring::lost`), so
every stream's read or wait fails with it, as often as it is asked. A peer that had ended
its output and then timed out a write is called lost too.

`tcp_receive_stream`'s `wait` throws and says what `vtr/io/receive_stream.hpp` has, and
`out_of_space` (`no_buffer_space`) when the kernel takes no operation now; nothing that
came is lost by a throw. Making one throws `state_conflict` (`closed`) or
`invalid_argument` (a buffer ring whose `headroom` is below
`io::received_pieces::head_size`, a `most_unread` of 0 or over 1 GiB), and the socket
stays the caller's. Its writes throw as `tcp_stream`'s.

The TAP devices are converted (`io::packet_device`'s comment, `vtr/io/packet.hpp`). A
receive throws from its awaiter's `await_resume`, the lease back in its pool first:
`io_failure` for a failed read (`EBADFD` once the interface was deleted under the
descriptor, `EIO`), after which the device is failed; `state_conflict` (`closed`) for a
read the descriptor's close ended; `invalid_argument` for a lease with no spare room; the
segmenting TAP also `io_failure` for a read too short for its virtio_net_hdr
(`rx_short`). `try_transmit` throws before taking the frame (the lease freed during
unwinding): `invalid_argument` for a frame `io::frame_fits` refuses (empty, over the MTU
and header, 4 bytes more with an 802.1Q tag), and for the segmenting TAP a segment size
of 0 or over 65535, a frame over `max_segmented_frame` or one its header cannot
describe; `io_failure` once the device has failed (a read did, or a write completed with
`EBADFD` or `EIO`; until the device is destroyed: open it again). Values: the frame's
size, `canceled`, `message_too_long`, and `no_buffer_space` from `try_transmit` (the
queue bound, no slot or SQE; counted in `tx_dropped`). A write that fails after
`try_transmit` returned is counted in `tx_errors`, not reported. The callers' conversion
boundary is netstack's `attach_device` and receive loops. Callers not yet converted
(until 13j's E9) use `vtr/uring/legacy.hpp`.

### Allocation

The ring's op table (`io::growing_op_table`) takes 16 KiB chunks of slots from the page
provider (`alloc::pages`, or the `io::op_page_source` a constructor is given) as
operations go in flight, and gives a wholly free chunk back, keeping one spare. A table
of each descriptor's operations in the kernel (16 bytes per descriptor number, doubled
from 64 as numbers grow) lets `close_fd` walk only its own. An operation that cannot get
a slot's memory fails `no_buffer_space` at once, its buffer kept by the caller.
`init(entries, operations)` sizes the completion queue for the operations expected in
flight (twice the larger of the two, at most `max_completions`); past it the kernel keeps
completions (`IORING_FEAT_NODROP`). The TAP device allocates one small shared block for
in-flight accounting.

A `multishot_listener`'s queue holds at most its `limit` connections (the server's
connection limit): a descriptor each, in a run of the ring's page source that starts at
256 and doubles up to `limit` as it fills. A connection past the limit is closed at once
(`multishot_stats::overflow`); one the page source refuses room for too (`refused`), and
an accept waiting for it then ends `no_buffer_space` (decision 0124: nothing waits).

A `buffer_ring` takes buffers from its pool on demand: `spare` when made, one more
whenever a receive leaves fewer than `spare` in the kernel's ring or finds it empty.
`entries` bounds only the buffers waiting in the kernel's ring; readers may hold any
number besides, up to `max_ids` (the kernel's 16-bit buffer id). A released buffer goes
back into the kernel's ring while it holds fewer than twice `spare` (and fewer than
`entries`), else back to the pool, so an idle ring holds at most twice `spare` and a
steady load takes nothing from the pool per receive. Its costs are an mmapped ring of 16
bytes per slot (`entries`, registered with the kernel), a directory of one pointer per 64
ids (doubled as ids are used), and a block of 64 small records (`new[]`) for each 64
buffer ids it has used (`ids()`), kept until the ring goes. When `max_ids` buffers are
out, a receive that finds the ring empty ends its read `no_buffer_space` at once (counted
in `exchange_stats::no_buffer` and `buffer_ring_stats::refusals`); the data stays in the
socket for the next read. A `tcp_exchange_stream` allocates its state (`new`) when made;
it holds no buffer while no data waits for its reader, and a receive or send uses one ring
slot while in flight.

A `tcp_receive_stream` takes its state (184 bytes) from the general heap, and one ring
slot while somebody waits; who waits for a first byte holds no buffer. 1,000 connections
that had sent five bytes each and then were quiet held 1,012 bytes each of the process
(clang, x86-64, the coroutine that reads included), where a `tcp_stream`'s read into a 4
KiB buffer held 5,026. Bytes that a wait wants together are copied into a block from the
ring's page source, as soon as they lie in two buffers or the rest has not come yet, so
that a silent peer holds no buffer; what comes next goes behind them. An upload of 10 MB
over loopback, whose reader always leaves 10 bytes, took 158 receives.

When no buffer is left and the pool's allocator has reached its limit, a wait that has
something to receive stands in line. Each buffer that a reader gives back is lent to the
first, so nobody who comes later overtakes it. A wait with nothing to receive stays out of
the line, and an end or a reset is told without a buffer. What goes back to the pool by
another way (a writer's buffer from `source()`, a `tcp_exchange_stream`'s on the same
ring) tells nobody: each in the line looks for that once a second.

## Limits and frames

- The TAP device's MTU is at most 1500.
- Each slot's payload holds either family's address (a `sockaddr_in6`, 12 bytes more than
  an IPv4 one).
- A `multishot_listener` queues at most its `limit` connections; a `buffer_ring` hands out
  at most `max_ids` buffers (above).
- Frames: socket and block operations are awaiters and take none; `uring::connect` is one
  coroutine frame, in either family.

## Known hazards
- **Kernel failures are not injected in tests.** `io_uring_setup`, `mmap`, socket and
  TAP setup failures return mapped errors and close what they opened (checked by review,
  not by a test: `research/coverage.md`).
- **A full submission queue delays cancels.** A cancel that finds the SQ full is kept on
  its slot and sent by the next `poll()` or `wait()`, so the operation it targets runs on
  until then.
- **Destroying a ring (or a TAP device) with operations pending resumes their
  coroutines inside the destructor**, canceled. If those coroutines use an executor
  that is already gone, that is a use after free. Stop the tasks and `exec::drain` the
  executor before tearing down either (the web app's `main()`s do; found by the phase 6c
  review).
- **A failed `write_owned` may have sent part of its lease** (`MSG_WAITALL` cut short):
  close the stream rather than retry the write.
- **A write with `io::end` that failed once submitted leaves the stream refusing writes**
  (they throw `state_conflict` (`closed`)): the stream marks the shutdown when the write
  is submitted, since a stream may move while its write is in flight and the completion
  cannot reach it. The send may have gone in part and the shutdown did not happen: close
  the stream. One that failed before submission (canceled first, no slot or SQE) sent
  nothing and leaves the stream writable (`uring_test` "a shutdown write needs two SQEs").
  The write is a whole-region send (`MSG_WAITALL`) with `IORING_OP_SHUTDOWN` linked after
  it (`IOSQE_IO_LINK`); both SQEs carry the slot's key and the slot completes with the
  second CQE. It needs two free SQEs (else `no_buffer_space`, nothing submitted) and
  `IORING_OP_SHUTDOWN` (Linux 5.11; else `unsupported`).
- **An `io::flush` can still wait.** On a `tcp_exchange_stream` it goes only when the
  writes before it on that stream were taken (one send at a time), and on any stream when
  the kernel has no room for a submission (`stats().submits_deferred`), then with the next
  `poll()`. Nagle's algorithm can hold a short one unless `tcp_options::nodelay` is set.
- **On the `COOP_TASKRUN` fallback** (kernels before 6.1 lack `DEFER_TASKRUN`) `poll()`
  never enters the kernel, so completions arrive only when the thread next enters or
  returns from it.
- **A zero-copy send's lease outlives its completion** (opt-in, `set_zero_copy`): the
  caller resumes at the send's own completion (a cancel or timeout ends it at once, the
  peer reading or not), and the ring keeps the lease until the kernel's notification,
  which comes only when the bytes leave the socket: toward a peer that never reads, the
  lease and its slot stay taken until the stream is closed and the peer goes. After a
  failed zero-copy send the lease comes back empty (details under "Not supported").

- **A kernel can lose the end of a multishot receive.** When bytes and the peer's end or
  reset come together, a kernel without the repair a68ed2df7213 ("io_uring/poll: fix
  multishot recv missing EOF on wakeup race", CVE-2026-23473; affected from Linux 5.19 on,
  and 6.18 up to 6.18.19 as the CVE's record says) gives the bytes and never the end. A
  `tcp_receive_stream` uses such a receive only where the kernel passes a trial of just
  that, over a socket pair and a ring of its own, some 40 us when a process makes its
  first `receive_buffers`; else each arrival has its own submission. The trial has not run
  on a kernel with the fault: there is none here. That it can say no is shown with another
  order, in which 6.18.58 tells no end either (`IORING_RECVSEND_POLL_FIRST`, with bytes
  and end there before the submission); the streams never submit so. No other receive here
  is a multishot one.
- **`consume()` opens no window by itself** on a `tcp_receive_stream`. A program that
  consumes and doesn't wait again leaves the peer where the kernel's buffer stopped it.
- **An exchange stream's operation that must end from an event waits for a ring slot.**
  A queued write canceled, and operations pending at close, end from the completion of a
  NOP the stream submits. When the ring's table cannot get memory for its slot, none is
  submitted: the write then ends when the send ahead of it completes.
- **An exchange stream's write cut partway breaks its output**: a write canceled after
  part of it was sent ends `canceled`, and the writes after it throw
  `connection_failure` (`connection_aborted`); close the stream.
- **A peer that resets while a write with `io::end` is in flight can make it throw
  `state_conflict` (`not_connected`)**, not `connection_failure`: the send went, and the
  linked `IORING_OP_SHUTDOWN` found the socket reset (`ENOTCONN`). A visitor that sends
  and closes without reading the answer does it. A loop that catches only
  `connection_failure` lets it escape: catch `vtr::failure`. `uring_test` "a shutdown
  write to a reset peer fails" sees the reset at the send instead, the other order.

## Not supported

- liburing or any third-party code (from scratch, decision 0017).
- Registered buffers and files, multishot receives, SQPOLL. Measured
  2026-12-08 with a raw-io_uring probe (loopback, server thread CPU per message or
  connection, three runs each): multishot receive over provided buffers 10965 to 11490 ns
  per 64-byte ping-pong message against 11477 to 12160 ns for a receive per message
  (about 4%), but provided buffers are the ring's, not the caller's lease, which the
  stream contract would have to allow; a registered descriptor 11284 to 12279 ns (no
  difference). Multishot accept, built since as `multishot_listener`, measured 14190 to
  14715 ns per connection against 17559 to 18421 ns in that probe (about 20%: a single
  accept re-arms through the poll path each time); `multishot_listener` itself has no
  numbers yet.
  `write_owned` is an ordinary `MSG_WAITALL` send by default: the kernel still copies,
  the lease is just released after it. `tcp_stream::set_zero_copy(true)` makes it
  `IORING_OP_SEND_ZC` where the kernel has it (the slot completes with the kernel's
  notification, so the lease is never reused while the kernel reads it; tested by the
  whole stream contract with no stale completion). Off by default: on loopback a
  64 KiB zero-copy owned send took about 3.5 ms against 28 µs ordinary (2026-12-09,
  `uring_bench`, debug build on a loaded machine, so only the ratio means anything): the
  notification comes late there, and each owned write waits for it. Over a real NIC it
  may pay for large sends; measured on a quiet machine with phase 8's carried list.
  Cancellation (phase 7 review, fixed in phase 8): the kernel's notification comes only
  when the queued bytes leave the socket, so the caller is completed at the send's first
  completion (`op_table::complete_retained`) and the slot, holding the lease, is parked
  until the notification (`uring_test` "a zero-copy send canceled while the peer does not
  read completes at once": completes within the cancel, lease kept, all back once the
  peer reads).
- Batching: SQEs prepared during a loop pass go to the kernel in one `io_uring_enter`, the
  one the loop sleeps in when it sleeps next ("System calls"), or earlier when the SQ is
  full or at a write with `io::flush`; there is no other policy.
- Cross-core wakeups use an eventfd `doorbell`, not `IORING_OP_MSG_RING`: any thread can
  ring an eventfd, while MSG_RING needs a ring of the sender's own. Measured 2026-12-09
  (raw-io_uring probe, two threads ping-ponging, 200,000 round trips, three runs, under
  the machine lock at a load of 1.1 to 1.3): MSG_RING 7556 to 7831 ns per round trip
  against eventfd 8009 to 8910 ns, about 0.5 µs per wakeup. Not adopted: cross-core
  wakeups are rare in `multicore-http` (SO_REUSEPORT spreads the connections; a wakeup
  is a handoff to a sleeping core), and it would give up the doorbell's any-thread ring.
- Zero copy over a real NIC and registered buffers (which mainly serve zero-copy sends)
  are measured on phase 14's cloud hosts: this machine has no NIC to measure them on
  (loopback says nothing about either).
- On `tcp_receive_stream`: a receive for many arrivals for a wait that asks for more than
  lies there; each of those is a submission.
- On `tcp_exchange_stream`: multishot and incremental receives (`IOU_PBUF_RING_INC`,
  the "adjacent" refill: the installed kernel header lacks the flag), several sends in
  flight (one at a time keeps their order), `MSG_MORE` for writes issued with `none`,
  an exchange listener (a stream is made from an accepted `tcp_stream`), and IPv6.
- Unix sockets, and files other than as block devices (`block_file`): no byte-granular
  file I/O, no discard.
- On the IPv6 sockets: multicast (no group join), the hop limit (no `set_hop_limit`), an
  IPv6-only socket (`IPV6_V6ONLY` is always off), and scope ids (a link-local peer needs
  its interface's zone, which `ipv6_endpoint` does not carry).
- Kernels without single-mmap rings, extended enter arguments, no-drop completions or
  the probed opcodes: the ring refuses to start rather than degrade.

## Verification

Every socket, the TAP devices and `block_file` pass `async-io`'s shared contract suites
(stream, datagram, clock, socket and stream sources, listener, packet, segmentation,
block) over loopback, a TAP in a namespace and files: `uring_test`, `uring_ipv6_test`,
`uring_multishot_test`, `uring_tap_netns`, `uring_block_test`, `uring_exchange_test`,
`uring_receive_test`. `uring_levels_test` counts the system calls of each write level,
`uring_counts_test` those of a loop's passes and sleeps, `uring_kernel_test` asks the
kernel what a call returns that submits and sleeps, and `uring_descriptor_test` holds the
descriptor-lifetime cases; the guide's three examples run against their outputs
(`*_runs`), and `uring_footprint` is the footprint gate. Each test, with its case count,
is in `tests/README.md`. Mutations: `tests/mutations.json`, each killed but those whose
`why` says why they survive (`tests/README.md` lists them).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py uring_bench`.

| Benchmark | ns/op |
|---|---|
| NOP submit and complete, one per enter | 680 |
| NOP submit and complete, 32 per enter (per 32 NOPs) | 3769 |
| UDP 64-byte datagram over loopback, send and receive | 5190 |

2026-12-09, same machine, median of 5 runs, three runs, under the machine lock at a load
of 1.06 to 1.32: the gather write (phase 8) against the three writes `http`'s chunked
`write_borrowed` made before it.

| Benchmark | ns/op |
|---|---|
| 16 KiB borrowed HTTP chunk over loopback TCP, three writes | 20117 to 21069 |
| 16 KiB borrowed HTTP chunk over loopback TCP, one gather write | 11311 to 11463 |
