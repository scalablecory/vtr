// How a response with rooms (vtr/http/room.hpp, decision 0294) gets its last bytes out over
// HTTP/2: http's suite of ends (vtr/http/testing/room_ends.hpp), each case under its own name,
// and what HTTP/2 alone has: `ending` and `stop`, a window that stays shut, a reset, a handler
// with an object for each request. Over simulated streams with a virtual clock and a raw client
// (pumped_peer.hpp).
#include "ending_fixture.hpp"
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/http/testing/room_ends.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

namespace ends = vtr::http::testing::room_ends;

// HTTP/2 for the suite: what the client takes is the window of each stream.
struct over_http2 {
  using timers = exec::executor;
  struct refusal {
    refused_frames::refuse_nth next{1};
  };
  static constexpr std::size_t buffer = 65536; // of fixture_t's response pool

  template <class Site>
  struct twin : stream_fixture<Site> {
    explicit twin(const ends::options& of) : offered(of.takes) {
      this->h.pool = &this->resp_pool;
      this->stream_cfg.latency = of.latency;
      if (of.transport != 0)
        this->stream_cfg.capacity = of.transport;
      this->scfg.write_timeout = of.write_timeout;
      this->memory = of.memory;
    }
    std::uint32_t offered;
    peer_stream& ask(const char* path, const char* method = "GET") {
      if (!this->peer) {
        this->connect();
        http2::config offers;
        offers.initial_window_size = offered;
        this->peer.emplace(*this->client, http2::role::client, offers);
        this->st.peer = &*this->peer;
        this->start();
      }
      return open(this->st, method, path, 0);
    }
    instant now() { return this->w.now(); }
    void pass(duration time) {
      const instant end = now() + time;
      this->ex.spawn(sleep(this->ex, time));
      (void)this->until([&] { return now() >= end; }, time + seconds(1));
    }
    static task<void> sleep(exec::executor& on, duration time) {
      (void)co_await on.sleep_for(time);
    }
    void stop() { stream_fixture<Site>::stop.request_cancel(); }
    void takes_back(peer_stream& s) {
      this->peer->c.reset(s.id, http2::error_code::cancel);
      this->st.wake();
      s.ended = true;
    }
    void stops_reading() { this->pump_stop.request_cancel(); }
    void hangs_up() { this->client->close(); }
    bool closed() const { return this->st.closed; }
    std::uint32_t held() { return this->resp_pool.in_use(); }
    std::uint32_t connections() { return static_cast<std::uint32_t>(this->sstats.active); }
  };
};

using ends_site = ends::site<over_http2::timers, over_http2::refusal>;
using ends_twin = over_http2::twin<ends_site>;

// Runs one case of the suite; says what failed.
bool passes(void (*one)(io::testing::report&)) {
  io::testing::report results;
  one(results);
  if (!results.ok())
    std::fprintf(stderr, "  room_ends_impl.hpp:%d: %s\n", results.line, results.expr);
  return results.ok();
}

// An object for each request, whose rooms outlive nothing of it.
struct each_site {
  struct for_one {
    explicit for_one(each_site& of) noexcept : all(&of) { ++all->alive; }
    for_one(const for_one&) = delete;
    for_one& operator=(const for_one&) = delete;
    ~for_one() { --all->alive; }
    task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
      own = "of this object";
      auto buf = co_await out.send_room();
      out.write(ends::filled(buf, own), io::flush);
      (void)co_await all->ex->sleep_for(milliseconds(5));
      out.write(ends::filled(buf = co_await out.send_room(), own));
    }
    each_site* all;
    std::string own;
  };
  exec::executor* ex = nullptr;
  buffer_pool* pool = nullptr;
  int alive = 0;
};

} // namespace

// --- the shared suite -----------------------------------------------------------------------

TEST_CASE("rooms: what was written with more behind a slice that the window cut goes with it") {
  CHECK(passes(ends::more_goes_with_the_slice_before_it<over_http2>));
}

TEST_CASE("rooms: text without a level goes when its handler waits, and its buffer comes back") {
  CHECK(passes(ends::text_goes_when_its_handler_waits<over_http2>));
}

TEST_CASE("rooms: a slice goes when it is asked for, and one written with more when its handler "
          "waits") {
  CHECK(passes(ends::each_level_goes_in_its_turn<over_http2>));
}

TEST_CASE("rooms: text that went with a slice leaves no buffer with a quiet handler") {
  CHECK(passes(ends::text_goes_with_a_slice<over_http2>));
}

TEST_CASE("rooms: a stream that is quiet after its room is written holds no buffer") {
  CHECK(passes(ends::quiet_holds_nothing<over_http2>));
}

TEST_CASE("rooms: trailers come after the last slice, whole") {
  CHECK(passes(ends::trailers_follow<over_http2>));
}

TEST_CASE("rooms: a flush says no when the client has gone, though nothing is left to send") {
  CHECK(passes(ends::flush_when_the_client_has_gone<over_http2>));
}

TEST_CASE("rooms: a flush of a response whose status HTTP refuses says no at once") {
  CHECK(passes(ends::flush_of_a_refused_status<over_http2>));
}

TEST_CASE("rooms: an answer whose handler has returned arrives whole through a graceful stop") {
  CHECK(passes(ends::stop_leaves_the_tail<over_http2>));
}

TEST_CASE("rooms: the last slice of a handler that was stopped arrives, flushed or not") {
  CHECK(passes(ends::last_word_arrives<over_http2>));
}

TEST_CASE("rooms: a connection that breaks ends a flush and a finish that wait for the loop") {
  CHECK(passes(ends::break_ends_the_waits<over_http2>));
}

TEST_CASE("rooms: a handler that throws after its connection broke holds nothing with its answer") {
  CHECK(passes(ends::throw_after_a_break<over_http2>));
}

TEST_CASE("rooms: a finish that comes while the transport is full ends when the connection does") {
  CHECK(passes(ends::finish_while_the_transport_is_full<over_http2>));
}

TEST_CASE("rooms: a client that leaves in the tail frees it") {
  CHECK(passes(ends::client_leaves_in_the_tail<over_http2>));
}

TEST_CASE("rooms: a slow client gets all when each buffer's worth takes less than write_timeout, "
          "and the whole more") {
  CHECK(passes(ends::slow_client_gets_all<over_http2>));
}

TEST_CASE("rooms: a handler of both kinds gives rooms in its streamed answers alone") {
  CHECK(passes(ends::both_kinds<over_http2>));
}

TEST_CASE("rooms: a flushed slice sends the head of a response without a body, HEAD or 204") {
  CHECK(passes(ends::flush_sends_a_head_alone<over_http2>));
}

TEST_CASE("rooms: a producer without an end is told at HEAD that nobody reads, in slices and in "
          "text") {
  CHECK(passes(ends::endless_ends_at_head<over_http2>));
}

TEST_CASE("rooms: a HEAD declares the length that its GET has, or none") {
  CHECK(passes(ends::head_has_the_length<over_http2>));
}

TEST_CASE("rooms: a status without content that is set after a slice sends no DATA") {
  CHECK(passes(ends::late_status_without_content<over_http2>));
}

TEST_CASE("rooms: two writers flush at once, and neither waits for a time-out") {
  CHECK(passes(ends::two_flush_at_once<over_http2>));
}

TEST_CASE("rooms: who stands in line longer than write_timeout keeps its place while buffers go") {
  CHECK(passes(ends::long_line_keeps_its_places<over_http2>));
}

TEST_CASE("rooms: writers in line that do not use their turn pass it on") {
  CHECK(passes(ends::unused_turns_are_passed_on<over_http2>));
}

TEST_CASE("rooms: slices written in any order are never taken for written ones") {
  CHECK(passes(ends::gaps_in_any_order<over_http2>));
}

TEST_CASE("rooms: a body of the bytes that a returned buffer is filled with is only a body") {
  CHECK(passes(ends::returned_byte_is_only_a_byte<over_http2>));
}

TEST_CASE("rooms: failure_response answers a throw while a read holds a slice") {
  CHECK(passes(ends::throw_while_a_read_runs<over_http2>));
}

TEST_CASE(
    "rooms: failure_response's answer of several buffers arrives whole, whatever the window") {
  CHECK(passes(ends::failure_response_of_several_buffers<over_http2>));
}

TEST_CASE("rooms: a throw after refused memory gets one answer, failure_response's") {
  CHECK(passes(ends::throw_after_refused_memory<over_http2>));
}

TEST_CASE("rooms: a refused wait that the handler keeps to itself ends as a 503, not as a shorter "
          "page") {
  CHECK(passes(ends::refused_wait_kept_quiet<over_http2>));
}

TEST_CASE("rooms: a block refused at any place never ends as a shorter answer that looks whole") {
  CHECK(passes(ends::refused_at_any_place<over_http2>));
}

// --- what HTTP/2 alone has -------------------------------------------------------------------

TEST_CASE("rooms: `ending` stops a handler with rooms, whose last word and whose tail arrive") {
  for (const char* const path : {"/bye", "/bye-flushed", "/long"}) {
    ending_fixture<ends_site> f;
    f.h.pool = &f.resp_pool;
    f.stream_cfg.latency = milliseconds(10);
    http2::config offers;
    offers.initial_window_size = 1000;
    f.connect_apart(offers);
    f.start();
    peer_stream& s = open(f.st, "GET", path, 0);
    REQUIRE(f.until([&] { return !s.got.empty(); }));
    f.ending.request_cancel();
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(!s.reset);
    CHECK_EQ(s.got.size(), std::string_view(path) == "/long" ? 12'000u : 3005u);
    REQUIRE(f.until([&] { return f.over; }));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

TEST_CASE("rooms: `stop` after `ending` leaves a tail alone, and nothing of it stays") {
  ending_fixture<ends_site> f;
  f.stream_cfg.latency = milliseconds(10);
  http2::config offers;
  offers.initial_window_size = 1000;
  f.connect_apart(offers);
  f.start();
  peer_stream& s = open(f.st, "GET", "/long", 0);
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  f.ending.request_cancel();
  f.pass(milliseconds(25));
  CHECK(!s.ended);
  f.told.request_cancel();
  REQUIRE(f.until([&] { return s.ended && f.over; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 12'000u);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a handler with an object for each request writes its own into rooms") {
  over_http2::twin<each_site> f(ends::options{});
  peer_stream& first = f.ask("/a");
  peer_stream& second = f.ask("/b");
  REQUIRE(f.until([&] { return first.got.size() == 14 && second.got.size() == 14; }));
  CHECK_EQ(f.h.alive, 2);
  REQUIRE(f.until([&] { return first.ended && second.ended && f.h.alive == 0; }));
  CHECK_EQ(first.got, "of this objectof this object");
  CHECK_EQ(second.got, first.got);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a client that takes the last buffer slowly gets it, past write_timeout") {
  ends_twin f({.takes = 1000, .latency = milliseconds(100), .write_timeout = seconds(1)});
  peer_stream& s = f.ask("/long");
  const instant asked = f.w.now();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 12'000u);
  CHECK(f.w.now() - asked > seconds(2));
}

TEST_CASE(
    "rooms: a client that never takes the tail loses it at window_timeout, with its buffers") {
  ends_twin f({.takes = 0});
  f.scfg.window_timeout = seconds(2);
  peer_stream& s = f.ask("/long");
  f.pass(seconds(1));
  CHECK_EQ(f.h.returned, 1);
  CHECK_EQ(f.resp_pool.in_use(), 1u);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(s.reset);
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a reset gives back the buffer that was being sent, whatever the handler does") {
  ends_twin f({.takes = 1, .latency = milliseconds(10)});
  peer_stream& s = f.ask("/quiet");
  REQUIRE(f.until([&] { return s.got.size() == 1; })); // two bytes are still to go
  f.takes_back(s);
  f.pass(milliseconds(25));
  CHECK_EQ(f.h.returned, 0); // it sleeps on
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}
