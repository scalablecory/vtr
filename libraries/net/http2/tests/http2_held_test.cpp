// What a streaming handler writes as text with the default level, io::more, and who lets it go
// (detail/server_posts.hpp): the loop's next turn takes it, whatever else the server does, and the
// layer below is never left with the promise of an io::more. Over simulated streams with a virtual
// clock, a raw client (pumped_peer.hpp) and a layer that holds what it may (holding_stream.hpp).
// Random writers over random lines are in http2_rooms_random_test.cpp.
#include "ending_fixture.hpp"
#include <algorithm>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The pages. What each does stands beside its path.
struct held_site {
  exec::executor* ex = nullptr;
  const layer_log* layer = nullptr;
  std::size_t went_at_flush = 0; // writes of the connection in the round after a flush
  int returned = 0;
  int turns = 0;           // writes of the endless pages
  bool said = true;        // what the last write or flush of a page answered
  bool caught_up = false;  // a write that stood in line went on
  std::size_t written = 0; // bytes that were taken

  task<void> pause(duration time) { (void)co_await ex->sleep_for(time); }

  task<void> lines(auto& out, char letter, int count, std::size_t size) {
    for (int i = 0; i < count; ++i)
      if (co_await out.write(std::string(size - 1, letter) + "\n"))
        written += size;
  }

  task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string_view path = head.target;
    if (path == "/slow") { // three letters, with a long wait after each
      for (const char* const letter : {"a", "b", "c"}) {
        (void)co_await out.write(std::string_view(letter));
        co_await pause(milliseconds(50));
      }
    } else if (path == "/at-once") { // returns without having waited
      (void)co_await out.write(std::string_view("at "));
      (void)co_await out.write(std::string_view("once"), io::more);
    } else if (path == "/written" || path == "/flushed") {
      (void)co_await out.write(std::string_view("now"), path == "/written" ? io::write : io::flush);
      said = out.started();
    } else if (path == "/trailed") { // text, a trailer, and a long wait between them
      (void)co_await out.write(std::string_view("text"));
      co_await pause(milliseconds(50));
      (void)out.add_trailer("x-sum", "4");
    } else if (path == "/long") { // more than a buffer, and it returns
      said = co_await out.write(std::string(80'000, 'x'));
    } else if (path == "/last-word") { // says one when it is stopped
      (void)co_await out.write(std::string(3000, 'x'));
      (void)co_await ex->sleep_for(seconds(60), out.stop());
      said = co_await out.write(std::string_view("bye"));
    } else if (path.starts_with("/endless")) { // as long as somebody reads
      if (path == "/endless-204")
        out.status = 204;
      if (path == "/endless-304")
        out.status = 304;
      for (; said && turns < 10'000; ++turns) {
        said = co_await out.write(std::string(1000, 'e'));
        if (path == "/endless-slow")
          co_await pause(milliseconds(1));
      }
    } else if (path.starts_with("/busy")) { // a piece in each round of the ready tasks
      for (int i = 0; i < (path == "/busy-short" ? 5 : 40); ++i) {
        (void)co_await out.write(std::string(50, 'b'));
        co_await ex->yield();
        if (path == "/busy-flushes" && i == 9) { // what the loop has already
          const std::size_t before = layer->writes.size();
          (void)co_await out.flush();
          co_await ex->yield();
          went_at_flush = layer->writes.size() - before;
        }
      }
    } else if (path == "/refused") { // a status that HTTP hasn't, seen when the head goes
      out.status = 600;
      (void)co_await out.write(std::string_view("text"));
      co_await pause(milliseconds(1));
      said = co_await out.write(std::string_view("more"));
    } else if (path == "/late") { // writes after its end, with the end still to go
      (void)co_await out.write(std::string(3000, 'x'));
      (void)out.add_trailer("x-sum", "3000");
      (void)co_await out.finish();
      said = co_await out.write(std::string_view("late"));
    } else if (path == "/two") { // two writers of whole lines
      co_await when_all(lines(out, 'a', 100, 1000), lines(out, 'b', 100, 1000));
    } else if (path == "/left-line") { // the writer in the middle of the line is destroyed
      co_await when_all(lines(out, 'a', 1, 70'000), leaves(out), lines(out, 'c', 1, 70'000));
      caught_up = true;
    } else if (path == "/left-first") { // the first, whose piece waits for the one before it
      (void)co_await out.write(std::string(65'536, 'z'));
      co_await when_all(leaves(out), lines(out, 'a', 1, 70'000), lines(out, 'c', 1, 70'000));
      caught_up = true;
    } else if (path == "/left-last") {
      co_await when_all(lines(out, 'a', 1, 70'000), lines(out, 'c', 1, 70'000), leaves(out));
      caught_up = true;
    } else if (path == "/behind") { // a byte behind what a window cuts at its end
      (void)co_await out.write(std::string(2000, 'x'));
      co_await pause(microseconds(10));
      (void)co_await out.write(std::string(500, 'y'));
      co_await pause(seconds(1));
    } else if (path == "/wide") { // a head of 3,000 bytes that no other has, and a byte
      const std::string wide(3400, static_cast<char>('J' + turns++)); // letters of seven bits
      (void)out.add_field("x-wide", wide);
      (void)co_await out.write(std::string_view("w"));
      co_await pause(seconds(1));
    } else if (path == "/throws" || path == "/throws-late") {
      (void)co_await out.write(std::string_view("text"));
      if (path == "/throws-late")
        co_await pause(milliseconds(1));
      throw std::runtime_error("no page");
    }
    ++returned;
  }
  // A write that waits in line until its frame is destroyed.
  task<void> leaves(auto& out) {
    const http2::detail::stream_run waits = one_write(out, std::string(70'000, 'b'));
    waits.handle.resume();
    co_await pause(microseconds(1));
    waits.handle.destroy();
  }
  static http2::detail::stream_run one_write(auto& out, std::string bytes) {
    (void)co_await out.write(bytes);
  }
  void failure_response(const http::request_head&, const std::exception*,
                        http2::response& rs) noexcept {
    rs.status = 500;
    (void)rs.write("sorry");
  }
};

// A slice in each round of the ready tasks. The tenth has `level`, and with io::more a flush
// behind it.
struct busy_rooms {
  exec::executor* ex = nullptr;
  const layer_log* layer = nullptr;
  io::write_level level = io::more;
  std::size_t went_before = 0, went_at_flush = 0; // writes of responses
  std::size_t at_start = 0;
  task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
    at_start = layer->writes.size();
    for (int i = 0; i < 20; ++i) {
      auto buf = co_await out.send_room();
      http::slice piece = buf.slice(0, 50);
      std::memset(piece.bytes().data(), 'b', 50);
      out.write(std::move(piece), i == 9 ? level : io::more);
      if (i == 9) {
        went_before = layer->writes.size() - at_start;
        if (level == io::more)
          (void)co_await out.flush();
      }
      co_await ex->yield();
      if (i == 9)
        went_at_flush = layer->writes.size() - at_start - went_before;
    }
  }
};

// /busy: a slice in each of 200 rounds of the ready tasks; at the tenth, `breaks` breaks the layer.
// Else: a slice and a flush while the connection writes, and the rounds until their own write.
struct rooms_in_a_write {
  exec::executor* ex = nullptr;
  layer_log* layer = nullptr;
  bool breaks = false;
  int rounds = 0, slices = 0, returned = 0;
  task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    const bool busy = head.target == "/busy";
    while (!busy && !layer->writing)
      co_await ex->yield();
    const std::size_t before = layer->writes.size();
    for (; slices < 200; ++slices) {
      auto buf = co_await out.send_room();
      if (!buf)
        break;
      http::slice piece = buf.slice(0, 50);
      std::memset(piece.bytes().data(), 'b', 50);
      out.write(std::move(piece));
      if (!busy)
        break;
      if (breaks && slices == 10)
        layer->broken = true;
      co_await ex->yield();
    }
    if (!busy) {
      (void)co_await out.flush();
      for (; layer->writes.size() == before && rounds < 100; ++rounds)
        co_await ex->yield();
    }
    ++returned;
  }
};

// A served connection over the layer that holds, whose client gives each stream a window of
// `window` bytes.
struct held_twin : stream_fixture<held_site, 16384> {
  explicit held_twin(std::uint32_t window = 65535, duration latency = microseconds(50)) {
    holds = true;
    h.layer = &layer;
    stream_cfg.latency = latency;
    connect();
    http2::config offers;
    offers.initial_window_size = window;
    peer.emplace(*client, http2::role::client, offers);
    st.peer = &*peer;
    start();
  }
  static task<void> sleep(exec::executor& on, duration time) { (void)co_await on.sleep_for(time); }
  void pass(duration time) { REQUIRE(run(sleep(ex, time))); }
  bool owes() const { return layer.waits_while_owed + layer.ends_while_owed != 0; }
  int empty_writes() const {
    int n = 0;
    for (const auto& each : layer.writes)
      n += each.bytes == 0;
    return n;
  }
};

} // namespace

TEST_CASE("h2 held: what was written leaves when its handler waits, without another act of it") {
  held_twin f;
  peer_stream& s = open(f.st, "GET", "/slow", 0);
  f.pass(milliseconds(5));
  CHECK_EQ(s.got, "a");
  CHECK_EQ(s.length, ""); // the head went when nobody knew it
  f.pass(milliseconds(50));
  CHECK_EQ(s.got, "ab");
  f.pass(milliseconds(50));
  CHECK_EQ(s.got, "abc");
  CHECK(!s.ended);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "abc");
  CHECK(!f.owes());
}

TEST_CASE("h2 held: a handler that returns without a wait has its length and one frame, with the "
          "end") {
  held_twin f;
  peer_stream& s = open(f.st, "GET", "/at-once", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "at once");
  CHECK_EQ(s.length, "7");
  CHECK_EQ(s.frames, 1);
}

TEST_CASE("h2 held: a write with io::write or io::flush: the connection has it when it returns") {
  for (const char* const path : {"/written", "/flushed"}) {
    held_twin f;
    f.h.said = false;
    peer_stream& s = open(f.st, "GET", path, 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK(f.h.said);
    CHECK_EQ(s.got, "now");
    CHECK_EQ(s.length, ""); // its head had gone
  }
}

TEST_CASE("h2 held: the trailers of a response whose text has gone follow it") {
  held_twin f;
  peer_stream& s = open(f.st, "GET", "/trailed", 0);
  f.pass(milliseconds(5));
  CHECK_EQ(s.got, "text");
  CHECK(!s.ended);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.trailers, "x-sum: 4\n");
  CHECK(s.ended_by_trailers);
}

TEST_CASE("h2 held: a graceful stop cuts nothing from an answer whose handler has returned") {
  held_twin f(1000, milliseconds(1));
  peer_stream& s = open(f.st, "GET", "/long", 0);
  REQUIRE(f.until([&] { return f.h.returned == 1; }));
  CHECK(s.got.size() < 79'000); // its last piece waits behind another
  f.stop.request_cancel();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 80'000u);
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("h2 held: the last word of a handler that is stopped arrives, behind what a window "
          "holds") {
  ending_fixture<held_site> f;
  f.stream_cfg.latency = milliseconds(10);
  http2::config offers;
  offers.initial_window_size = 1000;
  f.connect_apart(offers);
  f.start();
  peer_stream& s = open(f.st, "GET", "/last-word", 0);
  REQUIRE(f.until([&] { return !s.got.empty(); }));
  f.ending.request_cancel();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(f.h.said);
  CHECK(!s.reset);
  CHECK_EQ(s.got, std::string(3000, 'x') + "bye");
}

TEST_CASE("h2 held: a client that has ended its side gets what the layer below still has of its "
          "answer") {
  held_twin f;
  f.layer.keeps_writes = true;
  peer_stream& s = open(f.st, "GET", "/at-once", 0);
  f.pass(milliseconds(5));
  CHECK(!s.ended);
  CHECK(!f.layer.on_the_wire());
  (void)f.client->shutdown_write();
  REQUIRE(f.until([&] { return f.st.closed; }));
  CHECK(s.ended);
  CHECK_EQ(s.got, "at once");
  CHECK(f.layer.on_the_wire());
}

TEST_CASE("h2 held: a page without an end stops when nobody reads its body") {
  struct page {
    const char *method, *path;
    std::uint16_t status;
  };
  for (const page& each : {page{"HEAD", "/endless", 200}, page{"HEAD", "/endless-slow", 200},
                           page{"GET", "/endless-204", 204}, page{"GET", "/endless-304", 304}}) {
    held_twin f;
    peer_stream& s = open(f.st, each.method, each.path, 0);
    REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
    CHECK_EQ(s.status, each.status);
    CHECK_EQ(s.heads, 1);
    CHECK_EQ(s.got, "");
    CHECK(!s.reset);
    CHECK(!f.h.said);
    CHECK(f.h.turns < 100); // a buffer's worth at most
  }
}

TEST_CASE("h2 held: when the head is refused, what was written is dropped, and the next write "
          "says so") {
  held_twin f;
  peer_stream& s = open(f.st, "GET", "/refused", 0);
  REQUIRE(f.until([&] { return s.ended && f.h.returned == 1; }));
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.heads, 1);
  CHECK_EQ(s.got, "");
  CHECK(!f.h.said);
}

TEST_CASE("h2 held: a write after finish() says no, and adds nothing to what is on its way") {
  held_twin f(1000, milliseconds(1));
  peer_stream& s = open(f.st, "GET", "/late", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!f.h.said);
  CHECK_EQ(s.got, std::string(3000, 'x'));
  CHECK_EQ(s.trailers, "x-sum: 3000\n");
  CHECK(!s.reset);
}

TEST_CASE("h2 held: a throw gets failure_response's answer until what was written has gone, and "
          "a reset after") {
  held_twin f;
  peer_stream& at_once = open(f.st, "GET", "/throws", 0);
  peer_stream& late = open(f.st, "GET", "/throws-late", 0);
  REQUIRE(f.until([&] { return at_once.ended && late.ended; }));
  CHECK_EQ(at_once.status, 500);
  CHECK_EQ(at_once.got, "sorry");
  CHECK_EQ(late.status, 200);
  CHECK_EQ(late.got, "text");
  CHECK(late.reset);
}

TEST_CASE("h2 held: two writers of text each stay whole but where a buffer is full") {
  held_twin f(1000);
  peer_stream& s = open(f.st, "GET", "/two", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got.size(), 200'000u);
  CHECK_EQ(f.h.written, 200'000u);
  int broken = 0;
  for (std::string_view rest = s.got; !rest.empty();) {
    const std::string_view line = rest.substr(0, rest.find('\n'));
    rest.remove_prefix(line.size() + 1);
    broken += line.size() != 999 || line.find_first_not_of(line[0]) != std::string_view::npos;
  }
  CHECK(broken <= 2 * 4); // 200,000 bytes end three buffers, and each cuts a line in two
}

TEST_CASE("h2 held: a writer destroyed in line leaves its place to the next") {
  for (const char* const path : {"/left-line", "/left-first", "/left-last"}) {
    held_twin f(65535, milliseconds(1));
    peer_stream& s = open(f.st, "GET", path, 0);
    REQUIRE(f.until([&] { return s.ended; }, seconds(5))); // no write_timeout
    CHECK(f.h.caught_up);
    CHECK_EQ(f.h.written, 140'000u);
    CHECK(!s.reset);
    CHECK_EQ(std::ranges::count(s.got, 'a'), 69'999);
    CHECK_EQ(std::ranges::count(s.got, 'c'), 69'999);
  }
}

TEST_CASE("h2 held: 100 streams at once are all heard, whichever of their places they have") {
  stream_fixture<held_site, 16384, 100> f;
  f.start();
  std::vector<peer_stream*> asked;
  for (int i = 0; i < 100; ++i)
    asked.push_back(&open(f.st, "GET", "/slow", 0));
  const auto all_have = [&](std::string_view text) {
    return std::ranges::all_of(asked, [&](const peer_stream* each) { return each->got == text; });
  };
  REQUIRE(f.until([&] { return all_have("a"); }, milliseconds(5)));
  CHECK_EQ(f.resp_pool.in_use(), 0u); // a stream that waits holds no buffer
  REQUIRE(f.until([&] { return all_have("ab"); }, milliseconds(60)));
  REQUIRE(f.until([&] { return all_have("abc"); }, milliseconds(60)));
}

TEST_CASE("h2 held: bytes behind a piece that ends with its window wait for the next, and no "
          "empty write goes before them") {
  held_twin f(1000, milliseconds(1));
  peer_stream& s = open(f.st, "GET", "/behind", 0);
  f.pass(milliseconds(20));
  CHECK_EQ(s.got, std::string(2000, 'x') + std::string(500, 'y'));
  CHECK_EQ(f.empty_writes(), 0);
  for (const auto& each : f.layer.writes)
    CHECK(each.level == io::write); // nothing could go at once behind any of them
}

namespace {

// The sizes of the connection's writes while it answers `paths`, asked for together, and a PING
// before them if `ping`.
std::vector<std::size_t> writes_for(held_twin& f, std::initializer_list<const char*> paths,
                                    bool ping = false) {
  f.pass(milliseconds(1));
  const std::size_t before = f.layer.writes.size();
  if (ping) {
    const std::byte opaque[8]{};
    f.peer->used += http2::write_ping(f.peer->spare().data(), opaque, false);
  }
  std::vector<peer_stream*> asked;
  for (const char* const path : paths)
    asked.push_back(&open(f.st, "GET", path, 0));
  CHECK(
      f.until([&] { return std::ranges::all_of(asked, [](auto* each) { return each->ended; }); }));
  for (const peer_stream* each : asked) {
    CHECK(!each->reset);
    CHECK_EQ(each->got, std::string(each->got.size(), 'b'));
  }
  std::vector<std::size_t> sizes;
  for (std::size_t i = before; i < f.layer.writes.size(); ++i)
    sizes.push_back(f.layer.writes[i].bytes);
  return sizes;
}
constexpr std::size_t piece_frame = 9 + 50;

task<void> pump_until_over(pump_state& st, io::cancel_token stop, bool& over) {
  co_await pump(st, stop);
  over = true;
}

} // namespace

TEST_CASE("h2 held: the pieces of a handler that is ready again in each round go together, those "
          "of 17 rounds at most") {
  held_twin f;
  const std::vector<std::size_t> sizes = writes_for(f, {"/busy"});
  REQUIRE(sizes.size() == 3u);
  CHECK_EQ(sizes[1], 17 * piece_frame);
  CHECK_EQ(sizes[2], 6 * piece_frame + 9); // the last of 40, and the end
}

TEST_CASE("h2 held: an answer's end does not wait for the next piece of a busy stream") {
  held_twin f;
  const std::vector<std::size_t> sizes = writes_for(f, {"/busy", "/busy-short"});
  REQUIRE(sizes.size() == 4u);
  CHECK(sizes[0] < 13 * piece_frame); // both heads, five pieces of each, and one that came then
  CHECK_EQ(sizes[1], 17 * piece_frame);
  CHECK_EQ(sizes[3], 9u); // the busy one's end
}

TEST_CASE("h2 held: a flush takes along what the loop holds for the next round") {
  held_twin f;
  const std::vector<std::size_t> sizes = writes_for(f, {"/busy-flushes"});
  CHECK_EQ(f.h.went_at_flush, 1u);
  REQUIRE(sizes.size() == 3u);
  CHECK_EQ(sizes[1], 17 * piece_frame); // and the next ones wait for each other again
  held_twin beside; // a stream that brings bytes in each round changes nothing of that
  (void)writes_for(beside, {"/busy-flushes", "/busy"});
  CHECK_EQ(beside.h.went_at_flush, 1u);
}

TEST_CASE("h2 held: a flush of slices, or a slice with io::write or io::flush, takes along what "
          "the loop holds for the next round") {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    stream_fixture<busy_rooms> f;
    f.holds = true;
    f.h.layer = &f.layer;
    f.h.level = level;
    f.start();
    peer_stream& s = open(f.st, "GET", "/", 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(f.h.went_before, 0u); // nothing of the first ten had gone: the rounds were under way
    CHECK_EQ(f.h.went_at_flush, 1u);
    CHECK_EQ(s.got.size(), 20 * 50u);
  }
}

TEST_CASE("h2 held: a flush of slices while the connection writes goes with its next write, and "
          "waits for no busy stream") {
  stream_fixture<rooms_in_a_write> f;
  f.holds = true;
  f.h.layer = &f.layer;
  f.layer.slow = &f.ex;
  f.start();
  peer_stream& flushes = open(f.st, "GET", "/flushes", 0);
  peer_stream& busy = open(f.st, "GET", "/busy", 0);
  REQUIRE(f.until([&] { return flushes.ended && busy.ended; }));
  CHECK_EQ(flushes.got.size(), 50u);
  CHECK(f.h.rounds <= 2);
}

TEST_CASE("h2 held: a connection that breaks while its handlers have a round ends them at once") {
  stream_fixture<rooms_in_a_write> f;
  f.holds = true;
  f.h.layer = &f.layer;
  f.h.breaks = true;
  f.start();
  (void)open(f.st, "GET", "/busy", 0);
  REQUIRE(f.until([&] { return f.h.returned == 1; }, milliseconds(5)));
  CHECK(f.h.slices > 10);
  CHECK(f.h.slices < 10 + 20); // the write after the rounds failed
  REQUIRE(f.until([&] { return f.sstats.active == 0; }));
}

TEST_CASE("h2 held: two busy connections on one executor each have their own rounds") {
  held_twin f;
  f.pass(milliseconds(1));
  layer_log other_layer;
  other_layer.clock = &f.w;
  auto [ours, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(holding_stream(std::move(server), other_layer), f.ex,
                                     f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats,
                                     f.stop.token()));
  raw_peer other_peer(ours, http2::role::client, http2::config{});
  pump_state other;
  other.peer = &other_peer;
  bool over = false;
  f.ex.spawn(pump_until_over(other, f.pump_stop.token(), over));
  f.pass(milliseconds(1));
  const std::size_t before = f.layer.writes.size(), other_before = other_layer.writes.size();
  peer_stream& first = open(f.st, "GET", "/busy", 0);
  peer_stream& second = open(other, "GET", "/busy", 0);
  REQUIRE(f.until([&] { return first.ended && second.ended; }));
  CHECK_EQ(first.got, std::string(40 * 50, 'b'));
  CHECK_EQ(second.got, first.got);
  CHECK_EQ(f.layer.writes.size() - before, 3u); // as when each is alone
  CHECK_EQ(other_layer.writes.size() - other_before, 3u);
  const std::uint64_t resumed = f.ex.stats().resumed;
  f.pass(seconds(1));
  CHECK(f.ex.stats().resumed - resumed < 10u); // neither keeps the other awake
  f.pump_stop.request_cancel();
  f.stop.request_cancel();
  REQUIRE(f.until([&] { return over && f.sstats.active == 0; }));
}

TEST_CASE("h2 held: the answer to a PING does not wait for the next piece of a busy stream") {
  held_twin f;
  const std::vector<std::size_t> sizes = writes_for(f, {"/busy"}, true);
  REQUIRE(sizes.size() == 4u);
  CHECK(sizes[0] < 3 * piece_frame); // the PING's answer, the head and the first piece
  CHECK_EQ(sizes[1], 17 * piece_frame);
}

TEST_CASE("h2 held: streams that write in one turn share one write, and heads that find no room "
          "go with io::more before them") {
  held_twin f;
  f.pass(milliseconds(1));
  const auto before = f.layer.writes.size();
  std::vector<peer_stream*> asked;
  for (int i = 0; i < 6; ++i) // the sixth head finds no room in the output buffer
    asked.push_back(&open(f.st, "GET", "/wide", 0));
  f.pass(milliseconds(5));
  for (const peer_stream* each : asked)
    CHECK_EQ(each->got, "w");
  const std::span<const layer_log::one_write> writes = std::span(f.layer.writes).subspan(before);
  REQUIRE(writes.size() == 2u);
  CHECK(writes[0].level == io::more);
  CHECK(writes[1].level == io::write);
  CHECK(!f.owes());
}

namespace {

// Answers at once, with a head of 1,000 bytes and no body; a request with a body when it is whole.
struct heads_site {
  exec::executor* ex = nullptr;
  std::string wide = std::string(1000, 'w');
  void operator()(const http::request&, http::response& rs) { (void)rs.add_field("x-wide", wide); }
};

} // namespace

TEST_CASE("h2 held: a write that promised more is redeemed when nothing more comes") {
  int empty = 0;
  for (int count = 20; count < 40; ++count) { // at one of them DATA is what finds no room
    stream_fixture<heads_site> f;
    f.holds = true;
    f.start();
    REQUIRE(f.until([&] { return f.layer.writes.size() != 0; }));
    std::vector<peer_stream*> asked;
    for (int i = 0; i < count; ++i)
      asked.push_back(&open(f.st, "GET", "/", 0));
    peer_stream& body = open(f.st, "POST", "/", 1000);
    body.stop_at = 10; // the client waits for its answers now
    REQUIRE(f.until(
        [&] {
          for (const peer_stream* each : asked)
            if (!each->ended)
              return false;
          return true;
        },
        seconds(1)));
    CHECK_EQ(f.layer.waits_while_owed, 0);
    for (const auto& each : f.layer.writes)
      empty += each.bytes == 0;
  }
  CHECK(empty > 0);
}
