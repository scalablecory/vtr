# quic: QUIC connections that you drive, over any UDP socket

QUIC is what HTTP/3 runs on: many streams in one connection over UDP, each delivered in
order, a lost packet holding up only its own stream, and TLS 1.3 built in, so there is no
unencrypted QUIC. Every QUIC library has to answer one question: who owns the socket and
the clock. Most own both, and call you back. This one owns neither: a `quic::connection`
is a state machine you hand datagrams and the time, and it hands back the datagrams to
send and the time it next wants to be called. A small driver does that loop over any
`async-io` datagram socket, so the same connection runs on io_uring, on vtr's native
stack with no operating system under it, and on a test link that loses packets on
purpose, with no change to your code.

What speaks for it: no heap and no threads (every buffer is fixed when the connection is
made, and what does not fit is refused and counted; only `config::send_rings`, when you
give it, lends a long stream a larger ring from a pool); a server endpoint with Retry,
Version Negotiation and stateless resets; RFC 9001's test vectors byte for byte; and
interop with aioquic in both directions. [`http3`](../http3/README.md) runs on it, and so
do the web app's HTTP/3 builds.

**The others may suit you better.**

- **[ngtcp2](https://github.com/ngtcp2/ngtcp2)** has the same shape (you own the socket
  and the clock), with far more mileage, 0-RTT, the datagram extension, path MTU
  discovery and CUBIC; it takes a TLS library from outside (quictls, wolfSSL, BoringSSL)
  and about twenty callbacks. This library has none of those features (its README's
  "Not supported").
- **[MsQuic](https://github.com/microsoft/msquic)** and
  **[quiche](https://github.com/cloudflare/quiche)** are deployed at scale and tuned for
  throughput. MsQuic owns its threads and sockets and calls you back; quiche is sans-I/O
  like this one, in Rust.
- **For HTTP/3, start from [`http3`](../http3/README.md)**, which drives these
  connections for you. Use this library alone for a protocol of your own over QUIC.

We have not compared speed with any of them.

## A first program

A thermometer serves on a UDP port of this machine; a client asks it for the temperature
on a stream, reads the answer to its end and closes. A second client asks for a server by
another name, and the TLS handshake refuses the certificate; a third asks at a port where
nobody serves, and gives up when its handshake's time is out:

<!-- example: examples/quic_first.cpp -->
```cpp
// A question over QUIC on this machine: a thermometer answers on a stream, through UDP sockets of
// io_uring, with TLS 1.3 from vtr's TLS library. A second client asks for a server by another name,
// and the handshake refuses it; a third asks where nobody serves, and gives up when the handshake's
// time is out. The credentials are the TLS examples' own (tls/examples/credentials.hpp), at their
// fixed clock.
#include "credentials.hpp"
#include "thermometer.hpp"

#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace quic = vtr::quic;
namespace io = vtr::io;
using provider = vtr::tls::default_provider;
using signer = vtr::crypto::ecdsa_p256_sha256::signer;
using client_tls = quic::tls_client_session<provider>;
using server_tls = quic::tls_server_session<provider, signer>;
// A connection's memory, fixed when it is made: 4 streams of 4 KiB each way here (the
// default, 16 of 16 KiB, takes 573 KiB a connection).
using storage = quic::connection_storage<4, 4096>;
using driver = quic::driver<vtr::uring::legacy::udp_socket, vtr::exec::executor>;

namespace {

using thermometer_example::asker;
using thermometer_example::thermometer;

// What the connection said of its end. The timers and a reset come first: they leave
// `local` true and the code 0. A transport code from 0x100 to 0x1ff is a TLS alert (RFC
// 9001 4.8): the handshake refused the peer.
std::string ending(const quic::connection& c) {
  const quic::close_info& why = c.close_reason();
  char text[96];
  if (why.handshake_timeout)
    std::snprintf(text, sizeof text, "no handshake in time: nobody answers there");
  else if (why.idle)
    std::snprintf(text, sizeof text, "nothing heard for the idle timeout");
  else if (why.reset)
    std::snprintf(text, sizeof text, "reset: the server lost the connection");
  else if (why.version_negotiation)
    std::snprintf(text, sizeof text, "the server speaks no version we do");
  else if (!why.app && why.code >= 0x100 && why.code <= 0x1ff)
    std::snprintf(text, sizeof text, "the handshake refused by %s: %s",
                  why.local ? "us" : "the peer",
                  vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));
  else
    std::snprintf(text, sizeof text, "closed by %s, code 0x%llx%s", why.local ? "us" : "the peer",
                  static_cast<unsigned long long>(why.code), why.app ? " (the application's)" : "");
  return text;
}

// One client connection to `to`: the handshake, the question, the answer, the close.
vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint to,
                    const quic::config& qcfg, const client_tls::config& tcfg,
                    vtr::buffer_pool& datagrams) {
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!socket)
    co_return;
  // The connection, its streams' buffers and its TLS session: on the heap, not in this
  // coroutine's frame, which the connection and the session alone make 40 KiB.
  auto memory = std::make_unique<storage>();
  auto connection = std::make_unique<quic::connection>(memory->memory());
  auto tls = std::make_unique<client_tls>(tcfg);
  asker app;
  quic::driver_stats stats;
  driver client(*socket, loop, datagrams, stats);
  if (!connection->connect(qcfg, *tls, quic::to_path(to), loop.now())) {
    std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");
    co_return;
  }
  io::cancel_source stop;
  co_await client.run(*connection, app, stop.token());
  const std::string_view name = tcfg.server_name;
  if (app.answer.empty())
    std::printf("%.*s: no answer, %s\n", static_cast<int>(name.size()), name.data(),
                ending(*connection).c_str());
  else
    std::printf("%.*s says: %s\n", static_cast<int>(name.size()), name.data(), app.answer.c_str());
}

vtr::task<void> morning(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint at,
                        const quic::config& qcfg, client_tls::config tcfg,
                        vtr::buffer_pool& datagrams, io::cancel_source& server_stop) {
  co_await ask(ring, loop, at, qcfg, tcfg, datagrams);
  tcfg.server_name = "elsewhere.test"; // the certificate names server.test
  co_await ask(ring, loop, at, qcfg, tcfg, datagrams);
  server_stop.request_cancel();
  // A port where nobody serves (9, discard), with a short wait for the handshake.
  quic::config impatient = qcfg;
  impatient.handshake_timeout = vtr::time::milliseconds(300);
  tcfg.server_name = "nobody.test";
  co_await ask(ring, loop, {at.address(), 9}, impatient, tcfg, datagrams);
}

// The server's two connection slots: each its storage, its connection and the TLS session of
// its handshake. Two, so a second client need not wait for the first one's slot to drain.
struct server_slots {
  storage memory[2];
  quic::connection first{memory[0].memory()}, second{memory[1].memory()};
  quic::connection* slots[2] = {&first, &second};
  const server_tls::config* tls_config = nullptr;
  std::optional<server_tls> tls[2];
  static quic::tls_session* make(void* self, std::size_t i) noexcept {
    auto* s = static_cast<server_slots*>(self);
    s->tls[i].emplace(*s->tls_config); // a fresh handshake for each connection
    return &*s->tls[i];
  }
};

} // namespace

int main() {
  vtr::uring::ring ring;
  if (const auto ready = ring.init(); !ready) {
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> datagrams{2048};

  vtr::random::getrandom_source entropy;
  std::array<std::byte, 32> reset_key{};
  auto server_random =
      vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  auto client_random =
      vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  if (!entropy.fill(reset_key) || !server_random || !client_random) {
    std::puts("no entropy");
    return 1;
  }
  // The streams a peer may open fit the storage's four: two to ask on, none one-way.
  const quic::config qcfg{.entropy = vtr::random::entropy_ref(entropy),
                          .static_key = reset_key,
                          .max_streams_bidi = 2,
                          .max_streams_uni = 0};

  example::fixed_clock certificate_clock; // the examples' certificate is valid on this day
  const auto leaf = example::unhex(example::leaf_hex);
  const auto root = example::unhex(example::root_hex);
  const std::span<const std::byte> chain[] = {leaf};
  auto key = signer::from_private(example::leaf_key());
  auto anchor = vtr::x509::parse_trust_anchor(root);
  if (!key || !anchor)
    return 1;
  constexpr std::string_view alpn[] = {"thermometer"};
  const server_tls::config scfg{.random = *server_random,
                                .clock = vtr::tls::clock_ref(certificate_clock),
                                .certificates = chain,
                                .key = *key,
                                .alpn = alpn};
  auto server = std::make_unique<server_slots>();
  server->tls_config = &scfg;
  quic::endpoint door(
      quic::endpoint_config{.connection = qcfg, .tls = {server.get(), &server_slots::make}},
      server->slots);
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!socket)
    return 1;
  thermometer app;
  quic::driver_stats server_stats;
  driver serving(*socket, loop, datagrams, server_stats);
  io::cancel_source server_stop;
  if (!loop.spawn(serving.serve(door, app, server_stop.token())))
    return 1;

  const vtr::x509::certificate anchors[] = {*anchor};
  vtr::tls::x509_authenticator<provider::schemes> trust(anchors);
  const client_tls::config ccfg{.random = *client_random,
                                .clock = vtr::tls::clock_ref(certificate_clock),
                                .authenticator = trust,
                                .server_name = "server.test",
                                .alpn = alpn};
  vtr::exec::run(loop,
                 morning(ring, loop, socket->local_endpoint(), qcfg, ccfg, datagrams, server_stop),
                 ring);
  vtr::exec::drain(loop, ring);
}
```

<!-- output: examples/quic_first.out -->
```
server.test says: 21.5 C
elsewhere.test: no answer, the handshake refused by us: bad_certificate
nobody.test: no answer, no handshake in time: nobody answers there
```

The pieces, each in a section below: the two applications are handlers, called whenever
their connection may have news; the secrets come from the system's entropy; the server is
an `endpoint` with slots for its connections; each client is one `connection` and a
`driver` for it. The certificate is the TLS examples' test certificate for `server.test`,
valid on a fixed day that the clock says it is: a real server loads its own chain and key,
and both sides use the wall clock (`quic_hq serve` does, in `examples/hq.cpp`). The ALPN
names your protocol: a client offers it, and a server that offers none in common refuses
the handshake. The server runs until its `cancel_source` is canceled, which `morning` does
once both clients are done; the loop then ends and `drain` lets the driver finish.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## The application: a handler over its connection

Neither application waits for anything. The driver calls each after every datagram and
timer of its connection; the handler takes what has happened from `poll_event`, reads what
has arrived, writes what it has to say, and returns:

<!-- example: examples/thermometer.hpp#apps -->
```cpp
// The server's application: each stream it is asked on, read to its end, gets the
// temperature back, and the stream's end with it.
struct thermometer {
  void operator()(quic::connection& c) {
    quic::event e;
    while (c.poll_event(e)) {
      if (e.kind != quic::event_kind::readable)
        continue;
      std::array<std::byte, 256> question{};
      bool fin = false;
      while (!fin) {
        auto got = c.read(e.stream, question, fin);
        if (!got || (*got == 0 && !fin))
          break; // the rest of the question has not come yet: asked again when it does
      }
      if (fin) // a new stream's send ring takes the six bytes whole
        (void)c.write(e.stream, std::as_bytes(std::span(std::string_view("21.5 C"))),
                      vtr::io::flush | vtr::io::end);
    }
  }
};

// The client's application: once the handshake is done, one question on a new stream; the
// answer read to its end, then the connection closed with no error (code 0).
struct asker {
  std::optional<quic::stream_id> stream;
  std::string answer;
  void operator()(quic::connection& c) {
    quic::event e;
    while (c.poll_event(e)) {
    }
    if (!c.handshake_confirmed())
      return;
    if (!stream) {
      auto opened = c.open_stream(quic::stream_kind::bidi);
      if (!opened)
        return;
      stream = *opened;
      // A new stream's send ring takes the twelve bytes whole, and the FIN with them.
      (void)c.write(*stream, std::as_bytes(std::span(std::string_view("temperature?"))),
                    vtr::io::flush | vtr::io::end);
    }
    std::array<std::byte, 256> got{};
    bool fin = false;
    for (;;) {
      auto n = c.read(*stream, got, fin);
      if (!n || (*n == 0 && !fin))
        return;
      answer.append(reinterpret_cast<const char*>(got.data()), *n);
      if (fin) {
        c.close(0);
        return;
      }
    }
  }
};
```

What each call gives:

| Call | Gives | Note |
|---|---|---|
| `poll_event(e)` | `connected`, `stream_opened`, `readable`, `writable`, `stream_reset`, `stop_sending`, `migrated`, `closed`, and after `tell_acknowledged()` `acknowledged`, when the peer has more of what was written; false when none is left | take them all each time |
| `open_stream(stream_kind::bidi)` | the new stream's id, or `stream_error::limit` without the peer's credit, or a free ring of a `connection_storage` | `not_ready` before the handshake |
| `write(id, bytes, opt)` | how many bytes it took: what fits the stream's send ring (the peer's credit holds back the sending, not the write) | write the rest at `writable`; the FIN goes only once all is taken |
| `read(id, out, fin)` | the bytes in order; `fin` true once the end is read | 0 bytes and no `fin`: nothing yet |
| `close(code)` | nothing: the CONNECTION_CLOSE goes out on the next send | after the handshake, the peer sees your code as the application's; before it, APPLICATION_ERROR (0x0c), a transport code (RFC 9000 10.2.3) |

A write keeps the bytes until the peer acknowledges them, so the span you pass may change
as soon as `write` returns. With `io::write`, which a write that names nothing has, or
`io::flush` they go at the connection's next turn, when the driver asks it for packets: a
computation right after the write comes first. With `io::more` they wait until they fill a
packet or a later write of the stream lets them go: without one, for good. End a stream
with `io::end` beside the last piece, or an empty write with it. `readable` comes when new
bytes or the end arrive, not again for bytes left unread: read until `read` gives 0, as
both handlers do. A handler never runs on two connections at once, and the driver's single
thread runs every handler: nothing they share needs a lock.

## Secrets

A connection needs entropy for its connection IDs and path probes, and a static key for
the tokens of stateless resets and Retry; the TLS handshakes need a random generator each.
None of them has a default, so a config without one does not compile:

<!-- example: examples/quic_first.cpp#secrets -->
```cpp
vtr::random::getrandom_source entropy;
std::array<std::byte, 32> reset_key{};
auto server_random =
    vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
auto client_random =
    vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
if (!entropy.fill(reset_key) || !server_random || !client_random) {
  std::puts("no entropy");
  return 1;
}
// The streams a peer may open fit the storage's four: two to ask on, none one-way.
const quic::config qcfg{.entropy = vtr::random::entropy_ref(entropy),
                        .static_key = reset_key,
                        .max_streams_bidi = 2,
                        .max_streams_uni = 0};
```

Keep the static key for as long as the server's connections may outlive a restart: a
server with a new key cannot reset the connections of the old one. The stream limits are
in the config as well, and must fit the storage's streams: `connect` and `accept`
refuse a config that does not, which is the first thing to look at when `connect` says
no.

## Serve on a port

A server is an `endpoint` over a span of connection slots. It routes each datagram to its
connection by connection ID, starts a handshake in a free slot for a new client, and
answers what has no connection (Version Negotiation, Retry, stateless reset) itself. The
TLS session of each handshake comes from a function you give it, called with the slot's
index:

<!-- example: examples/quic_first.cpp#server -->
```cpp
example::fixed_clock certificate_clock; // the examples' certificate is valid on this day
const auto leaf = example::unhex(example::leaf_hex);
const auto root = example::unhex(example::root_hex);
const std::span<const std::byte> chain[] = {leaf};
auto key = signer::from_private(example::leaf_key());
auto anchor = vtr::x509::parse_trust_anchor(root);
if (!key || !anchor)
  return 1;
constexpr std::string_view alpn[] = {"thermometer"};
const server_tls::config scfg{.random = *server_random,
                              .clock = vtr::tls::clock_ref(certificate_clock),
                              .certificates = chain,
                              .key = *key,
                              .alpn = alpn};
auto server = std::make_unique<server_slots>();
server->tls_config = &scfg;
quic::endpoint door(
    quic::endpoint_config{.connection = qcfg, .tls = {server.get(), &server_slots::make}},
    server->slots);
auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
if (!socket)
  return 1;
thermometer app;
quic::driver_stats server_stats;
driver serving(*socket, loop, datagrams, server_stats);
io::cancel_source server_stop;
if (!loop.spawn(serving.serve(door, app, server_stop.token())))
  return 1;
```

The slots are the server's capacity: with both taken, a new client is refused until one
ends, and a handshake holds its slot until `handshake_timeout`. `retry_reserve` and the
endpoint's third argument (records of closed connections) let a server under load give
slots to clients that have proved their address. A server for as many clients as it has
memory for adds slots while it serves (`endpoint::use_slots` and `add_slot`) and takes
free ones back (`take_slot`). `serve` runs until `stop`, and calls the
handler for the connection a datagram went to or whose timer is due. When another part of
your program writes to a connection, it calls the driver's `wake(connection)`, and the
bytes go out at once; the others are not run for it.

## Connect as a client

A client is one `connection` over its storage, `connect`ed to the server's address, and a
`driver` that runs it until it is closed:

<!-- example: examples/quic_first.cpp#ask -->
```cpp
// One client connection to `to`: the handshake, the question, the answer, the close.
vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint to,
                    const quic::config& qcfg, const client_tls::config& tcfg,
                    vtr::buffer_pool& datagrams) {
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!socket)
    co_return;
  // The connection, its streams' buffers and its TLS session: on the heap, not in this
  // coroutine's frame, which the connection and the session alone make 40 KiB.
  auto memory = std::make_unique<storage>();
  auto connection = std::make_unique<quic::connection>(memory->memory());
  auto tls = std::make_unique<client_tls>(tcfg);
  asker app;
  quic::driver_stats stats;
  driver client(*socket, loop, datagrams, stats);
  if (!connection->connect(qcfg, *tls, quic::to_path(to), loop.now())) {
    std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");
    co_return;
  }
  io::cancel_source stop;
  co_await client.run(*connection, app, stop.token());
  const std::string_view name = tcfg.server_name;
  if (app.answer.empty())
    std::printf("%.*s: no answer, %s\n", static_cast<int>(name.size()), name.data(),
                ending(*connection).c_str());
  else
    std::printf("%.*s says: %s\n", static_cast<int>(name.size()), name.data(), app.answer.c_str());
}
```

The storage has the connection's buffers for its whole life: its streams' rings and its
TLS flights. `connection_storage<4, 4096>` is 93 KiB on x86-64; the default (16 streams of
16 KiB each way) is 573 KiB. A server of many connections gives them pools instead
(`connection_pools`), from which an idle one holds nothing, and any number of streams at
once. The storage, the connection (14 KiB) and the TLS session (25 KiB) are on the heap
here: in the coroutine they would make its frame 40 KiB larger. `run` returns once the
connection is closed (after its closing or draining period when either side closed it, at
once when a timer ended it), or at `stop`; the close reason is final then, but for `stop`.

## When it goes wrong

The library throws nothing (it predates decision 0096's kinds): a connection's failures
end it, and `close_reason()` says why. The timers and a stateless reset set a flag and
leave `local` true and the code 0, so look at the flags first; a transport error code from
0x100 to 0x1ff is a TLS alert. The program above names each:

<!-- example: examples/quic_first.cpp#ending -->
```cpp
// What the connection said of its end. The timers and a reset come first: they leave
// `local` true and the code 0. A transport code from 0x100 to 0x1ff is a TLS alert (RFC
// 9001 4.8): the handshake refused the peer.
std::string ending(const quic::connection& c) {
  const quic::close_info& why = c.close_reason();
  char text[96];
  if (why.handshake_timeout)
    std::snprintf(text, sizeof text, "no handshake in time: nobody answers there");
  else if (why.idle)
    std::snprintf(text, sizeof text, "nothing heard for the idle timeout");
  else if (why.reset)
    std::snprintf(text, sizeof text, "reset: the server lost the connection");
  else if (why.version_negotiation)
    std::snprintf(text, sizeof text, "the server speaks no version we do");
  else if (!why.app && why.code >= 0x100 && why.code <= 0x1ff)
    std::snprintf(text, sizeof text, "the handshake refused by %s: %s",
                  why.local ? "us" : "the peer",
                  vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));
  else
    std::snprintf(text, sizeof text, "closed by %s, code 0x%llx%s", why.local ? "us" : "the peer",
                  static_cast<unsigned long long>(why.code), why.app ? " (the application's)" : "");
  return text;
}
```

| You see | When | What to do |
|---|---|---|
| `connect` false | the config does not fit the storage (stream limits, datagram size), or TLS failed to start | fix the config: nothing was sent |
| `close_info::local`, code 0x100 + alert | our side's TLS refused the peer: `bad_certificate` for a wrong name or an untrusted chain | check the name and the trust anchors |
| not `local`, code 0x100 + alert | the peer's TLS refused us (no ALPN in common: `no_application_protocol`) | check what the server offers |
| `close_info::idle` | nothing heard for `idle_timeout` | the peer is gone, or the path is |
| `close_info::handshake_timeout` | the handshake did not finish in `handshake_timeout` | nobody serves at the address, or packets do not get through |
| `close_info::reset` | a stateless reset: the peer has lost the connection's state | connect again |
| `close_info::version_negotiation` | the server speaks no version 1 | none here: QUIC version 2 is not supported |
| `app` and your code | a `close(code)` by either side after the handshake | your protocol's meaning |
| `stream_error::limit` | no stream credit from the peer, or no free ring of a `connection_storage` | try again on a later turn (no event says when credit comes), or end a stream |
| `stream_error::reset` | the stream was reset | stop using it |

Everything a connection drops (packets it could not decrypt, duplicates, packets at a
level whose keys are gone) is counted in `statistics()`, and the driver's own drops (an
empty datagram pool, a refused send) in its `driver_stats`. A wrong certificate shows as
a close, not as a drop: look at `close_reason()` first.

## Testing your program

The applications are plain objects over a `connection`, so a test can run them without a
socket, a clock or TLS: `quic::testing::basic_harness` joins a client and a server over an
in-memory link that loses, duplicates and reorders datagrams from a seed, on a virtual
clock, with a TLS double that has the real handshake's flow:

<!-- example: examples/quic_thermometer_test.cpp#test -->
```cpp
// One run: true when the client got the whole answer and closed with code 0, and the
// server saw that close. `lost` adds the packets each side declared lost and sent again.
bool asked_over_a_bad_link(std::uint64_t seed, std::uint64_t& lost) {
  testing::basic_harness<testing::storage> link(testing::harness_options{
      .seed = seed,
      .link = {.loss = 0.2, .duplicate = 0.05, .reorder = 0.1},
  });
  thermometer server_app;
  asker client_app;
  if (!link.start())
    return false;
  const bool ended = link.run_until([&] {
    server_app(link.server); // what a driver does after each datagram and timer
    client_app(link.client);
    return link.client.state() == vtr::quic::conn_state::closed &&
           link.server.state() == vtr::quic::conn_state::closed;
  });
  lost += link.client.statistics().lost_packets + link.server.statistics().lost_packets;
  const vtr::quic::close_info& seen = link.server.close_reason();
  return ended && client_app.answer == "21.5 C" && !seen.local && seen.app && seen.code == 0;
}
```

The twenty runs, a fifth of their datagrams lost, take 0.05 s of real time together:

<!-- output: examples/quic_thermometer_test.out -->
```
20 of 20 runs answered "21.5 C" and closed cleanly
packets lost and sent again: some
```

The harness can also drop or rewrite any datagram (`tap`), inject one by hand (`inject`),
and run the real TLS adapter in place of the double (`client_tls`, `server_tls`). For a
whole composition with sockets, the simulator's datagram sockets run the same driver:
this component's `quic_adapter_test` does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is broad and well tested: every rule of RFC 9000 and RFC 9001 that the
README names, loss recovery, a server endpoint, the TLS library's handshake, and peers
from outside (aioquic, h3spec, quic-go and ngtcp2 through the interop runner). What a
program writes around it is plumbing: a socket of the older API, storage sized by
template arguments, a C-style function for each server handshake, stream bytes turned
into text by hand, and alerts decoded from a number.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `using driver = quic::driver<vtr::uring::legacy::udp_socket, vtr::exec::executor>;`
  breaks 1: the driver takes the socket in its form from before decision 0096 (failures
  as values, `uring::legacy`), and two template arguments it could deduce. Wanted:
  `quic::driver client(socket, loop, datagrams);` over `uring::udp_socket`.
- `using storage = quic::connection_storage<4, 4096>;` breaks 1: a connection's memory
  is sized by template arguments, and its stream count must agree with the config's
  stream limits by hand (`.max_streams_uni = 0` above). Wanted: storage from the
  datagram pool's pages, sized by the config.
- `std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");`
  breaks 2: `connect` says only false, for any of its reasons. Wanted:
  `invalid_argument` naming the limit that does not fit.
- `// coroutine's frame, which the connection and the session alone make 40 KiB.`
  breaks 5: the obvious locals make a 40 KiB coroutine frame, so the example moves them to
  the heap by hand. Wanted: a connection whose state is its storage's, small to hold.
- `static quic::tls_session* make(void* self, std::size_t i) noexcept {` breaks 1: a
  server's TLS sessions come from a C-style function over slots the program keeps.
  Wanted: `quic::server server(socket, loop, {.slots = 2, .tls = scfg});`.
- `while (c.poll_event(e)) {` breaks 1: a handler drains events it ignores, and checks
  `handshake_confirmed()` itself, where a program wants to wait for what it needs.
  Wanted: `auto stream = co_await connection.open_stream();` and
  `co_await stream.read_all(answer)`, beside the handler for those who want it.
- `answer.append(reinterpret_cast<const char*>(got.data()), *n);` breaks 1: a stream's
  bytes become text by hand, with a cast. Wanted: `c.read_text(stream, answer, fin)`.
- `vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));` breaks 2: a
  refused handshake is a number to decode. Wanted: `why.describe()`, giving "TLS refused
  by us: bad_certificate".
- "0-RTT, NEW_TOKEN issuance" breaks 4: a client that comes back pays the whole handshake
  again, as the first time. Wanted: `client_tls::config{.early_data = true}` with a
  ticket.
- Held by the release check: `vtr/quic/connection.hpp config`,
  `vtr/quic/endpoint.hpp endpoint_config`, `tests/adapter_test.cpp`,
  `tests/codec_test.cpp`, `tests/connection_test.cpp`, `tests/endpoint_test.cpp`,
  `tests/misbehaviour_test.cpp`, `tests/protection_test.cpp`, `tests/recovery_test.cpp`,
  `tests/tls_test.cpp`.
