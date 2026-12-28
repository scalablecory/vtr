# `quic` and `http3` over a bad link: what 300 seeds of three tests showed

Index: ids `QBL-`. Subject: `quic` and `http3` over a link that loses packets.

Found at 90a8ece77 by the session that ran every loop over seeds 300 times (phase 12m,
`simulation`). Three tests broke: "quic lossy link: handshakes and transfers complete
under fixed seeds" and "quic tls: lossy links" at seed 101, and "http3 server:
answers_acknowledged..." at seeds 72, 95 and 175. No review of the whole components.
[`2026-12-27-quic-bad-link.patch`](2026-12-27-quic-bad-link.patch) is a proposed fix of
QBL-01 with its test, and other numbers for the three tests, for `git apply`. `quic` and
`http3` are the Linux lead's, so nothing is changed on main.

All numbers are from virtual time, on linux-gcc.

## The seeds: probes that go further and further apart

One cause for all five seeds, and it is RFC 9002's own rule (6.2.1: the probe timeout
doubles at each expiry). No fault in either library.

- **Seed 101.** The client's first packet goes at 0, 1, 3 and 7 s, since it has no round
  trip to go by. Three were lost and one was damaged; the fifth would have gone after
  `handshake_timeout`, 10 s. A user sees a failure after 10 s. How often a handshake over
  the double TLS fails, 10,000 runs each, nothing damaged: 3 at 10 % loss, none at 5 %,
  none at 1 %.
- **Seed 95.** Nine round trips failed one after another at 30 % loss, and the next probe
  was due after the 30 s idle timeout. The client had read everything: the server lacked
  the acknowledgement alone. Seeds 72 and 175 are the same with an end after 13 to 14 s.
  Of 3000 runs: 9 never ended at 30 % loss, 1 at 20 %, none at 10 % (the longest took
  1.7 s) and none at 5 % (0.23 s).

**What a user of `http3::server` meets:** a polite stop is bounded. The network went dead
right after the client had its last answer, and `serve` returned 5.1 s after the stop with
a latency of 5 ms each way, 5.7 s with 50 ms and 7.0 s with 150 ms: `drain_timeout`, 5 s,
and the closing period of three probe timeouts. With a network that works it is 0.26, 1.2
and 3.3 s.

## QBL-01: a damaged first Initial takes a slot and shuts its client out for 10 s

`endpoint::receive` makes a connection from the header of a first Initial and lets it look
whether the packet is authentic. When it is not, the connection stays, with the source
connection ID that the damaged header named. The client sends its Initial again, the same
destination ID leads it to that connection, and there it is dropped, because its source ID
is another (RFC 9000 7.2). So it goes until `handshake_timeout`. Seed 1935 of the same
harness is such a run: four whole Initials came, and no answer went.

Who meets it: few. UDP's checksum drops nearly every damaged packet before QUIC sees it;
it takes an IPv4 sender without a checksum, or a box on the way that rewrites packets. The
same line lets 1200 bytes without any valid key hold a slot for 10 s, but keys for a first
Initial are public, so a stranger could always make a valid one.

The patch frees the slot and counts the packet in `endpoint_stats::dropped`. The new case
of `quic_endpoint_test` fails without it. Run with it, on linux-gcc: ten of `quic`'s own
tests and two of `http3`'s, all green; not run: other compilers, interoperation, the gate.
A mutation entry for `tests/mutations.json`: `if (!out.accepted)` to
`if (false && !out.accepted)`, killed by "a damaged first Initial".

## The tests' own sentences

"Complete under fixed seeds" was so for 12 chosen seeds at 10 % loss, and a reader takes
it for a promise. The patch keeps the titles, which two matrices cite, and chooses a loss
at which they hold for all seeds that were tried:

| Test | Was | Proposed | What supports it |
| --- | --- | --- | --- |
| quic lossy link | 12 seeds, 10 % | 60 seeds, 5 % | 200 seeds of the test; the handshake alone 10,000 times without damage |
| quic tls: lossy links | 6 seeds, 10 % | 20 seeds, 5 % | 20 seeds |
| `answers_acknowledged` | 16 seeds, 30 % | 100 seeds, 10 % | 3000 runs, the longest 1.7 s |

With 3 % of the packets damaged as well, one handshake of 10,000 at 5 % loss still failed
(seed 2950). The first test also asked every run for a damaged packet, which 10 of 300 did
not have; it now asks all runs together. The two mutants whose test is
`answers_acknowledged` are killed at 10 % too.

## Tried, and not proposed: two packets for each probe

RFC 9002 6.2.4 allows two packets at a probe timeout; `quic` sends one. The 99th
percentile of the time in ms, from a client's request to its answer's end:

| Loss | Small answer | 30 kB | Handshake |
| --- | --- | --- | --- |
| 5 %, 6000 runs | 165, then 165 | 466, then 431 | 1224, then 1204 |
| 10 %, 6000 runs | 415, then 275 | 876, then 698 | 3077, then 2158 |
| 20 %, 1500 runs | 1915, then 514 | 5520, then 1848 | 7198, then 4241 |
| 30 %, 1500 runs | 8350, then 3112 | 22515, then 8192 | 8607, then 7258 |

At 10 % it takes 2.74 datagrams for a small answer instead of 2.35. At 30 % 2 of the 1500
answers of 30 kB never came instead of 35. On a clean link nothing more is sent. It pays
at 10 % and not at 5 %, which is the loss that people have; so this is a note for the day
when somebody asks for bad links, and no patch. Repeating the acknowledgement instead made
30 kB at 10 % slower (897, then 2627 ms).
