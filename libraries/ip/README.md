# ip

Status: experimental (0.1.0).

IPv4 header codec with validation, the Internet checksum (incremental, with pseudo-header
sums for TCP and UDP), ICMP and IGMPv2 helpers, and one-interface addressing and routing
(`vtr/ip/ipv4.hpp`). Fragments are recognised and dropped by the stack (decision 0019).
Header-only, portable, no allocation. Tests: `tests/ip_test.cpp`.
