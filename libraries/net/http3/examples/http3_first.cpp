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

// guide: slots
// What one QUIC connection holds while it lives: buffers for 16 streams (a client's 8 requests,
// its control and QPACK streams, our three), 8 KiB each way per stream, 4 KiB of handshake
// data per level (the certificate chain must fit in it); and the TLS session of its handshake.
// A slot whose client vanished is free again after QUIC's idle timeout (30 s). A server for many
// clients takes the buffers from pools instead, for as long as they are used
// (quic::connection_pools).
struct slot {
  quic::connection_storage<16, 8192, 4096> storage;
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
// guide: end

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

  // guide: secrets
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
  auto connections = std::make_unique<slots>(); // 1.3 MiB, held from the start: on the heap
  connections->tls_config = &tls_config;
  quic::endpoint endpoint(
      quic::endpoint_config{.connection = quic_config, .tls = {connections.get(), &slots::make}},
      connections->connections);
  // guide: end

  // guide: serve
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
  // guide: end
  return 0;
}
