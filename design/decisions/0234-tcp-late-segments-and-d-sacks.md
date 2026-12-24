# 0234: A D-SACK for what fast recovery resent shows reordering, and TCP goes on sending while it waits

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13g
- Governs: `libraries/net/tcp/`, `platforms/hyperv-x86_64/tests/`

## Context

A real Hyper-V host now and then delivers a segment after ones sent later
(`platforms/hyperv-x86_64/tests/README.md`, "Why TCP sends segments again there"). RACK
took such segments for lost, resent them and cut the congestion window each time.

RFC 8985 6.2 step 4 widens the reordering window with D-SACKs, but only once reordering
has been seen, and step 3 sees it only in a segment that was never resent. The RFC names
the drawback itself: a window that is too small resends the late segment, and the
resending hides the reordering. With the text alone, a segment later than a quarter of the
least RTT never widens the window.

With reordering seen, step 4 also has RACK wait where duplicate ACKs would have started
recovery ("RACK does not trigger fast recovery based on DupThresh"). RFC 5681's limited
transmit lets two segments out while it waits. Then the pipe runs empty, and one more loss
is repaired only by a timeout.

## Alternatives

- **The RFC's text alone.** In the model below nothing changes for segments that are later
  than the window.
- **A fixed, larger window.** It delays every recovery, on paths that never reorder too.
- **The window and the multiplier without the sending rules (items 4 and 5).** At 5% loss
  the mean was 9% worse than before, in an earlier run of the model whose times cannot be
  compared with those below.
- **Undoing the congestion window's cut when a D-SACK shows it was in vain** (as Linux
  does). It keeps the resending, needs the state before the cut, and is not needed for
  the numbers below. It stays open.

## Decision

- **1. What a D-SACK proves**: when it reports a range that the latest fast recovery
  resent, both copies arrived, so the first was late and not lost. That is reordering
  seen, as in RFC 8985 6.2 step 3, and it widens the window as in step 4: by a quarter of
  the least RTT, once a round trip, to SRTT at most, back to a quarter after 16 recoveries
  without another. Linux counts a D-SACK for a retransmitted segment as reordering too
  (`tcp_sacktag_one`).
- **2. What it does not prove**: nothing follows from a D-SACK for a tail loss probe, for
  what a timeout resent, for an earlier recovery's range, for data that was not resent
  (the network may copy segments), or from the blocks of an old ACK that arrives late. A
  timer sent the first two, and the original may have been on its way in good order.
- **3. Time decides once reordering was seen**: the count of duplicate ACKs or of SACKed
  segments then starts no recovery for a byte whose sending time is known. A byte that the
  transmission log has forgotten is still lost by the count, or nothing would find it.
- **4. While RACK waits, each SACKed byte lets a new byte out** (extended limited
  transmit, after RFC 4653). What is SACKed has left the network, so no more is on its way
  than the congestion window allows.
- **5. Recovery that starts after such a wait** opens the window by all that is SACKed,
  not by the three segments of RFC 5681 3.2 step 3, for the same reason.

## Consequences

- A peer chooses its D-SACKs. The most it gains is a window of SRTT: recovery starts at
  most one SRTT after RACK would have found the loss. The tail loss probe and the
  retransmission timeout do not depend on the window. The sender sends more only for bytes
  the peer SACKs, which a peer can bring about by acknowledging them too.
- `connection` keeps its size: one counter became a byte, and the new state is in padding.
- Without RACK, or without SACK on a connection, nothing changes.
- RFC 6675's pipe estimate would replace items 4 and 5.
- The numbers are a model's. On a real Hyper-V, which reorders seldom, one echo before and
  one after differ by no more than earlier runs did
  (`platforms/hyperv-x86_64/tests/README.md`).

## Evidence

A model (2026-12-23): 2 MiB each run, timestamps on, 1,000 seeds; a share of the segments
comes late or is lost. Mean and worst time in ms:

| Late | Lost | Before | With this decision |
|---|---|---|---|
| 0 | 0 | 365 | 365 |
| 1% | 0 | 2,881; 4,184 | 710; 1,149 |
| 5% | 0 | 5,725; 6,692 | 1,112; 1,544 |
| 0 | 1% | 2,621; 4,158 | 2,510; 3,783 |
| 1% | 1% | 4,051; 5,501 | 2,707; 3,909 |
| 5% | 1% | 6,435; 8,001 | 2,957; 4,456 |
| 0 | 5% | 13,961; 62,500 | 12,614; 59,861 |
| 1% | 5% | 15,150; 62,691 | 13,329; 59,272 |
| 5% | 5% | 16,528; 62,200 | 13,143; 56,427 |

With 1% late and none lost, 13 segments were resent in the mean, and 124 before.

Sources read, nothing copied: RFC 8985 3.3.2 and 6.2, RFC 2883 4, RFC 4653, RFC 5681 3.2,
and Linux 6.18 (`net/ipv4/tcp_recovery.c`; `tcp_dsack_seen` and `tcp_sacktag_one` in
`net/ipv4/tcp_input.c`).
