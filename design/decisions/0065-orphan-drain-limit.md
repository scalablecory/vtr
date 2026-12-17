# 0065: The application bounds how long a connection it closed may drain

- Status: proposed (decided by Claude under the owner's 2026-12-12 delegation for the M4
  re-review's findings; a record Claude writes stays proposed until the owner accepts it)
- Date: 2026-12-12
- Phase: 10
- Amends: decision 0064 (which closed connections a full table may take)
- Governs: `examples/web-app/`, `libraries/net/netstack/`

## Context
The M4 re-review (`plan/reviews/2026-12-12-m4-rereview.md`, M4RR-1) found the variant of
M4R-1 that decision 0064 does not cover. A peer that keeps a small, non-zero window and
acknowledges what arrives (a slow reader) never lets the connection time out: each ACK is
new, so `timeouts_in_a_row()` stays 0, and 0064 resets only connections whose peer has
stopped acknowledging. When the application closes such a connection with data still
queued (the TLS server's first flight at the handshake deadline, a response at a write
deadline, any response to a peer that reads slowly), the orphan drains at the peer's pace,
minutes for a few kilobytes, and while it does it counts as draining: a SYN on a full table
is dropped, a SYN cookie's ACK finds no slot. 48 such peers hold the native web app's table
and both ports refuse new clients. The re-review's repro: 32 peers reading a 2,000-byte
response through an 8-byte window kept a 32-entry table full for the whole run.

RFC 9293 gives a TCP no bound of its own here: a graceful CLOSE delivers what was queued
(3.10.4), a zero window may stay closed as long as the peer answers probes (MUST-37), and
R2 is at least 100 s (SHLD-11). It gives the application two: ABORT at any time (3.10.5:
an RST, the record deleted) and the user timeout (3.9.1, OPEN's timeout: data not
delivered within it aborts the connection; MUST-21 lets the application set R2). The
owner's rule is no RFC deviations, so the stack may not reset a live, slow peer on its own
initiative; the application may.

## Alternatives
- **A. A drain limit the application configures (chosen).** `stack_config::tcp_orphan_drain_limit`
  (default `duration::max()`: none). A connection the application has closed whose data or
  FIN is still unacknowledged that long after the close has had its ABORT authorized by the
  application; the stack carries it out (an RST, the slot reused) only when a full table
  needs the slot for a new connection, the longest closed first. Without table pressure,
  nothing is reset however slow the reader. It is the application's user timeout applied to
  what it queued before closing, measured from the close (more lenient than from each
  write), and executed lazily. Cost: one 8-byte field in `stack_config`; no field per
  connection (`conn_slot::opened`, which ordered SYN-RECEIVED evictions and is not read
  after the application has taken a connection, now holds the close time once it is
  closed); a comparison in the full-table pass of `alloc_conn` that 0064 already makes; no
  timer, no work while the table has room.
- B. The application aborts instead of closing whenever it gives up (handshake deadline,
  write deadline, budget refusal). Covers those cases, but not a complete response to a
  peer that reads slowly after a normal close (a few hundred bytes at one byte per probe
  interval takes minutes), and needs an ABORT through every adapter (`tls::stream_state`,
  http's connection) that has none today. Rejected as the fix; compatible with A.
- C. The stack bounds orphans itself (Linux's `tcp_max_orphans`, or resetting every orphan
  under pressure). A reset of a peer that is acknowledging, on the TCP's own initiative,
  with no ABORT from the user: a deviation from the graceful CLOSE (3.10.4) and, with a zero
  window, from MUST-37. Rejected.
- D. A timer that aborts at the limit whether or not the table is full (an eager user
  timeout). Correct as well, but resets slow legitimate peers on an idle server and needs
  a deadline per connection. Rejected: A resets only when a new connection needs the slot.

## Decision
A, and three changes to decision 0064's rule, which together are the final rule of
`stack::alloc_conn` on a full table (after TIME-WAIT and FIN-WAIT-2/LAST-ACK/CLOSING
connections with nothing outstanding are reclaimed):
1. With SYN cookies on, a SYN that finds no slot gets a cookie and resets nothing
   (review M4RR-2; 0064 had reset a stuck orphan for it, so a spoofed SYN could cost a
   real client the tail of its response). The cookie's ACK, which proves a real peer, and
   outgoing connects, and SYNs with cookies off, go on to the next step.
2. A closed connection (no handle, not in a backlog, not connecting) in FIN-WAIT-1, CLOSING
   or LAST-ACK is reset for the new connection if its peer has gone silent (its data or FIN
   has timed out at least once, or a zero-window probe went unanswered: 0064) or it was
   closed longer ago than the drain limit (this record). The most-timed-out goes first, the
   longest closed on a tie (since decision 0113 item 15, step (i3): the first to reach that
   count, then the longest closed past its limit, then the first whose probe went
   unanswered).
3. A zero window whose probes the peer answers no longer makes a closed connection
   reclaimable (review M4RR-3; 0064 had counted it as stalled): the connection may stay open
   as long as the peer answers (MUST-37), unless the application's drain limit has passed.
The drain check (a SYN waits for a draining connection rather than evict a half-open one,
decision 0022) is unchanged: a connection held by a zero window or one that has timed out
is not draining.

The native web app sets the limit to 2 s (`native_orphan_drain_limit`, `native.hpp`): a
response on a LAN drains in milliseconds and 2 s covers several retransmission timeouts,
while an attacker who wants the table full of younger closed connections must have the
server close 24 a second, each after a TCP handshake.

## Consequences
- A slow reader holds a slot for at most the drain limit once the table is full; with no
  limit set (every composition that does not ask), the stack's behaviour is RFC 9293's
  graceful close with 0064's reset of silent peers only.
- Under a full table a legitimate peer still reading a response more than the limit after
  the close loses its tail (an RST). The application chose the limit; the table is full only
  under overload.
- A zero-window orphan whose peer answers is never reset without the application's limit:
  a table full of those refuses new connections (a cookie is all a SYN gets), as RFC 9293
  requires.
- Revisit if an application needs the limit per connection (a store-and-forward relay
  beside a web server on one stack).

## Evidence
- `netstack_ipv4_test` "closed connections that slow readers drain are reset past the
  application's drain limit for a new client on a full table (M4RR-1, decision 0065)": the
  re-review's repro with a 20 s limit, with and without SYN cookies (no reset before the
  limit, the new client admitted after it, one reset); and without a limit the new client
  refused, nothing reset.
- `netstack_ipv4_test` "with SYN cookies, a SYN on a full table gets a cookie and resets no
  closed connection that timed out (M4RR-2)": the re-review's repro.
- `netstack_ipv4_test` "a closed connection held by a zero window whose peer answers the
  probes is not reset on a full table (RFC 9293 MUST-37, M4RR-3)": refused while the peer
  answers, reset once it stops; with a 5 s limit, reset while it answers.
- `m1_sim_https_slow_readers`: 48 TLS peers with 32-byte receive windows, each opening a
  connection every 10 s and reading the server's flight slowly; the table reaches 48 of 48
  (checked) and plain clients are served throughout, both ports afterwards. Since the
  test tiers (2026-12-13) it measures 30 s of attack and 90 s after, with 500 plain and 60
  HTTPS clients (linux-gcc: 336 opened, plain ok 144 failed 0 under attack; after, plain
  ok 376 and HTTPS ok 48, none failed; 121 orphans reset); removing the web app's limit
  still fails it (`tools/mutate.py`, on linux-gcc and at ASan's smaller size).
