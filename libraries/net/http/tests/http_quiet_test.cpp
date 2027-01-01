// A connection that nobody asks anything gives its buffer back, and takes one when something comes
// (http::resting_handler): each way in which its wait can end, with its memory counted. The test
// plays the client and the system; what the client sends comes before the end of a read that is
// canceled, as the systems have it.
#include "one_connection.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/http/detail/lent_room.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/search.hpp>

namespace {

// Each kind of handler, which answers "done".
struct ready_h {
  duration quiet = seconds(1);
  [[nodiscard]] duration quiet_after() const noexcept { return quiet; }
  void operator()(const http::request&, http::response& rs) { (void)rs.write("done"); }
};
struct waits_h {
  exec::executor* ex = nullptr;
  duration quiet = seconds(1);
  [[nodiscard]] duration quiet_after() const noexcept { return quiet; }
  task<void> operator()(const http::request& rq, http::response& rs) {
    (void)co_await ex->sleep_for(milliseconds(1), rq.stop());
    (void)rs.write("done");
  }
};
struct streams_h {
  duration quiet = seconds(1);
  [[nodiscard]] duration quiet_after() const noexcept { return quiet; }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    out.content_length = 4;
    (void)co_await out.write(std::string_view("done"));
  }
};
struct mixes_h : waits_h {
  using waits_h::operator();
  bool streams(const http::request_head&) const noexcept { return true; }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    (void)co_await ex->sleep_for(milliseconds(1));
    (void)co_await out.write(std::string_view("done"));
  }
};
static_assert(http::resting_handler<waits_h> && !http::resting_handler<exec::executor>);

constexpr std::string_view get = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";

template <class Handler, std::size_t Buffers = 1>
struct quiet_twin : one_connection<Handler, Buffers> {
  using base = one_connection<Handler, Buffers>;
  explicit quiet_twin(std::string_view request = get) : base(request) { this->cfg.linger = {}; }
  // Whether the connection's buffer is in its pool.
  [[nodiscard]] bool gave_back() { return !this->conn_pool.try_acquire().empty(); }
  // Begun, its first request answered, and quiet since.
  void fall_quiet() {
    this->begin();
    this->run_for(milliseconds(1100));
    REQUIRE(!this->ended());
    REQUIRE(this->on.reading);
    REQUIRE(gave_back());
  }
  void comes(std::string_view text, duration then = milliseconds(5)) {
    this->on.comes = text;
    this->run_for(then);
  }
  [[nodiscard]] std::size_t answers() const {
    std::size_t n = 0;
    for (std::size_t at = 0; (at = this->on.went.find("done", at)) != std::string::npos; ++at)
      ++n;
    return n;
  }
};

// `watches`: how many reads each request cancels by itself (a streamed one's watch of the client).
template <class Handler>
void check_pauses(unsigned watches = 0) {
  quiet_twin<Handler> one;
  one.begin();
  one.run_for(milliseconds(5));
  CHECK_EQ(one.answers(), 1u);
  CHECK(!one.gave_back());
  for (std::size_t n = 2; n <= 4; ++n) {
    one.run_for(milliseconds(980));
    CHECK(!one.gave_back());
    one.run_for(milliseconds(30));
    CHECK(one.gave_back());
    const unsigned reads = one.on.reads;
    one.run_for(seconds(20)); // it waits with one read
    CHECK(one.gave_back());
    CHECK_EQ(one.on.reads, reads);
    CHECK(one.on.reading);
    one.comes(get);
    CHECK_EQ(one.answers(), n);
    CHECK(!one.gave_back());
  }
  CHECK_EQ(one.on.cancels, 3 + 4 * watches); // one for each pause
  CHECK_EQ(one.stats.timeouts, 0u);
  // A client that asks before the second is over costs nothing beside its requests.
  const unsigned reads = one.on.reads;
  for (std::size_t n = 5; n <= 9; ++n) {
    one.run_for(milliseconds(900));
    one.comes(get);
    CHECK_EQ(one.answers(), n);
  }
  CHECK_EQ(one.on.cancels, 3 + 9 * watches);
  CHECK_EQ(one.on.reads, reads + 5 * (1 + watches));
  one.stop.request_cancel();
  one.run_for(milliseconds(5));
  REQUIRE(one.ended());
  one.serving.reset();
  one.check_all_back();
}

} // namespace

TEST_CASE("http quiet: a connection that nobody asks gives its buffer back after a second, and "
          "answers the next request") {
  check_pauses<ready_h>();
  check_pauses<waits_h>();
  check_pauses<streams_h>();
  check_pauses<mixes_h>(1);
}

TEST_CASE("http quiet: a connection that never asked anything gives its buffer back too") {
  quiet_twin<ready_h> one("");
  one.fall_quiet();
  one.comes(get);
  CHECK_EQ(one.answers(), 1u);
}

TEST_CASE("http quiet: what comes at the very moment in which the buffer would go is read into "
          "it") {
  const auto each = [](auto kind) {
    quiet_twin<typename decltype(kind)::type> one;
    one.begin();
    one.run_for(milliseconds(5));
    // The time is over and the read is canceled; before the system tells of it, a request comes.
    const instant end = one.world.w.now() + milliseconds(1100);
    while (one.world.w.now() < end) {
      (void)one.world.run_until([] { return false; }, milliseconds(1));
      one.world.w.wait(one.world.w.now() + milliseconds(1));
    }
    CHECK(one.on.reading);
    one.comes(get);
    CHECK_EQ(one.answers(), 2u);
    CHECK(!one.gave_back());
  };
  each(std::type_identity<ready_h>{});
  each(std::type_identity<waits_h>{});
}

TEST_CASE("http quiet: the head of the next request is whole, whatever its size and its pieces") {
  for (const std::size_t pad : {0u, 1u, 226u, 227u, 228u, 229u, 230u, 600u, 8000u}) {
    const std::string text =
        "GET / HTTP/1.1\r\nHost: a\r\nX-Pad: " + std::string(pad, 'p') + "\r\n\r\n";
    for (const std::size_t first : {std::size_t{1}, std::size_t{100}, text.size()}) {
      quiet_twin<waits_h> one;
      one.fall_quiet();
      one.comes(std::string_view(text).substr(0, first));
      if (first < text.size()) {
        CHECK_EQ(one.answers(), 1u);
        one.comes(std::string_view(text).substr(first));
      }
      CHECK_EQ(one.answers(), 2u);
      CHECK_EQ(one.stats.bad_requests, 0u);
    }
  }
}

TEST_CASE("http quiet: a head that stops after the pause has the head's time, from its first "
          "byte") {
  quiet_twin<ready_h> one;
  one.cfg.head_timeout = seconds(3);
  one.fall_quiet();
  one.run_for(seconds(10));
  one.comes("GET / HT", milliseconds(2900));
  CHECK(!one.ended());
  CHECK(!one.gave_back()); // a request has begun: it isn't quiet
  one.run_for(milliseconds(200));
  CHECK(one.ended());
  CHECK_EQ(one.stats.timeouts, 1u);
  CHECK(one.on.went.find("HTTP/1.1 408 ") != std::string::npos);
}

TEST_CASE("http quiet: the idle time is counted from the last answer, and ends the wait without a "
          "word") {
  const auto each = [](auto kind) {
    quiet_twin<typename decltype(kind)::type> one;
    one.cfg.idle_timeout = seconds(2);
    one.fall_quiet();
    const std::size_t sent = one.on.went.size();
    one.run_for(milliseconds(880));
    CHECK(!one.ended());
    one.run_for(milliseconds(60));
    CHECK(one.ended());
    CHECK_EQ(one.on.went.size(), sent);
    CHECK_EQ(one.stats.timeouts, 0u);
    one.serving.reset();
    one.check_all_back();
  };
  each(std::type_identity<ready_h>{});
  each(std::type_identity<waits_h>{});
}

TEST_CASE("http quiet: a time of zero, or one that isn't shorter than the idle time, is never") {
  for (const duration quiet : {duration{}, seconds(-1), seconds(2), seconds(5), duration::max()}) {
    quiet_twin<waits_h> one;
    one.handler.quiet = quiet;
    one.cfg.idle_timeout = seconds(2);
    one.begin();
    one.run_for(milliseconds(1950));
    CHECK(!one.gave_back());
    CHECK_EQ(one.on.cancels, 0u);
    one.run_for(milliseconds(100));
    CHECK(one.ended());
  }
}

TEST_CASE("http quiet: the client's end, its reset and the server's stop end the wait at once") {
  for (const int act : {0, 1, 2}) {
    quiet_twin<waits_h> one;
    one.fall_quiet();
    const std::size_t sent = one.on.went.size();
    if (act == 0)
      one.on.closed = true;
    else if (act == 1)
      one.on.reset = true;
    else
      one.stop.request_cancel();
    one.run_for(milliseconds(5));
    CHECK(one.ended());
    CHECK_EQ(one.on.went.size(), sent);
    one.serving.reset();
    one.check_all_back();
  }
}

namespace {

// A stream with memory of its own (http::resting_stream), which may have a use for it.
struct asked_wire {
  keeping_wire on;
  bool can = true;
  unsigned rests = 0;
  bool beside_a_read = false; // it was told to rest while a read was under way
};
class asked_stream : public keeping_stream {
public:
  explicit asked_stream(asked_wire& of) noexcept : keeping_stream(of.on), of_(&of) {}
  [[nodiscard]] bool can_rest() const noexcept { return of_->can; }
  void rest() noexcept {
    ++of_->rests;
    of_->beside_a_read = of_->beside_a_read || of_->on.reading;
  }

private:
  asked_wire* of_;
};
static_assert(http::resting_stream<asked_stream> && !http::resting_stream<keeping_stream>);

template <class Handler>
struct asked_twin : quiet_twin<Handler> {
  asked_wire below;
  // The base's `on` stays unused: the wire is `below`'s.
  void begin() {
    below.on.comes = get;
    this->serving.emplace(http::serve_connection(
        asked_stream(below), this->world.ex, this->conn_pool, this->resp_pool, this->handler,
        this->cfg, this->stats, this->stop.token(), this->frames, this->memory));
    this->serving->handle().resume();
  }
  void run_for(duration limit) {
    const instant end = this->world.w.now() + limit;
    while (!this->ended() && this->world.w.now() < end) {
      (void)this->world.run_until([&] { return this->ended() || below.on.poll(); },
                                  milliseconds(1));
      this->world.w.wait(std::min(end, this->world.w.now() + milliseconds(1)));
    }
  }
};

template <class Handler>
void check_asked() {
  asked_twin<Handler> one;
  one.cfg.idle_timeout = seconds(10);
  one.begin();
  one.run_for(milliseconds(1100)); // it can: its read has ended first
  CHECK_EQ(one.below.rests, 1u);
  CHECK(!one.below.beside_a_read);
  CHECK(one.gave_back());
  one.below.can = false; // now it can't
  one.below.on.comes = get;
  one.run_for(milliseconds(5));
  const unsigned reads = one.below.on.reads, cancels = one.below.on.cancels;
  one.run_for(milliseconds(9900));
  CHECK_EQ(one.below.rests, 1u);
  CHECK(!one.gave_back());
  CHECK_EQ(one.below.on.reads, reads); // the read that waits was left alone
  CHECK_EQ(one.below.on.cancels, cancels);
  CHECK(!one.ended());
  one.run_for(milliseconds(120)); // the idle time still ends it
  CHECK(one.ended());
}

} // namespace

namespace {
// A stream that ends its reads by itself, as a server's does at the server's end.
struct own_end {
  keeping_wire on;
  io::cancel_source end;
};
class ends_itself : public keeping_stream {
public:
  explicit ends_itself(own_end& of) noexcept : keeping_stream(of.on), of_(&of) {}
  auto read(lease room, io::cancel_token stop = {}) {
    (void)stop; // (neither time nor stop comes first here)
    return keeping_stream::read(std::move(room), of_->end.token());
  }

private:
  own_end* of_;
};
} // namespace

TEST_CASE("http quiet: a read that its stream ended is the end, and no quiet time") {
  for (const auto at : {milliseconds(5), milliseconds(999)}) {
    quiet_twin<ready_h> one;
    own_end below;
    below.on.comes = get;
    one.serving.emplace(http::serve_connection(ends_itself(below), one.world.ex, one.conn_pool,
                                               one.resp_pool, one.handler, one.cfg, one.stats,
                                               one.stop.token(), one.frames, one.memory));
    one.serving->handle().resume();
    (void)one.world.run_until([] { return false; }, at);
    CHECK(below.on.reading);
    below.end.request_cancel();
    CHECK(below.on.poll());
    CHECK(one.ended());
    CHECK_EQ(below.on.reads, 2u);
  }
}

namespace {
// The same, with memory that it can't give back.
struct busy_end : own_end {
  unsigned rests = 0;
};
class busy_ends_itself : public ends_itself {
public:
  explicit busy_ends_itself(busy_end& of) noexcept : ends_itself(of), of_(&of) {}
  [[nodiscard]] bool can_rest() const noexcept { return false; }
  void rest() noexcept { ++of_->rests; }

private:
  busy_end* of_;
};
static_assert(http::resting_stream<busy_ends_itself>);
} // namespace

TEST_CASE("http quiet: a read that its stream ended after the quiet time, at which it couldn't "
          "rest, is the end") {
  quiet_twin<ready_h> one;
  busy_end below;
  below.on.comes = get;
  one.cfg.idle_timeout = seconds(10);
  one.serving.emplace(http::serve_connection(busy_ends_itself(below), one.world.ex, one.conn_pool,
                                             one.resp_pool, one.handler, one.cfg, one.stats,
                                             one.stop.token(), one.frames, one.memory));
  one.serving->handle().resume();
  (void)one.world.run_until([] { return false; }, milliseconds(1500));
  CHECK(below.on.reading);
  below.end.request_cancel();
  CHECK(below.on.poll());
  CHECK(one.ended());
  CHECK_EQ(below.on.reads, 2u);
  CHECK_EQ(below.rests, 0u);
}

TEST_CASE("http quiet: a stream with memory of its own is asked first, and told when no read is "
          "under way") {
  check_asked<ready_h>();
  check_asked<waits_h>();
  check_asked<streams_h>();
}

TEST_CASE("http quiet: the system may write into the small room after the connection has gone") {
  const auto each = [](auto kind) {
    quiet_twin<typename decltype(kind)::type> one;
    one.fall_quiet();
    one.serving.reset();
    REQUIRE(!one.on.kept.empty());
    CHECK_EQ(one.on.kept.capacity(), 256u);
    CHECK(one.frames.in_use() > 0);
    const auto room = one.on.kept.spare();
    std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
    one.on.kept.reset();
    one.check_all_back();
  };
  each(std::type_identity<ready_h>{});
  each(std::type_identity<waits_h>{});
}

TEST_CASE("http quiet: the pages of many quiet connections go back, in whatever order they fall "
          "quiet") {
  // 200 connections over one pool, whose slabs have four buffers; each asks once, at a time of its
  // own. In the end a few go on asking.
  simulated_world world;
  paged_buffer_pool<> conn_pool(4096), resp_pool(4096);
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  waits_h handler{&world.ex};
  io::cancel_source stop;
  constexpr std::size_t many = 200;
  const auto wires = std::make_unique<std::array<keeping_wire, many>>();
  std::vector<task<void>> serving;
  for (keeping_wire& wire : *wires) {
    serving.push_back(http::serve_connection(keeping_stream(wire), world.ex, conn_pool, resp_pool,
                                             handler, cfg, stats, stop.token(), vtr::default_frames,
                                             memory));
    serving.back().handle().resume();
  }
  const auto run_for = [&](duration limit) {
    const instant end = world.w.now() + limit;
    while (world.w.now() < end) {
      (void)world.run_until([] { return false; }, milliseconds(1));
      for (keeping_wire& wire : *wires)
        (void)wire.poll();
      world.w.wait(world.w.now() + milliseconds(1));
    }
  };
  CHECK_EQ(conn_pool.slabs().slabs, many / conn_pool.buffers_per_slab());
  for (std::size_t n = 0; n < many; ++n) { // 73 and 200 have no common divisor
    (*wires)[n * 73 % many].comes = get;
    run_for(milliseconds(3));
  }
  run_for(milliseconds(1100));
  CHECK_EQ(stats.requests, many);
  CHECK(conn_pool.slabs().slabs <= 2); // the current one and a spare (paged_buffer_pool.hpp)
  // Those that go on asking hold what they use, and their neighbors nothing.
  for (int round = 0; round < 10; ++round) {
    for (std::size_t n = 0; n < many; n += 50)
      (*wires)[n].comes = get;
    run_for(milliseconds(500));
  }
  CHECK(conn_pool.slabs().slabs <= 3);
  CHECK_EQ(stats.requests, many + 40);
  stop.request_cancel();
  run_for(seconds(2));
  for (const auto& one : serving)
    CHECK(one.handle().done());
}

namespace {

// The room's table: whoever has what, in any order, everything goes back once and nothing that
// somebody has goes back before.
void any_order(sim::trial& trial) {
  fixed_buffer_pool<1024, 1> pool;
  frame_set blocks;
  lease read; // what a read has, or had when the connection went
  bool reads = false;
  {
    lease in = pool.try_acquire();
    std::optional<http::detail::lent_room<frame_set, 256>> room(std::in_place, blocks, in);
    bool small = false; // `in` is the small room, or a read has it
    for (std::uint64_t turn = 0, turns = trial.dice().below(20); turn < turns; ++turn) {
      switch (trial.dice().below(5)) {
      case 0: // a read beside a handler
        if (!reads && !small) {
          room->reserve();
          read = room->lend();
          reads = true;
          trial.note("lent");
        }
        break;
      case 1: // it ends
        if (reads) {
          lease ended = std::exchange(read, {});
          if (small)
            in = std::move(ended);
          reads = false;
          trial.note("ended");
        }
        break;
      case 2: { // quiet
        const bool can = !reads && !small;
        if (small)
          break;
        const bool rested = room->rest();
        trial.must(rested == can, "it rests unless a read has the buffer");
        small = rested;
        trial.note("rests {}", rested);
        break;
      }
      case 3: // the read of a quiet connection
        if (small && !reads) {
          trial.must(room->resting() && in.capacity() == 256, "`in` is the small room");
          read = std::exchange(in, {});
          reads = true;
          trial.note("reads small");
        }
        break;
      default: // something came
        if (small && !reads) {
          in = pool.try_acquire();
          trial.must(!in.empty() && !room->resting(), "the buffer was in the pool");
          small = false;
          trial.note("wakes");
        }
      }
      trial.must(room->lent() == (reads || small), "lent while somebody has either");
      trial.must(pool.try_acquire().empty() != small, "the buffer is in one place");
    }
    if (trial.dice().below(2) == 0) { // the connection's end, which reads on into what it has
      room->leave();
      trial.note("leaves");
      if (!in.empty())
        std::memset(in.spare().data(), 0xee, in.tailroom());
    }
    trial.note("gone, {} {}", reads ? "a read has" : "nobody has", small ? "the small" : "it");
  }
  if (reads) {
    std::memset(read.spare().data(), 0xee, read.tailroom());
    trial.must(blocks.in_use() == 1, "the block is there for the read");
    read.reset();
  }
  trial.must(blocks.in_use() == 0 && !pool.try_acquire().empty(), "all is back");
}

} // namespace

TEST_CASE("http quiet: whoever has the room in the end, all goes back once") {
  CHECK(sim::search(5000, any_order));
}
