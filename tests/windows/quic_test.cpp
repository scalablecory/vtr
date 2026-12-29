// QUIC with the TLS library's handshake over Windows' completion port on loopback: the
// driver as it runs on io_uring's sockets, and its server under a flood of refusals (a port
// unreachable for a datagram sent earlier ends the next receive of a socket that asked).
#include "credentials.hpp"
#include "fixtures.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::windows_tests;

namespace {
using storage = connection_storage<16, 8192, 4096, 64>;
using driver_t = driver<socket, exec::executor>;

// Both ends' credentials and random generators, from the TLS library's examples.
struct credentials {
  using provider = tls::default_provider;
  using signer = crypto::ecdsa_p256_sha256::signer;
  using client_t = tls_client_session<provider>;
  using server_t = tls_server_session<provider, signer>;
  static constexpr std::string_view alpn[] = {"echo"};
  example::fixed_clock clock;
  random::seeded_source client_entropy{21}, server_entropy{22};
  crypto::hmac_drbg client_random =
      std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(client_entropy)}));
  crypto::hmac_drbg server_random =
      std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(server_entropy)}));
  std::vector<std::byte> leaf = example::unhex(example::leaf_hex);
  std::vector<std::byte> root = example::unhex(example::root_hex);
  std::span<const std::byte> chain[1] = {leaf};
  signer own_key = std::move(*signer::from_private(example::leaf_key()));
  x509::certificate anchors[1] = {*x509::parse_trust_anchor(root)};
  tls::x509_authenticator<provider::schemes> auth{anchors};
  client_t client{client_t::config{.random = client_random,
                                   .clock = tls::clock_ref(clock),
                                   .authenticator = auth,
                                   .server_name = "server.test",
                                   .alpn = alpn}};
  std::optional<server_t> server;
  static tls_session* make(void* self, std::size_t) noexcept {
    auto& c = *static_cast<credentials*>(self);
    c.server.emplace(server_t::config{.random = c.server_random,
                                      .clock = tls::clock_ref(c.clock),
                                      .certificates = c.chain,
                                      .key = c.own_key,
                                      .alpn = alpn});
    return &*c.server;
  }
};

// Writes what the connection takes of `bytes` from `sent` on, the last of it with the end.
void write_some(connection& c, stream_id id, const std::vector<std::byte>& bytes,
                std::size_t& sent) {
  while (sent < bytes.size()) {
    const auto wrote =
        c.write(id, std::span(bytes).subspan(sent), io::write_option::flush_and_shutdown_write);
    if (!wrote || *wrote == 0)
      return;
    sent += *wrote;
  }
}
// Reads what is there onto `bytes`; true at the stream's end.
bool read_some(connection& c, stream_id id, std::vector<std::byte>& bytes) {
  std::array<std::byte, 2048> part{};
  for (;;) {
    bool end = false;
    const auto got = c.read(id, part, end);
    if (!got || (*got == 0 && !end))
      return false;
    bytes.insert(bytes.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(*got));
    if (end)
      return true;
  }
}
void drain_events(connection& c) {
  event e;
  while (c.poll_event(e)) {
  }
}

// Sends its bytes on one stream, reads the answer to its end, and closes.
struct client_app {
  std::vector<std::byte> up, down;
  std::optional<stream_id> stream;
  std::size_t sent = 0;
  bool ended = false;
  void operator()(connection& c) {
    drain_events(c);
    if (!c.handshake_confirmed() || ended)
      return;
    if (!stream) {
      const auto opened = c.open_stream(stream_kind::bidi);
      if (!opened)
        return;
      stream = *opened;
    }
    write_some(c, *stream, up, sent);
    ended = read_some(c, *stream, down);
    if (ended)
      c.close(0);
  }
};
// Answers the client's first stream with its bytes.
struct echo_app {
  std::vector<std::byte> bytes;
  std::size_t sent = 0;
  bool ended = false;
  void operator()(connection& c) {
    drain_events(c);
    ended = ended || read_some(c, 0, bytes);
    if (ended)
      write_some(c, 0, bytes, sent);
  }
};

struct service {
  service(host& h, refusals r) : sock(h.events, seen, r), driver(sock, h.ex, h.pool, stats) {}
  tally seen;
  socket sock;
  credentials both;
  random::seeded_source entropy{7};
  std::array<std::byte, 32> reset_key{};
  const config cfg{.entropy = random::entropy_ref(entropy), .static_key = reset_key};
  storage memory;
  connection slot{memory.memory()};
  connection* slots[1] = {&slot};
  endpoint ep{endpoint_config{.connection = cfg, .tls = {&both, &credentials::make}}, slots};
  echo_app app;
  time::duration took{}; // the last exchange, without the refusals' sending
  driver_stats stats;
  driver_t driver;
};

struct client {
  explicit client(host& h) : sock(h.events, seen), driver(sock, h.ex, h.pool, stats) {}
  tally seen;
  socket sock;
  storage memory;
  connection c{memory.memory()};
  client_app app;
  driver_stats stats;
  driver_t driver;
};
task<void> exchange(host& h, client& from, service& to, io::cancel_token stop) {
  if (from.c.connect(to.cfg, to.both.client, to_path(to.sock.local_endpoint()), h.ex.now()))
    co_await from.driver.run(from.c, from.app, stop);
}

// 20 KB there and back, after `flood` refusals waiting at the server; false when it takes
// longer than `limit`.
bool echoes(host& h, service& s, int flood, time::duration limit) {
  h.run(provoke(h, s.sock, flood));
  h.ex.spawn(s.driver.serve(s.ep, s.app, h.stop.token()));
  auto from = std::make_unique<client>(h);
  for (int i = 0; i < 20'000; ++i)
    from->app.up.push_back(static_cast<std::byte>(i * 7));
  io::cancel_source stop;
  const time::instant start = h.ex.now();
  typename exec::executor::deadline end(h.ex, stop, start + limit);
  h.run(exchange(h, *from, s, stop.token()));
  s.took = h.ex.now() - start;
  h.finish();
  CHECK(from->app.ended);
  CHECK(from->app.down == from->app.up);
  CHECK_EQ(std::string(s.both.client.machine().alpn()), "echo");
  return from->app.ended;
}
} // namespace

TEST_CASE("layers: a QUIC handshake and a 20 KB echo over iocp") {
  host h;
  auto s = std::make_unique<service>(h, refusals::dropped);
  CHECK(echoes(h, *s, 0, time::seconds(20)));
  CHECK_EQ(s->stats.socket_errors, 0u);
}

TEST_CASE("layers: a flood of refusals never holds up a QUIC server that did not ask") {
  host h;
  auto s = std::make_unique<service>(h, refusals::dropped);
  CHECK(echoes(h, *s, 12, time::seconds(2))); // with a wait after each, it takes over three
  CHECK_EQ(s->seen.refused, 0);
}

TEST_CASE("layers: a QUIC server that has refusals reported waits 1 ms after each but the first, "
          "and serves") {
  host h;
  auto s = std::make_unique<service>(h, refusals::reported);
  // With a wait that doubles it takes far over the limit; without one, less than the 99 ms.
  CHECK(echoes(h, *s, 100, time::seconds(5)));
  CHECK(s->took >= time::milliseconds(99));
  CHECK_EQ(s->seen.refused, 100);
  CHECK_EQ(s->stats.socket_errors, 100u);
}
