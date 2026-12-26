// web::client and a server that says more than it was asked, or never comes to the point: none
// of it is the answer to another request, and none of it takes memory or time without a limit.
#include "world.hpp"
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {

// Two requests, the second one when the server had time to say something more.
constexpr world::act one_then_another = [](world& on, test_client& web) -> task<std::string> {
  const std::string method = std::exchange(on.method, "GET");
  std::string out;
  {
    auto page = co_await web.request(method, on.at("/one"), "");
    out = page.reason();
    out += ": ";
    out += co_await page.text();
  }
  (void)co_await on.net->loop().sleep_for(a_while * 2);
  on.address = "/other";
  out += ", then ";
  out += co_await world::ask(on, web);
  co_return out;
};

// `first` to the first request, and "hello" to every other.
void begins_with(world& w, reply first) {
  w.answer = [first](const std::string& request) {
    return first_line(request).contains(" /one ") ? first : ok("hello");
  };
}

} // namespace

TEST_CASE("web client: what a server says unasked is not the next answer") {
  world w;
  for (const char* unasked : {"HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nEVIL",
                              "HTTP/1.1 408 Request Timeout\r\nContent-Length: 0\r\n\r\n", "x"}) {
    begins_with(w, {ok("one").bytes, then::listens, unasked});
    CHECK_EQ(w.run(one_then_another), "200 OK: one, then 200 OK: hello");
    CHECK_EQ(w.connections, 2);
  }
  begins_with(w, ok("one")); // a silent one is used again
  CHECK_EQ(w.run(one_then_another), "200 OK: one, then 200 OK: hello");
  CHECK_EQ(w.connections, 1);
}

TEST_CASE("web client: a 408 on a kept connection is about the wait, on a new one an answer") {
  world w;
  const reply waited{"HTTP/1.1 408 Request Timeout\r\nConnection: close\r\n"
                     "Content-Length: 4\r\n\r\nlate",
                     then::hangs_up};
  int requests = 0;
  w.answer = [&](const std::string&) { return ++requests == 2 ? waited : ok("hello"); };
  CHECK_EQ(w.run(one_then_another), "200 OK: hello, then 200 OK: hello");
  CHECK_EQ(w.connections, 2);
  CHECK_EQ(w.heard.size(), std::size_t{3});
  w.answer = [&](const std::string&) { return waited; };
  CHECK_EQ(w.ask_for("/"), "408 Request Timeout: late");
  CHECK_EQ(w.heard.size(), std::size_t{1});
}

TEST_CASE("web client: bytes behind an answer without a body are not the next answer") {
  world w;
  begins_with(w, {"HTTP/1.1 204 No Content\r\n\r\nxxxx"});
  CHECK_EQ(w.run(one_then_another), "204 No Content: , then 200 OK: hello");
  CHECK_EQ(w.connections, 2);
  begins_with(w, {"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\nxxxx"});
  CHECK_EQ(w.run(one_then_another), "200 OK: , then 200 OK: hello");
  CHECK_EQ(w.connections, 2);
  w.method = "HEAD";
  begins_with(w, {"HTTP/1.1 200 OK\r\nContent-Length: 60\r\n\r\n<html>"});
  CHECK_EQ(w.run(one_then_another), "200 OK: , then 200 OK: hello");
  CHECK_EQ(w.connections, 2);
  begins_with(w, {ok("one").bytes + "xxxx"}); // and behind one with a body
  CHECK_EQ(w.run(one_then_another), "200 OK: one, then 200 OK: hello");
  CHECK_EQ(w.connections, 2);
}

TEST_CASE("web client: the heads of one answer have one limit together") {
  constexpr std::string_view too_long = "protocol_failure: the head of its answer, with any that "
                                        "came before it, is over 16 KiB";
  const std::string hint = "HTTP/1.1 103 Early Hints\r\nLink: </style.css>; rel=preload\r\n"
                           "X-Padding: " +
                           std::string(900, 'p') + "\r\n\r\n";
  world w;
  const auto after = [&](const std::string& before, std::size_t padding) {
    w.answer = [=](const std::string&) {
      return reply{before + "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX: " +
                   std::string(padding, 'x') + "\r\n\r\nhello"};
    };
    return w.ask_for("/");
  };
  CHECK_EQ(after("HTTP/1.1 100 Continue\r\n\r\n" + hint, 10), "200 OK: hello");
  std::string many;
  for (int each = 0; each < 11; ++each)
    many += hint;
  CHECK_EQ(after(many, 4'000), "200 OK: hello"); // 16,000 bytes in all, with their entries
  CHECK_EQ(after("", 16'000), "200 OK: hello");
  CHECK_EQ(after("", 16'400), too_long);
  std::string fields; // fits the buffer, and not with the entries of its fields
  for (int each = 0; each < 3'000; ++each)
    fields += "a:\r\n";
  CHECK_EQ(after("HTTP/1.1 103 Early Hints\r\n" + fields + "\r\n", 10), too_long);
  while (many.size() < 100'000)
    many += hint;
  CHECK_EQ(after(many, 10), too_long);
  std::string small;
  while (small.size() < 100'000)
    small += "HTTP/1.1 100 \r\n\r\n";
  CHECK_EQ(after(small, 10), too_long);
}

TEST_CASE("web client: trailers have room also behind heads that took all of theirs") {
  world w;
  std::string heads; // each fills more than half a page
  for (std::size_t each = 0; each < web::detail::head_memory::most / 4096; ++each)
    heads += "HTTP/1.1 103 Early Hints\r\nX: " + std::string(2'050, 'x') + "\r\n\r\n";
  w.answer = [&](const std::string&) {
    return reply{heads +
                 "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\nT: " +
                 std::string(3'000, 't') + "\r\n\r\n"};
  };
  CHECK_EQ(w.ask_for("/"), "200 OK: hello");
}

TEST_CASE("web client: a server that sends no piece in time ends the read") {
  world w;
  constexpr world::act reads = [](world& on, test_client& web) -> task<std::string> {
    auto page = co_await web.get(on.at("/"), on.options);
    const auto piece = co_await page.read();
    co_return piece ? "a piece" : "the end";
  };
  // Its chunk never begins: only what may stand before one comes, a byte now and then.
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;", then::drips};
  };
  w.options.silence = time::milliseconds(100);
  CHECK_EQ(w.run(reads), "connection_failure: it took too long");
  // The request's own limit is not that of a piece.
  w.answer = [](const std::string&) {
    return reply{"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n", then::listens, "hello"};
  };
  w.options = {.within = a_while / 2};
  CHECK_EQ(w.run(reads), "a piece");
}

TEST_CASE("web client: every request closes the connections that are too old") {
  world w;
  CHECK_EQ(w.run([](world& on, test_client&) -> task<std::string> {
    using common = web::detail::common<net::system_network, made_up_names>;
    made_up_names names(on.net->loop(), {{"lab.example", loopback}});
    common shared{on.net, &names};
    auto to = co_await on.net->connect({loopback, on.port}, {});
    shared.keep("elsewhere.example", 80, std::move(*to));
    const auto kept = std::ranges::find_if(shared.idle, [](auto& one) { return one.has_value(); });
    REQUIRE(kept != shared.idle.end());
    (*kept)->since = (*kept)->since - common::idle_for;
    auto* const one = web::detail::exchange<net::system_network, made_up_names, false>::make(
        shared, time::seconds(5), time::seconds(5));
    const std::string address = on.at("/");
    const bool answered = co_await one->ask({"POST", address, "", {}}, {});
    CHECK(answered);
    CHECK(!kept->has_value());
    one->go();
    co_return "done";
  }),
           "done");
}
