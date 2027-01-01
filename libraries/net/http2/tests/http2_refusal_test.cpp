// What http2's server refuses itself, answered by a handler that writes the body of refusals
// (http::refusing_handler): the page, its status, HEAD, no buffer, and one with an object for
// each request. Over simulated streams with a virtual clock.
#include "adapter_fixture.hpp"
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// Says what it was told. `other`: the status that it answers in place of the server's.
struct says_no {
  std::uint16_t other = 0;
  int asked = 0;
  void operator()(const http::request& rq, http::response& rs) const {
    if (rq.head.target == "/bad")
      rs.status = 42; // not one to send
    (void)rs.write("fine");
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept {
    ++asked;
    if (other != 0)
      rs.status = other;
    (void)rs.write(head != nullptr ? head->target : std::string_view("nobody"));
    (void)rs.write(": ");
    (void)rs.write(why);
  }
};
// The same with an object for each request, of which there are never more than requests.
struct for_each_one {
  struct for_one {
    explicit for_one(for_each_one& from) : of(&from) {
      if (++of->made; of->fails)
        throw std::runtime_error("no object");
      ++of->alive;
    }
    for_one(const for_one&) = delete;
    for_one& operator=(const for_one&) = delete;
    ~for_one() { --of->alive; }
    void operator()(const http::request& rq, http::response& rs) { of->all(rq, rs); }
    void refusal_response(const http::request_head* head, std::string_view why,
                          http::response& rs) noexcept {
      of->all.refusal_response(head, why, rs);
    }
    for_each_one* of;
  };
  says_no all;
  int alive = 0, made = 0;
  bool fails = false; // each object's constructor throws
};
static_assert(http::refusing_handler<says_no>);

struct seen {
  std::uint16_t status = 0;
  std::string text, head;
};
// Asks for one thing after the other on one connection.
template <class Fixture>
std::vector<seen> ask(Fixture& f, const std::vector<http2::client_request>& all) {
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  std::vector<seen> got;
  for (const http2::client_request& one : all) {
    slot room;
    bool ok = false;
    REQUIRE(f.run(exchange(c, std::span(&one, 1), std::span(&room.r, 1), &ok)));
    CHECK(ok);
    CHECK(room.r.result == http2::outcome::complete);
    got.push_back({room.r.status, room.text(), head(room.r)});
  }
  CHECK(!c.protocol().failed());
  REQUIRE(f.run(close(c)));
  return got;
}
const std::string long_value(2000, 'v');
const http::field long_field[] = {{"x-long", long_value}};
const std::string long_body(31000, 'b');
const http2::client_request too_long{.authority = "h", .path = "/y", .fields = long_field};
const http2::client_request too_big{
    .method = "POST", .authority = "h", .path = "/x", .body = as_bytes(long_body)};

} // namespace

TEST_CASE("h2 refusal: the handler writes the page of what the server refuses itself") {
  const auto check = [](auto f) {
    f->scfg.protocol.max_header_list_size = 1000;
    const auto got = ask(*f, {too_big,
                              too_long,
                              {.authority = "h", .path = "/bad"},
                              {.authority = "h", .path = "/fine"}});
    REQUIRE(got.size() == 4u);
    CHECK_EQ(got[0].status, 413);
    CHECK_EQ(got[0].text, "/x: content too large");
    CHECK_EQ(got[1].status, 431);
    CHECK_EQ(got[1].text, "nobody: request head too large");
    CHECK_EQ(got[2].status, 500);
    CHECK_EQ(got[2].text, "/bad: invalid response status");
    CHECK_EQ(got[3].status, 200);
    CHECK_EQ(got[3].text, "fine");
  };
  check(std::make_unique<fixture_t<says_no>>());
  auto each = std::make_unique<fixture_t<for_each_one>>();
  fixture_t<for_each_one>& f = *each;
  check(&f);
  CHECK_EQ(f.h.all.asked, 3);
  CHECK_EQ(f.h.alive, 0);
}

TEST_CASE("h2 refusal: a request whose object fails is asked once, and gets the status alone") {
  auto f = std::make_unique<fixture_t<for_each_one>>();
  f->h.fails = true;
  const auto got = ask(*f, {{.authority = "h", .path = "/fine"}});
  CHECK_EQ(got[0].status, 500);
  CHECK_EQ(got[0].text, "");
  CHECK_EQ(f->h.made, 1);
  CHECK_EQ(f->sstats.handler_failures, 1u);
}

TEST_CASE("h2 refusal: another status of a refusal is taken, and no other one") {
  constexpr std::uint16_t others[] = {400, 599, 399, 600, 200};
  for (const std::uint16_t other : others) {
    auto f = std::make_unique<fixture_t<says_no>>();
    f->h.other = other;
    const auto got = ask(*f, {too_big});
    const bool taken = other == 400 || other == 599;
    CHECK_EQ(int{got[0].status}, taken ? int{other} : 413);
    CHECK_EQ(got[0].text, "/x: content too large");
  }
}

TEST_CASE("h2 refusal: the answer to HEAD has the page's size and no content, and one whose "
          "method did not arrive gets no page") {
  auto f = std::make_unique<fixture_t<says_no>>();
  f->scfg.protocol.max_header_list_size = 1000;
  http2::client_request asks_head = too_long;
  asks_head.method = "HEAD";
  http2::client_request no_method = too_long;
  no_method.method = long_value; // over the limit by itself
  no_method.fields = {};
  const auto got = ask(*f, {asks_head, no_method, too_long});
  for (const seen& one : got)
    CHECK_EQ(one.status, 431);
  CHECK_EQ(got[0].text, "");
  CHECK(got[0].head.find("content-length: 30\n") != std::string::npos);
  CHECK_EQ(got[1].text, "");
  CHECK(got[1].head.find("content-length: 0\n") != std::string::npos);
  CHECK_EQ(got[2].text.size(), 30u);
}

TEST_CASE("h2 refusal: without a buffer the status goes alone, more often than there are places") {
  auto f = std::make_unique<fixture_t<says_no>>();
  std::vector<lease> held;
  while (held.size() < 100) {
    lease one = f->resp_pool.try_acquire();
    if (one.empty())
      break;
    held.push_back(std::move(one));
  }
  REQUIRE(held.size() < 100u);
  const auto got = ask(*f, std::vector<http2::client_request>(120, too_big));
  for (const seen& one : got) {
    CHECK_EQ(one.status, 413);
    CHECK_EQ(one.text, "");
  }
  CHECK_EQ(f->h.asked, 0);
}
