# Gap review: radio networks

Part of the [gap review of 2026-12-11](README.md).

## F. Radio networks

Added at the owner's request (2026-12-11): Thread, Bluetooth, Meshtastic and MeshCore.
The owner then ruled Meshtastic out (GAP-24). None but Bluetooth's transport is in the plan, and no radio other than Wi-Fi is. The
protocol facts below are from memory of the public specifications and projects, not
checked against them in this review; each finding says what to verify first. My
knowledge of MeshCore is the thinnest of them.

How the three in scope relate to what exists:

| | Thread | Bluetooth LE | MeshCore |
|---|---|---|---|
| Radio | IEEE 802.15.4, 2.4 GHz | BLE controller behind HCI | LoRa (Semtech SX126x, SX127x) |
| Carries IP | yes: IPv6 through 6LoWPAN | optionally (RFC 7668) | no |
| Reuses from vtr | `ip`, `udp`, `netstack` IPv6, mDNS and DNS-SD, `crypto` | `crypto` (P-256 ECDH), phase 15's HCI transport | `crypto` (Ed25519, X25519, AES, HMAC), executor, timers |
| New pieces | 6LoWPAN, 802.15.4 MAC, MLE, CoAP, DTLS with EC-JPAKE | L2CAP, ATT and GATT, SMP, GAP | SX126x driver, path router |
| Radio vtr targets have | ESP32-C6 and H2; none on Pi or RP2350 (a co-processor) | CYW43xx on every Pi, ESP32 | none built in; SPI modules on Pi, RP2350, ESP32 |
| Specification | Thread Group, free on request; certification needs membership | Bluetooth SIG, public; qualification for the mark | MIT source, lighter documentation |
| Size | L | L (LE only) | M |

Meshtastic is out of scope (the owner, 2026-12-11): it is deemed unfriendly to
interoperability. See GAP-24.

Two properties make them fit the project better than they first appear:

- **Mesh routing is what the simulator is for.** Flooding with collision avoidance,
  path discovery, partition and merge of a Thread network: all are timing-dependent
  multi-node behaviours that are hard to reproduce on hardware and exact in
  `simulation` with fixed seeds. The "every composition has a simulated twin" rule
  already demands a simulated medium; for radio it needs airtime, collisions, range and
  per-link loss, which the existing link-fault model does not have.
- **They are the constrained profile's natural network.** The RP2350 and ESP32 targets
  have no Ethernet. Today the constrained profile has no network at all in the plan
  short of Wi-Fi through CYW43 (phase 15).

And one rule bears on all of them: "no hardware dependency before phase 14". Each is
proposed as protocol code against a simulated radio and a hosted adapter first, the
radio driver against a register model in the manner of 13b, and the real radio in
phase 15.

### GAP-21: shared foundations for the radio stacks

Pieces the radio stacks need underneath them. Most serve more than one stack or are
useful alone; the LoRa rows serve MeshCore only since GAP-24 was ruled out.

| Piece | Needed by | Notes | Size |
|---|---|---|---|
| A packet-radio I/O contract (send with airtime and channel-activity detection, receive with RSSI and SNR, duty-cycle accounting) | MeshCore; 802.15.4 needs a sibling with acknowledgements and CSMA | a new abstraction, so three implementations and one contract suite (the rule); decision record first | M |
| A simulated radio medium in `simulation` (positions or a link matrix, airtime, collisions, capture, loss) | all three | the test vehicle for every mesh behaviour | M |
| AES modes beyond GCM: CCM (RFC 3610), CMAC (RFC 4493) | CCM: Thread, BLE; CMAC: BLE pairing | `crypto` has the AES core, bitsliced and accelerated; CCM* for 802.15.4 is a variant | S |
| 6LoWPAN: header compression (RFC 6282), fragmentation (RFC 4944), neighbor discovery changes (RFC 6775) | Thread; IPv6 over BLE (RFC 7668) | sits between `ip` and the link, a parser of untrusted input | M |
| CoAP (RFC 7252) | Thread management and commissioning | already GAP-17; Thread makes it a prerequisite rather than optional | M |
| DTLS 1.2 with the EC-JPAKE suite | Thread commissioning only | not planned, and GAP-17 declined to propose DTLS; Thread is the first thing that would force it | M to L |
| SX126x and SX127x LoRa drivers over the portable SPI concept | MeshCore | 13b plans "portable SPI ... concept libraries"; the Semtech datasheets are public, so a register model is possible | M |

### GAP-22: Bluetooth LE host stack

- **Evidence.** Phase 15: "Bluetooth (all four): UART HCI transport, vendor patch
  download, HCI reset and version. L2CAP, ATT and GATT come when a use needs them."
  So the transport is planned for hardware and the stack is explicitly deferred with
  no item.
- **Scope proposed.** LE only: HCI command and event codec, the LE link layer's host
  side (advertising, scanning, connections), L2CAP fixed channels and LE
  credit-based channels, ATT and GATT (server and client), the Security Manager (LE
  Secure Connections: P-256 ECDH exists; AES-CMAC and AES-CCM are GAP-21), GAP
  procedures. Not proposed: Classic (BR/EDR, RFCOMM, audio profiles), LE Audio, and
  Bluetooth Mesh, each of which is as large again.
- **Why now rather than phase 15.** Everything above HCI is portable protocol code and
  a parser of untrusted input. It can be built and fuzzed against a simulated
  controller at the HCI boundary (the register-model approach of 13b, one level up),
  and run on Linux against a real controller through the kernel's HCI user channel,
  giving the three implementations before any board is involved.
- **Uses.** Provisioning a headless device (Wi-Fi credentials, the first certificate:
  GAP-19); a sensor or peripheral on the constrained profile; the phone link that
  MeshCore companions use (GAP-25).
- **Verify first.** Which Core Specification version to target; that the CYW43xx
  controllers on the Pi boards support the LE features chosen.
- **Size.** L. A new `bluetooth` library family (hci, l2cap, att, smp as separate
  targets, so a peripheral without pairing carries no SMP).

#### First goal: a debug log over BLE, read from a web page

The owner's goal for Bluetooth (2026-12-11): "Debug UART over Bluetooth, and a hosted
page over HTTP that returns a page that uses WebBLE. the idea is a client will go to
the website, open the page, and connect to the device over BLE, and see a debug log."

It is a good first goal: it needs the smallest useful slice of the stack (a
peripheral with one GATT service, no pairing, no central role), it exercises `http`
and Bluetooth in one composition, and the result is a tool the project itself wants
(GAP-18, getting diagnostics out of a device whose network is not working).

Settled by the owner (2026-12-11): **the device serves the page.** It "establishes
itself via ethernet/dhcp/mdns", so the composition is the M1 web application's network
bring-up (DHCP, mDNS, HTTP) with a BLE peripheral beside it. And the link is
**unpaired and unencrypted**, by choice.

**The flow.**

1. The device comes up on Ethernet as the M1 application does: DHCP lease, mDNS name,
   the `_http._tcp` service, the HTTP server.
2. It advertises as a connectable BLE peripheral with a UART-style GATT service.
3. A browser on the same network opens the device by its `.local` name and loads a
   static page (HTML and script, embedded in the image).
4. On a click, the page calls Web Bluetooth: `requestDevice` filtered on the service
   UUID, connect, subscribe to notifications on the transmit characteristic.
5. The device sends its debug log as notifications; the page appends them to a
   terminal view. Writes to the receive characteristic carry input the other way.

**The open problem with the chosen setup: Web Bluetooth needs a secure context.**
`navigator.bluetooth` exists only on pages loaded over HTTPS or from `localhost`. A
page fetched over plain HTTP from the device's LAN name (`http://device.local/`) does
not get it, and that is exactly the setup chosen. This is a browser rule about how the
page was loaded; it is independent of the BLE link being unencrypted, which browsers
do not object to. The ways through, with the device serving the page in each:

| Route | Available | Cost to the person using it |
|---|---|---|
| Plain HTTP, and the browser told to treat the device's origin as secure (Chrome's `unsafely-treat-insecure-origin-as-secure` flag, or the matching enterprise policy) | now | a one-time setting per browser and per device name |
| HTTPS from the device with a self-signed certificate, the user accepting the warning | after M4 | one click-through per browser; **to verify**: I believe Chrome treats the page as a secure context after the warning is accepted, but I have not checked that Web Bluetooth is then offered |
| HTTPS from the device with a certificate from a CA the browser trusts (a locally installed CA, or a public certificate for a real domain name that resolves to the device) | after M4 | CA installation, or a domain and a way to provision the certificate (GAP-19's ACME) |
| Plain HTTP with no browser setting | never | not possible |

**Decided by the owner (2026-12-11): HTTPS with a self-signed certificate.** (The
review had recommended plain HTTP with the browser flag first.) What that brings with
it:

- **The goal depends on M4.** It needs phase 10's open items: the TLS server state
  machine and the HTTPS integration. The Bluetooth work itself does not, so the stack
  can be built and tested in the simulator in parallel and the two meet at the end.
- **Verify first, cheaply.** Whether Chrome offers Web Bluetooth on a page whose
  certificate warning the user accepted is the assumption the whole route rests on,
  and it is unverified here. It can be checked today with any HTTPS server and a
  self-signed certificate, before any code is written.
- **Where the certificate comes from** (not planned anywhere; `x509` parses and
  validates, it does not issue). Either the device generates a key and signs its own
  certificate at first boot, which needs a DER writer and certificate construction in
  `x509` and somewhere to keep the key across reboots (GAP-19's configuration store),
  or the certificate and key are made at build time and embedded in the image, which
  needs neither and suits a debug tool. A decision for the record; build-time first is
  the smaller step.
- **What the certificate must say.** The device's `.local` name in subjectAltName (a
  conflict rename by mDNS would break the match), and a key type browsers accept for
  server certificates: ECDSA P-256, which `crypto` has, not Ed25519.
- **Plain HTTP stays as a redirect** to the HTTPS origin, so the name typed into a
  browser still works.

The page should detect a missing `navigator.bluetooth` and say which reason applies
(an unsupported browser, or an origin the browser does not treat as secure).

Browser support is also partial: Chromium-based browsers on desktop and Android have
Web Bluetooth; Firefox and Safari do not, and iOS needs a special browser app. From
memory; to be checked against current browser status.

**The slice of the stack it needs.**

| Layer | Needed | Not needed yet |
|---|---|---|
| HCI | command, event and ACL data codec; reset and setup; LE advertising and connection events; controller-to-host and host-to-controller flow control | scanning, initiating, extended advertising, ISO |
| GAP | peripheral role: legacy connectable advertising (flags and the 128-bit service UUID, the name in the scan response), one connection, restart advertising on disconnect | central, observer and broadcaster roles, privacy |
| L2CAP | fixed channels for ATT and LE signalling; reassembly of fragmented ACL data; rejection of what is unsupported | credit-based channels |
| ATT and GATT | server only: MTU exchange, discovery (read by group type, read by type, find information), read, write request and command, notifications, the client configuration descriptor; the mandatory GAP and GATT services plus the UART service | client role, indications beyond Service Changed, long writes |
| SMP | answer a pairing request with "pairing not supported" | pairing, bonding, encryption (the next step, with GAP-21's AES-CMAC and CCM) |

**The service.** Use the Nordic UART Service layout and UUIDs (one write
characteristic toward the device, one notify characteristic from it). It is a vendor
definition, not a Bluetooth SIG standard, but it is the de facto UART-over-BLE
service: existing phone apps and web terminals can read the log with no page of ours,
which doubles as an interoperability test. To verify: its UUIDs and that nothing
restricts their use.

**The log path.** The source is whatever the composition writes to its serial
console today; the BLE sink sits beside the UART sink (to be checked in the code: how
the console is abstracted, which this review did not read). Rules it must meet:

- Bounded and lossy. A fixed ring; when the link is slower than the log, old bytes
  are dropped and counted, and the page shows the gap. Logging never waits on the
  radio.
- Notifications are sized to the negotiated ATT MTU minus 3 (20 bytes by default,
  several hundred once the browser raises the MTU) and paced by the controller's
  completed-packets events, not by a timer.
- Pay-for-use: a composition without the BLE sink carries no Bluetooth code, and a
  peripheral without pairing carries no SMP beyond the refusal.

**Unpaired and unencrypted, as the owner wants.** No pairing prompt, no bonding, no
link encryption; a pairing request is refused. The consequence goes in the library's
"Known hazards", as ARP's does: anyone in radio range can connect, read the log and
write to the input characteristic. Two things follow from the project's own rules
rather than from security preference: the sink is a separate target a composition
selects (pay-for-use), and what the input characteristic may reach is the
composition's choice, stated in its README.

**Where it runs, in order.**

1. **Simulated** (ctest): the stack against a simulated controller at the HCI
   boundary and a scripted central that does what a browser does (discover, raise the
   MTU, subscribe, read the stream). Fixed seeds; faults: dropped connections, a
   central that stops acknowledging, a full ring.
   The twin is the whole composition: simulated Ethernet with DHCP and mDNS as the M1
   twin has, plus the simulated controller.
2. **Linux as the device**: the Linux composition of the web application (kernel
   sockets, or the native stack over TAP) with the BLE peripheral driving a real
   controller through the kernel's HCI user channel. A browser on another machine, or
   the same one, opens it by name and completes the goal end to end. The user channel
   needs `CAP_NET_ADMIN`, so unlike the network tests this one cannot run unprivileged
   in a namespace: it is a `SKIP` in ctest without the capability and a controller.
3. **A third-party peer for interoperability in CI**, if wanted: a virtual controller
   with a scriptable central over a socket or pty transport (Google's Bumble is one I
   believe can do this without root). A dev tool, so a decision record.
4. **No OS**: the device the goal describes, with Ethernet and Bluetooth on one board,
   is a Raspberry Pi 3B or 4B: the stack over the H4 UART transport to the CYW43
   controller, which is phase 15's Bluetooth item, beside that board's Ethernet. QEMU
   has no Bluetooth controller model, so before hardware the no-OS path is covered by
   the simulated controller only. One emulated route exists if wanted sooner: the
   x86-64 image on QEMU with virtio-net and a real USB Bluetooth adapter passed
   through, which needs phase 13b's xHCI and USB core and an HCI-over-USB transport;
   it still needs the adapter, so it does not run in CI.

**Work items, as they would enter a phase.**

- [ ] Decision record: the Bluetooth library split and area, the HCI transport
      contract (three implementations), the service UUIDs, the no-pairing hazard.
- [ ] HCI codec and transport contract; the simulated controller; fuzz target.
- [ ] L2CAP fixed channels and the ATT server with a static GATT database; fuzz
      targets for both.
- [ ] GAP peripheral: advertising, one connection, re-advertising.
- [ ] The UART service and the bounded log sink.
- [ ] The page (static, embedded), served by `http`. A new example composition that
      reuses the web application's bring-up (Ethernet, DHCP, mDNS, HTTP) and adds the
      peripheral, so the M1 application's footprint does not change; its Linux
      composition with the user-channel transport; its simulated twin.
- [ ] First of all: confirm in a browser that a self-signed HTTPS page, its warning
      accepted, is offered Web Bluetooth.
- [ ] HTTPS with a self-signed certificate (after phase 10's TLS server and HTTPS
      integration): the certificate's source decided and recorded, the `.local` name
      in it, plain HTTP redirecting to it.
- [ ] Evidence: a browser opening the device by its `.local` name and showing the log
      of the Linux composition; a third-party app reading the same service.

Size of the goal: M (about a third of GAP-22's L).

### GAP-23: Thread

- **What it is.** An IPv6 mesh over IEEE 802.15.4: 6LoWPAN adaptation, Mesh Link
  Establishment (MLE) for neighbours, roles and routing, a distance-vector mesh
  routing among up to 32 routers, sleepy end devices with parents, network data
  distributed by a leader, commissioning (MeshCoP) over DTLS, management over CoAP.
  Matter runs above it; Matter is not proposed here.
- **Why it fits.** It is the one radio network here that extends the existing
  stack instead of sitting beside it: above 6LoWPAN it is the project's `ip`, `udp`
  and ICMPv6. A Thread border router is mostly things vtr already has or has as
  findings here: mDNS and DNS-SD (advertising proxy), a DNS-SD registration server
  (SRP), DHCPv6 prefix delegation or router advertisements, NAT64, and more than one
  interface (GAP-13, which becomes a hard prerequisite for the border router role).
- **The radio question.** No vtr target but the ESP32-C6 and H2 has an 802.15.4
  radio. The common design is a radio co-processor: a small chip running the MAC's
  lower half, driven over UART or SPI with the Spinel protocol, the host running
  everything else. That co-processor's firmware is OpenThread's, which is third-party
  code on a separate chip: the same kind of question as the CYW43 firmware (phase 15,
  "Device firmware decision record"), and it needs the same kind of decision. Writing
  our own 802.15.4 radio driver for an ESP32-C6 or nRF52840 is the from-scratch
  alternative and depends on those radios' documentation.
- **Dependencies.** GAP-21's 6LoWPAN, AES-CCM*, CoAP and DTLS with EC-JPAKE; GAP-13
  for a border router. A device that joins with a pre-shared network key, without
  commissioning, needs no DTLS: a sensible first step.
- **Verify first.** The current specification version and what its licence allows an
  independent implementation to claim (the name and certification belong to the
  Thread Group); whether Spinel's host side can be implemented from its published
  draft alone.
- **Interoperability.** OpenThread has a POSIX simulation build that could serve as
  the differential peer in ctest, as Linux does for TCP: a dev tool, so it needs a
  decision record.
- **Size.** L, in stages: 6LoWPAN and the 802.15.4 MAC frames; MLE and an end device;
  router role; commissioning; border router.

### GAP-24: Meshtastic (out of scope)

Out of scope, decided by the owner (2026-12-11): Meshtastic is deemed unfriendly to
interoperability, so it is skipped and not to be proposed again. The id is kept so
references to it stay valid. What it would have needed beyond MeshCore (a Protocol
Buffers codec, AES-CTR) is dropped from GAP-21 with it; a protobuf codec would return
only with a use of its own, such as gRPC over `http2`.

### GAP-25: MeshCore

- **What it is.** A newer LoRa mesh on the same radios, MIT-licensed. As I recall it
  (to be verified against its source, which is the main specification): nodes have
  Ed25519 identities; shared secrets come from key agreement on those keys; payloads
  are AES-encrypted with a truncated HMAC; only nodes configured as repeaters forward;
  a first message floods and the reply teaches the sender a path, after which packets
  carry the path and are forwarded hop by hop; there are companion, repeater and room
  server roles, the companion speaking to a phone over BLE, USB or Wi-Fi.
- **Why it fits.** Small, bounded, coroutine-shaped (listen, back off, forward), no
  heap needed, and it runs on exactly the chips the constrained profile targets
  (RP2350 and ESP32 with an SX1262). Its licence raises no copyleft question, and it
  is the proof of GAP-21's radio contract and simulated medium.
- **Regulation.** Regional rules (frequency plans, duty cycle, dwell time) are
  requirements, not options: the composition must have no default region, in the
  manner of the entropy rule.
- **Dependencies.** GAP-21's radio contract, medium and SX126x driver. Its
  cryptographic primitives are in `crypto` already, apart from confirming the AES mode
  it uses.
- **Verify first.** The packet format, crypto construction and routing rules from the
  source; whether its design choices (the AES mode, the MAC length) are ones the
  project is willing to implement as specified, since compatibility leaves no room to
  improve them.
- **Size.** M.

### What to decide for section F

The three in scope are independent of each other above GAP-21, so the question is
which, if any, and in what order. On fit and cost:

1. **GAP-21's simulated medium, radio contract and SX126x driver, with MeshCore on
   top**: the shortest path to the constrained profile having a network,
   all of it testable in ctest.
2. **Bluetooth LE**: the largest standalone value (provisioning, peripherals), and its
   transport is already in phase 15.
3. **Thread**: the best architectural fit and the most prerequisites (6LoWPAN, CoAP,
   DTLS, multiple interfaces, a radio or co-processor decision). It should follow
   GAP-13 and GAP-17 rather than lead.

A new library area (`radio` or `wireless`) would need a decision record, as `media`
and `security` did.
