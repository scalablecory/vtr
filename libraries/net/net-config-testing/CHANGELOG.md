# Changelog: net-config-testing

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `testing/office.hpp` (decision 0248): a network in the program, with a DHCP server, a
  DHCPv6 server, an IPv6 router and a name server of good or bad manners, and neighbors with
  names that can be switched off or lose their power.
- `USAGE.md`, with a ticket machine on an evening of the office (`office_evening`) and an
  address on five of its days (`office_bad_days`).
- Hazards named: "A task that never waits stops the clock" and "A refused neighbor stays on
  the cable without a name".
