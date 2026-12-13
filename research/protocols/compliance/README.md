# Compliance matrices

Requirement-level compliance for the specifications M1 implements, every row of the
[standards register](../standards.md) (M1b item 2,
[plan/milestones.md](../../../plan/milestones.md#m1b-definition)). One file per
specification. Each row is one requirement of the subset we implement: its section, its
level, what it asks (paraphrased, not quoted at length), our status, where the code is and
which test covers it.

Read a matrix through `tools/compliance/compliance.py show SPEC [PATTERN]` (one line per
row) rather than whole; `compliance.py summary` counts the statuses and `compliance.py
check` audits the claims.

Status values: the first word of the status cell is one of the words in
`compliance.py`'s `VOCABULARY`, and `check` reports any other. `met` is the word
`plan/rules.md` ("What implemented means") calls `implemented`.

- **met** (or **implemented**): implemented as required, with the test named. **met
  (stricter)**: we do more than required or refuse what we may accept; still compliant.
- **partial**: part of the requirement is met; the gap follows the colon.
- **untested**: implemented, but no test fails without it.
- **not done**: inside the implemented subset and not yet implemented; the row says
  what happens instead.
- **unmet** (`unmet SHOULD`): a SHOULD we deliberately do not follow; the reason is
  recorded in the row and in [decision 0022](../../../design/decisions/0022-m1b-scope.md).
- **deviation**: a requirement deliberately not followed, with the decision that records
  why.
- **deferred**: deferred by the owner, with the date. **not offered**: an optional
  feature we do not offer (a capability boundary); the row says why.
- **n/a**: outside the implemented subset (a role we do not play, an option we do not
  send, a feature deferred by decision 0022). The reason is given.

No MUST of the implemented subset may be unmet; a row that would be is a bug to fix, or
a deviation recorded in a decision with its reason.

Requirement sources: for RFCs written with BCP 14 keywords, every sentence containing
MUST, MUST NOT, SHALL, REQUIRED, SHOULD, SHOULD NOT or RECOMMENDED in the sections that
apply. For RFC 1122 and RFC 9293, their own requirement summary tables. For the older
specifications without keywords (RFC 768, 791, 792, 826, 1035, 1112), the behaviour they
define, as RFC 1122 restates and amends it.

Code references are `library: file` (and function where it helps); tests are ctest names
with the test case where useful. Dated 2026-12-07 unless a row says otherwise.

| Specification | File |
|---|---|
| IEEE 802.3 Ethernet II framing | [ieee802.3.md](ieee802.3.md) |
| RFC 768 UDP | [rfc768.md](rfc768.md) |
| RFC 791 IPv4 | [rfc791.md](rfc791.md) |
| RFC 792 ICMP | [rfc792.md](rfc792.md) |
| RFC 826 ARP | [rfc826.md](rfc826.md) |
| RFC 1112, RFC 2236 host multicast and IGMPv2 | [rfc2236.md](rfc2236.md) |
| RFC 1035 DNS message format | [rfc1035.md](rfc1035.md) |
| RFC 1122 host requirements (link, IP, UDP) | [rfc1122.md](rfc1122.md) |
| RFC 2018 TCP selective acknowledgment, with RFC 6675's loss recovery | [rfc2018.md](rfc2018.md) |
| RFC 2131 DHCP (client) | [rfc2131.md](rfc2131.md) |
| RFC 2132 DHCP options | [rfc2132.md](rfc2132.md) |
| RFC 3168 explicit congestion notification (TCP) | [rfc3168.md](rfc3168.md) |
| RFC 3396 long DHCP options | [rfc3396.md](rfc3396.md) |
| RFC 3442 DHCP classless static routes | [rfc3442.md](rfc3442.md) |
| RFC 3810 MLDv2 (host) | [rfc3810.md](rfc3810.md) |
| RFC 4330 Simple Network Time Protocol version 4 | [rfc4330.md](rfc4330.md) |
| RFC 4443 ICMPv6 | [rfc4443.md](rfc4443.md) |
| RFC 4861 IPv6 neighbor discovery (host) | [rfc4861.md](rfc4861.md) |
| RFC 4862 IPv6 stateless address autoconfiguration | [rfc4862.md](rfc4862.md) |
| RFC 5227 IPv4 address conflict detection | [rfc5227.md](rfc5227.md) |
| RFC 5280 X.509 certificates and certification path validation | [rfc5280.md](rfc5280.md) |
| RFC 5681 TCP congestion control | [rfc5681.md](rfc5681.md) |
| RFC 5905 Network Time Protocol version 4 (client, unicast) | [rfc5905.md](rfc5905.md) |
| RFC 5961 blind in-window attacks | [rfc5961.md](rfc5961.md) |
| RFC 6056 port randomization | [rfc6056.md](rfc6056.md) |
| RFC 6298 retransmission timer | [rfc6298.md](rfc6298.md) |
| RFC 6528 initial sequence numbers | [rfc6528.md](rfc6528.md) |
| RFC 6582 NewReno | [rfc6582.md](rfc6582.md) |
| RFC 6762 Multicast DNS (responder) | [rfc6762.md](rfc6762.md) |
| RFC 6763 DNS-Based Service Discovery (advertiser) | [rfc6763.md](rfc6763.md) |
| RFC 7301 TLS application-layer protocol negotiation | [rfc7301.md](rfc7301.md) |
| RFC 7323 window scaling, timestamps and PAWS | [rfc7323.md](rfc7323.md) |
| RFC 7541 HPACK | [rfc7541.md](rfc7541.md) |
| RFC 8200 IPv6, with fragmentation, RFC 8201 path MTU and the header-chain RFCs | [rfc8200.md](rfc8200.md) |
| RFC 8415 DHCPv6 (client) | [rfc8415.md](rfc8415.md) |
| RFC 8446 TLS 1.3 (client and server) | [rfc8446.md](rfc8446.md) |
| RFC 8449 Record Size Limit for TLS | [rfc8449.md](rfc8449.md) |
| RFC 8985 RACK-TLP loss detection | [rfc8985.md](rfc8985.md) |
| RFC 9000 QUIC transport | [rfc9000.md](rfc9000.md) |
| RFC 9001 QUIC's use of TLS | [rfc9001.md](rfc9001.md) |
| RFC 9002 QUIC loss detection and congestion control | [rfc9002.md](rfc9002.md) |
| RFC 9110 HTTP semantics (origin server) | [rfc9110.md](rfc9110.md) |
| RFC 9112 HTTP/1.1 (server) | [rfc9112.md](rfc9112.md) |
| RFC 9113 HTTP/2 | [rfc9113.md](rfc9113.md) |
| RFC 9293 TCP | [rfc9293.md](rfc9293.md) |
| RFC 9438 CUBIC congestion control | [rfc9438.md](rfc9438.md) |
| RFC 9769 NTP interleaved modes (client and server) | [rfc9769.md](rfc9769.md) |
| RIFF/WAVE uncompressed audio profile | [riff-wave.md](riff-wave.md) |
| VIRTIO 1.2 driver (PCI, split virtqueues, network device) | [virtio-1.2.md](virtio-1.2.md) |

## What building the matrices found

Building the first matrices found and fixed, on 2026-12-07: the RTO after a SYN timeout (RFC 6298 5.7); cwnd growing on the ACK of a
SYN-ACK and a multi-segment window after a lost SYN (RFC 5681 3.1); limited transmit and
restart after idle (RFC 5681 3.2, 4.1, SHOULDs); NewReno's `recover` after a timeout
(RFC 6582); a fixed challenge ACK budget (RFC 5961 7, SHOULD); a 200 ms delayed ACK
that let a vtr peer's 200 ms RTO fire before the ACK left; SYNs given up after about 2
minutes, not 3 (RFC 9293 MUST-23); no negative advice to IP after repeated timeouts
(MUST-20); URG ignored with a zero window (MUST-66); TCP connects to broadcast and
multicast addresses accepted (MUST-46); a fixed TTL and no Diffserv setting (RFC 1122
3.2.1.7, RFC 9293 MUST-48); a fixed neighbor cache timeout (RFC 1122 2.3.2.1, SHOULD);
IGMP messages without the Router Alert option (RFC 2236 2); one ARP probe and a 1 s
conflict window instead of three probes and ANNOUNCE_WAIT, no rate limit after repeated
conflicts, one announcement instead of two, and a lost address kept in use (RFC 5227
2.1.1, 2.3, 2.4); a DHCPREQUEST with a recomputed 'secs', the BROADCAST bit set although
the stack takes unicast unconfigured, server T1 and T2 taken out of order and without
fuzz (RFC 2131 3.1, 4.1, 4.4.5); an empty host name sent as a zero-length option
(RFC 2132 3.14); mDNS messages with a nonzero RCODE processed, responses from ports other
than 5353 and conflicts from before the first probe acted on, unicast messages from off
the subnet answered, our record with a low TTL from another host not re-announced,
truncated known-answer lists and multi-question queries answered at once, and a goodbye
sent on an address change (RFC 6762 18.11, 6, 8.1, 5.5, 11, 6.6, 7.2, 6.3, 8.4); and, in
HTTP, 431 for an overlong request target (414), Host values unchecked, absolute-form
targets not overriding Host, 400 for unknown codings before a final chunked (501),
CONNECT without a port accepted, Content-Length or chunked framing on 1xx, 204 and 304
responses with their content sent, content in 205, and every method answered with 200 by
the M1 app (RFC 9112 3, 3.2, 6.1; RFC 9110 9.3.6, 8.6, 15.3.6, 15.4.5, 9.1); and
listening ports handed out as ephemeral ports (RFC 6056 2.2); frames from a group source
address processed (IEEE 802.3 3.2.4); and, in the VirtIO driver, a 16-bit configuration
field read as two bytes, the MAC read without the configuration generation, MSI-X vectors
written unchecked, a configured queue size used even when not a power of two, and whole
structures mapped (VIRTIO 1.2 4.1.3.1, 2.5.1, 4.1.5.1.2.2, 4.1.4.3.2, 4.1.4.1).
