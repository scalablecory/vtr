# Phase 13c: Radio networks on simulation

From the gap review (`plan/reviews/2026-12-11-gaps/02-radio.md`, GAP-21 to GAP-25, and
GAP-17). Placed by Claude under the delegation, 2026-12-11.

The owner put Thread, Bluetooth LE and MeshCore in front of the review and ruled
Meshtastic out as unfriendly to interoperability (GAP-24). This phase is not part of M5.
It follows 13b and comes before phases 14 and 15, because nothing in it needs a board.
The protocol code runs against a simulated radio medium and hosted adapters. The radio
drivers are tested against register models in 13b's manner. Real radios come in phase 15.

The order is the review's:
1. the foundations with MeshCore, which is the shortest path to the constrained profile
   having a network;
2. Bluetooth LE, which has the owner's first goal;
3. Thread, which has the most prerequisites.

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

  The test peer is a virtual controller on Linux (vhci) with BlueZ, and the browser
  harness is phase 12d's.
- [ ] Thread (GAP-23). It needs more than one interface, so phase 14's
      multiple-interface item is done first, ahead of the rest of phase 14. Phase 14's
      items are independent, and that one needs no external host. Thread's pieces:
  - 6LoWPAN (RFC 6282, 4944, 6775);
  - the 802.15.4 MAC frames;
  - MLE and an end device;
  - CoAP (RFC 7252; GAP-17);
  - DTLS 1.2 with EC-JPAKE for commissioning.

  The test peer is OpenThread's simulation, as a third-party tool with a decision
  record. The radio is a co-processor, or ESP32-C6/H2, decided when it starts.
- [ ] Optional, last: an MQTT 5 client (GAP-17), as the constrained profile's reference
      application protocol beyond the M3 demo.

Third-party test peers (OpenThread's simulation, BlueZ with vhci, MeshCore's firmware
in a simulator) are acceptable on the same terms as dnsmasq and Linux are for the IP
stack. Each needs a decision record (`plan/rules.md`, external test evidence).

Exit criteria: MeshCore and BLE interoperate with their reference peers in ctest
through the simulated medium or vhci. The owner's BLE goal runs on QEMU with a virtual
controller. Thread, if reached, joins an OpenThread simulated network.
