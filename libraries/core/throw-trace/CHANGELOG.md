# Changelog: throw-trace

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New, experimental (decision 0105): the stack trace of a failure thrown through
  `vtr::raise`, captured by core's weak observer `vtr_failure_raised` into a ring of four
  records of sixteen return addresses, and found by the catch with `find`.
