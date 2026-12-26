// web::client and redirects: which it follows, with what method and fields, and what stays
// behind when they lead to another origin.
#include "world.hpp"
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {

// A server whose /from leads `to`, and that answers anything else with what it was asked.
void leads(world& w, int status, std::string to) {
  w.answer = [status, to](const std::string& request) {
    if (first_line(request).contains(" /from "))
      return moved(status, to);
    return ok(first_line(request));
  };
}

const http::field secrets[] = {
    {"Authorization", "Bearer 1234"}, {"Cookie", "id=1234"},    {"X-Api-Key", "1234"},
    {"Proxy-Authorization", "1234"},  {"Accept", "text/plain"}, {"Content-Type", "text/csv"}};

} // namespace

TEST_CASE("web client: which redirects are followed, and with which method") {
  world w;
  const auto goes = [&](int status, std::string method, std::string body = {}) {
    leads(w, status, "/to");
    w.method = std::move(method);
    w.body = std::move(body);
    return w.ask_for("/from");
  };
  for (const int status : {301, 302, 303, 307, 308})
    CHECK_EQ(goes(status, "GET"), "200 OK: GET /to HTTP/1.1");
  for (const int status : {301, 302, 303}) {
    CHECK_EQ(goes(status, "POST", "21.5"), "200 OK: GET /to HTTP/1.1");
    REQUIRE(w.heard.size() == 2);
    CHECK(!w.heard[1].contains("21.5"));
    CHECK(!w.heard[1].contains("Content-Length"));
  }
  for (const int status : {307, 308}) {
    CHECK_EQ(goes(status, "POST", "21.5"), "200 OK: POST /to HTTP/1.1");
    REQUIRE(w.heard.size() == 2);
    CHECK(w.heard[1].ends_with("\r\n\r\n21.5"));
  }
  CHECK_EQ(goes(302, "PUT", "21.5"), "200 OK: PUT /to HTTP/1.1");
  CHECK_EQ(goes(303, "PUT", "21.5"), "200 OK: GET /to HTTP/1.1");
  for (const int status : {300, 304, 305, 306, 309, 200, 404})
    CHECK(goes(status, "GET").starts_with(std::to_string(status) + " Moved: "));
  // One that does not say where to is an answer.
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 302 Found\r\nContent-Length: 2\r\n\r\nhm"};
  };
  CHECK_EQ(w.ask_for("/from"), "302 Found: hm");
}

TEST_CASE("web client: HEAD stays HEAD through a redirect") {
  world w;
  w.method = "HEAD";
  w.answer = [](const std::string& request) {
    if (first_line(request).contains(" /from "))
      return reply{"HTTP/1.1 303 See Other\r\nLocation: /to\r\n\r\n"};
    return reply{"HTTP/1.1 200 OK\r\nContent-Length: 700\r\n\r\n"};
  };
  CHECK_EQ(w.ask_for("/from"), "200 OK: ");
  REQUIRE(w.heard.size() == 2);
  CHECK_EQ(first_line(w.heard[1]), "HEAD /to HTTP/1.1");
}

TEST_CASE("web client: ten redirects are followed, and an eleventh is not") {
  world w;
  int last = 10;
  w.answer = [&](const std::string& request) {
    const std::string line = first_line(request);
    const int at = std::atoi(line.c_str() + line.find('/') + 1);
    return at == last ? ok("here") : moved(302, "/" + std::to_string(at + 1));
  };
  CHECK_EQ(w.ask_for("/0"), "200 OK: here");
  CHECK_EQ(w.heard.size(), std::size_t{11});
  CHECK_EQ(w.connections, 1); // what a redirect says is read, and its connection used again
  last = 11;
  CHECK_EQ(w.ask_for("/0"), "protocol_failure: it was one redirect after another, more than ten");
  CHECK_EQ(w.heard.size(), std::size_t{11});
}

TEST_CASE("web client: the answer and the client say where a redirect led") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    leads(on, 301, on.at("/to#part", "other.example"));
    auto page = co_await web.get(on.at("/from"));
    CHECK_EQ(page.address(), on.at("/to#part", "other.example"));
    CHECK_EQ(web.host(), "other.example");
    co_return std::string(page.reason());
  }),
           "200 OK");
  REQUIRE(w.heard.size() == 2);
  CHECK(w.heard[1].contains("\r\nHost: other.example:" + std::to_string(w.port) + "\r\n"));
  leads(w, 301, "http://nowhere.example/");
  CHECK_EQ(w.ask_for("/from"), "connection_failure: there is no such name");
  CHECK_EQ(w.host, "nowhere.example");
}

TEST_CASE("web client: to the same origin everything goes along") {
  world w;
  w.options.extra = std::span<const http::field>(secrets);
  leads(w, 307, "/to");
  CHECK_EQ(w.ask_for("/from"), "200 OK: GET /to HTTP/1.1");
  REQUIRE(w.heard.size() == 2);
  for (const http::field& each : secrets)
    CHECK(w.heard[1].contains(std::string(each.name) + ": "));
}

TEST_CASE("web client: a password, a cookie or a key does not go to another origin") {
  // Another host, another port and another scheme are each another origin.
  constexpr world::act to_host = [](world& on, test_client& web) -> task<std::string> {
    leads(on, 307, on.at("/to", "other.example"));
    on.address = "/from";
    return world::ask(on, web);
  };
  constexpr world::act to_https = [](world& on, test_client& web) -> task<std::string> {
    leads(on, 307, on.secure_at("/to"));
    on.address = on.at("/from", "server.test");
    return world::ask(on, web);
  };
  constexpr world::act to_other_https = [](world& on, test_client& web) -> task<std::string> {
    leads(on, 307, on.secure_at("/to", "a.wild.test"));
    on.address = on.secure_at("/from");
    return world::ask(on, web);
  };
  world w;
  w.options.extra = std::span<const http::field>(secrets);
  for (const world::act each : {to_host, to_https, to_other_https}) {
    CHECK_EQ(w.run(each), "200 OK: GET /to HTTP/1.1");
    REQUIRE(w.heard.size() == 2);
    CHECK(w.heard[0].contains("1234"));
    CHECK(!w.heard[1].contains("1234"));
    CHECK(!w.heard[1].contains("Authorization"));
    CHECK(w.heard[1].contains("\r\nAccept: text/plain\r\n")); // no secret
    CHECK(w.heard[1].contains("\r\nContent-Type: text/csv\r\n"));
  }
}

TEST_CASE("web client: what stayed behind does not come back with the origin") {
  world w;
  w.options.extra = std::span<const http::field>(secrets);
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.answer = [&on](const std::string& request) {
      const std::string line = first_line(request);
      if (line.contains(" /from "))
        return moved(302, on.at("/away", "other.example"));
      if (line.contains(" /away "))
        return moved(302, "/further"); // the same origin as before this step, not the first
      if (line.contains(" /further "))
        return moved(302, on.at("/home"));
      return ok("home");
    };
    on.address = "/from";
    return world::ask(on, web);
  }),
           "200 OK: home");
  REQUIRE(w.heard.size() == 4);
  CHECK(w.heard[0].contains("1234"));
  for (std::size_t each = 1; each < 4; ++each)
    CHECK(!w.heard[each].contains("1234"));
}

TEST_CASE("web client: a password in a Location is not sent, nor one in the first address") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    const std::string port = std::to_string(on.port);
    leads(on, 302, "http://a:b1234@lab.example:" + port + "/to");
    auto page = co_await web.get("http://me:p1234@lab.example:" + port + "/from");
    co_return std::string(page.reason());
  }),
           "200 OK");
  REQUIRE(w.heard.size() == 2);
  for (const std::string& each : w.heard)
    CHECK(!each.contains("1234@") && !each.contains("Authorization"));
}

TEST_CASE("web client: a body's fields go when the body does") {
  world w;
  w.options.extra = std::span<const http::field>(secrets);
  leads(w, 303, "/to");
  w.method = "POST";
  w.body = "21.5";
  CHECK_EQ(w.ask_for("/from"), "200 OK: GET /to HTTP/1.1");
  REQUIRE(w.heard.size() == 2);
  CHECK(w.heard[0].contains("Content-Type: text/csv"));
  CHECK(!w.heard[1].contains("Content-Type"));
  CHECK(w.heard[1].contains("Authorization: Bearer 1234"));
}

TEST_CASE("web client: never from https to http, and to nothing else") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    leads(on, 302, on.at("/to", "server.test"));
    on.address = on.secure_at("/from");
    return world::ask(on, web);
  }),
           "protocol_failure: it redirects from https to http, which is not followed");
  CHECK_EQ(w.heard.size(), std::size_t{1});
  // It is the server's fault, and the client still says which one.
  for (const std::string& to :
       {std::string("file:///etc/passwd"), std::string("javascript:alert(1)"),
        std::string("http://"), std::string("http://a b/"), std::string("http://%6cab.example/"),
        std::string("https://a_b.example/"), "/" + std::string(9'000, 'x')}) {
    leads(w, 302, to);
    CHECK_EQ(w.ask_for("/from"), "protocol_failure: it redirects to what is not a web address, or "
                                 "to one that is too long");
    CHECK_EQ(w.heard.size(), std::size_t{1});
    CHECK_EQ(w.host, "lab.example");
  }
}

TEST_CASE("web client: a redirect whose words never end is followed anyhow") {
  world w;
  w.answer = [](const std::string& request) {
    if (!first_line(request).contains(" /from "))
      return ok("here");
    return reply{"HTTP/1.1 302 Found\r\nLocation: /to\r\nContent-Length: 900000\r\n\r\nmoved",
                 then::sleeps};
  };
  w.options.within = time::seconds(5);
  CHECK_EQ(w.ask_for("/from"), "200 OK: here");
  CHECK_EQ(w.connections, 2);
}
