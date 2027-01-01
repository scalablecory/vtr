// A streaming handler that never reads its request's body: it refuses the upload, aborts or throws,
// early or late. Whether the body is still coming then or has arrived whole, the client gets its
// stream back and can send the next request, here more than it may have open at once.
#include "http3_server_scenario.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>

using namespace http3_server_scenario;

namespace {

enum class way : std::uint8_t {
  answers,       // 403, at once
  waits_answers, // 403, after many round trips
  waits_aborts,  // after many round trips
  aborts_waits,  // at once, and runs on for many round trips
  waits_throws,  // after many round trips
  until_stopped, // returns, and many round trips after its stop
};

struct unreader {
  exec::executor* ex = nullptr;
  way does = way::answers;
  int began = 0, returned = 0;

  static constexpr bool streams(const http::request_head&) noexcept { return true; }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    ++began;
    if (does == way::aborts_waits)
      out.abort();
    if (does == way::until_stopped)
      CHECK(!co_await ex->sleep_for(time::seconds(60), out.stop()));
    if (does != way::answers)
      (void)co_await ex->sleep_for(time::milliseconds(100));
    ++returned;
    if (does == way::waits_throws)
      throw std::runtime_error("not today");
    if (does == way::waits_aborts)
      out.abort();
    out.status = 403;
  }
};

constexpr std::size_t together = 8; // what the client may have open at once
constexpr std::size_t requests = 20;

h3::server_config config_with(time::duration stall) {
  h3::server_config cfg;
  cfg.stall_timeout = stall;
  return cfg;
}

vtr::task<void> sleep(exec::executor& ex, time::duration length, bool& over) {
  (void)co_await ex.sleep_for(length);
  over = true;
}

// `requests` uploads of so many octets each.
struct bench {
  bench(way does, std::size_t octets, time::duration stall) : bench(does, octets, stall, 0.0, 1) {}
  bench(way does, std::size_t octets, time::duration stall, double loss, std::uint64_t seed)
      : sc(handler, {.latency = time::milliseconds(5), .loss = loss}, seed, config_with(stall)) {
    handler.does = does;
    handler.ex = &sc.fx.ex;
    sc.app.close_when_done = false;
    auto asked = get("/upload");
    asked.method = "POST";
    asked.body.assign(octets, 'b');
    for (std::size_t i = 0; i < requests; ++i)
      sc.app.requests.push_back(asked);
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  }
  void pass(time::duration length) {
    bool over = false;
    sc.fx.ex.spawn(sleep(sc.fx.ex, length, over));
    REQUIRE(sc.fx.run_until([&] { return over; }));
  }
  void all_end() {
    CHECK(sc.fx.run_until([&] { return sc.app.all_done(); }, time::seconds(20)));
    (void)sc.fx.run_until([&] { return handler.returned == static_cast<int>(requests); },
                          time::seconds(1));
    CHECK_EQ(handler.returned, static_cast<int>(requests));
    const auto all_gone = [&] {
      bool fin = false;
      for (std::size_t i = 0; i < requests; ++i)
        if (sc.srv->conn[0].read(4 * i, {}, fin) !=
            std::unexpected(quic::stream_error::unknown_stream))
          return false;
      return true;
    };
    CHECK(sc.fx.run_until(all_gone, time::seconds(5)));
  }
  unreader handler;
  scenario<unreader> sc;
};

// In the head's packet; past what HTTP/3 reads at once; the window full; more than it holds.
constexpr std::size_t sizes[] = {1, 1'000, 4'000, stream_window - 200, 3 * stream_window};
constexpr time::duration stalls[] = {time::duration{}, time::seconds(5)};

void all_answered(way does, std::size_t octets, time::duration stall) {
  bench at(does, octets, stall);
  at.all_end();
  const bool aborted = does == way::waits_aborts || does == way::aborts_waits;
  for (const auto& x : at.sc.app.requests) {
    CHECK_EQ(x.reset, aborted);
    CHECK_EQ(x.status, aborted ? 0u : does == way::waits_throws ? 500u : 403u);
    if (aborted && octets > stream_window) // it had more to send, and is told why it needn't
      CHECK_EQ(x.stop_code, h3::code(h3::error_code::internal_error));
  }
}

} // namespace

TEST_CASE("http3 unread body: who never reads it, and answers, aborts or throws, gives the "
          "client its stream back") {
  static_assert(requests > 2 * together);
  for (const way does :
       {way::answers, way::waits_answers, way::waits_aborts, way::aborts_waits, way::waits_throws})
    for (const std::size_t octets : sizes)
      for (const time::duration stall : stalls)
        all_answered(does, octets, stall);
}

TEST_CASE("http3 unread body: a client that no longer wants the answer gets its stream back too") {
  for (const std::size_t octets : sizes)
    for (const time::duration stall : stalls) {
      bench at(way::until_stopped, octets, stall);
      for (std::size_t i = 0; i < requests; ++i) { // one after the other, as they begin
        REQUIRE(at.sc.fx.run_until([&] { return at.handler.began > static_cast<int>(i); },
                                   time::seconds(5)));
        at.pass(time::milliseconds(30)); // what the window takes has arrived
        REQUIRE(at.sc.client.stop_sending(4 * i, h3::code(h3::error_code::request_cancelled)));
        poke(at.sc);
        if (octets > stream_window) { // told to send no more long before the handler returns
          const auto told = [&] { return at.sc.app.requests[i].stop_code != 0; };
          CHECK(at.sc.fx.run_until(told, time::milliseconds(50)));
        }
      }
      at.all_end();
    }
}

// The server's STOP_SENDING may be lost, or come when the client knows that all has arrived, and
// then it ends nothing: what arrives has to be read.
TEST_CASE("http3 unread body: the stream comes back over a line that loses packets too") {
  // 300 seeds of each way, three sizes and both stalls left no stream; in seed 140 the handshake
  // itself never ends.
  for (const way does : {way::answers, way::waits_aborts, way::aborts_waits})
    for (std::uint64_t seed = 1; seed <= 40; ++seed) {
      bench at(does, 4'000, time::duration{}, 0.2, seed);
      at.all_end();
    }
}
