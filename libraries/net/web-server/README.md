# web-server

Status: experimental (0.1.0). Decision 0261 (C).

Names: target `vtr::web-server`, include `<vtr/web/...>`, namespace `vtr::web`.

A web server in your own program: a page or an API beside what else it does. One call
serves a table of `web`'s routes with the program's own objects, on this machine alone
until told otherwise, and ends with Ctrl-C after the last answer. It runs on Linux and
Windows, on a network that a test makes up, and compiles for boards.

- Port 8080, or `web::port`; for other machines with `web::from_everywhere`.
- An orderly end, by Ctrl-C, `kill` or the program's token: nobody new, then the requests
  that are open, then the program.
- Limits at run time: connections, requests, the sizes of a request, and every wait.
- A line for the person at the console: where it serves, which handler failed and why.
- A test calls the API in one line, without a port of the system.
- Another website cannot use a server that is for this machine alone (DNS rebinding).

API: `vtr/web/serve.hpp` (`serve`), `vtr/web/serve_options.hpp` (`port`,
`from_everywhere`, `called`, `limits`, `times`, `tells`, `arenas_from`),
`vtr/web/serve_error.hpp` (`serve_error`); for tests `vtr/web/testing/caller.hpp`
(`web::testing::caller`), over [`network-testing`](../network-testing/README.md)'s network.

Examples: `examples/porch_lamp.cpp` (a lamp with three routes).

Untrusted input: none of its own (requests are parsed by `http`, targets by `uri`, each fuzzed there)

## Files

- `include/vtr/web/serve.hpp`: the call, and what it promises.
- `include/vtr/web/serve_options.hpp`: what it can be told.
- `include/vtr/web/serve_error.hpp`: why it does not start.
- `include/vtr/web/testing/caller.hpp`: calls an API in a test.
- `include/vtr/web/detail/server.hpp`: the listener, the connections, the end.
- `include/vtr/web/detail/serving.hpp`, `src/serving.cpp`: what a server knows of its
  connections, whom it refuses, its lines.

## Ownership, cancellation, allocation

The network and the state objects outlive the call; options are copied, but for the texts
in `web::called` and the memory in `web::arenas_from`. `serve` returns when its last
connection has ended, so nothing of it is left then.

The token, or Ctrl-C, ends it in this order: the listener; connections without a request;
connections with one, after their answer; after `times::last_answers` (5 s) everything
that is left, whose handlers' tokens then say so. Only a handler that waits without its
token can hold the end up longer, and the server says that it waits.

Each connection has a frame, and a receive buffer of `limits::receive_bytes`, from the
default pool and pages; a request takes a response buffer of 4 KiB and an arena, and gives
them back. When there is no memory a request gets 503 at once, or its connection is
closed; a 500, when it was the handler that got none.

### Errors

`serve` throws before it serves: `state_conflict` for a port that is taken or not
allowed, `invalid_argument` for `limits` or `times` that make no sense, and what the
network's `listen` throws. Afterwards nothing that a client does is a failure. What a
handler throws is a 500 to its client, without the text, and a line for the user.

## Limits and frames

A connection that waits takes 12.0 KiB of memory with Clang 20 and 6.4 KiB with GCC 14
(1000 connections to `porch_lamp` on Linux, resident memory before and after); half a KiB
more once it has had a request. Its address space is the 16 KiB buffer more. Up to 16
connections over `limits::connections` are read for a second, so that they get their 503;
the ones after that are closed.

## Known hazards

- **`web::from_everywhere` is everybody.** There is no password and no encryption: who
  reaches the machine reads and uses the server.
- **A GET that changes something can be sent by any website.** A page that somebody on
  this machine opens may send one to 127.0.0.1, though it cannot read the answer; the
  server refuses its other methods. A route that changes something takes PUT, POST or
  DELETE.
- **A handler that computes holds up everybody.** All connections share one thread.

## Not supported

- HTTPS, HTTP/2 and HTTP/3.
- Several threads: a second server on the same port, in a thread of its own.

## Verification

- `web_server_clients_test` (10 cases): clients that are slow, silent or gone, that never
  read, that send a hundred requests in one piece, or no HTTP.
- `web_server_caller_test` (4 cases): `web::testing::caller`.
- `web_server_test` (14 cases), on a network that the test makes up: who is served, names
  that only point here, each limit, failures, lines, a machine without other programs.
- `web_server_end_test` (8 cases): the end with idle, half-sent, running, pipelined and
  streaming requests, and with a handler that takes no notice.
- `web_server_memory_test` (4 cases): each block that a request of each kind takes, refused
  in turn, then all from there on; no page for a buffer; no memory to begin.
- `web_server_system_test` (1 case): the system's sockets, with `web-client`.
- `porch_lamp_runs`: the example, with a taken port and a Ctrl-C.
- `serve_probe.cpp` in `tests/freestanding/`: all of it compiles for 32-bit boards.

## Benchmarks

None yet.
