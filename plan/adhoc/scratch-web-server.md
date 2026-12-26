# Scratch: slice 4 of 0261, web::serve

Goes away before the report. The brief is in build/brief.md of the worktree.

## Design

- New: libraries/net/web-server, namespace `vtr::web`, `<vtr/web/serve.hpp>`:
  `task<void> serve<Api>(net, state..., options..., stop)`. Options are types.
- `http`'s stop cuts what is being sent (`connection::send` links it). So each connection has
  a cancel source of its own, and a stream and a handler of ours around `http`'s connection
  that know whether a request is under way. At the stop: the listener closes; a connection
  between requests ends at once; one with a request answers it and then ends; an events
  stream ends at once; after a grace everything left is cut.
- Admission is `io::accept_loop` with a policy of ours. `serve` returns when every
  connection has gone, also when it throws.
- Ctrl-C is the network's, as an extra that the concept does not ask for: `net::ctrl_c`
  over `ctrl_c_type` of the system's networks and of the made-up one. The second press ends
  the program at once. A handler that the program has set stays.
- The line it prints goes through the network as well (`say`), so a test can read it.
- On this machine only: a request whose Host is another name is refused, or any website
  could reach it by a name that points to 127.0.0.1 (DNS rebinding).
- https: one port speaks one protocol. Key and certificate in one record with a checksum.

## Questions for whatever talks to a peer (tests)

- silent client: idle 30 s, head 10 s (`http`). Never reads: write limit 30 s.
- a drip of bytes: the head's limit is absolute.
- stop while: idle, half a head, half a body, a handler waits, an answer is being sent, an
  events stream, a handshake.
- accept fails: no descriptor, no memory, anything else: waits. A handler throws: 500.

## Order

1. [ ] plain HTTP  2. [ ] the end  3. [ ] limits  4. [ ] contract and web::testing
5. [ ] https, kept_in, one exact certificate  6. [ ] guide, bench, footprint, fuzz
