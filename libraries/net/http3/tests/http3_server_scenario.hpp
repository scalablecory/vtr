// http3's server tests: one http3::server (server.hpp) and one HTTP/3 test client
// (vtr/http3/testing/client.hpp) over the simulator's datagram network and the executor's
// timers, QUIC's handshake from quic's test double (fake_tls), and the heaps the cases
// meter or refuse. Shared by http3_server_test.cpp and http3_server_bounds_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace http3_server_scenario {

using namespace vtr;
namespace h3 = vtr::http3;

// Each stream's receive ring, which is its flow-control window (connection_storage).
inline constexpr std::size_t stream_window = 8192;
// More sent packets than a turn of quic::driver has.
using storage = quic::connection_storage<32, stream_window, 4096, 256>;
// With SENDS_TOGETHER (a definition of the test's target) the driver has several sends on their way
// at once: a simulated socket can, and doesn't say so by itself.
#ifdef SENDS_TOGETHER
inline constexpr bool several_sends = true;
#else
inline constexpr bool several_sends = false;
#endif
struct socket_t : sim::legacy::datagram_socket {
  static constexpr bool sends_together = several_sends;
  static io::result<socket_t> bind(sim::datagram_network& network, io::ipv4_endpoint at) {
    auto bound = sim::legacy::datagram_socket::bind(network, at);
    if (!bound)
      return std::unexpected(bound.error());
    return socket_t{std::move(*bound)};
  }
};
static_assert(io::together_datagram_socket<socket_t> == several_sends);

struct fixture {
  explicit fixture(sim::datagram_config dc = {.latency = time::milliseconds(5)},
                   std::uint64_t seed = 1)
      : world(seed), backend(world), net(backend, dc), vc(world), ex(time::clock_ref(vc)),
        ent(seed) {
    for (std::size_t i = 0; i < key.size(); ++i)
      key[i] = static_cast<std::byte>(i + seed);
  }
  ~fixture() { (void)shutdown(); }
  bool shutdown() {
    stop.request_cancel();
    return run_until([this] { return ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  template <class Done>
  bool run_until(Done&& done, time::duration limit = time::seconds(30)) {
    const auto end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const auto d = std::min(ex.next_timer(), world.next_event());
      if (d == time::instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
  }
  quic::config qcfg() {
    quic::config c{.entropy = random::entropy_ref(ent), .static_key = key};
    c.max_streams_bidi = 8;
    c.max_streams_uni = 8;
    c.max_udp_payload_size = accepts;
    return c;
  }
  std::size_t accepts = 0; // the largest datagram that a client says it takes (0: 1,200 octets)

  sim::world world;
  sim::io_backend backend;
  sim::datagram_network net;
  sim::virtual_clock vc;
  exec::executor ex;
  fixed_buffer_pool<2048, 64> datagrams;
  fixed_buffer_pool<1024, 32> responses;
  alloc::arena_memory memory{.page_bytes = 1024};
  random::seeded_source ent;
  std::array<std::byte, 32> key{};
  io::cancel_source stop;
  const io::ipv4_endpoint server_ep{io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  const io::ipv4_endpoint client_ep{io::ipv4_address::from_octets(10, 0, 0, 2), 50000};
};

// The server's QUIC side: `Slots` slots, each a `Memory` with its handshake double.
template <std::size_t Slots = 1, class Memory = storage>
struct server_side {
  std::array<Memory, Slots> st;
  std::array<quic::connection, Slots> conn = make_conns(std::make_index_sequence<Slots>{});
  std::array<quic::testing::fake_tls, Slots> tls = make_tls(std::make_index_sequence<Slots>{});
  std::array<quic::connection*, Slots> slots = make_slots(std::make_index_sequence<Slots>{});
  // A fresh double for each connection a slot takes (a slot is reused).
  static quic::tls_session* make(void* p, std::size_t slot) noexcept {
    auto* self = static_cast<server_side*>(p);
    if (self->used[slot]) {
      std::destroy_at(&self->tls[slot]);
      std::construct_at(&self->tls[slot], quic::testing::fake_tls_options{
                                              .side = quic::role::server,
                                              .seed = static_cast<std::uint8_t>(9 + slot)});
    }
    self->used[slot] = true;
    return &self->tls[slot];
  }
  std::array<bool, Slots> used{}; // whether the slot's double has served a connection

private:
  template <std::size_t... I>
  std::array<quic::connection, Slots> make_conns(std::index_sequence<I...>) {
    return {quic::connection{st[I].memory()}...};
  }
  template <std::size_t... I>
  static std::array<quic::testing::fake_tls, Slots> make_tls(std::index_sequence<I...>) {
    return {quic::testing::fake_tls{{.side = quic::role::server, .seed = 9 + I}}...};
  }
  template <std::size_t... I>
  std::array<quic::connection*, Slots> make_slots(std::index_sequence<I...>) {
    return {&conn[I]...};
  }
};

template <class Server>
task<void> serve(Server& s, quic::endpoint& ep, io::cancel_token stop, bool& ended) {
  co_await s.serve(ep, stop);
  ended = true;
}

// What a serve's watch saw: its calls, and the states of the connection they read.
struct turn_log {
  std::size_t turns = 0, handshaking = 0, confirmed = 0;
  void turned(const quic::connection& c) noexcept {
    ++turns;
    handshaking += c.state() == quic::conn_state::handshaking ? 1 : 0;
    confirmed += c.handshake_confirmed() ? 1 : 0;
  }
};

// A watch with a say: there is no room for the client of `its` once its handshake is complete.
struct no_room {
  quic::connection* its = nullptr;
  std::size_t refused = 0;
  bool may_go_on(const quic::connection& c) noexcept {
    if (c.state() != quic::conn_state::established)
      return true;
    ++refused;
    quic::endpoint::refuse(*its);
    return false;
  }
  void turned(const quic::connection&) noexcept {}
};

template <class Server, class Watch>
task<void> serve_watched(Server& s, quic::endpoint& ep, io::cancel_token stop, bool& ended,
                         Watch& watch) {
  co_await s.serve(ep, stop, watch);
  ended = true;
}

// With a time for the last answers, for a handler with an object for each request.
template <class Server>
task<void> serve_to_cut(Server& s, quic::endpoint& ep, io::cancel_token stop, io::cancel_token cut,
                        bool& ended, turn_log* watch) {
  if (watch != nullptr)
    co_await s.serve(ep, stop, cut, *watch);
  else
    co_await s.serve(ep, stop, cut);
  ended = true;
}

inline task<void> fetch(fixture& f, socket_t& sock, quic::connection& c,
                        quic::testing::fake_tls& tls, h3::testing::client& app, bool& done) {
  quic::driver_stats st;
  quic::driver<socket_t, exec::executor> d(sock, f.ex, f.datagrams, st);
  if (c.connect(f.qcfg(), tls, quic::to_path(f.server_ep), f.ex.now()))
    co_await d.run(c, app, f.stop.token());
  done = true;
}

// One server with `Handler` (its tasks' frames from `Frames`, `Slots` QUIC slots, its socket a
// `Socket` made from the network's, its connections in a `Memory` each) and one client, whose
// windows are those of `Client`, run until the client's requests are done.
template <class Handler, class Frames = alloc::default_pool, std::size_t Slots = 1,
          class Socket = socket_t, class Client = storage, class Memory = storage>
struct scenario {
  using side = server_side<Slots, Memory>;
  explicit scenario(Handler& handler, sim::datagram_config dc = {.latency = time::milliseconds(5)},
                    std::uint64_t seed = 1, h3::server_config cfg = {}, turn_log* watch = nullptr,
                    no_room* full = nullptr, std::span<quic::closed_connection> records = {})
      : fx(dc, seed), config(cfg), srv(std::make_unique<side>()),
        ep(quic::endpoint_config{.connection = fx.qcfg(), .tls = {srv.get(), &side::make}},
           srv->slots, records),
        ss(*socket_t::bind(fx.net, fx.server_ep)), cs(*socket_t::bind(fx.net, fx.client_ep)),
        server(ss, fx.ex, fx.datagrams, fx.responses, handler, fx.memory, config, stats, dstats,
               frames),
        cmem(std::make_unique<Client>()), client(cmem->memory()) {
    if constexpr (h3::handler_for_each<Handler>)
      fx.ex.spawn(serve_to_cut(server, ep, halt.token(), cut.token(), served, watch));
    else if (watch != nullptr)
      fx.ex.spawn(serve_watched(server, ep, halt.token(), served, *watch));
    else if (full != nullptr)
      fx.ex.spawn(serve_watched(server, ep, halt.token(), served, *full));
    else
      fx.ex.spawn(serve(server, ep, halt.token(), served));
  }
  ~scenario() { (void)fx.shutdown(); }
  bool run() {
    fx.ex.spawn(fetch(fx, cs, client, ctls, app, fetched));
    return fx.run_until([&] { return fetched; }, time::seconds(120));
  }

  fixture fx;
  // The server's stop: the fixture's (every task's), or this one's alone (`stop_server`).
  io::linked_cancel_source halt{fx.stop.token()};
  void stop_server() noexcept { halt.source().request_cancel(); }
  io::cancel_source cut; // of serve_to_cut
  h3::server_config config;
  std::unique_ptr<side> srv;
  quic::endpoint ep;
  Socket ss;
  socket_t cs;
  h3::server_stats stats{};
  quic::driver_stats dstats{};
  Frames frames{};
  h3::server<Socket, exec::executor, Handler, Frames> server;
  std::unique_ptr<Client> cmem;
  quic::connection client;
  quic::testing::fake_tls ctls{{.seed = 3}};
  h3::testing::client app;
  bool served = false, fetched = false;
};

// A heap that counts the octets it has out, and their most.
struct heap_meter {
  std::size_t out = 0, peak = 0;
};
inline void* meter_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& m = *static_cast<heap_meter*>(ctx);
  m.out += bytes;
  m.peak = m.out > m.peak ? m.out : m.peak;
  return alloc::default_take(nullptr, bytes, align);
}
inline void meter_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<heap_meter*>(ctx)->out -= bytes;
  alloc::default_give(nullptr, block, bytes, align);
}

inline h3::testing::exchange get(std::string path) {
  h3::testing::exchange x;
  x.path = std::move(path);
  return x;
}

// Buffered: the path back, with a field and the content type.
struct buffered_handler {
  void operator()(const http::request& rq, http::response& rs) {
    (void)rs.add_field("X-Path", rq.path());
    rs.content_type = "text/plain";
    (void)rs.write(rq.target());
  }
};

// Awaited: waits `delay` on the executor's timers ("/slow"; else a millisecond), then
// answers its path.
struct awaited_handler {
  exec::executor* ex;
  time::duration delay;
  std::size_t started = 0, finished = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++started;
    const std::string_view path = rq.path();
    co_await io::pause_until(*ex, ex->now() + (path == "/slow" ? delay : time::milliseconds(1)),
                             rq.stop());
    (void)rs.write(path);
    ++finished;
  }
};

// Makes the quiet client take a turn (and send what was queued since): the server's
// connection in slot `slot` sends it a PING.
template <class Scenario>
void poke(Scenario& sc, std::size_t slot = 0) {
  (void)sc.srv->conn[slot].ping();
  sc.server.datagram_driver().wake(sc.srv->conn[slot]);
}

// Another client, at an address and port of its own, with its own stop; it asks "/" and
// keeps its connection open.
struct peer {
  peer(fixture& f, io::ipv4_endpoint at, std::uint8_t seed)
      : fx(&f), sock(*socket_t::bind(f.net, at)), mem(std::make_unique<storage>()),
        conn(mem->memory()), tls({.seed = seed}) {
    app.close_when_done = false;
    app.requests.push_back(get("/"));
  }
  peer(const peer&) = delete;
  peer& operator=(const peer&) = delete;
  ~peer() { // its driver, if it runs, ends before what it uses goes
    stop.request_cancel();
    if (started)
      (void)fx->run_until([this] { return done; }, time::seconds(5));
  }
  fixture* fx;
  socket_t sock;
  std::unique_ptr<storage> mem;
  quic::connection conn;
  quic::testing::fake_tls tls;
  h3::testing::client app;
  io::cancel_source stop;
  bool started = false, done = false; // its driver was started, and has returned
};

inline task<void> dial(fixture& f, peer& p) {
  p.started = true;
  quic::driver_stats st;
  quic::driver<socket_t, exec::executor> d(p.sock, f.ex, f.datagrams, st);
  if (p.conn.connect(f.qcfg(), p.tls, quic::to_path(f.server_ep), f.ex.now()))
    co_await d.run(p.conn, p.app, p.stop.token());
  p.done = true;
}

// An address of the simulated network's 10.0.0.0/24 (the server is 10.0.0.1).
inline io::ipv4_endpoint at(std::uint8_t host, std::uint16_t port) {
  return {io::ipv4_address::from_octets(10, 0, 0, host), port};
}

} // namespace http3_server_scenario
