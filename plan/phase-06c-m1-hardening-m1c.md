# Phase 6c: M1 hardening (M1c)

Goal: make "implemented" true for the M1 scope. The review of 2026-12-07 read the M1-path
code after M1b was declared and found one confirmed data-path bug, several more bugs,
failure paths that spin or silently drop, mechanisms shipped half-built, and a compliance
record that claims more than was tested. M1b's gates all passed; they measured form. This
phase fixes the findings to the definition in [rules.md](rules.md#what-implemented-means)
without widening the scope (IPv4, single core, HTTP/1.1 server, three compositions). Exit
criteria are the M1c definition in [milestones.md](milestones.md#m1c-definition).

Every item lands as: the test that fails first, the fix, the matrix row and comments
corrected, `tools/check.py gate <component>`. One item per session. An item that turns out
larger than its line is split here, not finished partially. `file:line` references are to
the tree at commit 8d9ae17.

## 1. Bugs

Confirmed or reasoned from the code; each needs its failing test before the fix.

- [x] **tcp: zero-window probe stalls the connection when the peer accepts the byte.**
      `tcp.cpp:959-967` sends the probe byte without advancing `snd_nxt_`/`snd_max_`; the
      peer's ACK of una+1 is then "an ACK of unsent data" (`:527`), answered with a
      challenge ACK and dropped, window field included. Confirmed with a standalone repro
      (window still 0 after two minutes, 7 probes, 3000 bytes stuck). Tests: a peer that
      accepts the probe byte and reopens the window in the same ACK; one that accepts it
      and stays closed; one that refuses it (exists, `tcp_test.cpp:266`).
      Done 2026-12-07: the probe advances SND.NXT and is not timed by the RTO; a closed
      window rolls SND.NXT back to SND.UNA (also when it closes under data in flight, which
      the RTO used to count as losses); a reopened window resends an unacknowledged probe; a
      zero-window ACK is no duplicate ACK. `tcp_test` "a probe the peer accepts ...", "probes
      the peer accepts ... still closed", "... refuses ...", "a lost probe ...", "a window
      closed under data in flight ...", each failing before the fix.
- [x] **tcp: Reno cwnd grows without bound and wraps.** `tcp.hpp:179-184` adds to cwnd on
      every ACK with no clamp and no cwnd-limited check (RFC 7661/5681 2.1 note), with
      ssthresh starting at 0xffffffff; the `uint32` wraps after about 2.9 million ACKs.
      Clamp to the send buffer and the peer's maximum window, grow only when
      cwnd-limited, test at the limit.
      Done 2026-12-07: growth (and recovery inflation) stops at the largest window the peer
      has offered, and happens only when the flight the ACK answers is at least half of
      cwnd. The send buffer is no bound: lent spans make it unbounded, and the flight never
      exceeds the peer's window anyway. `tcp_test` "cwnd stops growing at the peer's largest
      window", "an application-limited sender does not grow cwnd", "reno growth and recovery
      inflation stop at the cap and never wrap".
- [x] **tcp: NewReno partial ACK does not deflate cwnd** (`tcp.cpp:566-572`; RFC 6582 3.2
      step 5). The matrix calls it "met more conservatively"; it leaves cwnd inflated.
      Done 2026-12-07: `congestion_controller::on_partial_ack`; `tcp_test` "a partial ACK
      deflates cwnd and retransmits the next hole (RFC 6582 3.2)" fails without it.
- [x] **tcp: bad ACK in SYN-RECEIVED is dropped without a reset** (`tcp.cpp:515-519`, a
      no-op `rst_now_ = false;`; RFC 9293 3.10.7.4).
      Done 2026-12-07, with the same gap in SYN-SENT (3.10.7.3): both answer
      <SEQ=SEG.ACK><CTL=RST> and keep their state. `tcp_test` "an unacceptable ACK in
      SYN-RECEIVED ...", "... in SYN-SENT draws a reset unless it carries one"; matrix rows
      120 and 121 of rfc9293.md.
- [x] **tcp: delayed-ACK "full-sized segment" is judged against the send MSS**, not the
      receive MSS.
      Done 2026-12-07: the peer's sending MSS is estimated from the largest segment
      received (from 536, up to our advertised MSS). `tcp_test` "every second segment is
      acknowledged when the peer sends below our MSS" fails without it.
- [x] **sync: `channel::send` loses values.** `sync.hpp:258-281`: a new sender barges past
      queued ones (`await_ready` does not check `senders_.empty()`), and the woken sender
      gets `no_buffer_space` with its value gone. Fix the fairness and the comment at
      `:278`; test with a full channel, two queued senders and a barging third.
      Done 2026-12-07: handoff in FIFO order on both sides (receivers had the same race:
      a woken receiver got `nullopt`). `sync_test` "a channel sender woken for a slot keeps
      it against a barging sender", "a channel receiver woken for a value keeps it against a
      barging receiver" fail without it; "queued channel senders fail with canceled or
      closed and send nothing".
- [x] **netstack: closing a listener leaks half-open connections that complete later**
      (`stack.cpp:1529-1547`): unattached, never reclaimed.
      Done 2026-12-07: they are reset with the backlog (so are completed connections a
      full backlog had not taken). `netstack_ipv4_test` "closing a listener resets its
      half-open connections" fails without it.
- [x] **netstack: no ICMP echo reply for requests over 1480 bytes** (`stack.cpp:800`).
      Reply through reassembly-sized buffers or truncate as RFC 1122 3.2.2.6 allows; fix
      the matrix row either way.
      Done 2026-12-07: truncated to one frame (3.2.2.6 makes truncation a MUST when
      fragmentation on send is not implemented, which it is not). `netstack_ipv4_test` "an
      echo request larger than a frame gets a truncated reply"; rfc1122.md row 59.
- [x] **netstack: `write_awaiter` reports `canceled` on a spurious wake.**
      Done 2026-12-07: the wake is a handoff (the stack writes for the waiting writer when
      room appears), so a write between the wakeup and the resumption cannot take the
      room; `canceled` is now reported only for cancellation. `netstack_ipv4_test` "a writer
      woken for room keeps it against a barging write" fails without it.
- [x] **uring: `flush()` spins forever on a persistent errno** and reaps (resuming
      coroutines) re-entrantly from inside `sqe()` (`ring.cpp:196`); a cancel is dropped
      when the SQ is full (`:215`); `wait()` returns at once with nothing in flight, so
      the loop busy-spins (`:273`); `MAP_FAILED` is passed to `munmap` (`:109-119`).
      Done 2026-12-07: `flush()` never reaps; `EAGAIN`/`EBUSY` defer to the next poll (and
      `wait()` then sleeps at most 1 ms), other errnos panic (in-flight buffers cannot be
      reclaimed); deferred cancels are kept on the slot and retried; `wait()` with nothing
      in flight blocks until a signal. A test seam (`set_enter_hook`) injects enter
      results. `uring_test` "a deferred submission is neither reaped inside flush nor
      retried in a spin", "a cancel that finds the submission queue full is sent later",
      "wait with nothing in flight blocks until a signal instead of returning", "a
      persistent submission error panics instead of spinning", each failing (or hanging)
      on the old code. The `MAP_FAILED` fix has no test: the old `munmap(MAP_FAILED)`
      failed with `EINVAL` and had no other effect.
- [x] **uring net: `local_endpoint` rewrites INADDR_ANY to 127.0.0.1**
      (`net.cpp:175-180`); `setsockopt` results are ignored.
      Done 2026-12-07: `local_endpoint` reports what `getsockname` does; every
      `setsockopt` is checked and fails the bind, accept or connect (closing the socket).
      `uring_test` "a wildcard-bound UDP socket reports INADDR_ANY, not loopback" fails
      without the fix; "a socket option that fails fails the bind and closes the socket"
      covers the failure path (multicast membership, the one option a valid socket can be
      refused; the others have no failure reachable without injection).
- [x] **simulation: trace hashes depend on process history** (`devices.cpp:75`, a static
      `next_tag`), which breaks the determinism the simulated twin rule relies on.
      Done 2026-12-07: tags come from the backend (`io_backend::next_tag`); no other
      mutable static is left in the simulator. `simulation_lifetime_test` "a stream's
      trace does not depend on what ran earlier in the process" fails without it.
- [x] **virtio: `pci_transport::reset()` waits forever** for the device to read back 0
      (`pci_transport.hpp:89`); the receive copy path truncates and reports success
      (`net.hpp:434`); `DEVICE_NEEDS_RESET` is never looked at after init.
      Done 2026-12-07: `reset()` is bounded and returns false (the transport concept now
      requires a `bool`); `init` fails with `init_error::reset_timeout`, and shutdown or
      an init failure with buffers posted panics rather than release memory the device
      may still write. A frame larger than a too-small caller buffer completes with
      `message_too_long` (counted in `rx_too_long`) and its slot is reposted. Tests in
      `virtio_test`: "a frame larger than a small caller buffer is reported, not
      truncated" (fails without the fix), "a device that does not reset fails
      initialization and takes nothing", "a device that does not reset at shutdown is
      fatal, not a use-after-free". `DEVICE_NEEDS_RESET` is the section 3 item below.
- [x] **tcp: dead code and a false comment in `connection::reset()`** (`tcp.cpp:240-252`).
      Done 2026-12-07: the `clear()`/`take_released()` loop ran on a freshly constructed
      buffer and did nothing; removed. The header now states the real contract (reset
      forgets lent tokens; the lender, netstack's `release_conn`, reclaims them), pinned
      by `tcp_test` "reset forgets a previous connection's lent spans; the lender reclaims
      them". No behaviour change, so no test fails without it.
- [x] **tcp: out-of-order data past a full range set was not tracked** (found
      2026-12-08 while verifying section 4: `interop_linux_tap` failed 3 runs in 4,
      `interop_uefi` 4 in 10, an upload stalling under netem `delay 20ms 5ms`). Done
      2026-12-08: ranges merge transitively and the nearest to RCV.NXT are kept; stat
      `ranges_dropped`. `tcp_test` "out-of-order ranges nearest the hole are kept when
      the range set is full" fails without the fix (100 bytes readable, not 500). The lab
      reproduction (30 rounds of 2 MiB each way under the netem row) passes; it stalled
      in round 5 before. The receiver still offers no SACK (README "Known hazards").
- [x] **http: a lingering close held two connection buffers** (found 2026-12-08 in the
      section 5 baseline: one wrk read error at 24 connections on linux-sockets). Done
      2026-12-08: `finish` drains into the connection's own buffer; a connection that
      finds the pool empty gets 503, a graceful close and stat `no_buffer` (it was closed
      unread, a reset). `http_test` "a lingering connection drains into its own buffer,
      not a second one" fails without the fix (2 buffers in use, not 1); "a connection
      with no connection buffer gets 503 and a graceful close" covers the second part.

## 2. Failures are not timeouts

The same defect in several places: an error or an empty pool is handled like an expired
timer, in a loop that then never suspends. On one core that is a livelock.

- [x] dhcp: `receive()` returns `nullopt` for timeout, pool exhaustion and socket errors
      alike, and `do_init`'s DISCOVER loop is unbounded (`dhcp.hpp:445-522`). Distinguish
      the cases; sleep to the deadline on failure. `conflicts_` is never reset after a
      successful bind.
      Done 2026-12-07: a failed receive (no buffer, socket error other than the deadline
      or stop) is counted and waits out the attempt, so every retry loop (DISCOVER,
      REQUEST, reboot, renew) keeps its backoff; the DISCOVER loop stays unbounded by
      design (RFC 2131: keep trying) but each pass now suspends. `conflicts_` restarts
      after a bind. Tests in `dhcp_test`, each failing without its fix: "an empty buffer
      pool paces retries instead of spinning" and "a failing socket paces retries
      instead of spinning" (forked, alarm-bounded), "the conflict count restarts after a
      successful bind". A timer that cannot be armed is the deadlines item below.
- [x] mdns: `if (!c.status) continue;` (`responder.hpp:131`).
      Done 2026-12-07: an error other than cancellation is counted (`receive_errors`) and
      waits until the loop's next wake time. `mdns_test` "a failing socket is waited out,
      not spun on" (forked, alarm-bounded, over `io::testing::failing_datagram_socket`,
      new and shared with the DHCP tests) fails without it.
- [x] http: `serve()` accept loop (`server.hpp:1042`); web-app `serve_bulk` (`bulk.hpp:87`).
      Done 2026-12-07: both classify a failed accept with `io::after_failed_accept`: stop
      on `canceled` or `closed`, retry at once after a peer's abort (it consumed a backlog
      entry), otherwise count `accept_errors` and wait `accept_backoff` (100 ms).
      `serve_bulk` takes the timer service. Tests, each failing without its fix:
      `http_test` "a failing accept backs off, one attempt per 100 ms", "a closed
      listener ends serve()" and
      `m1_sim_accept` (forked, alarm-bounded, over `io::testing::failing_listener`).
- [x] netstack: `flush_conn` takes the segment from TCP before it has a frame
      (`stack.cpp:1068-1082`); pool exhaustion or a full device queue is a silent drop
      repaired by RTO. Acquire first; count the drop; add local backpressure.
      Done 2026-12-07: the frame is acquired before `next_output`; a segment the device
      refuses goes back to TCP (`connection::not_sent`, every segment kind); while output
      is blocked no connection takes segments until a 1 ms retry. Counted:
      `tcp_output_blocked`, `tcp_segments_refused`, `connection_stats::not_sent`. Tests,
      each failing without its half: `netstack_test` "TCP output waits for a frame
      instead of losing the segment" and "segments a full device queue refuses go back
      to the connection" (no RTO expiry in either); `tcp_test` "a segment the host did
      not send is produced again", "refused data, FIN and ACK segments are taken back in
      order", "a refused pure ACK is owed again". The `packet_device` contract is
      unchanged (a refused frame is still destroyed by the device; TCP rebuilds it).
- [x] Deadlines that fail to arm: every HTTP read and send builds a `Timers::deadline`
      and never checks `active()` (`server.hpp:652,955`), so a full timer heap removes
      slow-sender protection without a trace. Fail the operation or reserve the timers
      per connection, and count it. Same audit for dhcp, mdns and tcp callers.
      Done 2026-12-07, both ways. Fail: an HTTP read or send whose deadline is not
      armed fails and closes the connection (`server_stats::timer_failures`); DHCP and
      mDNS count it and receive until the next packet (suspended, no retransmission
      storm); every wait after a failure goes through `io::pause_until`, which yields
      when it cannot sleep. Reserve: the compositions size their heaps from
      `web_app::executor_timers` (256), with `static_assert(timers_needed <= ...)`
      (32 connections + 3 accept backoffs + 2 protocol + 8 composition). The executor
      counts `timer_arm_failures` and `timers_high_water` (in `/stats`); `m1_sim_exhaustion`
      checks no arm failed under slowloris and floods. TCP has no executor deadlines
      (the stack's per-connection timer heap has a fixed slot per connection). Tests:
      `http_test` "a head read whose deadline cannot be armed fails, so a slow sender is
      dropped" and "a response whose write deadline cannot be armed is not sent unguarded"
      (both fail without the fix), `dhcp_test` "with the timer heap full the client
      counts it and still binds", `mdns_test` "with the timer heap full the responder
      counts it and stays suspended". Gap found, not in this item: the bulk services'
      sessions (discard, chargen) have no idle timeout.
- [x] One test per loop above with the resource failing forever, bounded in steps so a
      spin fails instead of hanging.
      Done 2026-12-07, landed with each item: forked children bounded by `alarm(20)`
      over always-failing resources (`vtr/io/testing/failing.hpp`). DHCP: "an empty
      buffer pool paces retries instead of spinning", "a failing socket paces retries
      instead of spinning"; mDNS: "a failing socket is waited out, not spun on", "with
      the timer heap full the responder counts it and stays suspended"; HTTP: "a failing
      accept backs off; a closed listener ends serve()"; bulk: `m1_sim_accept`;
      netstack: the frame and device-refusal tests run in virtual time, where a spin
      would never let it advance and the run fails at its limit.

## 3. Half-built mechanisms and hazards

- [x] **Path MTU.** DF is set on everything sent (`stack.cpp:219`) while "fragmentation
      needed" is a soft error (`:752`), a black hole on any path under 1500 bytes. The
      owner decided 2026-12-07: IPv4 PMTU discovery is pulled forward from phase 9.
      RFC 1191: a validated "fragmentation needed" (the RFC 5927 checks exist) lowers the
      path's MTU, from the next-hop MTU field or the plateau table when it is zero, never
      below 576 (RFC 8900 floor of 68 is refused as an attack); the connection's
      effective MSS follows and the lost segment is retransmitted at once; estimates are
      kept per destination in a bounded cache and aged (10 minutes) so the MTU can grow
      back; UDP senders get `message_too_long` and the path MTU through `take_error()`.
      Black-hole detection for paths that drop the ICMP (RFC 4821 style MSS reduction
      after repeated timeouts of full-sized segments) is included: without it the hazard
      only moves. Tests in the simulator: a router link with a smaller MTU, with and
      without ICMP, forged ICMP outside the window, MTU increase after ageing. Matrix
      rows RFC 9293 SHLD-6, RFC 1122 3.3.3 and RFC 791 row 6 are rewritten.
      Done 2026-12-07: `stack::lower_path_mtu` / `path_mtu` (eight destinations, 10 min,
      floor 576 with `path_mtu_clamped`), the RFC 5927 check through
      `tcp::connection::in_flight`, `set_path_mtu` with immediate resend and cwnd kept in
      segments (RFC 5681 row 7 met too), black-hole detection after two timeouts
      (`black_hole_timeouts`), UDP `message_too_long` and `udp_error::mtu`. Tests in
      `netstack_ipv4_test` through a simulated router on the segment: "fragmentation
      needed lowers the path MTU; data resent at once", "a router without next-hop MTU
      walks the plateaus; floor 576", "a path that drops large segments silently is
      detected (black hole)", "fragmentation needed quoting no TCP data in flight is
      ignored", "UDP learns the path MTU, floored at 576, and refuses larger sends", "a
      lowered path MTU ages out and grows back (RFC 1191 6.3)"; `tcp_test` and `ip_test`
      at the unit level. All five stack tests (six since the split) fail with the handling
      disabled.
- [x] **Coroutine frame storage.** Nothing outside `libraries/coro` passes
      `std::allocator_arg`; each HTTP request allocates five or more frames from the
      general allocator, and on UEFI that is a first-fit free list with O(n) free
      (`runtime.cpp:72`). Thread a frame resource from the composition through the
      per-connection and per-request coroutines of http, netstack, dhcp and mdns
      (bounded per connection), give the platform a fixed-size-class frame pool, and
      state frames per request in the READMEs. Benchmark before and after
      (`tools/perf/ab.py`).
      Done 2026-12-07: `coro` gains `frame_resource_owner` (member coroutines of a class
      naming a resource, no allocator argument), `use_frames` (the same for free
      coroutines) and `frame_pool_set` (size classes, counted fallback). `http`
      (`server_config::frames`, also the connection's outermost frame in `serve()`),
      `dhcp` and `mdns` (`config::frames`), `io::write_all`/`send_owned` and the web app's
      bulk sessions take it; the app owns a four-class set sized for every connection at
      its deepest, and the UEFI platform's `vtr_frame_allocate` is a size-class set with
      the heap behind it. Frames per request (GCC 14): 9 for a connection's first
      buffered request, 3 for each further one, 7 per streaming request; Clang -O2 merges
      a connection into one 14.5 KiB frame (HALO), which the first UEFI run caught as 10
      fallbacks and the 16 KiB class fixed. Tests: `coro_test` (owner, pool set),
      `http_test` "a connection's coroutine frames come from server_config::frames",
      dhcp and mdns basic tests (all frames from the set, none left), `m1_sim_exhaustion`
      (no fallback with every connection busy; frames in use in the no-growth snapshot),
      `m1_test.py` (`frames.fallbacks` and `platform_frames.fallbacks` 0 over the real
      compositions). `ab.py` (linux-tap, uefi; two runs each): ready time and throughput
      unchanged within run-to-run noise (±6%); the gain is bounded, O(1) frame storage,
      not speed. The DHCP client stays on the platform default: the compositions build it
      before the app.
- [x] **Destroyed waiters.** A waiter already posted to the ready queue, or a slot in the
      `completed` state of `slot_awaiter`, whose coroutine frame is destroyed leaves a
      dangling node or a leaked slot, buffer or permit (executor, sync). Make destruction
      safe or assert and document the contract; `when_all` leaks its children if never
      awaited. Done 2026-12-07: destruction is safe. `executor::unpost` takes back a
      posted node, and every awaiter that posts one calls it in its destructor (sleep,
      yield, interrupt, scope join, sync waiters). A node destroyed while queued, or
      posted twice, asserts. A woken semaphore waiter passes its unit on; a woken channel
      receiver gives its value back to the front of the channel. `slot_awaiter` frees a
      completed slot it never consumed. A `when_all` that is never awaited frees its
      children. Tests: `executor: a coroutine destroyed after it was woken is not
      resumed`, `executor: posting a node twice is refused`, `sync: a waiter destroyed
      after it was woken leaks nothing`, `coro: a when_all never awaited frees its
      children`, the deferred case in `async-io: slot awaiter ...`, and `core: intrusive
      queue knows its members ...`.
- [x] **Compile-time choices that are hard-coded.** `cc_type = reno` (`tcp.hpp:317`)
      although the header claims selection; `loop_config` not overridable
      (`event_loop.hpp:36`). Make the choice real or delete the claim. Done 2026-12-07:
      `event_loop` and `run` take a `loop_config` (test `executor: the loop's ready
      budget is the caller's choice`). For TCP the claim is deleted: the header and
      README say Reno is the only algorithm, `cc_type` is documented as fixed, and RFC
      9293 MAY-18 is recorded as not offered. Making it a real choice would template the
      connection and the netstack above it; nothing in M1 or M2 needs a second algorithm.
- [x] **Fixed scale.** `max_connections = 32`, listeners 8, UDP sockets 16, ARP pending
      16, reassembly 4 are namespace constants with `int8_t` indices
      (`stack.hpp:116-123,619-623`); HTTP, discard and chargen share the 32. Make them
      composition parameters (template or config with storage sized by the caller); the
      16 KiB default buffer gives window scale 0, so the scaling code never runs in the
      compositions. `uring::ring` `max_ops = 1024` likewise. Done 2026-12-07:
      `net::sized_stack<stack_limits{...}>` holds the tables (connections up to 16384,
      16-bit slot numbers; a zero leaves a table out). `uring::sized_ring<max_ops>` holds
      its slots, through a caller-storage `io::op_table`; a small ring now sets up (the CQ
      was smaller than the SQ). The web app's native compositions share `native.hpp`
      (32 connections, 128 KiB receive buffers, window shift 2). Tests: `netstack: table
      sizes are the composition's choice` (200 connections, one listener, no UDP),
      `uring: operations in flight are bounded by the ring's size`, and in `m1_sim_stats`,
      every app connection has a receive shift of 2.
- [x] **Test services in the shipped image.** The UEFI and TAP compositions always serve
      TCP discard, chargen and `/stats`. Make them a build option, off in the default
      image, on in the test images; footprint gate for the default. (Owner, 2026-12-07:
      changes decision 0022 "Bulk services in the M1 app".) Done 2026-12-08:
      `VTR_WEB_APP_TEST_SERVICES` builds `web_app_tap_test` and `web_app_uefi_test`
      (used by the composition, interop and performance tests); the defaults
      `web_app_tap` and `web_app_uefi` have none of the three. The footprint gates forbid
      `serve_bulk` and `bulk_session` in the defaults and require them in the test
      builds, so the pattern is known to match. `m1_linux_tap_shipped` and
      `m1_uefi_shipped` boot the defaults: DHCP, mDNS and HTTP work, ports 9 and 19 are
      refused, and `/stats` is a 404. The `--shipped` checks fail against a test build.
      The UEFI image is 224 KiB shipped, 239 KiB with the test services. The Linux
      sockets build keeps them; it is a development process, not a shipped image.
- [x] **virtio `DEVICE_NEEDS_RESET`.** Read the status bit on the config-change interrupt
      and in `link_changed()`; a device in that state is reported as link down, counted,
      and its in-flight buffers are released after reset. Test with the simulated device.
      (Owner, 2026-12-07: changes decision 0022, which left the bit unwatched.) Done
      2026-12-08. `link_changed()` (the compositions call it on the config-change
      interrupt) reads the status. The device is reset and stopped (`ready()` false),
      every posted buffer is released, and the link is reported down. A waiting receive
      fails with `closed` and now gets its lease back, and the `needs_reset` stat is in
      `/stats` (UEFI, sim). Test: `virtio: a device that needs a reset is stopped and
      its buffers released`. Compliance row virtio 3 is met.
- [x] **Per-socket IP TTL.** `udp_socket` (and `tcp` connections) take an optional TTL
      that overrides `stack_config::ttl`, at no cost to sockets that do not set it. The
      mDNS responder sends everything with TTL 255 (RFC 6762 section 11); the matrix row
      becomes implemented with a test on the wire TTL. (Owner, 2026-12-07.) Done
      2026-12-08. `set_ttl` exists on netstack `udp_socket` and `tcp_stream` (one byte
      in existing slot padding; 0 restores the defaults) and on uring `udp_socket`
      (IP_TTL and IP_MULTICAST_TTL). The responder calls it with 255 when its socket has
      it. Tests on the wire TTL: mdns_test "everything the responder sends has IP TTL
      255", netstack_ipv4_test "sockets and connections can set their own IP TTL", and
      uring_test "set_ttl sets the IP TTL". RFC 6762 row 35 is met.
- [x] **mDNS QU questions** are answered by multicast when the record was not multicast
      within a quarter of its TTL, by unicast otherwise (RFC 6762 5.4); the responder
      already keeps `last_multicast_`. Tests for both branches. (Owner, 2026-12-07.)
      Done 2026-12-08. `multicast_recently()` decides for immediate and deferred answers;
      test "QU questions are multicast when the record was not multicast in TTL/4"
      checks unicast 4 s after the announcements, multicast after 35 s of silence, then
      unicast again. RFC 6762 row 3 is met.
- [x] **Window scaling without PAWS is a stated hazard, not a non-issue.** Decision 0022
      accepted it "because sequence wrap at M1 speeds takes minutes"; at the measured 300
      to 400 MB/s the sequence space wraps in about 10 s. Timestamps and PAWS stay in
      phase 9 (owner, 2026-12-07), with these conditions enforced now: the rationale is
      corrected in the record, `tcp`'s and `netstack`'s READMEs list it under "Known
      hazards", and a composition cannot configure a receive buffer that needs a window
      shift above 0 for a non-local peer until timestamps exist (a config check with a
      test). Done 2026-12-08. Enforced per connection rather than as a config error,
      because the peer is known only when the connection opens. The netstack turns
      `window_scaling` off for a connection whose peer is off the interface's subnet,
      so no buffer size gives it a shift above 0. Test: `netstack_ipv4_test` "window
      scaling is offered only to on-link peers" (the SYN carries no option through the
      router). The decision 0022 rationale is corrected, both READMEs have "Known
      hazards", and the RFC 7323 matrix scope note is updated. **Owner check:** this is
      a deviation in mechanism from "a config check".
- [x] **DHCP initial delay.** `dhcp::config::initial_delay_max` (default zero): a random
      wait of up to that long before the first DISCOVER (RFC 2131 4.4.1 asks for 1 to
      10 s); zero keeps the boot-to-ready target, and a deployment that boots many
      machines together sets it. Matrix row: `partial: off by default`. (Owner,
      2026-12-07.) Done 2026-12-08. The wait is in `run()`, before the first INIT only
      (not INIT-REBOOT, not later restarts), and a stop ends it. Tests: dhcp_test
      "initial_delay_max delays the first DISCOVER by a random time" and "a stop during
      the initial delay sends nothing". RFC 2131 row 21 is `partial: off by default`.
- [x] **Polling tasks.** `monitor()` wakes every 20 ms, `report_lease` every 50 ms,
      `watch_signals` every 100 ms; `recompute_deadline` scans about 24 entries per
      received frame (`stack.cpp:132,459`). Make them event driven; the idle image should
      take no timer interrupts beyond protocol timers (test with the interrupt counters).
      Done 2026-12-08. The address reaches the console and the mDNS responder from the
      DHCP host's hook (`notifying_dhcp_host` in `native.hpp`; the env sets
      `address_events`), and readiness comes from a responder observer (a new
      zero-cost template parameter). The mDNS responder's own 1 s address poll, which
      the item did not list, is now `config::address_poll` (zero in the native
      compositions) with `address_changed()`. Linux signals are a signalfd read on the
      ring. The stack no longer scans per frame: deadlines lower `next_deadline_` where
      they are set, and the neighbor cache keeps an O(1) bound. The 30 s counter dump
      is the composition's only timer. Tests: `m1_uefi_idle` (1 timer wakeup in 30 s
      between dumps, against 1514 before), and mdns_test "with address_poll zero an
      idle responder takes no timer wakeups" (0 in 30 s, against 30 with the poll).
      The sim composition's 100 ms link poll stays: it stands in for the interrupt.
- [x] **Executor contracts:** no double-post assert (`executor.hpp:57`), deadline
      silently inactive when the heap is full (`:181`), `interrupt_source::raise` with
      line >= 64 unchecked, a locked exchange on every poll (`interrupt.hpp:46`).
      Done 2026-12-08. The double post panics (commit a52f307, test "posting a node
      twice is refused"). A deadline that failed to arm and was never asked `active()`
      panics when destroyed; every library user already asked (http, dhcp, mdns). Test:
      "a deadline that could not be armed must be checked". `raise` checks the line
      ("raising an interrupt line past max_lines panics"). `poll()` loads before it
      exchanges ("polling an interrupt source with nothing raised does not exchange",
      behaviour only: the load cannot be observed from a test). The UEFI ISR bounds
      its vectors itself (`isr.cpp`).
- [x] **Over-capacity connections** are closed without a 503 (`server.hpp:1047`); a
      response head over 512 bytes drops the connection silently (`:892`);
      `Content-Type` is sent with 204 and 304. Done 2026-12-08. The accept loop writes
      `503` with `Retry-After: 1` under `server_config::reject_timeout` (100 ms; it
      needs no frame), then closes. An oversized head, buffered or streamed, is answered
      with 500 and counted (`oversized_heads`, in `/stats`). 1xx, 204 and 304 carry no
      `Content-Type`. Tests: "a connection over the limit gets 503 before it is closed",
      "a response head that does not fit is answered with 500, not dropped", and "204
      and 304 responses carry no content or framing fields" (extended).

## 4. Platform robustness (x86-64 UEFI, on QEMU)

- [x] Own stack after `ExitBootServices` (the image keeps the firmware's), with a guard
      page. Done 2026-12-08: 256 KiB in `.bss` (`main_stack_bytes`), the page below
      unmapped (its GiB split to 4 KiB pages); boot continues there after `setup_cpu`.
- [x] TSS with IST stacks for #DF, NMI and #MC, so a stack overflow reports instead of
      triple-faulting. Done 2026-12-08 with the item above (a guard without IST would
      triple-fault): `stack_overflow_qemu` recurses without bound and expects
      `vtr: stack overflow` and `#DF` with exit status 35; without the change the run
      ends without the report. The IST stacks themselves have no guard pages.
- [x] Page tables with permissions: text read-execute, rodata read-only, data and heap
      no-execute, the null page unmapped (today everything is RWX in 1 GiB pages).
      Done 2026-12-08: EFER.NXE and CR0.WP set; 1 GiB pages stay for RAM and MMIO (all
      no-execute), the image's text and rodata get 4 KiB pages from linker symbols; the
      firmware's runtime-services code stays executable (ResetSystem). Tests
      `null_deref_qemu`, `write_text_qemu`, `exec_data_qemu` fail without the change
      (no diagnosis: the access succeeds).
- [x] Use every conventional memory region, not only the largest; size the heap from
      the composition, not a fixed 16 MiB; retry `GetMemoryMap` when the buffer is small.
      Done 2026-12-08: `platform::memory()` is an `alloc::region_provider<32>` over every
      conventional region above 1 MiB, largest first (214 of 216 MiB under QEMU, was
      166); `heap_bytes` is a weak definition a composition overrides (the web app: 2 MiB);
      the map buffer comes from AllocatePool at the size the firmware reports, replaced by
      a larger one on `EFI_BUFFER_TOO_SMALL`, so every boot runs that path. Tests:
      `memory_qemu`, `allocators_test` "region provider passes the provider contract and
      uses every region".
- [x] `isr.cpp` repeats `interrupt_frame` and the vector constants of `machine.cpp` and
      `platform.hpp` by hand: one definition or a `static_assert` tie. Done 2026-12-08:
      `vtr/platform/vectors.hpp` (only `<cstdint>`) holds the frame and the vectors for
      all three; `static_assert`s tie `msi_lines` to `interrupt_source::max_lines` and the
      frame's offsets to the stub's pushes. No behaviour change, so no runtime test fails
      without it; the asserts break the build on a mismatch.
- [x] Runtime `memcmp` bytewise, backward `memmove` through `std; rep movsb`: measure,
      then fix what the benchmark shows. Done 2026-12-08: `runtime_bench` (a QEMU image,
      `runtime_bench_qemu`) showed backward rep movsb 10 to 13 times slower than a word
      loop, bytewise memcmp 2 to 6 times slower than words, and rep movsb's ~13 ns start
      dominating copies under 512 B. All three now go by words (memcpy keeps rep movsb
      from 512 B); the image checks the results against bytewise references at every
      size to 300 and every alignment. Numbers in the platform README.
- [x] QEMU tests: deliberate stack overflow, null dereference and write to text each end
      in a diagnosed exit, not a reset. Done 2026-12-08 with the items above:
      `stack_overflow_qemu`, `null_deref_qemu`, `write_text_qemu`, and `exec_data_qemu`
      (execution of .data) each expect the named diagnosis and exit status 35.

## 5. Performance: measured, then fixed

The published numbers were taken at load averages of 4 to 11; rerun the baseline on a
quiet machine first (`tools/perf/ab.py run base`, twice).
Done 2026-12-08 at commit 9854e9b (`build/perf/base.json`, `base-2.json`): the two runs
agree within 5% on every measure, at load averages of 3.2 and 3.5 (the machine is
shared and never got quieter than about 1.6). The first attempt found a bug: see the http
lingering-close item in section 1.

- [x] ip: `checksum_add` works two bytes at a time (`ipv4.hpp:16`); wide and SIMD paths
      with a differential fuzz target, and the odd-length chaining precondition
      documented. Done 2026-12-08: `detail/checksum.hpp` has bytewise (reference), wide
      (eight bytes at a time) and SSE2 sums; the wide one is about five times faster than
      bytewise from 1460 B up, SSE2 no faster than wide, so `checksum_add` uses wide
      (numbers in the ip README). `ip_test` "wide and SSE2 checksums fold like the
      bytewise one, at every length and offset" and the fuzz target `ip_checksum_fuzz`
      compare all three; the precondition is in the header comment and the README.
- [x] http: chunked decode moves data bytewise (`parser.cpp:337`); the response head is
      built on the stack and copied (`server.hpp:892`); two timer-heap operations per
      I/O (one deadline per connection phase instead). Done 2026-12-08: chunked data
      moves with `memmove` (64 KiB decode 6340 to 5750 ns); reads take one lazily armed
      deadline per phase (idle, head, body, linger), so `http_test` "a request in many
      pieces arms one timer per phase, not one per read" counts 6 arms where there were
      33 (executor stat `timers_armed`, new). The head copy stays: writing in place
      needs a counting pass, measured no faster. Sends keep one deadline each:
      `write_timeout` bounds each send. Numbers in the http README.
- [x] uring: `io_uring_enter` on every loop pass with an operation in flight
      (`ring.cpp:262`); measure multishot accept and receive, provided buffers and
      registered descriptors, adopt what pays; accept always sets `TCP_NODELAY`, which
      skews the kernel-stack comparison (state it or make it the app's choice); TAP
      without `IFF_VNET_HDR` (no offloads), MTU hard-coded. Partial 2026-12-08: `poll()`
      enters only when the kernel flags waiting completions (`uring_test` "poll enters
      the kernel only when completions wait for it"); `tcp_options::nodelay`, off by
      default like the kernel and native stack ("TCP_NODELAY is the application's
      choice"); the TAP reports its interface's MTU ("a TAP device reports its
      interface's MTU"); no vnet header, recorded with the arithmetic in the README.
      Measured (uring README): multishot receive about 4% (needs ring-owned buffers in
      the stream contract: not adopted), registered descriptors no difference, multishot
      accept about 20% of server CPU per connection. Done 2026-12-08: multishot accept
      not adopted either: at up to 1000 requests per connection (the M1 default) the
      3.6 µs it saves per connection is under 0.1% of request cost, against a new
      multi-completion slot kind and an eager accept queue that bypasses the kernel
      backlog. It pays for a server without keep-alive; revisit for one.
- [x] allocators: `free_list_heap` free is O(n); off the hot path once frames are pooled,
      measured in case it is not. Done 2026-12-08: `allocators_bench` "alloc+free 256 B
      behind 512 small holes" measures the worst case (4935 ns, against 7 ns with few
      free blocks: about 10 ns per block walked). The web app's performance run now fails
      if any coroutine frame fell back to the heap after its heaviest load; all three
      compositions had none (`build/perf/frames-check.json`).
- [x] virtio: one interrupt per received frame without event index, 128 frames per
      direction (two descriptors each): measure mergeable receive buffers and indirect
      descriptors against the bulk tests; adopt or record why not. Done 2026-12-08: event
      index is negotiated already (`net_config::event_idx`, a burst raises one
      interrupt). Halving the ring to 64 frames per direction left uefi chargen and
      discard within 1% (`build/perf/virtio-q128.json` against `frames-check.json`), so
      capacity is not the limit and indirect descriptors are not adopted; mergeable
      buffers need frames over 2048 bytes, so segmentation offload first. Recorded in
      the virtio README.
- [x] simulation: the segment is a hub (O(ports) per frame), streams have no
      backpressure, `make()` objects are never freed: fix what limits the 1,000-client
      composition test. Done 2026-12-08: measured, none limits it (`m1_sim_week`: 7
      virtual days, 89,255 sessions, 10.5 s, 32 MiB resident): its clients use the
      native stack over one 13-port segment, so it makes no stream pairs and a fixed set
      of objects. The three are recorded as known hazards in the simulation README.
- [x] Benchmarks that are tokens (`core_bench`, `pools_bench`, `getrandom_bench`,
      `mmap_bench`, `telemetry_bench`): one loop each. Replace with benchmarks of the
      operations callers pay for; the harness reports the median of repeated runs and
      can pin a CPU. Done 2026-12-08: the harness calibrates once and prints the median
      of `--repeat` runs (default 5), pins with `--cpu K`, selects with `--filter`. Now
      measured: header fields at frame offsets and the intrusive queues (core), a
      transmit frame's life, lease moves and an exhausted pool (pools), a whole /stats
      page (telemetry), first touch of mapped pages (allocators-hosted), keying the root
      generator (random-linux); numbers in each README.

## 6. Tests and evidence

- [x] `tools/compliance/compliance.py check` reports 339 rows: claims with no test,
      statuses outside the vocabulary, one unknown name. Work through every matrix by
      hand: add the test, or change the status to `untested` or `partial: <gap>`. Rows
      16, 17 (RFC 9293 zero-window probing) and RFC 6582 row 5 are wrong today.
      Done 2026-12-08: `compliance.py check` reports ok for every matrix. About 150 new
      test cases; the virtio simulated device now checks the driver-side rules in every
      test, and a PCI transport test runs the driver over a fake configuration space.
      Found and fixed: the subnet broadcast was dropped (RFC 1122 3.3.6). Rows that
      no test can reach are `untested` with the reason (virtio memory barriers, the
      neighbor timeout setting) or `partial` (RFC 1122 TTL 0 is not refused, IP options);
      RFC 2236 row 1 (UDP multicast defaults to TTL 255, not 1) was a deviation; the
      owner declined it, and since 2026-12-08 multicast defaults to TTL 1 and a stack
      configured with TTL 0 is refused (`netstack_ipv4_test` "a stack configured with
      TTL 0 is refused").
- [x] `compliance.py check` passes and runs in `tools/ci.sh` and CI. Done 2026-12-08:
      the `compliance` stage (in `all`, and in the CI checks job after `deps`, which
      configures the tree whose ctest names the matrices cite); it fails on any problem.
- [x] Split bundled test cases (one behaviour per `TEST_CASE`: "URG is processed with a
      zero window; SYNs retried for 3 minutes" is two); `sync` (3 cases), `pools` (3),
      `time` (3), `udp` (1) and `uring` TAP (1) get cases for each documented behaviour
      and failure. Done 2026-12-08: `sync` 32 cases, `pools` 18, `time` 15, `udp` and
      the TAP device one per behaviour and failure, with panics checked in a child
      process; the tcp, netstack, ipv4, http, ethernet, virtio, mdns and dhcp bundles
      split (a scenario with steps runs one step per case on a shared preamble, or
      checks one rule per case on one shared capture); the stream, datagram and packet
      contracts run one test case per contract case (`run_*_case`) wherever a fixture
      runs them over an ideal link. Splitting exposed checks the bundles had never made
      (RFC 826, 5227, 792, 1122 and 2236 rows got real tests) and two that passed by
      accident (mDNS queries answered by queued announcements; a backoff bound from
      below only). Kept whole, each one scenario whose phases depend on each other:
      the m1-sim link fault matrix and resource exhaustion runs, and the lossy-link
      contract runs (each asserts the whole contract under that link).
- [x] Peer-behaviour tests for every TCP exchange (accepts, refuses, late, twice,
      never); a TCP differential run against Linux through TAP for the M1 feature set
      (pulled from phase 9 for that set). Done 2026-12-08: `tcp_test` "peer:" cases
      with a table of exchange by peer behaviour naming the case for each cell (window
      probes and the unanswered SYN were covered before); `tcp_differential_netns`
      compares 16 scenarios against Linux through vtrtap0, with one allowed difference
      (Linux delays its ACK of a FIN). Two bugs found and fixed: a retransmitted SYN
      in SYN-RECEIVED got a bare ACK instead of the SYN-ACK (the handler sat behind the
      acceptability test); pure ACKs and the abort RST carried the rewound snd_nxt
      after a timeout, below the peer's RCV.NXT, so two retransmitting connections
      discarded each other's ACKs until both timed out. The differential catches the
      first with the fix removed; the scripted cases and a corrupted-link netstack run
      catch both.
- [x] Exhaustion tests for each pool, queue and the timer heap in each composition's
      simulated twin; the twin's link-fault matrix gains "pool empty" and "timer heap
      full" columns. Done 2026-12-08: `m1_sim_exhausted` (the M1 app's twin, the only
      composition with one) keeps one resource exhausted for two virtual minutes under
      load, one test case each: the eight buffer pools, the coroutine frame classes, the
      device transmit ring (the device model gained `hold_tx`) and the timer heap (the
      twin's app now has its own executor, sized as on the images). Each checks no spin
      (the app's work follows its traffic; a pass loop that never lets time advance is
      stopped and counted) and full recovery (every client served, names resolve, lease
      held, pools, connections, frames, timers and tasks back to the earlier sample).
      The other bounded queues were already covered by `m1_sim_exhaustion`: connection
      slots and the SYN queue (SYN flood), the HTTP connection cap (slowloris), ARP
      pending frames (spoofed sources). A full UDP receive queue is not reached there
      (the responder drains it; the coverage rerun showed the drop never ran) and has a
      stack-level test, `netstack_ipv4_test` "a full UDP receive queue drops and counts",
      as does an empty reassembly pool under fragments. Every row of
      the fault matrix now also empties every pool for 10 s and fills the timer heap for
      10 s, and requires sessions to succeed again afterwards. Found and fixed: blocked
      TCP output was retried every 1 ms for as long as the transmit pool or ring stayed
      full; the retry now doubles to 64 ms (the transmit-pool and ring cases fail with
      the fixed delay; the receive-pool case fails if the receive loop gives up on an
      empty pool). Not modelled: the image's default frame allocator behind the
      fallback, which panics when exhausted (the classes are sized so no fallback
      happens: `m1_sim_exhaustion` requires none).
- [x] Coverage rerun after the above; uncovered error paths get a test or a reason.
      Done 2026-12-08: `research/coverage.md` has the new table (all: 94.4% of 10843
      lines, from 92.7%; functions and branches fell, which it explains: they count
      template instantiations that only failure tests run). Forked test children now
      write their profiles (`vtr::testing::exit_child`). The rerun's uncovered paths got
      tests in mDNS (empty pool: found the responder claiming its name with no probe
      sent, fixed), netstack (full UDP queue, empty reassembly pool), HTTP streaming
      (short Content-Length, trailers in a second buffer, a starved response stream) and
      DHCP (unanswered REQUESTs, an ACK of a broadcast, multicast or zero address); the
      rest have reasons there.

## 7. Comments and documents

- [x] Stale or false comments: `ip/ipv4.hpp:2` (says fragments are not reassembled),
      `http/src/parser.cpp:360` (says trailers are discarded), `netstack/stack.hpp:10`
      (names a `run_device()` that does not exist), `sync.hpp:278`, `tcp.cpp:240-252`,
      `mdns/responder.hpp:364` (compares a class against `dns::type_any`). Done
      2026-12-08: the first three rewritten (reassembly is the netstack's; trailers are
      left in place for `parse_trailers()`; `receive_loop()` and `attach_device()`);
      the responder compares against a new `dns::class_any`. The `sync.hpp` comment (a
      woken sender may see `no_buffer_space`) went with the channel's handoff rewrite,
      and `tcp.cpp:240-252` with the `connection::reset()` item above.
- [x] Each library README gains "Known hazards" (rules.md item 5) and states its fixed
      limits, allocations and frames per operation.
      Done 2026-12-08: all 26 library and driver READMEs have both, each claim checked
      against the code (several first drafts were wrong and were corrected: the virtio
      driver takes an address function, the stack's retries do not use the executor's
      timers, the async mutex may be held across suspension). DHCP's and mDNS's frame
      counts were measured (each at most 5 live at once under GCC 14, 2 under Clang 20
      -O2) and their frame tests now check the bound. New hazards recorded: `io::pause_until` yields
      instead of sleeping when the timer heap is full (mDNS, DHCP, HTTP accept backoff);
      mDNS merges a second querier's planned answer into the first's; HTTP response
      fields and trailers are borrowed (a trailer test first read a dangling view), and
      trailers on an unflushed stream are dropped; copied random generators repeat their
      output. The `new-library` skill now requires both sections.
- [x] Decision 0022 was written and accepted by its implementer in one session: the
      owner reviews its deferrals and deviations and signs or changes each. Done
      2026-12-07: the owner accepted the record with seven changes (path MTU discovery,
      `DEVICE_NEEDS_RESET`, bulk services as a build option, per-socket TTL, the mDNS QU
      rule, the PAWS rationale and hazard, the DHCP initial delay as a config field) and
      scheduled per-peer limits in phase 12; see the record's "Owner review". The
      matching work items are in sections 3 and 6.
- [x] Decision 0022's accepted deviations each get a test of the behaviour the record
      describes (most of their matrix rows cite none): redirects ignored, source routes
      dropped, IW 10 and its configuration, the 200 ms RTO floor, MSL and TIME-WAIT
      reclaim, `min_mss`, ICMP soft errors, the ephemeral port range, one gateway.
      Done 2026-12-08: new `tcp_test` "deviation:" cases (a first flight of 10
      segments, and of 4 with `initial_window` 4; an RTO of exactly `rto_min` after a
      zero RTT, 200 ms and 50 ms; TIME-WAIT ends at 60 s and not before; an unreachable
      in ESTABLISHED neither aborts nor errors until the timeout, which reports it) and
      `dhcp_test` "of several routers offered, the first is the one gateway". Redirects,
      source routes, `min_mss`, TIME-WAIT reclaim and the port range had tests; every
      matrix row of these deviations (RFC 5681 4, RFC 6298 9, RFC 9293 61 and 105, RFC
      1122 87 and 90, RFC 2132 4) now cites one. Mutations (TIME-WAIT 120 s, a hard
      error aborting when established) fail them.
- [x] `examples/web-app/README.md`: performance table rerun on a quiet machine, with
      the load recorded; soak status stated as it is (the last run covers 0.55 h).
      Done 2026-12-08: rerun at load 1.0 before the builds (5-minute average 2.1 to 2.3
      during the run, its own load included); every decision 0023 target holds (TAP at
      92-103% of the kernel's request rate, the image at 62-93%, p99 at 8 connections
      62 and 83 us). The previous run is kept in summary. A "Soak" section states that
      the 24-hour soak is deferred, the last run covers 0.55 h, and the simulated week
      is the long-run evidence, with what it does not cover.
- [x] Minor API hygiene found in passing: `intrusive_queue::push` without a double-push
      assert, `endian` helpers not `constexpr`, `chain.hpp` uses `std::min` without
      `<algorithm>`, `lease::borrow` truncates to 32 bits, `basic_slice` moved-from keeps
      its size, `instant::min()` returns 0, `validate()` in `entry.cpp` uses bare
      memory-type numbers. Done 2026-12-08: each fixed, with a test that fails without
      it where behaviour changed (a double push panics, checked in a child process; the
      byte-order helpers in a `static_assert`; `borrow` of 4 GiB or more panics, over
      PROT_NONE address space; a moved-from slice is empty; `instant::min()` is the
      lowest value, below instants before the epoch, and subtraction saturates there
      as addition does at `max()`); `validate()` names the UEFI memory types.

## 8. Exit

- [x] `tools/ci.sh all` passes, including the compliance check.
      Done 2026-12-08 at b24308c: all 13 stages passed (build-test on linux-gcc,
      linux-clang, linux-asan, linux-tsan and kvm-x86_64; deps, compliance, format,
      tidy, standalone, release, fuzz, netns).
- [x] The `adversarial-review` skill is run in a fresh session over the M1-path code
      after the items above; it reports no confirmed or plausible bug, or the owner
      defers each one it finds. Done 2026-12-08: two passes (the network path, then the
      runtime libraries and the platform); every finding is fixed with a test, or, by
      the owner's rule that open items go to the next wave, carried into phase 7
      ("Carried from phase 6c": the bulk services' timeouts, uring `cancel_fd`, UEFI
      `map_mmio` and the ExitBootServices retry).
      Run 2026-12-08 in a fresh subagent (the owner's choice). It read tcp, netstack,
      dhcp, mdns, http, virtio-net and the web-app composition in full; the runtime
      libraries (core to async-io, uring, the platform) got only an interface read and
      still need their own pass. Its findings, each to be fixed with a failing test
      first:
  - [x] **Blocking: `receive_loop` spun forever on a closed device** (VirtIO after
        DEVICE_NEEDS_RESET: receive completes at once with `closed`; the loop retried
        without suspending and hung the core; a TAP read error retried at ring rate).
        Done 2026-12-08: the loop ends on `closed`, waits out other failures with a new
        stack device backoff (1 ms doubling to 1 s, reset by the next frame,
        `device_errors` in `/stats`) and an empty receive pool 1 ms doubling to 64 ms
        (it was a busy wait on `next_poll()`). `netstack_test` "a receive loop ends when
        its device is closed (VirtIO reset)" and "a failing device is retried at 1 ms
        doubling to 1 s, not spun on" fail without it (the second by its alarm).
  - [x] **Blocking: a zero-window peer that goes silent holds a connection forever.**
        Persist probes are never counted and the RTO is stopped at a zero window, so a
        closed connection sits in FIN-WAIT-1 probing every 60 s indefinitely;
        FIN-WAIT-1 slots are not reclaimable, and while any exists `alloc_conn` for a
        SYN refuses to evict half-open connections (the SYN-flood defence is off).
        Done 2026-12-08: probes since the peer's last ACK are counted, and after
        `max_retransmissions` (12) unanswered ones the connection is reset (timed_out),
        as Linux does; a peer that keeps answering keeps the window open (RFC 1122
        4.2.2.17). A connection held by a zero window with data outstanding no longer
        counts as draining, so SYN eviction stays on. `tcp_test` "a peer that stops
        answering zero-window probes is reset (R2), even orphaned" and `netstack_ipv4_test`
        "a closed connection held by a zero window does not stop SYN eviction" fail
        without the changes; "a zero window the peer keeps answering stays open" guards
        the other side. RFC 9293 rows 15 and 20 say so.
  - [x] **Should fix: a window probe or FIN at a zero receive window gets no ACK**
        (`zero_window_ack_only` sets no `ack_now_`, and drops the FIN; RFC 9293 3.10.7.4,
        RFC 1122 4.2.2.17). Done 2026-12-08: a probe draws an immediate ACK with the
        window; a FIN without data is accepted. `tcp_test` "a window probe at a zero
        receive window is answered with the window" and "a FIN at a zero receive window
        is accepted and acknowledged" fail without it; RFC 9293 matrix row 122.
  - [x] Minor: the virtio MAC read loops on `config_generation` without a bound. Done
        2026-12-08: at most `config_read_attempts` (100), then `init_error::config_unstable`;
        `virtio_test` "a configuration generation that never settles fails init, bounded".
  - [x] Minor: DHCP `receive` failing with the timer heap full re-broadcasts without a
        pause. Done 2026-12-08: after a failed receive whose wait could not be timed,
        nothing is sent until a wait is timed again (`sends_suppressed`); `dhcp_test` "a
        failing socket with the timer heap full does not broadcast at loop rate" fails
        without it (10,000 DISCOVERs instead of 1).
  - [x] Minor: the test image's discard and chargen services have no timeouts.
        2026-12-08: recorded in the web-app README; moved to phase 7 ("Carried from
        phase 6c") by the owner's rule that open items go to the next wave.
  - [x] Minor: the over-limit 503 is followed by a reset when the request was already
        received (the comment says orderly). 2026-12-08: the comment now says so and the
        http README lists it under Known hazards; the fix moved to phase 7 ("Carried
        from phase 6c") by the owner's rule that open items go to the next wave.
  - Second pass, 2026-12-08, a fresh subagent over the runtime libraries (core, buffer,
    pools, allocators, coro, executor, time, sync, async-io, random, uring, the UEFI
    platform, pci). Findings:
  - [x] **Should fix: teardown resumes tasks after the executor is gone.** `exec::run`
        returns with spawned tasks still suspended; both web-app `main()`s destroy the
        executor before the ring, whose destructor cancels and reaps inline, resuming
        coroutines whose deadlines disarm into a freed timer heap (ASan
        heap-use-after-free). `tap_device`'s destructor does the same. Done 2026-12-08:
        HTTP sends end at the server's stop, not only at `write_timeout` (the task the
        review traced); `exec::drain` runs the loop until no spawned task is live, and
        both hosted `main()`s request the stop and drain before teardown; destroying an
        executor with a timer armed is an assertion. `http_test` "a send blocked by a
        peer that does not read ends at stop", `executor_test` "run returns with spawned
        tasks live; drain ends them after the stop" and "destroying it with a timer
        armed is refused" fail without each; `m1_linux_sockets` and `m1_linux_tap` now
        stop the app with an idle connection open and require exit status 0 (they pass
        with the drain removed too, now that sends honour the stop: the drain guards
        tasks that end later). The uring and executor READMEs list the hazard.
  - [x] **Should fix: `task_scope::join()` double post and early return.** A child
        spawned after the last one posted the joiner, and finished inline, posts the
        same node again (assertion); one that suspends lets join return with a live
        child. `join_awaiter` has no destructor to unregister. Done 2026-12-08: `spawn`
        takes back a joiner post that has not run, `child_done` never posts a queued
        node, the awaiter unregisters when destroyed suspended. `executor_test` "a child
        spawned after the joiner was woken, finishing inline", "join does not return
        while a child spawned after the wakeup lives" and "a joiner destroyed while it
        waits is not resumed by the last child" (ASan) fail without each.
  - [x] Minor: time arithmetic does not saturate as its README says (`duration` +
        `duration`, the unit constructors, `instant - instant`, `instant + negative`).
        Done 2026-12-08: every operation saturates (overflow builtins, constexpr);
        `duration::min()` added. `time_test` static asserts (the review's cases, which
        did not compile before) and "duration and instant arithmetic saturates in every
        direction".
  - [x] Minor: comments the code contradicts: `write_owned`'s "nothing of it sent" on
        error (uring's `MSG_WAITALL` send can fail after part of it went), `runtime.cpp`
        "no static constructors" (`.init_array` runs, kept empty by the footprint
        gates), `ring.cpp`'s "every pass enters" on the `COOP_TASKRUN` fallback. Done
        2026-12-08: the three comments say what the code does; the uring README lists
        the partial send and the fallback's latency as hazards.
  - Carried to phase 7 (plausible or hardware-only): uring `cancel_fd` then `close`
    when the cancel SQE is not yet submitted; `map_mmio` leaving an already-mapped GiB
    write-back; the ExitBootServices retry calling pool services UEFI forbids.
- [x] The owner declares M1c. Libraries on the M1 path move to their next preview
      version with the changes in their changelogs. Done 2026-12-08: the owner
      delegated the declaration ("i don't want to declare M1c, i want you to do so");
      declared after `tools/ci.sh all` passed with every item above done. The 27 M1-path
      components are preview 0.3.0.

## Recorded for later phases, not this one

Out of the M1 scope; listed so the review's findings are not lost. Each is in the phase
named.

- Phase 7: the I/O concepts take `ipv4_endpoint` by name, so IPv6 will touch every
  backend: settle an address-family-generic endpoint with the library areas and HAL,
  before the standalone releases fix names. `telemetry` is one dump function. The
  monolithic `net::stack` against the pay-for-use rule (UDP-only and no-TCP builds).
- Phase 8: HTTP scans are SSE2 or scalar; AArch64 gets NEON. The virtqueue is
  little-endian only.
- Phase 9: SACK, timestamps, PAWS; SYN cookies; output fragmentation; UDP sockets
  matched by port only; DNS-SD (the HTTP service resolves but cannot be browsed), AAAA;
  DHCP options 26, 121 and RFC 3396; mergeable buffers, TSO and multiqueue in virtio;
  PCI configuration through ECAM.
- Phase 12: the 24-hour soak (deferred indefinitely by the owner, 2026-12-07) joins the
  integrated soak and overload tests there; per-peer connection limits and adaptive
  timeouts against slow senders are scheduled there (owner, 2026-12-07).
