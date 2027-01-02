// What a streaming handler's first words settle: the head goes with its first write, also one of
// nothing, and keeps the status that it has then.
#include "http3_server_scenario.hpp"

#include <string>
#include <string_view>

using namespace http3_server_scenario;

namespace {

struct pages {
  exec::executor* ex = nullptr;
  bool said = true; // what each write and flush answered
  int returned = 0;

  static constexpr bool streams(const http::request_head&) noexcept { return true; }
  vtr::task<void> note(vtr::task<bool> answer) {
    const bool yes = co_await std::move(answer);
    said = said && yes;
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body&, Out& out) {
    const std::string_view path = head.target;
    if (path == "/304-first" || path == "/200-first") {
      const bool without = path == "/304-first";
      out.status = without ? 304 : 200;
      co_await note(out.write(std::string_view("a")));
      out.status = without ? 200 : 304;
      co_await note(out.write(std::string_view("b")));
      co_await note(out.flush());
    } else if (path == "/head-alone") {
      co_await note(out.write(std::string_view{}, io::write));
      (void)co_await ex->sleep_for(time::seconds(1));
    }
    CHECK(head.target.starts_with('/')); // its request is there until it returns (linux-asan)
    ++returned;
  }
};

struct bench {
  explicit bench(std::string path) : sc(handler) {
    handler.ex = &sc.fx.ex;
    sc.app.requests.push_back(get(std::move(path)));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  }
  const auto& answer() const { return sc.app.requests[0]; }
  pages handler;
  scenario<pages> sc;
};

} // namespace

TEST_CASE("http3 late status: the first write settles the status, and whether there is a body") {
  for (const bool without : {true, false}) {
    bench at(without ? "/304-first" : "/200-first");
    REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched; }));
    CHECK_EQ(at.answer().status, without ? 304u : 200u);
    CHECK(!at.answer().reset);
    CHECK_EQ(at.answer().response_body, without ? "" : "ab");
    CHECK(at.handler.said);
  }
}

TEST_CASE("http3 late status: a write of nothing with io::write sends the head") {
  bench at("/head-alone");
  REQUIRE(at.sc.fx.run_until([&] { return at.answer().received != 0; }, time::milliseconds(500)));
  CHECK_EQ(at.handler.returned, 0);
  CHECK(at.handler.said);
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.fetched; }));
  CHECK(!at.answer().reset);
}
