# Changelog: iphelper

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `change_watch watch(bell)` for a doorbell, or any type with a `ring()` that is
  `noexcept`.
- `name_settings_watch`: word of a change of the name servers or suffixes alone, and
  `lost()` when a part of them is watched no more. `testing::made_up_registry` makes its
  changes and refusals up in the tests of whoever uses it.
- Experimental: name servers, the default route's interface, an interface's addresses and a
  watch for changes, from Windows' IP Helper API.
- A usage guide (`USAGE.md`) with two examples whose output is checked, and a benchmark of
  how long each question takes.
- `default_interface` takes the longest route to an address outside, not the route of length
  0. Under a VPN that lays 0.0.0.0/1 and 128.0.0.0/1 over the default route it named the
  interface under the VPN.
- `default_interface6`, the same for IPv6, and `change_watch` also calls for a change of the
  IPv6 routes.
- `read_name_settings` gives the name servers and the suffixes for short names together, by
  the rules that `name_servers` has: for `dns-windows`.
- Known hazards (README): Destroying a watch inside its own call never ends. A read holds up
  its thread for milliseconds. Under a VPN that takes all traffic, the default interface is
  the VPN's.
