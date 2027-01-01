// http2::server_config::cut, which ends what a stopped server still sends: whatever a connection
// waits for after its stop, it ends in the moment of the cut, with every handler told and every
// buffer back. Alone, before the stop, the cut wakes nobody. Over simulated streams with a virtual
// clock and a raw client (ending_fixture.hpp), which takes nothing when the test wants it so.
#include "ending_fixture.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// /flood streams 1,000 bytes at a time and looks at no stop; /wait is awaited and waits an hour or
// until its stop; /upload pulls its body to the end, or to where it can't go on; the rest is
// answered "plain".
struct busy {
  static constexpr bool pulls_body = true;
  static constexpr int most_pieces = 5000;
  exec::executor* ex = nullptr;
  int began = 0, returned = 0;
  int flooded = 0;
  bool told = false; // /wait's stop came
  bool streams(const http::request_head& head) const noexcept { return head.target == "/flood"; }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++began;
    if (rq.path() == "/wait")
      told = !co_await ex->sleep_for(seconds(3600), rq.stop());
    if (http::body_stream* body = rq.streamed_body(); body != nullptr)
      for (;;) {
        const auto piece = co_await body->read();
        if (!piece || piece->empty())
          break;
      }
    (void)rs.write("plain");
    ++returned;
  }
  vtr::task<void> stream(const http::request_head&, auto&, auto& out) {
    ++began;
    const std::string piece(1000, 'f');
    for (bool on = true; on && flooded < most_pieces;) { // ended by itself where nothing cuts it
      on = co_await out.write(piece);
      flooded += on ? 1 : 0;
    }
    ++returned;
  }
};

// How the connection is served: with one signal, as the hosts do, or with two.
enum class signals : std::uint8_t { one, two };

struct bench : ending_fixture<busy> {
  explicit bench(signals given, http2::config windows = {}) : how(given), offers(windows) {}
  void begin() {
    scfg.cut = cut.token();
    if (how == signals::two)
      connect_apart(offers);
    else
      connect_to_end(offers);
    start();
  }
  void end_begins() { (how == signals::two ? ending : stop).request_cancel(); }
  // From here on the client neither reads nor writes.
  void goes_deaf() {
    pump_stop.request_cancel();
    pass(milliseconds(1));
  }
  // The cut, and that the connection is over in the same moment with nothing left behind.
  void cut_ends_it() {
    REQUIRE(!over);
    const instant now = w.now();
    cut.request_cancel();
    CHECK(until([&] { return over; }, seconds(100)));
    CHECK_EQ((w.now() - now).ns, 0);
    CHECK_EQ(h.returned, h.began);
    CHECK_EQ(conn_pool.in_use(), 0u);
    CHECK_EQ(resp_pool.in_use(), 0u);
  }
  signals how;
  http2::config offers;
};

http2::config wide_open() { // the client's windows never close
  http2::config wide;
  wide.initial_window_size = http2::max_window;
  wide.connection_window = http2::max_window;
  return wide;
}

constexpr signals both[] = {signals::one, signals::two};

} // namespace

TEST_CASE("h2 cut: a send that the client does not take ends at once") {
  for (const signals how : both) {
    bench f(how, wide_open());
    f.stream_cfg.capacity = 1000;
    f.begin();
    open(f.st, "GET", "/flood", 0);
    REQUIRE(f.until([&] { return f.h.flooded > 20; }));
    f.goes_deaf();
    f.pass(seconds(1));
    f.end_begins();
    f.pass(seconds(2));
    f.cut_ends_it();
  }
}

TEST_CASE("h2 cut: an answer that waits for the client's window does not wait on") {
  for (const signals how : both) {
    bench f(how);
    f.begin();
    f.st.keeps_shut = true;
    open(f.st, "GET", "/flood", 0);
    f.pass(seconds(1));
    CHECK(f.h.flooded >= 60); // the window of 65,535
    f.end_begins();
    f.pass(seconds(2));
    f.cut_ends_it();
  }
}

TEST_CASE("h2 cut: a client that takes all it is given holds the end no longer either") {
  for (const signals how : both) {
    bench f(how, wide_open());
    f.begin();
    open(f.st, "GET", "/flood", 0);
    REQUIRE(f.until([&] { return f.h.flooded > 20; }));
    f.end_begins();
    REQUIRE(f.until([&] { return f.h.flooded > 100; }));
    f.cut_ends_it();
    CHECK(f.h.flooded < f.h.most_pieces);
  }
}

TEST_CASE("h2 cut: a handler that `ending` left running is told, and what it answers is not sent") {
  bench f(signals::two);
  f.begin();
  peer_stream& wait = open(f.st, "GET", "/wait", 0);
  REQUIRE(f.until([&] { return f.h.began == 1; }));
  f.end_begins();
  f.pass(seconds(2));
  CHECK(!f.h.told);
  f.cut_ends_it();
  CHECK(f.h.told);
  f.pass(seconds(1));
  CHECK_EQ(wait.status, 0);
}

TEST_CASE("h2 cut: a request that is still arriving is not waited for") {
  for (const bool pulled : {false, true}) {
    bench f(signals::two);
    f.begin();
    peer_stream& upload = open(f.st, "POST", "/upload", 2000);
    upload.stop_at = pulled ? 500 : 0;
    REQUIRE(f.until([&] { return f.sstats.requests == 1; }));
    f.end_begins();
    f.pass(seconds(2));
    f.cut_ends_it();
  }
}

TEST_CASE("h2 cut: a client that is silent after its last answer is not listened to") {
  for (const signals how : both) {
    bench f(how);
    f.begin();
    peer_stream& page = open(f.st, "GET", "/", 0);
    REQUIRE(f.until([&] { return page.ended; }));
    f.goes_deaf(); // so the PING behind the GOAWAY has no answer: server_config::linger, a second
    f.end_begins();
    f.pass(milliseconds(300));
    f.cut_ends_it();
  }
}

TEST_CASE("h2 cut: alone it wakes nobody, and a stop that comes then waits for nothing") {
  for (const signals how : both) {
    bench f(how);
    f.begin();
    peer_stream& wait = open(f.st, "GET", "/wait", 0);
    REQUIRE(f.until([&] { return f.h.began == 1; }));
    f.pass(seconds(1));
    f.cut.request_cancel();
    f.pass(seconds(5));
    REQUIRE(!f.over);
    CHECK(!wait.ended);
    CHECK(!f.h.told);
    const instant now = f.w.now();
    f.end_begins();
    CHECK(f.until([&] { return f.over; }, seconds(100)));
    CHECK_EQ((f.w.now() - now).ns, 0);
    CHECK(f.h.told);
    CHECK_EQ(f.conn_pool.in_use(), 0u);
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("h2 cut: alone it leaves an idle connection its idle_timeout") {
  bench f(signals::one);
  f.scfg.idle_timeout = seconds(20);
  f.begin();
  f.pass(milliseconds(1)); // its SETTINGS go, for a send ends at the cut also alone
  f.cut.request_cancel();
  f.pass(seconds(19));
  CHECK(!f.over);
  CHECK(f.until([&] { return f.over; }, seconds(3)));
  CHECK_EQ(f.sstats.timeouts, 1u);
}

TEST_CASE("h2 cut: it is no time-out of the client's") {
  bench f(signals::two);
  f.begin();
  open(f.st, "GET", "/wait", 0);
  REQUIRE(f.until([&] { return f.h.began == 1; }));
  f.end_begins();
  f.pass(seconds(1));
  f.cut_ends_it();
  CHECK_EQ(f.sstats.timeouts, 0u);
}
