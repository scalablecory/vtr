# Gap review: testing against other projects' tests, known suites and real peers

Part of the [gap review of 2026-12-11](README.md).

Added at the owner's direction (2026-12-11), after the review's other files: "as part
of the plan there should be a review of tests used by other projects. we can fill in
tests to match the totality of all of them. we can also bring in known good
test/torture suites. we should have things tested against real peers like curl."

Status: findings and a proposal. The project's current use of each suite was checked
with a word search of `PLAN.md`, `plan/`, `design/decisions/`, `tools/`, `tests/`,
`examples/` and `libraries/` (file counts, not a reading of how each is used). What
each external suite covers, and its licence, is from memory and to be verified when
it is taken up.

## Contents

- [What the project uses today](#what-the-project-uses-today)
- [GAP-35: a survey of other projects' tests, per library](#gap-35-a-survey-of-other-projects-tests-per-library)
- [GAP-36: known conformance and torture suites](#gap-36-known-conformance-and-torture-suites)
- [GAP-37: real peers](#gap-37-real-peers)
- [Rules this needs](#rules-this-needs)
- [Order](#order)

## What the project uses today

| Mentioned in the tree | Not mentioned anywhere |
|---|---|
| h2spec, Wycheproof, x509-limbo, curl, OpenSSL, nghttp2 | packetdrill, tlsfuzzer, BoringSSL's BoGo runner, Autobahn, testssl.sh, the QUIC interop runner, JSONTestSuite, the TAHI IPv6 suite |

So the practice exists for HTTP/2, the crypto primitives and certificate paths, and
is absent for TCP, IPv6, the TLS protocol itself, WebSockets and QUIC. There is no
single place that says, per library, which external evidence it has.

## GAP-35: a survey of other projects' tests, per library

- **What.** For each library, read the test suites of the established
  implementations of the same protocol and list the behaviours they test. Compare
  that list with ours and write the missing tests. The owner's aim: match the
  totality of all of them.
- **Why it finds things other reviews do not.** A mature project's tests are its
  bug history: each odd case is there because it once broke. A requirements matrix
  built from an RFC has the rules; their tests have the traps.
- **How.** The product of a survey is a behaviour checklist, kept beside the
  library's compliance matrix: one row per behaviour, the projects that test it, our
  test's name or `untested`. Tests are then written here, from the checklist. The
  "don't copy their code" rule applies to tests as to anything else: the idea of a
  test is free to use, its source is not, and test vectors come in only under their
  licence with the source recorded.
- **Where to look**, as a starting list (from memory):

  | Library | Projects whose tests to survey |
  |---|---|
  | `tcp`, `ip`, `netstack` | Linux's selftests and packetdrill scripts, FreeBSD's TCP test suite, lwIP, smoltcp, gVisor's netstack |
  | `dhcp`, `dhcp6`, `dns`, `mdns` | dnsmasq, Kea, systemd-networkd and systemd-resolved, Avahi, Unbound |
  | `http`, `http2`, HPACK | curl's test suite, nghttp2, h2o, nginx, hyper, Go's `net/http` |
  | `tls`, `x509`, `crypto` | BoringSSL, rustls, OpenSSL, s2n-tls, Go's `crypto/tls` |
  | QUIC, HTTP/3, QPACK (phase 11) | quiche, quinn, ngtcp2 and nghttp3, msquic, quic-go |
  | `ntp` | chrony (with its network simulator), ntpd, ntpd-rs |
  | filesystems | the FAT tests of Linux, FreeBSD and FatFs |
  | `buffer`, `executor`, the I/O contracts | Seastar, Tokio, Boost.Asio, liburing's regression tests for the kernel behaviours the `uring` backend relies on |

- **Size.** M per protocol family for the survey; the tests it produces are sized by
  what it finds.

## GAP-36: known conformance and torture suites

- **What.** Run the suites that exist to break implementations, in CI, each behind a
  decision record (third-party development tools need one).
- **Candidates** (from memory; licences and current state to verify):

  | Area | Suite | What it does | Used here today |
  |---|---|---|---|
  | TCP | packetdrill | scripted packets against a stack, with expected replies and timing; attaches through a TAP device | no |
  | IPv6 | TAHI conformance suite (the IPv6 Ready tests) | conformance of neighbour discovery, address configuration, path MTU, ICMPv6 | no |
  | TLS protocol | tlsfuzzer | malformed and out-of-order handshakes against a server | no |
  | TLS protocol | BoringSSL's BoGo runner | thousands of handshake cases driven through a small shim program; rustls and others run it | no |
  | TLS deployment | testssl.sh | what a server offers and accepts | no |
  | Crypto primitives | Wycheproof | known-answer and edge-case vectors | yes |
  | Certificate paths | x509-limbo | path-building and validation cases | yes |
  | HTTP/1.1 | curl's test suite as a client-side check; an HTTP/1.1 probing suite for request smuggling and malformed input | hostile and odd messages | partly (curl as a peer) |
  | HTTP/2 | h2spec | frame-level conformance | yes |
  | HPACK, QPACK | the shared HPACK test cases; the QPACK interop files | encoder and decoder agreement across implementations | no |
  | QUIC, HTTP/3 | the QUIC interop runner; h3spec | handshake, loss, migration and version cases against every other implementation | no |
  | WebSocket | Autobahn test suite | the reference fuzzing suite for both roles | no |
  | DNS-SD, mDNS | Apple's Bonjour conformance test | probing, announcing, conflict handling | no |
  | JSON (GAP-10) | JSONTestSuite | accept, reject and implementation-defined inputs | no |
  | Compression (GAP-9) | the standard corpora (Canterbury, Silesia) and zlib's own tests | round trips and decoder hardening | no |
  | Bluetooth (GAP-22) | a software Bluetooth stack as a virtual peer; the SIG's qualification tool needs hardware | host-stack behaviour | no |
  | Fuzzing | the public corpora of the projects above | seeds for our own `vtr_fuzz` targets | not checked |

- **How they attach.** Most need only what exists: a TAP device in a namespace
  (`tools/netns`), or a listening port. A few need a shim (BoGo) or a role the
  project does not have yet (a TLS server for tlsfuzzer is phase 10's; a QUIC
  endpoint in a container for the interop runner).
- **Size.** S to M each once the library exists; the shim and the QUIC interop
  image are M.

## GAP-37: real peers

- **What.** Every protocol library is exercised against at least one independent,
  widely deployed implementation in each role it plays, in the namespace lab, as
  part of CI. The owner: "we should have things tested against real peers like
  curl."
- **A matrix, kept as a table in the plan** (rows are libraries, columns are peers
  and roles), so absence is visible. A starting shape:

  | Library | As a server, against | As a client, against |
  |---|---|---|
  | TCP/IP (native stack) | Linux through TAP, with loss, delay and reordering from `netem`; `iperf3` | Linux |
  | DHCPv4, DHCPv6, SLAAC | | dnsmasq, Kea, `radvd` |
  | DNS, mDNS | `dig`, Avahi and systemd-resolved as queriers | dnsmasq, Unbound; Avahi as a responder |
  | HTTP/1.1 | curl, a browser, `wrk`, `ab` | nginx, Apache |
  | HTTP/2 | curl, `nghttp`, `h2load`, a browser | nginx, nghttpd |
  | TLS | `openssl s_client`, curl with several TLS backends, a browser | `openssl s_server`, nginx |
  | QUIC, HTTP/3 | curl, a browser, the interop runner's clients | the interop runner's servers |
  | WebSocket | a browser, Autobahn's client | Autobahn's server |
  | NTP, NTS | chrony, ntpd as clients | chrony, public pool servers in a manual run |

- **What exists.** curl, OpenSSL and nghttp2 appear in tests today; the review did
  not read which roles and libraries they cover. Filling the table from the tests
  is the first step.
- **Browsers** matter for two findings already in this review: the Web Bluetooth
  page of GAP-22, and HTTP/3 discovery (GAP-4). A headless browser in CI is a
  third-party tool to decide on.
- **Size.** S per cell once the lab runs the peer; M for the browser harness.

## Rules this needs

Suggested for `plan/rules.md`. The first goes further than the owner's words, which
asked for the tests, not for a gate:

1. A protocol library is not "implemented" until its behaviour checklist (GAP-35)
   has no `untested` row without a reason, the known suites for its protocol
   (GAP-36) pass or have their failures listed as findings, and each role has a
   real peer (GAP-37).
2. Each external suite or peer has a decision record: what it is, its licence, how
   it is pinned and fetched, and that it is a development tool that never links
   into a library.
3. A failure found by an external suite gets a test of our own that reproduces it
   without the suite, so the regression stays covered when the suite is not run.

## Order

This review places nothing in the plan (the owner, 2026-12-11: "this isn't being put
in the plan, it's just being put in the review. another agent orchestrating larger
development will add it to the plan. you can suggest where you think things
belong"). Suggested homes, in the order I would do them:

| Order | What | Suggested home | Why there |
|---|---|---|---|
| 1 | The three rules above | `plan/rules.md` | they apply to every phase, as the rules there do |
| 2 | The matrix of what is tested against what today (a reading task; no code) | phase 9 (protocol completeness), which is open | it is the baseline every later item is measured against |
| 3 | packetdrill for `tcp`; the surveys (GAP-35) for TCP/IP, DHCP, DNS and HTTP/1.1 | phase 9 | the oldest code, declared since M1 on its own tests and a Linux peer; phase 9 already carries completeness findings |
| 4 | BoGo or tlsfuzzer, `openssl` in both roles, testssl.sh; the TLS and X.509 surveys | phase 10, before M4 is declared | a protocol state machine is where these suites earn the most, and it is being written now |
| 5 | The QUIC interop runner, h3spec, the HPACK and QPACK cases, Autobahn; their surveys | phase 11, with QUIC, HTTP/3 and WebSockets | each lands with its library |
| 6 | JSONTestSuite, the compression corpora, the headless-browser harness | phase 12, with `web` (GAP-9, GAP-10) | the browser is first needed there and by GAP-22 |
| 7 | chrony and ntpd as peers; an NTS peer | phase 13 | with the time work (GAP-1) |
| 8 | The TAHI IPv6 suite; Apple's Bonjour conformance test | phase 9 or 12 | heavier to set up; after the cheaper suites have run |
| 9 | A software Bluetooth peer | with the radio work, if it is taken up | GAP-22 |
