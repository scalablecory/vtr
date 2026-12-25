# tls: TLS 1.3 as two state machines, the bytes yours

TLS 1.3 is a handshake that checks who the server is and agrees on keys, then records
that seal every byte. This library is both sides of it as plain objects: you give a
client or a server the bytes that arrived, and it gives back the bytes to send and what
happened (the handshake is done, data came, the peer closed, it failed with this alert).
It opens no socket, starts no timer and allocates nothing. Which suites, key exchanges and
signatures exist is a type, so a program links only what it names.

Most programs want a stream, and `tls-stream` is this library over any `io::byte_stream`
(its guide starts with a client against OpenSSL). Read this one to put TLS where no stream
is: over a transport of your own, in a test that runs a client against a server in one
function, or on a board where every byte of code counts. Today that program takes BearSSL,
whose engine also works on buffers the caller moves, or Mbed TLS; both have TLS 1.2 and
outside reviews, which this library has not had (decision 0045).

## A first program

A client and a server in one program, in memory: the client's first bytes go to the
server, the server's answer to the client, until both say the handshake is done; then a
request, an answer and close_notify each way. A transport would carry the same bytes:

<!-- example: examples/handshake.cpp -->
```cpp
// Standalone example: a TLS 1.3 client and server in memory, sans I/O. The provider names
// one suite (TLS_AES_128_GCM_SHA256), one group (X25519) and one signature scheme (ECDSA
// P-256), so the binary links no RSA, P-384, Ed25519 or ChaCha20 code
// (tls_footprint_no_rsa checks it). The server issues a ticket; the client verifies the
// server's chain against its trust anchor for "server.test", sends a request, reads the
// answer, and both close with close_notify. A transport moves the bytes in a real program:
// whatever `receive` and `write` put in `out` goes to the peer.
#include "credentials.hpp"
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>

namespace {

using namespace vtr;
using provider =
    tls::provider<tls::suite_list<tls::aes_128_gcm_sha256>, tls::group_list<tls::x25519>,
                  tls::scheme_list<tls::ecdsa_secp256r1_sha256>>;
using bytes = std::vector<std::byte>;

// Feeds `in` to an endpoint until it needs more; appends what it writes to `to_peer` and
// what it reads to `app`. False when it failed.
template <class E>
bool feed(E& e, bytes& in, bytes& to_peer, bytes& app, const char* who) {
  bytes out(2 * tls::max_record + 4096);
  std::span<std::byte> rest(in);
  for (;;) {
    const tls::step st = e.receive(rest, out);
    to_peer.insert(to_peer.end(), out.begin(),
                   out.begin() + static_cast<std::ptrdiff_t>(st.written));
    rest = rest.subspan(st.consumed);
    if (st.what == tls::event::failed) {
      std::printf("%s failed: %s%s\n", who, tls::alert_name(st.error),
                  st.from_peer ? " (from the peer)" : "");
      return false;
    }
    if (st.what == tls::event::handshake_done)
      std::printf("%s: handshake done\n", who);
    if (st.what == tls::event::ticket)
      std::printf("%s: ticket received\n", who);
    if (st.what == tls::event::peer_closed)
      std::printf("%s: peer sent close_notify\n", who);
    if (st.what == tls::event::data)
      app.insert(app.end(), st.data.begin(), st.data.end());
    if (st.consumed == 0 && st.written == 0 && st.what == tls::event::none)
      break;
  }
  in.clear();
  return true;
}

template <class E>
bool say(E& e, std::string_view text, bytes& to_peer) {
  bytes out(2 * tls::max_record + 4096);
  auto w = e.write(std::as_bytes(std::span(text.data(), text.size())), out);
  if (!w || w->consumed != text.size())
    return false;
  to_peer.insert(to_peer.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written));
  return true;
}

} // namespace

int main() {
  // Each side has its own DRBG. A real composition seeds it from the platform entropy
  // source (getrandom, RDSEED); the example uses the deterministic stand-in.
  random::seeded_source client_entropy(1), server_entropy(2);
  auto client_drbg =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(client_entropy)});
  auto server_drbg =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(server_entropy)});
  if (!client_drbg || !server_drbg)
    return 1;
  example::fixed_clock clock;

  // The server: its chain, its key, a ticket key.
  const bytes leaf = example::unhex(example::leaf_hex);
  const std::span<const std::byte> chain[] = {leaf};
  auto key = crypto::ecdsa_p256_sha256::signer::from_private(example::leaf_key());
  if (!key)
    return 1;
  tls::ticket_keys<> tickets;
  if (!tickets.rotate(*server_drbg))
    return 1;
  const tls::server_config<provider, crypto::ecdsa_p256_sha256::signer> scfg{
      .random = *server_drbg,
      .clock = tls::clock_ref(clock),
      .certificates = chain,
      .key = *key,
      .tickets = tls::ticket_ref(tickets)};
  bytes server_storage(4096);
  tls::server<provider, crypto::ecdsa_p256_sha256::signer> server(scfg, server_storage);

  // The client: its trust anchor, the server's name.
  const bytes root = example::unhex(example::root_hex);
  auto anchor = x509::parse_trust_anchor(root);
  if (!anchor)
    return 1;
  const x509::certificate anchors[] = {*anchor};
  tls::x509_authenticator<provider::schemes> auth(anchors);
  const tls::client_config<provider, tls::x509_authenticator<provider::schemes>> ccfg{
      .random = *client_drbg,
      .clock = tls::clock_ref(clock),
      .authenticator = auth,
      .server_name = "server.test"};
  bytes client_storage(16384);
  tls::client<provider> client(ccfg, client_storage);

  bytes to_server, to_client, client_app, server_app;
  bytes out(2 * tls::max_record + 4096);
  auto hello = client.start(out);
  if (!hello)
    return 1;
  to_server.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*hello));
  std::printf("client: ClientHello, %zu bytes\n", *hello);

  for (int round = 0; round < 8 && (!to_server.empty() || !to_client.empty()); ++round) {
    if (!feed(server, to_server, to_client, server_app, "server") ||
        !feed(client, to_client, to_server, client_app, "client"))
      return 1;
  }
  if (!client.connected() || !server.connected())
    return 1;

  if (!say(client, "GET / HTTP/1.1\r\nHost: server.test\r\n\r\n", to_server) ||
      !feed(server, to_server, to_client, server_app, "server"))
    return 1;
  std::printf("server read %zu bytes\n", server_app.size());
  if (!say(server, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", to_client) ||
      !feed(client, to_client, to_server, client_app, "client"))
    return 1;
  std::printf("client read: %.15s...\n", reinterpret_cast<const char*>(client_app.data()));

  auto c = client.close(out);
  if (!c)
    return 1;
  to_server.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*c));
  if (!feed(server, to_server, to_client, server_app, "server"))
    return 1;
  auto s = server.close(out);
  if (!s)
    return 1;
  to_client.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*s));
  if (!feed(client, to_client, to_server, client_app, "client"))
    return 1;
  return client.read_closed() && server.read_closed() ? 0 : 1;
}
```

<!-- output: examples/handshake.out -->
```text
client: ClientHello, 175 bytes
client: handshake done
server: handshake done
client: ticket received
server read 37 bytes
client read: HTTP/1.1 200 OK...
server: peer sent close_notify
client: peer sent close_notify
```

What to notice:

- **One record a call.** `receive(in, out)` frames one record of `in`, opens it, and
  returns a `step`: how many bytes it consumed (drop them), how many it wrote into `out`
  (send them), and one event. `consumed` 0 with no event means a whole record is not
  there yet: wait for more bytes. A record of several tickets is read over several calls
  that consume 0 until the last: pass the same bytes again.
- **The provider is the program's choice.** This one has one suite, one group and one
  signature scheme: the binary links no RSA, P-384, Ed25519 or ChaCha20.
  `default_provider` lists everything.
- **The client checks the server.** `x509_authenticator` validates the chain against the
  anchors you give, for `server_name`, at `clock`'s time; a failure is the alert the
  client sends, in `out`, and then `failed`.
- **The generator is seeded by you.** Each side has an HMAC-DRBG; here from a fixed seed,
  so the output is the same every run. A real program seeds it from the platform's entropy
  (`getrandom`, RDSEED): nothing has a default seed.

What it costs: the caller's buffers (here 16 KiB of storage for a split handshake message
on the client, `2 * tls::max_record + 4096` bytes for each `out`), nothing else. No step
allocates, throws or waits. With GCC 14's debug build, this program, both sides, is
168,025 bytes of code, and the client alone (`examples/client_only.cpp`) 121,235.

Link `vtr::tls`; the program also links `vtr::random`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## The record layer alone

Under the state machines the key schedule and the record protection are usable on their
own, for a protocol that borrows TLS 1.3's records (or a test of them): derive the keys,
seal a record with padding, frame it and open it.

<!-- example: examples/records.cpp -->
```cpp
// Standalone example: derive traffic keys with the TLS 1.3 key schedule, seal an
// application_data record with padding, frame and open it, and build a KeyUpdate message.
#include <cstdio>
#include <string_view>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/record.hpp>

int main() {
  using namespace vtr::tls;
  using suite = chacha20_poly1305_sha256;
  using H = suite::hash;
  // A full handshake without a PSK; the (EC)DHE secret and transcript hashes are stand-ins.
  const early_secret<H> early;
  const std::byte ecdhe[32] = {std::byte{1}};
  const auto hs = early.handshake(ecdhe);
  const auto transcript_hash = H::hash(std::as_bytes(std::span("ClientHello...ServerHello", 25)));
  const auto c_hs = hs.client_handshake_traffic_secret(transcript_hash);

  record_protection<suite> client(c_hs.view()), server(c_hs.view());
  constexpr std::string_view text = "hello, record layer";
  std::byte rec[record_protection<suite>::sealed_size(text.size(), 8)];
  const auto n = client.seal(content_type::application_data,
                             std::as_bytes(std::span(text.data(), text.size())), 8, rec);
  if (!n)
    return 1;
  const auto f = frame_record(rec);
  if (!f || f->size != *n)
    return 1;
  receive_rules rules;
  const auto r = server.open(std::span(rec, f->size), rules);
  if (!r)
    return 1;
  std::printf("record of %zu bytes carried %zu bytes: %.*s\n", *n, r->content.size(),
              static_cast<int>(r->content.size()),
              reinterpret_cast<const char*>(r->content.data()));
  std::byte msg[8];
  writer w(msg);
  write_key_update(w, key_update_request::update_requested);
  std::printf("KeyUpdate message: %zu bytes, ok %d\n", w.size(), w.ok() ? 1 : 0);
  return w.ok() ? 0 : 1;
}
```

<!-- output: examples/records.out -->
```text
record of 49 bytes carried 19 bytes: hello, record layer
KeyUpdate message: 5 bytes, ok 1
```

`record_protection<suite>` keeps the sequence number and refuses a record past the key's
limit; `sealed_size(n, padding)` says how large the record is before it is written.

## When it goes wrong

A refusal is a value: a step with `event::failed` and the alert, sent by this side (it is
in `out`: send it, then close the transport) or with `from_peer` received. Every check
names its alert in `client.hpp` and `server.hpp`'s file comments. After `failed`, every
call fails again and writes nothing:

<!-- example: examples/client_only.cpp#refused -->
```cpp
// The server's answer: an alert record (21), fatal (2), handshake_failure (40): it shares
// no suite, group or scheme with this client.
std::byte alert[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                     std::byte{2},  std::byte{2}, std::byte{40}};
const tls::step st = client.receive(alert, out);
if (st.what == tls::event::failed)
  std::printf("client: %s, %s\n", st.from_peer ? "the server refused" : "we refused",
              tls::alert_name(st.error));
// Every call from now on fails the same and writes nothing: close the transport.
const tls::step again = client.receive(alert, out);
std::printf("again: %s, %zu bytes written\n", again.what == tls::event::failed ? "failed" : "?",
            again.written);
```

<!-- output: examples/client_only.out -->
```text
client: ClientHello, 175 bytes
client: the server refused, handshake_failure
again: failed, 0 bytes written
```

| You see | Because | Do |
|---|---|---|
| `bad_certificate`, `unknown_ca`, `certificate_expired`, sent | the server's chain is not for `server_name`, ends at no anchor, or is out of date at `clock` | nothing: the connection is over |
| `handshake_failure`, received | the peer shares no suite, group or scheme with the provider | add what it has to the provider, if you accept it |
| `protocol_version`, `unexpected_message`, sent | the peer speaks TLS 1.2 or no TLS | TLS 1.2 is not supported |
| `internal_error`, sent | a step had no room in `out` | a larger `out`: the server's first flight holds its chain |
| `internal_error` from `write`, `update_key` or `close`, not failed | called before the handshake or after `close` | a defect in the program |

`tls-stream` turns these into exceptions of `vtr/core/failure.hpp`'s kinds, with the alert
as the detail.

## Testing your program

Two objects in one function, as the first program has them, are the test: a client against
your server, or yours against the library's, with fixed seeds and `fixed_clock`
(`examples/credentials.hpp`, with a P-256 root and a leaf for `server.test`), and no
network. `tls-stream`'s test runs the byte stream contract suite over the two;
`tls_interop` runs both sides against OpenSSL 3, and `examples/https` runs tlsfuzzer and
testssl against a server over `tls-stream`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is TLS 1.3 as RFC 8446 has it, checked against other implementations, and
pay-for-use down to the algorithm. What gets in the way is the byte moving: every
program writes the same loop around `receive`, sizes buffers by rules in comments, and
has names but no sentences for its alerts.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `bool feed(E& e, bytes& in, bytes& to_peer, bytes& app, const char* who) {` breaks 1:
  every caller writes this loop (consumed, written, the event, a record read twice).
  Wanted: `tls::pump(connection, in, out, on_event)` beside `receive`.
- `bytes out(2 * tls::max_record + 4096);` breaks 1: the room a step needs is a rule in a
  header comment, and too little fails the connection. Wanted: `tls::step_room<P>`.
- `std::printf("%s failed: %s%s\n", who, tls::alert_name(st.error),` breaks 2: an alert
  has a name but no sentence for a person ("the certificate is not for this name").
  Wanted: `tls::describe(alert, from_peer)`.
- `std::byte alert[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},` breaks
  1: a test of a refusal writes the record by hand. Wanted: `tls::testing::alert_record`.
- "TLS 1.2 and earlier" breaks 4: a peer that speaks only TLS 1.2 cannot be reached, and
  client certificates are not supported either.
- "Not independently reviewed" breaks 4: as for `crypto`.
- Held by the release check: `vtr/tls/client.hpp client_config`, `vtr/tls/server.hpp
  server_config`.
- Held by the release check: `tests/connection_test.cpp`, `tests/fuzz_seed_test.cpp`,
  `tests/handshake_test.cpp`, `tests/interop_peer.cpp`, `tests/key_schedule_test.cpp`,
  `tests/peer_test.cpp`, `tests/quic_test.cpp`, `tests/record_test.cpp`,
  `tests/ticket_test.cpp`, `tests/trace_test.cpp`.
