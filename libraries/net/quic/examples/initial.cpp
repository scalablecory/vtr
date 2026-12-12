// quic: a client's first flight reaching a server endpoint, without a network. The client
// connection writes its padded Initial (the TLS session here only hands over a stand-in
// ClientHello); the endpoint routes it, starts a server connection, and that connection's
// TLS session receives the ClientHello bytes. A real composition plugs a TLS 1.3 session
// in through vtr/quic/tls.hpp and moves the datagrams over io::datagram_socket.
#include <array>
#include <cstdio>
#include <cstring>
#include <vtr/quic/endpoint.hpp>

using namespace vtr;
using namespace vtr::quic;

namespace {

class demo_tls final : public tls_session {
public:
  bool client = true;
  std::size_t received = 0;
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink& s) noexcept override {
    if (!client)
      return tls_status::ok();
    static const char hello[] = "\x01\x00\x00\x05hello";
    return s.write_handshake(level::initial,
                             std::span(reinterpret_cast<const std::byte*>(hello), 9))
               ? tls_status::ok()
               : tls_status::fail(alert_internal_error);
  }
  tls_status provide(level, std::span<const std::byte> d, handshake_sink&) noexcept override {
    received += d.size();
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
};

connection_storage<4, 2048, 2048, 16> client_mem, server_mem;

} // namespace

int main() {
  // Entropy and the static key come from the platform in a real composition (RDSEED,
  // getrandom); a fixed seed keeps this example's output the same on every run.
  random::seeded_source entropy(2026);
  const std::array<std::byte, 32> static_key{std::byte{0x5a}};
  config cfg{.entropy = random::entropy_ref(entropy), .static_key = static_key};
  cfg.max_streams_bidi = cfg.max_streams_uni = 2; // the peer's streams fit the 4 slots

  path_address server_addr, client_addr;
  server_addr.host_len = client_addr.host_len = 4;
  server_addr.port = 443;
  client_addr.port = 50000;
  const time::instant now{1'000'000'000};

  demo_tls client_tls;
  connection client(client_mem.memory());
  if (!client.connect(cfg, client_tls, server_addr, now))
    return 1;
  std::array<std::byte, 1500> datagram{};
  const auto d = client.send(datagram, now);
  std::printf("client: first datagram %zu bytes (padded to 1200, RFC 9000 14.1)\n", d.size);

  demo_tls server_tls;
  server_tls.client = false;
  connection server(server_mem.memory());
  connection* slots[] = {&server};
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&server_tls,
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        return static_cast<demo_tls*>(p);
                                      }}},
              slots);
  std::array<std::byte, 1500> reply{};
  const auto r = ep.receive(std::span(datagram.data(), d.size), client_addr, now, reply);
  std::printf("server: accepted %s, TLS got %zu ClientHello bytes\n", r.accepted ? "yes" : "no",
              server_tls.received);
  const auto ack = server.send(datagram, now);
  std::printf("server: answered with %zu bytes (at most 3x what it received, RFC 9000 8.1)\n",
              ack.size);
  return r.accepted && server_tls.received == 9 && ack.size > 0 ? 0 : 1;
}
