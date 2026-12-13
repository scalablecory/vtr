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
  their text forms.
- `block.hpp`: the block-device geometry, write option and shared argument checks.
- `cancel.hpp`: `cancel_source`, `cancel_token`, `cancel_registration`.
- `completion.hpp`: `completion<T>`, an operation's status with its buffer.
- `error.hpp`: `io::error`, `result<T>`, and what an accept loop does after a failure.
- `gather.hpp`: the `io::gather` table of a gather write.
- `op_table.hpp`: operation slots with generation IDs for completion-based backends.
- `slot_awaiter.hpp`: the awaiter over an `op_table` slot (ownership, cancellation,
  abandonment).
- `stream_util.hpp`: `write_all`, `send_owned` and `write_all_gather` over any stream.
- `timer.hpp`: the timer service protocol clients need, and `pause_until`.
- `testing/report.hpp`: result reporting for the contract suites.
- `testing/stream_contract.hpp`, `testing/datagram_contract.hpp`,
  `testing/packet_contract.hpp`, `testing/segmentation_contract.hpp`,
  `testing/block_contract.hpp`, `testing/clock_contract.hpp`: the contract suites every
  implementation's tests run.
- `testing/socket_source_contract.hpp`, `testing/stream_source_contract.hpp`: the suites
  for sources of fresh datagram sockets and of TCP connections.
- `testing/scripted_stream.hpp`: a byte-stream test double driven one operation at a time.
- `testing/failing.hpp`: I/O objects whose every operation fails at once, to test that a
  retry loop suspends on failure.

## Public API
- `vtr/io/concepts.hpp`: `byte_stream`, `owned_write_stream` (`write_owned(lease)`:
  the stream takes the lease and sends it without a copy), `gather_write_stream`
  (`write_gather(lease)`: the ranges of an `io::gather` table, `vtr/io/gather.hpp`, kept
  in the lease the write owns, copied or borrowed, in one write; `write_all_gather` in
  `stream_util.hpp` sends a table on any stream, range by range where the stream has no
  `write_gather`), `stream_listener`, `datagram_socket`,
  `packet_device` (with `segmenting_packet_device`, one that cuts a TCP frame of several
  segments, its checksum field holding the pseudo-header sum over the whole length, into
  segments of a given size: `try_transmit_segmented`, up to
  `packet_capabilities::tso_max_frame` bytes; its contract suite,
  `vtr/io/testing/segmentation_contract.hpp`, is passed by virtio-net, the Linux
  `uring::segmenting_tap_device` and netstack's test `offload_port` over a simulator
  port, `libraries/net/netstack/tests/sim_network.hpp`), `block_device`
  (decision 0051: `geometry()`, `read_blocks(lba, count, lease)`,
  `write_blocks(lba, lease[, fua])`, `flush()`; the geometry and the shared argument
  checks in `vtr/io/block.hpp`; the durability model, unflushed writes lost, torn or
  reordered and flushed or FUA ones kept, is in the concept's comment), `event_source`,
  `blocking_event_source`. Listeners and
  datagram sockets name their endpoints as `endpoint_type` (decision 0026), so the
  concepts, `datagram_info<E>` and the contract suites hold for any address family:
  `simulation_contracts_test` runs the datagram contract over IPv4-mapped IPv6 endpoints.
- `vtr/io/completion.hpp`, `error.hpp`, `address.hpp`: `completion<T>{status, buffer}`,
  `datagram_info<E = ipv4_endpoint>`, `io::error`, `result<T>`, IPv4/MAC addresses, the
  `endpoint` concept (`address_type`, `address()`, `port()`, ordering, bounded
  `format(e, out)` of at most `E::text_max` characters) and `ipv4_endpoint`, which meets it;
  `ipv6_address` (classes, groups, prefixes, solicited-node and IPv4-mapped forms) and
  `ipv6_endpoint`, also an endpoint; RFC 5952 text and strict `parse_ipv4`/`parse_ipv6`
  (fuzzed: `address_text_fuzz`).
- `vtr/io/cancel.hpp`: `cancel_source`, `cancel_token`, `cancel_registration`.
- `vtr/io/op_table.hpp`, `slot_awaiter.hpp`: backend-owned operation slots with
  generation IDs, and the awaiter implementing ownership, cancellation and abandonment for
  completion-based backends.
- Write options (decision 0027): `write` and `write_owned` take an `io::write_option`
  after the token: `none`, `flush` (what a layer holds goes downstream now, and the
  downstream flushes in turn) or `flush_and_shutdown_write` (then no more writes; the
  peer reads EOF after this data, and TCP puts the FIN on the last segment). The option
  takes effect once the write accepted its whole region; later writes fail with
  `invalid_argument`. The stream contract checks all three on every backend.
- `vtr/io/stream_util.hpp`: `write_all`; `send_owned` (`write_owned` where the stream
  has it, otherwise `write_all` and release). Both take the option and pass it with each
  write, so it applies to the last bytes; with an empty region it is still written once.
- Example: `examples/async_io_example.cpp`.
- `vtr/io/testing/*.hpp`: contract suites (stream, datagram, packet, clock, block,
  segmentation, socket source, stream source), used by every
  implementation's tests; `socket_source_contract.hpp` for sources of fresh datagram
  sockets (`dns::socket_source`: each on its own port, ports with no stride between them;
  `dns_test` on the native stack, `uring_test` on kernel sockets);
  `stream_source_contract.hpp` for sources of TCP connections (`dns::stream_source`: a
  connection carries bytes both ways, a closed port refuses, a canceled token gives no
  stream; the same two tests).
  `scripted_stream.hpp`: a byte-stream test double with no peer, for protocol tests that
  must decide each write's fate (complete, cut short, fail, hold an owned lease) and feed
  reads by hand; fixed capacity, no allocation. Not an implementation of the contract.

## Ownership and lifetime
An operation owns the lease passed to it until terminal completion and returns it in the
completion. Destroying a suspended awaiter abandons the operation; the backend keeps the
buffer until it is really done with it. Late completions for a freed and reused slot are
detected by generation and ignored.

## Cancellation
A `cancel_token` request makes the operation finish early with `error::canceled`; callbacks
only ask the backend to stop, they never resume coroutines. Cancellation is not reclamation.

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
- Fixed limits: an `op_table<N>` holds N operations in flight; a backend refuses the
  next with `no_buffer_space`. Generations (32 bits per slot) detect stale completions;
  a completion delayed across 2^32 reuses of its slot would match, which no backend's
  completion latency comes near.
- Allocation: none; operations own the caller's leases.
- Frames: operations are awaiters and take none; so is `pause_until` (the service's
  sleep awaiter). `write_all` and `send_owned` are coroutines of one frame each (from the
  allocator passed as `std::allocator_arg, a`, its type a template argument, else the
  default pool).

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
  rejected by generation; an abandoned slot keeps its buffer until terminal completion;
  the slot awaiter inline, deferred, canceled and abandoned; addresses; `pause_until`
  suspends on the service's sleep, passes its instant and token through and ends on
  expiry and cancellation alike, with no frame of its own ("pause_until is the service's
  sleep"). `executor_test` runs it on the executor ("pause_until waits out every period").
  Mutation (`tools/mutate.py`, linux-gcc, 2026-12-13): `pause_until` passing an empty
  token instead of the caller's, `[killed]` by `async_io_test` and by `executor_test`.
- The contract suites run against every implementation in the table above, in each
  implementation's own tests. The block contract (`vtr/io/testing/block_contract.hpp`)
  writes from a lease whose data starts 4 KiB into its storage (`write_offset`), and
  checks that flushed and FUA writes survive a power cut that loses every unflushed
  write (`flush_durable`) on fixtures that can cut the power (`lose_unflushed()`: the
  simulated device; elsewhere the case passes without checking).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py async_io_bench`.

| Benchmark | ns/op |
|---|---|
| op slot allocate, abandon, complete | 10.9 |
| cancel register and unregister | 4.9 |
