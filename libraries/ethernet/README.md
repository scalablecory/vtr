# ethernet

Status: experimental (0.1.0).

Ethernet II framing and ARP for IPv4 (`vtr/ethernet/ethernet.hpp`): header and ARP codecs
that reject runts, 802.3 length frames and non-IPv4 ARP, and a bounded LRU neighbor cache
with expiry and a retry schedule. Header-only, portable, sans-I/O (time is passed in), no
allocation. Tests: `tests/ethernet_test.cpp`; integration in `netstack`.
