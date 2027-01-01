// A streaming handler that changes its mind about the status after it has written: what it wrote
// belongs to the status that the head goes with. Whether a response has a body is settled then, by
// the head, and not by each write. For text, for text beside rooms and for slices, over simulated
// streams with a virtual clock and a raw client (pumped_peer.hpp).
#include "ending_fixture.hpp"
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

enum class as : std::uint8_t { text, slices };

// The pages. What each does stands beside its path.
template <bool Rooms>
struct pages {
  exec::executor* ex = nullptr;
  as how = as::text;
  bool said = true;        // what each write and flush answered
  bool after_head = false; // what a write behind the head answered
  bool asleep = false;     // /steps: it writes in half a second
  int returned = 0;
  duration took{}; // the flush, or the writer in line

  task<bool> put(auto& out, std::string_view words, io::write_level level = io::more) {
    if constexpr (Rooms) {
      if (how == as::slices) {
        auto room = co_await out.send_room();
        if (!room)
          co_return false;
        http::slice piece = room.slice(0, words.size());
        std::memcpy(piece.bytes().data(), words.data(), words.size());
        co_return out.write(std::move(piece), level);
      }
    }
    co_return co_await out.write(words, level);
  }
  task<void> note(task<bool> answer) {
    const bool yes = co_await std::move(answer);
    said = said && yes;
  }

  // Writes without a pause, and so comes to wait in line: with a status without content for the
  // head, then for a buffer.
  task<void> fills(auto& out) {
    const instant before = ex->now();
    for (int i = 0; i < 40 && said; ++i)
      co_await note(put(out, std::string(1000, 'f'), i == 0 ? io::write : io::more));
    took = ex->now() - before;
  }
  task<void> changes_to(auto& out, std::uint16_t status) {
    out.status = status;
    co_return;
  }

  task<void> page(std::string_view path, auto& out) {
    if (path == "/pause" || path == "/return" || path == "/flush") { // 304, a, 200, b
      out.status = 304;
      co_await note(put(out, "a"));
      out.status = 200;
      co_await note(put(out, "b"));
      if (path == "/flush") {
        const instant before = ex->now();
        co_await note(out.flush());
        took = ex->now() - before;
      }
      if (path != "/return")
        (void)co_await ex->sleep_for(milliseconds(50));
    } else if (path == "/other-way") { // 200, a, 304, b: nothing of it goes
      co_await note(put(out, "a"));
      out.status = 304;
      co_await note(put(out, "b"));
      (void)co_await ex->sleep_for(milliseconds(50));
      co_await note(out.flush()); // nothing was lost
      after_head = co_await put(out, "c");
      (void)co_await ex->sleep_for(seconds(1));
    } else if (path == "/line") { // one writer waits in line, and another changes the status
      out.status = 304;
      co_await when_all(fills(out), changes_to(out, 200));
    } else if (path == "/behind") { // the status changes when the head has gone: too late
      co_await note(put(out, "a"));
      co_await note(out.flush());
      out.status = 304;
      co_await note(put(out, "b"));
      (void)co_await ex->sleep_for(milliseconds(50));
      co_await note(put(out, "c"));
      co_await note(out.flush());
    } else if (path == "/line-of-nothing") { // as /line, and only the head was asked to go before
      out.status = 304;
      co_await note(out.write(std::string_view{}, io::write));
      co_await when_all(fills(out), changes_to(out, 200));
    } else if (path == "/steps") {
      asleep = true;
      (void)co_await ex->sleep_for(milliseconds(500));
      (void)co_await put(out, "one ");
      (void)co_await out.flush();
      (void)co_await put(out, "two", io::write);
      (void)co_await out.finish();
    } else if (path == "/head-alone") { // a write of nothing, to send the head
      co_await note(out.write(std::string_view{}, io::write));
      (void)co_await ex->sleep_for(seconds(1));
    }
    CHECK(path.starts_with('/')); // its request is there until it returns (linux-asan)
    ++returned;
  }
};
struct text_site : pages<false> {
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    return page(head.target, out);
  }
};
struct room_site : pages<true> {
  task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    return page(head.target, out);
  }
};

// Calls `test` with a served connection for each kind of handler and of writing.
void for_each_kind(auto test) {
  {
    ending_fixture<text_site> f;
    f.start();
    test(f);
  }
  for (const as how : {as::text, as::slices}) {
    ending_fixture<room_site> f;
    f.h.how = how;
    f.start();
    test(f);
  }
}

} // namespace

TEST_CASE("h2 late status: what was written before the status had a body arrives with the rest") {
  for (const char* const path : {"/pause", "/return", "/flush"})
    for_each_kind([&](auto& f) {
      peer_stream& s = open(f.st, "GET", path, 0);
      REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
      CHECK_EQ(s.status, 200);
      CHECK(!s.reset);
      CHECK_EQ(text(s), "ab");
      CHECK(f.h.said);
      CHECK_EQ(f.h.took.ns, 0);
      CHECK_EQ(s.length, std::string_view(path) == "/return" ? "2" : "");
    });
}

TEST_CASE("h2 late status: a HEAD has the length of all that was written, whatever the status was "
          "then") {
  for_each_kind([](auto& f) {
    peer_stream& s = open(f.st, "HEAD", "/return", 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, 200);
    CHECK_EQ(s.length, "2");
    CHECK_EQ(text(s), "");
  });
}

TEST_CASE("h2 late status: a status without content drops what was written before it, and the "
          "buffers go back with the head") {
  for_each_kind([](auto& f) {
    peer_stream& s = open(f.st, "GET", "/other-way", 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, 304);
    CHECK(!s.reset);
    CHECK_EQ(text(s), "");
    f.pass(milliseconds(10)); // the handler sleeps, and has done nothing since
    CHECK_EQ(f.resp_pool.in_use(), 0u);
    f.pass(milliseconds(500)); // it has flushed and written again, and still runs
    CHECK_EQ(f.h.returned, 0);
    CHECK(f.h.said);
    CHECK(!f.h.after_head);
  });
}

TEST_CASE("h2 late status: a writer that waits in line goes on when the status gets a body") {
  for_each_kind([](auto& f) {
    peer_stream& s = open(f.st, "GET", "/line", 0);
    REQUIRE(f.until([&] { return s.ended; }, seconds(100)));
    CHECK_EQ(s.status, 200);
    CHECK(!s.reset);
    CHECK_EQ(s.got.size(), 40'000u);
    CHECK(f.h.said);
    CHECK_EQ(f.h.took.ns, 0);
  });
}

TEST_CASE("h2 late status: nobody waits for a head when nothing is written that would go with it") {
  for (const as how : {as::text, as::slices}) {
    ending_fixture<room_site> f;
    f.h.how = how;
    f.start();
    peer_stream& s = open(f.st, "GET", "/line-of-nothing", 0);
    REQUIRE(f.until([&] { return s.ended; }, seconds(100)));
    CHECK_EQ(s.status, 200);
    CHECK_EQ(s.got.size(), 40'000u);
    CHECK(f.h.said);
    CHECK_EQ(f.h.took.ns, 0);
  }
}

// What a frame of the connection's own costs when it is refused is http2_refused_frame_test's: the
// connection closes, counted.
TEST_CASE("h2 late status: a frame that is refused to a handler is an answer, or a cut after the "
          "head, never silence") {
  for (const int kind : {0, 1, 2}) {
    bool more = true;
    std::size_t refused = 0;
    for (std::size_t n = 1; more; ++n) {
      REQUIRE(n < 50u);
      const auto run = [&](auto& f) {
        f.stream_cfg.latency = milliseconds(5); // no frame of the client's is refused
        f.start();
        peer_stream& s = open(f.st, "GET", "/steps", 0);
        REQUIRE(f.until([&] { return f.h.asleep; }));
        f.pass(milliseconds(499));
        REQUIRE(s.status == 0);
        {
          const refused_frames::refuse_nth refusal(n);
          (void)f.until([&] { return s.ended || f.st.closed; }, milliseconds(3));
          more = refusal.refused() != 0;
        }
        REQUIRE(f.until([&] { return s.ended || f.st.closed; }));
        const bool whole = s.status == 200 && !s.reset && text(s) == "one two";
        const bool answered = s.status == 500 || s.status == 503;
        const bool cut = s.status == 200 && s.reset;
        const bool closed = f.st.closed && f.sstats.frame_refusals == 1;
        CHECK(whole || answered || cut || closed);
        if (!more)
          CHECK(whole);
        refused += answered ? 1 : 0;
      };
      if (kind == 0) {
        ending_fixture<text_site> f;
        run(f);
      } else {
        ending_fixture<room_site> f;
        f.h.how = kind == 1 ? as::text : as::slices;
        run(f);
      }
    }
#ifndef __clang__ // makes the writes' frames parts of the handler's
    CHECK(refused >= 1u);
#endif
  }
}

TEST_CASE("h2 late status: a status that comes behind the head changes nothing") {
  for_each_kind([](auto& f) {
    peer_stream& s = open(f.st, "GET", "/behind", 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, 200);
    CHECK(!s.reset);
    CHECK_EQ(text(s), "abc");
    CHECK(f.h.said);
  });
}

TEST_CASE("h2 late status: a write of nothing with io::write sends the head") {
  for_each_kind([](auto& f) {
    peer_stream& s = open(f.st, "GET", "/head-alone", 0);
    REQUIRE(f.until([&] { return s.status != 0; }, milliseconds(100)));
    CHECK_EQ(f.h.returned, 0);
    CHECK(f.h.said);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
  });
}
