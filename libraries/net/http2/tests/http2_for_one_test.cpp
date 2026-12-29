// A handler with an object for each request (`for_one`, server.hpp's header comment): it is made
// when the request's head has come, everything about the request goes to it, and it goes when
// the stream's place is free. Over simulated streams with a virtual clock and a raw client
// (pumped_peer.hpp).
#include "pumped_peer.hpp"
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The server's handler: it makes the objects, and counts them.
struct ferry {
  class for_one;
  exec::executor* ex = nullptr;
  int made = 0, alive = 0, most_alive = 0;
  bool refuses = false;           // the next object's constructor throws
  int mistaken = 0;               // calls that came to the object of another request
  std::vector<std::string> ended; // the paths of the handlers that have returned
  std::vector<std::string> gone;  // the paths of the objects, as they went
};

// One request. It learns its path when it is asked `streams`, and each later call is compared
// with that. /s/ is streamed; /wait-N takes N ms; /deaf takes 200 ms and hears no stop; /throw and
// /s/throw fail. The others answer at once. An answer is the path.
class ferry::for_one {
public:
  explicit for_one(ferry& of) : of_(&of) {
    if (of.refuses)
      throw std::runtime_error("no object");
    ++of.made;
    ++of.alive;
    of.most_alive = std::max(of.most_alive, of.alive);
  }
  for_one(const for_one&) = delete;
  for_one& operator=(const for_one&) = delete;
  ~for_one() {
    --of_->alive;
    of_->gone.push_back(path_);
  }

  bool streams(const http::request_head& head) const noexcept {
    path_ = std::string(head.target);
    return head.target.starts_with("/s/");
  }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    is_mine(rq.head);
    if (path_ == "/throw")
      throw std::runtime_error("failed");
    if (path_.starts_with("/wait-"))
      (void)co_await of_->ex->sleep_for(milliseconds(std::stoi(path_.substr(6))), rq.stop());
    if (path_ == "/deaf")
      (void)co_await of_->ex->sleep_for(milliseconds(200));
    (void)rs.write(path_);
    of_->ended.push_back(path_);
  }
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    is_mine(head);
    if (path_ == "/s/throw")
      throw std::runtime_error("failed");
    (void)co_await out.write(std::string_view(path_));
    of_->ended.push_back(path_);
  }
  void on_failure(const http::request_head& head, const std::exception*) noexcept {
    is_mine(head);
    failed_ = true;
  }
  void failure_response(const http::request_head& head, const std::exception*,
                        http::response& rs) noexcept {
    is_mine(head);
    rs.status = failed_ ? 503 : 500;
    (void)rs.write(path_);
  }

private:
  void is_mine(const http::request_head& head) noexcept { of_->mistaken += head.target != path_; }

  ferry* of_;
  mutable std::string path_;
  bool failed_ = false;
};

// The buffered kind, whose call returns nothing to await.
struct counter {
  struct for_one {
    explicit for_one(counter& all) noexcept : of(&all), number(++all.made) {}
    void operator()(const http::request&, http::response& rs) const {
      if (number == 2)
        throw std::runtime_error("failed");
      (void)rs.write(std::to_string(number));
    }
    void on_failure(const http::request_head&, const std::exception*) const noexcept {
      of->failed = number;
    }
    counter* of;
    int number;
  };
  exec::executor* ex = nullptr;
  int made = 0, failed = 0;
};

} // namespace

TEST_CASE("h2 for one: a buffered handler has an object for each request too") {
  stream_fixture<counter> f;
  f.start();
  peer_stream& first = open(f.st, "POST", "/a", 100);
  first.stop_at = 50; // its object is made, and waits for the rest
  REQUIRE(f.until([&] { return f.h.made == 1; }));
  peer_stream& second = open(f.st, "GET", "/b", 0);
  peer_stream& third = open(f.st, "GET", "/c", 0);
  REQUIRE(f.until([&] { return f.st.ended == 2; }));
  first.stop_at = 100;
  f.st.wake();
  REQUIRE(f.until([&] { return first.ended; }));
  CHECK_EQ(text(first), "1");
  CHECK_EQ(second.status, 500);
  CHECK_EQ(f.h.failed, 2);
  CHECK_EQ(text(third), "3");
}

TEST_CASE("h2 for one: a request whose object cannot be made is answered 500, more often than "
          "there are places, and the others go on") {
  stream_fixture<ferry> f;
  f.start();
  peer_stream& other = open(f.st, "GET", "/wait-50", 0);
  REQUIRE(f.until([&] { return f.h.alive == 1; }));
  f.h.refuses = true;
  constexpr int rounds = 110; // more than the 100 places
  for (int i = 0; i < rounds; ++i) {
    peer_stream& one = open(f.st, i % 2 == 0 ? "GET" : "POST", "/s/a", i % 2);
    REQUIRE(f.until([&] { return one.ended; }));
    CHECK_EQ(one.status, 500);
  }
  CHECK_EQ(f.sstats.handler_failures, static_cast<std::uint64_t>(rounds));
  f.h.refuses = false;
  peer_stream& next = open(f.st, "GET", "/a", 0);
  REQUIRE(f.until([&] { return next.ended && other.ended; }));
  CHECK_EQ(text(next), "/a");
  CHECK_EQ(text(other), "/wait-50");
  CHECK_EQ(f.h.made, 2);
}

TEST_CASE("h2 for one: requests that are open at once have an object each, and every call about "
          "one comes to its own") {
  stream_fixture<ferry> f;
  f.start();
  std::vector<peer_stream*> all;
  constexpr int rounds = 2; // three requests in each: the fixture has 6 response buffers
  for (int i = 0; i < rounds; ++i) {
    all.push_back(&open(f.st, "GET", "/wait-" + std::to_string(100 - 10 * i), 0));
    all.push_back(&open(f.st, "POST", "/body-" + std::to_string(i), 100));
    all.push_back(&open(f.st, "GET", "/s/" + std::to_string(i), 0));
  }
  REQUIRE(f.until([&] { return f.st.ended == 3 * rounds && f.h.alive == 0; }));
  for (int i = 0; i < rounds; ++i) {
    CHECK_EQ(text(*all[3 * i]), "/wait-" + std::to_string(100 - 10 * i));
    CHECK_EQ(text(*all[3 * i + 1]), "/body-" + std::to_string(i));
    CHECK_EQ(text(*all[3 * i + 2]), "/s/" + std::to_string(i));
  }
  CHECK_EQ(f.h.mistaken, 0);
  CHECK_EQ(f.h.made, 3 * rounds);
  CHECK(f.h.most_alive >= 3);
}

TEST_CASE("h2 for one: a failure is told to the object of its request, which answers it") {
  stream_fixture<ferry> f;
  f.start();
  peer_stream& other = open(f.st, "GET", "/wait-50", 0);
  peer_stream& awaited = open(f.st, "GET", "/throw", 0);
  peer_stream& streamed = open(f.st, "GET", "/s/throw", 0);
  REQUIRE(f.until([&] { return f.st.ended == 3; }));
  CHECK_EQ(awaited.status, 503); // on_failure came to the same object before
  CHECK_EQ(text(awaited), "/throw");
  CHECK_EQ(streamed.status, 503);
  CHECK_EQ(text(streamed), "/s/throw");
  CHECK_EQ(other.status, 200);
  CHECK_EQ(f.h.mistaken, 0);
}

TEST_CASE("h2 for one: the object of a reset request goes at once, but not before its handler has "
          "returned") {
  stream_fixture<ferry> f;
  f.start();
  peer_stream& deaf = open(f.st, "GET", "/deaf", 0);
  peer_stream& half = open(f.st, "POST", "/half", 100);
  half.stop_at = 50; // no handler yet
  REQUIRE(f.until([&] { return f.h.alive == 2; }));
  f.peer->c.reset(deaf.id, http2::error_code::cancel);
  f.peer->c.reset(half.id, http2::error_code::cancel);
  deaf.ended = half.ended = true;
  f.peer->used += f.peer->c.write_control(f.peer->spare());
  f.st.wake();
  REQUIRE(f.until([&] { return f.h.gone.size() == 1; }));
  CHECK_EQ(f.h.gone[0], "/half");
  CHECK_EQ(f.h.alive, 1);
  CHECK(f.h.ended.empty());
  REQUIRE(f.until([&] { return f.h.alive == 0; }));
  REQUIRE(f.h.ended.size() == 1u);
  CHECK_EQ(f.h.ended[0], "/deaf");
}

TEST_CASE("h2 for one: at the connection's end each object outlives its handler") {
  stream_fixture<ferry> f;
  f.start();
  (void)open(f.st, "GET", "/deaf", 0);
  peer_stream& half = open(f.st, "POST", "/half", 100);
  half.stop_at = 50;
  REQUIRE(f.until([&] { return f.h.alive == 2; }));
  f.client->close();
  REQUIRE(f.until([&] { return f.sstats.active == 0; }));
  CHECK_EQ(f.h.alive, 0);
  CHECK_EQ(f.h.ended.size(), 1u);
  CHECK_EQ(f.h.gone.size(), 2u);
}

TEST_CASE("h2 for one: a place that is used again has a new object, after an answer and after a "
          "reset") {
  stream_fixture<ferry> f;
  f.start();
  constexpr int rounds = 150; // more than the 100 places
  for (int i = 0; i < rounds; ++i) {
    peer_stream& one = open(f.st, i % 2 == 0 ? "GET" : "POST", "/" + std::to_string(i), i % 2);
    if (i % 2 == 0) {
      REQUIRE(f.until([&] { return one.ended; }));
      CHECK_EQ(text(one), "/" + std::to_string(i));
    } else {
      one.stop_at = 0;
      REQUIRE(f.until([&] { return f.h.made == i + 1; }));
      f.peer->c.reset(one.id, http2::error_code::cancel);
      one.ended = true;
      f.peer->used += f.peer->c.write_control(f.peer->spare());
      f.st.wake();
    }
    REQUIRE(f.until([&] { return f.h.alive == 0; }));
  }
  CHECK_EQ(f.h.made, rounds);
  CHECK_EQ(f.h.mistaken, 0);
}

TEST_CASE("h2 for one: a request whose head is refused has no object") {
  stream_fixture<ferry> f;
  f.scfg.protocol.max_header_list_size = 200;
  f.start();
  peer_stream& long_one = open(f.st, "GET", "/" + std::string(300, 'x'), 0);
  REQUIRE(f.until([&] { return long_one.ended; }));
  CHECK_EQ(long_one.status, 431);
  CHECK_EQ(f.h.made, 0);
  peer_stream& next = open(f.st, "GET", "/a", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "/a");
  CHECK_EQ(f.h.made, 1);
}
