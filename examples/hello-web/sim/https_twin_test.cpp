// hello-web on HTTPS, simulated: https/hello_https.cpp (hello.cpp's table, with a
// web::https argument to run) on the simulated web host over the native stack, with a
// scripted DNS server and upstream for /now, and clients of both schemes on one segment
// with fixed seeds. The HTTPS clients verify the server's chain to the test root for
// vtr.local. Host 1 serves DNS, 2 the application, 3 the upstream, 4 is the client.
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/https.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

constexpr std::string_view upstream_date = "Mon, 14 Dec 2026 12:00:00 GMT";

// One upstream connection: the request read to its blank line, then a 200 with a Date
// field and no body.
task<void> upstream_connection(net::legacy::tcp_stream s, buffer_pool& pool,
                               io::cancel_token stop) {
  std::string seen;
  vtr::lease in = pool.try_acquire();
  while (seen.find("\r\n\r\n") == std::string::npos) {
    auto c = co_await s.read(std::move(in), stop);
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    seen.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
  }
  std::string text = "HTTP/1.1 200 OK\r\nDate: ";
  text.append(upstream_date).append("\r\nContent-Length: 0\r\n\r\n");
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(s, std::move(out), stop, io::write_option::flush);
  (void)co_await s.read(std::move(in), stop); // until the client closes
}

task<void> upstream(net::legacy::tcp_listener& listener, buffer_pool& pool, exec::executor& ex,
                    io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s)
      co_return;
    ex.spawn(upstream_connection(std::move(*s), pool, stop));
  }
}

// What the client saw: the status code (0: no response), the body, and for HTTPS whether
// the handshake completed.
struct reply {
  int code = 0;
  std::string body;
  bool handshake = false;
};

// The response's status and body from its whole text.
void parse_reply(const std::string& text, reply* out) {
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// `path` as a request with Connection: close in a buffer of `pool`.
vtr::lease request_of(buffer_pool& pool, const std::string& path) {
  const std::string request =
      "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  return req;
}

// Reads `s` to its end into `text`.
template <class Stream>
task<void> read_all(Stream& s, buffer_pool& pool, std::string* text) {
  for (;;) {
    auto c = co_await s.read(pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    const auto b = c.buffer.bytes();
    text->append(reinterpret_cast<const char*>(b.data()), b.size());
  }
}

// GET `path` over plain HTTP on port 80.
task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  if (!(co_await io::write_all(*s, request_of(pool, path), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  co_await read_all(*s, pool, &text);
  parse_reply(text, out);
}

using provider = tls::default_provider;
using authenticator = tls::x509_authenticator<provider::schemes>;
using client_config = tls::client_config<provider, authenticator>;

// Wall time in the simulation: a fixed start plus the virtual time, inside the test
// certificates' validity.
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};

// The client's TLS: a DRBG from a fixed seed, the wall clock, the test root, vtr.local.
struct client_tls {
  explicit client_tls(exec::executor& ex) : entropy(0x636c74), clock{&ex} {}
  random::seeded_source entropy;
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  virtual_wall_clock clock;
  x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  authenticator auth{anchors};
  client_config cfg{.random = drbg,
                    .clock = tls::clock_ref(clock),
                    .authenticator = auth,
                    .server_name = "vtr.local"};
  // One connection's TLS memory.
  std::array<std::byte, tls::max_record> in{};
  std::array<std::byte, 8192> out{};
  std::array<std::byte, 4096> plain{};
  std::array<std::byte, 8192> storage{}; // the server's Certificate, reassembled
};

// GET `path` over HTTPS on port 443: the handshake, the request, the response read to the
// server's close.
task<void> get_secure(net::stack& client, buffer_pool& pool, client_tls& tls_side, std::string path,
                      reply* out) {
  auto s = co_await net::legacy::tcp_connect(client, {addr(2), 443}, {});
  if (!s)
    co_return;
  using conn_type = tls::client<provider>;
  conn_type conn(tls_side.cfg, tls_side.storage);
  tls::stream_state<conn_type, net::tcp_stream> state(
      conn, std::move(*s),
      tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
  bool shaken = false;
  try {
    shaken = co_await state.handshake({});
  } catch (const vtr::failure&) {
    shaken = false;
  }
  out->handshake = shaken;
  if (shaken) {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    if ((co_await hs.write(request_of(pool, path), {}, io::write_option::flush)).status) {
      std::string text;
      co_await read_all(hs, pool, &text);
      parse_reply(text, out);
    }
  }
  state.close();
  co_await state.quiesce();
}

struct twin {
  explicit twin(std::uint64_t seed = 1, sim::link_config link = {})
      : env(random::key{seed, 2}), sim(seed, link) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    script.hosts[0] = {"example.com", addr(3), 300};
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener.emplace(*net::legacy::tcp_listen(sim.hosts[2]->net, 80));
    sim.ex.spawn(upstream(*listener, upstream_pool, sim.ex, stop.token()));
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    // Every task (the servers, their connections, the DNS server, the upstream) ends before
    // the pools their leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    return out;
  }
  reply request_secure(std::string path) {
    reply out;
    REQUIRE(sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side, std::move(path), &out),
                    seconds(120)));
    return out;
  }

  // The pools and the environment (which owns the application's pools) before the
  // network: its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<4096, 32> upstream_pool, client_pool;
  web::sim_host::environment env;
  net::testing::sim_network sim;
  std::optional<client_tls> tls_side{std::in_place, sim.ex};
  std::optional<net::udp_socket> dns_socket;
  std::optional<net::legacy::tcp_listener> listener;
  dns::testing::server_script script;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web https twin: one table answers on HTTP and on HTTPS alike") {
  twin t;
  REQUIRE(t.started == 0);
  REQUIRE(t.env.https != nullptr);
  const auto plain = t.request("/");
  CHECK_EQ(plain.code, 200);
  CHECK_EQ(plain.body, "Hello from vtr!\n"sv);
  const auto secure = t.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK_EQ(secure.body, "Hello from vtr!\n"sv);
  const auto item = t.request_secure("/items/2");
  CHECK_EQ(item.code, 200);
  CHECK_EQ(item.body, "ship"sv);
  CHECK_EQ(t.request_secure("/items/7").code, 404);
  CHECK_EQ(t.request("/items/7").code, 404);
  CHECK_EQ(t.request_secure("/nowhere").code, 404);
  CHECK_EQ(t.request("/nowhere").code, 404);
  // One router behind both ports: its refusals (a path no route has) and the server's
  // requests count both schemes.
  CHECK_EQ(t.env.router->not_found, 2u);
  CHECK_EQ(t.env.server->requests, 7u);
  CHECK_EQ(t.env.https->handshakes, 4u);
  CHECK_EQ(t.env.https->handshake_failures, 0u);
  // Each scheme was admitted under the one budget.
  CHECK_EQ(t.env.https_budget->peak[0], 1u);
  CHECK_EQ(t.env.https_budget->peak[1], 1u);
}

TEST_CASE("hello-web https twin: /now over HTTPS awaits the upstream through the fetcher") {
  twin t;
  const auto now = t.request_secure("/now");
  CHECK_EQ(now.code, 200);
  CHECK_EQ(now.body, upstream_date);
  CHECK_EQ(t.env.fetches->ok, 1u);
  CHECK_EQ(t.env.router->no_room, 0u);
}

TEST_CASE("hello-web https twin: a client that asked for another name gets no answer") {
  twin t;
  // The certificate is for vtr.local: the client refuses the server and sends no request.
  t.tls_side->cfg.server_name = "other.local";
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  CHECK_EQ(refused.code, 0);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  CHECK_EQ(t.env.server->requests, 0u);
}

TEST_CASE("hello-web https twin: on a lossy, duplicating, reordering link HTTPS is answered") {
  const sim::link_config faults{
      .latency = microseconds(200), .jitter = microseconds(400), .loss = 0.05, .duplicate = 0.02};
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    twin t(seed, faults);
    const auto secure = t.request_secure("/items/0");
    CHECK_EQ(secure.code, 200);
    CHECK_EQ(secure.body, "boot"sv);
    CHECK_EQ(t.request("/").code, 200);
  }
}

// The check the host makes when an application asks for web::mdns and web::https: the
// leaf's subjectAltName must cover <label>.local.
TEST_CASE("hello-web https twin: the test leaf covers vtr.local and no other mDNS name") {
  const std::span<const std::byte> chain[] = {
      std::as_bytes(std::span(web_app::credentials::leaf)),
      std::as_bytes(std::span(web_app::credentials::intermediate))};
  CHECK(web_host::leaf_covers(chain, "vtr.local"));
  CHECK(!web_host::leaf_covers(chain, "other.local"));
  CHECK(!web_host::leaf_covers(chain, "vtr"));
  CHECK(!web_host::leaf_covers(tls::certificate_chain{}, "vtr.local"));
  // The intermediate has no name for vtr.local: only the leaf counts.
  const std::span<const std::byte> intermediate_first[] = {chain[1], chain[0]};
  CHECK(!web_host::leaf_covers(intermediate_first, "vtr.local"));
  // The label the application gives, with ".local" added, passes (a panic otherwise).
  const web::tls_credentials credentials(
      chain, std::as_bytes(std::span<const std::uint8_t, 32>(web_app::credentials::key)));
  web_host::require_leaf_covers(credentials, "vtr");
}
