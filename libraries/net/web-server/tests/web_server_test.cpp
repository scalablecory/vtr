// web::serve on a network that the test makes up: who is served, what is refused, and what the
// options change.
#include "lamp_house.hpp"

#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/testing/testing.hpp>

using namespace lamp_house;
using net::testing::expect_failure;

TEST_CASE("web server: the table is served on port 8080, and the program's user is told where") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    const std::string before = co_await answer_to(on.net, get("/porch", "localhost:8080"));
    CHECK(before.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK(before.ends_with("\r\n\r\noff"));
    CHECK(has(before, "\r\nDate: Wed, 01 Jul 2026 12:00:00 GMT\r\n"));
    const std::string change =
        co_await answer_to(on.net, "PUT /porch/on HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n\r\n");
    CHECK(change.starts_with("HTTP/1.1 204"));
    const std::string after = co_await answer_to(on.net, get("/porch", "[::1]:8080"));
    CHECK(after.ends_with("\r\n\r\non"));
    on.stop();
  });
  REQUIRE(at.net.told().size() == 1u);
  CHECK_EQ(at.net.told()[0], "serving on http://127.0.0.1:8080/");
}

TEST_CASE("web server: another port, for other machines, and lines for somebody else") {
  scene at;
  std::vector<std::string> lines;
  play(
      at,
      [](scene& on) -> task<void> {
        on.got.push_back(co_await answer_to(on.net, get("/porch", "house.example"), 80));
        on.stop();
      },
      web::from_everywhere{}, web::port{80},
      web::tells{[&](std::string_view line) noexcept { lines.emplace_back(line); }});
  CHECK(at.got.at(0).ends_with("\r\n\r\noff"));
  CHECK(at.net.told().empty());
  REQUIRE(lines.size() == 1u);
  CHECK_EQ(lines[0], "serving on http://127.0.0.1:80/ and for other machines");
}

namespace {
// A machine without an operating system: nobody else is on it, and it gets its address late.
struct machine : made_up_network {
  static constexpr bool has_loopback = false;
  std::optional<io::ipv6_address> now;
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept { return now; }
};
} // namespace

TEST_CASE("web server: a machine that is the program alone serves everybody, and tells when") {
  scene_on<machine> at;
  machine& net = at.net;
  const auto first = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 7));
  net.after(5_s, [&] { net.now = first; });
  net.after(10_s, [&] { net.now = {}; }); // the cable is out, and in again
  net.after(15_s, [&] { net.now = first; });
  net.after(20_s,
            [&] { net.now = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 7); });
  play(at, [](scene_on<machine>& on) -> task<void> {
    CHECK(on.net.told().empty());
    (void)co_await on.sleep(30_s);
    on.got.push_back(co_await answer_to(on.net, get("/porch", "lamp.example")));
    on.stop();
  });
  CHECK(at.got.at(0).starts_with("HTTP/1.1 200"));
  REQUIRE(net.told().size() == 2u);
  CHECK_EQ(net.told()[0], "serving on http://192.0.2.7:8080/");
  CHECK_EQ(net.told()[1], "serving on http://[2001:db8::7]:8080/");
}

TEST_CASE("web server: a port that is taken is a failure that says what to do") {
  made_up_network net;
  house home;
  const auto taken = net.listen({here, 8080});
  expect_failure(
      net, [&](auto& on) { return web::serve<lamp_api>(on, home); }, web::serve_error::port_taken);
  try {
    net::run(net, [&](auto& on) { return web::serve<lamp_api>(on, home); });
    CHECK(false);
  } catch (const state_conflict& e) {
    CHECK(e.code() == errc::address_in_use);
    CHECK_EQ(std::string_view(e.what()),
             "another program serves on this port already: end that one, or take another port "
             "with web::port");
  }
}

TEST_CASE("web server: limits and times that make no sense are refused before it listens") {
  made_up_network net;
  house home;
  const auto refused = [&](auto option, web::serve_error why) {
    expect_failure(net, [&](auto& on) { return web::serve<lamp_api>(on, home, option); }, why);
  };
  refused(web::limits{.connections = 0}, web::serve_error::bad_limits);
  refused(web::limits{.requests = 0}, web::serve_error::bad_limits);
  refused(web::limits{.header_bytes = 0}, web::serve_error::bad_limits);
  refused(web::limits{.receive_bytes = 0}, web::serve_error::bad_limits);
  refused(web::limits{.receive_bytes = web::limits::most_bytes + 1}, web::serve_error::bad_limits);
  refused(web::limits{.header_bytes = web::limits::most_bytes + 1}, web::serve_error::bad_limits);
  refused(web::limits{.body_bytes = ~std::uint64_t{0}}, web::serve_error::bad_limits);
  refused(web::times{.silence = 0_s}, web::serve_error::bad_times);
  refused(web::times{.head = 0_s}, web::serve_error::bad_times);
  refused(web::times{.body = 0_s}, web::serve_error::bad_times);
  refused(web::times{.sending = 0_s}, web::serve_error::bad_times);
  refused(web::times{.last_answers = 0_s - 1_s}, web::serve_error::bad_times);
}

TEST_CASE("web server: what is no name in web::called is refused before it listens") {
  made_up_network net;
  house home;
  for (const char* const no_name : {"", "http://house.example", "house.example:8080", "house/lamp",
                                    "house.example.", "*.example", "my house",
                                    "k\xc3\xbc"
                                    "che"})
    expect_failure(
        net,
        [&](auto& on) {
          return web::serve<lamp_api>(on, home, web::called{"house.example", no_name});
        },
        web::serve_error::no_name);
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        on.stop();
        co_return;
      },
      web::called{"House-1.example", "10.0.0.7", "fe80::1", "[fe80::1]", "my_house"});
  CHECK_EQ(at.net.told().size(), 1u); // that it serves
}

namespace {
template <class Text>
concept name_taken = requires(Text&& text) { web::called{static_cast<Text &&>(text)}; };
} // namespace

TEST_CASE("web server: a name that is made in the call, and gone after it, does not compile") {
  CHECK(!name_taken<std::string>);
  CHECK(!name_taken<const std::string>);
  CHECK(name_taken<std::string&>);
  CHECK(name_taken<const std::string&>);
  CHECK(name_taken<std::string_view>);
  CHECK(name_taken<const char*>);
  CHECK(name_taken<const char (&)[6]>);
}

TEST_CASE("web server: a name that only points to this machine is refused, unless it is allowed") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (const char* host :
             {"evil.example", "evil.example:8080", "localhost.evil.example", "1.2.3.4.evil.example",
              "xlocalhost", "porch.example.evil.example",
              // from here on it is served
              "localhost", "localhost:8080", "LocalHost:8080", "localhost.", "127.0.0.1",
              "127.0.0.1:8080", "[::1]", "[::1]:8080", "10.0.0.7", "[fe80::1]:8080",
              "porch.example", "Porch.Example:81", "house.local", "house.local:8080"})
          on.got.push_back(co_await answer_to(on.net, get("/porch", host)));
        on.stop();
      },
      web::called{"porch.example", "house.local"});
  REQUIRE(at.got.size() == 20u);
  for (std::size_t i = 0; i < at.got.size(); ++i)
    CHECK_EQ(at.got[i].substr(0, 12), i < 6 ? "HTTP/1.1 421" : "HTTP/1.1 200");
  CHECK(has(at.got[0], "web::called"));
}

namespace {
std::string put_from(std::string_view origin) {
  return "PUT /porch/on HTTP/1.1\r\nHost: localhost:8080\r\nOrigin: " + std::string(origin) +
         "\r\n\r\n";
}
} // namespace

TEST_CASE("web server: a page of another website cannot change anything here") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (const char* origin : {"https://evil.example", "null", "http://localhost.evil.example",
                                   "http://203.0.113.5", "http://127.evil.example"})
          on.got.push_back(co_await answer_to(on.net, put_from(origin)));
        CHECK(!on.home.lamp);
        for (const char* origin : {"http://localhost", "http://localhost:3000", "http://127.0.0.1",
                                   "http://127.0.0.1:8080", "http://[::1]", "http://[::1]:81",
                                   "https://app.example", "https://App.Example:444"})
          on.got.push_back(co_await answer_to(on.net, put_from(origin)));
        const std::string read =
            co_await answer_to(on.net, "GET /porch HTTP/1.1\r\nHost: localhost\r\n"
                                       "Origin: https://evil.example\r\n\r\n");
        CHECK(read.starts_with("HTTP/1.1 200")); // which the browser does not show to that page
        on.stop();
      },
      web::called{"app.example"});
  REQUIRE(at.got.size() == 13u);
  for (std::size_t i = 0; i < at.got.size(); ++i)
    CHECK_EQ(at.got[i].substr(0, 12), i < 5 ? "HTTP/1.1 403" : "HTTP/1.1 204");
}

TEST_CASE("web server: one for everybody refuses no name and no website") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const std::string named = co_await answer_to(on.net, get("/porch", "any.example"));
        CHECK(named.starts_with("HTTP/1.1 200"));
        const std::string put = co_await answer_to(on.net, put_from("https://any.example"));
        CHECK(put.starts_with("HTTP/1.1 204"));
        on.stop();
      },
      web::from_everywhere{});
}

TEST_CASE("web server: a handler that throws is a 500, a line for the user, and no more") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    const std::string failed = co_await answer_to(on.net, get("/broken"));
    CHECK(failed.starts_with("HTTP/1.1 500"));
    CHECK(!has(failed, "timed out"));
    const std::string next = co_await answer_to(on.net, get("/porch"));
    CHECK(next.starts_with("HTTP/1.1 200"));
    on.stop();
  });
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "GET /broken failed: timed out");
}

TEST_CASE("web server: a failure's line has no query, no second line, and room for the reason") {
  struct repeats : std::exception {
    const char* what() const noexcept override { return "no lamp \"x\nserving on evil\x1b[2J\""; }
  };
  const repeats thrown;
  CHECK_EQ(web::detail::failure_line("GET", "/lamp?key=secret", &thrown, 0).view(),
           "GET /lamp failed: no lamp \"x serving on evil [2J\"");
  const std::string long_path = "/" + std::string(1000, 'a');
  CHECK_EQ(web::detail::failure_line("GET", long_path, nullptr, 0).view(),
           "GET " + long_path.substr(0, 80) + "... failed: it threw what is no std::exception");
  CHECK_EQ(web::detail::failure_line("GET", long_path.substr(0, 80), nullptr, 0).view(),
           "GET " + long_path.substr(0, 80) + " failed: it threw what is no std::exception");
}

TEST_CASE("web server: many failures get one line a second, which counts the others") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    std::string all;
    for (int i = 0; i < 50; ++i)
      all += get("/broken");
    caller one(on.net);
    (void)co_await one.connect();
    for (int round = 0; round < 3; ++round) {
      (void)co_await one.say(all);
      (void)co_await one.hear(2_s);
    }
    on.stop();
  });
  REQUIRE(at.net.told().size() == 4u);
  CHECK_EQ(at.net.told()[1], "GET /broken failed: timed out");
  CHECK_EQ(at.net.told()[2], "GET /broken failed (and 49 more before): timed out");
  CHECK_EQ(at.net.told()[3], "GET /broken failed (and 49 more before): timed out");
}

TEST_CASE("web server: over the limit of requests is 503, and the connection stays") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller first(on.net), second(on.net), third(on.net);
        for (caller* each : {&first, &second, &third})
          (void)co_await each->connect();
        (void)co_await first.say(get("/think"));
        (void)co_await second.say(get("/think"));
        (void)co_await third.say(get("/porch"));
        const std::string busy = co_await third.hear(1_s);
        CHECK(busy.starts_with("HTTP/1.1 503"));
        CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
        (void)co_await on.sleep(2_s);
        (void)co_await third.say(get("/porch"));
        const std::string later = co_await third.hear(1_s);
        CHECK(later.starts_with("HTTP/1.1 200"));
        CHECK(!third.closed);
        on.stop();
      },
      web::limits{.requests = 2});
  CHECK_EQ(at.home.most_thinking, 2);
}

TEST_CASE("web server: over the limit of connections is 503 and closed, until one has gone") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller first(on.net), second(on.net);
        (void)co_await first.connect();
        (void)co_await second.connect();
        (void)co_await second.say(get("/porch"));
        const std::string busy = co_await second.hear();
        CHECK(busy.starts_with("HTTP/1.1 503"));
        CHECK(second.closed);
        first.hang_up();
        (void)co_await on.sleep(1_s);
        const std::string later = co_await answer_to(on.net, get("/porch"));
        CHECK(later.starts_with("HTTP/1.1 200"));
        on.stop();
      },
      web::limits{.connections = 1});
}

namespace {
std::string with_field_of(std::size_t size) {
  return "GET /porch HTTP/1.1\r\nHost: localhost\r\nX: " + std::string(size, 'x') + "\r\n\r\n";
}
} // namespace

TEST_CASE("web server: the sizes of a request are the program's to choose") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const std::string fits = co_await answer_to(on.net, with_field_of(19'000));
        CHECK(fits.starts_with("HTTP/1.1 200"));
        const std::string long_head = co_await answer_to(on.net, with_field_of(21'000));
        CHECK(long_head.starts_with("HTTP/1.1 431"));
        const std::string long_body =
            co_await answer_to(on.net, "PUT /porch/on HTTP/1.1\r\nHost: localhost\r\n"
                                       "Content-Length: 11\r\n\r\n12345678901");
        CHECK(long_body.starts_with("HTTP/1.1 413"));
        on.stop();
      },
      web::limits{.header_bytes = 20'000, .body_bytes = 10, .receive_bytes = 1000});
}
