// The connections that a web::client keeps, plain and secure ones alike: which request goes over
// which, for how long they stay, and how they go. On a made-up network, whose hours take no time.
#include "world.hpp"
#include <optional>
#include <string>
#include <vector>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/server.hpp>

using namespace fixture;
using namespace vtr::literals;
using net::testing::made_up_network;

namespace {

using made_up_world = basic_world<made_up_network>;
using order = std::vector<int>; // the connection that each request went over

// One request of a program, some time after the last.
struct visit {
  time::duration after = {};
  std::string method = "GET";
  std::string path = "/";
  bool reads = true;           // the body, before the next request
  time::duration lingers = {}; // before it reads that
  std::string body = {};
  std::string name = "server.test";
};

// A client that makes these visits, over https or http.
struct visitor : made_up_world {
  bool secure = false;
  std::vector<visit> visits;
  std::function<void(std::size_t)> before; // each of them, once its time has come
  std::string answers;                     // "200 OK: hello, 200 OK: hello"
  int goodbyes_before_the_end = 0;

  std::string address_of(const visit& one) const {
    return secure ? secure_at(one.path, one.name) : at(one.path, one.name);
  }
  static task<std::string> go(made_up_world& on, made_up_world::test_client& web) {
    auto& self = static_cast<visitor&>(on);
    self.answers.clear();
    for (std::size_t number = 0; number != self.visits.size(); ++number) {
      const visit& one = self.visits[number];
      (void)co_await on.net->loop().sleep_for(one.after);
      if (self.before)
        self.before(number);
      std::string said;
      try {
        auto page = co_await web.request(one.method, self.address_of(one), one.body, on.options);
        said = page.reason();
        if (one.reads) {
          (void)co_await on.net->loop().sleep_for(one.lingers);
          said += ": ";
          said += co_await page.text();
        }
      } catch (const vtr::failure& e) {
        said = told(e);
      }
      self.answers += (number == 0 ? "" : ", ") + said;
    }
    self.goodbyes_before_the_end = on.goodbyes;
    co_return "done";
  }
  order goes(std::vector<visit> these) {
    visits = std::move(these);
    CHECK_EQ(run(go), "done");
    return over;
  }
};

// Runs a case over http and over https.
void both_ways(void (*one)(visitor&)) {
  for (const bool secure : {false, true}) {
    visitor v;
    v.secure = secure;
    one(v);
  }
}
reply with_field(std::string_view field, std::string_view version = "1.1") {
  return {"HTTP/" + std::string(version) + " 200 OK\r\n" + std::string(field) +
          "\r\nContent-Length: 5\r\n\r\nhello"};
}
constexpr std::string_view cut_off = "connection_failure: it hung up before its answer was whole";
constexpr std::string_view maybe_done =
    "connection_failure: there is no answer, and it may have done what was asked, or not: look "
    "there before you send it again";

} // namespace

TEST_CASE("web client kept: for ninety seconds after an answer, and a goodbye then") {
  both_ways([](visitor& v) {
    CHECK(v.goes({{}, {.after = 89_s}, {.after = 89_s}}) == order{1, 1, 1});
    CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello, 200 OK: hello");
    CHECK_EQ(v.goodbyes_before_the_end, 0);
    CHECK_EQ(v.goodbyes, 1); // when the client goes
    CHECK(v.goes({{}, {.after = 90_s}}) == order{1, 2});
    // Nobody has to ask for the old one to go.
    v.before = [&v](std::size_t number) { CHECK_EQ(v.goodbyes, number == 1 ? 1 : 0); };
    CHECK(v.goes({{}, {.after = 91_s}}) == order{1, 2});
  });
}

TEST_CASE("web client kept: for as long as the program says, or not at all") {
  both_ways([](visitor& v) {
    v.keep_for = 5_s;
    CHECK(v.goes({{}, {.after = 4_s}, {.after = 5_s}}) == order{1, 1, 2});
    v.keep_for = 500_ms;
    CHECK(v.goes({{.method = "POST"}, {.after = 499_ms, .method = "POST"}}) == order{1, 1});
    CHECK(v.goes({{.method = "POST"}, {.after = 500_ms, .method = "POST"}}) == order{1, 2});
    v.keep_for = {};
    CHECK(v.goes({{}, {}, {}}) == order{1, 2, 3});
    CHECK_EQ(v.goodbyes_before_the_end, 2);
    v.keep_for = 1_h;
    CHECK(v.goes({{}, {.after = 9_min}}) == order{1, 1});
  });
}

TEST_CASE("web client kept: a connection that is always busy ends after ten minutes") {
  both_ways([](visitor& v) {
    std::vector<visit> each_minute(12, {.after = 1_min});
    CHECK(v.goes(each_minute) == order{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2});
    v.keep_for = 1_h;
    CHECK(v.goes({{}, {.after = 10_min}}) == order{1, 2});
  });
}

TEST_CASE("web client kept: the server says for how long, and is believed when that is less") {
  both_ways([](visitor& v) {
    const auto says = [&](std::string_view field, time::duration after,
                          const char* method = "GET") {
      v.answer = [answer = with_field(field)](const std::string&) { return answer; };
      return v.goes({{}, {.after = after, .method = method}}) == order{1, 1};
    };
    CHECK(says("Keep-Alive: timeout=5", 3900_ms));
    CHECK(!says("Keep-Alive: timeout=5", 4_s));
    CHECK(says("Keep-Alive: timeout=5, max=100", 3900_ms, "POST"));
    CHECK(says("keep-alive: max=100, Timeout=5", 3900_ms));
    CHECK(!says("Keep-Alive: max=100, timeout=5", 4_s));
    CHECK(says("Keep-Alive: timeout=1", 400_ms)); // half of it, and not nothing
    CHECK(!says("Keep-Alive: timeout=1", 500_ms));
    CHECK(!says("Keep-Alive: timeout=0", 0_s));
    CHECK(!says("Keep-Alive: timeout=soon", 0_s));
    CHECK(says("Keep-Alive: timeout=600", 89_s));
    CHECK(!says("Keep-Alive: timeout=600", 90_s));
    CHECK(says("Keep-Alive: timeout=99999999999999999999999", 89_s, "POST"));
    CHECK(says("Keep-Alive: max=5", 89_s)); // it says nothing of the time
    CHECK(says("Keep-Alive: notimeout=1", 89_s));
  });
}

TEST_CASE("web client kept: what is not to be sent twice goes over one that has just answered") {
  both_ways([](visitor& v) {
    for (const char* const method : {"POST", "PUT", "PATCH", "DELETE", "OPTIONS"}) {
      CHECK(v.goes({{}, {.after = 990_ms, .method = method}}) == order{1, 1});
      CHECK(v.goes({{}, {.after = 1100_ms, .method = method}}) == order{1, 2});
    }
    CHECK(v.goes({{}, {.after = 1100_ms, .body = "a GET with a body"}}) == order{1, 2});
    CHECK(v.goes({{}, {.after = 80_s, .method = "HEAD"}}) == order{1, 1});
    // It opens another, and the one that waits is still there for the next GET.
    v.answer = [](const std::string& request) {
      return request.starts_with("POST") ? with_field("Connection: close") : ok("hello");
    };
    CHECK(v.goes({{}, {.after = 5_s, .method = "POST"}, {.after = 5_s}}) == order{1, 2, 1});
  });
}

TEST_CASE("web client kept: an answer that ends the connection, or may, is the last on it") {
  both_ways([](visitor& v) {
    const auto twice = [&](reply first) {
      v.answer = [first](const std::string&) { return first; };
      return v.goes({{}, {}}) == order{1, 1};
    };
    CHECK(twice(with_field("X: y")));
    CHECK(!twice(with_field("Connection: close")));
    CHECK(!twice(with_field("Connection: Close, x")));
    CHECK(!twice(with_field("X: y", "1.0")));
    CHECK(!twice(with_field("Connection: keep-alive", "1.0")));
    CHECK(twice({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n"}));
    CHECK(!twice({ok("hello").bytes + "x"})); // more than the answer, in the same piece
  });
}

TEST_CASE("web client kept: an answer without a body keeps it when nothing came behind its head") {
  both_ways([](visitor& v) {
    const auto twice = [&](const char* method, const std::string& first, std::string later = "") {
      v.answer = [=](const std::string&) { return reply{first, then::listens, later}; };
      return v.goes({{.method = method}, {.after = 100_ms, .method = method}}) == order{1, 1};
    };
    const std::string none = "HTTP/1.1 204 No Content\r\nX: y\r\n\r\n";
    const std::string hint = "HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n";
    CHECK(twice("DELETE", none));
    CHECK(twice("GET", "HTTP/1.1 304 Not Modified\r\nContent-Length: 5\r\n\r\n"));
    CHECK(twice("HEAD", "HTTP/1.1 200 OK\r\nContent-Length: 60\r\n\r\n"));
    CHECK(twice("GET", hint + hint + none));
    CHECK(twice("GET", hint, none));
    for (std::size_t cut = 1; cut != none.size(); ++cut) // it comes in two pieces
      CHECK(twice("GET", none.substr(0, cut), none.substr(cut)));
    for (const char* const behind :
         {"x", "\r\n", "\r\n\r\n", "hello\r\n\r\n", "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"})
      CHECK(!twice("GET", none + behind));
    // What a 204 says of a body may come later.
    CHECK(twice("GET", "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n"));
    CHECK(!twice("GET", "HTTP/1.1 204 No Content\r\nContent-Length: 5\r\n\r\n"));
    CHECK(!twice("GET", "HTTP/1.1 204 No Content\r\nTransfer-Encoding: chunked\r\n\r\n"));
    CHECK(!twice("GET", "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"));
    CHECK(!twice("GET", "HTTP/1.1 101 Switching Protocols\r\nUpgrade: x\r\n\r\n"));
  });
}

TEST_CASE("web client kept: one on which the server hung up or spoke is not used") {
  both_ways([](visitor& v) {
    for (const bool polite : {true, false}) {
      v.polite = polite;
      v.patience = 5_s;
      CHECK(v.goes({{}, {.after = 6_s}, {.after = 3_s}}) == order{1, 2, 2});
      CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello, 200 OK: hello");
    }
    v.patience = time::duration::max();
    v.answer = [&v](const std::string&) {
      reply said = ok("hello");
      if (v.heard.size() == 1)
        said.later = ok("EVIL").bytes;
      return said;
    };
    CHECK(v.goes({{}, {.after = 1_s}}) == order{1, 2});
    CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello");
  });
}

TEST_CASE("web client kept: a GET that meets a dead one is asked once more, and no third time") {
  both_ways([](visitor& v) {
    std::size_t bad = 0; // that many requests from the second on get no word
    v.answer = [&](const std::string&) {
      const std::size_t number = v.heard.size();
      return number > 1 && number <= 1 + bad ? reply{"", then::hangs_up} : ok("hello");
    };
    bad = 1;
    CHECK(v.goes({{}, {}}) == order{1, 1, 2});
    CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello");
    bad = 2;
    CHECK(v.goes({{}, {}}) == order{1, 1, 2});
    CHECK_EQ(v.answers, "200 OK: hello, " + std::string(cut_off));
    // One that began to answer was not dead.
    v.answer = [&v](const std::string&) {
      return v.heard.size() == 2 ? reply{"HTTP/1.1 2", then::hangs_up} : ok("hello");
    };
    CHECK(v.goes({{}, {}}) == order{1, 1});
    CHECK_EQ(v.answers, "200 OK: hello, " + std::string(cut_off));
  });
}

TEST_CASE("web client kept: what is not to be sent twice is not, and the failure says so") {
  both_ways([](visitor& v) {
    v.answer = [&v](const std::string&) {
      return v.heard.size() == 2 ? reply{"", then::hangs_up} : ok("hello");
    };
    for (const visit& one : std::vector<visit>{{.method = "POST", .body = "one euro"},
                                               {.method = "PUT", .body = "x"},
                                               {.method = "DELETE"},
                                               {.body = "a GET with a body"}}) {
      CHECK(v.goes({{}, one}) == order{1, 1});
      CHECK_EQ(v.answers, "200 OK: hello, " + std::string(maybe_done));
      visit later = one;
      later.after = 2_s; // over a connection of its own
      CHECK(v.goes({{}, later}) == order{1, 2});
      CHECK_EQ(v.answers, "200 OK: hello, " + std::string(maybe_done));
    }
    // A piece of an answer, or a head that only says that one will come, tells nothing either.
    for (const char* const piece : {"HTTP/1.1 2", "HTTP/1.1 103 Early Hints\r\n\r\n"}) {
      v.answer = [&v, piece](const std::string&) {
        return v.heard.size() == 2 ? reply{piece, then::hangs_up} : ok("hello");
      };
      CHECK(v.goes({{}, {.method = "POST"}}) == order{1, 1});
      CHECK_EQ(v.answers, "200 OK: hello, " + std::string(maybe_done));
    }
    // An answer does, though its body breaks off.
    v.answer = [](const std::string&) {
      return reply{"HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nhello", then::hangs_up};
    };
    CHECK(v.goes({{.method = "POST"}}) == order{1});
    CHECK_EQ(v.answers, cut_off);
    // Nor is it known when the answer sends the client on, and nobody is there.
    v.answer = [&v](const std::string&) { return moved(303, v.at("/", "broken.example")); };
    if (!v.secure) {
      CHECK(v.goes({{.method = "POST"}}) == order{1});
      CHECK_EQ(v.answers, maybe_done);
    }
    // Before it was sent, it is what it is.
    CHECK(v.goes({{.method = "POST", .name = "broken.example"}}).empty());
    CHECK_EQ(v.answers, "connection_failure: the name servers could not say, or none is set");
  });
}

TEST_CASE("web client kept: the pause begins with the request, not when the program listens") {
  both_ways([](visitor& v) {
    // The body came with the head, and the program reads it five seconds later.
    CHECK(v.goes({{.lingers = 5_s}, {.method = "POST"}}) == order{1, 2});
    CHECK(v.goes({{.lingers = 5_s}, {}}) == order{1, 1});
    CHECK(v.goes({{.lingers = 500_ms}, {.method = "POST"}}) == order{1, 1});
    CHECK(v.goes({{.lingers = 80_s}, {.after = 11_s}}) == order{1, 2});
    v.answer = [](const std::string&) { return with_field("Keep-Alive: timeout=5"); };
    CHECK(v.goes({{.lingers = 3_s}, {.after = 900_ms, .method = "POST"}}) == order{1, 1});
    CHECK(v.goes({{.lingers = 3_s}, {.after = 1100_ms, .method = "POST"}}) == order{1, 2});
    // One whose body comes late is not known from one whose body the program read late.
    v.answer = [](const std::string&) {
      return reply{"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n", then::listens, "hello"};
    };
    v.late = 10_s;
    CHECK(v.goes({{}, {.after = 100_ms, .method = "POST"}}) == order{1, 2});
    CHECK(v.goes({{}, {.after = 79_s}}) == order{1, 1});
    CHECK(v.goes({{}, {.after = 80_s}}) == order{1, 2});
    // The same for an answer that the program left.
    v.answer = [](const std::string&) { return ok("hello"); };
    CHECK(v.goes({{.reads = false}, {.after = 900_ms, .method = "POST"}}) == order{1, 1});
    CHECK(v.goes({{.reads = false}, {.after = 1100_ms, .method = "POST"}}) == order{1, 2});
  });
}

TEST_CASE("web client kept: with one that is dead without a word go all to that server") {
  static constexpr made_up_world::act two_then_two =
      [](made_up_world& on, made_up_world::test_client& web) -> task<std::string> {
    auto& self = static_cast<visitor&>(on);
    const std::string address = self.address_of({});
    {
      auto one = co_await web.get(address);
      auto other = co_await web.get(address);
      (void)co_await one.text();
      (void)co_await other.text();
    }
    std::string out;
    for (int each = 0; each < 2; ++each) {
      auto page = co_await web.get(address);
      out += co_await page.text();
    }
    co_return out;
  };
  both_ways([](visitor& v) {
    v.answer = [&v](const std::string&) {
      return v.heard.size() == 3   ? reply{"", then::hangs_up}
             : v.heard.size() == 4 ? with_field("Connection: close")
                                   : ok("hello");
    };
    CHECK_EQ(v.run(two_then_two), "hellohello");
    CHECK(v.over == order{1, 2, 2, 3, 4});
    v.answer = [](const std::string&) { return ok("hello"); }; // else the other one is used
    CHECK_EQ(v.run(two_then_two), "hellohello");
    CHECK(v.over == order{1, 2, 2, 2});
  });
}

TEST_CASE("web client kept: a short body that the program left is read when it is wanted") {
  both_ways([](visitor& v) {
    const auto left = [&](reply first, time::duration after = {}) {
      v.answer = [&v, first](const std::string&) {
        return v.heard.size() == 1 ? first : ok("hello");
      };
      const bool again = v.goes({{.reads = false}, {.after = after}}) == order{1, 1};
      CHECK_EQ(v.answers, "200 OK, 200 OK: hello");
      return again;
    };
    CHECK(left(ok("hello")));
    CHECK(left(ok("hello"), 80_s));
    CHECK(!left(ok("hello"), 90_s));
    CHECK(left(ok(std::string(16'384, 'x'))));
    CHECK(!left(ok(std::string(16'385, 'x'))));
    CHECK(left({"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n", then::listens, "hello"}));
    CHECK(!left({"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhell"})); // it never comes
    CHECK(!left({ok("hello").bytes + "x"}));
    CHECK(!left(with_field("Connection: close")));
    CHECK(!left(with_field("X: y", "1.0")));
    CHECK(!left({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n"}));
    // What is left when the client goes gets its goodbye too, and so does a long answer.
    for (const std::size_t length : {std::size_t{5}, std::size_t{16'385}}) {
      v.answer = [length](const std::string&) { return ok(std::string(length, 'x')); };
      CHECK(v.goes({{.reads = false}}) == order{1});
      CHECK_EQ(v.goodbyes, 1);
    }
  });
}

TEST_CASE("web client kept: bodies that never end hold the next request up once, not each") {
  both_ways([](visitor& v) {
    v.answer = [&v](const std::string&) {
      return v.heard.size() <= 20 ? reply{"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhell"}
                                  : ok("hello");
    };
    CHECK_EQ(v.run([](made_up_world& on, made_up_world::test_client& web) -> task<std::string> {
      const std::string address = static_cast<visitor&>(on).address_of({});
      {
        std::vector<web::answer> many;
        for (int each = 0; each < 20; ++each)
          many.push_back(co_await web.get(address));
      }
      const auto start = on.net->loop().now();
      auto page = co_await web.get(address);
      CHECK(on.net->loop().now() - start < 200_ms); // 100 ms for all, and a new connection
      const auto text = co_await page.text();
      co_return std::string(text);
    }),
             "hello");
    CHECK_EQ(v.connections, 21);
  });
}

TEST_CASE("web client kept: a server is its scheme, its name in any case, and its port") {
  both_ways([](visitor& v) {
    CHECK(v.goes({{}, {.name = "SERVER.test"}}) == order{1, 1});
    v.exactly = v.theirs.who().chain[0]; // which is good for every name
    if (!v.secure)
      v.exactly = {};
    CHECK(v.goes({{}, {.name = "other.example"}, {}}) == order{1, 2, 1});
    CHECK(v.goes({{}, {.name = "a.wild.test"}}) == order{1, 2});
  });
  made_up_network net;
  net::run(net, [](auto& on) -> task<void> {
    auto door = on.listen({loopback, 0});
    web::detail::kept_connections<made_up_network, false> kept(on, 90_s, {});
    using line_type = decltype(kept)::line_type;
    web::detail::place there;
    there.port = 443;
    there.name = "lab.example";
    auto made = co_await on.connect({loopback, door.local_endpoint().port()});
    constexpr auto never = std::numeric_limits<std::int64_t>::max();
    kept.keep(there, "", {line_type(std::move(*made)), nullptr, kept.now(), kept.now(), never});
    auto other = there;
    other.secure = true;
    CHECK(!kept.take(other, false).has_value());
    other = there;
    other.port = 80;
    CHECK(!kept.take(other, false).has_value());
    CHECK(kept.take(there, false).has_value());
    CHECK(!kept.take(there, false).has_value()); // it was taken
  });
}

TEST_CASE("web client kept: two requests at the same time never share one") {
  both_ways([](visitor& v) {
    CHECK_EQ(v.run([](made_up_world& on, made_up_world::test_client& web) -> task<std::string> {
      const std::string address = static_cast<visitor&>(on).address_of({});
      std::string out;
      for (int round = 0; round < 2; ++round) {
        auto one = co_await web.get(address);
        auto other = co_await web.get(address);
        out += co_await other.text();
        out += co_await one.text();
      }
      co_return out;
    }),
             "hellohellohellohello");
    CHECK(v.over == order{1, 2, 1, 2});
    // Two tasks at once: one waits for the rest of what was left while the other looks.
    CHECK_EQ(v.run([](made_up_world& on, made_up_world::test_client& web) -> task<std::string> {
      const std::string address = static_cast<visitor&>(on).address_of({});
      {
        auto one = co_await web.get(address);
        auto left = co_await web.get(address);
        (void)co_await one.text();
      }
      std::string out;
      const auto one_more = [](auto& from, const std::string& at, std::string& to) -> task<void> {
        auto page = co_await from.get(at);
        to += co_await page.text();
      };
      on.net->loop().spawn(one_more(web, address, out));
      on.net->loop().spawn(one_more(web, address, out));
      co_await one_more(web, address, out);
      while (out.size() < 15)
        (void)co_await on.net->loop().sleep_for(1_ms);
      co_return out;
    }),
             "hellohellohello");
    CHECK_EQ(v.connections, 3);
  });
}

TEST_CASE("web client: an answer that outlives its client ends the program, and says why") {
  const auto [stuck, text] = vtr::testing::panics_with([] {
    made_up_network net;
    web::testing::server lab(net, "http://lab.example");
    lab.answer("/", "hello");
    net::run(net, [](auto& on) -> task<void> {
      std::optional<web::answer> page;
      {
        web::client web(on);
        page = co_await web.get("http://lab.example/");
      }
      (void)co_await page->text();
    });
  });
  CHECK(stuck);
  CHECK(text.contains("a web::answer outlives its web::client"));
}

TEST_CASE("web client kept: a redirect to the same server goes over it, one to another does not") {
  both_ways([](visitor& v) {
    v.exactly =
        v.secure ? tls::exact_certificate(v.theirs.who().chain[0]) : tls::exact_certificate();
    std::string to = "server.test";
    v.answer = [&](const std::string& request) {
      return request.contains(" /old ") ? moved(302, v.address_of({.path = "/new", .name = to}))
                                        : ok("hello");
    };
    CHECK(v.goes({{.path = "/old"}}) == order{1, 1});
    to = "other.example";
    CHECK(v.goes({{.path = "/old"}}) == order{1, 2});
    CHECK_EQ(v.answers, "200 OK: hello");
  });
}

TEST_CASE("web client kept: nothing of a request stays for the next one") {
  both_ways([](visitor& v) {
    static constexpr http::field secrets[] = {{"Authorization", "Bearer s3cret"},
                                              {"Cookie", "id=7"}};
    v.options.extra = std::span<const http::field>(secrets);
    v.before = [&v](std::size_t number) {
      if (number == 1)
        v.options.extra = web::fields();
    };
    CHECK(v.goes({{.method = "POST", .body = "one"}, {}}) == order{1, 1});
    REQUIRE(v.heard.size() == 2);
    CHECK(v.heard[0].contains("s3cret") && v.heard[0].contains("id=7"));
    CHECK_EQ(v.heard[1], "GET / HTTP/1.1\r\nHost: server.test:" +
                             std::to_string(v.secure ? v.secure_port : v.port) + "\r\n\r\n");
  });
}

TEST_CASE("web client kept: a machine that slept, or whose clock was set, asks anew") {
  both_ways([](visitor& v) {
    v.standing_time = false;
    v.before = [&v](std::size_t number) {
      if (number == 1)
        v.net->has_slept(2_min);
    };
    CHECK(v.goes({{}, {}}) == order{1, 2});
    v.before = [&v](std::size_t number) {
      if (number == 1)
        v.net->has_slept(30_s);
    };
    CHECK(v.goes({{}, {}}) == order{1, 1});
    CHECK(v.goes({{}, {.method = "POST"}}) == order{1, 2}); // it was no moment
    v.keep_for = 1_h;
    v.before = [&v](std::size_t) { v.net->has_slept(4_min); }; // each time, and ten in all
    CHECK(v.goes({{}, {}, {}, {}}) == order{1, 1, 1, 2});
    v.before = [&v](std::size_t number) { // a sleep before the last request is not its server's
      if (number == 1)
        v.net->has_slept(5_min);
    };
    CHECK(v.goes({{}, {}, {.after = 900_ms, .method = "POST"}}) == order{1, 1, 1});
    v.keep_for = 90_s;
    v.standing_time = true;
    std::int64_t moves = 0;
    v.before = [&](std::size_t number) {
      if (number == 1)
        v.theirs.clock.ms =
            static_cast<std::uint64_t>(static_cast<std::int64_t>(v.theirs.clock.ms) + moves);
    };
    moves = -1'000;
    CHECK(v.goes({{}, {}}) == order{1, 1});
    moves = -1'001;
    CHECK(v.goes({{}, {}}) == order{1, 2});
    moves = 91'000;
    CHECK(v.goes({{}, {}}) == order{1, 2});
  });
}

TEST_CASE("web client kept: a certificate that ends meanwhile is looked at again") {
  visitor v;
  v.secure = true;
  const auto theirs = x509::parse(v.theirs.who().chain[0]);
  REQUIRE(theirs.has_value());
  const auto last_ms = static_cast<std::uint64_t>(theirs->not_after) * 1000 + 999;
  std::uint64_t later = 0;
  v.before = [&](std::size_t number) { v.theirs.clock.ms = number == 0 ? last_ms - 5'000 : later; };
  later = last_ms;
  CHECK(v.goes({{}, {}}) == order{1, 1});
  later = last_ms + 1;
  CHECK(v.goes({{}, {}}) == order{1});
  CHECK_EQ(v.answers, "200 OK: hello, authentication_failure: its certificate has expired");
}

TEST_CASE("web client kept: a server that changes its key loses no connection by it") {
  visitor v;
  v.secure = true;
  v.answer = [](const std::string&) {
    reply said = ok("hello");
    said.new_key = true;
    return said;
  };
  CHECK(v.goes({{}, {.after = 5_s}, {.after = 5_s}, {.method = "POST"}}) == order{1, 1, 1, 1});
  CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello, 200 OK: hello, 200 OK: hello");
  for (const bool polite : {true, false}) { // and what comes behind that is seen
    v.polite = polite;
    v.patience = 5_s;
    CHECK(v.goes({{}, {.after = 6_s}}) == order{1, 2});
    CHECK(v.goes({{.method = "POST"}, {.method = "POST"}}) == order{1, 1});
  }
  v.patience = time::duration::max();
  // Also what comes behind that, though it is more than one read of the connection takes.
  for (const std::size_t more : {4, 16'000, 40'000}) {
    v.answer = [more](const std::string&) {
      reply said = ok("hello");
      said.new_key = true;
      said.later = ok(std::string(more, 'x')).bytes;
      return said;
    };
    CHECK(v.goes({{}, {.after = 1_s}}) == order{1, 2});
    CHECK_EQ(v.answers, "200 OK: hello, 200 OK: hello");
  }
}

TEST_CASE("web client kept: after a request that ran out of time all to that server go") {
  both_ways([](visitor& v) {
    v.answer = [&v](const std::string&) {
      return v.heard.size() == 3 ? reply{"", then::sleeps} : ok("hello");
    };
    v.options.within = 1_s;
    const std::string end = v.run([](made_up_world& on, auto& web) -> task<std::string> {
      auto& self = static_cast<visitor&>(on);
      const std::string address = self.address_of({});
      {
        auto one = co_await web.get(address);
        auto other = co_await web.get(address);
        (void)co_await one.text();
        (void)co_await other.text();
      }
      std::string said;
      try {
        (void)co_await web.get(address, on.options);
      } catch (const vtr::failure& e) {
        said = told(e);
      }
      auto page = co_await web.get(address);
      const auto text = co_await page.text();
      co_return said + ", " + std::string(text);
    });
    CHECK_EQ(end, "connection_failure: it took too long, hello");
    CHECK(v.over == order{1, 2, 2, 3}); // not over the first one, on the same way
  });
}

namespace {

// Has no socket for some of its lookups. A connection takes two, one for each kind of address.
struct poor_names : made_up_names {
  static inline int refuses = 0;
  using made_up_names::made_up_names;
  task<dns::result> resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
    auto found = co_await made_up_names::resolve(host, type, stop);
    if (refuses != 0) {
      --refuses;
      found.code = dns::status::no_resources;
    }
    co_return found;
  }
};

} // namespace

TEST_CASE("web client kept: the kept ones go when there is no socket for another") {
  using poor_world = basic_world<made_up_network, poor_names>;
  poor_world poor;
  const auto asks_two_servers = [&poor](int refused) {
    poor.method = std::to_string(refused);
    return poor.run([](poor_world& on, auto& web) -> task<std::string> {
      std::string out;
      for (const std::string& to : {on.at("/"), on.secure_at("/"), on.at("/", "other.example")}) {
        if (to.contains("other"))
          poor_names::refuses = 2 * std::stoi(on.method);
        try {
          auto page = co_await web.get(to);
          out += co_await page.text();
        } catch (const vtr::failure& e) {
          out += ", " + told(e);
        }
      }
      out += ", " + std::to_string(on.goodbyes);
      co_return out;
    });
  };
  CHECK_EQ(asks_two_servers(0), "hellohellohello, 0");
  CHECK_EQ(asks_two_servers(1), "hellohellohello, 2");
  CHECK_EQ(asks_two_servers(2),
           "hellohello, out_of_space: there is no memory or socket left for a request, 2");
}

TEST_CASE("web client kept: a program ends at once, and its client may stay for the next") {
  for (const char* const origin : {"http://lab.example", "https://lab.example"}) {
    made_up_network net;
    web::testing::server lab(net, origin);
    lab.answer("/", "hello");
    std::optional<decltype(web::client(net))> web(net);
    const std::string address = std::string(origin) + "/";
    const auto ask = [&] {
      return net::run(net, [&](auto&) {
        return [](auto& on, std::string_view to) -> task<bool> {
          auto page = co_await on.get(to);
          co_return co_await page.text() == "hello";
        }(*web, address);
      });
    };
    const auto start = net.loop().now();
    CHECK(ask());
    CHECK(net.loop().now() - start < 1_s);
    CHECK(ask());
    CHECK(net.loop().now() - start < 1_s);
    web.reset(); // no program runs now, and the network goes next
  }
}
