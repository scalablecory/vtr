# Changelog: network

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: the concept `net::network`, `net::run`, `net::connect` to a name, the
  contract suite for networks and `net::testing::made_up_names` (decision 0261).
- Known hazard (README): A service that never ends keeps `run` from returning.
