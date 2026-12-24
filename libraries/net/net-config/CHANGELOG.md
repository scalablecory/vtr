# Changelog: net-config

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `leased_address`, `any_address` and `any_address6` (decision 0244): the address of a machine
  on the native stack as one object, from a server or of the machine's own, with waits, the
  reason when there is none, and the name servers that came with it.
- `address_loss_report` and `router_flags_report`: the stack's hooks as objects, for a
  program that runs `dhcp::client` or `dhcp6::client` itself.
- `testing/office.hpp`: a network in the program, with a DHCP server, a DHCPv6 server and an
  IPv6 router of good or bad manners.
