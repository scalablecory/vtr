// http3::server_config::cut, which ends what a stopped server still sends: every connection is
// closed in the moment of the cut, long before drain_timeout, and serve() returns when their
// closing periods are over. Before the stop the cut does nothing.
#include "http3_server_scenario.hpp"

#include <cstdint>
#include <string>

using namespace http3_server_scenario;

namespace {

// /flood streams until a write fails and looks at no stop; /wait is awaited and waits an hour or
// until its stop; the rest is answered with its path.
struct busy {
  exec::executor* ex = nullptr;
  std::size_t began = 0, returned = 0, flooded = 0;
  bool told = false; // /wait's stop came
  bool streams(const http::request_head& head) const noexcept { return head.target == "/flood"; }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++began;
    if (rq.path() == "/wait") {
      const auto slept = co_await ex->sleep_for(time::seconds(3600), rq.stop());
      told = !slept;
    }
    (void)rs.write(rq.target());
    ++returned;
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    ++began;
    const std::string piece(1000, 'f');
    while (co_await out.write(piece))
      ++flooded;
    ++returned;
  }
};

constexpr time::duration drain = time::seconds(60);
// Three probe times of these connections, and more.
constexpr time::duration closing = time::milliseconds(300);

h3::server_config config_with(io::cancel_source& cut) {
  h3::server_config cfg;
  cfg.cut = cut.token();
  cfg.drain_timeout = drain;
  cfg.write_timeout = drain;
  return cfg;
}

// A client that keeps its connection, and has asked for `path`.
struct bench {
  explicit bench(std::string path) : sc(handler, {}, 1, config_with(cut)) {
    handler.ex = &sc.fx.ex;
    sc.app.close_when_done = false;
    if (path == "/flood")
      sc.app.read_budget = 0; // it reads nothing of the answer
    sc.app.requests.push_back(get(std::move(path)));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    pass(time::seconds(2));
    REQUIRE(handler.began == 1);
  }
  void pass(time::duration length) {
    bool over = false;
    sc.fx.ex.spawn(sleep(sc.fx.ex, length, over));
    REQUIRE(sc.fx.run_until([&] { return over; }));
  }
  static vtr::task<void> sleep(exec::executor& ex, time::duration length, bool& over) {
    (void)co_await ex.sleep_for(length);
    over = true;
  }
  // `ends` closes the connection at once, and the server is over after the closing period.
  template <class Ends>
  void ended_by(Ends ends) {
    REQUIRE(!sc.served);
    const time::instant now = sc.fx.ex.now();
    ends();
    REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                            drain * 2));
    CHECK((sc.fx.ex.now() - now) < time::milliseconds(10)); // the way to the client, and no more
    CHECK(sc.client.close_reason().app);
    CHECK_EQ(sc.client.close_reason().code, h3::code(h3::error_code::no_error));
    REQUIRE(sc.fx.run_until([&] { return sc.served; }, drain * 2));
    CHECK((sc.fx.ex.now() - now) < closing);
    CHECK_EQ(handler.returned, handler.began);
    CHECK_EQ(sc.stats.drain_closes, 1u);
    CHECK_EQ(sc.server.sessions(), 0u);
  }
  io::cancel_source cut;
  busy handler;
  scenario<busy> sc;
};

} // namespace

TEST_CASE("http3 cut: after the stop it closes each connection at once, whatever it waits for") {
  for (const char* const path : {"/flood", "/wait"}) {
    bench at(path);
    at.sc.stop_server();
    at.pass(time::seconds(3));
    at.ended_by([&] { at.cut.request_cancel(); });
  }
}

TEST_CASE("http3 cut: requested with the stop, it leaves no time for an answer") {
  bench at("/wait");
  at.ended_by([&] {
    at.sc.stop_server();
    at.cut.request_cancel();
  });
}

TEST_CASE("http3 cut: before the stop it ends nothing, and the stop then waits for nothing") {
  bench at("/wait");
  at.cut.request_cancel();
  at.pass(time::seconds(1));
  at.sc.app.requests.push_back(get("/late"));
  poke(at.sc);
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.app.requests[1].done; }));
  CHECK_EQ(at.sc.app.requests[1].response_body, "/late");
  CHECK(!at.handler.told);
  at.ended_by([&] { at.sc.stop_server(); });
  CHECK(at.handler.told);
}

TEST_CASE("http3 cut: it comes again with the next serve, and after the last one it finds nobody") {
  bench at("/");
  at.sc.stop_server();
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }, time::seconds(5)));
  for (int i = 0; i < 2; ++i) { // served and stopped again without a cut
    bool served = false;
    io::cancel_source stop;
    at.sc.fx.ex.spawn(serve(at.sc.server, at.sc.ep, stop.token(), served));
    at.pass(time::seconds(1));
    stop.request_cancel();
    REQUIRE(at.sc.fx.run_until([&] { return served; }, time::seconds(5)));
  }
  at.cut.request_cancel(); // the server is there, and serves no more
  at.pass(time::seconds(1));
  CHECK_EQ(at.sc.stats.drain_closes, 0u);
  bool again = false;
  io::cancel_source stop;
  at.sc.fx.ex.spawn(serve(at.sc.server, at.sc.ep, stop.token(), again));
  at.pass(time::seconds(1));
  CHECK(!again);
  stop.request_cancel();
  REQUIRE(at.sc.fx.run_until([&] { return again; }, time::seconds(5)));
}
