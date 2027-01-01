# web-client

Status: experimental (0.1.0). Decision 0261 (B).

Names: target `vtr::web-client`, include `<vtr/web/...>`, namespace `vtr::web`.

Asks a web server by its address, for a program that uses a web service or loads a file.
It is made from a network in one line and does what a person means by an address: names,
https, redirects. It is one request and one answer over HTTP/1.1, and no browser: it keeps
no cookies and unpacks nothing. It runs on Linux and Windows.

[USAGE.md](USAGE.md) shows it in use.

- `get`, `post`, and `request` with any other method; fields of the program's own.
- One time limit for everything until the head of the answer; a token stops every step.
- The answer: status, fields, its body as one text with a limit or in pieces.
- What is sent: a text, a file, or whatever a class of the program's own gives piece by
  piece.
- Up to ten redirects, never from https to http; passwords and cookies stay with the
  origin that they are for.
- https is checked against the system's authorities, or the program's, or one certificate
  that a device made for itself.
- A connection, plain or secure, is kept for the next request to the same server.

API: `vtr/web/client.hpp` (`client`, `client_options`, `request_options`, `fields`),
`vtr/web/answer.hpp` (`answer`), `vtr/web/body.hpp` (`piece_source`),
`vtr/web/file.hpp` (`file`, `file_error`), `vtr/web/client_error.hpp` (`error`).

Examples: `examples/trains.cpp` (a web service that speaks JSON), `examples/fetch.cpp` (a
body of any length), `examples/upload.cpp` (a file of any length, sent),
`examples/report.cpp` (a server with an authority of one's own),
`examples/trains_test.cpp` and `examples/web_client_app_test.cpp` (testing such programs),
`examples/web_client_cost.cpp` (what a request takes).

Untrusted input: none of its own (answers are parsed by `http`, addresses and redirects by `uri`, TLS by `tls` and `x509`, each fuzzed there)
Footprint gate: `web-client_footprint`

## Files

- `include/vtr/web/client.hpp`: the client and its options.
- `include/vtr/web/answer.hpp`, `src/answer.cpp`: the answer.
- `include/vtr/web/client_error.hpp`: why there is none.
- `include/vtr/web/body.hpp`: what a request sends, whole or in pieces.
- `include/vtr/web/file.hpp`: a file as that, for programs with an operating system.
- `include/vtr/web/detail/exchange.hpp`: one request, from its address to its end.
- `include/vtr/web/detail/kept.hpp`: the connections that are kept, and for how long.
- `include/vtr/web/detail/open_answer.hpp`: the part of it that every network shares.
- `include/vtr/web/detail/kept_text.hpp`, `src/kept_text.cpp`: a text in the pool's memory.
- `include/vtr/web/detail/place.hpp`, `src/place.cpp`: an address taken apart; which fields
  go along.
- `include/vtr/web/detail/wire.hpp`: a plain or secure connection, and the time, as `http`
  takes them.

## Ownership, cancellation, allocation

The network outlives the client, and the client its answers: one that outlives it ends the
program, with a line that says so. A call reads what it is given until its task has ended.
An answer owns its request's memory: an object of the default pool, one or two pages for
texts, and a buffer of 16 KiB while the head or the body comes, two while a request goes
out, three while a body over 16 KiB or one in pieces does. https adds the block of
`tls-connect`.

A body in pieces is asked for the next one when the network has taken the last. A
`web::file` reads the disk in the loop: the program's other tasks wait for each piece of
16 KiB.

Between two requests the client holds, for each kept connection, a socket and a small
block, and the block of `tls-connect` for a secure one. An answer whose last 16 KiB or
less the program did not read stays whole with its connection, about 100 KiB with https.
Their number has no limit: it is that of the requests which were under way at once, or of
the servers asked in 90 seconds. When the machine has no socket or memory for a new
connection, all that are kept are closed and it is tried again. A timer of the loop closes
each when its time is over; it does not keep a program running that has nothing else to
do. A secure connection that is closed may hold its block for a second more, until its
goodbye is out. Two clients share nothing.

A token stops a call at every step: the lookup, the connection, the handshake, the head,
and the body in `read` and `text`. The connection is closed then. The `read` of a body of
the program's own is waited for; it is given the token when it takes one.

### Errors

Everything is thrown as `web::error`; `client.hpp` lists the kinds. After a throw from
`get` there is no answer, and `client::host()` says whom it was at. After one from `read`
the answer keeps its head, and each further `read` throws the same. An answer with another
status than 200, a 404 or a 500, is a value.

What a server may have acted on, a request with a body or with a method that is not
harmless, is sent once. When the connection or this machine's memory fails after it was on
its way, `maybe_done` or `timed_out` is thrown. An answer that makes no sense, or a server
to which a redirect leads and that is not trusted, keeps its own error, and then too
nobody knows whether it was done.

A server that answers before it has all of a body over 16 KiB, or of one in pieces, is
heard. After a status of 400 or more nothing further is sent to it and the connection is
closed (RFC 9112 9.5); the answer is a value as any other. A yes, or a redirect that wants
a GET, from a server that then does not take the rest is `maybe_done`, as it may have kept
a part for the whole. What a body's `read`, `size` or `rewind` throws passes through as it
is, and a `web::file` throws `web::file_error`. One that ends before the size it gave is
`body_too_short`, an `io_failure`. After these the server has only a part, and can tell.

## Limits and frames

Ten redirects; 8 KiB for the address and fields of a request; 16 KiB for the head of an
answer, and for each 1xx head before it, each field counting 32 bytes more; 1 MiB for `text`
unless told; 30 seconds for each next piece of a body unless told, whichever way it goes.
A request has 30 seconds in all unless told; one whose body goes out in pieces has them
for the way to the server and again for the answer, and none for the body.
`examples/web_client_cost.cpp` counts the allocations.

A connection is kept until 90 seconds after its last request began (`keep_for`), or for
the time in the server's `Keep-Alive` field less a second when that is shorter, ten
minutes in all, and no longer than its certificate is good. What is sent once goes over it
only within a second, or within the time of that field. The time that the machine slept
counts, by the time of day. A connection is not kept after an answer that ends with it or
came over HTTP/1.0, one with more behind it than it said, one after which the server did
not take the whole request, a 204 that names a body, or a body left unread that is chunked
or over 16 KiB. The rest of shorter ones is waited for 100 ms.

## Known hazards

- **An address from a stranger reaches your own network.** The client goes where the
  address and its redirects say, also to 127.0.0.1 or a router. A server that fetches
  addresses for others checks them first, with a resolver of its own.
- **A kept connection trusts its server a little.** Before one is used again the client
  looks whether the server said something unasked. What arrives in the moment between that
  look and the request is taken for the answer: HTTP/1.1 cannot tell them apart, but for
  a 408. With https only the server that sent the earlier answer can do it; with plain
  http also whoever can write into its connection. A server that wrongly sends a body
  behind its answer to a HEAD, a moment later than the head, spoils a request that follows
  at once: `.keep_for = 0` for that one.

## Not supported

- HTTP/2, proxies, cookies, compressed answers, the headers of a body in several parts.
- A server that sends a long answer while it still reads a long request, as one that
  converts a file: both wait for each other, until a limit ends it.
- On Windows, https to a site whose authority Windows would have to fetch.

## Verification

- `web_client_test` (27 cases), against a server on the loopback interface: requests as
  they go out, that an answer does not outlive its network, addresses, methods and fields
  that are refused, bodies in each framing, limits, each failure and its text, a stop and
  the time limit at each step.
- `web_client_kept_test` (25 cases), plain and secure: which request goes over which
  connection, for how long one is kept, how it ends, and what is never sent twice.
- `web_client_body_test` (21 cases), plain and secure: bodies in pieces with and without a
  size, their limits and failures, and a server that answers in the middle of one, which
  gets nothing behind the part that it has.
- `web_client_file_test` (7 cases): files of the disk, one that is cut off meanwhile, and
  on Linux a pipe.
- `web_client_redirect_test` (11 cases): which are followed and how, and what does not go to
  another origin.
- `web_client_https_test` (6 cases): certificates that are refused, a network without
  authorities, one certificate that is trusted alone, and never over http.
- `web_client_unasked_test` (5 cases): a server that says more than it was asked, or sends
  heads or bits of a chunk without end.
- `web_client_made_up_test` (14 cases): the client on `network-testing`'s network, against
  its web server: certificates, silence, cut answers, dates, a machine whose cable is
  out, and that https asks what the processor has for AES.
- `web_client_memory_test` (3 cases): each size of block refused in turn, before a request
  is out and after; no socket left.
- `network_probe.cpp` in `tests/freestanding/`: all of it compiles for 32-bit boards.
- `trains_runs`, `fetch_runs`, `upload_runs`, `report_runs`: the examples against servers
  of Python and OpenSSL, by name, with an authority that the system there trusts, or does
  not.
- `trains_test_runs`, `web_client_app_test_runs`, `web_client_cost_runs`: the other
  examples.
- Mutations: `tests/mutations.json`.

## Benchmarks

`web_client_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-28, linux-clang,
`tools/bench/collect.py --runs 3`, under the measurement lock, 1-minute load 0.96 to
1.04). Client and server share one thread, so each number holds both. Those over https
were taken with portable AES on both sides; the client has used the processor's
instructions since 2026-12-29:

| a page | time |
|---|---|
| over the connection that was kept | 17.1 µs |
| over a new connection | 82.0 µs |
| over https, on the connection that was kept | 46.5 µs |
| over https, on a new connection | 2.15 ms |
