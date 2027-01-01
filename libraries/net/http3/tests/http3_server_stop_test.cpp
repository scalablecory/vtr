// http3::server's stop (server.hpp, "Stop"; RFC 9114 5.2) over the simulator's datagram
// network, against the HTTP/3 test client: the GOAWAY each connection is sent, the requests
// taken let end, a later request and a later connection refused, the connections still open
// closed at drain_timeout, and serve's return once every slot has ended.
#include "http3_server_scenario.hpp"

#include <array>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <vector>
#include <vtr/coro/detached.hpp>

using namespace http3_server_scenario;

namespace {

// The config of the stop cases: a drain deadline of `drain`, and no idle bound or this one.
h3::server_config drain_config(time::duration drain, time::duration idle = {}) {
  h3::server_config cfg;
  cfg.drain_timeout = drain;
  cfg.idle_timeout = idle;
  return cfg;
}

constexpr time::duration drain = time::seconds(5);

// A scenario whose one request, "/slow", has its awaited handler running when it returns.
struct slow_request {
  explicit slow_request(time::duration delay, bool close_when_done,
                        time::duration drain_timeout = drain, time::duration idle_timeout = {})
      : handler{nullptr, delay}, sc(handler, {.latency = time::milliseconds(5)}, 1,
                                    drain_config(drain_timeout, idle_timeout)) {
    handler.ex = &sc.fx.ex;
    sc.app.close_when_done = close_when_done;
    sc.app.requests.push_back(get("/slow"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    started = sc.fx.run_until([&] { return sc.server.running() == 1; });
    asked_at = sc.fx.ex.now();
  }
  awaited_handler handler;
  scenario<awaited_handler> sc;
  bool started = false;
  time::instant asked_at{};
};

} // namespace

TEST_CASE("http3 server: a stop sends GOAWAY and lets the request taken end") {
  slow_request s(time::seconds(1), true);
  REQUIRE(s.started);
  s.sc.stop_server();
  const time::instant stopped = s.sc.fx.ex.now();
  REQUIRE(s.sc.fx.run_until([&] { return !s.sc.app.goaways.empty(); }));
  REQUIRE(s.sc.app.goaways.size() == 1);
  CHECK_EQ(s.sc.app.goaways[0], 4u);                           // the first stream not taken
  CHECK(s.sc.fx.ex.now() - stopped < time::milliseconds(100)); // at once
  CHECK(!s.sc.app.requests[0].done);
  // The request goes on to its end, its handler not stopped.
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.app.requests[0].done; }));
  CHECK_EQ(s.sc.app.requests[0].status, 200u);
  CHECK_EQ(s.sc.app.requests[0].response_body, "/slow");
  CHECK(s.sc.fx.ex.now() - s.asked_at >= time::milliseconds(990)); // its whole second
  CHECK_EQ(s.handler.finished, 1u);
  // The client closes, done: serve returns then, not at the drain's deadline.
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }));
  CHECK(s.sc.fx.ex.now() - stopped < drain);
  CHECK_EQ(s.sc.stats.drain_closes, 0u);
  CHECK_EQ(s.sc.server.sessions(), 0u);
}

TEST_CASE("http3 server: a request opened after the GOAWAY is refused") {
  slow_request s(time::seconds(1), false);
  REQUIRE(s.started);
  s.sc.stop_server();
  REQUIRE(s.sc.fx.run_until([&] { return !s.sc.app.goaways.empty(); }));
  s.sc.app.requests.push_back(get("/late")); // its stream, 4, is the GOAWAY's
  poke(s.sc);
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.app.requests[1].done; }));
  CHECK(s.sc.app.requests[1].reset);
  CHECK_EQ(s.sc.app.requests[1].reset_code, h3::code(h3::error_code::request_rejected));
  CHECK_EQ(s.handler.started, 1u); // never given to the handler
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.app.requests[0].done; }));
  CHECK_EQ(s.sc.app.requests[0].status, 200u);
}

TEST_CASE("http3 server: a stop closes at its drain deadline a connection still open") {
  // A request's handler would run an hour; or the request is answered and the client opens
  // another whose stream it never ends, so nothing it was given is unanswered: both are
  // closed at drain_timeout (H3_NO_ERROR), the handler stopped then.
  for (const bool running : {false, true}) {
    slow_request s(running ? time::seconds(3600) : time::milliseconds(1), false);
    REQUIRE(s.started);
    if (!running) { // answered, then a request begun, then quiet: no timer turns it soon
      REQUIRE(s.sc.fx.run_until([&] { return s.sc.app.requests[0].done; }));
      h3::testing::exchange open = get("/open");
      open.method = "POST";
      open.body = "x";
      open.open_ended = true;
      s.sc.app.requests.push_back(open);
      poke(s.sc);
      (void)s.sc.fx.run_until([] { return false; }, time::seconds(2));
    }
    s.sc.stop_server();
    const time::instant stopped = s.sc.fx.ex.now();
    // Its GOAWAY goes at once, the stop waking the driver.
    REQUIRE(s.sc.fx.run_until([&] { return !s.sc.app.goaways.empty(); }, drain + drain));
    CHECK(s.sc.fx.ex.now() - stopped < time::milliseconds(50));
    REQUIRE(s.sc.fx.run_until([&] { return s.sc.client.state() != quic::conn_state::established; },
                              drain + drain));
    CHECK(s.sc.client.state() == quic::conn_state::draining); // its CONNECTION_CLOSE came
    const time::duration took = s.sc.fx.ex.now() - stopped;
    CHECK(took >= drain);
    CHECK(took < drain + time::milliseconds(300));
    CHECK(s.sc.client.close_reason().app);
    CHECK(!s.sc.client.close_reason().local);
    CHECK_EQ(s.sc.client.close_reason().code, h3::code(h3::error_code::no_error));
    CHECK_EQ(s.sc.stats.drain_closes, 1u);
    CHECK_EQ(s.sc.stats.acknowledged_closes, 0u);
    REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }));
    CHECK_EQ(s.handler.finished, 1u); // the hour's handler stopped, or the answer given
    CHECK_EQ(s.sc.server.running(), 0u);
    CHECK_EQ(s.sc.server.sessions(), 0u);
  }
}

TEST_CASE("http3 server: a stop closes a connection kept open after its last answer once the "
          "client has acknowledged its GOAWAY, not at the drain deadline") {
  slow_request s(time::milliseconds(1), false);
  REQUIRE(s.started);
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.app.requests[0].done; }));
  (void)s.sc.fx.run_until([] { return false; }, time::seconds(2)); // quiet
  s.sc.stop_server();
  const time::instant stopped = s.sc.fx.ex.now();
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.client.state() != quic::conn_state::established; },
                            drain + drain));
  const time::duration took = s.sc.fx.ex.now() - stopped;
  CHECK(took < time::milliseconds(200)); // a round trip and the client's ACK delay
  CHECK(took >= time::milliseconds(10)); // after the GOAWAY's round trip, not at the stop
  REQUIRE(s.sc.app.goaways.size() == 1); // it came before the close
  CHECK_EQ(s.sc.app.goaways[0], 4u);
  CHECK(s.sc.client.state() == quic::conn_state::draining);
  CHECK(s.sc.client.close_reason().app);
  CHECK_EQ(s.sc.client.close_reason().code, h3::code(h3::error_code::no_error));
  CHECK_EQ(s.sc.stats.acknowledged_closes, 1u);
  CHECK_EQ(s.sc.stats.drain_closes, 0u);
  CHECK_EQ(s.sc.app.requests[0].status, 200u);
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }));
  CHECK_EQ(s.sc.server.sessions(), 0u);
}

namespace {

// Streaming: reads the request's body to its end (a stream the client never ends holds it
// until read_timeout), then writes 32 pieces of 2048 octets (more than the client's
// credit), then ends.
struct streamer {
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body& body, Out& out) {
    for (;;) {
      auto read = co_await body.read();
      if (!read || read->empty())
        break;
    }
    const std::string piece(2048, 's');
    for (int i = 0; i < 32; ++i) {
      const bool went = co_await out.write(piece);
      if (!went)
        co_return;
    }
    (void)co_await out.finish();
  }
};

} // namespace

TEST_CASE("http3 server: a stop's drain deadline holds beside an earlier stall deadline") {
  // The client takes nothing: its response's stall deadline (a second) comes first and takes
  // the server's timer; the connection is still closed at the drain's (five seconds), held
  // open past the stall's reset by a second request whose stream the client never ends.
  streamer h;
  h3::server_config cfg = drain_config(drain);
  cfg.stall_timeout = time::seconds(1);
  scenario<streamer> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  sc.app.close_when_done = false;
  sc.app.read_budget = 0;
  sc.app.requests.push_back(get("/big"));
  h3::testing::exchange open = get("/open");
  open.method = "POST";
  open.body = "x";
  open.open_ended = true;
  sc.app.requests.push_back(open);
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 2; }));
  sc.stop_server();
  const time::instant stopped = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                          drain + drain));
  const time::duration took = sc.fx.ex.now() - stopped;
  CHECK(took >= drain);
  CHECK(took < drain + time::milliseconds(300));
  CHECK_EQ(sc.stats.stall_timeouts, 1u);
  CHECK_EQ(sc.stats.drain_closes, 1u);
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
}

TEST_CASE("http3 server: a stop's early close waits for every octet of a response sent over a "
          "lossy link, then closes before the drain deadline") {
  // A streamed response of 64 KiB under loss both ways: the connection is closed only once
  // the client has the whole response, each lost packet sent again and acknowledged.
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    streamer h;
    scenario<streamer> sc(h, {.latency = time::milliseconds(5), .loss = 0.1}, seed,
                          drain_config(time::seconds(60)));
    sc.app.close_when_done = false;
    sc.app.requests.push_back(get("/big"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
    sc.stop_server();
    REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                            time::seconds(120)));
    const quic::connection& slot = *sc.ep.slots()[0];
    CHECK(sc.client.statistics().lost_packets + slot.statistics().lost_packets > 0u);
    CHECK_EQ(sc.stats.acknowledged_closes, 1u);
    CHECK_EQ(sc.stats.drain_closes, 0u);
    CHECK(sc.app.requests[0].done);
    CHECK(!sc.app.requests[0].reset);
    CHECK_EQ(sc.app.requests[0].status, 200u);
    CHECK_EQ(sc.app.requests[0].response_body.size(), 32u * 2048u);
    REQUIRE(sc.fx.run_until([&] { return sc.served; }));
  }
}

namespace {

// The client's application reads at most `octets` every `every` (what it did not use is not
// kept), behind its QUIC stack, which acknowledges what arrives as it arrives; `rounds`
// times at most.
task<void> read_behind(scenario<streamer>& sc, std::size_t octets, time::duration every,
                       std::size_t rounds) {
  for (std::size_t i = 0; i < rounds && !sc.fx.stop.token().requested(); ++i) {
    co_await io::pause_until(sc.fx.ex, sc.fx.ex.now() + every, sc.fx.stop.token());
    sc.app.read_budget = octets;
    poke(sc);
  }
}

} // namespace

TEST_CASE("http3 server: a stop's early close waits a closing period after the last answer is "
          "acknowledged, so a client reading behind its QUIC stack gets all of it") {
  // The test client stops reading at the CONNECTION_CLOSE. Its application reads at most a
  // stream window every 150 ms over a 40 ms round trip: the window's credit goes when it
  // reads, the last octets come a round trip later and are acknowledged at once, and wait
  // unread until the next read, about 110 ms on. A close at the acknowledgment would reach
  // the client in about a round trip, before that read; three PTOs over this link are more
  // than it. Every octet is read, and the close still comes long before the drain deadline.
  streamer h;
  scenario<streamer> sc(h, {.latency = time::milliseconds(20)}, 1, drain_config(time::seconds(60)));
  sc.app.close_when_done = false;
  sc.app.read_budget = 0;
  sc.app.requests.push_back(get("/big"));
  sc.fx.ex.spawn(read_behind(sc, stream_window, time::milliseconds(150), 1000));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  sc.stop_server();
  const time::instant stopped = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                          time::seconds(120)));
  const time::duration took = sc.fx.ex.now() - stopped;
  CHECK(32u * 2048u > stream_window * 2); // the response crosses the window: it is read behind
  CHECK_EQ(sc.stats.acknowledged_closes, 1u);
  CHECK_EQ(sc.stats.drain_closes, 0u);
  CHECK(took < time::seconds(5)); // the response's pace and a closing period, not 60 s
  CHECK(sc.app.requests[0].done);
  CHECK(!sc.app.requests[0].reset);
  CHECK_EQ(sc.app.requests[0].response_body.size(), 32u * 2048u);
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
}

TEST_CASE("http3 server: a stop with a drain deadline of zero closes at once") {
  slow_request s(time::seconds(3600), false, time::duration{});
  REQUIRE(s.started);
  s.sc.stop_server();
  const time::instant stopped = s.sc.fx.ex.now();
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.client.state() != quic::conn_state::established; }));
  CHECK(s.sc.fx.ex.now() - stopped < time::milliseconds(100));
  CHECK_EQ(s.sc.client.close_reason().code, h3::code(h3::error_code::no_error));
  CHECK_EQ(s.sc.stats.drain_closes, 1u);
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }));
}

namespace {
// A socket whose sends end one after the other, each a millisecond after the one before, and go out
// then; a stop takes back those that have not.
struct slow_socket : socket_t {
  explicit slow_socket(socket_t below) : socket_t(std::move(below)) {}
  using pause = decltype(io::pause_until(std::declval<exec::executor&>(), time::instant{},
                                         io::cancel_token{}));
  struct slow_send {
    slow_socket* of;
    lease out;
    io::ipv4_endpoint to;
    io::cancel_token stop;
    pause wait;
    bool await_ready() { return wait.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> waiter) {
      return wait.await_suspend(waiter);
    }
    io::completion<std::size_t> await_resume() {
      wait.await_resume();
      if (stop.requested()) {
        ++of->taken_back;
        return {std::unexpected(io::error::canceled), std::move(out)};
      }
      const std::size_t size = out.size();
      REQUIRE(start_detached(pass(*of, std::move(out), to)));
      return {size, {}};
    }
  };
  static task<void> pass(socket_t& on, lease out, io::ipv4_endpoint to) {
    (void)co_await on.send_to(std::move(out), to);
  }
  slow_send send_to(lease out, io::ipv4_endpoint to, io::cancel_token stop = {}) {
    const time::instant now = ex->now();
    if (to.port() == stuck_port)
      return {this, std::move(out), to, stop, io::pause_until(*ex, now + stuck_for, stop)};
    free_at = (free_at < now ? now : free_at) + each;
    return {this, std::move(out), to, stop, io::pause_until(*ex, free_at, stop)};
  }
  exec::executor* ex = nullptr;
  time::duration each{};
  time::instant free_at{};
  std::uint16_t stuck_port = 0; // what goes there takes so long, beside the others
  time::duration stuck_for{};
  std::size_t taken_back = 0;
};
} // namespace

TEST_CASE("http3 server: a stop that closes two clients at once ends after both farewells have "
          "gone") {
  buffered_handler h;
  scenario<buffered_handler, alloc::default_pool, 2, slow_socket> sc(
      h, {.latency = time::milliseconds(5)}, 1, drain_config(drain));
  sc.ss.ex = &sc.fx.ex;
  peer one(sc.fx, at(3, 50001), 11), two(sc.fx, at(4, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, one));
  sc.fx.ex.spawn(dial(sc.fx, two));
  REQUIRE(sc.fx.run_until([&] { return one.app.requests[0].done && two.app.requests[0].done; }));
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(100));
  sc.stop_server();
  // Both have acknowledged their GOAWAY, and are closed in the same moment.
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(50));
  REQUIRE(sc.ep.live() == 2);
  sc.ss.each = time::milliseconds(1);
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
  CHECK_EQ(sc.ss.taken_back, 0u);
  CHECK_EQ(sc.stats.acknowledged_closes, 2u);
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(100));
  CHECK(one.conn.state() != quic::conn_state::established);
  CHECK(two.conn.state() != quic::conn_state::established);
  CHECK_EQ(one.conn.close_reason().code, h3::code(h3::error_code::no_error));
  CHECK_EQ(two.conn.close_reason().code, h3::code(h3::error_code::no_error));
}

#ifdef SENDS_TOGETHER
TEST_CASE("http3 server: a stop ends with the last datagram on its way, though its client has gone "
          "and another has had the slot") {
  buffered_handler h;
  std::array<quic::closed_connection, 2> records;
  scenario<buffered_handler, alloc::default_pool, 1, slow_socket> sc(
      h, {.latency = time::milliseconds(5)}, 1, drain_config(drain), nullptr, nullptr, records);
  sc.ss.ex = &sc.fx.ex;
  peer one(sc.fx, at(3, 50001), 11), two(sc.fx, at(4, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, one));
  REQUIRE(sc.fx.run_until([&] { return one.app.requests[0].done; }));
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(100));
  sc.ss.stuck_port = 50001;
  sc.ss.stuck_for = time::seconds(3);
  poke(sc);
  const time::instant stuck_until = sc.fx.ex.now() + sc.ss.stuck_for;
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(1));
  REQUIRE(sc.server.datagram_driver().sends_pending());
  one.conn.close(0);
  sc.srv->conn[0].close(0);         // (the client's driver sleeps)
  sc.fx.ex.spawn(dial(sc.fx, two)); // the record takes the closed one's place
  REQUIRE(sc.fx.run_until([&] { return two.app.requests[0].done; }, time::seconds(1)));
  CHECK_EQ(sc.ep.statistics().retired, 1u);
  sc.stop_server();
  REQUIRE(sc.server.datagram_driver().sends_pending());
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
  CHECK_EQ(sc.ss.taken_back, 0u);
  CHECK(sc.fx.ex.now() == stuck_until);
}
#endif

TEST_CASE("http3 server: a connection whose handshake ends after the stop is closed") {
  // One connection is open (its request running), so serve drains; a second client, whose
  // handshake had begun, then completes it, and is closed with H3_NO_ERROR, never served.
  awaited_handler h{nullptr, time::seconds(3600)};
  scenario<awaited_handler, alloc::default_pool, 2> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                       drain_config(time::seconds(30)));
  h.ex = &sc.fx.ex;
  sc.app.close_when_done = false;
  sc.app.requests.push_back(get("/slow"));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  peer late(sc.fx, at(3, 50001), 11);
  sc.fx.ex.spawn(dial(sc.fx, late));
  REQUIRE(sc.fx.run_until([&] { return sc.ep.live() == 2; }));
  sc.stop_server();
  REQUIRE(sc.fx.run_until([&] { return late.done; }));
  CHECK(late.conn.close_reason().app);
  CHECK(!late.conn.close_reason().local);
  CHECK_EQ(late.conn.close_reason().code, h3::code(h3::error_code::no_error));
  CHECK(!late.app.requests[0].done || late.app.requests[0].status == 0);
  CHECK_EQ(sc.stats.connections, 1u); // never served
  CHECK_EQ(h.started, 1u);
}

TEST_CASE("http3 server: a stop's drain deadline holds when the server's timer fires for a "
          "deadline that is gone") {
  // A response stalls, so the timer is set for its stall deadline; the client reads it all and
  // is silent from then on, held open by a request that it never ends. The timer finds nobody
  // due, and nothing else happens before the drain's deadline.
  streamer h;
  h3::server_config cfg = drain_config(drain);
  cfg.stall_timeout = time::seconds(1);
  scenario<streamer> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
  sc.app.close_when_done = false;
  sc.app.read_budget = 0;
  sc.app.requests.push_back(get("/big"));
  h3::testing::exchange open = get("/open");
  open.method = "POST";
  open.body = "x";
  open.open_ended = true;
  sc.app.requests.push_back(open);
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 2; }));
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(500));
  sc.app.read_budget = std::size_t{1} << 20;
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::milliseconds(300)));
  sc.stop_server();
  const time::instant stopped = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                          drain + drain));
  const time::duration took = sc.fx.ex.now() - stopped;
  CHECK(took >= drain);
  CHECK(took < drain + time::milliseconds(300));
  CHECK_EQ(sc.stats.stall_timeouts, 0u);
  CHECK_EQ(sc.stats.drain_closes, 1u);
  REQUIRE(sc.fx.run_until([&] { return sc.served; }));
}

TEST_CASE("http3 server: a stop's early close comes before a later idle deadline") {
  // The idle bound's GOAWAY has gone and is acknowledged, its close is due in ten seconds: the
  // stop closes the connection after a closing period.
  slow_request s(time::milliseconds(1), false, time::seconds(60), time::seconds(10));
  REQUIRE(s.started);
  REQUIRE(s.sc.fx.run_until([&] { return !s.sc.app.goaways.empty(); }));
  (void)s.sc.fx.run_until([] { return false; }, time::seconds(1));
  REQUIRE(s.sc.client.state() == quic::conn_state::established);
  s.sc.stop_server();
  const time::instant stopped = s.sc.fx.ex.now();
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.client.state() != quic::conn_state::established; }));
  CHECK(s.sc.fx.ex.now() - stopped < time::milliseconds(500));
  CHECK_EQ(s.sc.stats.acknowledged_closes, 1u);
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }));
}

namespace {

// A server of one slot that can refuse a client its TLS session, and one client, answered.
struct refusing {
  // With `dials` false the test dials `first` itself.
  explicit refusing(time::duration handler_runs, bool dials = true)
      : handler{&fx.ex, handler_runs},
        ep(quic::endpoint_config{.connection = fx.qcfg(), .tls = {this, &make}}, side->slots,
           records),
        sock(*socket_t::bind(fx.net, fx.server_ep)),
        server(sock, fx.ex, fx.datagrams, fx.responses, handler, fx.memory, config, stats, dstats),
        first(fx, at(3, 50000), 11) {
    first.app.requests[0].path = "/slow";
    fx.ex.spawn(serve(server, ep, stop.token(), served));
    if (dials)
      fx.ex.spawn(dial(fx, first));
  }
  ~refusing() { (void)fx.shutdown(); }
  static quic::tls_session* make(void* p, std::size_t slot) noexcept {
    auto& self = *static_cast<refusing*>(p);
    return self.refuse ? nullptr : server_side<1>::make(self.side.get(), slot);
  }
  fixture fx;
  awaited_handler handler;
  h3::server_config config = drain_config(drain);
  h3::server_stats stats{};
  quic::driver_stats dstats{};
  std::unique_ptr<server_side<1>> side = std::make_unique<server_side<1>>();
  std::array<quic::closed_connection, 2> records;
  bool refuse = false, served = false;
  io::cancel_source stop;
  quic::endpoint ep;
  socket_t sock;
  h3::server<socket_t, exec::executor, awaited_handler> server;
  peer first;
};

// A datagram that is no packet of QUIC, to the server. `from` outlives it.
task<void> send_garbage(fixture& fx, socket_t& from) {
  vtr::lease out = fx.responses.try_acquire();
  REQUIRE(!out.empty());
  for (std::byte& octet : out.append(40))
    octet = std::byte{0x17};
  (void)co_await from.send_to(std::move(out), fx.server_ep);
}

} // namespace

TEST_CASE("http3 server: a stop ends with the last connection's close, not its closing period") {
  // Closed once it had acknowledged everything, or at the drain's deadline.
  for (const bool at_deadline : {false, true}) {
    refusing s(at_deadline ? time::seconds(3600) : time::milliseconds(1));
    REQUIRE(s.fx.run_until(
        [&] { return at_deadline ? s.server.running() == 1 : s.first.app.requests[0].done; }));
    s.stop.request_cancel();
    const quic::connection& slot = s.side->conn[0];
    REQUIRE(s.fx.run_until([&] { return slot.state() == quic::conn_state::closing; }, drain * 2));
    CHECK_EQ(s.stats.drain_closes, at_deadline ? 1u : 0u);
    const time::instant closed = s.fx.ex.now();
    REQUIRE(s.fx.run_until([&] { return s.served; }, time::seconds(60)));
    CHECK(s.fx.ex.now() == closed);
    CHECK(slot.state() == quic::conn_state::closing);
    REQUIRE(s.fx.run_until([&] { return s.first.conn.state() != quic::conn_state::established; }));
    CHECK_EQ(s.first.conn.close_reason().code, h3::code(h3::error_code::no_error)); // it was told
  }
}

TEST_CASE("http3 server: a stop ends when the last client has vanished for its idle timeout") {
  slow_request s(time::seconds(3600), false, time::seconds(100));
  REQUIRE(s.started);
  s.sc.fx.net.config().loss = 1.0;
  s.sc.stop_server();
  REQUIRE(s.sc.fx.run_until([&] { return s.sc.served; }, time::seconds(200)));
  const time::duration took = s.sc.fx.ex.now() - s.asked_at;
  CHECK(took >= time::seconds(30));
  CHECK(took < time::seconds(31));
  CHECK_EQ(s.sc.stats.drain_closes, 0u);
}

TEST_CASE("http3 server: who was refused at a stop is served when the server serves again") {
  refusing s(time::seconds(2));
  REQUIRE(s.fx.run_until([&] { return s.server.running() == 1; }));
  s.stop.request_cancel();
  peer late(s.fx, at(4, 50001), 12);
  s.fx.ex.spawn(dial(s.fx, late));
  REQUIRE(s.fx.run_until([&] { return late.conn.close_reason().code != 0; }));
  CHECK_EQ(late.conn.close_reason().code,
           static_cast<std::uint64_t>(quic::transport_error::connection_refused));
  CHECK_EQ(s.ep.statistics().refused, 1u);
  CHECK(!s.served);
  REQUIRE(s.fx.run_until([&] { return s.served; }, drain * 2));
  bool served_again = false;
  io::cancel_source stop;
  s.fx.ex.spawn(serve(s.server, s.ep, stop.token(), served_again));
  peer again(s.fx, at(4, 50002), 13);
  s.fx.ex.spawn(dial(s.fx, again));
  REQUIRE(s.fx.run_until([&] { return again.app.requests[0].done; }, time::seconds(10)));
  CHECK_EQ(again.app.requests[0].status, 200u);
  stop.request_cancel();
  REQUIRE(s.fx.run_until([&] { return served_again; }, drain * 2));
}

TEST_CASE("http3 server: a stray datagram or a refused client at a server without clients does "
          "not end it") {
  // Each gives no connection a turn while no slot is taken, which ends a server only once it
  // was stopped.
  for (const bool garbage : {true, false}) {
    refusing s(time::milliseconds(1), false);
    if (garbage) {
      auto stranger = socket_t::bind(s.fx.net, at(5, 50002));
      REQUIRE(stranger.has_value());
      s.fx.ex.spawn(send_garbage(s.fx, *stranger));
      REQUIRE(s.fx.run_until([&] { return s.dstats.datagrams_in == 1; }, time::seconds(1)));
      (void)s.fx.run_until([] { return false; }, time::milliseconds(100));
    } else {
      s.refuse = true;
      peer unwanted(s.fx, at(4, 50001), 12);
      s.fx.ex.spawn(dial(s.fx, unwanted));
      REQUIRE(s.fx.run_until([&] { return unwanted.done; }, time::seconds(60)));
      CHECK_EQ(s.ep.statistics().refused, 1u);
      s.refuse = false;
    }
    CHECK_EQ(s.ep.in_use(), 0u);
    CHECK(!s.served);
    s.fx.ex.spawn(dial(s.fx, s.first));
    REQUIRE(s.fx.run_until([&] { return s.first.app.requests[0].done; }, time::seconds(5)));
    CHECK_EQ(s.first.app.requests[0].status, 200u);
    CHECK(!s.served);
    s.stop.request_cancel();
    REQUIRE(s.fx.run_until([&] { return s.served; }, drain * 2));
  }
}

TEST_CASE("http3 server: valid refuses a negative drain deadline") {
  h3::server_config cfg;
  cfg.drain_timeout = time::duration{};
  CHECK(cfg.valid());
  cfg.drain_timeout = time::duration{} - time::milliseconds(1);
  CHECK(!cfg.valid());
}

TEST_CASE("http3 server: a stop with no connection returns at once") {
  buffered_handler h;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, drain_config(drain));
  sc.stop_server(); // before serve's first turn
  const time::instant stopped = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.served; }, time::seconds(1)));
  CHECK(sc.fx.ex.now() - stopped < time::milliseconds(10));
}

TEST_CASE("http3 server: a server serves again after a stop") {
  // A second serve, with a stop of its own, serves until that stop: the first's ended drain
  // does not end it.
  buffered_handler h;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, drain_config(drain));
  sc.stop_server();
  REQUIRE(sc.fx.run_until([&] { return sc.served; }, time::seconds(1)));
  // A serve whose stop came before it began returns at once.
  io::cancel_source before;
  before.request_cancel();
  bool ended = false;
  sc.fx.ex.spawn(serve(sc.server, sc.ep, before.token(), ended));
  REQUIRE(sc.fx.run_until([&] { return ended; }, time::milliseconds(10)));
  io::cancel_source again;
  bool served = false;
  sc.fx.ex.spawn(serve(sc.server, sc.ep, again.token(), served));
  (void)sc.fx.run_until([] { return false; }, time::milliseconds(100));
  CHECK(!served);
  sc.app.requests.push_back(get("/again"));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }));
  CHECK_EQ(sc.app.requests[0].status, 200u);
  again.request_cancel();
  REQUIRE(sc.fx.run_until([&] { return served; }));
}

TEST_CASE("http3 server: a stop after a connection's end returns at once") {
  // The client asks, is answered and closes; the stop then finds every slot ended.
  buffered_handler h;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, drain_config(drain));
  sc.app.requests.push_back(get("/"));
  REQUIRE(sc.run());
  REQUIRE(sc.fx.run_until([&] { return sc.server.sessions() == 0; }));
  REQUIRE(sc.fx.run_until([&] { return sc.srv->conn[0].state() == quic::conn_state::closed; }));
  sc.stop_server();
  const time::instant stopped = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.served; }, time::seconds(1)));
  CHECK(sc.fx.ex.now() - stopped < time::milliseconds(10));
}
