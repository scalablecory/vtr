# Phase 19: the detail of its long items

Moved word for word from [the plan](../phase-19-web-apis.md).

## quic (guide)

`quic` ([guide](../../libraries/net/quic/USAGE.md)): a client and a server each one
object over today's sockets, streams that a coroutine awaits, storage sized by the
config, and a close reason that says itself. Target example:
examples/quic_target.cpp (new): the thermometer and both clients in forty lines,
with no template argument, no C-style callback and no cast.
- `using driver = quic::driver<vtr::uring::legacy::udp_socket, vtr::exec::executor>;`
  breaks 1: wanted `quic::driver client(socket, loop, datagrams);` over
  `uring::udp_socket`, the throwing form.
- `using storage = quic::connection_storage<4, 4096>;` breaks 1: wanted storage from
  the datagram pool's pages, sized by the config's stream limits, which today must
  agree with it by hand.
- `std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");`
  breaks 2: wanted `invalid_argument` naming the limit, where `connect` says false.
- `// in this coroutine's frame, which the connection and the session alone make 50 KiB.`
  breaks 5: wanted a connection small to hold, its state in its storage.
- `static quic::tls_session* make(void* self, std::size_t i) noexcept {` breaks 1:
  wanted `quic::server server(socket, loop, {.slots = 2, .tls = scfg});`.
- `while (c.poll_event(e)) {` breaks 1: wanted `auto stream = co_await
  connection.open_stream();` and `co_await stream.read_all(answer)`, beside the
  handler.
- `answer.append(reinterpret_cast<const char*>(got.data()), *n);` breaks 1: wanted
  `c.read_text(stream, answer, fin)`.
- `vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));` breaks 2:
  wanted `why.describe()`, "TLS refused by us: bad_certificate".
- "0-RTT, NEW_TOKEN issuance" breaks 4: wanted `client_tls::config{.early_data =
  true}` with a ticket.
- Holds 3: the same connection runs over the harness's lossy link with the TLS
  double, and the driver takes any `io::datagram_socket`.
- Held by the release check: `vtr/quic/connection.hpp config`,
  `vtr/quic/endpoint.hpp endpoint_config`, `tests/adapter_test.cpp`,
  `tests/codec_test.cpp`, `tests/connection_test.cpp`, `tests/endpoint_test.cpp`,
  `tests/misbehaviour_test.cpp`, `tests/protection_test.cpp`,
  `tests/recovery_test.cpp`, `tests/tls_test.cpp`.

## qpack (guide)

`qpack` ([guide](../../libraries/net/qpack/USAGE.md)): a table from one object, buffers
with lengths, a section written whole, streams whose cut instructions and owed
acknowledgments the library keeps, and the blocked-stream limit counted. Target
example: examples/qpack_target.cpp (new): today's three responses in thirty lines,
with a section that arrives early, and no check a copied program can leave out.
- `qpack::dynamic_table::slot slots[table_bytes / 32];` breaks 1: wanted
  `qpack::table_storage<4096> storage;`, not copyable.
- `const std::size_t most = qpack::encoder::max_line_size(name, value);` breaks 5:
  `encode` writes through pointers without lengths. Wanted: spans, and a refusal.
- `std::byte* const start = lines - prefix_used;` breaks 1: the prefix comes last and
  goes first. Wanted: a section writer that returns the whole section.
- `const auto rest = in.subspan(*applied); // a cut instruction` breaks 1: both
  streams leave a cut instruction to the caller. Wanted: the library keeps it, within
  `max_partial` and `max_instruction_size`.
- `if (++held > offered_blocked) {` breaks 5: the decoder does not count blocked
  sections (RFC 9204 2.2.1). Wanted: it counts and refuses the one past the limit.
- `back += browser.decoder.insert_count_increment(to_server + back);` breaks 2:
  wanted one call that writes all the decoder owes.
- "A decoded field may point into the table" breaks 5: wanted fields copied when
  asked, or a generation a debug build checks.
- `const char* in_words(qpack::error why) {` breaks 2: wanted `qpack::describe`, as
  the first shared item has it.
- "The encoder inserts with static name references or literal names only" breaks 4:
  ls-qpack's sections were about half the size from the second response on (11
  octets to 21, on the guide's responses with pylsqpack 1.1.3, part of it the
  guide's choice to keep the request id out). Wanted: inserts with a dynamic name
  reference, and Duplicate.
- Holds 3: the table's size, the blocked streams and the list size are the program's,
  each a value; no OS, no allocation.

## http (guide)

`http` ([guide](../../libraries/net/http/USAGE.md)): a server started from a listener
and a handler, with named body and response types, and a client that fetches a URL
and keeps its answer's head itself. Target example: examples/http_target.cpp (new):
the word counter, the report and the station's two questions in fifty lines, with
no pool sized by hand, no template over unnamed types and no arena for the client.
- `vtr::http::serve(*listener, executor, executor, requests, answers, counter,
  config, stats, connections, stop.token())` breaks 1: wanted
  `http::serve(listener, counter)`, the rest defaulted.
- `vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});`
  breaks 2: wanted the server over `uring::tcp_listener`, the throwing form.
- `template <class Body, class Out> vtr::task<void> stream(const
  vtr::http::request_head& request, Body& body, Out& out)` breaks 2: wanted
  `http::body_reader&` and `http::response_writer&`, types a reader can look up.
- `config.limits.max_body = 1ull << 30;` breaks 3: a body the handler reads itself is
  held to the buffered kind's 64 KiB. Wanted: a limit the handler sets for its own.
- `vtr::alloc::arena heads{memory};` breaks 1: wanted `co_await client.receive()`, the
  head kept by the client until the next request.
- `vtr::to_string(head.error())` breaks 2: a timeout reads `canceled`. Wanted:
  `timed_out`.
- "connection pooling or name resolution (the composition connects the stream)"
  breaks 4: wanted `co_await http::fetch(url)`, with redirects and cookies.
- `bool run_until(Done done)` breaks 3: wanted `http::testing::bench` with
  `talk(request)`, so a test does not write the loop of the world.
- `if (!piece && piece.error() == vtr::io::error::connection_reset) {` breaks 3: a
  cut-off body gets the handler's answer, an empty 200 unless it writes one. Wanted:
  the server's 400 (the sub-item below).
- `config.body_timeout = vtr::time::seconds(600);` breaks 3: one deadline for the
  whole body, spent by a slow handler too. Wanted: a bound on progress beside it.
- `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
  breaks 3: a slow reader is bounded per buffer only. Wanted: a bound on the
  whole response or its progress.
- Holds 5: no example reaches into `detail/`; the cut upload's 400 is written by the
  handler, which the friction above names.

## http3 (guide)

`http3` ([guide](../../libraries/net/http3/USAGE.md)): an HTTP/3 server that is a call
and a certificate, its QUIC endpoint (slots, TLS factory, ALPN, stream counts) made
by the library for HTTP/3.
Target example: examples/http3_target.cpp (new): the station served over HTTP/3 from
a PEM certificate and key, in about fifteen lines, with no QUIC storage, slot,
factory or stream count written by hand, its handler's row writes gathered into
DATA frames, and tested by one call on simulated datagrams.
- `vtr::http3::server<udp_socket, vtr::exec::executor, station> server(` breaks 1:
  wanted `http3::serve(socket, endpoint, handler)`, the rest defaulted.
- `struct slots {` breaks 1: wanted `quic::server_endpoint<4> endpoint(credentials,
  entropy)`.
- `quic_config.max_streams_uni = 4; // the client's control and QPACK streams, one spare`
  breaks 5: wanted the endpoint configured for HTTP/3 by the library.
- `constexpr std::string_view alpn[] = {"h3"}; // what a client asks for to speak HTTP/3`
  breaks 2: wanted the HTTP/3 endpoint offering "h3" itself.
- `std::optional<signer> read_key(const char* path) {` breaks 4: wanted
  `tls::read_key_pem(text)` beside `x509::read_pem`.
- `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
  breaks 4: wanted writes gathered into DATA frames, as `http2`'s response buffer
  gathers them.
- `struct bench {` breaks 1: wanted `http3::testing::ask(handler, requests)`.
- "It is not a client and does not push" breaks 4: wanted `http3::client`, its
  bodies read in pieces.
- `vtr::exec::run(executor, server.serve(endpoint, stop.token()), ring);` breaks 4:
  wanted `serve`'s stop to send GOAWAY, drain the requests begun within a bound and
  close each connection.
- `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
  breaks 4 a second time: wanted a bound on a response's whole time and a limit of
  connections per address in `server_config`.
- Holds 3: the handler kinds, the limits, the heap and `server_connection` for a
  loop of one's own are a type or a field away, and the handler is `http`'s.
