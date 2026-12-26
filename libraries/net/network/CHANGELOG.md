# Changelog: network

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: the concept `net::network`, `net::run`, `net::connect` to a name, the
  contract suite for networks and `net::testing::made_up_names` (decision 0261).
- The concept promises that bytes which have arrived win over a cancel, and the contract
  suite has a case for it. `testing/system_network_checks.hpp` has what a system's own
  network must pass.
- `run_on<Network>(launch)`, which each system's `net::run(launch)` calls: a program that
  returns a part of that network no longer compiles (`needs_network`).
- Known hazard (README): A service that never ends keeps `run` from returning.
