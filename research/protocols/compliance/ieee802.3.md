# IEEE 802.3: Ethernet II framing

Scope: frame parsing and construction in `libraries/net/ethernet` and their use in `netstack`.
The MAC and PHY (preamble, FCS, inter-frame gap, collision handling, padding on the wire)
belong to the device: VirtIO, TAP or the NIC. IEEE 802.3 has no RFC-style requirement
keywords; the rows are the frame rules a host stack must follow. 2026-12-07.

| # | Clause | Level | Requirement | Status | Code | Test |
|---|---|---|---|---|---|---|
| 1 | 3.2.6 | (format) | a type/length field of 0x0600 or more is an EtherType; less is an 802.3 length | met: length frames (LLC, RFC 1042) are dropped (decision 0022) | `ethernet::parse` | `ethernet_test` |
| 2 | 3.2.3, 3.4 | (format) | frames shorter than the header are invalid | met: dropped | `ethernet::parse` | `ethernet_test`; `netstack_input_fuzz` |
| 3 | 3.2.7, 4.2.3.3 | (format) | short frames padded to the minimum (60 octets before the FCS) | met for ARP, which the stack pads; other frames are padded by the device (QEMU's VirtIO and TAP accept and deliver short frames) | `stack::send_arp` | `netstack_ipv4_test` "an ARP request the stack sends is padded to 60 octets (IEEE 802.3)" |
| 4 | 3.2.7 | (format) | at most 1500 octets of payload (1514 with the header) | met: the MTU and `max_frame` | `stack`, `net_device` | `netstack_test` |
| 5 | 3.2.3 | (format) | accept frames for our address, broadcast, and multicast groups we joined; drop others | met: multicast frames are filtered by group at the IP layer | `stack::input` | `netstack_test` |
| 6 | 802.1Q | | VLAN-tagged frames | n/a: dropped (EtherType 0x8100 is not handled) | | |
| 7 | 3.2.4 | (format) | group addresses never used as a source | met: our MAC is unicast; frames with a group source are dropped since 2026-12-07 (they were processed) | `stack::input` | `netstack_test` "an ARP request from a group source address is dropped (IEEE 802.3 3.2.4)" |
