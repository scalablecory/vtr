// The QUIC client side the hello-web HTTP/3 twins share (twin_h3.cpp,
// events_h3_twin_test.cpp): an authenticator that accepts the leaf whose key has a pin, the
// client's QUIC and TLS state on fixed seeds, and a fetch that runs http3::testing::client
// over one fresh QUIC connection, over IPv4 or IPv6. Host 2 is the application, as in every
// hello-web twin.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/web_host/self_signed.hpp>
#include <vtr/x509/certificate.hpp>

namespace hello_h3 {

using namespace vtr;

// Accepts the leaf whose key has `pin`, behind at most one intermediate (mirrored in
// twin_https.cpp's pinned_authenticator: change both).
struct pinned {
  static constexpr std::size_t max_chain = 2;
  std::string pin;
  unsigned accepted = 0, refused = 0;
  tls::result<x509::public_key_view> authenticate(tls::certificate_chain chain, std::string_view,
                                                  std::int64_t) noexcept {
    if (chain.empty()) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    const auto leaf = x509::parse(chain[0]);
    if (!leaf || leaf->key.algorithm != x509::key_algorithm::ec_p256) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    std::array<char, web_host::self_signed::pin_text_size> text{};
    web_host::write_pin(crypto::sha256::hash(leaf->key.spki), text);
    if (std::string_view(text.data(), text.size()) != pin) {
      ++refused;
      return std::unexpected(tls::alert::bad_certificate);
    }
    ++accepted;
    return leaf->key;
  }
};

// The pin of the leaf `der`: what `pinned` compares (empty when it does not parse).
inline std::string pin_of(std::span<const std::byte> der) {
  const auto leaf = x509::parse(der);
  if (!leaf)
    return {};
  std::array<char, web_host::self_signed::pin_text_size> text{};
  web_host::write_pin(crypto::sha256::hash(leaf->key.spki), text);
  return std::string(text.data(), text.size());
}

using client_session = quic::tls_client_session<tls::default_provider, pinned>;
using client_storage = quic::connection_storage<16, 65536, 8192>;
using socket_type = net::legacy::udp_socket;
inline constexpr std::string_view h3_alpn[] = {"h3"};

// The client's QUIC and TLS: fixed seeds, the host's uptime as its clock. Neither copied
// nor moved: the configs point at the members.
struct quic_client {
  explicit quic_client(exec::executor& ex) : clock{&ex} {
    for (std::size_t i = 0; i < key.size(); ++i)
      key[i] = static_cast<std::byte>(0x51 + i);
    tls_cfg.alpn = h3_alpn;
  }
  quic_client(const quic_client&) = delete;
  quic_client& operator=(const quic_client&) = delete;

  random::seeded_source entropy{0x68337477};
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  web_host::uptime_clock<exec::executor> clock;
  pinned auth;
  client_session::config tls_cfg{.random = drbg,
                                 .clock = tls::clock_ref(clock),
                                 .authenticator = auth,
                                 .server_name = "vtr.local"};
  std::array<std::byte, 32> key{};
  fixed_buffer_pool<2048, 64> datagrams;
  // The client's receive window (MAX_DATA): a small one makes the server wait a round trip
  // for room before the rest of a response, and its FIN, can go. 0: the config's own.
  std::uint64_t max_data = 0;
  quic::config config() {
    quic::config c{.entropy = random::entropy_ref(entropy), .static_key = key};
    c.local_cid_length = 8;
    c.max_streams_bidi = 1; // a server opens none: the rings are for the requests
    if (max_data != 0)
      c.max_data = max_data;
    return c;
  }
};

// What one connection's fetch saw.
struct fetched {
  bool connected = false;       // the handshake completed
  bool ended = false;           // the driver's run returned
  std::uint64_t advertised = 0; // the server's max_udp_payload_size, once connected
  bool retried = false;         // the server let it in only after a Retry
};

// Runs `app` over a fresh QUIC connection from the client host to `to` (the application's
// port 443, an io::ipv4_endpoint or an io::ipv6_endpoint, over a socket of that family)
// until it closes or `stop`.
template <class Endpoint>
task<void> fetch(net::stack& from, exec::executor& ex, quic_client& side,
                 http3::testing::client& app, Endpoint to, io::cancel_token stop, fetched* out) {
  constexpr bool v6 = std::is_same_v<Endpoint, io::ipv6_endpoint>;
  using socket = std::conditional_t<v6, net::legacy::udp6_socket, socket_type>;
  auto bound = [&] {
    if constexpr (v6)
      return net::legacy::udp6_bind(from, 0);
    else
      return net::legacy::udp_bind(from, 0);
  }();
  if (!bound) {
    out->ended = true;
    co_return;
  }
  auto storage = std::make_unique<client_storage>();
  quic::connection conn(storage->memory());
  client_session tls(side.tls_cfg);
  quic::driver_stats stats;
  quic::driver<socket, exec::executor> driver(*bound, ex, side.datagrams, stats);
  if (conn.connect(side.config(), tls, quic::to_path(to), ex.now()))
    co_await driver.run(conn, app, stop);
  out->connected = conn.handshake_confirmed() || app.closed();
  out->advertised = conn.peer_parameters().max_udp_payload_size;
  out->retried = conn.peer_parameters().has_retry_scid;
  out->ended = true;
}

using exchange = http3::testing::exchange;

// A GET of `path` for vtr.local.
inline exchange get(std::string path) {
  exchange x;
  x.path = std::move(path);
  x.authority = "vtr.local";
  return x;
}

} // namespace hello_h3
