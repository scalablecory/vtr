// The datagram driver over the simulator's datagram sockets and the executor's timers: a
// client and a server endpoint handshake and transfer over a link with latency, jitter
// (reordering), loss and duplication from fixed seeds; and the driver's failure handling
// (no buffers) does not spin.
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>

#include "credentials.hpp"
#include <vtr/io/testing/failing.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

using storage = connection_storage<16, 8192, 4096, 64>;
using driver_t = driver<sim::legacy::datagram_socket, exec::executor>;

struct fixture {
  explicit fixture(sim::datagram_config dc, std::uint64_t seed)
      : w(seed), b(w), net(b, dc), vc(w), ex(time::clock_ref(vc)), ent(seed) {
    for (std::size_t i = 0; i < key.size(); ++i)
      key[i] = static_cast<std::byte>(i + seed);
  }
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  sim::virtual_clock vc;
  exec::executor ex;
  fixed_buffer_pool<2048, 16> pool;
  random::seeded_source ent;
  std::array<std::byte, 32> key{};
  io::cancel_source stop;
  const io::ipv4_endpoint server_ep{io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  const io::ipv4_endpoint client_ep{io::ipv4_address::from_octets(10, 0, 0, 2), 50000};

  // Stops the tasks and runs them to their end. Call it before the sockets, stats and
  // connections the tasks use leave scope (they are declared after the fixture).
  bool shutdown() {
    stop.request_cancel();
    return run_until([this] { return ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  ~fixture() { (void)shutdown(); }
  template <class Done>
  bool run_until(Done&& done, time::duration limit) {
    const auto end = w.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= w.poll();
      if (progress)
        continue;
      const auto d = std::min(ex.next_timer(), w.next_event());
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
};

// The application: the client sends `up` on one stream and reads the echo of its length.
struct client_app {
  std::vector<std::byte> up;
  std::size_t sent = 0;
  stream_id id = 0;
  bool opened = false, fin = false;
  std::vector<std::byte> got;
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    if (!c.handshake_confirmed())
      return;
    if (!opened) {
      auto r = c.open_stream(stream_kind::bidi);
      if (!r)
        return;
      id = *r;
      opened = true;
    }
    while (sent < up.size()) {
      const std::size_t n = std::min<std::size_t>(4096, up.size() - sent);
      auto r = c.write(id, std::span(up.data() + sent, n),
                       sent + n == up.size() ? io::write_option::flush_and_shutdown_write
                                             : io::write_option::none);
      if (!r || *r == 0)
        break;
      sent += *r;
    }
    std::array<std::byte, 2048> b{};
    for (;;) {
      bool f = false;
      auto r = c.read(id, b, f);
      if (!r || (*r == 0 && !f))
        break;
      got.insert(got.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(*r));
      if (f) {
        fin = true;
        c.close(0);
        break;
      }
    }
  }
};

// The server: reads each stream to its end, then answers with the bytes reversed.
struct server_app {
  std::vector<std::byte> got;
  bool answered = false;
  std::vector<std::byte> answer;
  std::size_t sent = 0;
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    std::array<std::byte, 2048> b{};
    for (;;) {
      bool f = false;
      auto r = c.read(0, b, f);
      if (!r || (*r == 0 && !f))
        break;
      got.insert(got.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(*r));
      if (f) {
        answered = true;
        answer.assign(got.rbegin(), got.rend());
        break;
      }
    }
    while (answered && sent < answer.size()) {
      const std::size_t n = std::min<std::size_t>(4096, answer.size() - sent);
      auto r = c.write(0, std::span(answer.data() + sent, n),
                       sent + n == answer.size() ? io::write_option::flush_and_shutdown_write
                                                 : io::write_option::none);
      if (!r || *r == 0)
        break;
      sent += *r;
    }
  }
};

struct server_side {
  storage st;
  connection conn{st.memory()};
  fake_tls tls{{.side = role::server, .seed = 9}};
  connection* slots[1] = {&conn};
};

task<void> serve(fixture& f, sim::legacy::datagram_socket& s, endpoint& ep, server_app& app,
                 driver_stats& st) {
  driver_t d(s, f.ex, f.pool, st);
  co_await d.serve(ep, app, f.stop.token());
}

task<void> run_client(fixture& f, sim::legacy::datagram_socket& s, connection& c, fake_tls& tls,
                      const config& cfg, client_app& app, driver_stats& st, bool& done) {
  driver_t d(s, f.ex, f.pool, st);
  if (c.connect(cfg, tls, to_path(f.server_ep), f.ex.now()))
    co_await d.run(c, app, f.stop.token());
  done = true;
}

bool round_trip(sim::datagram_config dc, std::uint64_t seed, std::size_t bytes) {
  fixture f(dc, seed);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto srv = std::make_unique<server_side>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&srv->tls,
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        return static_cast<fake_tls*>(p);
                                      }}},
              srv->slots);
  server_app sapp;
  driver_stats sst, cst;
  f.ex.spawn(serve(f, *ss, ep, sapp, sst));
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  capp.up.resize(bytes);
  for (std::size_t i = 0; i < bytes; ++i)
    capp.up[i] = static_cast<std::byte>(i * 7 + seed);
  bool done = false;
  f.ex.spawn(run_client(f, *cs, client, ctls, cfg, capp, cst, done));
  const bool ok = f.run_until([&] { return done; }, time::seconds(600));
  CHECK(ok);
  CHECK(capp.fin);
  CHECK(sapp.got == capp.up);
  std::vector<std::byte> expect(capp.up.rbegin(), capp.up.rend());
  CHECK(capp.got == expect);
  CHECK(cst.datagrams_out > 0);
  CHECK(sst.datagrams_in > 0);
  CHECK(f.shutdown());
  return ok && capp.got == expect;
}

// Counts the handler's runs for one connection, and serves the others.
struct counting_app {
  server_app& app;
  const connection* watch = nullptr;
  std::size_t calls = 0;
  void operator()(connection& c) {
    if (&c == watch)
      ++calls;
    else
      app(c);
  }
};

task<void> serve_counting(fixture& f, sim::legacy::datagram_socket& s, endpoint& ep,
                          counting_app& app, driver_stats& st) {
  driver_t d(s, f.ex, f.pool, st);
  co_await d.serve(ep, app, f.stop.token());
}

// Counts the closed events the handler polls.
struct closed_counting_app {
  std::size_t closed = 0;
  bool idle = false; // the last closed event was the idle timeout's
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e))
      if (e.kind == event_kind::closed) {
        ++closed;
        idle = c.close_reason().idle;
      }
  }
};

task<void> serve_closed(fixture& f, sim::legacy::datagram_socket& s, endpoint& ep,
                        closed_counting_app& app, driver_stats& st) {
  driver_t d(s, f.ex, f.pool, st);
  co_await d.serve(ep, app, f.stop.token());
}

task<void> run_client_until(fixture& f, sim::legacy::datagram_socket& s, connection& c,
                            fake_tls& tls, const config& cfg, client_app& app, driver_stats& st,
                            io::cancel_token stop, bool& done) {
  driver_t d(s, f.ex, f.pool, st);
  if (c.connect(cfg, tls, to_path(f.server_ep), f.ex.now()))
    co_await d.run(c, app, stop);
  done = true;
}

} // namespace

TEST_CASE("quic adapter: a connection the idle timeout closes runs its handler once more, "
          "which sees the closed event") {
  fixture f({.latency = time::milliseconds(5)}, 11);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto srv = std::make_unique<server_side>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&srv->tls,
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        return static_cast<fake_tls*>(p);
                                      }}},
              srv->slots);
  closed_counting_app sapp;
  driver_stats sst, cst;
  f.ex.spawn(serve_closed(f, *ss, ep, sapp, sst));
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp; // sends nothing
  io::cancel_source client_stop;
  bool done = false;
  f.ex.spawn(run_client_until(f, *cs, client, ctls, cfg, capp, cst, client_stop.token(), done));
  REQUIRE(f.run_until([&] { return srv->conn.handshake_confirmed(); }, time::seconds(10)));
  client_stop.request_cancel(); // the client goes without a CONNECTION_CLOSE
  REQUIRE(f.run_until([&] { return done; }, time::seconds(10)));
  CHECK_EQ(sapp.closed, 0u);
  // The server's idle timeout ends the connection with no datagram and no other slot.
  CHECK(f.run_until([&] { return sapp.closed == 1; }, cfg.idle_timeout * 4));
  CHECK_EQ(sapp.closed, 1u);
  CHECK(sapp.idle);
  CHECK(srv->conn.state() == conn_state::closed);
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: a datagram runs its own connection's handler, not every slot's") {
  // Review P11Q-40: an idle connection in one slot, a 40 KB exchange in the other.
  fixture f({.latency = time::milliseconds(5)}, 7);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  const io::ipv4_endpoint idle_ep{io::ipv4_address::from_octets(10, 0, 0, 3), 50001};
  auto is = sim::legacy::datagram_socket::bind(f.net, idle_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  REQUIRE(is.has_value());
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  struct two_slots {
    storage st[2];
    connection c0{st[0].memory()}, c1{st[1].memory()};
    fake_tls tls[2] = {fake_tls{{.side = role::server, .seed = 9}},
                       fake_tls{{.side = role::server, .seed = 10}}};
    connection* slots[2] = {&c0, &c1};
  };
  auto srv = std::make_unique<two_slots>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {srv.get(),
                                      +[](void* p, std::size_t i) noexcept -> tls_session* {
                                        return &static_cast<two_slots*>(p)->tls[i];
                                      }}},
              srv->slots);
  server_app sapp;
  counting_app counter{sapp, &srv->c0};
  driver_stats sst, cst, ist;
  f.ex.spawn(serve_counting(f, *ss, ep, counter, sst));
  // The idle client takes slot 0 and then says nothing.
  auto ist_mem = std::make_unique<storage>();
  connection idle(ist_mem->memory());
  fake_tls itls({.seed = 4});
  client_app iapp;
  bool idle_done = false;
  f.ex.spawn(run_client(f, *is, idle, itls, cfg, iapp, ist, idle_done));
  REQUIRE(f.run_until([&] { return idle.handshake_confirmed(); }, time::seconds(10)));
  const std::size_t calls_before = counter.calls;
  const std::uint64_t datagrams_before = sst.datagrams_in;
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  capp.up.assign(40'000, std::byte{5});
  bool done = false;
  f.ex.spawn(run_client(f, *cs, client, ctls, cfg, capp, cst, done));
  REQUIRE(f.run_until([&] { return done; }, time::seconds(60)));
  CHECK(capp.fin);
  const std::uint64_t datagrams = sst.datagrams_in - datagrams_before;
  const std::size_t idle_calls = counter.calls - calls_before;
  CHECK(datagrams > 30);
  CHECK(idle_calls * 4 < datagrams); // was one per datagram
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: handshake and a 20 KB exchange over the simulator, clean link") {
  CHECK(round_trip({.latency = time::milliseconds(5)}, 1, 20'000));
}

TEST_CASE("quic adapter: a served connection advertises its datagram pool's buffer size as its "
          "receive limit") {
  fixture f({}, 5);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  REQUIRE(cfg.max_udp_payload_size == 0); // none configured: the pool's size goes out
  REQUIRE(f.pool.buffer_size() > cfg.max_datagram_size);
  auto srv = std::make_unique<server_side>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&srv->tls,
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        return static_cast<fake_tls*>(p);
                                      }}},
              srv->slots);
  server_app sapp;
  driver_stats sst, cst;
  f.ex.spawn(serve(f, *ss, ep, sapp, sst));
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  bool done = false;
  f.ex.spawn(run_client(f, *cs, client, ctls, cfg, capp, cst, done));
  CHECK(f.run_until([&] { return client.handshake_confirmed(); }, time::seconds(60)));
  CHECK_EQ(client.peer_parameters().max_udp_payload_size, f.pool.buffer_size());
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: the same with jitter, loss and duplication, fixed seeds") {
  // Virtual time; load on the shared machine was ~36 when the timeout was set.
  for (std::uint64_t seed = 1; seed <= 4; ++seed)
    CHECK(round_trip({.latency = time::milliseconds(10),
                      .jitter = time::milliseconds(8),
                      .loss = 0.08,
                      .duplicate = 0.05},
                     seed, 30'000));
}

namespace {

// The TLS library's handshake (tls_adapter.hpp) instead of the double: the composition of
// examples/hq.cpp, on the simulator. The examples' credentials, at their fixed clock.
struct real_tls {
  using provider = tls::default_provider;
  using signer = crypto::ecdsa_p256_sha256::signer;
  using client_t = tls_client_session<provider>;
  using server_t = tls_server_session<provider, signer>;
  static constexpr std::string_view alpn[] = {"hq-interop"};
  example::fixed_clock clock;
  random::seeded_source cent{21}, sent{22};
  crypto::hmac_drbg cdrbg =
      std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(cent)}));
  crypto::hmac_drbg sdrbg =
      std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(sent)}));
  std::vector<std::byte> leaf = example::unhex(example::leaf_hex);
  std::vector<std::byte> root = example::unhex(example::root_hex);
  std::span<const std::byte> chain[1] = {leaf};
  signer key = std::move(*signer::from_private(example::leaf_key()));
  x509::certificate anchors[1] = {*x509::parse_trust_anchor(root)};
  tls::x509_authenticator<provider::schemes> auth{anchors};
  server_t::config scfg{.random = sdrbg,
                        .clock = tls::clock_ref(clock),
                        .certificates = chain,
                        .key = key,
                        .alpn = alpn};
  client_t::config ccfg{.random = cdrbg,
                        .clock = tls::clock_ref(clock),
                        .authenticator = auth,
                        .server_name = "server.test",
                        .alpn = alpn};
  std::optional<server_t> s;
  client_t c{ccfg};
};

task<void> run_real_client(fixture& f, sim::legacy::datagram_socket& s, connection& c,
                           tls_session& tls, const config& cfg, client_app& app, driver_stats& st,
                           bool& done) {
  driver_t d(s, f.ex, f.pool, st);
  if (c.connect(cfg, tls, to_path(f.server_ep), f.ex.now()))
    co_await d.run(c, app, f.stop.token());
  done = true;
}

bool real_round_trip(sim::datagram_config dc, std::uint64_t seed, std::size_t bytes) {
  fixture f(dc, seed);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto t = std::make_unique<real_tls>();
  struct one_slot {
    storage st;
    connection conn{st.memory()};
    connection* slots[1] = {&conn};
  };
  auto srv = std::make_unique<one_slot>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {t.get(),
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        auto* r = static_cast<real_tls*>(p);
                                        r->s.emplace(r->scfg);
                                        return &*r->s;
                                      }}},
              srv->slots);
  server_app sapp;
  driver_stats sst, cst;
  f.ex.spawn(serve(f, *ss, ep, sapp, sst));
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  client_app capp;
  capp.up.resize(bytes);
  for (std::size_t i = 0; i < bytes; ++i)
    capp.up[i] = static_cast<std::byte>(i * 7 + seed);
  bool done = false;
  f.ex.spawn(run_real_client(f, *cs, client, t->c, cfg, capp, cst, done));
  const bool ok = f.run_until([&] { return done; }, time::seconds(600));
  CHECK(ok);
  CHECK(t->c.complete());
  CHECK_EQ(std::string(t->c.machine().alpn()), "hq-interop");
  CHECK(capp.fin);
  std::vector<std::byte> expect(capp.up.rbegin(), capp.up.rend());
  CHECK(capp.got == expect);
  CHECK(f.shutdown());
  return ok && capp.got == expect;
}

} // namespace

TEST_CASE("quic adapter: a TLS 1.3 handshake (the TLS library) and an exchange on the "
          "simulator, clean and lossy") {
  CHECK(real_round_trip({.latency = time::milliseconds(5)}, 1, 20'000));
  for (std::uint64_t seed = 2; seed <= 3; ++seed)
    CHECK(real_round_trip({.latency = time::milliseconds(10),
                           .jitter = time::milliseconds(8),
                           .loss = 0.08,
                           .duplicate = 0.05},
                          seed, 30'000));
}

namespace {

using spare_pool = fixed_buffer_pool<2048, 4>;

task<void> serve_from(fixture& f, sim::legacy::datagram_socket& s, endpoint& ep, server_app& app,
                      buffer_pool& pool, driver_stats& st) {
  driver_t d(s, f.ex, pool, st);
  co_await d.serve(ep, app, f.stop.token());
}

// Runs what is ready, due and delivered, at most `steps` rounds and `limit` of virtual time:
// true when nothing is left before the limit (the driver is suspended on something that has
// not happened), false when a round limit or the time limit ended it.
bool settle(fixture& f, int steps, time::duration limit) {
  const auto end = f.w.now() + limit;
  for (int i = 0; i < steps; ++i) {
    bool progress = f.ex.fire_timers() > 0;
    progress |= f.ex.run_ready(64) > 0;
    progress |= f.w.poll();
    if (progress)
      continue;
    const auto d = std::min(f.ex.next_timer(), f.w.next_event());
    if (d == time::instant::max() || d > end)
      return true;
    f.w.wait(d);
  }
  return false;
}

// Sends 1200 bytes that are no QUIC packet the endpoint knows, from `s` to the server.
task<void> send_junk(fixture& f, sim::legacy::datagram_socket& s) {
  vtr::lease junk = f.pool.try_acquire();
  REQUIRE(!junk.empty());
  junk.append(1200)[0] = std::byte{0xc0};
  (void)co_await s.send_to(std::move(junk), f.server_ep);
}

task<void> client_on_failing(fixture& f, io::testing::failing_datagram_socket& s, connection& c,
                             fake_tls& tls, const config& cfg, client_app& app, buffer_pool& pool,
                             driver_stats& st) {
  driver<io::testing::failing_datagram_socket, exec::executor> d(s, f.ex, pool, st);
  if (c.connect(cfg, tls, to_path(f.server_ep), f.ex.now()))
    co_await d.run(c, app, f.stop.token());
}

} // namespace

TEST_CASE("quic adapter: an empty datagram pool drops and counts each datagram, and the "
          "driver waits on the next receive, not a timer") {
  fixture f({.latency = time::milliseconds(5)}, 11);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto cs = sim::legacy::datagram_socket::bind(f.net, f.client_ep);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  // The server's pool holds one buffer when the driver starts: its reserve.
  spare_pool pool;
  std::vector<vtr::lease> held;
  for (int i = 0; i < 3; ++i) {
    held.push_back(pool.try_acquire());
    REQUIRE(!held.back().empty());
  }
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto srv = std::make_unique<server_side>();
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&srv->tls,
                                      +[](void* p, std::size_t) noexcept -> tls_session* {
                                        return static_cast<fake_tls*>(p);
                                      }}},
              srv->slots);
  server_app sapp;
  driver_stats sst, cst;
  f.ex.spawn(serve_from(f, *ss, ep, sapp, pool, sst));
  const time::instant started = f.w.now();
  REQUIRE(settle(f, 1000, time::seconds(10)));
  CHECK_EQ(pool.available(), 0U); // the reserve is lent to the receive
  CHECK_EQ(f.ex.armed_timers(), 0U);
  // Five datagrams while the pool stays empty: each dropped and counted, none waited out.
  for (int i = 0; i < 5; ++i) {
    f.ex.spawn(send_junk(f, *cs));
    REQUIRE(settle(f, 1000, time::seconds(10)));
    CHECK_EQ(sst.no_buffer, static_cast<std::uint64_t>(i + 1));
    CHECK_EQ(f.ex.armed_timers(), 0U);
  }
  CHECK_EQ(sst.datagrams_in, 0U);
  CHECK_EQ(sst.socket_errors, 0U);
  CHECK(f.w.now() - started < time::milliseconds(100)); // five deliveries, no back-off
  CHECK_EQ(pool.available(), 0U);
  // With buffers again, a client's handshake and exchange complete: the Initial that met
  // the empty pool is dropped too, and QUIC sends it again.
  held.clear();
  auto cs2 = sim::legacy::datagram_socket::bind(
      f.net, io::ipv4_endpoint{io::ipv4_address::from_octets(10, 0, 0, 2), 50002});
  REQUIRE(cs2.has_value());
  auto cst_mem = std::make_unique<storage>();
  connection client(cst_mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  capp.up.assign(3000, std::byte{9});
  bool done = false;
  f.ex.spawn(run_client(f, *cs2, client, ctls, cfg, capp, cst, done));
  REQUIRE(f.run_until([&] { return capp.fin; }, time::seconds(60)));
  CHECK_EQ(sst.no_buffer, 6U);
  CHECK(sapp.got == capp.up);
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: a send refused for want of space is dropped without a wait, a "
          "failed receive still waits") {
  fixture f({.latency = time::milliseconds(5)}, 12);
  io::testing::failing_datagram_socket s{.err = io::error::no_buffer_space};
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto mem = std::make_unique<storage>();
  connection client(mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  driver_stats st;
  f.ex.spawn(client_on_failing(f, s, client, ctls, cfg, capp, f.pool, st));
  // The first turn, before any time passes: the Initial's send is refused and counted, and
  // the receive is posted at once (a wait after the send would leave it for later).
  (void)f.ex.run_ready(64);
  CHECK_EQ(s.sends, 1U);
  CHECK_EQ(st.no_buffer, 1U);
  CHECK_EQ(s.receives, 1U);
  CHECK_EQ(st.socket_errors, 1U);
  // A refused receive is a failure: its back-off (1 ms doubling to 16 ms for want of room)
  // bounds the turns.
  (void)settle(f, 100000, time::seconds(10));
  CHECK_EQ(st.no_buffer, s.sends);
  CHECK_EQ(st.socket_errors, s.receives);
  CHECK(s.receives < 10'000 / 16 + 10);
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: with no buffer at all, a send stays with the connection and the wait "
          "lasts until the connection's timer") {
  fixture f({.latency = time::milliseconds(5)}, 13);
  io::testing::failing_datagram_socket s{.err = io::error::io_failure};
  spare_pool pool;
  std::vector<vtr::lease> held;
  for (int i = 0; i < 4; ++i) {
    held.push_back(pool.try_acquire());
    REQUIRE(!held.back().empty());
  }
  const config cfg{.entropy = random::entropy_ref(f.ent), .static_key = f.key};
  auto mem = std::make_unique<storage>();
  connection client(mem->memory());
  fake_tls ctls({.seed = 3});
  client_app capp;
  driver_stats st;
  f.ex.spawn(client_on_failing(f, s, client, ctls, cfg, capp, pool, st));
  // Before any time passes: the send found no buffer and the wait none either, both counted,
  // neither waited out; the wait is on the connection's timer, not a back-off.
  (void)f.ex.run_ready(64);
  CHECK_EQ(st.no_buffer, 2U);
  CHECK_EQ(s.sends, 0U);
  CHECK_EQ(s.receives, 0U);
  CHECK_EQ(f.ex.armed_timers(), 1U);
  CHECK(f.ex.next_timer() == client.next_timeout());
  CHECK(f.shutdown());
}

TEST_CASE("quic adapter: path addresses convert both ways") {
  const io::ipv4_endpoint e4{io::ipv4_address::from_octets(192, 0, 2, 7), 4433};
  CHECK(from_path<io::ipv4_endpoint>(to_path(e4)) == e4);
  io::ipv6_address a;
  a.bytes[0] = 0x20;
  a.bytes[15] = 9;
  const io::ipv6_endpoint e6{a, 443};
  CHECK(from_path<io::ipv6_endpoint>(to_path(e6)) == e6);
  CHECK(!(to_path(e4) ==
          to_path(io::ipv4_endpoint{io::ipv4_address::from_octets(192, 0, 2, 7), 4434})));
}
