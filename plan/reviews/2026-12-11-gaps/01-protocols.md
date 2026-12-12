# Gap review: protocols and device operation

Part of the [gap review of 2026-12-11](README.md).

## Excluded: already decided

Not gaps; listed so they are not proposed again.

| Feature | Where decided |
|---|---|
| TCP Fast Open | owner, 2026-12-11 (`tcp` README) |
| Meshtastic | owner, 2026-12-11: deemed unfriendly to interoperability (GAP-24) |
| TLS 0-RTT, client certificates, TLS 1.2, compression | decision 0045 |
| Certificate revocation (CRL, OCSP), policies | decision 0046 |
| HTTP/2 server push, `Upgrade: h2c` | `http2` README (RFC 9113) |
| Forwarding, raw sockets | `ip`, `netstack` READMEs (a host stack) |
| Resolver TCP fallback (RFC 7766) | already carried into phase 10 |
| ICMPv6 echo request API, IPv6 flow labels | already carried into phase 10 |
| WebSockets, WebTransport, BBR | phase 11 (see GAP-3 for their prerequisites) |
| `nvme`, `exfat`, `web`, crash dumps, watchdogs | phase 12 |
| virtio-rng, USB, SD, SPI NOR, Wi-Fi supplicant | phases 13b and 15 |

## A. Promised elsewhere, with no item

### GAP-1: NTS (RFC 8915) for NTP

- **Evidence.** `libraries/net/ntp/README.md`, "Not supported": "Full NTP (phase 13):
  ... NTS and MACs". `plan/phase-13-precision-time.md` has no line with NTS, 8915 or
  authentication.
- **Why it fits.** Phase 13 aims to converge "as well as chrony or better" from several
  sources; over the internet, unauthenticated time is the weakest part of that. NTS-KE
  is TLS 1.3, which phase 10 delivers.
- **What it needs that is also unplanned.** TLS exporters (RFC 8446 7.5, RFC 5705
  interface) in `tls`; AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`. Neither appears in
  phase 10 or decision 0045. Both are cheap to add while those libraries are open and
  costly to retrofit after their reviews.
- **Proposal.** An NTS item in phase 13 (client first, server after); the exporter and
  AES-SIV as phase 10 items now. Size: M, plus S in each of `tls` and `crypto`.

### GAP-2: PTP (IEEE 1588-2019, and the gPTP profile 802.1AS)

- **Evidence.** `plan/phase-13b-emulated-devices.md` line 189: Cadence GEM "PTP
  timestamping is a refinement"; `plan/phase-15-hardware.md` line 103: "Cadence GEM
  behind RP1, with PTP timestamps for phase 13". Phase 13 has no PTP item. The
  `ntp-math` branch's index row names "a GPSDO, NTP and PTP" as its consumers.
- **Why it fits.** The servo, estimation and stability libraries already exist; PPS and
  GNSS are planned. PTP is the remaining standard source, and the only one that uses
  the hardware timestamps the drivers are being asked to expose.
- **Proposal.** A `ptp` item in phase 13: ordinary clock (slave first), the default
  and gPTP profiles, over UDP and over Ethernet (ethertype 0x88F7), with software
  timestamps on QEMU and the simulated twin, hardware timestamps in phase 15. The stack's
  existing multicast membership is enough for it. Size: M to L.

### GAP-3: what WebSockets need underneath

- **Evidence.** Phase 11 line 39 plans WebSockets. `http` README: no "tunnel after
  `CONNECT` or `101`" in the client. `http2` README: no "Extended CONNECT (RFC 8441)".
- **Gap.** RFC 6455 runs over an HTTP/1.1 Upgrade; over HTTP/2 it runs over RFC 8441,
  over HTTP/3 over RFC 9220. None of the three carriers is an item. Its usual
  extension, permessage-deflate (RFC 7692), needs GAP-9.
- **Proposal.** Sub-items under the phase 11 WebSockets line: the `101` and CONNECT
  tunnel in the HTTP/1.1 server and client, extended CONNECT in `http2`, and later in
  HTTP/3. Size: S each; the WebSocket framing itself is S to M.

### GAP-4: discovering HTTP/3 (Alt-Svc and SVCB/HTTPS records)

- **Evidence.** Phase 11 line 38: "Protocol negotiation and pooled connections across
  versions". No line in the open phases has Alt-Svc, SVCB or 9460. `dns` README:
  "record types other than A and AAAA" not supported.
- **Gap.** A client learns that an origin speaks HTTP/3 from `Alt-Svc` (RFC 7838) or
  from HTTPS resource records (RFC 9460). Without either, negotiation across versions
  stops at ALPN, which covers HTTP/1.1 and HTTP/2 only.
- **Proposal.** Name both under the phase 11 negotiation item; add HTTPS/SVCB to
  `dns`. Size: S each.

### GAP-5: the architecture's DNS row

- **Evidence.** `design/architecture.md` section 8: "DNS: Caching, DNSSEC validation,
  DoT, DoH and DoQ"; section 5: "optional server capabilities". `dns` README: no EDNS,
  no DNSSEC. No open phase has an item for any of them.
- **Gap, in dependency order.** EDNS(0) (RFC 6891; also the precondition of DNSSEC and
  of large answers over UDP); DoT (RFC 7858; needs phase 10 only); DoH (RFC 8484; needs
  the HTTP/2 client); DoQ (RFC 9250; needs `quic`); DNSSEC validation (needs `crypto`'s
  signatures, which exist).
- **Proposal.** EDNS(0) beside the TCP fallback already in phase 10; DoT as an M4
  follow-on; DoH and DoQ in phase 11; DNSSEC validation where the owner wants it
  (it is the largest, M to L, and a stub resolver may reasonably trust a validating
  upstream over DoT instead). Otherwise S each.

### GAP-6: post-quantum hybrid key exchange

- **Evidence.** Decision 0045: "post-quantum hybrid groups (revisit when ML-KEM's TLS
  code points are ...". Architecture section 8 lists "standardized hybrid post-quantum
  options as applicable".
- **Gap.** To my knowledge the revisit condition is met: X25519MLKEM768 has an assigned
  code point and is what current browsers offer first. Unverified here (see "Method and
  limits"); the first step is to check the IANA registry and the draft's status.
- **Proposal.** If confirmed: ML-KEM-768 (FIPS 203) in `crypto` and the hybrid group in
  `tls`, in phase 10 or straight after M4. A server without it negotiates X25519 and
  works, so this is not an M4 blocker. Size: M (ML-KEM with its constant-time checks).

### GAP-7: architecture libraries with no phase

| Item | Architecture | In the plan |
|---|---|---|
| VLANs (802.1Q) | sections 5 and 8, under `ethernet` | none; `ethernet` README: not supported |
| `flash` (raw flash) and a littlefs-compatible filesystem | section 10.6 | SPI NOR driver in 13b refers to a "raw flash item"; no such item, no filesystem |
| `vfs`, `cache`, `integrity`, `encryption` | section 10.6, optional | none |
| ext4, ISO 9660 (read-only first) | section 10.6, "later candidates" | none |
| `collections` (queues, maps, rings) | section 5 | no library, no item |
| AF_XDP packet device | section 8 | none |
| Telemetry tracing, histograms, rates | sections 5 and 12 | `telemetry` README: "later"; no item in phase 12 |
| DNS and DHCP server roles | section 5 ("optional server capabilities") | none (see GAP-15) |

Of these, three matter soon:

- **Raw flash and a power-loss-safe filesystem.** The constrained profiles (RP2350,
  later ESP32) have flash and no block device; FAT on raw NOR has no wear levelling and
  the crash behaviour the `fat` README documents. This is the storage story for M3's
  targets. Size: M.
- **Telemetry histograms and tracing.** Section 12's diagnostics tables (latency
  distributions, queue times) cannot be built on counters alone, and phase 12's soak
  and overload items will want them. Size: S (histograms), M (tracing).
- **AF_XDP.** The "Linux, native stack" composition runs on TAP, which is a debugging
  vehicle. AF_XDP is what would let the native stack be measured, and used, on a real
  Linux NIC; it also gives the packet-device contract a fourth implementation with
  zero-copy semantics close to the drivers'. Size: M, in `hal/linux`.

VLANs are S and can wait for a user. `collections` should stay unplanned until two
libraries need the same structure.

## B. Prerequisites of planned work, beyond section A

### GAP-8: QUIC's needs from `tls` and `crypto`

- **Evidence.** Phase 11's `quic` item is one line; phase 10 and decisions 0045 and
  0047 describe a record-based TLS. No line mentions the QUIC-TLS interface.
- **Gap.** RFC 9001 uses the TLS handshake without the record layer: handshake bytes in
  CRYPTO frames, secrets exported per encryption level, the `quic_transport_parameters`
  extension, and header protection from raw AES-ECB and ChaCha20 blocks. If the `tls`
  state machines (the open phase 10 item) are written against records only, `quic`
  starts with a refactoring of reviewed code.
- **Proposal.** A requirement on the phase 10 state-machine item now: handshake driven
  through an interface that a record layer or QUIC can sit behind. No code for QUIC
  yet. Size: a design constraint, S.

### GAP-9: compression (DEFLATE, gzip, zlib; later Zstandard or Brotli)

- **Evidence.** No open phase mentions gzip, deflate, Brotli, zstd or content coding.
  `http` README: "transfer codings other than chunked" not supported in the client.
- **Why it fits.** HTTP content coding (RFC 9110 8.4), WebSocket permessage-deflate,
  and compressed assets in an image all need it, and it is a classic independently
  shippable library: freestanding, bounded memory, streaming, a parser of untrusted
  input (fuzzed), a hot path (benchmarked against zlib-ng and libdeflate).
- **Proposal.** A `compress` library (area to decide: `core` or a new one needs a
  decision record): inflate first, since a client must accept what servers send;
  deflate after; Zstandard later. HTTP adapters as a separate target so a build without
  them carries none of it. Size: M.

### GAP-10: what `web` needs

- **Evidence.** Phase 12 line 35: "`web`: the high-level framework (routing,
  middleware, service lifecycle)". No open phase mentions JSON, multipart, range or
  conditional requests, static files, cookies or server-sent events. `http` README:
  "conditional and range requests" not supported; client: no redirects, no cookies.
- **Gap.** Listed by how soon an application meets them:

| Feature | Standard | Depends on | Size |
|---|---|---|---|
| JSON reader and writer (streaming, no allocation) | RFC 8259 | nothing | M |
| Static file serving | RFC 9110 | `fat` (exists), `http` | S |
| Conditional requests (ETag, If-Modified-Since) | RFC 9110 13 | static files | S |
| Range requests | RFC 9110 14 | static files | S |
| URI parsing and normalization as a public API | RFC 3986 | routing | S |
| Server-sent events | WHATWG | streaming handlers | S |
| Multipart form data | RFC 7578 | body streaming | S |
| Client redirects and cookies | RFC 9110 15.4, RFC 6265 | `http` client | S each |
| HTTP caching | RFC 9111 | a store | M |

- **Proposal.** JSON as its own library (it is useful with no HTTP at all, and a
  SIMD-friendly parser suits the project's benchmark culture). The rest as sub-items of
  `web`, each a separate target. Static files plus conditional and range requests
  first: they join `fat` and `http` into the first application that uses storage.

## C. Local-network behaviour around mDNS

The M1 application's premise is a device that appears on a network with no
configuration. Four pieces of that are missing.

### GAP-11: mDNS querying and DNS-SD browsing

- **Evidence.** `mdns` README: "A record cache and browsing (the responder advertises,
  it does not look services up)".
- **Gap.** A vtr device cannot resolve `other.local` or find a service, so two vtr
  devices cannot find each other, and the HTTP and NTP clients cannot take a `.local`
  name. `dns::named_endpoint` is the natural place to route `.local` to it (RFC 6762
  section 3).
- **Proposal.** A querier with a bounded cache, continuous queries and known-answer
  suppression, and a browse API, in `mdns`. Size: M.

### GAP-12: IPv4 link-local addresses (RFC 3927)

- **Evidence.** No file under `libraries`, `hal` or `platforms` mentions RFC 3927 or
  169.254; no plan item. Address conflict detection (RFC 5227), which it builds on, is
  in `netstack`.
- **Gap.** With no DHCP server (a direct cable to a laptop, a USB gadget link) the IPv4
  side has no address, and mDNS over IPv4 has nothing to announce. IPv6 link-local
  covers the case only for peers that use IPv6.
- **Proposal.** In `dhcp`'s host adapter or beside it: fall back after DHCP fails, give
  way when a lease arrives. Size: S.

### GAP-13: more than one interface

- **Evidence.** `netstack` README: "More than one interface" not supported; `ip`
  README: "multiple interfaces or a routing table (one interface with a gateway)".
  No plan item mentions a second interface or a routing table.
- **Gap.** Phase 15's Pi boards have Ethernet and Wi-Fi; phase 14's cloud instances
  commonly have two NICs; a USB gadget link beside Ethernet is two. A loopback
  interface is the same mechanism. This is the largest structural item in this review:
  it touches `netstack`'s tables, source address selection, mDNS and DHCP per
  interface.
- **Proposal.** A decision record first (per-interface stacks composed side by side, or
  one stack with an interface table; pay-for-use says a single-interface build must not
  grow). Then an item in the phase that first needs it, which on the current order is
  13b (gadget mode) or 14. Size: L.

### GAP-14: IGMPv3 (RFC 3376)

- **Evidence.** `ip` README: IGMPv3 not supported; phase 9 delivered MLDv2 for IPv6.
- **Gap.** IPv4 is the lagging family: IGMPv2 only, so no source-specific multicast,
  and a v3 querier falls back to v2 compatibility for the whole link.
- **Proposal.** IGMPv3 host side, mirroring the MLDv2 code. Size: S.

### GAP-15: a small DHCP server, and router advertisements

- **Evidence.** Phase 13b line 151: "Device (gadget) mode for Zero 2 W's OTG port is
  optional". No DHCP server item; `plan/decisions-and-risks.md` mentions only dnsmasq
  for tests.
- **Gap.** A device that presents itself as a USB Ethernet gadget, or as a Wi-Fi access
  point for setup, must give the other side an address. Today the tests borrow
  dnsmasq. A server of our own would also replace dnsmasq in the namespace lab and the
  simulated twin.
- **Proposal.** A minimal DHCPv4 server (one pool, no relay) in `dhcp`, behind its own
  target; router advertisements for the IPv6 side if GAP-13 lands. Only when gadget or
  access-point mode is taken up. Size: S to M.

### GAP-16: Happy Eyeballs (RFC 8305)

- **Evidence.** No plan item; the stack is dual-stack with a resolver since phase 9.
- **Gap.** A client that resolves both families tries one and waits out its timeout
  when that family is broken. It belongs with phase 11's connection pooling, which is
  where connection establishment policy will live.
- **Proposal.** A sub-item of the pooling item. Size: S.

## D. Application protocols for the constrained profile

### GAP-17: MQTT and CoAP

- **Evidence.** No mention in any plan file.
- **Why they fit.** M3's constrained profile (Cortex-M33, RV32, later ESP32) exists to
  run small networked devices. What such devices speak is MQTT 5 or 3.1.1 over TCP
  (and TLS, and WebSockets), and CoAP (RFC 7252) over UDP. Both are small, bounded,
  parser-heavy, and need no heap: a good match for the no-allocation style of `dhcp`
  and `dns`.
- **Caveat.** CoAP's security layer is DTLS or OSCORE; neither is planned, and DTLS is
  not proposed here. MQTT needs nothing unplanned.
- **Proposal.** Optional; MQTT client first if the owner wants the constrained profile
  to have a reference application beyond the M3 demo. Size: M each.

## E. Operating a device with no OS

Phase 12 line 28 reads: "Production operability: crash dumps, watchdogs, graceful
drain, image update and rollback, configuration and secret provisioning." The outcomes
are named; these are the mechanisms.

### GAP-18: getting diagnostics out

| Mechanism | Why | Size |
|---|---|---|
| pcapng writer fed by the stack's frame path | captures on bare metal, where there is no tcpdump; the `debug-network` skill depends on host-side captures today | S |
| Remote logging (syslog, RFC 5424 over UDP and TLS) | logs from a device with no serial cable attached | S |
| Metrics exposition (OpenMetrics text over the HTTP server) | external collection, architecture section 12 | S, after GAP-7 histograms |
| GDB remote serial protocol stub | debugging on hardware in phase 15, where QEMU's gdbstub is gone | M |
| virtio-console | an out-of-band channel on VMs that is not the UART; "debugging the network stack must not require that the network stack itself is functional" | S |

### GAP-19: getting images, configuration and certificates in

| Mechanism | Why | Size |
|---|---|---|
| Signed image format and verification | "image update and rollback" needs a trust decision; `crypto` has the signatures | S to M, decision record first |
| Update transport: HTTP(S) pull into an A/B slot | uses the client that exists | S |
| UEFI HTTP boot and PXE (TFTP, RFC 1350) | network boot of the images, for labs and for phase 14 and 15 bring-up | S (TFTP client), tooling otherwise |
| ACME client (RFC 8555) | a no-OS HTTPS server has no certbot; without this, "secret provisioning" for M4 is a manual step. Needs JSON (GAP-10), JWS, the HTTPS client | M |
| Persistent configuration store | leases, keys, settings across reboots; on raw flash it needs GAP-7's flash work | S to M |

### GAP-20: microVM targets

- **Evidence.** No mention of Firecracker, virtio-mmio, PVH or vsock in the plan;
  `hal/virtio` README: packed virtqueues not supported.
- **Why it fits.** The project's virtio drivers and no-OS boot are most of what a
  Firecracker or Cloud Hypervisor guest needs; those monitors are where single-purpose
  images are actually deployed. What is missing: the virtio-mmio transport, direct
  kernel boot (PVH on x86-64, the arm64 Image path exists from 13b), and vsock as the
  host channel. All testable on QEMU's `microvm` machine, so it meets the
  no-hardware rule.
- **Proposal.** An item beside phase 14's clouds, or in 13b. Size: M.
