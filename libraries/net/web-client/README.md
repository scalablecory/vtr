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
- Up to ten redirects, never from https to http; passwords and cookies stay with the
  origin that they are for.
- https is checked against the system's authorities, or the program's, or one certificate
  that a device made for itself.
- A plain connection is kept for the next request.

API: `vtr/web/client.hpp` (`client`, `client_options`, `request_options`, `fields`),
`vtr/web/answer.hpp` (`answer`), `vtr/web/client_error.hpp` (`error`).

Examples: `examples/trains.cpp` (a web service that speaks JSON), `examples/fetch.cpp` (a
body of any length), `examples/report.cpp` (a server with an authority of one's own),
`examples/trains_test.cpp` and `examples/web_client_app_test.cpp` (testing such programs),
`examples/web_client_cost.cpp` (what a request takes).

Untrusted input: none of its own (answers are parsed by `http`, addresses and redirects by `uri`, TLS by `tls` and `x509`, each fuzzed there)
Footprint gate: `web-client_footprint`

## Files

- `include/vtr/web/client.hpp`: the client and its options.
- `include/vtr/web/answer.hpp`, `src/answer.cpp`: the answer.
- `include/vtr/web/client_error.hpp`: why there is none.
- `include/vtr/web/detail/exchange.hpp`: one request, from its address to its end, and the
  connections that are kept.
- `include/vtr/web/detail/open_answer.hpp`: the part of it that every network shares.
- `include/vtr/web/detail/kept_text.hpp`, `src/kept_text.cpp`: a text in the pool's memory.
- `include/vtr/web/detail/place.hpp`, `src/place.cpp`: an address taken apart; which fields
  go along.
- `include/vtr/web/detail/wire.hpp`: a plain or secure connection, and the time, as `http`
  takes them.

## Ownership, cancellation, allocation

The network outlives the client, and the client its answers. A call reads what it is given
until its task has ended. An answer owns its request's memory: an object of the default
pool, one or two pages for texts, and a buffer of 16 KiB while the head or the body comes,
two while a request goes out. https adds the block of `tls-connect`. An idle client holds
up to four plain connections and no buffer; they are closed by a later request or with the
client, for there is no timer.

A token stops a call at every step: the lookup, the connection, the handshake, the head,
and the body in `read` and `text`. The connection is closed then.

### Errors

Everything is thrown as `web::error`; `client.hpp` lists the kinds. After a throw from
`get` there is no answer, and `client::host()` says whom it was at. After one from `read`
the answer keeps its head, and each further `read` throws the same. An answer with another
status than 200, a 404 or a 500, is a value.

## Limits and frames

Ten redirects; four idle connections, none used after 30 seconds; 8 KiB for the address
and fields of a request; 16 KiB for the head of an answer with all 1xx heads before it,
each field counting 32 bytes more; 1 MiB for `text` unless told; 30 seconds for each next
piece of a body unless told. `examples/web_client_cost.cpp` counts the allocations.

## Known hazards

- **An address from a stranger reaches your own network.** The client goes where the
  address and its redirects say, also to 127.0.0.1 or a router. A server that fetches
  addresses for others checks them first, with a resolver of its own.
- **A kept connection trusts its server a little.** Before one is used again the client
  looks whether the server said something unasked. What arrives in the moment between that
  look and the request is taken for the answer: HTTP/1.1 cannot tell them apart, but for a
  408. That server sent the earlier answer too, over plain http.

## Not supported

- HTTP/2, proxies, cookies, compressed answers, the headers of a body in several parts.
- Bodies that are sent in pieces.
- Keeping an https connection for the next request.
- On Windows, https to a site whose authority Windows would have to fetch.

## Verification

- `web_client_test` (26 cases), against a server on the loopback interface: requests as
  they go out, that an answer does not outlive its network, addresses, methods and fields
  that are refused, bodies in each framing, limits, each failure and its text, a stop and
  the time limit at each step, connections that are kept.
- `web_client_redirect_test` (11 cases): which are followed and how, and what does not go to
  another origin.
- `web_client_https_test` (6 cases): certificates that are refused, a network without
  authorities, one certificate that is trusted alone, and never over http.
- `web_client_unasked_test` (7 cases): a server that says more than it was asked, sends
  heads or bits of a chunk without end, and connections that are too old.
- `web_client_made_up_test` (13 cases): the client on `network-testing`'s network, against
  its web server: certificates, silence, cut answers, dates, and a machine whose cable is
  out.
- `web_client_memory_test` (2 cases): each size of block refused in turn; no socket left.
- `network_probe.cpp` in `tests/freestanding/`: all of it compiles for 32-bit boards.
- `trains_runs`, `fetch_runs`, `report_runs`: the examples against servers of Python and
  OpenSSL, by name, with an authority that the system there trusts, or does not.
- `trains_test_runs`, `web_client_app_test_runs`, `web_client_cost_runs`: the other
  examples.
- Mutations: `tests/mutations.json`.

## Benchmarks

`web_client_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-26, linux-clang,
`tools/bench/collect.py --runs 3`, under the measurement lock, 1-minute load 0.60 to
0.71). Client and server share one thread, so each number holds both:

| a page | time |
|---|---|
| over the connection that was kept | 16.8 µs |
| over a new connection | 83.1 µs |
| over https, on a new connection | 2.19 ms |
