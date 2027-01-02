// web::serve on a network that the test makes up: who is served, what is refused, and what the
// options change.
#include "lamp_house.hpp"

#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/testing/testing.hpp>

using namespace lamp_house;
using namespace std::string_view_literals;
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
  CHECK_EQ(at.net.told()[0], "serving on http://127.0.0.1:8080/porch");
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
  CHECK_EQ(lines[0], "serving on http://127.0.0.1:80/porch and for other machines");
}

namespace {
// A network that remembers at which address somebody listened.
struct noting : made_up_network {
  io::ipv6_address listened;
  made_up_network::listener_type listen(const io::ipv6_endpoint& at) {
    listened = at.address();
    return made_up_network::listen(at);
  }
};
} // namespace

TEST_CASE("web server: it listens to this machine alone, unless it is told that others may come") {
  const auto nobody = [](scene_on<noting>& on) -> task<void> {
    on.stop();
    co_return;
  };
  scene_on<noting> alone, open;
  play(alone, nobody);
  CHECK(alone.net.listened ==
        io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)));
  play(open, nobody, web::from_everywhere{});
  CHECK(open.net.listened == io::ipv6_address::any());
}

namespace {
// A machine with other programs on it, whose network knows its address.
struct known_machine : made_up_network {
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept {
    return io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 7));
  }
};
} // namespace

TEST_CASE("web server: where others reach it is said when its network knows, and only to others") {
  const auto client = [](scene_on<known_machine>& on) -> task<void> {
    on.stop();
    co_return;
  };
  scene_on<known_machine> at;
  play(at, client, web::from_everywhere{});
  play(at, client);
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[0], "serving on http://127.0.0.1:8080/porch and for other machines at "
                             "http://192.0.2.7:8080/porch");
  CHECK_EQ(at.net.told()[1], "serving on http://127.0.0.1:8080/porch");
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
  CHECK_EQ(net.told()[0], "serving on http://192.0.2.7:8080/porch");
  CHECK_EQ(net.told()[1], "serving on http://[2001:db8::7]:8080/porch");
}

TEST_CASE("web server: a port that is taken is told by its number, and the failure says what to "
          "do") {
  made_up_network net;
  house home;
  const auto taken = net.listen({here, 8080});
  expect_failure(
      net, [&](auto& on) { return web::serve<lamp_api>(on, home); }, web::serve_error::port_taken);
  const std::vector<std::string> told(net.told().begin(), net.told().end());
  REQUIRE(told.size() == 1u);
  CHECK_EQ(told[0], "port 8080 is in use: by another program, or this one runs already");
  std::vector<std::string> lines;
  try {
    net::run(net, [&](auto& on) {
      return web::serve<lamp_api>(
          on, home, web::tells{[&](std::string_view line) noexcept { lines.emplace_back(line); }});
    });
    CHECK(false);
  } catch (const state_conflict& e) {
    CHECK(e.code() == errc::address_in_use);
    CHECK_EQ(std::string_view(e.what()),
             "the port is taken: end the program that has it. To change this program instead, "
             "give it another port in its source: web::port{8081}");
  }
  CHECK_EQ(net.told().size(), 1u); // the second one had somebody else to tell
  REQUIRE(lines.size() == 1u);
  CHECK_EQ(lines[0], told[0]);
}

TEST_CASE("web server: a port that the system keeps for others is told by its number") {
  using web::detail::why_no_listener;
  const auto why = [](errc code, std::uint16_t port) -> std::optional<web::serve_error> {
    try {
      if (code == errc::io_failure)
        raise<io_failure>(code);
      raise<state_conflict>(code);
    } catch (const failure& below) {
      return why_no_listener(below, port);
    }
  };
  CHECK(why(errc::io_failure, 80) == web::serve_error::port_refused);
  CHECK(why(errc::io_failure, 1023) == web::serve_error::port_refused);
  CHECK(!why(errc::io_failure, 1024).has_value());
  CHECK(!why(errc::io_failure, 0).has_value());
  CHECK(!why(errc::closed, 80).has_value());
  CHECK(why(errc::address_in_use, 80) == web::serve_error::port_taken);
  CHECK_EQ(web::detail::no_port_line(web::serve_error::port_refused, 80).view(),
           "port 80 is not for this program");
}

TEST_CASE("web server: limits and times that make no sense are refused before it listens") {
  made_up_network net;
  house home;
  const auto refused = [&](auto option, web::serve_error why) {
    expect_failure(net, [&](auto& on) { return web::serve<lamp_api>(on, home, option); }, why);
  };
  refused(web::limits{.connections = 0}, web::serve_error::bad_limits);
  refused(web::limits{.requests = 0}, web::serve_error::bad_limits);
  refused(web::limits{.requests_until_close = 0}, web::serve_error::bad_limits);
  refused(web::limits{.header_bytes = 0}, web::serve_error::bad_limits);
  refused(web::limits{.receive_bytes = 0}, web::serve_error::bad_limits);
  refused(web::limits{.header_bytes = 0, .receive_bytes = 0}, web::serve_error::bad_limits);
  refused(web::limits{.receive_bytes = web::limits::most_bytes + 1}, web::serve_error::bad_limits);
  refused(web::limits{.header_bytes = web::limits::most_bytes + 1}, web::serve_error::bad_limits);
  refused(web::limits{.body_bytes = ~std::uint64_t{0}}, web::serve_error::bad_limits);
  refused(web::times{.silence = 0_s}, web::serve_error::bad_times);
  refused(web::times{.head = 0_s}, web::serve_error::bad_times);
  refused(web::times{.body = 0_s}, web::serve_error::bad_times);
  refused(web::times{.sending = 0_s}, web::serve_error::bad_times);
  refused(web::times{.last_answers = 0_s - 1_s}, web::serve_error::bad_times);
  refused(web::times{.quiet = 0_s - 1_s}, web::serve_error::bad_times);
}

TEST_CASE("web server: what is no name in web::called is refused before it listens") {
  made_up_network net;
  house home;
  const std::string longest(63, 'a'), long_name = longest + "." + longest + "." + longest + ".";
  const std::string too_long[] = {longest + "a.example", long_name + longest.substr(1)};
  for (const std::string_view no_name : {""sv,
                                         "http://house.example"sv,
                                         "house.example:8080"sv,
                                         "house/lamp"sv,
                                         "house.example."sv,
                                         "*.example"sv,
                                         "my house"sv,
                                         "k\xc3\xbc"sv,
                                         "["sv,
                                         "]"sv,
                                         "[]"sv,
                                         "-"sv,
                                         "-a.example"sv,
                                         "a-.example"sv,
                                         "a..b"sv,
                                         ".a"sv,
                                         "x:y:z"sv,
                                         "[fd00::7"sv,
                                         "fd00::7]"sv,
                                         "[10.0.0.7]"sv,
                                         "10.0.0"sv,
                                         "10.0.0.700"sv,
                                         "house.7"sv,
                                         std::string_view(too_long[0]),
                                         std::string_view(too_long[1])})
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
      web::called{"House-1.example", "10.0.0.7", "fe80::1", "[fe80::1]", "my_house", "7.house",
                  longest, long_name + longest.substr(2)});
  CHECK_EQ(at.net.told().size(), 1u); // that it serves
}

namespace {
// Both names are gone, and their places used again, before the server starts.
task<void> serve_with_passing_names(scene& on) {
  char place[] = "porch.example";
  std::string made = "house-with-a-long-name-of-its-own";
  task<void> later =
      web::serve<lamp_api>(on.net, on.home, web::called{place, made + ".local"}, on.token->token());
  std::ranges::fill(place, 'x');
  std::ranges::fill(made, 'x');
  return later;
}
task<void> ask_by_passing_names(scene& on) {
  for (const char* host : {"porch.example", "house-with-a-long-name-of-its-own.local"})
    on.got.push_back(co_await answer_to(on.net, get("/porch", host)));
  on.stop();
}
} // namespace

TEST_CASE("web server: the texts of web::called may be gone when it starts") {
  scene at;
  io::cancel_source stop;
  at.token = &stop;
  net::run(at.net, [&](auto&) {
    return when_both(serve_with_passing_names(at), ask_by_passing_names(at));
  });
  REQUIRE(at.got.size() == 2u);
  for (const std::string& answer : at.got)
    CHECK(answer.starts_with("HTTP/1.1 200"));
}

TEST_CASE(
    "web server: an option that owns texts can be copied, and an assignment does not end it") {
  // A copy takes memory, and an assignment that is noexcept would end the program without it.
  const web::called names{"porch.example"};
  const auto copy = names;
  CHECK_EQ(copy.names[0].view(), "porch.example");
  CHECK(!std::is_nothrow_copy_assignable_v<web::called<1>>);
  CHECK(!std::is_nothrow_copy_assignable_v<web::detail::own_text>);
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
std::string put_from(std::string_view origin, std::string_view host = "localhost:8080") {
  return "PUT /porch/on HTTP/1.1\r\nHost: " + std::string(host) +
         "\r\nOrigin: " + std::string(origin) + "\r\n\r\n";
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

TEST_CASE("web server: an address in web::called means that address, however it is written") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        for (const char* origin :
             {"http://[fd00::9]", "http://10.0.0.70", "http://[fd00::7]", "http://[FD00:0::7]:81",
              "https://[fd00::8]", "http://10.0.0.7:3000"})
          on.got.push_back(co_await answer_to(on.net, put_from(origin)));
        on.stop();
      },
      web::called{"fd00::7", "[fd00:0:0::8]", "10.0.0.7"});
  REQUIRE(at.got.size() == 6u);
  for (std::size_t i = 0; i < at.got.size(); ++i)
    CHECK_EQ(at.got[i].substr(0, 12), i < 2 ? "HTTP/1.1 403" : "HTTP/1.1 204");
}

TEST_CASE("web server: one for everybody refuses no name, and changes nothing for other pages") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        const std::string named = co_await answer_to(on.net, get("/porch", "any.example"));
        CHECK(named.starts_with("HTTP/1.1 200"));
        // The page of another website, that of an address beside this one, those of other ports of
        // this one, and one of the visitor's own machine; then pages that came from here, and
        // one that is allowed.
        const std::pair<const char*, const char*> asked[] = {
            {"192.0.2.9:8080", "https://evil.example"},
            {"192.0.2.9:8080", "http://192.0.2.90:8080"},
            {"192.0.2.9:8080", "http://192.0.2.9:3000"},
            {"192.0.2.9:8080", "http://192.0.2.9"},
            {"192.0.2.9:8080", "http://localhost:3000"},
            {"192.0.2.9:8080", "null"},
            {"192.0.2.9:8080", "http://"},
            {"", "http://"},
            {"192.0.2.9:8080", "http://192.0.2.9:8080"},
            {"lamp.example", "https://Lamp.Example"},
            {"[2001:db8::7]:8080", "http://[2001:db8::7]:8080"},
            {"192.0.2.9:8080", "https://app.example:81"}};
        for (const auto& [host, origin] : asked)
          on.got.push_back(co_await answer_to(on.net, put_from(origin, host)));
        // A program that is no browser names no page.
        on.got.push_back(co_await answer_to(
            on.net, "PUT /porch/on HTTP/1.1\r\nHost: 192.0.2.9\r\nContent-Length: 0\r\n\r\n"));
        on.stop();
      },
      web::from_everywhere{}, web::called{"app.example"});
  REQUIRE(at.got.size() == 13u);
  for (std::size_t i = 0; i < at.got.size(); ++i)
    CHECK_EQ(at.got[i].substr(0, 12), i < 8 ? "HTTP/1.1 403" : "HTTP/1.1 204");
  CHECK(has(at.got[0], "web::called"));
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
  // The second row of control characters too, as UTF-8 has them; and no other letter.
  struct in_two_bytes : std::exception {
    const char* what() const noexcept override {
      return "\xc2\x9b"
             "2J \xc2\x80\xc2\x9f k\xc3\xbc"
             "che \xc2\xa0 5 \xc2\xb0";
    }
  };
  CHECK_EQ(
      web::detail::failure_line("GET", "/", &static_cast<const std::exception&>(in_two_bytes()), 0)
          .view(),
      "GET / failed:   2J      k\xc3\xbc"
      "che \xc2\xa0 5 \xc2\xb0");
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
  // A round's first at once, its last when the second is over: 50 in all.
  REQUIRE(at.net.told().size() == 7u);
  for (const std::size_t round : {1u, 3u, 5u}) {
    CHECK_EQ(at.net.told()[round], "GET /broken failed: timed out");
    CHECK_EQ(at.net.told()[round + 1], "GET /broken failed (and 48 more before): timed out");
  }
}

TEST_CASE("web server: the last failure of a second is told when that is over, or at the end") {
  static constexpr std::string_view two = "HEAD /broken HTTP/1.1\r\nHost: localhost\r\n\r\n";
  for (const bool ends_first : {false, true}) {
    scene at;
    time::instant told_at{};
    std::vector<std::string> lines;
    static bool soon;
    soon = ends_first;
    play(
        at,
        [](scene& on) -> task<void> {
          caller one(on.net);
          (void)co_await one.connect();
          (void)co_await one.say(get("/broken") + std::string(two));
          (void)co_await on.sleep(soon ? 100_ms : 1_min);
          on.stop();
        },
        web::tells{[&](std::string_view line) noexcept {
          lines.emplace_back(line);
          told_at = at.net.loop().now();
        }});
    REQUIRE(lines.size() == 3u);
    CHECK_EQ(lines[1], "GET /broken failed: timed out");
    CHECK_EQ(lines[2], "HEAD /broken failed: timed out");
    if (ends_first)
      CHECK(told_at == at.stopped);
    else
      CHECK(at.stopped - told_at > 58_s);
  }
}

namespace {
// A machine whose descriptors are all taken for a while, by the program itself or by others.
struct full_machine : made_up_network {
  static inline io::error why = io::error::no_descriptors; // what its accepts fail with
  bool full = false;
  struct listener_type : made_up_network::listener_type {
    using below = made_up_network::listener_type;
    using operation = decltype(std::declval<below&>().accept(io::cancel_token{}));
    struct refusing {
      const bool* full;
      operation inner;
      bool await_ready() { return *full || inner.await_ready(); }
      template <class Waiter>
      auto await_suspend(Waiter waiter) {
        return inner.await_suspend(waiter);
      }
      auto await_resume() -> decltype(inner.await_resume()) {
        if (*full)
          return std::unexpected(why);
        return inner.await_resume();
      }
    };
    listener_type(below&& taken, const bool& is_full) noexcept
        : below(std::move(taken)), full(&is_full) {}
    refusing accept(io::cancel_token stop = {}) { return {full, below::accept(stop)}; }
    const bool* full;
  };
  listener_type listen(const io::ipv6_endpoint& at) { return {made_up_network::listen(at), full}; }
};
} // namespace

TEST_CASE(
    "web server: after a time without descriptors it accepts again, whoever stays connected") {
  scene_on<full_machine> at;
  play(at, [](scene_on<full_machine>& on) -> task<void> {
    caller stays(on.net), lost(on.net);
    (void)co_await stays.connect();
    (void)co_await stays.say(get("/news"));
    (void)co_await stays.hear(100_ms);
    on.net.full = true;
    (void)co_await lost.connect(); // its accept fails
    (void)co_await on.sleep(1_s);
    on.net.full = false;
    (void)co_await on.sleep(200_ms);
    on.got.push_back(co_await answer_to(on.net, get("/porch")));
    CHECK(!stays.closed);
    on.stop();
  });
  REQUIRE(at.got.size() == 1u);
  CHECK(at.got[0].starts_with("HTTP/1.1 200"));
}

namespace {
// The lines but for the first, which says where the server is.
template <class Network>
std::vector<std::string> later_lines(const Network& net) {
  const std::vector<std::string>& all = net.told();
  return {all.begin() + (all.empty() ? 0 : 1), all.end()};
}
// One that knows the reason, as a system's network does.
struct full_machine_that_knows : full_machine {
  static std::string_view why_full(io::error code, std::span<char> room) noexcept {
    const std::string_view text = code == io::error::no_descriptors ? "it is Sunday" : "no memory";
    std::copy(text.begin(), text.end(), room.begin());
    return {room.data(), text.size()};
  }
};
template <class Network>
task<void> full_for(scene_on<Network>& on, time::duration time) {
  caller lost(on.net);
  on.net.full = true;
  (void)co_await lost.connect();
  (void)co_await on.sleep(time);
  on.net.full = false;
  (void)co_await on.sleep(200_ms);
}
} // namespace

TEST_CASE(
    "web server: that nobody gets in for want of room is told once an hour, with the reason") {
  scene_on<full_machine_that_knows> at;
  full_machine::why = io::error::no_descriptors;
  play(at, [](scene_on<full_machine_that_knows>& on) -> task<void> {
    caller stays(on.net);
    (void)co_await stays.connect();
    (void)co_await stays.say(get("/news"));
    (void)co_await stays.hear(100_ms);
    co_await full_for(on, 30_s); // some 300 accepts
    CHECK_EQ(later_lines(on.net).size(), 1u);
    co_await full_for(on, 1_s); // again within the hour
    CHECK_EQ(later_lines(on.net).size(), 1u);
    full_machine::why = io::error::no_buffer_space; // another reason
    co_await full_for(on, 1_s);
    CHECK_EQ(later_lines(on.net).size(), 2u);
    (void)co_await on.sleep(time::hours(1));
    co_await full_for(on, 1_s);
    on.stop();
  });
  full_machine::why = io::error::no_descriptors;
  const std::vector<std::string> said = later_lines(at.net);
  REQUIRE(said.size() == 3u);
  CHECK_EQ(said[0], "no more connections get in for now, with 1 open: it is Sunday");
  CHECK_EQ(said[1], "no more connections get in for now, with 1 open: no memory");
  CHECK(said[2].starts_with("no more connections get in for now, with "));
}

TEST_CASE("web server: on a network that cannot say why there is no room, nothing is told") {
  scene_on<full_machine> at;
  play(at, [](scene_on<full_machine>& on) -> task<void> {
    co_await full_for(on, 1_s);
    on.stop();
  });
  CHECK(later_lines(at.net).empty());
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

TEST_CASE("web server: a connection is closed after as many requests as the program says") {
  scene at;
  play(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(get("/porch"));
        const std::string first = co_await one.hear();
        CHECK(!has(first, "\r\nConnection: close\r\n"));
        CHECK(!one.closed);
        (void)co_await one.say(get("/porch"));
        const std::string last = co_await one.hear();
        CHECK(last.starts_with("HTTP/1.1 200"));
        CHECK(has(last, "\r\nConnection: close\r\n"));
        CHECK(one.closed);
        on.stop();
      },
      web::limits{.requests_until_close = 2});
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
