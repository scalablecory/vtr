// A streaming handler whose first write fails, because its response's head can't go: the client
// takes only a shorter one, it has too many fields, or its status is none. The handler runs on, and
// whatever it does then, the request that it was given is still there: its head, its arena, its
// body, its stop. The client gets the refusal when the handler has returned. The heap here
// overwrites what it gets back, so that a request freed too early is seen without ASan too.
#include "http3_server_scenario.hpp"

#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace http3_server_scenario;

namespace {

void wiping_give(void*, void* block, std::size_t bytes, std::size_t align) noexcept {
  std::memset(block, 0xdd, bytes);
  alloc::default_give(nullptr, block, bytes, align);
}

// Why the head can't go.
enum class cause : std::uint8_t {
  long_for_client, // longer than the client's SETTINGS_MAX_FIELD_SECTION_SIZE
  many_fields,     // more than 64
  no_status,       // outside 200 to 599
};
// What the handler does when its write has failed.
enum class then : std::uint8_t {
  returns, // after a while
  throws,  // after a while
  reads,   // the body, to its end
  waits,   // for its stop
  aborts,  // at once
  ends,    // finish(), after a while
};

constexpr std::string_view target = "/a-target-that-is-long-enough-to-lie-in-the-arena-of-its-own";

struct stubborn {
  exec::executor* ex = nullptr;
  cause why = cause::long_for_client;
  then next = then::returns;
  bool at_once = false; // without a write: finish() is its first word
  std::optional<bool> wrote;
  bool knows_head = false, started = false, stopped = false;
  std::string body;
  bool body_failed = false;
  int returned = 0, failures = 0;
  bool failure_knows_head = false;

  static constexpr bool streams(const http::request_head&) noexcept { return true; }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& in, Out& out) {
    if (why == cause::no_status)
      out.status = 99;
    for (int i = 0; why == cause::many_fields && i < 65; ++i)
      CHECK(out.add_field("x-many", "1"));
    if (at_once)
      wrote = co_await out.finish();
    else
      wrote = co_await out.write(std::string_view("a"));
    started = out.started();
    if (next == then::aborts)
      out.abort();
    if (next == then::waits) {
      const auto slept = co_await ex->sleep_for(time::seconds(60), out.stop());
      stopped = !slept;
    } else {
      (void)co_await ex->sleep_for(time::milliseconds(100)); // many round trips
    }
    (void)in.arena().allocate(100, 1);
    while (next == then::reads) {
      const auto piece = co_await in.read();
      body_failed = !piece;
      if (!piece || piece->empty())
        break;
      body.append(reinterpret_cast<const char*>(piece->data()), piece->size());
    }
    knows_head = head.target == target;
    if (next == then::ends)
      CHECK(!co_await out.finish());
    ++returned;
    if (next == then::throws)
      throw std::runtime_error("the write failed");
  }
  void on_failure(const http::request_head& head, const std::exception*) noexcept {
    ++failures;
    failure_knows_head = head.target == target;
  }
};

h3::server_config config_with(time::duration stall, std::size_t max_body) {
  h3::server_config cfg;
  cfg.stall_timeout = stall;
  cfg.protocol.max_body = max_body;
  return cfg;
}

struct bench {
  bench(cause why, then next, time::duration stall, bool at_once = false,
        std::size_t max_body = 1 << 20)
      : sc(handler, {}, 1, config_with(stall, max_body)) {
    handler.ex = &sc.fx.ex;
    handler.why = why;
    handler.next = next;
    handler.at_once = at_once;
    sc.fx.memory.give = &wiping_give;
    if (why == cause::long_for_client)
      sc.app.offers.max_field_section_size = 100;
    auto asked = get(std::string(target));
    asked.method = "POST";
    asked.body = "hello";
    sc.app.requests.push_back(asked);
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  }
  const auto& answer() const { return sc.app.requests[0]; }
  stubborn handler;
  scenario<stubborn> sc;
};

vtr::task<void> a_while(exec::executor& ex, bool& over) {
  (void)co_await ex.sleep_for(time::milliseconds(50));
  over = true;
}

constexpr cause causes[] = {cause::long_for_client, cause::many_fields, cause::no_status};
constexpr time::duration stalls[] = {time::duration{}, time::seconds(5)};

} // namespace

TEST_CASE("http3 refused head: the handler has its request until it returns, and then the client "
          "its refusal") {
  for (const cause why : causes)
    for (const then next : {then::returns, then::throws, then::reads, then::ends})
      for (const time::duration stall : stalls)
        for (const bool at_once : {false, true}) {
          bench at(why, next, stall, at_once);
          REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched; }));
          CHECK_EQ(at.handler.returned, 1);
          CHECK(at.handler.wrote == false);
          CHECK(!at.handler.started);
          CHECK(at.handler.knows_head);
          CHECK(!at.handler.body_failed);
          CHECK_EQ(at.handler.body, next == then::reads ? "hello" : "");
          CHECK_EQ(at.handler.failures, next == then::throws ? 1 : 0);
          CHECK_EQ(at.handler.failure_knows_head, next == then::throws);
          CHECK(!at.answer().reset);
          CHECK_EQ(at.answer().status, why == cause::long_for_client ? 503u : 500u);
          CHECK_EQ(at.answer().response_body, "");
        }
}

TEST_CASE("http3 refused head: a body that fails afterwards doesn't change the refusal") {
  for (const cause why : causes) {
    bench at(why, then::reads, time::duration{}, false, 3); // "hello" is longer
    REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched; }));
    CHECK(at.handler.body_failed);
    CHECK_EQ(at.answer().status, why == cause::long_for_client ? 503u : 500u);
  }
}

TEST_CASE("http3 refused head: the client's reset still reaches the handler's stop") {
  for (const cause why : causes)
    for (const time::duration stall : stalls) {
      bench at(why, then::waits, stall);
      REQUIRE(at.sc.fx.run_until([&] { return at.handler.wrote.has_value(); }));
      bool over = false;
      at.sc.fx.ex.spawn(a_while(at.sc.fx.ex, over));
      REQUIRE(at.sc.fx.run_until([&] { return over; }));
      REQUIRE(at.handler.returned == 0);
      REQUIRE(at.sc.client.stop_sending(0, h3::code(h3::error_code::request_cancelled)));
      poke(at.sc);
      REQUIRE(at.sc.fx.run_until([&] { return at.handler.returned == 1; }, time::seconds(1)));
      CHECK(at.handler.stopped);
      CHECK(at.handler.knows_head);
    }
}

TEST_CASE(
    "http3 refused head: abort() with an unread body, or a refusal of it, gives the stream back "
    "for another request") {
  for (const then next : {then::aborts, then::returns}) {
    bench at(cause::no_status, next, time::duration{});
    at.sc.app.requests[0].body.assign(3 * stream_window, 'b'); // more than it may send unread
    for (int i = 0; i < 19; ++i)                               // the client may have 8 open
      at.sc.app.requests.push_back(at.sc.app.requests[0]);
    REQUIRE(at.sc.fx.run_until([&] { return at.sc.app.all_done(); }));
    REQUIRE(at.sc.fx.run_until([&] { return at.handler.returned == 20; }));
  }
}

TEST_CASE("http3 refused head: abort() is a reset there too, and the request stays") {
  for (const cause why : causes)
    for (const time::duration stall : stalls) {
      bench at(why, then::aborts, stall);
      REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched; }));
      CHECK(at.answer().reset);
      CHECK_EQ(at.answer().status, 0u);
      REQUIRE(at.sc.fx.run_until([&] { return at.handler.returned == 1; }));
      CHECK(at.handler.knows_head);
    }
}
