// What a flush that said true has seen to, when something else happens to the bytes around it:
// others that were to follow never come, or its own went before it was asked. And what of an answer
// arrives when the server's stop finds its request's body unread. Text and rooms, over simulated
// streams with a virtual clock, a raw client (pumped_peer.hpp) and a layer that holds what it was
// given with io::more (holding_stream.hpp).
#include "ending_fixture.hpp"
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The pages, for a response of either kind. What each does stands beside its path.
template <bool Rooms>
struct pages {
  exec::executor* ex = nullptr;
  const layer_log* layer = nullptr;
  bool said = false;             // what the flush answered
  bool gave_up = false;          // the writer that follows a flush has
  bool gave_up_in_write = false; // while a write with io::more was under way
  duration flush_took{};
  std::size_t writes_by_flush = 0; // of the layer, while the flush waited

  // `size` bytes with io::more.
  template <class Out>
  task<void> put(Out& out, std::size_t size, char letter) {
    while (size != 0) {
      const std::size_t n = std::min<std::size_t>(size, 30'000);
      if constexpr (Rooms) {
        auto buf = co_await out.send_room();
        if (!buf)
          co_return;
        http::slice piece = buf.slice(0, n);
        std::memset(piece.bytes().data(), letter, n);
        out.write(std::move(piece));
      } else {
        (void)co_await out.write(std::string(n, letter));
      }
      size -= n;
    }
  }
  task<void> flushed(auto& out) {
    const instant before = ex->now();
    const std::size_t writes = layer->writes.size();
    said = co_await out.flush();
    flush_took = ex->now() - before;
    writes_by_flush = layer->writes.size() - writes;
  }
  task<void> first(auto& out) { // four bytes and a flush
    co_await put(out, 4, 'm');
    co_await flushed(out);
  }
  // 60,000 bytes, which are given up while the first of them go below.
  task<void> gives_up(auto& out) {
    co_await put(out, 60'000, 'x');
    for (int i = 0; i < 20 && !layer->writing; ++i)
      co_await ex->yield();
    gave_up_in_write = layer->writing && layer->owed;
    out.abort();
    gave_up = true;
  }

  task<void> page(std::string_view path, auto& body, auto& out) {
    if (path == "/first") { // flushes four bytes, and is quiet for long
      co_await first(out);
      (void)co_await ex->sleep_for(seconds(5));
    } else if (path == "/gives-up") {
      co_await gives_up(out);
    } else if (path == "/both") { // the two as tasks of one response
      co_await when_all(first(out), gives_up(out));
    } else if (path == "/behind") { // 30,000 bytes behind the flushed ones, kept
      co_await when_all(first(out), put(out, 30'000, 'x'));
      (void)co_await ex->sleep_for(seconds(5));
    } else if (path == "/gone") { // flushes when all has gone
      co_await put(out, 4, 'm');
      (void)co_await ex->sleep_for(milliseconds(1));
      co_await flushed(out);
      (void)co_await ex->sleep_for(seconds(5));
    } else if (path == "/going") { // flushes when the loop has all, and the layer a part with more
      co_await put(out, 40'000, 'm');
      for (int i = 0; i < 20 && !(layer->writing && layer->owed); ++i)
        co_await ex->yield();
      gave_up_in_write = layer->writing && layer->owed;
      co_await flushed(out);
      (void)co_await ex->sleep_for(seconds(5));
    } else if (path == "/reads") { // until the body ends or cannot go on, and then says so
      for (;;) {
        const auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
      }
      co_await put(out, 3000, 'r');
    } else if (path.starts_with("/silent")) { // the same, and says nothing of it
      if (path == "/silent-head")
        (void)co_await out.flush();
      for (;;) {
        const auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
      }
      if (path == "/silent-finish")
        said = co_await out.finish();
      if (path == "/silent-204")
        out.status = 204;
      if (path == "/silent-trailer")
        (void)out.add_trailer("x-state", "cut");
    } else if (path == "/unread") { // a whole answer that leaves the body where it is
      co_await put(out, 3000, 'u');
      said = co_await out.finish();
    }
  }
};
struct as_text : pages<false> {
  task<void> stream(const http::request_head& head, auto& body, auto& out) {
    co_await page(head.target, body, out);
  }
};
struct in_rooms : pages<true> {
  task<void> stream(const http::request_head& head, auto& body, http::room_stream auto& out) {
    co_await page(head.target, body, out);
  }
};

// Pulls its body and says nothing, or what stands beside the path. Its refusals have a page.
struct pulls {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  const layer_log* layer = nullptr;
  task<void> operator()(const http::request& rq, http::response& rs) {
    for (http::body_stream* const body = rq.streamed_body(); body != nullptr;) {
      const auto piece = co_await body->read();
      if (!piece || piece->empty())
        break;
    }
    if (rq.target() == "/silent-204")
      rs.status = 204;
    if (rq.target() == "/reads")
      (void)rs.write(std::string(3000, 'r'));
  }
  void refusal_response(const http::request_head*, std::string_view why,
                        http::response& rs) noexcept {
    (void)rs.write("no: ");
    (void)rs.write(why);
  }
};

// A served connection over the layer that holds, in which each write takes a while.
template <class Site>
struct flushed_twin : stream_fixture<Site> {
  explicit flushed_twin(std::uint32_t window = 65'535) {
    this->holds = true;
    this->layer.slow = &this->ex;
    this->layer.slow_more = true;
    this->h.layer = &this->layer;
    this->connect();
    http2::config offers;
    offers.initial_window_size = window;
    this->peer.emplace(*this->client, http2::role::client, offers);
    this->st.peer = &*this->peer;
    this->start();
    pass(milliseconds(1)); // the settings have gone both ways
  }
  static task<void> sleep(exec::executor& on, duration time) { (void)co_await on.sleep_for(time); }
  void pass(duration time) { REQUIRE(this->run(sleep(this->ex, time))); }
  bool owes() const { return this->layer.owed || this->layer.waits_while_owed != 0; }
};

template <class Site>
void others_give_up() {
  { // another stream
    flushed_twin<Site> f;
    peer_stream& first = open(f.st, "GET", "/first", 0);
    peer_stream& other = open(f.st, "GET", "/gives-up", 0);
    f.pass(milliseconds(5));
    CHECK(f.h.said);
    CHECK(f.h.gave_up_in_write);
    CHECK_EQ(first.got, "mmmm");
    CHECK(!first.ended);
    CHECK(other.reset);
    CHECK(other.got.size() < 60'000);
    CHECK(!f.owes());
  }
  { // another task of the same response, which is the end of both: the flush may hear of it
    flushed_twin<Site> f;
    peer_stream& s = open(f.st, "GET", "/both", 0);
    f.pass(milliseconds(5));
    CHECK(f.h.gave_up_in_write);
    CHECK_EQ(s.got.substr(0, 4), "mmmm");
    CHECK(s.reset);
    CHECK(!f.owes());
  }
  { // the same, whose bytes find the client's window shut
    flushed_twin<Site> f(1000);
    f.st.keeps_shut = true;
    peer_stream& s = open(f.st, "GET", "/behind", 0);
    f.pass(milliseconds(5));
    CHECK(f.h.said);
    CHECK_EQ(s.got.size(), 1000u);
    CHECK_EQ(s.got.substr(0, 4), "mmmm");
    CHECK(!f.owes());
  }
}

template <class Site>
void nothing_left() {
  {
    flushed_twin<Site> f;
    peer_stream& s = open(f.st, "GET", "/gone", 0);
    f.pass(milliseconds(5));
    CHECK(f.h.said);
    CHECK_EQ(f.h.flush_took, duration{});
    CHECK_EQ(f.h.writes_by_flush, 0u);
    CHECK_EQ(s.got, "mmmm");
    CHECK(!f.owes());
  }
  for (const bool two : {false, true}) { // alone, and beside one that gives its bytes up
    flushed_twin<Site> f;
    peer_stream& s = open(f.st, "GET", "/going", 0);
    if (two)
      (void)open(f.st, "GET", "/gives-up", 0);
    f.pass(milliseconds(5));
    CHECK(f.h.said);
    CHECK(f.h.gave_up_in_write);
    CHECK_EQ(s.got, std::string(40'000, 'm'));
    CHECK(!s.ended);
    CHECK(!f.owes());
  }
}

// The server stops while half of a body has come, and no more of it comes. What its client has
// then.
template <class Site>
void stopped(std::string_view path, auto&& check) {
  for (const bool apart : {true, false})
    for (const std::uint32_t window : {65'535u, 1000u}) {
      ending_fixture<Site> f;
      f.h.layer = &f.layer;
      http2::config offers;
      offers.initial_window_size = window;
      f.stream_cfg.latency = milliseconds(1);
      if (apart) {
        f.connect_apart(offers);
      } else {
        f.connect();
        f.peer.emplace(*f.client, http2::role::client, offers);
        f.st.peer = &*f.peer;
      }
      f.start();
      peer_stream& s = open(f.st, "POST", path, 10'000);
      s.stop_at = 5000;
      REQUIRE(f.until([&] { return s.sent == 5000; }));
      f.pass(milliseconds(1)); // it is there, and of the answer with a small window a part has gone
      CHECK(!s.ended);
      const instant asked = f.w.now();
      (apart ? f.ending : f.stop).request_cancel();
      if (apart)
        f.cut.request_cancel(); // for who pulls
      REQUIRE(f.until([&] { return s.ended; }));
      check(s);
      CHECK(f.w.now() - asked < milliseconds(100));
    }
}
// A whole answer of 3,000 times `letter`.
auto whole(char letter) {
  return [letter](const peer_stream& s) {
    CHECK_EQ(s.status, 200);
    CHECK_EQ(s.got, std::string(3000, letter));
    CHECK(s.code == http2::error_code::no_error);
  };
}
void not_served(const peer_stream& s) {
  CHECK_EQ(s.status, 503);
  CHECK_EQ(s.got, "");
  CHECK(s.code == http2::error_code::no_error);
}

} // namespace

TEST_CASE("h2 flushed: what a flush said has gone arrives, though the bytes that were to follow it "
          "never come") {
  others_give_up<as_text>();
  others_give_up<in_rooms>();
}

TEST_CASE("h2 flushed: a flush with nothing left to send says so at once, and nothing stays in the "
          "layer below") {
  nothing_left<as_text>();
  nothing_left<in_rooms>();
}

TEST_CASE("h2 flushed: a handler whose read the stop ends is heard out") {
  stopped<as_text>("/reads", whole('r'));
  stopped<in_rooms>("/reads", whole('r'));
  stopped<pulls>("/reads", whole('r'));
}

TEST_CASE("h2 flushed: who says nothing of a body that the stop cut is answered for: 503, or a "
          "reset when the head has gone") {
  for (const char* const path : {"/silent", "/silent-finish"}) {
    stopped<as_text>(path, not_served);
    stopped<in_rooms>(path, not_served);
  }
  stopped<pulls>("/silent", [](const peer_stream& s) {
    CHECK_EQ(s.status, 503);
    CHECK_EQ(s.got, "no: the server is stopping");
  });
  const auto reset = [](const peer_stream& s) {
    CHECK(s.reset);
    CHECK(s.code == http2::error_code::internal_error);
  };
  stopped<as_text>("/silent-head", reset);
  stopped<in_rooms>("/silent-head", reset);
}

template <class Site>
void stalled() { // the body stops arriving, without a stop
  for (const std::string_view path : {"/silent-head", "/silent-finish"}) {
    ending_fixture<Site> f;
    f.h.layer = &f.layer;
    f.scfg.read_timeout = milliseconds(50);
    f.start();
    peer_stream& s = open(f.st, "POST", path, 10'000);
    s.stop_at = 5000;
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.got, "");
    if (path == "/silent-finish")
      CHECK_EQ(s.status, 408);
    else
      CHECK(s.reset);
  }
}

TEST_CASE("h2 flushed: who says nothing of a body that stopped arriving is answered for too") {
  stalled<as_text>();
  stalled<in_rooms>();
}

TEST_CASE("h2 flushed: a status or a trailer is an answer, also for a body that the stop cut") {
  const auto says_204 = [](const peer_stream& s) { CHECK_EQ(s.status, 204); };
  stopped<as_text>("/silent-204", says_204);
  stopped<in_rooms>("/silent-204", says_204);
  stopped<pulls>("/silent-204", says_204);
  const auto trailer = [](const peer_stream& s) {
    CHECK_EQ(s.status, 200);
    CHECK_EQ(s.trailers, "x-state: cut\n");
  };
  stopped<as_text>("/silent-trailer", trailer);
  stopped<in_rooms>("/silent-trailer", trailer);
}

TEST_CASE("h2 flushed: a whole answer arrives though the stop finds its request's body unread") {
  stopped<as_text>("/unread", whole('u'));
  stopped<in_rooms>("/unread", whole('u'));
}
