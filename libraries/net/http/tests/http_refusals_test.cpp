// What the server refuses itself, without the handler (server.hpp's header comment): its line of
// text, or the body that a refusing_handler writes for it, and what an answer to HEAD has. Over
// simulated streams; the web framework's use of it is in web-server's web_server_refusals_test.
#include "http_fixture.hpp"
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

namespace {

// A handler that writes for each refusal what it was asked about.
struct speaks_for_it {
  std::uint16_t instead = 0; // the status that it sets, when not 0
  bool silent = false;       // it writes no body
  void operator()(const http::request&, http::response& rs) { (void)rs.write("fine"); }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept {
    if (instead != 0)
      rs.status = instead;
    if (silent)
      return;
    rs.content_type = "text/x-refusal";
    (void)rs.write(head != nullptr ? head->target : std::string_view("no head"));
    (void)rs.write(": ");
    (void)rs.write(why);
  }
};
static_assert(http::refusing_handler<speaks_for_it>);
static_assert(!http::refusing_handler<echo_handler>);

// One that forwards a request's body that it kept, which a refusal cannot carry.
struct forwards_it {
  http::retention_budget budget{1 << 20};
  http::retained kept;
  void operator()(const http::request& rq, http::response& rs) {
    kept = rq.detach(budget);
    (void)rs.write(kept ? "kept" : "not kept");
  }
  void refusal_response(const http::request_head*, std::string_view, http::response& rs) noexcept {
    rs.status = 418;
    rs.forward(std::move(kept));
  }
};

using statuses = std::initializer_list<std::uint16_t>;

constexpr std::string_view unread = "GET /a HTTP/1.1\r\nHost a\r\n\r\n";
constexpr std::string_view too_large =
    "GET /a HTTP/1.1\r\nHost: a\r\nContent-Length: 99999999\r\n\r\n";
constexpr std::string_view bad_body =
    "GET /a HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\nz\r\n";

template <class Handler>
std::string answer(fixture_t<Handler>& f, std::string_view text) {
  std::string bytes;
  REQUIRE(f.run(exchange(f, std::string(text), &bytes)));
  return bytes;
}
bool has(const std::string& text, std::string_view part) { return count(text, part) != 0; }

} // namespace

TEST_CASE("http refusals: a handler with refusal_response writes the body, given the request's "
          "head where there is one") {
  fixture_t<speaks_for_it> f;
  const std::string body = answer(f, bad_body);
  CHECK(body.starts_with("HTTP/1.1 400 "));
  CHECK(has(body, "\r\nContent-Type: text/x-refusal\r\n"));
  CHECK(has(body, "\r\nConnection: close\r\n"));
  CHECK(has(body, "\r\n\r\n/a: "));
  for (const std::string_view bad : {unread, too_large})
    CHECK(has(answer(f, bad), "\r\n\r\nno head: "));
}

TEST_CASE("http refusals: it may give another status, and one that is none changes nothing") {
  fixture_t<speaks_for_it> f;
  for (const std::uint16_t refusal : statuses{422, 599}) {
    f.h.instead = refusal;
    CHECK(answer(f, unread).starts_with("HTTP/1.1 " + std::to_string(refusal) + " "));
  }
  // Those without content among them, whose body would be read as the next answer.
  for (const std::uint16_t none : statuses{100, 200, 204, 205, 304, 399, 600, 700}) {
    f.h.instead = none;
    const std::string kept = answer(f, unread);
    CHECK(kept.starts_with("HTTP/1.1 400 "));
    CHECK(has(kept, "\r\n\r\nno head: "));
  }
}

TEST_CASE("http refusals: without a body from it, or with a forwarded one, the server's own text "
          "goes") {
  fixture_t<speaks_for_it> quiet;
  quiet.h.silent = true;
  const std::string bad = answer(quiet, unread);
  fixture f;
  const std::string plain = answer(f, unread);
  CHECK(plain.starts_with("HTTP/1.1 400 "));
  CHECK_EQ(bad.substr(bad.find("\r\n\r\n")), plain.substr(plain.find("\r\n\r\n")));
  fixture_t<forwards_it> page;
  CHECK(has(answer(page, "PUT /a HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\npage"), "kept"));
  CHECK(page.h.budget.used != 0u);
  const std::string forwarded = answer(page, unread);
  CHECK(forwarded.starts_with("HTTP/1.1 400 "));
  CHECK_EQ(forwarded.substr(forwarded.find("\r\n\r\n")), plain.substr(plain.find("\r\n\r\n")));
  CHECK_EQ(page.h.budget.used, 0u);
}

TEST_CASE("http refusals: an answer to HEAD has the length that GET gets, and no body") {
  fixture f;
  for (std::string text : {std::string(unread), std::string(too_large), std::string(bad_body)}) {
    const std::string to_get = answer(f, text);
    const std::size_t end = to_get.find("\r\n\r\n") + 4;
    CHECK(to_get.size() > end);
    const std::string to_head = answer(f, "HEAD" + text.substr(3));
    CHECK_EQ(to_head.size(), to_head.find("\r\n\r\n") + 4);
    const std::string length =
        "\r\nContent-Length: " + std::to_string(to_get.size() - end) + "\r\n";
    CHECK(has(to_get, length));
    CHECK(has(to_head, length));
  }
}

TEST_CASE("http refusals: one behind a request that was served has nothing of that request") {
  fixture_t<speaks_for_it> f;
  const std::string bytes = answer(f, "HEAD /b HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(unread));
  CHECK(bytes.starts_with("HTTP/1.1 200 "));
  CHECK_EQ(count(bytes, "HTTP/1.1 400 "), 1u);
  CHECK(has(bytes, "\r\n\r\nno head: ")); // not /b's, and with the body that HEAD has not
}

TEST_CASE("http refusals: a connection that finds no room is told in the handler's words") {
  fixture_t<speaks_for_it> f;
  auto told = [&] {
    const vtr::lease reply = http::busy_reply(f.resp_pool, f.h);
    return std::string(reinterpret_cast<const char*>(reply.bytes().data()), reply.size());
  };
  const std::string busy = told();
  CHECK(busy.starts_with("HTTP/1.1 503 "));
  CHECK(has(busy, "\r\nRetry-After: 1\r\n"));
  CHECK(has(busy, "\r\nContent-Type: text/x-refusal\r\n"));
  CHECK(has(busy, "\r\n\r\nno head: "));
  f.h.instead = 429;
  CHECK(told().starts_with("HTTP/1.1 429 "));
  for (const std::uint16_t none : statuses{42, 204, 304, 600}) {
    f.h.instead = none;
    CHECK(told().starts_with("HTTP/1.1 503 "));
  }
}

TEST_CASE("http refusals: one connection too many gets no reply when all buffers are lent") {
  fixture_t<speaks_for_it> f;
  std::vector<vtr::lease> lent;
  while (f.resp_pool.can_lend())
    lent.push_back(f.resp_pool.try_acquire());
  CHECK(!lent.empty());
  CHECK_EQ(http::busy_reply(f.resp_pool).capacity(), 0u);
  CHECK_EQ(http::busy_reply(f.resp_pool, f.h).capacity(), 0u);
  lent.pop_back();
  CHECK(http::busy_reply(f.resp_pool).size() > 0);
}
