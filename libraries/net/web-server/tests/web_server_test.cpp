// web::serve on a network that the test makes up: who is served, what is refused, and what the
// options change.
#include "lamp_house.hpp"

#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/testing/testing.hpp>

using namespace lamp_house;
using net::testing::expect_failure;

TEST_CASE("web server: the table is served on port 8080, and the program's user is told where") {
  made_up_network net;
  house home;
  std::string before, change, after;
  together(
      net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
      [&](io::cancel_source& stop) -> task<void> {
        before = co_await answer_to(net, get("/porch", "localhost:8080"));
        change = co_await answer_to(net, "PUT /porch/on HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n\r\n");
        after = co_await answer_to(net, get("/porch", "[::1]:8080"));
        stop.request_cancel();
      });
  CHECK(before.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(before.ends_with("\r\n\r\noff"));
  CHECK(has(before, "\r\nDate: Wed, 01 Jul 2026 12:00:00 GMT\r\n"));
  CHECK(change.starts_with("HTTP/1.1 204"));
  CHECK(after.ends_with("\r\n\r\non"));
  REQUIRE(net.told().size() == 1u);
  CHECK_EQ(net.told()[0], "serving on http://127.0.0.1:8080/");
}

TEST_CASE("web server: another port, for other machines, and lines for somebody else") {
  made_up_network net;
  house home;
  std::string there;
  std::vector<std::string> lines;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(
            net, stop, web::from_everywhere{}, web::port{80}, home,
            web::tells{[&](std::string_view line) noexcept { lines.emplace_back(line); }});
      },
      [&](io::cancel_source& stop) -> task<void> {
        there = co_await answer_to(net, get("/porch", "house.example"), 80);
        stop.request_cancel();
      });
  CHECK(there.ends_with("\r\n\r\noff"));
  CHECK(net.told().empty());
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
  machine net;
  house home;
  std::string answer;
  net.after(5_s, [&] {
    net.now = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 7));
  });
  net.after(10_s, [&] { net.now = {}; }); // the cable is out, and in again
  net.after(15_s, [&] {
    net.now = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 7));
  });
  net.after(20_s,
            [&] { net.now = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 7); });
  const auto client = [&](io::cancel_source& stop) -> task<void> {
    CHECK(net.told().empty());
    (void)co_await net.loop().sleep_for(30_s);
    answer = co_await answer_to(net, get("/porch", "lamp.example"));
    stop.request_cancel();
  };
  const auto server = [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); };
  net::run(net, [&](auto&) { return both(server, client); });
  CHECK(answer.starts_with("HTTP/1.1 200"));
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
  refused(web::times{.silence = 0_s}, web::serve_error::bad_times);
  refused(web::times{.head = 0_s}, web::serve_error::bad_times);
  refused(web::times{.body = 0_s}, web::serve_error::bad_times);
  refused(web::times{.sending = 0_s}, web::serve_error::bad_times);
  refused(web::times{.last_answers = 0_s - 1_s}, web::serve_error::bad_times);
}

TEST_CASE("web server: a name that only points to this machine is refused, unless it is allowed") {
  made_up_network net;
  house home;
  std::vector<std::string> answers;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(net, home, web::called{"porch.example", "house.local"}, stop);
      },
      [&](io::cancel_source& stop) -> task<void> {
        for (const char* host : {"evil.example", "localhost.evil.example", "1.2.3.4.evil.example",
                                 "xlocalhost", "LocalHost:8080", "localhost.", "10.0.0.7",
                                 "[fe80::1]:8080", "Porch.Example:81", "house.local"})
          answers.push_back(co_await answer_to(net, get("/porch", host)));
        stop.request_cancel();
      });
  REQUIRE(answers.size() == 10u);
  for (std::size_t i = 0; i < answers.size(); ++i)
    CHECK_EQ(answers[i].substr(0, 12), i < 4 ? "HTTP/1.1 421" : "HTTP/1.1 200");
  CHECK(has(answers[0], "web::called"));
}

TEST_CASE("web server: a page of another website cannot change anything here") {
  made_up_network net;
  house home;
  const auto put = [&](std::string_view origin) {
    return answer_to(net, "PUT /porch/on HTTP/1.1\r\nHost: localhost:8080\r\nOrigin: " +
                              std::string(origin) + "\r\n\r\n");
  };
  std::vector<std::string> answers;
  bool untouched = false;
  std::string read;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(net, home, web::called{"app.example"}, stop);
      },
      [&](io::cancel_source& stop) -> task<void> {
        for (const char* origin : {"https://evil.example", "null", "http://localhost.evil.example",
                                   "http://203.0.113.5", "http://127.evil.example"})
          answers.push_back(co_await put(origin));
        untouched = !home.lamp;
        for (const char* origin : {"http://localhost:3000", "http://127.0.0.1:8080",
                                   "http://[::1]:81", "https://app.example"})
          answers.push_back(co_await put(origin));
        read = co_await answer_to(net, "GET /porch HTTP/1.1\r\nHost: localhost\r\n"
                                       "Origin: https://evil.example\r\n\r\n");
        stop.request_cancel();
      });
  CHECK(untouched);
  REQUIRE(answers.size() == 9u);
  for (std::size_t i = 0; i < answers.size(); ++i)
    CHECK_EQ(answers[i].substr(0, 12), i < 5 ? "HTTP/1.1 403" : "HTTP/1.1 204");
  CHECK(read.starts_with("HTTP/1.1 200")); // which the browser does not show to that page
}

TEST_CASE("web server: a handler that throws is a 500, a line for the user, and no more") {
  made_up_network net;
  house home;
  std::string failed, next;
  together(
      net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
      [&](io::cancel_source& stop) -> task<void> {
        failed = co_await answer_to(net, get("/broken"));
        next = co_await answer_to(net, get("/porch"));
        stop.request_cancel();
      });
  CHECK(failed.starts_with("HTTP/1.1 500"));
  CHECK(!has(failed, "timed out"));
  CHECK(next.starts_with("HTTP/1.1 200"));
  REQUIRE(net.told().size() == 2u);
  CHECK_EQ(net.told()[1], "GET /broken failed: timed out");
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
  made_up_network net;
  house home;
  together(
      net, [&](io::cancel_token stop) { return web::serve<lamp_api>(net, home, stop); },
      [&](io::cancel_source& stop) -> task<void> {
        std::string all;
        for (int i = 0; i < 50; ++i)
          all += get("/broken");
        caller one(net);
        (void)co_await one.connect();
        for (int round = 0; round < 3; ++round) {
          (void)co_await one.say(all);
          (void)co_await one.hear(2_s);
        }
        stop.request_cancel();
      });
  REQUIRE(net.told().size() == 4u);
  CHECK_EQ(net.told()[1], "GET /broken failed: timed out");
  CHECK_EQ(net.told()[2], "GET /broken failed (and 49 more before): timed out");
  CHECK_EQ(net.told()[3], "GET /broken failed (and 49 more before): timed out");
}

TEST_CASE("web server: over the limit of requests is 503, and the connection stays") {
  made_up_network net;
  house home{.loop = &net.loop()};
  std::string busy, later;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(net, home, web::limits{.requests = 2}, stop);
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller first(net), second(net), third(net);
        for (caller* each : {&first, &second, &third})
          (void)co_await each->connect();
        (void)co_await first.say(get("/think"));
        (void)co_await second.say(get("/think"));
        (void)co_await third.say(get("/porch"));
        busy = co_await third.hear(1_s);
        (void)co_await net.loop().sleep_for(2_s);
        (void)co_await third.say(get("/porch"));
        later = co_await third.hear(1_s);
        CHECK(!third.closed);
        stop.request_cancel();
      });
  CHECK(busy.starts_with("HTTP/1.1 503"));
  CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
  CHECK(later.starts_with("HTTP/1.1 200"));
  CHECK_EQ(home.most_thinking, 2);
}

TEST_CASE("web server: over the limit of connections is 503 and closed, until one has gone") {
  made_up_network net;
  house home;
  std::string busy, later;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(net, home, web::limits{.connections = 1}, stop);
      },
      [&](io::cancel_source& stop) -> task<void> {
        caller first(net), second(net);
        (void)co_await first.connect();
        (void)co_await second.connect();
        (void)co_await second.say(get("/porch"));
        busy = co_await second.hear();
        CHECK(second.closed);
        first.hang_up();
        (void)co_await net.loop().sleep_for(1_s);
        later = co_await answer_to(net, get("/porch"));
        stop.request_cancel();
      });
  CHECK(busy.starts_with("HTTP/1.1 503"));
  CHECK(later.starts_with("HTTP/1.1 200"));
}

TEST_CASE("web server: the sizes of a request are the program's to choose") {
  made_up_network net;
  house home;
  std::string long_head, long_body, fits;
  together(
      net,
      [&](io::cancel_token stop) {
        return web::serve<lamp_api>(
            net, home, web::limits{.header_bytes = 20'000, .body_bytes = 10, .receive_bytes = 1000},
            stop);
      },
      [&](io::cancel_source& stop) -> task<void> {
        const auto with = [](std::size_t size) {
          return "GET /porch HTTP/1.1\r\nHost: localhost\r\nX: " + std::string(size, 'x') +
                 "\r\n\r\n";
        };
        fits = co_await answer_to(net, with(19'000));
        long_head = co_await answer_to(net, with(21'000));
        long_body = co_await answer_to(net, "PUT /porch/on HTTP/1.1\r\nHost: localhost\r\n"
                                            "Content-Length: 11\r\n\r\n12345678901");
        stop.request_cancel();
      });
  CHECK(fits.starts_with("HTTP/1.1 200"));
  CHECK(long_head.starts_with("HTTP/1.1 431"));
  CHECK(long_body.starts_with("HTTP/1.1 413"));
}
