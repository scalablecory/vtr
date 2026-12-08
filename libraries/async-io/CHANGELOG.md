# Changelog: async-io

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- `owned_write_stream` (`write_owned`) and `send_owned`: streams that take a lease and send it without a copy; `owned_sends` case in the stream contract.
- Error names covered by tests.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
