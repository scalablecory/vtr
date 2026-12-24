# 0213: TCP and UDP on Windows Registered I/O

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  that UDP keeps Registered I/O is the owner's, 2026-12-22; implemented before the owner
  could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/windows/iocp/`, `hal/windows/rio/`

## Context

GAP-33: Windows' Registered I/O (RIO) sends and receives through queues in shared memory,
from buffers registered once, where an overlapped call on the completion port costs a
system call and locks its buffer each time. It comes with rules of its own, most of which
the documentation does not give. They were measured (Evidence): on one machine, Windows 11
build 26300, over loopback only. **Nothing here was run on a real network.**

The rule that shapes the design: closing a registered TCP socket before the peer has
closed its side resets the connection, and a peer that is a registered socket too loses
the bytes it has not read. An HTTP server that sends its last response and closes would
cut it off.

## Alternatives

For the wait: a loop of its own, or the port's (decision 0212's `packet_source`; chosen).

For the close of a stream:

1. `closesocket` at once, as on an ordinary socket: resets every connection.
2. Half-close, then `closesocket`, with or without a pause, `SO_LINGER` or `DisconnectEx`:
   resets too.
3. Half-close, wait for the peer's end, then `closesocket`. The one chosen.

For UDP's receives: post one for each waiting `receive_from` with the caller's buffer,
which drops whatever arrives between two of them; or keep a fixed number posted into the
socket's own memory and copy. The second.

## Decision

- **1. An engine is a pool of registered memory and one completion queue on an
  `iocp::port`, and both grow with use** (`INTENT.md`, "Memory" and "Limits"). The pool
  registers further regions, each as large as all before it together, up to 2 MiB, and
  keeps them. More at a time only holds the loop for longer: 64 MiB take 4.1 ms, 2 MiB
  71 us, and many regions cost next to nothing (rio's README, "Benchmarks"). The queue is enlarged when a socket is made that does not fit. A limit of
  connections and one of registered memory may be set at run time; there is none by
  default. What a limit or Windows refuses is answered at once (decision 0124), and
  `last_refusal()` names the resource. The buffer size, `close_wait` and a UDP socket's
  depth are the composition's to choose.
- **2. The composition chooses.** `tcp_options::registered_io` opens a socket for RIO, and
  `rio::tcp_stream::adopt` takes the connection over. The listener is opened with it too:
  with an ordinary listener, receives on the accepted socket did not complete.
- **3. A stream waits for data in a small registered slot of its own,** so an idle
  connection holds no buffer; what arrives there is copied into one of the engine's
  buffers. Bytes that fill the slot move the stream to receiving straight into buffers,
  which it lends to the reader. It goes back to the slot after a receive that would have
  fitted, or a write that answers all that came. A write from an engine's buffer is sent in
  place; any other is copied into one. A second receive posted during a flow was tried and
  left out: it helped only with both ends on one thread, and would leave each connection
  that took an upload with a buffer, since a receive cannot be taken back.
- **4. A closed stream keeps its socket until the peer's end arrives.** It sends its own
  end first. Three things cut the wait short with a reset: `engine_options::close_wait`,
  which has no default; a new socket that would be refused, by the limit of connections or
  by a Windows without memory for its queue, which ends the oldest closing connection; and
  the engine's end. A closing connection counts as a connection, so silent peers cannot
  exhaust a server that has a limit; without one they hold a socket each until
  `close_wait`. `close()` returns no result in the stream contract, so `engine_stats`
  counts the four endings apart.
- **5. A close with writes pending resets the connection.** RIO has no cancel for one
  request, and `closesocket` leaves sends pending until the peer reads. Lingering for no
  time ends them.
- **6. A canceled write never reports bytes back that Windows still reads.** Copied pieces
  go out without the write; a piece sent in place ends only with the connection.
- **7. A UDP socket keeps `receives` receives posted** in its own registered memory. A
  datagram is copied into the caller's lease and its receive is posted again at the port's
  next pass, so the leases that a consumer keeps take nothing from the depth.
- **8. UDP requests and a stream's sends are queued with `RIO_MSG_DEFER` and committed once
  per pass,** before the port can sleep. Windows may leave a deferred request alone until
  the next commit, so no other path may sleep with one queued. A stream also commits before
  it sends its end, which would overtake the pieces of a canceled write. When Windows
  refuses the commit, only the socket's end brings those sends back: the stream is reset.
  A stream has one receive under way at most, and that is not deferred.
- **9. `send_segments` is the backend's own operation:** a lease, a destination, a segment
  size, one completion for all of it. async-io's datagram contract is unchanged; the shape
  is meant for phase 12h's segmentation item to take over.
- **10. Memory is freed after Windows is done.** A closed socket's state lives until its
  last request has completed, and a UDP socket's registered memory goes back then; the
  engine's destructor waits for all of them.

What the backend promises, and what ends each promise (cases of
`hal/windows/rio/tests/rio_stream_test.cpp`, and of
`hal/windows/rio/tests/rio_datagram_test.cpp` for UDP):

| Promise | Ends with | Test case |
|---|---|---|
| A peer that reads gets every byte written before `close()` | `close_wait`, a needed place, or the engine's end | "a last response written and closed reaches a slow registered reader whole" |
| A silent peer holds its place for a bounded time | `close_wait`, from a sleeping port | "a peer that never closes is reset after close_wait, from a sleeping port" |
| Closing connections never keep a new one out | the oldest one's reset | "a new connection takes the place of the oldest one that is closing" |
| Requests under way survive the queue's growth | their completion | `rio_growth_test`: "the completion queue grows with requests under way, and loses none" |
| Buffers are Windows' until each request has completed | the engine's destructor, which collects them all | "an engine destroyed with connections closing ends them and frees its memory" |
| A packet still on its way finds live memory | its arrival at the port | "engines come and go on one port with their packets on the way" |
| A write's bytes are the caller's again when it ends | the write's end, by a reset if need be | "canceling a write sent from the engine's buffers gives them back by a reset" |
| A canceled read loses no bytes | the next read, which gets them | "a canceled read's receive serves the next read, with one buffer in all"; `rio_slot_test`: "bytes in the slot wait for a canceled read's successor" |
| An idle connection holds no buffer | bytes that fill its slot, until a small receive or an answer | `rio_slot_test`: "a read waiting on an idle connection holds no buffer", "after an answer to all that came, the stream waits in its slot again" |
| A burst no deeper than the posted receives arrives | the first datagram past the depth | UDP: "a burst as deep as the posted receives arrives whole and in order", "a burst deeper than the posted receives loses its end; the socket goes on" |
| No deferred request waits for a sleeping port | the pass that commits it | UDP: "sends and receives go to Windows in batches, all before the port sleeps"; `rio_batch_test`: "writes issued together go to Windows as one batch, before the port sleeps", "a write issued by the coroutine that a read resumed goes before the port sleeps", "writes past the sends that Windows may hold follow as those end" |
| The end of a stream comes after every byte queued before it | a refused commit, which resets it | `rio_batch_test`: "the end of the stream goes after the bytes queued before it", "an end of the stream before sends that Windows will not start is a reset too" |
| A closed UDP socket's memory is not reused too early | its last request | UDP: "a socket closed with receives posted and waiting ends them; its share is free"; with requests not committed, "a socket closed right after a send, before the loop turned, ends it", "a socket closed right after it took a datagram ends the receive it posted again", "an engine destroyed with requests that no pass committed ends" |

**Against ordinary sockets.** The shared stream suite, its close cases included, passes on
both backends unchanged. They differ in this, and only here:

- After `close()` a registered connection holds its place until the peer closes, and may
  end in a reset. An ordinary socket's close leaves both to Windows.
- A canceled read keeps its receive posted, in the slot or with a buffer.
- A UDP datagram without a posted receive is lost. An ordinary socket has a receive
  buffer.
- A write canceled in part ends the write side on both; one sent from the engine's own
  buffers also ends the reads.

## Consequences

- **A completed send does not mean that the peer has the bytes.** It never does with TCP;
  here the reset makes it matter, so the README says it beside the close.
- When `close_wait` runs out, the peer loses what it has not read. A short bound cuts off
  slow readers; a long one holds places for silent ones, until a new connection takes
  them.
- An idle connection holds its slot in RAM, since Windows refuses a receive of zero bytes.
  One whose peer sent much, got no answer and fell silent holds a buffer instead.
- UDP drops are invisible: Windows' counters do not move. `datagram_stats::dry` says only
  when drops were possible.
- A program that does not link the library pays for two hooks in the port: a deadline
  compared once per sleep, and a flag passed when a socket is made.

## Evidence

Probes on the owner's PC (Ryzen 9 5950X, Windows 11 build 26300), loopback, 2026-12-22.

- **1. The reset.** `GetTcpStatisticsEx`'s `dwOutRsts` over 50 connections in each case.
  The sender closes: ordinary sender 0 resets; registered sender 50, whatever the reader
  is, with nothing sent, after a half-close, and after the reader had read everything. The
  peer closed its side first: 0. Half-close, wait for the peer's end, close: 0. Closing
  with received bytes unread: 50. On a real network the same is assumed, not tested.
- **2. What it costs the reader.** Both ends registered, bytes unread at the close: the
  reader gets 10054 and loses them, in three runs alike; also after `shutdown`, a pause of
  50 ms, or a linger of 5 s. `SIO_TCP_INFO` showed the sender in FIN_WAIT_2 with nothing
  in flight, so the bytes had arrived. An ordinary reader lost nothing.
- **3. Ending requests.** `CancelIoEx` finds none (1168). `closesocket` completes pending
  receives (10053) and leaves sends pending while the peer does not read (3 s, then the
  probe ended). `SO_LINGER` of 0 before it ends the sends at once. Windows itself ended
  half-closed connections with a silent peer after about 120 s; `close_wait` decides
  earlier.
- **4. The queues.** `RIONotify` twice without a completion is an error. Closing a queue
  that is armed sends no packet; one whose completion came first does, even after it was
  dequeued. A receive of zero bytes completes with 10022 and loses the data that woke it.
- **5. The listener.** Accepted from an ordinary listener, a registered socket's receive
  did not complete within 300 ms, 5 of 5; from a registered one it did.
- **6. UDP.** Datagrams beyond the posted receives were lost at every `SO_RCVBUF`. Seven
  lost ones moved no counter of Windows' UDP statistics. A segment size of 100 as control
  data of one 350-byte send arrived as 100, 100, 100 and 50. `UDP_RECV_MAX_COALESCED_SIZE`
  was accepted and had no effect; over loopback it has none on an ordinary socket either,
  even with 128 datagrams waiting, so this says nothing about a network card's traffic.
  Deferred requests did nothing for 300 ms, and ran at `RIO_MSG_COMMIT_ONLY`. Closing the
  socket ends those not committed too, sends and receives, with an error each; a deferred
  datagram does not go out (2026-12-23, by the three cases in the table above).
- **7. Memory.** A socket's queues take 544 bytes of non-paged pool at depth 1 and 2,352
  at depth 16. Registering 16, 64, 256 and 1024 MB took 114, 395, 1,722 and 8,793
  microseconds, with no privilege.
  A completion queue enlarged with 16 receives under way lost none of 5 completions and
  sent the packet it was armed for exactly once, armed before or after the change; enlarging
  one to 65,536 places took 301 microseconds, to 1,048,576 4,582 (machine not quiet).
- **8. Numbers,** quiet machine (load at most 0.26, shared CPU, High performance power
  plan), median of 5 runs, nanoseconds, completion port against RIO:

  | | backends | raw calls |
  |---|---|---|
  | TCP exchange of 64 bytes, 1 connection | 19,498, 15,175 | 17,902, 14,010 |
  | the same, 64 connections | 19,137, 16,952 | 17,625, 14,998 |
  | TCP bulk, per 64 KiB | 17,353, 17,080 | 16,615, 14,457 |
  | UDP datagram of 1,200 bytes, bursts of 32 | 9,542, 5,728 | 5,292, 4,116 |
  | the same as segmented sends | no such send, 2,916 | 2,794, 2,237 |

  So TCP has two answers. Many small exchanges save 11 to 22%, and that is what the backend
  is for. Bulk saves 2%. The README has the ranges and UDP's loss by depth.
- **9. Why bulk saves 2% here and 13% with raw calls** (2026-12-23, not quiet). The raw
  program had warmed its connection up. After one transfer of 64 KiB that the peer read to
  its end, the backend takes 14,700 against the port's 17,800; without it, 19,200 against
  19,700, most times. Requests, order and buffers are the same in both, so the cost is in
  Windows and not in the backend. A send that finds no receive posted costs a further 2,900.

Not known: a close while Windows is still sending our end after the peer's (the peer
closed first; the probe saw no reset), and the destination address of a multicast
datagram.
