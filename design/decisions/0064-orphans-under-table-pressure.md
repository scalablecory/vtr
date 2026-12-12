# 0064: Orphaned connections that stop acknowledging are reset when the TCP table is full

- Status: proposed (decided by Claude under the owner's 2026-12-12 delegation for the M4
  review's findings; a record Claude writes stays proposed until the owner accepts it)
- Date: 2026-12-12
- Phase: 10
- Amends: decision 0022's "SYN backlog" policy (reclaim, drop while draining, evict)

## Context
The M4 review (`plan/reviews/2026-12-12-m4-web-app-https.md`, M4R-1) found that the native
stack's connection table can be filled by connections the application has already closed.
Every connection the web app closes (a refused TLS connection, a handshake past its
deadline, an idle plain one) is closed gracefully and orphaned in FIN-WAIT-1 until the peer
acknowledges the FIN. A peer that completed the three-way handshake and then stopped
answering (crashed, unplugged, or an attacker that drops its own ACKs) never does: the FIN
is retransmitted `max_retransmissions` (12) times, about five minutes. FIN-WAIT-1 was not
reclaimable, and while any such connection existed a SYN that found the table full was
dropped as "waiting for a draining connection" (decision 0022) instead of evicting; the
ACK of a SYN cookie, which needs a slot from the same allocator, was dropped the same way.
56 such peers on port 443 took port 80 down for about 5.5 minutes in the twin (the TAP and
UEFI compositions share the stack), and a wave every five minutes holds it down for good.
The application's connection budget cannot see these connections: they are no longer its
own.

RFC 9293 does not say what a TCP does when it has no room for a new connection record
(OPEN answers "insufficient resources", 3.10.1), and lets the user end a connection at any
time with ABORT (3.10.5: an RST, the record deleted). It does recommend that a connection
keep retransmitting for at least 100 seconds before it gives up (SHLD-11, R2), which this
project meets with 12 retransmissions and keeps (`rfc9293.md` row 83). The owner's rule
is no RFC deviations.

## Alternatives
- **A. Reset a stuck orphan when the table is full (chosen).** An orphan is a connection
  no application handle refers to (not attached, not in an accept backlog, not
  connecting). It is stuck in FIN-WAIT-1, CLOSING or LAST-ACK once its outstanding data or
  FIN has timed out at least once (`timeouts_in_a_row() > 0`) or a zero window holds it
  (its peer probes are answered but nothing moves). When every slot is taken and no
  TIME-WAIT or FIN-wait connection can be reclaimed, the stack aborts the stuck orphan
  that has timed out most often (the oldest first on a tie): it sends an RST and gives the
  slot to the new connection. This is the ABORT the application could have issued itself,
  done by the stack on its behalf after the application has given the connection up;
  nothing of R2 changes for connections that are not in the way. A stuck orphan is also
  no longer "draining", so it does not turn SYN evictions into drops. As Linux does with
  `tcp_max_orphans` ("too many orphaned sockets": orphans are reset under memory
  pressure).
  Cost: a pass over the table when it is full (it already makes two), 272 bytes of
  code in the stack's allocator (`alloc_conn` grows from 726 to 998 bytes, x86-64, clang
  20 -O2), one 8-byte counter (`tcp_orphans_reset`) in
  `stack_stats`. No field per connection, no timer, no work while the table has room.
  Every build of the native stack has it (it is part of the allocator, not a feature).
- B. Shorten an orphan's retransmission budget (Linux's `tcp_orphan_retries`, 8 by
  default on Linux, which also cuts it to about 100 s). Below 100 seconds this departs from
  SHLD-11; at 100 seconds a wave every 100 seconds still holds the table. Rejected.
- C. Reset rather than close the connections the web app refuses. Fixes one source (the
  refusals) in one application, not a handshake past its deadline, an idle plain
  connection or any other application's closes. Rejected as the fix; the stack's policy
  covers every case.
- D. Reserve table entries per listener (a cap per listener on non-reclaimable entries).
  More state per listener and a second budget to configure beside the application's; with
  A, the entries that are not reclaimable are those the applications hold (their budgets
  bound them) and those waiting in accept backlogs (8 per listener), so a table of the
  applications' budget plus the backlogs keeps each listener's reserve. Not needed.

## Decision
A. `stack::alloc_conn`, on a full table, after TIME-WAIT and FIN-wait reclaim: abort the
most-timed-out stuck orphan (RST, slot reused, `tcp_orphans_reset` counted, `tcp_aborted`
too through the connection's error) before the `evict` and drain checks, so it applies
to SYNs with or without SYN cookies, to the ACK of a cookie and to outgoing connects. The
drain check counts only orphans that are not stuck.

## Consequences
- A peer that stops acknowledging after our FIN holds a slot for one retransmission
  timeout (200 ms to 1 s on a LAN) and then only until the table needs it; an attacker
  who wants the table must keep it full of fresh orphans, a handshake per slot per RTO.
- A legitimate peer whose FIN is lost while the table is full may get an RST instead of
  the retransmission: it has all the data the FIN follows only if nothing was
  outstanding; a lossy path under a full table can cost a peer the tail of a response.
  This is the trade Linux makes too, and the table is full only under overload.
- The web app's TLS builds' table (48: the budget's 32 and two accept backlogs of 8) now
  holds each listener's reserve: entries no application holds are reclaimable or evictable.
- Revisit if a composition needs orphans to finish their retransmissions regardless of
  load (a store-and-forward relay): it would need a larger table or an opt-out.

## Evidence
- `m1_sim_https_vanishing` ("m1-sim https: peers that vanish after the handshake on one
  port do not take the other's connections", 2026-12-12, linux-clang). Before (the
  review's repro on the code before this record): in the three minutes after 56 peers
  vanished on 443, plain ok 0, failed 909, the table 48 of 48 in FIN-WAIT-1, 1,234 SYN
  cookies sent and none accepted; port 80 served nothing until minute 6. After: 443 then
  80, plain ok 1,463 and failed 0, HTTPS ok 55 and failed 0, 75 orphans reset in all.
- `netstack_ipv4_test` "a closed connection whose peer stopped acknowledging is reset for
  a new one on a full table (decision 0064)": with and without SYN cookies; a fresh orphan
  (no timeout yet) still makes a SYN wait. Mutations killed (`tools/mutate.py`): the reset
  removed; every closing connection counted as stalled.
- `m1_test.py --https` on the compositions: 56 peers that stop acknowledging after the
  handshake on 443 (nftables), then port 80 must answer.
