# Changelog: dhcp6

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-10, unreleased; phase 9)

- First version: DHCPv6 client (RFC 8415, decision 0043 step F). A stateful client for one IA_NA
  address when router advertisements set M, an information-request client for DNS
  servers when they set only O; codec, retransmission per section 15, DAD before use with
  Decline, Renew, Rebind, Confirm on link return, Release on stop. The native stack's host
  is `net::dhcp6_host_adapter`, woken by `net::report_router_flags`.
