// The slots of an HTTP/2 server's streams at their limit: a client that keeps to the limit is
// answered, also when handlers of streams that it took back, or that were answered in full, still
// hold slots; it is refused only while such a handler goes on for longer than room_wait. Over
// simulated streams with a virtual clock and a raw client (pumped_peer.hpp).
#include "pumped_peer.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// /listens waits a minute or until its stop, /tidies the same and then 60 ms more; /deaf takes ten
// seconds, whatever it is told. /s/brief and /s/long are streamed, answer at once and in full, and
// then work on: for 60 ms and for ten seconds. /s/aborts gives up its response, /s/stuck waits
// until its client takes it, and both then work for 60 ms. /s/ticks sends a letter every 30 ms.
// All others answer at once.
struct room_h {
  exec::executor* ex = nullptr;
  int running = 0, most = 0;

  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    most = std::max(most, ++running);
    const std::string_view path = rq.path();
    const bool tidies = path == "/tidies";
    if (tidies || path == "/listens")
      (void)co_await ex->sleep_for(seconds(60), rq.stop());
    if (tidies)
      (void)co_await ex->sleep_for(milliseconds(60));
    if (path == "/deaf")
      (void)co_await ex->sleep_for(seconds(10));
    if (path != "/empty")
      (void)rs.write("ok");
    --running;
  }
  vtr::task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string path(head.target);
    most = std::max(most, ++running);
    (void)co_await out.write(std::string_view("streamed"));
    if (path == "/s/aborts") {
      out.abort();
    } else if (path == "/s/ticks") { // for 1.2 seconds
      for (int i = 0; i < 40; ++i) {
        (void)co_await out.write(std::string_view("t"));
        (void)co_await out.flush();
        (void)co_await ex->sleep_for(milliseconds(30));
      }
      (void)co_await out.finish();
    } else if (path == "/s/stuck") { // the first piece is taken at once, and the second waits
      (void)co_await out.flush();
      (void)co_await out.write(std::string_view("more"));
      (void)co_await out.flush();
    } else {
      (void)co_await out.finish();
    }
    (void)co_await ex->sleep_for(path == "/s/long" ? seconds(10) : milliseconds(60));
    --running;
  }
};

struct room_fixture : stream_fixture<room_h> {
  explicit room_fixture(std::uint32_t limit, http2::config offers = {}) {
    scfg.protocol.max_concurrent_streams = limit;
    scfg.window_timeout = seconds(2);
    client.emplace(serve());
    peer.emplace(*client, http2::role::client, offers);
    st.peer = &*peer;
    start();
  }
  std::vector<peer_stream*> open_all(std::uint32_t count, const char* path) {
    std::vector<peer_stream*> all;
    for (std::uint32_t i = 0; i < count; ++i)
      all.push_back(&open(st, "GET", path, 0));
    return all;
  }
  // Takes all of them back, in one write with what is opened next.
  void take_back(const std::vector<peer_stream*>& all) {
    for (peer_stream* one : all) {
      peer->c.reset(one->id, http2::error_code::cancel);
      one->reset = true;
    }
    peer->used += peer->c.write_control(peer->spare()); // before the HEADERS that follow
    st.wake();
  }
  bool ended(const std::vector<peer_stream*>& all) {
    return std::all_of(all.begin(), all.end(), [](const peer_stream* s) { return s->ended; });
  }
  static std::size_t refused(const std::vector<peer_stream*>& all) {
    return static_cast<std::size_t>(std::count_if(
        all.begin(), all.end(), [](const peer_stream* s) { return s->ended && s->reset; }));
  }
};

} // namespace

TEST_CASE("h2 room: who takes back all requests and asks as many at once is answered") {
  for (const std::uint32_t limit : {1u, 2u, 5u}) {
    for (const char* path : {"/listens", "/tidies"}) {
      room_fixture f(limit);
      // Again and again in the same slots: a slot's wait is over with its handler.
      for (int round = 0; round < 6; ++round) {
        const auto first = f.open_all(limit, path);
        REQUIRE(f.until([&] { return f.h.running == static_cast<int>(limit); }));
        const instant asked = f.w.now();
        f.take_back(first);
        const auto next = f.open_all(limit, "/now");
        REQUIRE(f.until([&] { return f.ended(next); }));
        CHECK_EQ(f.refused(next), 0u);
        for (const peer_stream* one : next)
          CHECK_EQ(one->status, 200);
        CHECK_EQ(f.sstats.refused_no_slot, 0u);
        CHECK_EQ(f.h.most, static_cast<int>(limit));
        // As long as the handlers need, and no longer.
        const bool tidies = std::string_view(path) == "/tidies";
        CHECK(f.w.now() - asked < milliseconds(tidies ? 90 : 30));
      }
    }
  }
}

TEST_CASE("h2 room: a streaming handler that works on after its answer holds its slot, and the "
          "next request waits for it") {
  room_fixture f(2);
  const auto first = f.open_all(2, "/s/brief");
  REQUIRE(f.until([&] { return f.ended(first); }));
  CHECK_EQ(f.h.running, 2);
  const auto next = f.open_all(2, "/now");
  REQUIRE(f.until([&] { return f.ended(next); }));
  CHECK_EQ(f.refused(next), 0u);
  CHECK_EQ(f.h.most, 2);
}

TEST_CASE("h2 room: handlers that do not end are waited for once, and each new stream is refused "
          "until there is room") {
  for (const char* path : {"/deaf", "/s/long"}) {
    room_fixture f(2);
    const instant began = f.w.now();
    for (int round = 1; round <= 2; ++round) {
      const auto first = f.open_all(2, path);
      REQUIRE(f.until([&] { return f.h.running == 2; }));
      if (std::string_view(path) == "/deaf")
        f.take_back(first);
      else
        REQUIRE(f.until([&] { return f.ended(first); }));
      const instant asked = f.w.now();
      for (int i = 0; i < 5; ++i) { // the first pair waits, and nobody after it
        const auto next = f.open_all(2, "/now");
        REQUIRE(f.until([&] { return f.ended(next); }));
        CHECK_EQ(f.refused(next), 2u);
        CHECK(next[0]->code == http2::error_code::refused_stream);
      }
      const duration took = f.w.now() - asked;
      CHECK(took >= milliseconds(100));
      CHECK(took < milliseconds(200));
      CHECK_EQ(f.sstats.refused_no_slot, 10u * static_cast<unsigned>(round));
      REQUIRE(f.until([&] { return f.h.running == 0; }, seconds(20))); // there is room again
      const auto last = f.open_all(2, "/now");
      REQUIRE(f.until([&] { return f.ended(last); }));
      CHECK_EQ(f.refused(last), 0u);
    }
    CHECK(f.w.now() - began >= seconds(20));
    CHECK_EQ(f.h.most, 2);
  }
}

TEST_CASE("h2 room: a handler that does not end is waited for once, though another stream sends "
          "meanwhile and there is room in between") {
  room_fixture f(2);
  const auto deaf = f.open_all(1, "/deaf");
  REQUIRE(f.until([&] { return f.h.running == 1; }));
  f.take_back(deaf);
  const auto ticks = f.open_all(1, "/s/ticks");
  const instant asked = f.w.now();
  const auto next = f.open_all(1, "/now");
  REQUIRE(f.until([&] { return f.ended(next); }));
  CHECK_EQ(f.refused(next), 1u);
  CHECK(f.w.now() - asked >= milliseconds(100));
  CHECK(f.w.now() - asked < milliseconds(130));
  CHECK(!f.ended(ticks));
  REQUIRE(f.until([&] { return f.ended(ticks) && f.h.running <= 1; }));
  for (int round = 0; round < 5; ++round) { // room for one, which is taken, and nobody waits
    const auto listens = f.open_all(1, "/listens");
    const instant again = f.w.now();
    const auto more = f.open_all(1, "/now");
    REQUIRE(f.until([&] { return f.ended(more); }));
    CHECK_EQ(f.refused(more), 1u);
    CHECK(f.w.now() - again < milliseconds(10));
    f.take_back(listens); // whose own slot is still waited for
    const auto last = f.open_all(1, "/now");
    REQUIRE(f.until([&] { return f.ended(last); }));
    CHECK_EQ(f.refused(last), 0u);
  }
  CHECK_EQ(f.h.most, 2);
}

TEST_CASE("h2 room: a streaming handler whose response was given up holds its slot, and the next "
          "request waits for it") {
  for (const char* path : {"/s/aborts", "/s/stuck"}) {
    http2::config offers;
    if (std::string_view(path) == "/s/stuck")
      offers.initial_window_size = 0; // nothing of it goes until window_timeout
    room_fixture f(1, offers);
    const auto first = f.open_all(1, path);
    REQUIRE(f.until([&] { return f.ended(first); }));
    CHECK_EQ(f.refused(first), 1u);
    CHECK_EQ(f.h.running, 1);
    const auto next = f.open_all(1, "/empty");
    REQUIRE(f.until([&] { return f.ended(next); }));
    CHECK_EQ(f.refused(next), 0u);
    CHECK_EQ(f.h.most, 1);
  }
}

TEST_CASE("h2 room: no stream waits for a slot after the server's stop") {
  room_fixture f(1);
  const auto first = f.open_all(1, "/deaf");
  REQUIRE(f.until([&] { return f.h.running == 1; }));
  const instant asked = f.w.now();
  f.take_back(first);
  const auto next = f.open_all(1, "/now");
  f.stop.request_cancel();
  REQUIRE(f.until([&] { return f.ended(next); }));
  CHECK(f.w.now() - asked < milliseconds(50));
  CHECK_EQ(f.refused(next), 1u);
  CHECK_EQ(f.sstats.refused_no_slot, 0u);
  CHECK_EQ(f.sstats.refused_stopping, 1u);
}

TEST_CASE("h2 room: a slot that was free for a while does not hide the other, which a handler "
          "holds beyond its stream") {
  for (const bool given_back : {true, false}) {
    room_fixture f(2);
    const auto first = f.open_all(1, given_back ? "/tidies" : "/s/brief");
    REQUIRE(f.until([&] { return given_back ? f.h.running == 1 : f.ended(first); }));
    if (given_back)
      f.take_back(first);
    const auto waits = f.open_all(1, "/listens"); // takes the free slot
    const auto next = f.open_all(1, "/now");
    REQUIRE(f.until([&] { return f.ended(next); }));
    CHECK_EQ(f.refused(next), 0u);
    CHECK(!f.ended(waits));
    CHECK_EQ(f.h.most, 2);
  }
}

TEST_CASE("h2 room: one slot that comes back is enough for requests that are answered in turn") {
  room_fixture f(3);
  const auto deaf = f.open_all(2, "/deaf");
  const auto tidies = f.open_all(1, "/tidies");
  REQUIRE(f.until([&] { return f.h.running == 3; }));
  f.take_back(deaf);
  f.take_back(tidies);
  const auto next = f.open_all(3, "/now");
  REQUIRE(f.until([&] { return f.ended(next); }));
  CHECK_EQ(f.refused(next), 0u);
  CHECK_EQ(f.h.most, 3);
}

namespace {
task<void> send(raw_peer& p, std::vector<std::byte> bytes) {
  lease part = lease::borrow(std::span(bytes));
  part.commit(static_cast<std::uint32_t>(bytes.size()));
  (void)co_await io::write_all(*p.stream, std::move(part));
}
task<void> send_in_pieces(exec::executor& ex, raw_peer& p, std::vector<std::byte> bytes) {
  for (const std::byte one : bytes) {
    co_await send(p, {one});
    (void)co_await ex.sleep_for(microseconds(300));
  }
}
task<void> begin(raw_peer& p) { (void)co_await flush(p); } // the preface and SETTINGS
task<void> pass_a_second(exec::executor& ex) { (void)co_await ex.sleep_for(seconds(1)); }
} // namespace

// The client was in time: it is the server whose thread did something else.
TEST_CASE("h2 head: what came while the server was busy elsewhere is read before its time is "
          "judged") {
  for (const bool whole : {true, false}) {
    stream_fixture<room_h> f;
    f.scfg.head_timeout = seconds(10);
    raw_peer& p = f.connect();
    REQUIRE(f.run(begin(p)));
    std::uint32_t id = 0;
    const http::field pseudo[] = {
        {":method", "GET"}, {":scheme", "http"}, {":path", "/now"}, {":authority", "h"}};
    const auto size = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
    REQUIRE(size.has_value());
    const std::vector<std::byte> head(p.out.begin(),
                                      p.out.begin() + static_cast<std::ptrdiff_t>(*size));
    REQUIRE(head.size() > 12);
    REQUIRE(f.run(send(p, {head.begin(), head.begin() + 5})));
    REQUIRE(f.run(pass_a_second(f.ex)));
    // No timer goes off in these eleven seconds: the head's end is noticed after them, and what
    // the client sent meanwhile is read then, piece by piece, for longer than one last look.
    for (const instant end = f.w.now() + seconds(11); f.w.now() < end;)
      f.w.wait(end);
    if (whole)
      f.ex.spawn(send_in_pieces(f.ex, p, {head.begin() + 5, head.end()}));
    REQUIRE(f.run_until([&] { return f.h.most == 1 || f.sstats.timeouts == 1; }, seconds(5)));
    CHECK_EQ(f.h.most, whole ? 1 : 0);
    CHECK_EQ(f.sstats.timeouts, whole ? 0u : 1u);
  }
}
