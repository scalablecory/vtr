# Phase 13c: Radio networks on simulation

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

From the gap review (`plan/reviews/2026-12-11-gaps/02-radio.md`, GAP-21 to GAP-25, and
GAP-17). Placed by Claude under the delegation, 2026-12-11.

The owner put Thread, Bluetooth LE and MeshCore in front of the review and ruled
Meshtastic out as unfriendly to interoperability (GAP-24). This phase is part of M18,
the rest of the libraries (`plan/milestones.md`, "The milestones after M4"); nothing in
it needs a board.
The protocol code runs against a simulated radio medium and hosted adapters. The radio
drivers are tested against register models in 13b's manner. Real radios come in phase 15.

The order is the review's:
1. the foundations with MeshCore, which is the shortest path to the constrained profile
   having a network;
2. Bluetooth LE, which has the owner's first goal;
3. Thread, which has the most prerequisites;
4. Matter and Zigbee, which the owner added on 2026-12-13. Matter over Ethernet depends
   on no radio, so it can start at any point; Matter's BLE and Thread parts follow
   items 2 and 3, and Zigbee follows Thread's 802.15.4 work.

Verify first: the review wrote each protocol's facts from memory. Every item starts by
checking them against the specification or the source.

- [ ] A decision record for the new library area (`radio`, or another name), as `media`
      and `security` had.
- [ ] Foundations (GAP-21):
  - [ ] A packet-radio I/O contract: send with airtime and channel-activity detection,
        receive with RSSI and SNR, and duty-cycle accounting. It needs a decision record
        and three implementations with one contract suite. 802.15.4 gets a sibling
        contract with acknowledgements and CSMA.
  - [ ] A simulated radio medium in `simulation`: positions or a link matrix, airtime,
        collisions, capture and loss, with fixed seeds.
  - [ ] AES-CCM (RFC 3610) and CCM* for 802.15.4, and AES-CMAC (RFC 4493), in `crypto`.
  - [ ] SX126x and SX127x LoRa drivers over the portable SPI concept (13f), against
        register models written from Semtech's datasheets.
- [ ] MeshCore (GAP-25): its packet format, crypto and path routing, checked against its
      source; interoperable with it. Regional rules (frequency plan, duty cycle, dwell
      time) are requirements: a composition has no default region, in the manner of the
      entropy rule.
- [ ] Bluetooth LE host stack (GAP-22): HCI, L2CAP, ATT and GATT, SMP and GAP, as separate
      targets. The owner's first goal:
  - a debug UART over BLE;
  - a page using Web Bluetooth, served by the device itself over HTTPS with a
    self-signed certificate;
  - the device comes up on Ethernet with DHCP and mDNS;
  - the BLE link is unpaired and unencrypted.

  The test peer is a virtual controller on Linux with BlueZ, and the browser harness is
  phase 12d's. `/dev/vhci` is root-only (0600) on this machine, so the controller is
  BlueZ's `btvirt -s` over a Unix socket, which needs no root
  (`research/hardware-ready-13k-wireless.md`), unless the owner opens vhci.
- [ ] Thread (GAP-23). It needs more than one interface, so phase 12c's
      multiple-interface item is done first. That item moved from phase 14 on
      2026-12-13. Thread's pieces:
  - 6LoWPAN (RFC 6282, 4944, 6775);
  - the 802.15.4 MAC frames;
  - MLE and an end device;
  - CoAP (RFC 7252; GAP-17);
  - DTLS 1.2 with EC-JPAKE for commissioning.

  The test peer is OpenThread's simulation, as a third-party tool with a decision
  record. The radio is a co-processor, or ESP32-C6/H2, decided when it starts.
- [ ] Matter (added by the owner, 2026-12-13; the Connectivity Standards Alliance's
      specification). A decision record comes first: the device types and clusters in
      scope, the device role (an end device first, not a controller or bridge), and
      what stands in for certification, which needs CSA membership and a test house
      (development runs on the specification's test vendor IDs and test attestation
      certificates). In this order, so that it does not wait for a radio:
  - [ ] Matter over Ethernet. It needs no radio and none of this phase's other items:
    - the TLV encoding, with a fuzz target;
    - the message layer over UDP with the Message Reliability Protocol, message
      counters and AES-CCM (the foundations' item) session encryption;
    - session establishment: PASE (SPAKE2+ from the setup passcode) and CASE (SIGMA
      with operational certificates, P-256), in `crypto` with the constant-time check;
    - Matter's certificate format (TLV, not DER), device attestation, the fabric table
      and access control lists;
    - the interaction model (read, write, subscribe, invoke, timed interactions) and a
      data model generated at compile time, so a build carries only its clusters;
    - commissioning over the IP network: the commissionable and operational DNS-SD
      services on `mdns`, the commissioning clusters, the fail-safe timer;
    - persistent fabrics and counters on phase 12b's configuration store;
    - a reference device (an on/off light) with its simulated twin.
  - [ ] Commissioning over Bluetooth LE (BTP), on this phase's BLE stack as a
        peripheral.
  - [ ] Matter over Thread, on this phase's Thread end device, with the sleepy-device
        behaviour (ICD) the specification requires of one.
  - [ ] OTA software update as a requestor, on phase 12b's signed images and A/B slots.

  The test peer is the reference implementation's controller (`chip-tool` of
  connectedhomeip) and its test suites, as a third-party tool with a decision record.
- [ ] Zigbee (added by the owner, 2026-12-13; Zigbee PRO, the CSA's specification). It
      shares the 802.15.4 contract, the MAC frames and CCM* with Thread, and nothing
      above them. A decision record comes first: the revision targeted, the roles (an
      end device first, then a router; a coordinator and trust center last), and the
      test peer. Its pieces:
  - the 802.15.4 MAC beyond Thread's use of it: association, polling by sleepy
    children, beacons for scanning;
  - the network layer: joining and rejoining, addressing, mesh and many-to-one routing,
    route repair;
  - security: the network key, link keys, install codes and the trust center's side of
    key transport, with frame counters kept across resets;
  - the application support layer (binding, groups, fragmentation, end-to-end
    acknowledgements) and the device objects (ZDO);
  - the cluster library (ZCL), sharing the compile-time data model's approach with
    Matter where the two agree, and base device behaviour commissioning;
  - a reference device (an on/off light) with its simulated twin, the same application
    as Matter's.

  The test peer is open: no reference stack plays OpenThread's part here. Candidates to
  check are an open stack built for the host over the simulated medium, a network
  simulator's Zigbee model, and captures checked by Wireshark's dissector with the keys.
  Until one is chosen and recorded, Zigbee is `partial: no external evidence` whatever
  its own tests show.
- [ ] Optional, last: an MQTT 5 client (GAP-17), as the constrained profile's reference
      application protocol beyond the M3 demo.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37) for this phase's
      protocols, each landing with its library. Claude's reading
      (`research/protocols/test-suites.md`, section 6):
  - [ ] Thread: OpenThread's certification scripts (tests/scripts/thread-cert) in its
        simulation.
  - [ ] Matter: connectedhomeip's Python certification tests (src/python_testing) with
        `chip-tool`, the CSA's own test plan.
  - [ ] MQTT 5: Eclipse Paho's conformance tests (paho.mqtt.testing).
  - [ ] Bluetooth LE: the SIG's PTS through auto-pts is the qualification suite but needs
        membership and hardware; BlueZ over vhci stays the peer until then.

Third-party test peers (OpenThread's simulation, BlueZ with vhci, MeshCore's firmware
in a simulator, connectedhomeip's `chip-tool`) are acceptable on the same terms as dnsmasq and Linux are for the IP
stack. Each needs a decision record (`plan/rules.md`, external test evidence).

Exit criteria: MeshCore and BLE interoperate with their reference peers in ctest
through the simulated medium or vhci. The owner's BLE goal runs on QEMU with a virtual
controller. Thread, if reached, joins an OpenThread simulated network. Matter, if reached, is
commissioned and controlled by `chip-tool` over Ethernet in ctest, then over BLE and
Thread. Zigbee, if reached, joins and is controlled through the peer its decision
record chooses.
