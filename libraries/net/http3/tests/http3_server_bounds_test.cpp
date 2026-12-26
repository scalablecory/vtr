// http3::server's bounds and refusals (server.hpp) over the simulator's datagram network,
// against the HTTP/3 test client: a 503 that cannot be sent releasing its request, a
// streaming handler's invalid status answered 500, the stall deadline on a response, the
// connections from one address, and a stop's GOAWAY and drain.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

namespace {

// A heap that refuses `refusals` takes from the `refuse_at`-th one counted from `takes` = 0,
// and counts the octets it has out.
struct heap_gate {
  std::size_t out = 0, takes = 0, refused = 0;
  std::size_t refuse_at = ~std::size_t{0}, refusals = 0;
};
void* gate_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& g = *static_cast<heap_gate*>(ctx);
  const std::size_t n = g.takes++;
  if (n >= g.refuse_at && n - g.refuse_at < g.refusals) {
    ++g.refused;
    return nullptr;
  }
  g.out += bytes;
  return alloc::default_take(nullptr, bytes, align);
}
void gate_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<heap_gate*>(ctx)->out -= bytes;
  alloc::default_give(nullptr, block, bytes, align);
}
template <class Scenario>
void gate(Scenario& sc, heap_gate& g) {
  sc.fx.memory.take = gate_take;
  sc.fx.memory.give = gate_give;
  sc.fx.memory.ctx = &g;
  sc.fx.memory.keep_spare = false;
}
// Runs `sc` for `span` of virtual time, or until nothing is left to happen in it: the
// acknowledgments and retirements after an exchange.
template <class Scenario>
void settle(Scenario& sc, time::duration span = time::milliseconds(200)) {
  (void)sc.fx.run_until([] { return false; }, span);
}
// Makes the quiet client take a turn (and send what was queued since): the server's
// connection in slot `slot` sends it a PING.
template <class Scenario>
void poke(Scenario& sc, std::size_t slot = 0) {
  (void)sc.srv->conn[slot].ping();
  sc.server.datagram_driver().wake();
}

} // namespace

namespace {

// What refuses the request at its start, before the heap refuses its 503's queue.
enum class refusal : std::uint8_t { run_record, response_buffer, task_frame };

// A request refused at its start whose 503 cannot be sent (the heap refuses its queue: the
// stream is reset) must release its record and arena then, not hold them until the
// connection ends. On one connection, after a first exchange, each take from the second
// request's decoding on is refused in turn (with the one after it, for `run_record`, whose
// refusal is a take too); after that request's end the heap holds what it held before it.
// True when some round saw the refusal and the reset together.
template <class Handler, class Frames = alloc::default_pool>
bool refusals_release(refusal what) {
  bool seen = false;
  for (std::size_t at = 0; at < 24; ++at) {
    Handler h{};
    scenario<Handler, Frames> sc(h);
    if constexpr (requires { h.ex; })
      h.ex = &sc.fx.ex;
    heap_gate g;
    gate(sc, g);
    sc.app.close_when_done = false;
    sc.app.requests.push_back(get("/a"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }));
    settle(sc);
    std::vector<vtr::lease> held; // the response buffers, for `response_buffer`
    for (int i = 0; what == refusal::response_buffer && i < 64; ++i) { // bounded: 32 buffers
      vtr::lease taken = sc.fx.responses.try_acquire();
      if (taken.empty())
        break;
      held.push_back(std::move(taken));
    }
    if constexpr (requires { sc.frames.refusals; })
      sc.frames.refusals = 1;
    const std::size_t before = g.out;
    g.takes = 0;
    g.refuse_at = at;
    g.refusals = what == refusal::run_record ? 2 : 1;
    sc.app.requests.push_back(get("/b"));
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[1].done; }));
    settle(sc);
    CHECK_EQ(g.out, before);
    CHECK_EQ(sc.server.running(), 0u);
    CHECK_EQ(sc.server.sessions(), 1u);
    const std::uint64_t refused = what == refusal::run_record        ? sc.stats.refused_requests
                                  : what == refusal::response_buffer ? sc.stats.no_response_buffer
                                                                     : sc.stats.no_frame;
    if (refused == 1 && sc.app.requests[1].reset)
      seen = true;
  }
  return seen;
}

// awaited_handler, default-constructible (its executor set by the scenario's user).
struct awaited : awaited_handler {
  awaited() : awaited_handler{nullptr, time::milliseconds(1)} {}
};

} // namespace

TEST_CASE("http3 server: a 503 that cannot be sent releases its request's record and arena") {
  CHECK(refusals_release<awaited>(refusal::run_record));
  CHECK(refusals_release<awaited>(refusal::response_buffer));
  CHECK(refusals_release<buffered_handler>(refusal::response_buffer));
  CHECK(refusals_release<awaited, testing::counting_frames>(refusal::task_frame));
}

namespace {

// Streaming: `pieces` writes of `size` octets, then finish; what each write returned.
struct big_streamer {
  std::size_t pieces = 32, size = 2048;
  std::size_t wrote = 0;
  bool failed = false, stopped = false; // a write refused; the request's stop seen then
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    const std::string piece(size, 'b');
    for (std::size_t i = 0; i < pieces; ++i) {
      const bool went = co_await out.write(piece);
      if (!went) {
        failed = true;
        stopped = out.stop().requested();
        co_return;
      }
      ++wrote;
    }
    (void)co_await out.finish();
  }
};

constexpr time::duration stall = time::seconds(2);

// The config of the stall cases: `stall_timeout`, and a write window that holds the whole
// response (`whole`: the handler ends, its response queued) or one piece (it waits).
h3::server_config stall_config(time::duration stall_timeout, bool whole) {
  h3::server_config cfg;
  cfg.stall_timeout = stall_timeout;
  cfg.write_window = whole ? std::size_t{1} << 20 : 4096;
  cfg.write_timeout = time::seconds(60); // longer than any case: the stall decides
  return cfg;
}

// Raises the client's read budget by `octets` every `every`, poking it to read, `rounds`
// times: a slow reader that keeps taking.
task<void> trickle(scenario<big_streamer>& sc, std::size_t octets, time::duration every,
                   std::size_t rounds) {
  for (std::size_t i = 0; i < rounds && !sc.fx.stop.token().requested(); ++i) {
    co_await io::pause_until(sc.fx.ex, sc.fx.ex.now() + every, sc.fx.stop.token());
    sc.app.read_budget += octets;
    poke(sc);
  }
}

} // namespace

TEST_CASE("http3 server: a response the client stops taking is reset at its stall deadline") {
  for (const bool whole : {true, false}) { // queued after the handler ended, or while it waits
    big_streamer streamer;
    scenario<big_streamer> sc(streamer, {.latency = time::milliseconds(5)}, 1,
                              stall_config(stall, whole));
    heap_gate g;
    gate(sc, g);
    sc.app.close_when_done = false;
    // A first response, read whole, so what the connection holds is measured after it.
    sc.app.requests.push_back(get("/first"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::seconds(30)));
    settle(sc);
    const std::size_t before = g.out;
    sc.app.read_budget = 0; // reads nothing: its credit closes at the stream window
    // Past the client's credit and QUIC's ring.
    REQUIRE(streamer.pieces * streamer.size > 4 * stream_window);
    sc.app.requests.push_back(get("/big"));
    const time::instant start = sc.fx.ex.now();
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[1].done; }));
    const time::duration took = sc.fx.ex.now() - start;
    CHECK(took >= stall);                          // not before the deadline
    CHECK(took < stall + time::milliseconds(300)); // and at it, not at a later event
    CHECK(sc.app.requests[1].reset);
    CHECK_EQ(sc.app.requests[1].reset_code, h3::code(h3::error_code::request_cancelled));
    CHECK_EQ(sc.stats.stall_timeouts, 1u);
    CHECK_EQ(sc.stats.write_timeouts, 0u);
    CHECK_EQ(sc.stats.peer_resets, 0u);
    settle(sc);
    CHECK_EQ(sc.server.running(), 0u);
    CHECK_EQ(streamer.failed, !whole);  // a handler still writing is refused its write
    CHECK_EQ(streamer.stopped, !whole); // and its stop requested
    CHECK_EQ(g.out, before);            // the request's record and arena released
    // The connection goes on: the next request, read, is served whole.
    sc.app.read_budget = ~std::size_t{0};
    sc.app.requests.push_back(get("/next"));
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[2].done; }, time::seconds(30)));
    CHECK(!sc.app.requests[2].reset);
    CHECK_EQ(sc.app.requests[2].response_body.size(), streamer.pieces * streamer.size);
    CHECK_EQ(sc.stats.stall_timeouts, 1u);
    CHECK_EQ(sc.server.sessions(), 1u);
  }
}

TEST_CASE("http3 server: a slow client that keeps taking is never cut by the stall deadline") {
  // Half its stream window each second (QUIC's credit moves at half a window read) against
  // a two-second deadline: the whole response, over a quarter of a minute, with no stall
  // reset; without a deadline a stalled client is never cut.
  for (const time::duration limit : {stall, time::duration{}}) {
    big_streamer h;
    scenario<big_streamer> sc(h, {.latency = time::milliseconds(5)}, 1, stall_config(limit, true));
    sc.app.read_budget = 0;
    sc.app.requests.push_back(get("/big"));
    const time::instant start = sc.fx.ex.now();
    if (limit == time::duration{}) // a stall longer than the other's deadline, then reads
      sc.fx.ex.spawn(trickle(sc, ~std::size_t{0} / 2, time::seconds(10), 1));
    else
      sc.fx.ex.spawn(trickle(sc, stream_window / 2, time::seconds(1), 200));
    REQUIRE(sc.run());
    CHECK(sc.fx.ex.now() - start > stall + stall); // longer than the deadline in all
    CHECK(!sc.app.requests[0].reset);
    CHECK_EQ(sc.app.requests[0].response_body.size(), h.pieces * h.size);
    CHECK_EQ(sc.stats.stall_timeouts, 0u);
  }
}

TEST_CASE("http3 server: valid refuses a negative stall deadline") {
  CHECK(h3::server_config{}.valid());
  h3::server_config cfg;
  cfg.stall_timeout = time::seconds(1);
  CHECK(cfg.valid());
  cfg.stall_timeout = time::duration{};
  CHECK(cfg.valid());
  cfg.stall_timeout = time::duration{} - time::milliseconds(1);
  CHECK(!cfg.valid());
}

namespace {

// Another client, at an address and port of its own, with its own stop.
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

task<void> dial(fixture& f, peer& p) {
  p.started = true;
  quic::driver_stats st;
  quic::driver<socket_t, exec::executor> d(p.sock, f.ex, f.datagrams, st);
  if (p.conn.connect(f.qcfg(), p.tls, quic::to_path(f.server_ep), f.ex.now()))
    co_await d.run(p.conn, p.app, p.stop.token());
  p.done = true;
}

io::ipv4_endpoint at(std::uint8_t host, std::uint16_t port) {
  return {io::ipv4_address::from_octets(10, 0, 0, host), port};
}

using three_slots = scenario<buffered_handler, alloc::default_pool, 3>;

h3::server_config per_address(std::size_t limit) {
  h3::server_config cfg;
  cfg.max_connections_per_address = limit;
  return cfg;
}

} // namespace

TEST_CASE("http3 server: a connection past its address's limit is closed at its handshake") {
  buffered_handler h;
  three_slots sc(h, {.latency = time::milliseconds(5)}, 1, per_address(1));
  peer a(sc.fx, at(2, 50001), 11), b(sc.fx, at(2, 50002), 12), c(sc.fx, at(3, 50003), 13);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[0].done; }));
  CHECK_EQ(a.app.requests[0].status, 200u);
  // A second from the same address, another port: closed once its handshake is done.
  sc.fx.ex.spawn(dial(sc.fx, b));
  REQUIRE(sc.fx.run_until([&] { return b.done; }));
  CHECK(b.conn.close_reason().app);
  CHECK(!b.conn.close_reason().local);
  CHECK_EQ(b.conn.close_reason().code, h3::code(h3::error_code::excessive_load));
  CHECK(!b.app.requests[0].done || b.app.requests[0].status == 0);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  // Another address is served beside the first.
  sc.fx.ex.spawn(dial(sc.fx, c));
  REQUIRE(sc.fx.run_until([&] { return c.app.requests[0].done; }));
  CHECK_EQ(c.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  // Once the first has gone, its address may connect again.
  a.app.close_when_done = true;
  for (std::size_t i = 0; i < 3; ++i)
    poke(sc, i);
  REQUIRE(sc.fx.run_until([&] { return a.done && sc.server.sessions() == 1; }));
  peer d(sc.fx, at(2, 50004), 14);
  sc.fx.ex.spawn(dial(sc.fx, d));
  REQUIRE(sc.fx.run_until([&] { return d.app.requests[0].done; }));
  CHECK_EQ(d.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  for (peer* p : {&b, &c, &d})
    p->stop.request_cancel();
}

namespace {

// Awaited: answers after a second, deaf to its stop, so its connection's state outlives the
// connection.
struct lingering_handler {
  exec::executor* ex = nullptr;
  vtr::task<void> operator()(const http::request&, http::response& rs) {
    co_await io::pause_until(*ex, ex->now() + time::seconds(1), io::cancel_token{});
    (void)rs.write("late");
  }
};

} // namespace

TEST_CASE("http3 server: a connection that has ended does not count while its handler ends") {
  lingering_handler h;
  scenario<lingering_handler, alloc::default_pool, 3> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                         per_address(1));
  h.ex = &sc.fx.ex;
  peer a(sc.fx, at(2, 50001), 11), d(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  a.conn.close(h3::code(h3::error_code::no_error)); // its handler still waits
  REQUIRE(sc.fx.run_until([&] { return a.done; }));
  settle(sc);
  CHECK_EQ(sc.server.running(), 1u);  // the ended connection's state is still held
  CHECK_EQ(sc.server.sessions(), 1u); // as a session that has ended
  sc.fx.ex.spawn(dial(sc.fx, d));
  REQUIRE(sc.fx.run_until([&] { return d.app.requests[0].done || d.done; }));
  CHECK_EQ(d.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 0u);
  CHECK_EQ(sc.stats.connections, 2u);
}

TEST_CASE("http3 server: a handshake never completed does not count against its address") {
  // A client that sends its Initial from an address and goes silent (as a forged source
  // does) holds a slot in handshake, not the address's share: a real client from the same
  // address is served.
  buffered_handler h;
  three_slots sc(h, {.latency = time::milliseconds(5)}, 1, per_address(1));
  peer forged(sc.fx, at(2, 50001), 11);
  sc.fx.ex.spawn(dial(sc.fx, forged));
  REQUIRE(sc.fx.run_until([&] { return sc.dstats.datagrams_in >= 1; }));
  forged.stop.request_cancel(); // it answers nothing more
  REQUIRE(sc.fx.run_until([&] { return forged.done; }));
  CHECK(!forged.conn.handshake_confirmed());
  peer real(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, real));
  REQUIRE(sc.fx.run_until([&] { return real.app.requests[0].done; }));
  CHECK_EQ(real.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 0u);
  CHECK_EQ(sc.stats.connections, 1u);
  real.stop.request_cancel();
}
