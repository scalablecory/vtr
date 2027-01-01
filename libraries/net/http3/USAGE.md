# http3: HTTP/3 for a server, the same handler as HTTP/1.1 and HTTP/2

On a phone that walks from one network to another, or a link that loses one packet in
twenty, HTTP over TCP stalls: one lost segment holds back every request on the connection
behind it, and a new address is a new connection. HTTP/3 (RFC 9114) carries each request
on a QUIC stream of its own over UDP, so a loss holds back only its stream, and the
connection outlives a change of address. This library is HTTP/3's server: the frames,
QPACK's field compression through [`qpack`](../qpack/USAGE.md), and a server over
[`quic`](../quic/USAGE.md) that runs the handler [`http`](../http/USAGE.md) and
[`http2`](../http2/USAGE.md) run, its bodies read and written in pieces as the client
takes them.

**On an ordinary computer, look elsewhere first.** nginx, Caddy or a proxy in front of a
program speak HTTP/3 to browsers with years of outside use, and ngtcp2 with nghttp3 (what
the curl below is built on), quiche, lsquic and MsQuic are the libraries to build one on.
None was compared here. This library is a server only (no client but a test one, no server
push), and a browser finds HTTP/3 by an `Alt-Svc` header from an HTTPS server over TCP,
which this library does not serve: `platforms/web-host`'s `web::h3` option serves both.
Take it where those cannot go: the same server in an image with no operating system, one
core, its memory from a heap you give it, and one handler for all three versions of HTTP.

## A first program

A weather station's reading and its log, served over HTTP/3 on io_uring's UDP sockets with
TLS 1.3, from a certificate and key on the command line:

<!-- example: examples/http3_first.cpp -->
```cpp
// A weather station (station.hpp) served over HTTP/3 on the loopback address: QUIC on an
// io_uring UDP socket, TLS 1.3 with the certificate and key you give it, and http's
// streaming handler on each request.
// Usage: http3_first CHAIN.pem KEY [PORT] (KEY: the P-256 private key's 32 bytes; PORT 0: any
// free one; 8443 if not given); ends with Ctrl-C. Try:
//   curl --http3-only --cacert CHAIN.pem https://localhost:8443/reading
#include "station.hpp"
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/x509/pem.hpp>

namespace quic = vtr::quic;
using signer = vtr::crypto::ecdsa_p256_sha256::signer;
using server_tls = quic::tls_server_session<vtr::tls::default_provider, signer>;
using udp_socket = vtr::uring::legacy::udp_socket;

// What one QUIC connection holds while it lives: 16 streams (a client's 8 requests, its
// control and QPACK streams, our three), 8 KiB each way per stream, 4 KiB of handshake
// data per level (the certificate chain must fit in it), 64 packets in flight; and the TLS
// session of its handshake. A slot whose client vanished is free again after QUIC's idle
// timeout (30 s).
struct slot {
  quic::connection_storage<16, 8192, 4096, 64> storage;
  quic::connection connection{storage.memory()};
  std::optional<server_tls> tls;
};
constexpr std::size_t most_connections = 4; // clients served at once

// The endpoint's connections, and the factory that gives each a fresh TLS handshake.
struct slots {
  std::array<slot, most_connections> each;
  std::array<quic::connection*, most_connections> connections{};
  const server_tls::config* tls_config = nullptr;
  slots() {
    for (std::size_t i = 0; i < each.size(); ++i)
      connections[i] = &each[i].connection;
  }
  static quic::tls_session* make(void* self, std::size_t i) noexcept {
    slot& s = static_cast<slots*>(self)->each[i];
    s.tls.emplace(*static_cast<slots*>(self)->tls_config);
    return &*s.tls;
  }
};

// The time the TLS session reads (its tickets' ages).
struct wall_clock {
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
  }
};

std::optional<std::string> read_text(const char* path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// The private key from a file of its 32 bytes, read without a stdio buffer into a secret.
std::optional<signer> read_key(const char* path) {
  std::FILE* file = std::fopen(path, "rb");
  if (file == nullptr)
    return std::nullopt;
  (void)std::setvbuf(file, nullptr, _IONBF, 0); // fails only after a read: none yet
  vtr::crypto::secret<33> raw;                  // one more, to tell a longer file
  const std::size_t n = std::fread(raw.data(), 1, raw.size(), file);
  (void)std::fclose(file); // read only: nothing is lost
  if (n != 32)
    return std::nullopt;
  auto key = signer::from_private(raw.view().first<32>());
  if (!key)
    return std::nullopt;
  return std::move(*key);
}

int main(int argc, char** argv) {
  if (argc < 3 || argc > 4) {
    std::println(stderr, "usage: http3_first CHAIN.pem KEY [PORT]");
    return 2;
  }
  std::uint16_t port = 8443;
  if (argc == 4) {
    const char* end = argv[3] + std::strlen(argv[3]);
    const auto [last, ec] = std::from_chars(argv[3], end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[3]);
      return 2;
    }
  }
  const std::optional<std::string> pem = read_text(argv[1]);
  if (!pem) {
    std::println(stderr, "{} cannot be read", argv[1]);
    return 2;
  }
  auto chain = vtr::x509::read_pem(*pem); // the leaf first, then each issuer
  if (!chain) {
    std::println(stderr, "{}: {}", argv[1], vtr::x509::describe(chain.error()));
    return 2;
  }
  std::optional<signer> key = read_key(argv[2]);
  if (!key) {
    std::println(stderr, "{}: not the 32 bytes of a P-256 private key", argv[2]);
    return 2;
  }

  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  auto socket =
      vtr::uring::legacy::bind(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!socket) {
    std::println(stderr, "cannot bind UDP port {}", port);
    return 1;
  }

  // Secrets from the system: QUIC's reset key and connection IDs, the handshakes' randomness.
  vtr::random::getrandom_source entropy;
  std::array<std::byte, 32> reset_key{};
  auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  if (!entropy.fill(reset_key) || !random) {
    std::println(stderr, "no entropy");
    return 1;
  }
  wall_clock clock;
  constexpr std::string_view alpn[] = {"h3"}; // what a client asks for to speak HTTP/3
  server_tls::config tls_config{.random = *random,
                                .clock = vtr::tls::clock_ref(clock),
                                .certificates = chain->encoded(),
                                .key = *key};
  tls_config.alpn = alpn;
  // What the processor has for AES, told to TLS and to QUIC: portable code is much slower.
  tls_config.cpu = vtr::net::system_network::crypto_features();
  // A long answer's stream borrows a larger send ring while it has more to send.
  vtr::paged_buffer_pool<> send_rings{32768};
  quic::config quic_config{.entropy = vtr::random::entropy_ref(entropy), .static_key = reset_key};
  quic_config.cpu = tls_config.cpu;
  quic_config.max_streams_bidi = 8; // requests at once on one connection
  quic_config.max_streams_uni = 4;  // the client's control and QPACK streams, one spare
  quic_config.send_rings = &send_rings;
  auto connections = std::make_unique<slots>(); // 1.4 MiB, held from the start: on the heap
  connections->tls_config = &tls_config;
  quic::endpoint endpoint(
      quic::endpoint_config{.connection = quic_config, .tls = {connections.get(), &slots::make}},
      connections->connections);

  vtr::uring::monotonic_clock monotonic;
  vtr::exec::executor executor{vtr::time::clock_ref(monotonic)};
  vtr::paged_buffer_pool<> datagrams{2048}; // each holds one datagram whole
  vtr::paged_buffer_pool<> answers{4096};   // here only for the answer of a handler that threw
  vtr::alloc::page_supply memory;           // the heap: HTTP/3 state, each request's arena
  station handler;
  const vtr::http3::server_config config{.server_name = "station"};
  vtr::http3::server_stats stats;
  quic::driver_stats driver_stats;
  vtr::http3::server<udp_socket, vtr::exec::executor, station> server(
      *socket, executor, datagrams, answers, handler, memory, config, stats, driver_stats);
  std::println("h3://localhost:{}", socket->local_endpoint().port());
  std::fflush(stdout);
  vtr::io::cancel_source stop;
  vtr::exec::run(executor, server.serve(endpoint, stop.token()), ring);
  return 0;
}
```

The handler is `http2`'s guide's, unchanged: `http`'s streaming kind, its `Body` and `Out`
each server's own types, so the log is written a row at a time as the client takes it.
`station.hpp` includes `<vtr/http/server.hpp>` (the request's head, the handler kinds) and
`<vtr/coro/task.hpp>` (`vtr::task`); `out.write` is awaited and gives `bool`,
`out.status`, `out.content_type` and `out.add_field` are the response's head, which goes
with the first write or the end. `http`'s guide shows the other kinds of handler, a plain
function or an awaited one, which this server runs too.

<!-- example: examples/station.hpp#station -->
```cpp
struct station {
  static constexpr std::uint64_t most_rows = 1'000'000; // a stranger chooses the number

  // The number after "/log?rows=" in `target`, if it is one.
  static std::optional<std::uint64_t> rows_asked(std::string_view target) {
    constexpr std::string_view prefix = "/log?rows=";
    if (!target.starts_with(prefix))
      return std::nullopt;
    const std::string_view digits = target.substr(prefix.size());
    std::uint64_t rows = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), rows);
    if (ec != std::errc{} || end != digits.data() + digits.size() || rows > most_rows)
      return std::nullopt;
    return rows;
  }

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const bool head = request.method == "HEAD"; // the fields alone: the server drops a body
    if (!head && request.method != "GET") {
      out.status = 405;
      (void)out.add_field("allow", "GET, HEAD"); // false only for a name or value HTTP refuses
      co_return;
    }
    if (request.target == "/reading") {
      // False: the client reset the stream or went, or no memory was left for the response.
      (void)co_await out.write("21.4 C, 48 %, 1013 hPa\n");
      co_return;
    }
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    if (!rows) {
      out.status = 404;
      (void)co_await out.write("ask for /reading or /log?rows=N, N up to 1000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    if (head)
      co_return;
    for (std::uint64_t row = 0; row < *rows; ++row) {
      char line[48];
      const int n = std::snprintf(
          line, sizeof line, "%llu,%llu.%llu\n", static_cast<unsigned long long>(row),
          static_cast<unsigned long long>(15 + row % 10), static_cast<unsigned long long>(row % 7));
      // Waits while the server holds more of this response than it lets wait (the client's
      // flow control holds it back); false once the client has reset the stream or gone,
      // has taken nothing for `write_timeout`, or no memory was left for the response.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        co_return;
    }
  }
};
```

Asked with curl 8.24 built with HTTP/3 (`--http3-only`; the curl of most systems has no
HTTP/3, `tools/interop/fetch-curl-h3.sh` builds one), which trusts the authority that
signed the certificate (`--cacert`):

<!-- output: examples/http3_first.out -->
```text
GET /reading
  21.4 C, 48 %, 1013 hPa
  3 200 text/plain; charset=utf-8 23 bytes
GET /log?rows=3
  0,15.0
  1,16.1
  2,17.2
  3 200 text/csv 21 bytes
GET /log?rows=100000
  3 200 text/csv 1088890 bytes
  every row as written: yes
GET /log?rows=1000000 and /reading at once, on one connection
  the log: 11888890 bytes
  the reading ended first: yes
  connections opened: 1
GET /log?rows=many
  404
POST /reading
  405 allow: GET, HEAD
HEAD /log?rows=1000000
  3 200 text/csv 0 bytes
GET /reading, not trusting the authority
  curl exit 60: certificate refused
```

The log of a hundred thousand rows comes back as written, byte for byte the log that
`http2`'s guide serves. On one connection the reading, asked together with the log of a
million rows, ends first: each request is a stream with its own flow control, and a stream
waits only for its own bytes. HEAD gets the fields alone, without the handler writing a
row. A client that does not trust the certificate gets no answer at all: curl refuses the
handshake (exit 60) before a request is sent. What a handler writes goes at the
connection's next turn, when this handler and those ready before it wait for something.
One that computes for long without waiting says `co_await out.flush()` before it: that
returns true when the packets with all that was written are with the socket.

What it costs. The four connection slots are held from the start, each 369,552 bytes with
GCC 14 for this program: a QUIC connection's storage (16 streams' rings of 8 KiB each way,
its packets in flight), the connection, and the TLS session of its handshake. A fifth
client, while all four are taken, is sent a Retry; coming back with its token, it takes
the slot of a handshake not yet validated if there is one, else it is refused
(CONNECTION_REFUSED) and curl ends at once (exit 56). When ten asked at once for the long
log, eight were served (four after the first four ended) and two were refused. A client
that vanishes holds its slot for at most QUIC's idle timeout (30 s, or the client's if
shorter), one that vanishes in its handshake for `handshake_timeout` (10 s). Each
connection takes from `memory`'s heap a session record and, at its handshake, QPACK's
tables and records in one block; each request two records (the connection's and the
server's) and an arena with its head, and a 4096-octet piece buffer from it when the
handler reads a body; each response its queue, which a streaming write fills with the
whole write, then waits while it is over `write_window` (32 KiB): one write of a megabyte
is a megabyte on the heap. A streaming request runs as a task whose frame comes from the
default frame pool: 1744 bytes with Clang 20, the handler's and its writes' frames inside
it; 800 bytes with GCC 14, beside the handler's own and frames of 120 and 272 bytes for
each `out.write`, taken and given back. A buffered handler runs no task. `answers` lends a
buffer only to a buffered or awaited handler, or to the answer of a streaming one that
threw. Each `out.write` is a DATA frame of its own: each of the log's rows, of seven to
twelve octets, carries a frame header of two. How fast it serves has not been measured
yet, beside `http2` or alone.

Link `vtr::http3` (which brings `quic`, `qpack`, TLS and its cryptography) and
`vtr::http`, and for the program as it stands `vtr::uring` (the sockets), `vtr::executor`,
`vtr::pools`, `vtr::random-linux` (`getrandom`) and `vtr::x509` (the PEM reader). It
listens on the loopback address; `vtr::io::ipv4_address::any()` in its place serves every
interface.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Drive it from a loop of your own

Under `server` is `server_connection`: HTTP/3 on one QUIC connection, with no executor, no
timer and no coroutine. A program that drives QUIC itself (a loop over a socket, an
interrupt, a test) hands it each of the connection's events and polls it for requests. It
answers one request whole, and the other in steps:

<!-- example: examples/http3_connection.cpp#loop -->
```cpp
counting count;
const bool finished = link.run_until([&] {
  // The server's side of one turn: QUIC's events in, requests out, answers back.
  vtr::quic::event e;
  while (link.server.poll_event(e))
    h3.on_quic_event(e);
  http3::event ev;
  while (h3.poll(ev)) {
    if (ev.kind == http3::event_kind::reset) { // the client reset a request still ours
      h3.release(ev.stream);
      if (count.asked && ev.stream == count.stream)
        count.done = true;
      continue;
    }
    if (ev.kind != http3::event_kind::request)
      continue; // closed: nothing more comes
    const vtr::http::request_head& head = *h3.request_head(ev.stream);
    std::printf("%.*s %.*s\n", static_cast<int>(head.method.size()), head.method.data(),
                static_cast<int>(head.target.size()), head.target.data());
    const vtr::http::field fields[] = {{"content-type", "text/plain"}};
    bool answered = false;
    if (head.target == "/count" && !count.asked) {
      count.stream = ev.stream;
      count.asked = answered = true;      // answered in steps, below
    } else if (head.target == "/count") { // one count at a time
      answered = h3.respond(ev.stream, 503, fields, bytes("counting already\n"));
    } else {
      answered = h3.respond(ev.stream, 200, fields, bytes("hello over HTTP/3\n"));
    }
    if (!answered) { // the connection closed, or the heap refused: the request is still ours
      std::puts("  not answered");
      h3.release(ev.stream);
    }
  }
  if (count.asked && !count.done)
    count.step(h3);
  client(link.client); // the client's turn
  return client.all_done();
});
```

A response in steps sends its head, then a piece each time the stream's queue has room,
then its end; `pending_output` is the back-pressure. QUIC takes from the queue only as the
client's flow control lets it, so a client that stops reading stops the writer:

<!-- example: examples/http3_connection.cpp#steps -->
```cpp
// A response in steps: its head, then the numbers 0 to 99999, one per line, a hundred lines
// to a DATA frame, written while the stream's queue has room; then the end. Called each
// turn until `done`.
struct counting {
  static constexpr int last = 100'000;
  static constexpr std::size_t room = 16384; // a piece is queued while less than this waits
  vtr::quic::stream_id stream = 0;
  bool asked = false;     // `stream` holds a request to answer
  int next = -1;          // the next number; -1: the head has not gone
  bool done = false;      // ended, or given up
  std::size_t queued = 0; // the most that waited in the queue

  void step(http3::server_connection& h3) {
    if (next < 0) {
      const vtr::http::field fields[] = {{"content-type", "text/plain"}};
      if (!h3.respond_head(stream, 200, fields)) { // reset, closed, or no memory
        h3.abandon(stream);
        done = true;
        return;
      }
      next = 0;
    }
    while (next < last && h3.pending_output(stream) < room) {
      char piece[100 * 7]; // a hundred numbers of up to five digits, each with its newline
      std::size_t size = 0;
      for (const int end = next + 100; next < end; ++next)
        size += static_cast<std::size_t>(
            std::snprintf(piece + size, sizeof piece - size, "%d\n", next));
      if (!h3.respond_data(stream, bytes({piece, size}), next == last)) {
        h3.release(stream); // not ended: the stream is reset, the request let go
        done = true;
        return;
      }
      queued = std::max(queued, h3.pending_output(stream));
    }
    if (next == last) {
      h3.release(stream); // the response goes on leaving
      done = true;
    }
  }
};
```

Over quic's in-memory link, with this library's test client asking both:

<!-- output: examples/http3_connection.out -->
```text
GET /
GET /count
/: 200, 18 bytes in 1 DATA frames
/count: 200, 588890 bytes in 1000 DATA frames
the most /count left waiting for QUIC: 16986 octets
requests 2, responses 2
```

The queue never held more than its room and one piece more. `respond`, `respond_head` and
`respond_data` copy what they are given; false means that the peer reset the stream, the
connection closed, or the heap refused, and the request is still the caller's: it stays,
with its arena, until `release` or `abandon`, as the loop does. A peer's reset of a
request still held comes as `event_kind::reset`, and is released the same way. In a real
program the connection is one that a `quic::endpoint` accepted: one `server_connection`
for each, made before its handshake completes or at once after, destroyed at its `closed`
event, and the loop runs QUIC's timers as the harness does here. This program links
`vtr::http3` and nothing else: what it needs of `quic`, its in-memory harness included,
comes with it.

## When it goes wrong

Nothing throws but a handler, whose exception the server catches. The server answers what
it can tell before or without the handler, and counts it in `server_stats` (`server.hpp`)
or in each connection's `stats` (`connection.hpp`), which `protocol_answers` adds up:

| What the client did, or what ran out | What it gets | Counted in | Where |
|---|---|---|---|
| sent a field section whose decoded size is over `max_field_section_size` (16384), or one over four times it | 431 (a streaming request's trailers: the stream is reset, H3_EXCESSIVE_LOAD) | `protocol_answers` | `src/request.cpp:229`, `:171` |
| sent a gathered body over `max_body` (1 MiB) | 413 | `protocol_answers` | `src/request.cpp:443` |
| sent a pulled body over `max_body` to a handler that reads it | 413, if no response has begun | `oversized_bodies` | `body_reader::read` in `detail/server_stream.hpp` |
| sent nothing for `read_timeout` (30 s) while a handler waits in a body read | 408, if no response has begun | `read_timeouts` | the same |
| took nothing for `write_timeout` (10 s) while a streaming write or flush waits | the stream is reset | `write_timeouts` | `response_stream`'s `write` and `flush` in `detail/server_stream.hpp` |
| took or acknowledged none of a response's octets (queued here, or held by QUIC) for `stall_timeout` (when set) | the stream is reset (H3_REQUEST_CANCELLED), a handler still writing stopped | `stall_timeouts` | `expire_stalled` in `src/response.cpp` |
| used its connection for no request for `idle_timeout` (when set), PINGs or not | a GOAWAY, then the connection closes (H3_NO_ERROR) one `idle_timeout` later unless the client closes it | `idle_closes` | `watch_idle` in `detail/server_impl.hpp` |
| opened a request after the stop's GOAWAY | the stream is reset (H3_REQUEST_REJECTED) | | `on_quic_event` in `src/connection.cpp` |
| connected after the stop | its handshake is refused (CONNECTION_REFUSED) | the endpoint's `refused` | `begin_drain` in `detail/server_impl.hpp` |
| acknowledged the stop's GOAWAY and every answer it was given | the connection closes (H3_NO_ERROR) three PTOs later, before `drain_timeout` | `acknowledged_closes` | `drain` in `detail/server_impl.hpp` |
| kept its connection open past the stop's `drain_timeout` (5 s) with a request unanswered | the connection closes (H3_NO_ERROR) | `drain_closes` | `end_drained` in `detail/server_impl.hpp` |
| connected from an address with `max_connections_per_address` (when set) connections live | the connection closes at its handshake's end (H3_EXCESSIVE_LOAD) | `address_refusals` | `open_session` in `detail/server_impl.hpp` |
| broke a rule of RFC 9114 4.2 or 4.3.1 in a request, or a Content-Length | the stream is reset (H3_MESSAGE_ERROR) | `protocol_answers` | `src/request.cpp:234` |
| broke the framing or QPACK on any stream, a request's included (RFC 9114 7.1, RFC 9204) | the connection closes with its H3 or QPACK code | | `src/request.cpp:130`, `:137`, `:194`, `:200`, `:467` |
| asked when the heap refused the server's run record, or a section, its scratch, head, trailers or body | 503 | `refused_requests`, `protocol_answers` | `start` in `detail/server_impl.hpp`, `src/request.cpp:164`, `:189`, `:239`, `:420`, `:452` |
| asked when the heap refused the connection's stream record | the stream is reset (H3_REQUEST_REJECTED) | the connection's `memory_refusals` | `on_quic_event` in `src/connection.cpp` |
| sent a body to a handler that reads it when the arena refused its piece buffer | 503 | | `body_reader::read` in `detail/server_stream.hpp` |
| asked a buffered or awaited handler when `answers` was empty | 503 | `no_response_buffer` | `start` and `call_buffered` in `detail/server_impl.hpp` |
| was answered by a streaming write the heap refused to queue | the stream is reset (H3_REQUEST_CANCELLED) | the connection's `memory_refusals` | `respond_data` in `src/response.cpp` |
| asked when no frame was left for the handler's task | 503 | `no_frame` | `start` in `detail/server_impl.hpp` |
| connected when the heap refused the connection's state | the connection closes (H3_INTERNAL_ERROR) | `refused_connections` | `open_session` in `detail/server_impl.hpp` |
| met a handler that set a status outside 200 to 599, or more fields than a head holds | 500; a streaming handler's writes are refused, and the 500 goes when it has returned | `invalid_status`, `oversized_heads` | `answer` and `send_head` in `detail/server_answer.hpp` |
| met a handler that threw | 500 (or its `failure_response`) before the head, the stream reset if `answers` was empty; after the head, the stream is reset | `handler_failures`, `no_response_buffer` | `handler_failed` in `detail/server_answer.hpp`, `stream_failed` in `detail/server_stream.hpp` |
| reset its stream | the handler's stop is requested, its answer dropped | `peer_resets` (also for a request already answered) | `on_reset` in `detail/server_impl.hpp` |
| ended the connection | every handler's stop is requested | | `leave` in `detail/server_impl.hpp` |

A request answered without its body read (the station's 405 to a POST) is refused the rest
of its body with STOP_SENDING (H3_NO_ERROR), so a client's upload does not hold the
stream. A handler that writes after its client has gone gets false from `write`, and
returns. A 503 at a request's start that the heap refuses to send too resets the stream
and releases the request at once. A streaming handler's status outside 200 to 599
(`out.status = 42`) is answered 500, as `http` and `http2` answer it.

## Testing your program

The station's handler, asked over HTTP/3 with no network, no TLS and no real clock: the
server on simulated datagrams that lose one in twenty and reorder the rest from a fixed
seed, on virtual time, QUIC's handshake from its test double
(`vtr/quic/testing/fake_tls.hpp`), and this library's test client
(`vtr/http3/testing/client.hpp`), which sends every request at once and gathers each
answer whole. The whole test, in three parts; the bench first:

<!-- example: examples/http3_test.cpp#bench -->
```cpp
#include "station.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <print>
#include <string>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace {

namespace quic = vtr::quic;
namespace http3 = vtr::http3;
using socket_t = vtr::sim::legacy::datagram_socket;
using storage = quic::connection_storage<16, 8192, 4096, 64>;

// A simulated network that loses 5 % of the datagrams and delays the rest by 5 to 25 ms,
// its clock, the memory, and both ends' QUIC connections with the handshake's double.
struct bench {
  vtr::sim::world world{1}; // the seed: the same losses on every run
  vtr::sim::io_backend backend{world};
  vtr::sim::datagram_network network{
      backend,
      {.latency = vtr::time::milliseconds(5), .jitter = vtr::time::milliseconds(20), .loss = 0.05}};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::random::seeded_source entropy{1};
  std::array<std::byte, 32> reset_key{};
  vtr::paged_buffer_pool<> datagrams{2048};
  vtr::paged_buffer_pool<> answers{4096};
  vtr::alloc::page_supply memory; // the heap: HTTP/3 state, each request's arena
  vtr::io::cancel_source stop;    // ends the server

  std::unique_ptr<storage> server_storage = std::make_unique<storage>();
  quic::connection server_connection{server_storage->memory()};
  quic::connection* slots[1] = {&server_connection};
  quic::testing::fake_tls server_tls{{.side = quic::role::server, .seed = 2}};
  std::unique_ptr<storage> client_storage = std::make_unique<storage>();
  quic::connection client_connection{client_storage->memory()};
  quic::testing::fake_tls client_tls{{.seed = 3}};

  quic::config config() {
    return {.entropy = vtr::random::entropy_ref(entropy), .static_key = reset_key};
  }
  static quic::tls_session* make(void* self, std::size_t) noexcept {
    return &static_cast<bench*>(self)->server_tls;
  }

  // Runs the executor and the world until `done` holds, or until nothing is left to happen
  // or a minute of virtual time has gone: false then.
  template <class Done>
  bool run_until(Done done) {
    const vtr::time::instant end = world.now() + vtr::time::seconds(60);
    while (!done()) {
      bool moved = executor.fire_timers() > 0;
      moved |= executor.run_ready(64) > 0;
      moved |= world.poll();
      if (moved)
        continue;
      const vtr::time::instant next = std::min(executor.next_timer(), world.next_event());
      if (next == vtr::time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
};
```

The two sides, each a task of its own: the server until `stop`, the client until its
connection closes, which the test client does once every answer is in (or QUIC's idle
timeout, 30 s of virtual time, if one never comes):

<!-- example: examples/http3_test.cpp#ask -->
```cpp
// The server's side, a task of its own until `stop`.
vtr::task<void> serve(http3::server<socket_t, vtr::exec::executor, station>& server,
                      quic::endpoint& endpoint, vtr::io::cancel_token stop) {
  co_await server.serve(endpoint, stop);
}

// The client's side: a QUIC connection driven by its own driver, the test client its
// application, which sends every request at once and reads each answer whole.
vtr::task<void> ask(bench& sim, socket_t& socket, vtr::io::ipv4_endpoint server,
                    http3::testing::client& client, bool& done) {
  quic::driver_stats stats;
  quic::driver<socket_t, vtr::exec::executor> driver(socket, sim.executor, sim.datagrams, stats);
  if (!sim.client_connection.connect(sim.config(), sim.client_tls, quic::to_path(server),
                                     sim.executor.now()))
    std::println("connect refused: the config does not fit the storage");
  else // until the client closes, once every answer is in, or the idle timeout
    co_await driver.run(sim.client_connection, client, sim.stop.token());
  done = true;
}
```

And the test, which asks five things, checks each answer, and exits 1 on a wrong one:

<!-- example: examples/http3_test.cpp#test -->
```cpp
int main() {
  bench sim; // on the stack: the connections' storage is on the heap
  quic::endpoint endpoint(
      quic::endpoint_config{.connection = sim.config(), .tls = {&sim, &bench::make}}, sim.slots);
  const vtr::io::ipv4_endpoint server_address{vtr::io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  auto server_socket = socket_t::bind(sim.network, server_address);
  auto client_socket =
      socket_t::bind(sim.network, {vtr::io::ipv4_address::from_octets(10, 0, 0, 2), 50000});
  if (!server_socket || !client_socket)
    return 1;
  station handler;
  const http3::server_config config;
  http3::server_stats stats;
  quic::driver_stats driver_stats;
  http3::server<socket_t, vtr::exec::executor, station> server(
      *server_socket, sim.executor, sim.datagrams, sim.answers, handler, sim.memory, config, stats,
      driver_stats);
  if (!sim.executor.spawn(serve(server, endpoint, sim.stop.token())))
    return 1; // no memory for the task's frame

  // What to ask, and the status each answer must have.
  struct expected {
    const char* method;
    const char* path;
    std::uint16_t status;
  };
  constexpr expected asked[] = {{"GET", "/reading", 200},
                                {"GET", "/log?rows=3", 200},
                                {"GET", "/log?rows=100000", 200},
                                {"GET", "/weather", 404},
                                {"POST", "/reading", 405}};
  http3::testing::client client;
  for (const expected& e : asked) {
    http3::testing::exchange x;
    x.method = e.method;
    x.path = e.path;
    x.authority = "station.local";
    client.requests.push_back(std::move(x));
  }
  bool done = false;
  if (!sim.executor.spawn(ask(sim, *client_socket, server_address, client, done)) ||
      !sim.run_until([&] { return done; })) {
    std::println("the client did not end");
    return 1;
  }
  std::string log; // what /log?rows=100000 must be, row by row
  for (std::uint64_t row = 0; row < 100000; ++row)
    log += std::format("{},{}.{}\n", row, 15 + row % 10, row % 7);
  int wrong = 0;
  for (std::size_t i = 0; i < std::size(asked); ++i) {
    const http3::testing::exchange& x = client.requests[i];
    const bool right = x.done && !x.reset && x.status == asked[i].status &&
                       (x.path != "/log?rows=100000" || x.response_body == log);
    wrong += right ? 0 : 1;
    std::println("{} {}: {}, {} bytes, first: \"{}\"{}", x.method, x.path, x.status,
                 x.response_body.size(), x.response_body.substr(0, x.response_body.find('\n')),
                 right ? "" : " (wrong)");
  }
  sim.stop.request_cancel(); // the server ends, then its connection's tasks
  if (!sim.run_until([&] { return sim.executor.stats().live_tasks == 0; })) {
    std::println("the server did not end");
    return 1;
  }
  std::println("server: {} requests, {} responses; datagrams lost and sent again: {}",
               stats.requests, stats.responses,
               sim.server_connection.statistics().lost_packets > 0 ? "some" : "none");
  return wrong == 0 ? 0 : 1;
}
```

<!-- output: examples/http3_test.out -->
```text
GET /reading: 200, 23 bytes, first: "21.4 C, 48 %, 1013 hPa"
GET /log?rows=3: 200, 21 bytes, first: "0,15.0"
GET /log?rows=100000: 200, 1088890 bytes, first: "0,15.0"
GET /weather: 404, 49 bytes, first: "ask for /reading or /log?rows=N, N up to 1000000"
POST /reading: 405, 0 bytes, first: ""
server: 5 requests, 5 responses; datagrams lost and sent again: some
```

The same seed gives the same losses on every run, so the output is the same each time (the
tree's ctest case `http3_test_runs` compares it line for line). The test links
`vtr::http3`, `vtr::http`, `vtr::executor`, `vtr::pools`, `vtr::simulation` and
`vtr::random`. The library's own tests drive a connection frame by frame
(`tests/README.md`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is the strong half: RFC 9114's framing and field checks, QPACK with a dynamic
table both ways, h3spec's server cases, bodies read as they come with QUIC's credit
following the reads, and the same handler as HTTP/1.1 and HTTP/2. A server takes most of a
page of setup that belongs to QUIC and TLS, and browsers need the HTTPS server beside it.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::http3::server<udp_socket, vtr::exec::executor, station> server(` breaks 1: three
  template arguments the library could deduce, and nine arguments, three of them pools and
  counters a first program does not read. Wanted: `http3::serve(socket, endpoint,
  handler)`, the rest defaulted.
- `struct slots {` breaks 1: every server writes the endpoint's connection slots, their
  storage's sizes and a TLS factory by hand, a page of QUIC before the first request.
  Wanted: `quic::server_endpoint<4> endpoint(credentials, entropy)`, which holds them.
- `quic_config.max_streams_uni = 4;  // the client's control and QPACK streams, one spare`
  breaks 5: what HTTP/3 needs of QUIC (three unidirectional streams of the client's, ALPN
  "h3") is the caller's to know; fewer streams and a client cannot open its control
  stream. Wanted: the server's endpoint configured for HTTP/3 by the library.
- `constexpr std::string_view alpn[] = {"h3"}; // what a client asks for to speak HTTP/3`
  breaks 2: forgotten, every client is refused at the handshake with nothing that says
  why. Wanted: the HTTP/3 server's endpoint offering "h3" itself.
- `std::optional<signer> read_key(const char* path) {` breaks 4: no key file as openssl
  writes it (PEM) can be read; the example reads the key's raw scalar, which a person
  makes with a script. Wanted: `tls::read_key_pem(text)` beside `x509::read_pem`.
- `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))` breaks
  4: each write is a DATA frame of its own, so a handler that writes rows, as HTTP/1.1's
  and HTTP/2's servers let it, pays a frame header for each, and with GCC a coroutine
  frame taken and given back.
  Wanted: writes gathered into DATA frames, as `http2`'s response buffer gathers them.
- `struct bench {` breaks 1: testing a handler over HTTP/3 takes a page of simulated
  network, QUIC connections and handshake doubles. Wanted: `http3::testing::ask(handler,
  requests)`, as `web`'s `ask` does for routes.
- "It is not a client and does not push" breaks 4: a program cannot ask another HTTP/3
  server; the test client is hosted and gathers bodies whole. Wanted: `http3::client`,
  its bodies read in pieces.
- `const vtr::http3::server_config config{.server_name = "station"};` breaks 2:
  `stall_timeout`, `idle_timeout` and `max_connections_per_address` are off unless set,
  so a first program that does not know to set them lets a client that takes nothing hold
  its response, one kept alive by PINGs hold its connection, and one address hold every
  slot; set, a client that takes a little before each stall deadline is still served for
  as long as it likes, which many addresses can do to every slot. Wanted: defaults a
  server is safe with.
