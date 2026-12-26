// A TLS client and server over two ends of any byte_stream, with the examples' credentials
// (tls/examples/credentials.hpp: a P-256 root, a leaf for server.test, its key, a clock
// inside both certificates' validity) and deterministic DRBGs. Each side's state is a
// tls::stream_state; the tests drive them as a composition would.
#pragma once

#include "credentials.hpp"
#include <memory>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/x509/certificate.hpp>

namespace rig {

using namespace vtr;
using bytes = std::vector<std::byte>;
using provider = tls::default_provider;
using signer = crypto::ecdsa_p256_sha256::signer;
using auth_t = tls::x509_authenticator<provider::schemes>;
using client_t = tls::client<provider>;
using server_t = tls::server<provider, signer>;

inline crypto::hmac_drbg make_drbg(random::seeded_source& s) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)});
  VTR_ASSERT(d.has_value());
  return std::move(*d);
}

// Everything both sides need that outlives their connections.
struct credentials {
  random::seeded_source client_entropy{11}, server_entropy{12};
  crypto::hmac_drbg client_drbg = make_drbg(client_entropy);
  crypto::hmac_drbg server_drbg = make_drbg(server_entropy);
  example::fixed_clock clock;
  bytes leaf = example::unhex(example::leaf_hex);
  bytes root = example::unhex(example::root_hex);
  std::span<const std::byte> chain[1] = {leaf};
  signer key = *signer::from_private(example::leaf_key());
  x509::certificate anchors[1] = {*x509::parse_trust_anchor(root)};
  auth_t auth{anchors};
  std::vector<std::string_view> alpn_client, alpn_server;
  std::string_view server_name = "server.test";

  tls::client_config<provider, auth_t> client_config() {
    return {.random = client_drbg,
            .clock = tls::clock_ref(clock),
            .authenticator = auth,
            .server_name = server_name,
            .alpn = alpn_client};
  }
  // SP: the server's provider (`provider`, or a wrapper of it such as with_quic_option).
  template <class SP = provider>
  tls::server_config<SP, signer> server_config() {
    return {.random = server_drbg,
            .clock = tls::clock_ref(clock),
            .certificates = chain,
            .key = key,
            .alpn = alpn_server};
  }
};

// The buffers of one side: `plain` sized by the test.
struct buffers {
  explicit buffers(std::size_t plain_size = 16384)
      : in(tls::max_record), out(2 * tls::max_record), plain(plain_size), storage(16384) {}
  bytes in, out, plain, storage;
  tls::stream_buffers spans() { return {.in = in, .out = out, .plain = plain}; }
};

// The config type of a connection type: the client's, or a server's over its provider.
template <class Conn>
struct config_of {
  using type = tls::client_config<provider, auth_t>;
};
template <class SP>
struct config_of<tls::server<SP, signer>> {
  using type = tls::server_config<SP, signer>;
};

// One side: its connection, its buffers and its stream state over `Inner`, with `Hook` as
// its pump's hook.
template <class Conn, class Inner, class Hook = tls::no_pump_hook>
struct side {
  template <class Config>
  side(const Config& cfg, Inner inner, std::size_t plain_size = 16384)
      : cfg_(cfg), bufs(plain_size), conn(cfg_, bufs.storage),
        state(conn, std::move(inner), bufs.spans()) {}
  // The config the connection refers to lives here.
  typename config_of<Conn>::type cfg_;
  buffers bufs;
  Conn conn;
  tls::stream_state<Conn, Inner, alloc::default_pool, Hook> state;
};

} // namespace rig
