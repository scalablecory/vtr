# Phase 16: one concept for receiving

From [the plan](../phase-16-performance-loop.md), "A receive window that grows". The
counterpart of decision 0293 (writing) and 0294 (rooms). Nothing of it is designed in full
or built; the decision record comes first (the next free number), with an
`anti-monkeys-paw` reading.

## The owner's words (2027-01-01)

- "receiving is something that needs an equally clear concept that can be applied
  everywhere."
- "in TCP, the receive window will dictate how much piles up. QUIC and H2 too. i think we
  rely on those backpressure protocols. i like the idea of a "tell me when new data is
  available" awaitable and a "give me a reference to the data you have available" and a
  "consume"."
- On the window: "it should probably be optimized and adapt to a mix of RTT, transmit speed,
  and consumption speed. it may also be reasonable for e.g. TLS to do its own buffering
  outside of Registered I/O buffers, or to parse incrementally without needing a full frame
  available."
- On memory: buffers "can be returned to the pool when not in use. I wouldn't expect state
  for an idle connection to be too high, then. TCP might keep some buffers around for a bit
  longer for retransmit, but then would return it to the I/O buffer pool".
- When told that the PostgreSQL client reserves up to 2 GB for one announced message: "we
  should rarely require a full protocol frame to be resident in memory, and certainly not one
  of that size." And: "we would open a column as a stream, i think."

## Claude's reading, told to the owner, not yet confirmed

1. **Three operations in every layer**, from TCP to the program: wait for new data, look at
   it where it lies, consume it. The layer below owns the buffer and takes one only when
   data is there, so who waits holds none.
2. **New means newer than what the reader has looked at.** Else a half message that stays
   wakes its reader without end.
3. **`consume` opens the window**, and nothing else does. No limit of ours beside the
   protocols' windows.
4. **The window follows what the program consumed in the last round trip**, about twice
   that, from a small start. It is a promise: the buffers come from the pool when data
   arrives.
5. **No layer waits for a whole piece that is larger than the window below it**, or both
   sides wait for ever. So TLS decrypts what has come into a pooled buffer of its own and
   consumes it at once; it hands nothing up before the record's tag is checked.
6. **HTTP/2 takes bytes from TCP for a stream that nobody reads**, and holds them under that
   stream's window; else one stream stops all.
7. **Nothing more to read is the moment to flush** (0293: a layer flushes "when it has no
   more callers waiting with bytes").
8. **A frame is held whole only where it must be checked before use** (a TLS record, a QUIC
   packet) **or where the program asks for it whole**, and then the size it allows is the
   limit.
9. **A PostgreSQL column is a stream like a request's body.** A small value stays a value.
   Columns come in their order, and what was not read of one is skipped at the next. An open
   column keeps its connection, so a slow visitor holds it; who minds loads it first.

## What stands today

- Two contracts for streams: `byte_stream::read(lease)`, where the reader brings a buffer
  that lies there while it waits, and `io::stream::read()`, which hands over what came.
- The native TCP holds two rings of 16 KiB for each connection, from its first moment to
  its last. A TLS record may have 16,645 bytes.
- RIO can't wait without a buffer, IOCP can with a receive of 0 bytes, io_uring with a poll
  or with the ring's own buffers.

## To decide in the design

- [x] The design: decision 0297 (proposed, 2027-01-01), which wins over the readings above.
      `intent-reviewer`: serves, no departure; its seven holes in the contract are closed in
      the text. It answers the open points below except `postgres`' build.
- [x] 0297 step 1: the window's calculation without I/O, `io::receive_window` in
      `async-io` (2027-01-01), 44 bytes. Tried in virtual time over a model of a sender,
      since the native TCP's window is its ring: `async_io_receive_window_trial`, with its
      tables in `libraries/io/async-io/tests/README.md`. From 16 KiB to the window that
      follows, an upload at 20 ms on 1 Gbit/s goes from 0.73 to 98.73 MB/s (the best fixed
      window: 106.34 with 4 MiB). It changed items 14 to 16 of the record.
  - [x] The same trial over vtr's own TCP (`tcp_upload_trial`): at 20 ms on 1 Gbit/s
        104.40 MB/s, where a window of 16 KiB gives 0.72, at 150 ms 48.93 against 0.10.
  - [ ] An upload at 150 ms on 1 Gbit/s takes the first second and more to grow from 64
        KiB: 30.75 MB/s over 100 MB, where a fixed 64 MiB gives 43.74. To be looked at
        when a real upload asks for it.
- [ ] 0297 step 2: the native TCP's buffers from the pool, with that window.
  - [x] Sending (also step A of `phase-16-copies.md`): the ring comes with the first
        copied byte and goes back when all is acknowledged or the connection has ended.
        1,000 quiet connections hold 0 bytes of it, established, after an answer and
        half-open (16,384,000 before): `netstack_held_memory_test`,
        `tcp_test_send_ring.cpp`. hello_web's code: +464 bytes on x86-64, +0 on Arm.
    - [ ] It costs 142 instructions for each answer that is acknowledged before the next
          (the pool's take and give): 17,554.4 became 17,838.9 for a request of 120 bytes
          and an answer of 300 at both ends with the simulated wire, +1.6 %. Over HTTP/1.1
          (a kept GET, server, client and wire) 21,800.9 became 22,091.1, +1.3 %.
    - [x] Its nine mutation entries ran, all killed. Of the reader's remarks: waves of
          buffers keep their memory in the page heap (0113, 1.85 us for a request and its
          answer with 500 connections in step, where it was 5.6); who waits on a connection
          whose IPv6 address is gone is woken; no card delivers a frame before its transmit
          returns, and `transmit_fn` says that none may.
  - [x] Receiving: bytes that nobody waits for lie in buffers of a pool, packed, one list
        in the order of their numbers, and go back when read (`tcp::receive_buffer`,
        `tcp_test_received.cpp`). 1,000 quiet or half-open connections hold 0 bytes of
        them (16,384,000 before). hello_web held 128 KiB for each connection only so that
        a window scale was in use; it says nothing now. No frame more leaves. Code:
        hello_web +1,648 bytes on x86-64, +2,048 on Arm.
    - [ ] The kept GET above costs 209 instructions more: 22,300.5, +0.9 %.
    - [x] After its reader: a window that shrank below what lies unread draws no segment
          for each read (64 and 255 of them in two cases); the scale is 10 by default, not
          14, so windows are told in steps of 1 KiB and go to nearly 64 MiB; a shut window
          opens by a segment or half of it, also for a probe; the page heap lets go what
          waves kept under a small load too, and cools at a fixed price. The mutation
          entries of the half and of these repairs ran, all killed.
    - [ ] The told edge still goes back by less than 1 KiB as a window closes, so a
          segment that is on its way may be sent twice. A sender that waits for its ACK
          would not.
    - [ ] Bytes behind a gap that stay alone: a peer that sends 8 bytes in the right
          places holds up to 8 buffers (128 KiB) until the connection ends, no timer ends
          it, and the window never rests meanwhile. Such data is dropped after a while,
          which RFC 2018 8 allows, or moved to a room of its size.
- [ ] 0297 step 3: the contract, its suite, and the adapter.
  - Who holds what arrived, and what ends that (the native TCP; the simulator does the
    same):

    | State | Holds the bytes | Ends with |
    |---|---|---|
    | waiting, nothing there | nobody; the wait is a node in the stack | data, the end, a failure, `close()`, a cancel, the wait's destruction |
    | data there, looked at | the connection's list of pool buffers; new ones go behind | `consume`, `take`, a `wait` that joins, `close()` |
    | half consumed | the first buffer, whole | its last byte consumed |
    | `wait(beyond)` over two buffers | one more in front, with copies of up to twice as many bytes as were asked for and room for twice as many again, from the pages when that is over a receive buffer; those wholly copied go back. `take(1)` of it holds all of it. `full` joins nothing | as data there |
    | taken | the buffer, which counts the list and each lease | the last of them; on the connection's core |
    | reset or ended by the peer | the list, as before; a reset after the end stays the end | as data there |
    | ended by the stack: `end_connections()` | the list, as before; then `ended` if the FIN had come, else the failure | as data there |
    | ended by the stack: its IPv4 address is lost to somebody else | the same | as data there |
    | ended by the stack: its IPv6 address is removed | the same | as data there |
    | ended by the stack: its IPv6 address has run out (`flush_conn6`) | the same | as data there |
    | closed with a piece held | nobody: `close()` ends the piece | - |
    | stream or stack gone, a lease out | the lease; the pool outlives it | the lease's end |

  - [x] `io::receive_stream`, `io::arrival`, the suite (`receive_contract.hpp`, 21 cases),
        the simulator's stream, and `io::read_by_lease`, with the old stream suite over it
        (`simulation_receive_test`).
  - [x] The native TCP's streams, over IPv4 and IPv6 (`netstack_receive_test`,
        `netstack_ipv6_test`, `tcp_test`); `read` keeps its way into the reader's lease.
    - [x] After its reader: what was received outlives a connection that the stack ends
          (the table's four rows). A wait that nothing could end had two causes, and each
          has its repair: `consume` settles the window at once, so that `most_unread`
          promises only what will be told; and a window that shrinks before it could be
          told (the card is full, another connection is first in its queue, a second is
          quiet) ends the wait with `full`. The same settling lets a window start again
          after a quiet time for who consumes, as for who reads. A fixed look ahead just
          under a buffer's size is copied once for each time it was used up, not each
          time.
    - [ ] While the card is full its retry asks the connections in an order that stays, so
          only the first of them is ever tried (`stack::retry_blocked_output`).
    - [ ] Over the adapter the server's read costs 162 instructions more for the kept GET
          above, 22,462.5 (+0.7 %), since its bytes lie in a buffer before they are copied
          into the reader's lease. Plain `read` still puts them there at once: 22,296.5,
          where it was 22,300.5. That way goes with the old reads in step 6.
    - [ ] hello_web, which does not use the contract, grew by 240 bytes of code on x86-64
          (+0 on Arm, whose padding takes it): a receive buffer says how much room it has
          and who holds it, each read says what it waits for, and a change asks whether a
          wait has become too long for the window.
    - [x] Half a request that waits for its rest holds a page or two and no receive buffer
          of 16 KiB (`receive_buffer::settle`): a wait that goes on moves the bytes in
          order to a block from the pages, when it begins and after a segment that doesn't
          end it. Not while a range behind a gap lies here, whose place is by its number,
          nor past 4 KiB, nor where the pool's buffers are smaller than two pages.
  - [x] io_uring: `uring::tcp_receive_stream` (and `tcp6_receive_stream`) passes the suite
        over loopback, with plentiful buffers and with four for two streams. 1,000 quiet
        connections hold 1,012 bytes each of the process, where a read that waits with a
        4 KiB buffer holds 5,026.
    - [x] Memory follows the bytes: single bytes under one wait for many held a buffer
          each, 2 MiB for 1,000 bytes and no end before the buffer ids. Two pieces are
          joined before the next receive now. The native TCP's buffers are packed, and the
          suite's case `single_bytes_hold_little` holds it to the same bound.
    - [x] Who has nothing to receive asks for no buffer (the kernel polls the socket
          first, `IORING_RECVSEND_POLL_FIRST`), hears an end or a reset without one, and a
          buffer that is given back goes to the first in the line past all who come later.
    - [x] A reset or a time-out that a write hears first is no end for who reads
          (`ring::lost`; the suite's case `reset_that_a_write_hears`). Today's reads
          (`tcp_stream`, `tcp_exchange_stream`) had the fault too, so an HTTP client could
          take a cut body that ends with the connection for a whole one.
    - [x] A reader who always leaves a rest had receives of 4 KiB, 2,539 for 10 MB. What
          it is offered doubles while the kernel fills it, up to 64 KiB: 158.
    - [x] The line costs who has none nothing but a split function: `http_uring_bench` has
          480 bytes more than before part B, about 330 of them for the lost connection, as
          `hello_web` has 400 and `uring_udp` 224 (linux-clang).
    - [x] The kernel polls first only when the last receive left nothing: with a poll
          before each, 1 GB took 0.19 to 0.23 s of processor time instead of 0.16 (three
          runs each, not by turns).
    - [x] Closed without the change: a busy connection that keeps its buffer. It would
          save 132 instructions of user space for a small request, and hold a buffer that
          nobody uses, with a timer for each ring to take it back. The choice at arrival
          costs 191 more than today's read (1,939 and 1,748 for the server's two
          operations), at the same two system calls; a GET over HTTP/1.1 is 7,385, server
          and client. The kernel's own instructions are not counted (`perf_event_paranoid`
          is 2).
    - [ ] What goes back to the pool past the line (a writer's buffer, an exchange
          stream's on the same ring) is found by a look each second. Only a pool with a
          limit that is out has a line.
    - Who holds what, with the kernel as a party. A stream receives for a wait alone, one
      receive at a time. K: the
      receive is in the kernel. What frees is one function, a piece's last holder; it is
      called by `consume`, a lease's end, a join and `close()` (from `abort()`, the
      destructor and the move assignment too). A descriptor closes in `ring::close_fd`
      alone, a buffer goes back in `receive_buffers::recycle` (to the line, else to
      `buffer_ring::recycle`) and, at the end, `unwind`.

      | Event | K selects a buffer | K writes behind a joined block | No operation |
      |---|---|---|---|
      | data | the buffer becomes a piece, the wait ends if it is enough; else two pieces are joined into a block, and the next receive goes behind it | the block is longer | - |
      | the peer's end, a reset, a time-out | the receive gives 0 or the error; 0 after an error that a write heard (`ring::lost`) is that error | the same | the next wait asks the kernel |
      | the wait is canceled | the kernel is asked; its completion ends the wait, and bytes that came stay | the same | no wait is out |
      | the wait is destroyed | the operation goes on, and the next wait takes it over | canceled: nobody would want the block | - |
      | `close()`, `abort()` | pieces go back; the completion ends the wait with closed; a buffer chosen by then goes back unread | the operation is a holder of the block, so it stays until the completion | pieces go back |
      | the stream is destroyed | the state stays until the completion | the same | the state goes |
      | the buffer ring ends | closed streams are told, and their completions touch it no more; it gives back what the kernel chose. An open stream: panic | the block is not its memory | an open stream: panic |
      | the ring ends | the buffer ring went before it, so the stream is closed: its destructor waits for the completion, and nothing begins anew | the same | - |
      | a lease of `take()` outlives the stream | it is a holder of its piece, until the buffer ring's end: panic there | it is a holder; the ring's page source outlives it | the same |
      | the group is empty (ENOBUFS): only who has data, an end or an error learns it, since the kernel polls the socket before it picks | asked again if a buffer came meanwhile or the pool gives one; else a look at the socket (`MSG_PEEK`) tells an end or an error at once, and who has data stands in line with a time-out of 1 s in the kernel, which is canceled when a buffer is lent. So cancel, `close()` and the ring's end find an operation there too. A pool with no memory left: out of memory (0295) | - | - |
      | a buffer is given back while there is a line | the first has it at once, before it runs; it receives into it by a plain `recv` when its time-out has ended. Who comes later finds the group empty | - | - |

      Who has no operation has no wait: each wait that goes on has exactly one, and every way
      to end it is that operation's completion. A stream that was lent a buffer and has
      no use for it (canceled, closed) gives it back, so to the next in line. One that holds a part of what
      it waits for never stands there: it copies its part into a block, gives the buffers
      back, and receives behind the block. Else two could wait for each other.
  - [x] IOCP and RIO: `iocp::tcp_receive_stream` and `rio::tcp_receive_stream` (and the
        two of IPv6) pass the suite over loopback, also with few buffers for two streams.
        A quiet connection holds 1,634 and 2,699 bytes of the process, where a read that
        waits holds 5,480 (a 4 KiB buffer) and 3,256. An exchange of two small requests
        takes as many instructions on IOCP within the spread of 2 % (115,900 and 114,500),
        though each receive is one call more, and 0.8 % more on RIO; Windows' own are
        counted.
    - [x] What IOCP's second call costs: it is a receive that doesn't wait and ends in the
          call, without a completion. The wait before it ends in its call too when bytes
          are there (`FILE_SKIP_COMPLETION_PORT_ON_SUCCESS`, which the port sets on each
          socket), so a receive is two calls and one completion at most. A receive that
          was filled is followed by the next one without a wait. To try before each wait
          would be a call for nothing on a kept connection, whose next request is never
          there yet.
    - [x] A reset that a write hears first is told to who reads, by today's reads too: a
          case in `iocp_ownership_test` and one in `rio_stream_test`.
    - [ ] Windows drops at a reset what nobody has received (the suite's
          `drops_at_a_reset`): what step 4 makes of an answer before a reset is its to
          say.
    - [ ] `uring::tcp_receive_stream` has a wait of its own, which is this one's twin:
          it takes `io::receiving` (`receive_wait.hpp`) when it is next changed.
    - [ ] The shop's `conformance.py` on Windows, which needs the databases' machine.
    - [x] Who waits with a part holds no buffer and no second slot (0297 item 8), on
          io_uring too: the part moves to a block of about its size when the wait goes on
          and nothing more is there (`received_pieces::settle`). Before, as many strangers
          as a pool has buffers, with a byte each, held it for good: the suite's case
          `parts_stop_nobody`, over four buffers. A large block goes back the same way.
    - [x] On RIO a silent connection holds one slot, whatever it sent. A filled slot is
          not reason enough for a buffer: Windows is asked what it has (`SIO_TCP_INFO`; a
          registered socket refuses `FIONREAD`), some 4 us, and only when all it told of
          was received.
    - [x] RIO's slots and buffers share one limit, and a region never goes from one to the
          other. Each stream is promised a slot when it is made, or is refused, so a wait
          never lacks one unless the program keeps leases; then a free buffer does. A
          buffer as the first remedy would have let quiet connections take those that
          writes need, which fail without one.
    - [x] A join reserves what the receive behind it asks for. A message of 1 MiB that is
          there at once was copied 1,801,824 bytes in all, and is 1,015,504 now; one in
          segments of 16,000 bytes, with a pause after each, 2,112,000 and 2,232,512 (a
          model of the calls of IOCP's receive, over the same class).
    - [ ] Only the first in RIO's line tries in each pass; before, each looked. No test
          shows that the others rest: the tries were as few before.
    - [x] The question to Windows cost an upload on RIO some 20 % where both ends share a
          thread over loopback. It is asked only once half of `locked_bytes` is
          registered; before that, and without a limit, filled memory is followed by a
          buffer, which a stranger then holds who sends 272 bytes and is silent. 64 KiB
          take 19.1 us, and 22.8 with the question each time (`rio_bench`, "rio, by wait:
          TCP bulk", the medians of seven runs each by turns, no measuring window).
    - [x] A wait for a first byte on io_uring looks at no block: the server's two
          operations of a kept small request take 1,924 instructions of user space, before
          1,955 (a read takes 1,748).
    - [ ] Without a mutation entry yet, of IOCP's and RIO's streams: each order in
          `receive_wait.hpp`'s `is_over` and its `refuse`; on IOCP `leave_line`, the
          growth of `room`, `in_event` and the buffers' count; on RIO the two `hear_ends`
          of `ask` and a receive that Windows refuses.
    - [ ] RIO's engine has 32 bytes more, 432, also without such a stream: the line.
    - Who holds what, with Windows as a party. IOCP: W has a receive of zero bytes, so no
      buffer of ours; the bytes come by a receive that doesn't wait and ends in its call.
      RIO: W has a receive into a registered slot or buffer and can't give it back.
      Sockets close in `socket_handle::close` alone (from the stream, `cut`,
      `close_when_answered`); a registration ends in `~registered_memory` alone, with the
      engine; a slot of the port's table in `deliver`; a buffer with its last holder.

      | Event | IOCP, W has the zero-byte receive | RIO, W has the receive |
      |---|---|---|
      | data | nothing is taken until a wait is there: one receive into a pool's buffer, or behind what lies there | the memory becomes a piece, or a few bytes go behind what lies there and it goes back |
      | the peer's end, a reset | the zero-byte receive ends; the receive that doesn't wait says which | 0 bytes, or the status |
      | the wait is canceled | `CancelIoEx`; the completion ends the wait, what came stays in the socket | the wait ends in the port's next pass; the receive stays, and what it brings is the next wait's |
      | the wait is destroyed | the receive goes on, and the next wait takes it over | the same |
      | `close()`, `abort()` | pieces and buffers go back in the call; the completion ends the wait with closed | pieces go back; the memory in W's hands at the completion; the wait ends in the next pass |
      | the stream is destroyed | its state stays until the completion, and holds no buffer | the same, with that memory |
      | a completion not read yet | the port's table holds the operation; the state is told when it is read | the engine's queue; the same |
      | a lease of `take()` outlives the stream | it is a holder; the pool outlives it, the pages do | the same; the engine outlives it |
      | the buffers, the engine end first | panic for an open stream; a closed one has forgotten the buffers | panic, as today |
      | the port ends first | its destructor waits for the completions of closed sockets, panics for an open one | the engine went before it |

    - The line, where a pool has a limit. Who stands in it: on IOCP who has bytes to take
      and found no buffer; on RIO who needs memory to hear anything at all, and found
      neither a slot nor a buffer. A wait holds no pool's buffer while its peer is silent,
      with a part or without, and on RIO it has the slot that it was promised: so quiet
      peers never make a line. What does: leases that the program keeps, and pieces whose
      reader is busy elsewhere. Each in it wants one buffer and can use it at once. The
      port's loop asks the pool before each sleep while there is a line, for the first in
      it alone, so it doesn't matter who gave the buffer back or how; nothing can come
      back while the loop sleeps, since all of it is one thread's. Who comes later stands
      behind. Silences: a pool whose buffers are all with the program, for as long as it
      keeps them, as on io_uring; an end or a reset in the line is heard with the buffer,
      not before.
- [ ] 0297 steps 4 to 6: TLS and HTTP/1.1; HTTP/2, QUIC and HTTP/3; PostgreSQL's column as
      a stream, memcached, DNS and the clients, and the old reads go.
  - [x] TLS over a transport that gives the contract gives it too, and who waits holds no
        buffer of either: `phase-16-receiving-tls.md` has who holds what, the ends, and
        what a peer buys for free.
    - [ ] Over a transport that only has `read(lease)` (today `net`'s streams on Linux and
          Windows) the old way stands beside it, with `stream_buffers::in`, `input_owner`
          and the large `in` of `resting_pages`. They go when `net` gives the contract.
    - [ ] `watched_stream` and `begun_stream` (web-server, over TLS) wrap `read` and let
          `wait` through unseen: they have to know it before http's server calls it.
  - [x] On io_uring: a multishot receive with selected buffers, one submission for many
        arrivals. The server's two operations of a kept small request take 1,611
        instructions of user space, where 1,924 are without it and a read takes 1,748; the
        two `io_uring_enter` stay.
    - [x] Kernels exist that have the bound and lose the end when it comes with bytes
          (CVE-2026-23473): a trial plays that race once in a process, and a kernel that
          fails it, or has no bound, gets the single receives (`detail/flow_trial.hpp`).
    - [ ] The trial has run on 6.18.58 alone, which passes. On a kernel with the fault, or
          before 6.17, it has not. Nor is it known what the kernel's own part of a request
          costs, with the flow or without.
    - What it takes before anybody asked is bounded by the kernel: `optlen` is a total
      after which the receive ends, `len` the most of one arrival, so at most `optlen - 1
      + len` bytes come (Linux 6.17; an older kernel refuses `len` there, from memory of
      its source). With half a buffer and a buffer that is
      less than two buffers, as one submission and not as a rate: a reader who is slow
      gets no more. It is begun only by a wait with nothing here, and only when
      `most_unread` has room for both, so `full` says what it said. Everything else waits
      in the kernel's socket buffer, whose window only receives move.
    - Bytes that nobody waits for hold no buffer: they are copied behind the last block of
      pages, or into a new one. The bound counts memory then too, whatever the pieces.
      What a reader looks at stays where it is. An idle connection has the operation and
      no buffer: the kernel's first try gives its buffer back when nothing is there.
    - It is never submitted with `IORING_RECVSEND_POLL_FIRST`, as the single receive is.
      With it, bytes and a reset that were in the socket before the submission gave the
      bytes and then nothing, for ever (Linux 6.18, a program of its own, 3 of 3; without
      the flag 0 of 10, and 0 of 1,500 with the reset at a random moment). So the first
      try needs a buffer in the kernel's ring; with none the single receive waits as
      before, and who has nothing to receive stands in no line.
    - Who ends it: its total (the last arrival has no `IORING_CQE_F_MORE`); the peer's
      end or reset (told to the next wait if none is out); `ENOBUFS` (with a wait as
      before, without one nothing: the next wait begins anew); a canceled token (the
      cancel's end may reach the next wait, which begins anew); `close()` with its
      descriptor, and the state lives until the last completion; the buffers, which may go
      before that on a closed stream. A destroyed wait ends nothing.
    - A wait for more than lies here, while it is out: what lies here moves to a block
      first, and arrivals are copied behind it, until the total. Then the receives behind
      the block go on.
- [x] QUIC and HTTP/3: each stream takes its record from a pool when it opens, any number of
      them, as HTTP/2's do (`plan/rules-memory.md`, "Inside a connection too"). The design,
      its table of walks and the numbers: [the streams](phase-16-quic-streams.md).
  - [ ] `quic_connection_fuzz` tries some 85 inputs a second (5,087 in 60 s). Measured: an
        input takes 12.7 ms on average, and one with nothing in it 5.8 ms, the handshake;
        a server with larger datagrams needs 39 ms before its input begins. Under
        callgrind, where AES runs in its portable form, four fifths of that handshake are
        AES-GCM and SHA-2; which form the fuzz build runs was not looked at. So fewer
        records for an input bring twice as many at the most. Ten times as many need a
        start without the handshake (a connection copied after it) or a cheap cipher in
        the test double.
  - [ ] QUIC's receive windows, a stream's and the connection's, stay fixed until 0297's
        step 5, which gives them `io::receive_window`.
  - [ ] Bytes that are not read, or wait behind a gap, hold a whole ring of their stream: a
        client that sends one byte on each of 100 streams holds 100. What bounds it is the
        number of connections and `max_streams_bidi`.
  - [ ] web-host still lets a connection have 8 requests at once over HTTP/3 and 16 over
        HTTP/2 (`h3_request_streams`, `h2_streams`). They reserve nothing. Without them its
        boot report of the memory at worst has no number to count with.
- [ ] A search of the whole tree for the same: arrays and template numbers that reserve "the
      most at once" for a connection, a client or a server. Those that the protocol itself
      bounds (the routes of one DHCP answer) may stay. Seen so far: `x509`'s `MaxPeerCerts`,
      `dns`' and `neighbors`' places. `http2`'s client has its streams from the pool too.
- [ ] What the design had to decide, held against every layer (card, TCP, TLS, HTTP/1.1,
      HTTP/2, QUIC, HTTP/3, the program) and every backend (io_uring, IOCP, RIO, the native
      stack, the simulator), with what each costs for a small request and a large upload.
  - [ ] A table of every protocol here: what it holds whole today, how large a peer can make
        it, and whether it must.
  - [ ] `postgres`, after the design: a column as a stream. Today `next()` in its
        `detail/block.hpp` takes the announced size, up to 2 GiB, before a byte of it has
        come (bound in `src/line.cpp`), and a refused run ends the program.
  - [ ] A message in several buffers: a list, or a copy where a layer needs it in one piece.
  - [ ] How far windows may grow when strangers reach them: no limit that nobody configured
        is the owner's rule, and a peer that delays its ACKs looks far away. Proposed: one
        that a program may set for all connections together.
  - [ ] The order of the build. First candidate: the native TCP gives back its receive ring
        when all is read and its send ring when all is acknowledged (`phase-16-copies.md`,
        step A, has the sending half).

## A receive window that grows

What was known before this page: [the detail](phase-16-details.md#a-receive-window-that-grows).
