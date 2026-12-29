# Changelog: postgres

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `postgres::database` and `postgres::transaction`, with statements that the
  compiler reads, rows as the program's own structs, and a pool in which many statements
  share a connection (decision 0285).
- A server that is given by its address costs no resolver: no socket and no memory for
  one.
Usage guide unchanged: a program sees no difference.
- `database_stats::behind`: statements that were sent while their connection still owed an
  answer to somebody else; those of one transaction do not count behind each other.
Usage guide unchanged: it does not show the counts.
- `vtr/postgres/session.hpp`, `startup.hpp`, `sign_in.hpp` and `message.hpp`: the protocol
  without I/O, and SCRAM-SHA-256.
- `vtr/postgres/testing/`: a made-up server, and `beside`, which runs a program next to
  it.
- Known hazards: "Nothing on the way is encrypted", "A function can change a connection
  for others", "A view that writes is taken for a read", "Texts look into their answer".
