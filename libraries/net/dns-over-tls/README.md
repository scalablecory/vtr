# dns-over-tls

Status: experimental (0.1.0). Decision 0284.

Names: target `vtr::dns-over-tls`, include `<vtr/dns/...>`, namespace `vtr::dns`.

A network on which names are looked up in private: over DNS over TLS (RFC 7858), from name
servers that prove who they are. A program keeps its calls and is given this network in
the place of its own:

```cpp
dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}});
web::client web(net);
```

- `web::client`, `tls::connect`, `ntp::ask` and `net.resolver()` then ask those servers.
- Never in the clear: when no server can be had a lookup fails, and `what()` says why.
- One connection to a server for all lookups, begun by the first and closed after 10 s
  without an answer.
- A dead connection costs one wait of 2 s: the question is then asked on a second one too.
- The same line on Linux, on Windows, on a machine without an operating system, whose
  first lookup waits for the machine's address, and in a test.

[USAGE.md](USAGE.md) shows it in use.

API:
- `vtr/dns/over_tls.hpp` (`over_tls`, `tls_server`, `over_tls_options`)
- `vtr/dns/privacy_error.hpp` (`privacy_error`, `no_private_names`, `server_list_error`)
- `vtr/dns/kept_connections.hpp` (`kept_connections`, `stream_opener`, `unreachable`): the
  connections alone, for a `dns::resolver` and any stream that is secret

Example: `examples/clinic.cpp` (a web page whose name is looked up in private),
`examples/pill_box.cpp` (a device without a clock), `examples/check_names.cpp` (many names
over a stream of one's own).

Untrusted input: what a server puts on the stream, read by `dns`'s `question_stream`; fuzzed by `dns_question_stream_fuzz`.
Footprint gate: `dns-over-tls_footprint`
Compliance matrices (`research/protocols/compliance/`): `rfc7766.md`, `rfc7858.md`.

## Files
- `include/vtr/dns/over_tls.hpp`: the network; `detail/private_names.hpp`: its servers,
  how a connection to one is opened, and its resolver.
- `include/vtr/dns/privacy_error.hpp`: why names could not be looked up, and the wrong
  lists of servers.
- `include/vtr/dns/kept_connections.hpp`: the connections and their questions, with the
  table of what ends one.
- `tests/name_servers.hpp`: name servers in the clear that a test tells how to behave. One
  over TLS is `network-testing`'s `dns::testing::private_server`.

## Ownership, cancellation, allocation
`over_tls` keeps a reference to the network below, which outlives it, and copies the texts
of its servers. It outlives what is made from it. `kept_connections` owns its connections,
and each is a detached coroutine that it may destroy whenever that waits. So the opener's
stream must not touch a buffer once the read or write that had it was destroyed:
`tls::secure_stream` does not. A lookup owns its question alone. One that is stopped gives
the question up, and the connection goes on. No lookup may be under way when the object
goes.

A connection is about 3 KiB, and that and the frames of its coroutine come from
`alloc::default_pool`; `tls-connect`'s block for its stream is 64 KiB of pages. A lookup
allocates its frames.

### Errors
- `over_tls`'s constructor throws `invalid_argument` (`server_list_error`) for a wrong
  server; `state_conflict` (`tls::connect_error`: `no_authorities`, `no_clock`) when
  neither the options nor the network has what a certificate is checked with; `io_failure`
  without random numbers. Nothing was sent.
- A lookup throws nothing but `out_of_space` for its frame, and ends with a `dns::status`.
  What connects by a name (`net::connect`, and all over it) throws a `privacy_error` when
  no server could be asked; `no_private_names(e)` is true for that alone.
- `kept_connections` throws nothing at a lookup. A question fails at once
  (`server_failure`) when its server cannot be had, and `trouble()` then has the code and
  domain of what the opener threw. Without memory for a connection it is `no_resources`;
  when the memory runs out later, while the connection is opened, the server counts as one
  that cannot be had, for `no_space`.

## Limits and frames
- 1 to 3 servers, 2 connections to each, answers of 2,048 bytes with their length; a
  longer one fails its question, and the connection goes on.
- 10 s to open a connection, and 10 s without an answer before it is closed.
- A server that cannot be had is left alone for 1 s, doubling to 10 s.
- A server that takes the connection and never answers fails a lookup after 10 s, two of
  them after 20 s. Two servers of which each has a dead connection cost about 9 s.

## Known hazards
- **The addresses are not hidden.** Whoever is on the way sees which addresses a program
  connects to, and most TLS servers' names, which a client says in the clear.
- **A certificate is checked when the connection is opened.** One that is used without a
  pause stays open past the certificate's last day.
- **NTP is not authenticated.** On a machine without a clock of its own, whoever forges
  the time server's answer chooses the day on which certificates are checked, and so
  brings back an expired one whose key was stolen.
- **Out of memory while a connection is closed ends the program:** `tls-stream` cannot
  begin its goodbye then (TSM-1 in `plan/reviews/2026-12-26-tls-stream-out-of-memory.md`,
  with a patch). Every TLS connection has this.
- **`kept_connections`: the opener decides what is secret.** Questions are padded, which
  RFC 7830 6 allows on an encrypted connection alone, and nothing here can see whether it
  is one. `over_tls`'s own opener has no other.
- **A name at whose question the server always hangs up** also fails the names asked
  beside it at that moment. No server is known to do so.

## Not supported
Falling back to a server in the clear: a program that wants names at any price uses its
own network. Session resumption: each connection has a whole handshake. Raw public keys as
RFC 7858 4.2 pins them; `.exactly` takes one certificate. A server found by its name.
DNSSEC. DNS over HTTPS and QUIC.

## Verification
`dns_over_tls_test` (17 cases) runs programs on a made-up network whose own name servers
are silent: each finished call that takes a name, what reaches `main` for each way in
which a server cannot be had, a clock that is not set, the hosts file, wrong lists of
servers, that AES asks what the processor has, and that a server's socket holds what the
network below is asked to hold. `dns_over_tls_connections_test` (24
cases) has servers that answer late, in another order, in pieces, too long, not at all or
to what nobody asked, that hang up, read nothing or are not there, and 300 random evenings
with two of them, after each of which all is well again. `dns_over_tls_memory_test` (1
case) refuses the memory for each part of a connection. `dns_over_tls_secure_test` (3
cases) runs over TLS: one connection for several questions, a goodbye whichever way it
ends, a certificate for another name, and an owner that goes at any moment.
`dns_over_tls_office_test` (3 cases) runs on the native stack: 20 evenings on a cable that
loses frames, on which names have the same addresses as in the clear and port 53 hears of
none, and a machine whose address is late or never comes. `clinic_runs` asks OpenSSL
(Python's `ssl`) in front of dnsmasq, in a network namespace, and counts what is asked in
the clear beside it. Mutations: `tests/mutations.json`.

## Benchmarks
A lookup over a connection that is there, and one with a handshake and a goodbye: not
measured yet, waits for a quiet machine.
`tools/check.py build -p linux-clang dns_over_tls_bench`, then
`tools/perf/lock.py run -- build/linux-clang/vtr/dns-over-tls/dns_over_tls_bench`.
