# Changelog: net-config

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `leased_address`, `any_address` and `any_address6` (decision 0244): the address of a machine
  on the native stack as one object, from a server or of the machine's own, with waits, the
  reason when there is none, and the name servers that came with it.
- `machine_name`: a name under `.local` and the services offered with it, why there is no
  name, and `find`, which gives a neighbor's address.
- `service_browser` tells which services of one type come, move and go, beside a
  `machine_name`; `lone_service_browser` does without one.
- `address_loss_report` and `router_flags_report`: the stack's hooks as objects, for a
  program that runs `dhcp::client` or `dhcp6::client` itself.
- `testing/office.hpp`: a network in the program, with a DHCP server, a DHCPv6 server and an
  IPv6 router of good or bad manners, and neighbors with names that can be switched off or
  lose their power.
- Known hazards: "An address is no proof of a cable", "Whoever answers is believed", "Two
  reports alone on one stack", "`any_address` attaches the card anew", "The trouble is that of
  the last question", "One name on a stack", "The machine tells everybody about itself".
