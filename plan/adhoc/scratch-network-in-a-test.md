# Scratch: the finished network in a test (0261, slice 3)

Removed before the report. The brief is in `build/brief.md`.

The scope, as decision 0261 has it: slice 3 is "E", and at its end a visitor runs "`trains`
against an expired certificate and a server that hangs". E: "**User:** who has written one
of these programs and wants to see it fail at their desk." "**What it knows:** the bad days
that real servers have, and an authority that the office's network trusts and nobody else."
"**Memory:** a test's only. The web server is no part of `net-config-testing`, so that a
test of DHCP links no TLS." "**Not twice:** 12i's B2 tests a server's own routes; this is
for a client."

## Shape

- New component `network-testing` (hosted only, in libraries/net), beside
  `network` as `net-config-testing` is beside `net-config`. Nothing depends on it but tests.
  - `net::testing::made_up_network`: a `net::network` over `sim::stream` and
    `sim::datagram_socket`; names, a date, a cable, authorities. `net::run(net, program)`.
  - `net::testing::server`: a name, a port and a list of steps for each connection.
  - `web::testing::server`: an origin (`https://trains.example`), answers by path, bad days.
- Not the `office` of the record: the native stack does not reach itself (the contract
  suite needs that), and an application's test would compile and link the whole stack. The
  office becomes a network with slice 5's `net::machine`.
- The servers run on an executor of their own, which the network's `poll` drives: so
  `net::run` ends when the program does, and a program that waits for ever is told.
- `simulation`: a cable that can be out, for streams (a delivery is held until it is in).

## Order

1. `.local`: `dns::connect_status::local_name`, up to `web::error::local_name`.
2. The network and its contract suite; then the steps; then the web server; `trains`.
3. web-client's own bad servers onto the steps where shorter.
4. Guides, README, CHANGELOG, plan. Mutations, fuzz none (no parser of a stranger's
   bytes), gate.

## Questions of `protocols.md`, for a test's network

- The program does what it likes: a loop without waiting, a wait without end, a task left
  behind, a stream that outlives its server: each ends with a text, never a hang.
- A server's list ends: the connection stays open and silent.
- A step waits for bytes that never come: it waits, and the text of a stall names it.
- The clock: starts at a fixed date, inside the certificates' dates; a test moves it.
