# Standard test suites for vtr's protocols and formats

The conformance, interoperability and torture suites that exist for each protocol and
format vtr implements or plans, what each covers, and which one is the target. Written up
front (the owner, 2026-12-22: "have a background agent do some initial research now into
standard test suites (like h2spec) for the various protocols. i'd like to document them up
front as a target."). It serves `plan/rules.md`'s "External test evidence" (GAP-36: "the
conformance and torture suites for its protocol pass, or each of their failures is listed
as a finding"); the peer matrix of GAP-37 is phase 12c's to write.

- **Observed:** 2026-12-22. Repository facts (licence, last push, last release) from the
  GitHub API (`repos/OWNER/NAME`, its `releases/latest` and its `LICENSE` file), from
  GitLab's and Codeberg's APIs for ISC's DNS-Compliance-Testing, NTPsec and dnsperf, and
  from the project pages named in each row, all read that day. The tree at main
  `dadd9aeaa`, and the tools installed under the machine's ~/.local/opt.
- **Sources:** each row's URL (the project's own repository or site). The tree: the
  `CMakeLists.txt` files of the components named, `tools/ci/scope.py`, and decisions
  0048, 0089 and 0125.
- **Reproduced:** no. Nothing was run, built or installed for this document: a row's
  "wired" status names the ctest test whose script runs the suite, read from the CMake
  file and the script, not from a run.

## How to read the tables

- **Role**: which side of the protocol the suite tests (server, client, both), then how
  it attaches: a TCP or UDP port, TAP or a namespace lab, a shared-object harness, a pcap
  replay, or vectors in files a unit test reads.
- **Maintained**: the year of the last release, or of the last commit where there are no
  releases.
- **Here**: `wired` with the ctest test that runs it; `peer only` when the project is used
  as an implementation to talk to but its suite is not run; `installed` when it sits in
  ~/.local/opt but no test runs it; `not used`. A protocol not yet built is `planned`.
- **Verdict**: adopt (the standard one, a target), consider (useful, not required), or
  skip, each with its reason. Every external suite or peer still needs its decision
  record before it is wired (`plan/rules.md`, "External test evidence" item 2), and a
  failure it finds gets a test of our own (item 3).
- **Gaps** close each section: behaviour no suite covers, where a peer test or our own
  behaviour checklist (GAP-35) must stand in.

A suite that tests a role vtr does not play (an authoritative DNS server's suite, when
`dns` is a stub resolver) is a skip, whatever its standing: it says so.

## 1. Link and network layer

### Ethernet and ARP (IEEE 802.3, RFC 826, RFC 5227)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| IPv6 Ready / UNH-IOL test plans: none for ARP | - | - | - | - | - | No standard conformance suite exists for Ethernet II framing or ARP outside commercial test sets (Ixia IxANVL, Spirent) |
| [Scapy](https://github.com/secdev/scapy) | GPL-2.0 | A packet library, not a suite: any ARP, RFC 5227 probe or malformed frame, sent and sniffed | host, TAP | 2026 | not used | consider: for scripted probes of conflict detection and defence in the namespace lab; GPL-2.0 is fine for a development tool |
| Linux as a peer (`interop_linux_tap`, `hello_web_qemu`) | - | ARP resolution and caching by a real neighbour | both, TAP | - | peer only | the evidence today |

Gaps: RFC 5227 defence timing (a second conflict within DEFEND_INTERVAL), ARP cache
bounds and parking, VLAN-tagged frames dropped. Our own checklist and the simulator
(`vtr/net/testing/sim_network.hpp`) stand in; a Scapy probe set would add an independent
sender.

### IPv4 and ICMP (RFC 791, 792, 1122, 2236, 3376)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [Scapy](https://github.com/secdev/scapy) | GPL-2.0 | Crafted datagrams: options, fragments (overlap, timeouts), ICMP errors and rate limits | host, TAP | 2026 | not used | consider: the reassembly and ICMP-error rows of `rfc791.md` and `rfc1122.md` need an independent sender |
| Linux's IGMP querier (a bridge with multicast_querier) | GPL-2.0 | IGMPv2 and v3 query handling | host, TAP | - | not used | consider: phase 12c already plans it as a check |
| Commercial: IxANVL IPv4, Spirent | proprietary | RFC 791/792/1122 host requirements | host | - | not used | skip: not available to a from-scratch project |

Gaps: no open conformance suite for IPv4 host requirements exists. Linux, FreeBSD and lwIP
unit tests are the surveys GAP-35 needs (phase 12c's surveys item).

### IPv6, ND, SLAAC, MLD and ICMPv6 (RFC 8200, 4861, 4862, 3810, 4443)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [IPv6 Ready Logo Phase-2 test specifications](https://www.ipv6ready.org/) (Core Protocols, Core Conformance 5.0.1, DHCPv6, MLDv2), published with [UNH-IOL](https://www.iol.unh.edu/testing/ip/ipv6/test-plans) | documents, freely published | Every RFC 8200, 4861, 4862, 4443, 8201 (PMTU), 3810 and 8415 test case, host and router, each with its packet sequence and the expected result | host; a test plan, not a program | specifications revised into the 2020s | not used | adopt as the checklist: it is the industry's test plan for IPv6 hosts; the cases become rows and tests of our own. Logo certification itself needs an approved lab (ipv6ready.org FAQ) |
| [TAHI](https://www.ipv6ready.org/contact.html) v6eval with the Self Test scripts (ct) | BSD-style (TAHI Project) | The automated form of the Logo's conformance tests | host, a dedicated link (TAP) | v6eval 3.3.x; tahi.org has lapsed, the tool is distributed by BII on request | not used | consider: the tool runs on FreeBSD with Perl and is unmaintained; its cases are reachable through the specifications above. Phase 12c names it |
| [SI6 Networks' IPv6 Toolkit](https://github.com/fgont/ipv6toolkit) | GPL-3.0 | Attack and probe tools: ND, RA, fragment, extension-header floods | host, TAP | 2024 | not used | consider: torture for the bounded ND cache and reassembly |
| [THC-IPv6](https://github.com/vanhauser-thc/thc-ipv6) | AGPL-3.0 | Attack tools (RA flood, DAD denial, fragment tricks) | host, TAP | 2026 | not used | skip: overlaps the toolkit; AGPL |
| dnsmasq's RAs and Linux as router (`hello_web_qemu`, `hello_web_linux_routed6`, `netstack_ipv6_linked`) | GPL | SLAAC, a default route, stateless DHCPv6 | host, TAP and namespaces | - | peer only | the evidence today; radvd is installed and unused |

Gaps: MLDv2 querier interaction (no MLD querier peer is wired); PMTU discovery (RFC 8201)
is not implemented. The Logo specifications cover both; until wired, the simulator and the
matrices stand in.

### UDP (RFC 768)

No conformance suite exists or is needed beyond the checksum and port cases of the IPv4
and IPv6 suites above. Linux as a peer (`netstack_udp_only`, the DNS, DHCP and NTP peer
tests) is the evidence.

### TCP (RFC 9293, 5681, 6298, 7323, 2018, 3168, 5961, 6528, 8985, 9438)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [packetdrill](https://github.com/google/packetdrill), with Linux's script set (tools/testing/selftests/net/packetdrill, 187 files) and Google's (gtests/net/tcp) | GPL-2.0 | Scripted segment-by-segment tests: handshake, retransmission timing, SACK, timestamps, window scaling, ECN, fast recovery, RACK, zero window, close states | both; packetdrill loads a shared object implementing its `packetdrill_interface` (so_testing.h) to test a user-space stack, or drives a stack over TUN | 2026 | not used | adopt: the standard TCP torture suite. vtr's sans-I/O `tcp` fits the shared-object interface: a shim maps the script's socket calls and packets onto the state machine and passes time in. Scripts assume Linux defaults (initial window, RTO minimum, delayed-ACK timing): each needs a verdict. Phase 12c names it |
| [gVisor packetimpact](https://github.com/google/gvisor) (test/packetimpact) | Apache-2.0 | TCP and UDP behaviour cases against a device under test | both; a test bench and a DUT with a POSIX RPC server | 2026 | not used | consider: needs a POSIX server stub in the DUT; packetdrill covers more |
| Linux's TCP as a peer (`interop_linux_tap`, `interop_linux_tap_netem_1`/`_2`, `interop_uefi`) | - | SACK, timestamps, ECN and window scaling toggled; netem loss, delay, duplication, corruption | both, TAP | - | peer only | the evidence today |

Gaps: congestion-control conformance (CUBIC's RFC 9438 curves) has no suite; packetdrill
checks single events, not curves. RFC 5961 challenge-ACK rate limits and the ISN PRF
(RFC 6528) are our checklist's.

## 2. Local-network services

### DHCPv4 (RFC 2131, 2132, 3396, 3442)

`dhcp` is a client. A server is planned (phase 12c).

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [ISC Forge](https://github.com/isc-projects/forge) | MPL-2.0 | Kea's conformance framework: DHCPv4 and DHCPv6 server behaviour per RFC, with Scapy as the client | server; a port on a lab link | 2026 | not used | skip for the client; adopt for the planned DHCPv4 server: the only maintained open DHCP conformance suite |
| [dhcptest](https://github.com/CyberShadow/dhcptest) | Boost (no SPDX in metadata) | A scriptable client that sends crafted DISCOVERs and prints the offers | server; a port | 2026 | not used | consider for the planned server |
| dnsmasq, BusyBox udhcpd as servers (`hello_web_qemu`, `hello_web_link_local_qemu`, `interop_linux_tap`, `interop_uefi`) | GPL | DISCOVER to ACK, renew (30 s lease), options | client, TAP | - | peer only | the evidence today; Kea and systemd-networkd's server would add peers (12c's survey) |

Gaps: no suite tests a DHCPv4 client. Renew and rebind timing, NAK handling, option
overload (RFC 3396) and classless routes (RFC 3442) rest on our checklist and on a
scripted server (Scapy, or a fault-injecting dnsmasq configuration).

### DHCPv6 (RFC 8415)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| IPv6 Ready DHCPv6 test specification (client section) | documents | Solicit, Request, Renew, Rebind, Information-request, Reconfigure and their retransmission timing, for clients | client; a test plan | revised into the 2020s | not used | adopt as the checklist: the one published test plan for DHCPv6 clients |
| [ISC Forge](https://github.com/isc-projects/forge) | MPL-2.0 | DHCPv6 server behaviour | server | 2026 | not used | skip: `dhcp6` is a client |
| dnsmasq's stateless DHCPv6 (`hello_web_qemu`, `hello_web_qemu_dns6`, `hello_web_qemu_dns6_late`) | GPL | Information-request for DNS | client, TAP | - | peer only | the evidence today; stateful address assignment needs a second peer (Kea) |

Gaps: retransmission timing against a server that answers late or not at all is our own
(the twin).

### DNS stub resolver (RFC 1035; planned EDNS(0) and encrypted transports in section 6)

`dns` is a stub resolver with a cache, for A and AAAA.

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [ISC DNS-Compliance-Testing](https://gitlab.isc.org/isc-projects/DNS-Compliance-Testing) (the tester behind [ednscomp](https://ednscomp.isc.org/)) | MPL-2.0 | EDNS(0) and plain-DNS answers of authoritative servers | authoritative server; UDP and TCP port | 2023 | not used | skip: tests servers, and `dns` is a client |
| [Deckard](https://github.com/CZ-NIC/deckard) | BSD-2-Clause | Scripted scenarios (Unbound's RPL format) against a resolver: answers, truncation, timeouts, cache behaviour | resolver; it plays every upstream | 2026 | not used | consider: the one harness that scripts upstream answers for a resolver. It is written for recursive resolvers; a stub needs scenarios of its own |
| [dnsperf](https://codeberg.org/DNS-OARC/dnsperf), [flamethrower](https://github.com/DNS-OARC/flamethrower) | Apache-2.0 | Load and functional queries over UDP, TCP, DoT and DoH | server | 2026 | not used | skip: performance tools for servers |
| [respdiff](https://github.com/CZ-NIC/respdiff) | GPL-3.0 | Differential answers of resolvers | resolver | 2026 | not used | skip: for recursive resolvers |
| dnsmasq and Linux's resolver as upstreams (`hello_web_qemu_dns4`, `hello_web_qemu_dns6`, `hello_web_linux_routed6`) | GPL | A and AAAA through a real server | client, TAP | - | peer only | the evidence today |

Gaps: no suite tests a stub resolver. Truncation and the TCP fallback, compression-pointer
loops, mismatched IDs and questions (RFC 5452), and cache TTL handling rest on our
checklist (from surveying Unbound's, systemd-resolved's and musl's tests, phase 12c) and
the `dns_message_fuzz` target (`dns_message_fuzz_replay`).

### mDNS and DNS-SD (RFC 6762, 6763)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [Apple Bonjour Conformance Test](https://developer.apple.com/bonjour/) (BCT) | Apple developer terms, binary | Link-local addressing (RFC 3927), mDNS probing, announcing, conflict resolution, shared and unique reply timing, cache flush, goodbye, DNS-SD records; required for HomeKit and AirPrint | responder; a Mac on an isolated link with the device | releases into the 2020s (1.5.x) | not used | adopt: the industry's conformance test for responders. It needs macOS and an isolated link without other mDNS traffic; phase 12c names it |
| [python-zeroconf](https://github.com/python-zeroconf/python-zeroconf) | LGPL-2.1 | An independent querier and responder | both, UDP 5353 | 2026 | not used | consider: a scriptable second peer beside Avahi |
| Avahi (`hello_web_mdns_linux`, `hello_web_mdns_linux_conflict`, `interop_linux_tap`) | LGPL-2.1 | Resolution of vtr.local, a rival responder for conflicts | both, namespaces | 2026 | peer only | the evidence today |

Gaps: known-answer suppression, truncated (TC) multi-packet known-answer lists and
duplicate-question suppression across several queriers; BCT covers some, our checklist the
rest.

### IPv4 link-local addresses (RFC 3927)

Apple's BCT (above) is the only suite that tests it: its link-local part simulates
conflicts and denials of the device's claimed address. Adopt with BCT. Today
`hello_web_link_local_qemu` (no DHCP server, then dnsmasq's offer) and the twin are the
evidence; Scapy could script the conflicts without a Mac.

### NTP and SNTP (RFC 5905, 4330)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| No conformance suite exists | - | - | - | - | - | NTP implementations test themselves (ntpsec's tests/, chrony's test/simulation with clknetsim); none is a suite for another implementation |
| chrony as server and client (`ntp_interop_chrony`, `ntp_full_interop_chrony`, `ntp_full_interop_chrony_server`, `hello_web_linux`, `hello_web_qemu`) | GPL-2.0 | Exchange, KoD, selection | both, namespaces | 2026 | peer only | the evidence today |
| NTPsec (`ntp_interop_ntpsec`) | BSD-2-Clause and others | Exchange with a second server | client, namespace | 2026 | peer only | the evidence today |
| systemd-timesyncd | LGPL-2.1 | An SNTP client against our server | server | 2026 | installed (~/.local/opt/systemd-timesyncd-interop), no test runs it | consider: a third client of `ntp`'s server |
| [ntpd-rs](https://github.com/pendulum-project/ntpd-rs) | Apache-2.0 or MIT | NTP and NTS, client and server | both | active (the repository URL redirects; not pinned) | not used | consider: the NTS peer phase 13 asks for |
| [clknetsim](https://github.com/mlichvar/clknetsim) | GPL-2.0 | A clock and network simulator that runs real daemons by LD_PRELOAD | both, hosted processes | 2026 | not used | skip: it wraps hosted daemons' system calls; the twin's virtual clock does this for vtr |

Gaps: interleaved mode, the full client's clock selection under falsetickers, and leap
seconds rest on the peers and the twin. ntpd (the reference implementation) is not
installed; phase 13 asks for it.

## 3. HTTP

### HTTP/1.1, including request smuggling (RFC 9110, 9112)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [Http11Probe](https://github.com/http-arena/Http11Probe) | MIT | 215 cases scored against RFC 9110 and 9112's MUST/SHOULD/MAY: bare LF, obsolete folding, CL/TE smuggling, chunk-framing tricks, oversized heads, NUL bytes, normalization, cookies; categories selectable | server, TCP port | 2026 | not used | adopt: the one maintained conformance and smuggling suite for HTTP/1.1 servers. .NET (on PATH here) |
| [HTTP Garden](https://github.com/narfindustries/http-garden) | GPL-3.0 | Differential testing: the same bytes through many servers and proxies, finding parse disagreements | server and proxy, Docker | 2026 | not used | consider: for `examples/reverse-proxy` and phase 12f's proxies, where disagreement between hops is the hazard |
| [smuggler](https://github.com/defparam/smuggler) | MIT | CL.TE and TE.CL desync detection by timing | server or proxy chain, TCP port | 2024 | not used | skip: Http11Probe covers its cases deterministically |
| [h2csmuggler](https://github.com/BishopFox/h2csmuggler) | MIT | Smuggling through `Upgrade: h2c` | proxy | 2022 | not used | skip: no h2c upgrade is offered (RFC 9113 3.1 removed it) |
| PortSwigger's [HTTP Request Smuggler](https://github.com/PortSwigger/http-request-smuggler) | Apache-2.0 per its files (no SPDX in metadata) | Desync probes, a Burp Suite extension | server or proxy | 2026 | not used | skip: needs Burp Suite |
| [REDbot](https://github.com/mnot/redbot) | MIT | Lint of a resource's headers: caching, validators, ranges, content negotiation | server, a URL | 2026 | not used | consider: once 12d's caching (RFC 9111) lands |
| [WPT fetch tests](https://github.com/web-platform-tests/wpt) | BSD-3-Clause | Browser fetch semantics | browser, against a WPT server | 2026 | not used | skip: tests browsers, not servers |
| curl, nginx, wrk (`http_interop`, `http_nginx_peer`, `http_pipeline_interop`, `interop_linux_tap`) | MIT, BSD-2 | Real clients and a real server | both, TCP | 2026 | peer only | the evidence today |

Gaps: the client role has no suite (Http11Probe and the smuggling tools test servers): the
pipelined client's response parsing against hostile servers rests on our checklist and
`http_response_fuzz`. Expect: 100-continue and trailers are scored by Http11Probe only in
part.

### URI (RFC 3986)

`uri` implements RFC 3986, not the WHATWG URL standard.

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| RFC 3986 section 5.4's resolution examples | IETF trust | Reference resolution against the base http://a/b/c/d;p?q, normal and abnormal | vectors | 2005 | the base is in `uri_fuzz`'s seeds and the benchmark; not run as a suite | adopt: a test case per example, where the tests lack one (not checked) |
| [WPT URL tests](https://github.com/web-platform-tests/wpt) (url/resources/urltestdata.json) | BSD-3-Clause | WHATWG URL parsing | vectors | 2026 | not used | skip: a different standard, whose leniency RFC 3986 refuses; usable only as fuzz seeds |
| The [W3C URI testing list](https://www.w3.org/wiki/UriTesting) (uriparser's tests, Chris Weber's iri-tests) | various | Parsing and IRI cases | vectors | dated | not used | skip: no maintained cross-implementation corpus exists |

Gaps: percent-encoding normalization and host syntax (IP-literal, IPvFuture) rest on our
checklist.

### HTTP/2 (RFC 9113) and HPACK (RFC 7541)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [h2spec](https://github.com/summerwind/h2spec) 2.6.0 | MIT | 146 cases: every RFC 7540 section's MUSTs (frames, streams, flow control, settings, errors) and HPACK | server, TCP and TLS | release 2020, last commit 2023 | wired: `http2_interop`, `http2_stream_interop`, `https_h2_interop` | adopt (done). Unmaintained, and still written to RFC 7540: RFC 9113's changes (priority signals deprecated, stricter field validation) are our checklist's |
| [hpack-test-case](https://github.com/http2jp/hpack-test-case) | MIT | Recorded encoder outputs of many implementations, as stories to decode and re-encode | vectors | 2019 | wired: `http2_hpack_test` | adopt (done) |
| [h2load](https://github.com/nghttp2/nghttp2) and nghttpd | MIT | Load client and a peer server | both | 2026 | not used (curl's nghttp2 is the client peer) | consider: a client-role peer for the HTTP/2 client |
| curl with nghttp2 (`http2_interop`, `https_h2_interop`) | MIT | A real client | server | 2026 | peer only | the evidence today |

Gaps: the client role has no suite: the HTTP/2 client rests on our checklist and peers
(nghttpd would add one). RFC 9113's revisions and RFC 9218 priorities are not in h2spec.

### QUIC (RFC 9000, 9001, 9002)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [QUIC Interop Runner](https://github.com/quic-interop/quic-interop-runner) | Apache-2.0 | Every pair of implementations through an ns-3 network simulator: handshake, transfer, Retry, resumption, 0-RTT, HTTP/3, multiplexing, version 2, ChaCha20, key update, ECN, amplification limit, handshake and transfer loss, black hole, long RTT, migration, rebinding, IPv6 | both; Docker images, an endpoint script per role | 2026 | not used | adopt: the industry's interop matrix. Needs a Docker image of a vtr endpoint (server and client); Docker is on PATH here. A run takes minutes per case, over the one-minute test rule: each case a ctest test in the last-line tier, a case over a minute dropped by name (section 9) |
| [h3spec](https://github.com/kazu-yamamoto/h3spec) | BSD-3-Clause | Error cases of QUIC transport and HTTP/3: frame and stream errors, transport parameters, flow control, the expected error codes | server, UDP port | v0.1.15, 2026 | not used, not installed | adopt: the h2spec of QUIC. Phase 11 names it |
| aioquic as peer (`quic_interop`, `hello_web_linux`, `hello_web_qemu`) | BSD-3-Clause | hq-interop and h3 both ways, resumption, HelloRetryRequest | both, UDP | 1.9.3 installed; 2026 | peer only | the evidence today |

Gaps: migration and NAT rebinding on the native stack, and recovery under loss with a
real peer, need the runner's simulator. Version negotiation and ECN validation are our
checklist's until then.

### HTTP/3 (RFC 9114) and QPACK (RFC 9204)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [h3spec](https://github.com/kazu-yamamoto/h3spec) | BSD-3-Clause | HTTP/3 frame and stream errors (above) | server | 2026 | not used | adopt (as above) |
| QUIC Interop Runner's http3 case | Apache-2.0 | GETs over HTTP/3 between implementations | both | 2026 | not used | adopt (as above) |
| [qifs](https://github.com/qpackers/qifs) | MIT | QPACK interop files: QIF header lists and several encoders' outputs at several table settings | vectors | 2021 | wired: `qpack_qifs_test` | adopt (done) |
| curl with HTTP/3 | MIT | A real HTTP/3 client | server | 2026 | not used: the machine's curl has none | consider: phase 11 records the gap |

Gaps: the HTTP/3 client role and QPACK's encoder-stream blocking under loss rest on
aioquic and our checklist.

## 4. Security

### TLS 1.3 (RFC 8446, 8449, 7301)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [tlsfuzzer](https://github.com/tlsfuzzer/tlsfuzzer) at 51aad6e | GPL-2.0 (the pinned commit's LICENSE and setup.py; decision 0089 corrected to match) | A script per behaviour: malformed and fragmented records and handshakes, alerts, key update, resumption, downgrade, timing | server, TCP port | no releases; commits 2026 | wired: `https_tlsfuzzer_1` to `_3`, and `_m5` variants; `test-tls13-minerva` deferred to M6 (`tools/ci/scope.py`) | adopt (done for the server) |
| [testssl.sh](https://github.com/testssl/testssl.sh) 3.2.5 | GPL-2.0 | Protocols, suites, groups, certificate, known vulnerabilities | server, TCP port | 3.2.5, 2026 | wired: `https_testssl_1`, `https_testssl_2`, `https_testssl_2_m5`; part 2's `-U` deferred to M6 | adopt (done) |
| [TLS-Anvil](https://github.com/tls-attacker/TLS-Anvil) | no licence file at the root; check before use | About 400 test templates from RFC 8446's and 5246's MUSTs, combinatorially parameterized; both roles (a client is triggered per test) | both; Java or Docker, TCP | 1.7.1, 2026 | not used | adopt for the client role: the only maintained suite that tests a TLS client (tlsfuzzer and testssl.sh test servers). Its full run takes hours; each test class a ctest test at the lowest strength that runs every template once, in the last-line tier (section 9) |
| [BoGo](https://github.com/google/boringssl) (ssl/test/runner) | ISC and Apache-2.0 | The largest TLS suite, both roles, through a shim speaking its flags | both; a shim binary, Go | 2026 | not used; its TLS 1.3 tests surveyed (`research/protocols/compliance/surveys/rfc8446.md`) | consider: decision 0089 records why not (a shim of several hundred flags; most tests are TLS 1.2, DTLS or BoringSSL extensions); rustls runs it, so it is reachable |
| [TLS-Attacker](https://github.com/tls-attacker/TLS-Attacker) | Apache-2.0 | The framework under TLS-Anvil: custom message flows | both | 2026 | not used | skip: use TLS-Anvil |
| [badssl.com](https://github.com/chromium/badssl.com) | Apache-2.0 | Servers with bad certificates and configurations | client, online | 2026 | not used | skip: online; x509-limbo covers its certificate cases offline |
| OpenSSL s_server and s_client, curl (`tls_interop`, `https_interop`) | Apache-2.0 | Real peers in both roles | both | 3.0.13 here | peer only | the evidence today |

Gaps: the client role has only peers until TLS-Anvil runs. Timing side channels beyond
tlsfuzzer's Minerva script (deferred to M6) have no suite.

### X.509 and PKIX path validation (RFC 5280, 6125)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [x509-limbo](https://github.com/C2SP/x509-limbo) | Apache-2.0 | Path validation and name matching cases, including BetterTLS's and the Web PKI's, each with an expected result | vectors | 2026 | wired: `x509_limbo_test` (535 cases kept, `libraries/security/x509/tests/README.md`) | adopt (done) |
| [BetterTLS](https://github.com/Netflix/bettertls) | Apache-2.0 | Name constraints, and path building with many intermediates | client | 2026 | wired through limbo: one case in 32 of its name-constraint suite | adopt (done, sampled) |
| Frankencerts ([sumanj/frankencert](https://github.com/sumanj/frankencert)) | no licence file | Certificates mutated from real ones, run differentially between implementations | client, a differential harness | 2023 | not used | consider: the method, differentially against OpenSSL in `x509-crypto`'s cross-check, rather than the tool |
| [ZLint](https://github.com/zmap/zlint) | Apache-2.0 | Lint of issued certificates against RFC 5280 and the CA/B Forum | certificates | 2026 | not used | consider: for certificates vtr issues (the self-signed one, phase 12b's ACME requests) |

Gaps: revocation (CRL, OCSP) is not implemented; limbo's 22 revocation cases are skipped
for that reason.

### Crypto primitives

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [Wycheproof](https://github.com/C2SP/wycheproof) | Apache-2.0 | Known-attack vectors: AEAD, ECDH, ECDSA, Ed25519, X25519, RSA PKCS#1 and PSS, HMAC, HKDF | vectors | 2026 | wired: `crypto_hash_test`, `crypto_aead_test`, `crypto_aes_gcm_test`, `crypto_x25519_test`, `crypto_ecdsa_test_1` to `_6`, `crypto_ed25519_test`, `crypto_rsa_test_1` to `_4` (`libraries/security/crypto/tests/README.md`) | adopt (done) |
| NIST CAVP response files | public domain | Known answers: SHA-2, HMAC, AES, GCM, HMAC_DRBG | vectors | frozen (CAVP gave way to ACVP) | wired: `crypto_hash_test`, `crypto_aes_gcm_test`, `crypto_drbg_test` | adopt (done) |
| NIST [ACVP](https://github.com/usnistgov/ACVP-Server) | public domain | The live successor of CAVP, for module validation | an ACVP client against NIST's server | 2026 | not used | skip: needed only for a FIPS 140 validation; its JSON vector sets could replace CAVP files later |
| [Cryptofuzz](https://github.com/MozillaSecurity/cryptofuzz) | GPL-3.0 | Differential fuzzing of primitives across libraries | a module harness | 2026 | not used | consider: differential against OpenSSL, as `x509-crypto` already does for signatures |

Gaps: constant-time behaviour has no vector suite; our own `crypto_ct_test` and
`crypto_ct_planted` stand in.

## 5. Formats, storage and media

### JSON (RFC 8259) and JSON Pointer (RFC 6901)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [JSONTestSuite](https://github.com/nst/JSONTestSuite) | MIT | The y_ (must accept), n_ (must refuse) and i_ (implementation-defined) parsing cases | vectors | 2024 | wired: `json_conformance_test`, `json_number_test` | adopt (done) |
| RFC 6901 section 5's examples | IETF trust | Pointer evaluation | vectors | - | our tests | adopt (done) |

Gaps: none beyond our checklist (number round trips, depth limits).

### Compression (planned: phase 12d's `compress`)

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| [Silesia corpus](https://sun.aei.polsl.pl/~sdeor/index.php?page=silesia) | free for research and testing | 12 files, 202 MB, of mixed kinds | files | 2003, frozen | planned | adopt: phase 12d names it |
| [Canterbury corpus](https://corpus.canterbury.ac.nz/) | free | The small and large sets | files | frozen (the site answered 503 on 2026-12-22) | planned | adopt: phase 12d names it |
| zlib's and [zlib-ng](https://github.com/zlib-ng/zlib-ng)'s test sets | Zlib | Edge-case streams: stored blocks, maximum distances, invalid codes | files and differential | 2026 | planned | consider: the invalid-stream cases inflate needs |

### WAV (RIFF), FAT, exFAT, GPT and MBR

No conformance suite exists for any of these formats.

| Suite | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|
| fsck.fat ([dosfstools](https://github.com/dosfstools/dosfstools)) | GPL-3.0 | A checker of FAT12, 16 and 32 volumes | an image file | 2024 | not used | adopt as the oracle: check every image `fat` writes in its tests |
| fsck.exfat ([exfatprogs](https://github.com/exfatprogs/exfatprogs)) | GPL-2.0 | A checker of exFAT volumes | an image file | 2026 | not used | adopt as the oracle, as above |
| sgdisk --verify, fdisk | GPL | GPT and MBR consistency | an image file | - | not used | consider |
| Linux's fstests (xfstests) | GPL-2.0 | Generic filesystem behaviour through a kernel driver | a mounted filesystem | - | not used | skip: tests a kernel's driver, not a library |

Gaps: power-loss and torn-write behaviour (phase 12e's survey covers it for the store).

### Problem details (RFC 9457), WebSocket and the rest of the web layer

RFC 9457 has no suite. WebSocket is planned (section 6).

## 6. Planned protocols

| Protocol (phase) | Suite or peer | License | Covers | Role, attach | Maintained | Here | Verdict |
|---|---|---|---|---|---|---|---|
| EDNS(0), RFC 6891 (11d, M7) | ISC DNS-Compliance-Testing | MPL-2.0 | Server answers to EDNS probes | server | 2023 | planned | skip: tests servers |
| DNS over TLS, RFC 7858 (11d, M7) | Unbound, Stubby/getdns, dnsdist as upstreams | BSD-3, BSD-3, GPL-2.0 | Real DoT servers and a DoT stub to survey | client | 2026 | planned | adopt Unbound as the upstream peer; no suite tests a DoT client |
| DNS over HTTPS, RFC 8484 (11d, M7) | Unbound, dnsdist; flamethrower and dnsperf for server load | as above; Apache-2.0 | DoH over HTTP/2 | client | 2026 | planned | adopt Unbound as the peer; h2spec's coverage of the HTTP/2 client is none |
| DNS over QUIC, RFC 9250 (11d, M7) | Unbound (DoQ in its recent releases; not checked), AdGuard dnsproxy | BSD-3, Apache-2.0 | DoQ servers | client | 2026 | planned | adopt Unbound as the peer |
| WebSocket, RFC 6455, 7692, 8441, 9220 (11e, M18) | [Autobahn testsuite](https://github.com/crossbario/autobahn-testsuite) | Apache-2.0 | About 500 cases: framing, fragmentation, UTF-8, close handshake, limits, permessage-deflate | both, TCP | v25.10.1, 2026 | planned | adopt: the standard one; phase 11e names it |
| NTS, RFC 8915 (13) | ntpd-rs, chrony 4.x as NTS peers | Apache-2.0 or MIT, GPL-2.0 | NTS-KE and authenticated NTP | both | 2026 | planned | adopt both as peers; no suite exists |
| PTP, IEEE 1588 (13) | [linuxptp](https://github.com/richardcochran/linuxptp), statime | GPL-2.0, Apache-2.0 | ptp4l as a grandmaster and a client | both, UDP and Ethernet | 2026 | planned | adopt linuxptp as the peer; open conformance suites do not exist (UNH-IOL's are commercial) |
| ACME, RFC 8555 (12b) | [Pebble](https://github.com/letsencrypt/pebble) | MPL-2.0 | A test ACME server with injected nonce errors and random authorizations | client | 2026 | planned | adopt: phase 12b names it |
| Syslog RFC 5424, TFTP RFC 1350 (12b) | rsyslog, tftp-hpa as peers | GPL-3.0, BSD | - | both | - | planned | no suite exists |
| SOCKS5, RFC 1928 (12f) | curl, OpenSSH -D, dante | MIT, BSD, BSD | - | both | - | planned | phase 12f names them; no suite exists |
| MQTT 5 (13c) | [Eclipse Paho MQTT testing](https://github.com/eclipse-paho/paho.mqtt.testing) | EPL-1.0 and EDL-1.0 (its epl-v10 and edl-v10 files) | A test broker and client conformance scripts for 3.1.1 and 5.0 | client | 2026 | planned | adopt: the Eclipse project's own conformance tests |
| CoAP, RFC 7252 (13c, through Thread) | ETSI CoAP plugtest descriptions | documents | Interop test descriptions | both | dated | planned | consider: as a checklist |
| Bluetooth LE host (13c) | Bluetooth SIG PTS through [auto-pts](https://github.com/auto-pts/auto-pts); BlueZ over vhci as the peer | proprietary PTS (SIG membership, Windows, a dongle); GPL-2.0 | GAP, L2CAP, ATT, GATT, SMP qualification cases | both | 2026 | planned | consider: PTS is the qualification standard but needs membership and hardware; BlueZ is the peer phase 13c names |
| Thread (13c) | OpenThread's certification scripts (tests/scripts/thread-cert) | BSD-3-Clause | Thread certification test cases in simulation | both | 2026 | planned | adopt with the OpenThread simulation phase 13c names |
| Matter (13c) | [connectedhomeip](https://github.com/project-chip/connectedhomeip)'s chip-tool and Python certification tests (src/python_testing), the CSA Test Harness | Apache-2.0 | Commissioning, clusters, the certification test plan | device, IP | 2026 | planned | adopt: the CSA's own certification scripts |
| WPA2 and WPA3 (13k) | hostapd's mac80211_hwsim test suite (tests/hwsim) | BSD-3-Clause | 4-way handshake, SAE, the hostapd and wpa_supplicant cases | both | 2.11 installed | planned | consider: the supplicant is the host's on the target firmware; the suite tests hostapd and wpa_supplicant |

## 7. Drivers, firmware interfaces and platforms

| Interface | Suite | License | Role, attach | Maintained | Verdict |
|---|---|---|---|---|---|
| Virtio 1.2 (net, block, console, entropy) | none: OASIS publishes no conformance suite; the specification's conformance clauses are the checklist (`virtio-1.2.md` matrix) | - | driver | - | QEMU's devices and `hal/virtio/tests/sim_device.hpp` stand in; kvm-unit-tests tests the hypervisor, skip |
| USB host, xHCI | USB-IF USB3CV and xHCI compliance | proprietary (Windows, hardware) | host controller driver | - | skip until phase 15's hardware; QEMU's qemu-xhci and `vtr/usb/testing/sim_host.hpp` stand in |
| USB device, DWC2 gadget | Linux's usbtest with the gadget zero function (testusb) | GPL-2.0 | device; a Linux host over USB/IP or dummy_hcd | - | consider for the gadget mode phase 12c plans |
| RNDIS (`ms-rndis.md`) | none | - | device | - | Linux's rndis_host and Windows as peers |
| NVMe | UNH-IOL NVMe conformance | commercial | driver | - | skip; QEMU's nvme device stands in |
| PCI, PCIe | PCI-SIG PCIe CV | membership | driver | - | skip |
| ACPI | ACPICA's ASLTS; [FWTS](https://github.com/fwts/fwts) | BSD-3 or GPL-2.0; GPL-2.0 | an AML interpreter; firmware | 2026 | skip: `acpi` reads tables and interprets no AML, and FWTS tests firmware |
| UEFI | [edk2-test](https://github.com/tianocore/edk2-test) (the SCT) | BSD-2-Clause | firmware | 2026 | skip: tests firmware, not an application |
| Devicetree | dtc's test trees, [dt-schema](https://github.com/devicetree-org/dt-schema) | GPL-2.0 or BSD-2; BSD-2-Clause | a parser; bindings | 2026 | consider: dtc's malformed trees as fuzz seeds for `devicetree` |
| e1000, SDHCI, SD, I2C, SPI, PWM, I2S, GPIO, Hyper-V VMBus | none open | - | - | - | register models and QEMU's devices stand in |

## 8. Fuzzing corpora worth seeding from

Seeds come in under their licence with the source recorded (`plan/rules.md`, "External
test evidence" item 4).

- HTTP/1.1: Http11Probe's request cases and HTTP Garden's seeds, for `http_parser_fuzz`.
- HTTP/2 and HPACK: hpack-test-case's stories (already the test corpus).
- QPACK: qifs's encoded files (already the test corpus).
- TLS: tlsfuzzer's recorded ClientHellos; BoringSSL's fuzz corpora (fuzz/, Apache-2.0).
- X.509: x509-limbo's certificates; BoringSSL's and Go's crypto/x509 test certificates.
- DNS: Unbound's and Knot's fuzz corpora (BSD); OSS-Fuzz's public corpora for dnsmasq.
- JSON: JSONTestSuite's files (already the test corpus).
- URI: WPT's urltestdata.json inputs, for crash resistance only.
- Devicetree: dtc's tests/ trees.

## 9. What this implies

The adopt list, in the order to adopt them (the hello-web protocols first, then the rest),
with the wiring each needs. It is a proposal, not scope: only what a phase of M5 already
lists (h3spec, the QUIC interop runner in phase 11) is M5's; the owner decides the rest. A
long suite runs inside the three tiers: each of its cases is a ctest test under a minute,
unchanged from the suite (a case over a minute is dropped by name and listed), in the
last-line tier within its budget, each failure a finding; no scheduled job outside the
tiers (decided by Claude under the owner's 2026-12-22 delegation). Done already: h2spec,
hpack-test-case, qifs, tlsfuzzer, testssl.sh, x509-limbo (with BetterTLS sampled),
Wycheproof, CAVP and JSONTestSuite.

1. **h3spec** (QUIC and HTTP/3 server error cases): a release binary, pinned by digest,
   run against `quic_hq` and hello-web's HTTP/3 port by a script shaped like
   `libraries/net/http2/tests/interop_test.py`; each failure a finding. Small.
2. **Http11Probe** (HTTP/1.1 and smuggling, server): a .NET program pinned to a commit,
   pointed at `http_hello` and hello-web; its Warn results judged once. Small.
3. **packetdrill** (TCP): a shim implementing its shared-object interface over `tcp` and
   `netstack`, then the Linux and Google scripts, each passing or listed with its reason
   (Linux defaults differ). Medium.
4. **IPv6 Ready Core, MLDv2 and DHCPv6 client test specifications**: a reading task that
   turns each host case into a matrix row and, where missing, a twin or lab test. Medium,
   no tool.
5. **QUIC Interop Runner** (QUIC, HTTP/3, both roles): a Docker image of a vtr endpoint
   and its run_endpoint script, each case a ctest test (above). Medium to large. M5.
6. **TLS-Anvil** (the TLS client): a trigger script that makes the client connect per
   test, each test class a ctest test at the lowest strength that runs every template
   once. Medium to large. Phase 11d (M7), where the TLS client ships.
7. **Apple's Bonjour Conformance Test** (mDNS, DNS-SD, link-local): a Mac on an isolated
   link with an image on hardware or a bridged QEMU. Large; it needs a Mac.

DHCPv4 client, the DNS stub resolver and NTP have no suite: their evidence is peers (all
wired) and the GAP-35 checklists. After M5: Autobahn (11e), Forge for the DHCPv4 server
(12c), the compression corpora (12d), fsck.fat and fsck.exfat as oracles, Unbound as the
encrypted-DNS peer (11d), and the radio and IoT suites (13c).

Plan items: phase 11's, 11e's, 12c's, 12d's and 13's external-evidence items, and new
ones in phases 11d and 13c, cite this document.
