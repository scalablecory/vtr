// http3::server_config::cut, which ends what a stopped server still sends: every connection is
// closed in the moment of the cut, long before drain_timeout, and serve() returns when that has
// been said to each, whatever a client does: one that comes after the stop, one that answers late,
// and when nothing can be said. Before the stop the cut does nothing.
#include "http3_server_scenario.hpp"

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

h3::server_config config_with(io::cancel_source& cut) {
  h3::server_config cfg;
  cfg.cut = cut.token();
  cfg.drain_timeout = drain;
  cfg.write_timeout = drain;
  return cfg;
}

// The server's socket, which has no room for so many of the next datagrams (`full`), or takes
// none and says nothing (`stuck`): a send waits until it is canceled.
class narrow_socket {
public:
  using endpoint_type = socket_t::endpoint_type;
  static constexpr bool sends_together = several_sends;
  explicit narrow_socket(socket_t below) : below_(std::move(below)) {}
  auto receive_from(lease buffer, io::cancel_token token = {}) {
    return below_.receive_from(std::move(buffer), token);
  }
  class send {
  public:
    send(bool refused, exec::executor* waits, socket_t& to_it, lease datagram, endpoint_type to,
         io::cancel_token token)
        : refused_(refused), below_(to_it.send_to(std::move(datagram), to, token)) {
      if (waits != nullptr)
        held_.emplace(*waits, token);
    }
    bool await_ready() {
      return refused_ || (held_ ? held_->wait.await_ready() : below_.await_ready());
    }
    bool await_suspend(std::coroutine_handle<> waiter) {
      if (!held_)
        return below_.await_suspend(waiter);
      held_->wait.await_suspend(waiter);
      return true;
    }
    io::completion<std::size_t> await_resume() {
      if (refused_)
        return {std::unexpected(io::error::no_buffer_space), {}};
      if (held_)
        return {std::unexpected(io::error::canceled), {}};
      return below_.await_resume();
    }

  private:
    struct held {
      held(exec::executor& ex, io::cancel_token token)
          : wait(ex.sleep_for(time::seconds(3600), token)) {}
      exec::executor::sleep_awaiter wait;
    };
    bool refused_;
    std::optional<held> held_;
    decltype(std::declval<socket_t&>().send_to(std::declval<lease>(), std::declval<endpoint_type>(),
                                               std::declval<io::cancel_token>())) below_;
  };
  send send_to(lease datagram, endpoint_type to, io::cancel_token token = {}) {
    const bool refused = full != 0;
    full -= refused ? 1 : 0;
    return {refused, stuck, below_, std::move(datagram), to, token};
  }
  auto local_endpoint() const noexcept { return below_.local_endpoint(); }
  std::size_t full = 0;
  exec::executor* stuck = nullptr;

private:
  socket_t below_;
};

// A client that keeps its connection, and has asked for `path`.
template <std::size_t Slots = 1>
struct bench {
  explicit bench(std::string path)
      : sc(handler, {.latency = time::milliseconds(5)}, 1, config_with(cut)) {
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
  // `ends` closes the connection at once, and the server is over by then.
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
    CHECK((sc.fx.ex.now() - now) < time::milliseconds(10));
    CHECK_EQ(handler.returned, handler.began);
    CHECK_EQ(sc.stats.drain_closes, 1u);
    CHECK_EQ(sc.server.sessions(), 0u);
  }
  io::cancel_source cut;
  busy handler;
  scenario<busy, alloc::default_pool, Slots, narrow_socket> sc;
};

// How long after the cut serve() returns, whatever the clients did.
template <std::size_t Slots>
time::duration length_of_end(bench<Slots>& at) {
  const time::instant cut = at.sc.fx.ex.now();
  at.cut.request_cancel();
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }, time::seconds(200)));
  CHECK_EQ(at.handler.returned, at.handler.began);
  CHECK_EQ(at.sc.server.sessions(), 0u);
  return at.sc.fx.ex.now() - cut;
}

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

TEST_CASE("http3 cut: clients that come after the stop are refused and hold the end no longer") {
  bench<4> b("/wait");
  b.sc.stop_server();
  std::vector<std::unique_ptr<peer>> strangers;
  const auto comes = [&] {
    strangers.push_back(std::make_unique<peer>(
        b.sc.fx, at(3, static_cast<std::uint16_t>(50'001 + strangers.size())),
        static_cast<std::uint8_t>(11 + strangers.size())));
    b.sc.fx.ex.spawn(dial(b.sc.fx, *strangers.back()));
  };
  for (int second = 0; second < 5; ++second) {
    comes();
    b.pass(time::seconds(1));
    const quic::connection& last = strangers.back()->conn;
    CHECK(!last.close_reason().app);
    CHECK_EQ(last.close_reason().code,
             static_cast<std::uint64_t>(quic::transport_error::connection_refused));
    CHECK_EQ(b.sc.ep.in_use(), 1u);
  }
  comes(); // in the moment of the cut too
  CHECK(length_of_end(b) < time::milliseconds(10));
  CHECK_EQ(b.sc.stats.connections, 1u);
}

TEST_CASE("http3 cut: a client that acknowledged a packet late makes its closing period long, and "
          "not the end") {
  for (const bool closed_before : {false, true}) {
    bench b("/wait");
    b.sc.fx.net.config().latency = time::seconds(12);
    b.sc.app.requests.push_back(get("/late"));
    poke(b.sc);
    b.pass(time::seconds(25));
    b.sc.fx.net.config().latency = time::milliseconds(5);
    b.pass(time::seconds(2));
    REQUIRE(b.sc.srv->conn[0].state() == quic::conn_state::established);
    CHECK(b.sc.srv->conn[0].closing_period() > time::seconds(20));
    if (closed_before) { // by its client, whose word the server then keeps to
      b.sc.client.close(h3::code(h3::error_code::no_error));
      poke(b.sc);
      b.pass(time::seconds(1));
      CHECK(b.sc.srv->conn[0].state() != quic::conn_state::established);
    }
    b.sc.stop_server();
    if (!closed_before)
      b.pass(time::seconds(3));
    CHECK(length_of_end(b) < time::milliseconds(10));
  }
}

TEST_CASE("http3 cut: a socket that is full is asked again for the last word, and not for ever") {
  for (const bool for_ever : {false, true}) {
    bench b("/wait");
    b.sc.stop_server();
    b.pass(time::seconds(3));
    b.sc.ss.full = for_ever ? 1'000'000 : 3;
    const time::duration took = length_of_end(b);
    b.sc.ss.full = 0;
    if (for_ever)
      CHECK_EQ(took.ns, h3::server_config::last_words.ns);
    else
      CHECK(took < time::milliseconds(20));
    b.pass(time::seconds(1));
    CHECK((b.sc.client.state() == quic::conn_state::established) == for_ever); // was it told?
  }
}

TEST_CASE("http3 cut: a send that the socket never ends holds the end no longer than last_words") {
  enum class since : std::uint8_t { before_stop, stop, before_cut, cut };
  for (const since stuck : {since::before_stop, since::stop, since::before_cut, since::cut})
    for (const bool cuts : {true, false}) { // else drain_timeout's end
      bench b("/wait");
      const auto sticks = [&](since when) {
        if (stuck == when)
          b.sc.ss.stuck = &b.sc.fx.ex;
      };
      sticks(since::before_stop);
      poke(b.sc); // a datagram goes, and the driver waits for it
      b.pass(time::milliseconds(50));
      sticks(since::stop);
      const time::instant stopped = b.sc.fx.ex.now();
      b.sc.config.drain_timeout = time::seconds(10); // before the client's idle timeout
      b.sc.stop_server();
      b.pass(time::seconds(3));
      sticks(since::before_cut);
      poke(b.sc);
      b.pass(time::milliseconds(50));
      CHECK(!b.sc.served);
      sticks(since::cut);
      if (cuts) {
        CHECK_EQ(length_of_end(b).ns, h3::server_config::last_words.ns);
      } else {
        REQUIRE(b.sc.fx.run_until([&] { return b.sc.served; }, time::seconds(200)));
        CHECK_EQ((b.sc.fx.ex.now() - stopped).ns, time::milliseconds(10'100).ns);
      }
      CHECK_EQ(b.sc.server.sessions(), 0u);
    }
}

TEST_CASE("http3 cut: after drain_timeout it gives the last words no more time") {
  bench b("/wait");
  const time::instant stopped = b.sc.fx.ex.now();
  b.sc.config.drain_timeout = time::seconds(10);
  b.sc.stop_server();
  b.pass(time::seconds(3));
  b.sc.ss.full = 1'000'000;
  b.pass(time::milliseconds(7'050));
  CHECK(!b.sc.served);
  (void)length_of_end(b);
  CHECK_EQ((b.sc.fx.ex.now() - stopped).ns, time::milliseconds(10'100).ns);
}

TEST_CASE("http3 cut: it comes again with the next serve, and after the last one it finds nobody") {
  bench at("/");
  at.sc.config.drain_timeout = time::seconds(1);
  at.sc.stop_server();
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }, time::seconds(5)));
  for (int i = 0; i < 2; ++i) { // served and stopped again without a cut
    bool served = false;
    io::cancel_source stop;
    at.sc.fx.ex.spawn(serve(at.sc.server, at.sc.ep, stop.token(), served));
    at.pass(time::seconds(2)); // longer than the time of the stop before
    CHECK(!served);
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
