# Changelog: neighbors

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `net::machine_name` for a program on a system's network, or on the one that a test makes
  up (decision 0261): a name under `.local` on each link of the computer that has
  neighbors, with the program's services, whichever links come and go; and `find` for a
  neighbor's address. After a sleep of the computer it asks for the name again before it
  says anything (RFC 6762 8).
- `name_state`, `judge_name` and the waits (`run_waits.hpp`) come from `net-config`, whose
  `machine_name` is this class template on the native stack.
- Known hazards: "Two programs with one name are one computer", "What the system gives
  names is the system's", "The computer's own name, just before the system's responder
  starts".
