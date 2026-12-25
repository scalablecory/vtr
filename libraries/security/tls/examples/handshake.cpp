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
// what it reads to `app`. False when it failed: the alert is then in `to_peer`, for the
// caller to send before it closes the transport. A close_notify before the handshake is
// done is a failure too (the handshake never completes).
template <class E>
bool feed(E& e, bytes& in, bytes& to_peer, bytes& app, const char* who) {
  bytes out(2 * tls::max_record + 4096);
  std::span<std::byte> rest(in);
  for (;;) {
    const tls::step st = e.receive(rest, out);
    to_peer.insert(to_peer.end(), out.begin(),
                   out.begin() + static_cast<std::ptrdiff_t>(st.written));
    if (st.what == tls::event::failed) {
      std::printf("%s failed: %s%s\n", who, tls::alert_name(st.error),
                  st.from_peer ? " (from the peer)" : "");
      return false;
    }
    if (st.what == tls::event::handshake_done)
      std::printf("%s: handshake done\n", who);
    if (st.what == tls::event::ticket)
      std::printf("%s: ticket received\n", who);
    if (st.what == tls::event::peer_closed) {
      std::printf("%s: peer sent close_notify\n", who);
      if (!e.connected())
        return false;
    }
    if (st.what == tls::event::data) // a view into `in`: use it before dropping bytes
      app.insert(app.end(), st.data.begin(), st.data.end());
    rest = rest.subspan(st.consumed);
    if (st.consumed == 0 && st.written == 0 && st.what == tls::event::none)
      break;
  }
  // Keeps the bytes of a record not yet whole: the next ones are appended after them.
  in.erase(in.begin(), in.end() - static_cast<std::ptrdiff_t>(rest.size()));
  return true;
}

// `write` seals what fits in `out`: send it, and call again with the rest.
template <class E>
bool say(E& e, std::string_view text, bytes& to_peer) {
  bytes out(2 * tls::max_record + 4096);
  auto data = std::as_bytes(std::span(text.data(), text.size()));
  while (!data.empty()) {
    auto w = e.write(data, out);
    if (!w)
      return false;
    to_peer.insert(to_peer.end(), out.begin(),
                   out.begin() + static_cast<std::ptrdiff_t>(w->written));
    data = data.subspan(w->consumed);
  }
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
