// A streaming handler that never reads its request's body: it refuses the upload, aborts or throws,
// early or late, or its client takes the request back. Whether the body is still coming then or has
// arrived whole, its stream's place and what it took of the connection's window come back: request
// after request, many windows in all, and a handler that reads then still gets a whole body.
#include "pumped_peer.hpp"
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

enum class way : std::uint8_t {
  answers,       // 403, at once
  waits_answers, // 403, after a while
  waits_aborts,  // after a while
  aborts_waits,  // at once, and runs on for a while
  waits_throws,  // after a while
  until_stopped, // returns a while after its stop
};

struct unreader {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  way does = way::answers;
  int began = 0, returned = 0;
  std::uint64_t read = 0; // at /read

  bool streams(const http::request_head&) const noexcept { return true; }
  vtr::task<void> operator()(const http::request&, http::response&) { co_return; }
  vtr::task<void> stream(const http::request_head& head, auto& in, auto& out) {
    if (head.target == "/read") {
      for (;;) {
        const auto piece = co_await in.read();
        if (!piece || piece->empty())
          break;
        read += piece->size();
      }
      co_return;
    }
    ++began;
    if (does == way::aborts_waits)
      out.abort();
    if (does == way::until_stopped)
      CHECK(!co_await ex->sleep_for(seconds(60), out.stop()));
    if (does != way::answers)
      (void)co_await ex->sleep_for(milliseconds(100));
    ++returned;
    if (does == way::waits_throws)
      throw std::runtime_error("not today");
    if (does == way::waits_aborts)
      out.abort();
    out.status = 403;
  }
};

// Two full windows wait unread in the fixture's twelve buffers; more would be refused.
constexpr int together = 2, rounds = 60;
constexpr std::uint64_t sizes[] = {1, 1'000, 4'000, 16'000, 100'000};

// RST_STREAM with CANCEL.
void take_back(pump_state& st, peer_stream& s) {
  st.peer->c.reset(s.id, http2::error_code::cancel);
  s.reset = s.ended = true;
  st.wake();
}

task<void> sleep(exec::executor& ex, duration length, bool& over) {
  (void)co_await ex.sleep_for(length);
  over = true;
}

void all_end(way does, std::uint64_t octets) {
  stream_fixture<unreader> served;
  served.h.does = does;
  served.start();
  for (int round = 0; round < rounds; ++round) {
    std::vector<peer_stream*> open_now;
    for (int i = 0; i < together; ++i)
      open_now.push_back(&open(served.st, "POST", "/upload", octets));
    if (does == way::until_stopped) {
      REQUIRE(served.until([&] { return served.h.began == (round + 1) * together; }));
      bool over = false;
      served.ex.spawn(sleep(served.ex, milliseconds(50), over)); // what the windows take arrives
      REQUIRE(served.until([&] { return over; }));
      for (peer_stream* s : open_now)
        take_back(served.st, *s);
    }
    REQUIRE(served.until([&] {
      for (const peer_stream* s : open_now)
        if (!s->ended)
          return false;
      return served.h.returned == (round + 1) * together;
    }));
    const bool aborted = does == way::waits_aborts || does == way::aborts_waits;
    for (const peer_stream* s : open_now)
      if (does != way::until_stopped)
        CHECK_EQ(s->status, aborted ? 0u : does == way::waits_throws ? 500u : 403u);
  }
  const peer_stream& last = open(served.st, "POST", "/read", 200'000);
  REQUIRE(served.until([&] { return last.ended; }));
  CHECK_EQ(last.status, 200u);
  CHECK_EQ(served.h.read, 200'000u);
  // The count of what it holds forgets a stream's buffers when they go: input, output, and
  // body_buffers + 1 for each of the streams at once.
  CHECK(served.sstats.buffers_peak <= 2u + (together + 1u) * 5u);
}

} // namespace

TEST_CASE("h2 unread body: who never reads it, and answers, aborts or throws, gives the client "
          "its stream and the connection's window back") {
  for (const way does :
       {way::answers, way::waits_answers, way::waits_aborts, way::aborts_waits, way::waits_throws})
    for (const std::uint64_t octets : sizes)
      all_end(does, octets);
}

TEST_CASE("h2 unread body: a client that takes its request back gets them back too") {
  for (const std::uint64_t octets : sizes)
    all_end(way::until_stopped, octets);
}
