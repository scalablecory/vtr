// What a flush and a write say when the bytes that they are about were thrown away: the client's
// request turned out to be malformed while its response was being sent, so the server reset the
// stream. And when nothing but the end of the stream is still to go.
#include "http3_server_scenario.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace http3_server_scenario;

namespace {

enum class asks : std::uint8_t {
  flush_after,  // writes, reads what is malformed, then flushes
  write_after,  // the same, then writes
  flush_during, // another task flushes while it reads
  write_during, // another task waits in a write for room while it reads
};

struct reader_writer {
  exec::executor* ex = nullptr;
  asks way = asks::flush_after;
  std::optional<bool> said{};
  time::instant at{}, failed_at{};
  bool began = false, failed = false;
  bool returned = false;

  template <class Out>
  vtr::task<void> other(Out& out) {
    if (way == asks::flush_during)
      said = co_await out.flush();
    else
      said = co_await out.write(std::string(30'000, 'y'));
    at = ex->now();
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body& in, Out& out) {
    CHECK(co_await out.write(std::string(20'000, 'x')));
    const bool during = way == asks::flush_during || way == asks::write_during;
    if (during)
      ex->spawn(other(out));
    began = true;
    (void)co_await ex->sleep_for(time::milliseconds(300)); // the client's window is shut by now
    CHECK(!said);
    for (;;) {
      const auto piece = co_await in.read();
      if (!piece) {
        CHECK_EQ(piece.error(), io::error::connection_reset);
        failed = true;
        break;
      }
      if (piece->empty())
        break;
    }
    failed_at = ex->now();
    if (way == asks::flush_after)
      said = co_await out.flush();
    else if (way == asks::write_after)
      said = co_await out.write(std::string_view("z"));
    if (!during)
      at = ex->now();
    while (!said)
      (void)co_await ex->sleep_for(time::milliseconds(10));
    CHECK(!co_await out.finish());
    returned = true;
  }
};

h3::server_config roomy() {
  h3::server_config cfg;
  cfg.write_window = 30'000;
  return cfg;
}

struct ender {
  exec::executor* ex = nullptr;
  const quic::driver_stats* driver = nullptr;
  bool trailers = false;
  std::uint64_t datagrams = 0;
  bool said = false, returned = false;
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    if (trailers)
      CHECK(out.add_trailer("x-sum", "1"));
    CHECK(co_await out.write(std::string_view("all")));
    CHECK(co_await out.flush());
    const std::uint64_t before = driver->datagrams_out;
    CHECK(co_await out.finish());
    CHECK_EQ(driver->datagrams_out, before);
    said = co_await out.flush();
    datagrams = driver->datagrams_out - before;
    (void)co_await ex->sleep_for(time::seconds(1));
    returned = true;
  }
};

} // namespace

TEST_CASE("http3 flush lost: when the client's malformed body ends the stream, no flush and no "
          "write says that its bytes went") {
  for (const asks way :
       {asks::flush_after, asks::write_after, asks::flush_during, asks::write_during})
    for (const bool trailers : {false, true}) {
      reader_writer handler{.way = way};
      scenario<reader_writer> sc(handler, {}, 1, roomy());
      handler.ex = &sc.fx.ex;
      sc.app.read_budget = 0;
      auto asked = get("/");
      asked.method = "POST";
      asked.body = "hello";
      if (trailers)
        asked.trailers.emplace_back(":status", "200"); // RFC 9114 4.3: no pseudo-header there
      else
        asked.fields.emplace_back("content-length", "3");
      sc.app.requests.push_back(asked);
      sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
      REQUIRE(sc.fx.run_until([&] { return handler.returned; }, time::seconds(100)));
      CHECK(handler.failed);
      CHECK(handler.said == false);
      CHECK((handler.at - handler.failed_at) < time::milliseconds(50)); // no time-out's word
      CHECK_EQ(sc.stats.write_timeouts, 0u);
      REQUIRE(sc.fx.run_until([&] { return sc.fetched; }));
      CHECK(sc.app.requests[0].reset);
    }
}

TEST_CASE("http3 flush lost: the client hears of the reset when the read fails, not at the next "
          "thing that happens") {
  reader_writer handler{.way = asks::write_during}; // which then waits
  scenario<reader_writer> sc(handler, {}, 1, roomy());
  handler.ex = &sc.fx.ex;
  sc.app.read_budget = 0;
  auto asked = get("/");
  asked.method = "POST";
  asked.body = "hello";
  asked.fields.emplace_back("content-length", "3");
  sc.app.requests.push_back(asked);
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return handler.failed; }));
  const time::instant failed = sc.fx.ex.now();
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].reset; }));
  CHECK_EQ((sc.fx.ex.now() - failed).ns, time::microseconds(100).ns); // the way to the client
}

TEST_CASE("http3 flush lost: a flush behind finish() waits until the end of the stream has gone") {
  for (const bool trailers : {false, true}) {
    ender handler{.trailers = trailers};
    scenario<ender> sc(handler);
    handler.ex = &sc.fx.ex;
    handler.driver = &sc.dstats;
    sc.app.requests.push_back(get("/"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.fetched; }));
    CHECK(handler.said);
    CHECK_EQ(handler.datagrams, 1u);
    CHECK(!handler.returned); // the client had it all while the handler still computed
    CHECK_EQ(sc.app.requests[0].response_body, "all");
  }
}
