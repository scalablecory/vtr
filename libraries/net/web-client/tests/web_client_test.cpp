// web::client and web::answer: what a request says, what an answer gives, what a server can do
// wrong, connections that are kept, and that a call can be stopped at each step.
#include "world.hpp"
#include <chrono>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {

double seconds_of(const std::function<void()>& call) {
  const auto start = std::chrono::steady_clock::now();
  call();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::string text_of(std::span<const std::byte> bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// The body in the pieces that came, joined.
task<std::string> in_pieces(web::answer& page) {
  std::string all;
  while (const auto piece = co_await page.read()) {
    CHECK(!piece->empty());
    CHECK(!page.finished());
    all += text_of(*piece);
  }
  CHECK(page.finished());
  const auto after = co_await page.read(); // the end stays the end
  CHECK(!after);
  co_return all;
}

} // namespace

TEST_CASE("web client: a page, its reason, its fields and its address") {
  world w;
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 Fine\r\nContent-Type: text/plain\r\nSet-Cookie: a=1\r\n"
                 "Set-Cookie: b=2\r\nX-Empty:\r\nContent-Length: 5\r\n\r\nhello"};
  };
  const std::string end = w.run([](world& on, test_client& web) -> task<std::string> {
    const std::string to = on.at("/data?day=3");
    auto page = co_await web.get(to);
    CHECK_EQ(page.status(), 200);
    CHECK(page.ok());
    CHECK_EQ(page.reason(), "200 Fine");
    CHECK_EQ(page.field("content-type").value_or("none"), "text/plain");
    CHECK_EQ(page.field("Set-Cookie").value_or("none"), "a=1");
    CHECK(page.field("X-Empty").has_value());
    CHECK(!page.field("X-Other").has_value());
    CHECK_EQ(page.fields().size(), std::size_t{5});
    CHECK_EQ(page.address(), to);
    CHECK(!page.finished());
    const auto text = co_await page.text();
    CHECK(page.finished());
    const auto again = co_await page.text();
    CHECK(again.data() == text.data());
    co_return std::string(text);
  });
  CHECK_EQ(end, "hello");
  REQUIRE(w.heard.size() == 1);
  CHECK_EQ(w.heard[0],
           "GET /data?day=3 HTTP/1.1\r\nHost: lab.example:" + std::to_string(w.port) + "\r\n\r\n");
  CHECK_EQ(w.host, "lab.example");
}

TEST_CASE("web client: a no of the server is an answer") {
  world w;
  int status = 0;
  std::string phrase;
  w.answer = [&](const std::string&) {
    return reply{"HTTP/1.1 " + std::to_string(status) + " " + phrase +
                 "\r\nContent-Length: 2\r\n\r\nno"};
  };
  const auto says = [&](int number, std::string words) {
    status = number;
    phrase = std::move(words);
    return w.ask_for("/");
  };
  CHECK_EQ(says(404, "Not Found"), "404 Not Found: no");
  CHECK_EQ(says(500, "Broken"), "500 Broken: no");
  CHECK_EQ(says(503, ""), "503 Service Unavailable: no"); // no words of its own
  CHECK_EQ(says(299, ""), "299: no");                     // and none that is known
  CHECK_EQ(says(400, "a\tb\xc3\xa9"), "400 a?b??: no");   // nothing that moves a cursor
  const auto is_ok = [&](int number) {
    status = number;
    return w.run([](world& on, test_client& web) -> task<std::string> {
      auto page = co_await web.get(on.at("/"));
      co_return page.ok() ? "ok" : "no";
    });
  };
  CHECK_EQ(is_ok(200), "ok");
  CHECK_EQ(is_ok(299), "ok");
  CHECK_EQ(is_ok(300), "no");
}

TEST_CASE("web client: a name, a password and a fragment in the address are not sent") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    const std::string port = std::to_string(on.port);
    auto page = co_await web.get("http://lena:s3cret@lab.example:" + port + "?a=1#part");
    co_return std::string(page.reason());
  }),
           "200 OK");
  REQUIRE(w.heard.size() == 1);
  CHECK_EQ(w.heard[0],
           "GET /?a=1 HTTP/1.1\r\nHost: lab.example:" + std::to_string(w.port) + "\r\n\r\n");
  // An address of IPv6 has brackets in the field, and none where it is looked up.
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get("HTTP://[::1]:" + std::to_string(on.port));
    co_return std::string(page.reason());
  }),
           "200 OK");
  REQUIRE(w.heard.size() == 1);
  CHECK_EQ(w.heard[0], "GET / HTTP/1.1\r\nHost: [::1]:" + std::to_string(w.port) + "\r\n\r\n");
  CHECK_EQ(w.host, "::1");
}

TEST_CASE("web client: a body goes out whole, with what describes it") {
  world w;
  w.answer = [](const std::string& request) {
    return ok(std::to_string(request.size() - request.find("\r\n\r\n") - 4));
  };
  const std::string host = "Host: lab.example:";
  const std::string end = w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.post(
        on.at("/fridges/3"), "21.5",
        {.within = time::seconds(5), .extra = {{"Content-Type", "text/plain"}, {"X-Key", "k"}}});
    co_return std::string(co_await page.text());
  });
  CHECK_EQ(end, "4");
  REQUIRE(w.heard.size() == 1);
  CHECK_EQ(w.heard[0], "POST /fridges/3 HTTP/1.1\r\n" + host + std::to_string(w.port) +
                           "\r\nContent-Type: text/plain\r\nX-Key: k\r\nContent-Length: 4\r\n\r\n"
                           "21.5");

  w.method = "POST"; // an empty one is said to be empty
  CHECK_EQ(w.ask_for("/"), "200 OK: 0");
  CHECK(w.heard[0].contains("\r\nContent-Length: 0\r\n"));
  w.method = "DELETE"; // and where nobody expects one nothing is said
  CHECK_EQ(w.ask_for("/"), "200 OK: 0");
  CHECK(!w.heard[0].contains("Content-Length"));

  w.method = "PUT"; // more than the buffers hold
  w.body.assign(100'000, 'x');
  w.body.back() = 'y';
  CHECK_EQ(w.ask_for("/"), "200 OK: 100000");
  CHECK(w.heard[0].ends_with("xxy"));
}

TEST_CASE("web client: a field that would be another line, or is the client's, is not sent") {
  world w;
  constexpr std::string_view refused =
      "invalid_argument: a field of the request has a name or a value that cannot be sent, or is "
      "the client's own to write";
  const http::field bad[] = {{"X-A", "b\r\nX-Admin: yes"},
                             {"X-A", "b\nX-Admin: yes"},
                             {"X-A", std::string_view("a\0b", 3)},
                             {"X-A: b\r\nX-Admin", "yes"},
                             {"X A", "b"},
                             {"", "b"},
                             {"host", "lab.example"},
                             {"Content-Length", "3"},
                             {"Transfer-Encoding", "chunked"},
                             {"Connection", "close"},
                             {"X-A", "a\x01"},
                             {"X-A", "a\x7f"},
                             {"X-A", "\x1b[2J"},
                             {"te", "trailers"},
                             {"Upgrade", "websocket"},
                             {"Expect", "100-continue"},
                             {"Trailer", "X-A"},
                             {"Keep-Alive", "timeout=5"},
                             {"Proxy-Connection", "keep-alive"}};
  for (const http::field& each : bad) {
    w.options.extra = std::span<const http::field>(&each, 1);
    CHECK_EQ(w.ask_for("/"), refused);
    CHECK_EQ(w.connections, 0);
  }
}

TEST_CASE("web client: a field's value may hold tabs, spaces and more than ASCII") {
  world w;
  const http::field fine{"X-A", "a\tb \xc3\xa9"};
  w.options.extra = std::span<const http::field>(&fine, 1);
  CHECK_EQ(w.ask_for("/"), "200 OK: hello");
  CHECK(w.heard[0].contains("X-A: a\tb \xc3\xa9\r\n"));
}

TEST_CASE("web client: what is no web address or method is refused before anything is sent") {
  world w;
  constexpr std::string_view refused =
      "invalid_argument: that is not a web address: it begins with http:// or https:// and a "
      "host, and has no spaces";
  for (const std::string_view address :
       {"", "lab.example", "www.lab.example/a", "ftp://lab.example/", "file:///etc/passwd",
        "http:///a", "http://", "http://lab.example:0/", "http://lab.example:99999/",
        "http://lab.example/a b", "http://lab.example/\r\nX-Admin: yes", "javascript:alert(1)",
        "http://%6cab.example/", "http://[fe80::1%25eth0]/", "https://a_b.example/"}) {
    CHECK_EQ(w.ask_for(address), refused);
    CHECK_EQ(w.host, "");
    CHECK(w.asked.empty());
  }
  for (const std::string_view method : {"", "GET /x HTTP/1.1\r\nX:", "G T", "CONNECT", "TRACE"}) {
    w.method = method;
    CHECK_EQ(w.ask_for("/"), "invalid_argument: that is not a method that this client can send");
    CHECK_EQ(w.connections, 0);
  }
  w.method = "GET";
  constexpr std::string_view large =
      "invalid_argument: the address and the fields of the request are over 8 KiB";
  CHECK_EQ(w.ask_for("/" + std::string(8200, 'a')), large);
  CHECK_EQ(w.connections, 0);
  CHECK_EQ(w.ask_for("/" + std::string(7900, 'a')), "200 OK: hello");
  const std::string value(8200, 'b');
  const http::field much{"X-A", value};
  w.options.extra = std::span<const http::field>(&much, 1);
  CHECK_EQ(w.ask_for("/"), large);
}

TEST_CASE("web client: a body in pieces, whichever way it is framed") {
  const std::string film(100'000, 'f');
  std::string chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (int each = 0; each < 100; ++each)
    chunked += "3e8\r\n" + film.substr(0, 1000) + "\r\n";
  chunked += "0\r\nX-Sum: 1\r\n\r\n";
  world w;
  const auto read = [&](reply said) {
    w.answer = [said](const std::string&) { return said; };
    return w.run([](world& on, test_client& web) -> task<std::string> {
      auto page = co_await web.get(on.at("/film"));
      co_return co_await in_pieces(page);
    });
  };
  CHECK(read(ok(film)) == film);
  CHECK(read({chunked}) == film);
  CHECK(read({"HTTP/1.0 200 OK\r\n\r\n" + film, then::hangs_up}) == film);
  // None at all, in each way to say it.
  CHECK_EQ(read(ok("")), "");
  CHECK_EQ(read({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"}), "");
  CHECK_EQ(read({"HTTP/1.1 200 OK\r\n\r\n", then::hangs_up}), "");
}

TEST_CASE("web client: an answer that has no body ends with its head") {
  world w;
  std::string head;
  w.answer = [&](const std::string&) { return reply{head}; };
  w.options.within = time::seconds(5);
  head = "HTTP/1.1 204 No Content\r\n\r\n";
  CHECK_EQ(w.ask_for("/"), "204 No Content: ");
  head = "HTTP/1.1 304 Not Modified\r\nContent-Length: 700\r\n\r\n";
  CHECK_EQ(w.ask_for("/"), "304 Not Modified: ");
  head = "HTTP/1.1 103 Early Hints\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi";
  CHECK_EQ(w.ask_for("/"), "200 OK: hi");
  w.method = "HEAD";
  head = "HTTP/1.1 200 OK\r\nContent-Length: 700\r\n\r\n";
  CHECK_EQ(w.ask_for("/"), "200 OK: ");
}

TEST_CASE("web client: text takes no more than it was allowed") {
  constexpr std::string_view over =
      "out_of_space: its answer is longer than the program takes, limit kept";
  static std::string kept_going;
  const auto read = [&](world& w) {
    return w.run([](world& on, test_client& web) -> task<std::string> {
      auto page = co_await web.get(on.at("/"));
      std::string first;
      try {
        (void)co_await page.text(9);
        co_return "all of it";
      } catch (const vtr::failure& e) {
        first = told(e);
      }
      try {
        const auto text = co_await page.text(10);
        kept_going = text;
      } catch (const vtr::failure& e) {
        kept_going = told(e);
      }
      co_return first + ", limit kept";
    });
  };
  world w;
  w.answer = [](const std::string&) { return ok("0123456789"); };
  CHECK_EQ(read(w), over);
  CHECK_EQ(kept_going, "0123456789"); // its length was known, so nothing was read yet
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                 "5\r\n01234\r\n5\r\n56789\r\n0\r\n\r\n"};
  };
  CHECK_EQ(read(w), over);
  CHECK_EQ(kept_going, "out_of_space: its answer is longer than the program takes");
  // Without a limit of the program's there is one.
  w.answer = [](const std::string&) { return ok(std::string(web::answer::usual_limit, 'x')); };
  CHECK(w.ask_for("/") == "200 OK: " + std::string(web::answer::usual_limit, 'x'));
  w.answer = [](const std::string&) { return ok(std::string(web::answer::usual_limit + 1, 'x')); };
  CHECK_EQ(w.ask_for("/"), "out_of_space: its answer is longer than the program takes");
}

TEST_CASE("web client: a body in many pieces takes no more than it was allowed either") {
  world w;
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\n\r\n" + std::string(100'000, 'x'), then::hangs_up};
  };
  // Each piece is shorter than the limit, as the client's buffer is.
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get(on.at("/"));
    const auto text = co_await page.text(99'999);
    co_return std::to_string(text.size());
  }),
           "out_of_space: its answer is longer than the program takes");
}

TEST_CASE("web client: a stop between two pieces loses nothing") {
  world w;
  w.answer = [](const std::string&) { return ok("0123456789"); };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get(on.at("/"));
    io::cancel_source stop;
    stop.request_cancel();
    const auto none = co_await page.text(100, stop.token());
    CHECK(!none);
    CHECK(!page.finished());
    co_return std::string(co_await page.text()); // it is asked again, without the stop
  }),
           "0123456789");
}

TEST_CASE("web client: a text grows by a long piece after a short one") {
  web::detail::kept_text text;
  std::string all;
  for (const std::size_t size :
       {std::size_t{10}, std::size_t{1000}, std::size_t{0}, std::size_t{100'000},
        std::size_t{1} << 20, // whole pages, behind whose end AddressSanitizer looks
        std::size_t{7}}) {
    const std::string more(size, static_cast<char>('a' + all.size() % 26));
    CHECK(text.add(more));
    all += more;
    CHECK(text.view() == all);
  }
}

TEST_CASE("web client: text gives what reading in pieces has left") {
  world w;
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                 "5\r\n01234\r\n5\r\n56789\r\n0\r\n\r\n"};
  };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get(on.at("/"));
    const auto piece = co_await page.read();
    std::string all = text_of(*piece) + "|";
    all += co_await page.text();
    std::erase(all, '|');
    co_return all;
  }),
           "0123456789");
}

TEST_CASE("web client: each thing that can go wrong has a text of its own") {
  world w;
  w.options.within = time::seconds(5);
  CHECK_EQ(w.ask_for("http://nowhere.example/"), "connection_failure: there is no such name");
  CHECK_EQ(w.host, "nowhere.example");
  CHECK_EQ(w.ask_for("http://silent.example/"), "connection_failure: no name server answered");
  CHECK_EQ(w.ask_for("http://broken.example/"),
           "connection_failure: the name servers could not say, or none is set");
  CHECK_EQ(w.ask_for("http://lab.example:1/"), "connection_failure: nobody answers there");
  CHECK_EQ(w.host, "lab.example");

  const auto says = [&](std::string bytes, then after = then::hangs_up) {
    w.answer = [=](const std::string&) { return reply{bytes, after}; };
    return w.ask_for("/");
  };
  constexpr std::string_view cut = "connection_failure: it hung up before its answer was whole";
  constexpr std::string_view not_http =
      "protocol_failure: what it answered is not HTTP as this client understands it";
  CHECK_EQ(says(""), cut);
  CHECK_EQ(says("HTTP/1.1 200 OK\r\nContent-Le"), cut);
  CHECK_EQ(says("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello"), cut);
  CHECK_EQ(says("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel"), cut);
  CHECK_EQ(says("220 mail.example ESMTP\r\n\r\n", then::listens), not_http);
  CHECK_EQ(says("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", then::listens),
           not_http);
  CHECK_EQ(
      says("HTTP/1.1 200 OK\r\nX: " + std::string(20'000, 'x'), then::listens),
      "protocol_failure: the head of its answer, with any that came before it, is over 16 KiB");
  CHECK_EQ(
      says("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nX: " + std::string(15'000, 'x') + "\r\n\r\n",
           then::listens),
      "200 OK: ");
}

TEST_CASE("web client: a body that broke stays broken") {
  world w;
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello", then::hangs_up};
  };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get(on.at("/"));
    const auto piece = co_await page.read();
    CHECK_EQ(text_of(*piece), "hello");
    for (int again = 0; again < 2; ++again) {
      bool threw = false;
      try {
        (void)co_await page.read();
      } catch (const vtr::failure& e) {
        threw = e.is(web::error::cut_off);
      }
      CHECK(threw);
    }
    CHECK(!page.finished());
    co_return std::string(page.reason()); // the head is still there
  }),
           "200 OK");
}

namespace {
// Gets a page with a token that comes after 30 ms, or with that as its limit.
template <bool ByToken>
task<std::string> ends_early(world& on, test_client& web) {
  io::cancel_source stop;
  const exec::executor::deadline soon(on.net->loop(), stop,
                                      on.net->loop().now() +
                                          (ByToken ? time::milliseconds(30) : time::seconds(60)));
  on.options.within = ByToken ? time::seconds(60) : time::milliseconds(30);
  const std::string to = on.address.starts_with('/') ? on.at(on.address) : on.address;
  auto page = co_await web.request(on.method, to, on.body, on.options, stop.token());
  if (!page)
    co_return "stopped";
  const auto text = co_await page->text(1000, stop.token());
  if (!text) {
    CHECK(!page->finished());
    const auto more = co_await page->read(stop.token());
    CHECK(!more);
    bool threw = false;
    try {
      (void)co_await page->read(); // without the token it is no end
    } catch (const vtr::failure&) {
      threw = true;
    }
    CHECK(threw);
  }
  co_return text ? "all of it" : "stopped in the body";
}

// A port where nobody is accepted: the system takes no more connections there.
class full_door {
public:
  full_door() : door_(::socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
    sockaddr_in6 at{};
    at.sin6_family = AF_INET6;
    at.sin6_addr.s6_addr[15] = 1;
    socklen_t size = sizeof(at);
    CHECK(::bind(door_, reinterpret_cast<sockaddr*>(&at), size) == 0);
    CHECK(::listen(door_, 0) == 0);
    ::getsockname(door_, reinterpret_cast<sockaddr*>(&at), &size);
    port = ntohs(at.sin6_port);
    for (int& each : waiting_) {
      each = ::socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
      (void)::connect(each, reinterpret_cast<sockaddr*>(&at), size);
    }
  }
  ~full_door() {
    ::close(door_);
    for (const int each : waiting_)
      ::close(each);
  }
  full_door(const full_door&) = delete;
  full_door& operator=(const full_door&) = delete;
  std::uint16_t port = 0;

private:
  int door_;
  int waiting_[3] = {};
};
} // namespace

TEST_CASE("web client: stopped at each step, and out of time at each step") {
  constexpr std::string_view late = "connection_failure: it took too long";
  const double took = seconds_of([&] {
    world w;
    w.lookup_hangs = true; // the lookup
    w.address = "/";
    CHECK_EQ(w.run(ends_early<true>), "stopped");
    CHECK_EQ(w.run(ends_early<false>), late);
    w.lookup_hangs = false;

    const full_door nobody; // the connection
    w.address = "http://lab.example:" + std::to_string(nobody.port) + "/";
    CHECK_EQ(w.run(ends_early<true>), "stopped");
    CHECK_EQ(w.run(ends_early<false>), late);

    w.address = "/"; // the head
    w.answer = [](const std::string&) { return reply{"HTTP/1.1 200", then::sleeps}; };
    CHECK_EQ(w.run(ends_early<true>), "stopped");
    CHECK_EQ(w.run(ends_early<false>), late);

    w.answer = [](const std::string&) { // the body
      return reply{"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello", then::sleeps};
    };
    CHECK_EQ(w.run(ends_early<true>), "stopped in the body");
    CHECK_EQ(w.run(ends_early<false>), late);
  });
  CHECK(took < 10);
}

TEST_CASE("web client: the handshake is stopped too, and has the same limit") {
  const double took = seconds_of([&] {
    world w;
    w.secure_door_sleeps = true;
    const auto both = [&](world::act client) {
      static world::act part;
      part = client;
      return w.run([](world& on, test_client& web) -> task<std::string> {
        on.address = on.secure_at("/");
        return part(on, web);
      });
    };
    CHECK_EQ(both(ends_early<true>), "stopped");
    CHECK_EQ(both(ends_early<false>), "connection_failure: it took too long");
  });
  CHECK(took < 10);
}

TEST_CASE("web client: a token that came before the call lets nothing out") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    io::cancel_source stop;
    stop.request_cancel();
    const auto page = co_await web.get(on.at("/"), {}, stop.token());
    co_return page ? "a page" : "stopped";
  }),
           "stopped");
  CHECK(w.heard.empty());
}

TEST_CASE("web client: a plain connection is kept for the next GET") {
  world w;
  const auto twice = [&](world::act client) {
    CHECK_EQ(w.run(client), "200 OK: hello, 200 OK: hello");
    return w.connections;
  };
  constexpr world::act two = [](world& on, test_client& web) -> task<std::string> {
    const std::string first = co_await world::ask(on, web);
    const std::string second = co_await world::ask(on, web);
    co_return first + ", " + second;
  };
  w.address = "/";
  CHECK_EQ(twice(two), 1);
  CHECK_EQ(w.heard.size(), std::size_t{2});
  CHECK_EQ(w.goodbyes, 1); // when the client goes

  w.method = "POST"; // what may not be sent twice waits for nobody's luck
  CHECK_EQ(twice(two), 2);
  w.method = "GET";
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n\r\nhello"};
  };
  CHECK_EQ(twice(two), 2);
}

TEST_CASE("web client: a kept connection that the server closed is replaced, once") {
  world w;
  int answers = 0;
  w.answer = [&](const std::string&) {
    reply out = ok("hello");
    if (++answers == 1)
      out.after = then::hangs_up;
    return out;
  };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.address = "/";
    const std::string first = co_await world::ask(on, web);
    (void)co_await on.net->loop().sleep_for(time::milliseconds(5)); // the server hangs up
    const std::string second = co_await world::ask(on, web);
    co_return first + ", " + second;
  }),
           "200 OK: hello, 200 OK: hello");
  CHECK_EQ(w.connections, 2);
}

TEST_CASE("web client: a kept connection that dies under a GET is replaced, a new one is not") {
  world w;
  int requests = 0;
  w.answer = [&](const std::string&) { // hangs up at the second request, without a word
    return ++requests == 2 ? reply{"", then::hangs_up} : ok("hello");
  };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    on.address = "/";
    const std::string first = co_await world::ask(on, web);
    const std::string second = co_await world::ask(on, web);
    co_return first + ", " + second;
  }),
           "200 OK: hello, 200 OK: hello");
  CHECK_EQ(w.connections, 2);
  CHECK_EQ(w.heard.size(), std::size_t{3});
  w.answer = [](const std::string&) { return reply{"", then::hangs_up}; };
  CHECK_EQ(w.ask_for("/"), "connection_failure: it hung up before its answer was whole");
  CHECK_EQ(w.heard.size(), std::size_t{1});
}

TEST_CASE("web client: an answer that is dropped before its end closes its connection") {
  world w;
  w.answer = [](const std::string&) { return ok(std::string(100'000, 'x')); };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    for (int each = 0; each < 10; ++each) {
      auto page = co_await web.get(on.at("/"));
      (void)co_await page.read();
    }
    co_return "done";
  }),
           "done");
  CHECK_EQ(w.connections, 10);
}

TEST_CASE("web client: two requests at the same time, and answers that move") {
  world w;
  w.answer = [](const std::string& request) { return ok(first_line(request)); };
  CHECK_EQ(w.run([](world& on, test_client& web) -> task<std::string> {
    auto one = co_await web.get(on.at("/one"));
    auto other = co_await web.get(on.at("/other"));
    std::string out(co_await other.text());
    out += ", ";
    web::answer moved = std::move(one);
    one = std::move(moved);
    out += co_await one.text();
    other = std::move(one); // the first one of them goes
    out += other.ok() ? "" : "?";
    co_return out;
  }),
           "GET /other HTTP/1.1, GET /one HTTP/1.1");
}

TEST_CASE("web client: idle connections are few, and not old") {
  CHECK_EQ(net::run([](auto& net) -> task<std::string> {
             using common = web::detail::common<net::system_network, made_up_names>;
             auto door = net.listen({loopback, 0});
             common shared{&net, nullptr};
             const std::string_view names[] = {"a", "b", "c", "d", "e"};
             for (const std::string_view name : names) {
               auto to = co_await net.connect({loopback, door.local_endpoint().port()}, {});
               shared.keep(name, 80, std::move(*to));
               (void)co_await net.loop().sleep_for(time::milliseconds(2));
             }
             CHECK(!shared.take("a", 80).has_value()); // the oldest made room
             CHECK(!shared.take("b", 81).has_value()); // another port is another server
             CHECK(shared.take("b", 80).has_value());
             CHECK(!shared.take("b", 80).has_value()); // it is taken
             for (auto& each : shared.idle)
               if (each && each->name.view() == "c")
                 each->since = each->since - common::idle_for;
             shared.close_old();
             CHECK(!shared.take("c", 80).has_value());
             CHECK(shared.take("d", 80).has_value());
             CHECK(shared.take("e", 80).has_value());
             co_return "done";
           }),
           "done");
}
