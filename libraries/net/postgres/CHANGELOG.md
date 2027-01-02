# Changelog: postgres

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed (decision 0295): `keep`, `all` into an arena and a batch throw nothing when the
  arena has no memory: the program ends there. Give them an arena that grows, as the
  guide's report does.
- What a connection sends goes with `io::write`: it leaves at the end of the loop's turn,
  with what other connections wrote in it.
  Usage guide unchanged: its caller sees no difference.
- The test server writes with an `io::write_mode`.
  Usage guide unchanged: its caller sees no difference.
- Experimental: `postgres::database` and `postgres::transaction`, with statements that the
  compiler reads, rows as the program's own structs, and a pool in which many statements
  share a connection (decision 0285).
- A server that is given by its address costs no resolver: no socket and no memory for
  one.
Usage guide unchanged: a program sees no difference.
- `database_stats::behind`: statements that were sent while their connection still owed an
  answer to somebody else; those of one transaction do not count behind each other.
Usage guide unchanged: it does not show the counts.
- Whoever waits for a connection is served in the order of coming. Thousands of statements
  could stand on the one connection that is never lent, while those that came later got
  the others. A connection has 64 at most now, and the rest wait in the pool.
Usage guide unchanged: a program calls it as before.
- A transaction that finds one idle connection, while no other transaction has one, takes
  it, and another is opened behind it. It waited for the other one's sign-in before, three
  ways there and back. A single statement right behind it waits for that now.
Usage guide unchanged: a program calls it as before.
- No connection is opened for a transaction that gets one in the same moment. Four
  transactions and eight single statements at once had 22 connections, and have 12 at
  most.
Usage guide unchanged: a program calls it as before.
- `postgres::batch`: many statements that one caller sends in one piece and waits for
  once. 500 of them by `when_all` wait three times or more, since a connection takes 64 at
  once. When a batch goes with statements that were never sent, `database_stats::unsent`
  counts them.
- A connection with more than 64 statements that nobody waits for any more is closed after
  a second.
- `vtr/postgres/session.hpp`, `startup.hpp`, `sign_in.hpp` and `message.hpp`: the protocol
  without I/O, and SCRAM-SHA-256.
- `vtr/postgres/testing/`: a made-up server, and `beside`, which runs a program next to
  it.
- Known hazards: "Nothing on the way is encrypted", "A function can change a connection
  for others", "A view that writes is taken for a read", "Texts look into their answer".
