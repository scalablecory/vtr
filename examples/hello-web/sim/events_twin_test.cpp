// hello_web_events (tests/events_app.cpp) on the simulated web host: its event log seen
// end to end where hello.cpp does not reach it. An awaited route's answer and its throw,
// the fetcher's DNS answers, and the TLS handshakes, completed and failed. Host 1 serves
// DNS (upstream.test is host 3), 2 the application, 3 the upstream (a 200 with a Date and
// no body), 4 is the client; one segment, fixed seeds.
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/recording.hpp>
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
// field and no body; then the connection held until the client closes it.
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
  (void)co_await s.read(std::move(in), stop);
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

// The client's TLS: a DRBG from a fixed seed, the wall clock, the test root, `name` asked.
// Mirrored in sim/https_twin_test.cpp (client_tls): change both.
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
// server's close. Mirrored in sim/https_twin_test.cpp (get_secure): change both.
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
    script.hosts[0] = {"upstream.test", addr(3), 300};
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
    // Every task (the servers, their connections, the DNS server, the upstream) ends
    // before the pools their leases come from.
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
  // What the event log recorded so far (the drain given a millisecond to run), each as
  // "LEVEL CATEGORY MESSAGE".
  std::vector<std::string> logged() {
    (void)sim.run_until([] { return false; }, milliseconds(1));
    std::vector<std::string> out;
    REQUIRE(env.log != nullptr);
    for (std::size_t i = 0; i < env.log->size(); ++i) {
      const log::record& r = (*env.log)[i];
      std::array<char, 256> buf{};
      out.push_back(std::string(1, log::level_letter(r.lvl())) + " " + std::string(r.cat().text()) +
                    " " + std::string(env.log->message(i, buf)));
    }
    return out;
  }
  // The recorded lines that start with `prefix`.
  std::vector<std::string> lines(std::string_view prefix) {
    std::vector<std::string> out;
    for (std::string& line : logged())
      if (line.starts_with(prefix))
        out.push_back(std::move(line));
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

TEST_CASE("hello-web events twin: an awaited route's answer is logged once, with its status") {
  twin t;
  REQUIRE(t.started == 0);
  const auto got = t.request("/fetch");
  CHECK_EQ(got.code, 200);
  CHECK_EQ(got.body, upstream_date);
  const auto answered = t.lines("I http GET /fetch ");
  REQUIRE(answered.size() == 1u);
  CHECK(answered[0].starts_with("I http GET /fetch HTTP/1.1 200 "));
  CHECK(t.lines("E http ").empty()); // not also as a throw
}

TEST_CASE("hello-web events twin: an awaited route that throws is logged once, as an error") {
  twin t;
  CHECK_EQ(t.request("/fetch/fail").code, 500);
  const auto failed = t.lines("E http GET /fetch/fail ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("E http GET /fetch/fail HTTP/1.1 threw: 500 "));
  CHECK(t.lines("I http GET /fetch/fail ").empty());
  CHECK_EQ(t.request("/").code, 200); // and the next request as before
  CHECK_EQ(t.lines("I http GET / ").size(), 1u);
}

TEST_CASE("hello-web events twin: the fetcher's lookup is logged with the address it found") {
  twin t;
  CHECK_EQ(t.request("/fetch").code, 200);
  const auto found = t.lines("I dns ");
  REQUIRE(found.size() == 1u);
  CHECK_EQ(found[0], "I dns upstream.test → 10.0.0.3"sv);
}

TEST_CASE("hello-web events twin: an HTTPS handshake is logged with its ALPN") {
  twin t;
  const auto secure = t.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  const auto shaken = t.lines("I tls ");
  REQUIRE(shaken.size() == 1u);
  CHECK_EQ(shaken[0], "I tls handshake, ALPN (none)"sv);
  CHECK_EQ(t.lines("I http GET / HTTP/1.1 200 ").size(), 1u);
}

TEST_CASE("hello-web events twin: a handshake the client refuses is logged as a warning with "
          "its alert") {
  twin t;
  // The certificate is for vtr.local: the client refuses it with an alert.
  t.tls_side->cfg.server_name = "other.local";
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  const auto failed = t.lines("W tls ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("W tls handshake failed: the client's alert "));
  CHECK(t.lines("I tls ").empty());
}
