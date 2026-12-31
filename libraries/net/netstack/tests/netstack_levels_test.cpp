// What a TCP stream of the stack does with the write levels (decision 0293): the short writes
// of one turn leave together as it ends, a flush and an end leave before the call returns, and
// what was written with io::more waits, but never so that a writer waits for it.
#include "ipv4_test.hpp"

#include <algorithm>
#include <array>
#include <vector>
#include <vtr/exec/scope.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {

struct both_ends {
  net::tcp_listener listener;
  net::tcp_stream ours, peer;
};

net::stack_limits room_for(std::size_t connections) {
  net::stack_limits limits;
  limits.connections = connections;
  return limits;
}

// Two hosts whose stacks send without Nagle's algorithm. A write is counted by the frames that
// the first host's card was given.
struct level_network : sim_network {
  explicit level_network(std::uint32_t send_buffer = 8192, std::size_t connections = 8)
      : sim_network(1, {}, room_for(connections)) {
    tcp_config.nodelay = true;
    tcp_tx_buffer = send_buffer;
    add_host(1);
    add_host(2);
  }
  net::stack& ours() { return hosts[0]->net; }
  std::uint64_t frames() { return ours().stats().tx_frames; }
  task<void> connect(both_ends& at) {
    at.listener = hosts[1]->net.tcp_listen(80);
    co_await when_all(accept_into(at.listener, &at.peer),
                      connect_into(ours(), {addr(2), 80}, &at.ours));
    REQUIRE(at.ours.valid());
    REQUIRE(at.peer.valid());
    // Past the acknowledgments of the start, and out of the stacks' own polls.
    (void)co_await ex.sleep_for(seconds(1));
  }
};

lease letters(buffer_pool& from, std::size_t count) {
  lease some = from.try_acquire();
  REQUIRE(some);
  std::ranges::fill(some.append(static_cast<std::uint32_t>(count)), std::byte{'x'});
  return some;
}
task<void> says(net::tcp_stream& to, buffer_pool& buffers, std::size_t count, io::write_mode how) {
  const auto wrote = co_await to.write(letters(buffers, count), {}, how);
  CHECK_EQ(wrote.status.value_or(0), count);
}

// Reads until `count` bytes came or the stream ended; `ended` says which.
task<void> hears(net::tcp_stream& at, buffer_pool& buffers, std::size_t count, std::size_t& heard,
                 bool& ended) {
  while (heard < count) {
    const auto got = co_await at.read(buffers.try_acquire());
    REQUIRE(got.status.has_value());
    heard += *got.status;
    ended = *got.status == 0;
    if (ended)
      co_return;
  }
}

} // namespace

namespace {
task<void> writes_three(level_network& on, both_ends& at, io::write_mode last,
                        std::array<std::uint64_t, 2>& frames) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  const std::uint64_t before = on.frames();
  co_await says(at.ours, buffers, 100, io::write);
  co_await says(at.ours, buffers, 100, io::write);
  co_await says(at.ours, buffers, 100, last);
  frames[0] = on.frames() - before;
  (void)co_await on.ex.sleep_for(microseconds(1));
  frames[1] = on.frames() - before;
}
} // namespace

TEST_CASE("netstack levels: the short writes of one turn leave in one segment as it ends") {
  level_network on;
  both_ends at;
  std::array<std::uint64_t, 2> frames{};
  REQUIRE(on.run(writes_three(on, at, io::write, frames)));
  CHECK_EQ(frames[0], 0u);
  CHECK_EQ(frames[1], 1u);
}

TEST_CASE("netstack levels: a flush leaves before it returns, with what the turn held") {
  level_network on;
  both_ends at;
  std::array<std::uint64_t, 2> frames{};
  REQUIRE(on.run(writes_three(on, at, io::flush, frames)));
  CHECK_EQ(frames[0], 1u);
  CHECK_EQ(frames[1], 1u); // and nothing is left for the turn's end
}

namespace {
task<void> writes_alone(level_network& on, both_ends& at, bool& due, std::uint64_t& frames,
                        duration& later) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  const std::uint64_t before = on.frames();
  const instant then = on.w.now();
  co_await says(at.ours, buffers, 100, io::write); // from the executor, not from a poll
  due = on.ours().next_deadline() <= on.w.now();
  on.ours().poll();
  frames = on.frames() - before;
  later = on.w.now() - then;
}
} // namespace

TEST_CASE("netstack levels: a lone write outside a poll makes the next one due, and leaves in it") {
  level_network on;
  both_ends at;
  bool due = false;
  std::uint64_t frames = 0;
  duration later = seconds(1);
  REQUIRE(on.run(writes_alone(on, at, due, frames, later)));
  CHECK(due);
  CHECK_EQ(frames, 1u);
  CHECK_EQ(later.ns, 0);
}

namespace {
enum class redeemed { by_write, by_nothing_more, by_flush, by_end, by_shutdown, by_close };

task<void> promises(level_network& on, both_ends& at, redeemed how, std::uint64_t& held,
                    std::uint64_t& inline_after, std::size_t& heard, bool& ended) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  const std::uint64_t before = on.frames();
  co_await says(at.ours, buffers, 100, io::more);
  (void)co_await on.ex.sleep_for(seconds(10));
  held = on.frames() - before;
  switch (how) {
  case redeemed::by_write:
    co_await says(at.ours, buffers, 100, io::write);
    break;
  case redeemed::by_nothing_more:
    co_await says(at.ours, buffers, 0, io::write);
    break;
  case redeemed::by_flush:
    co_await says(at.ours, buffers, 0, io::flush);
    break;
  case redeemed::by_end:
    co_await says(at.ours, buffers, 100, io::more | io::end);
    break;
  case redeemed::by_shutdown:
    at.ours.shutdown_write();
    break;
  case redeemed::by_close:
    at.ours.close();
    break;
  }
  inline_after = on.frames() - before;
  const bool ends = how >= redeemed::by_end;
  const std::size_t all = how == redeemed::by_write || how == redeemed::by_end ? 200 : 100;
  co_await hears(at.peer, buffers, all + (ends ? 1 : 0), heard, ended);
  CHECK_EQ(heard, all);
  CHECK_EQ(ended, ends);
}
} // namespace

TEST_CASE("netstack levels: io::more waits without a timer, and each other call lets it go") {
  for (const redeemed how : {redeemed::by_write, redeemed::by_nothing_more, redeemed::by_flush,
                             redeemed::by_end, redeemed::by_shutdown, redeemed::by_close}) {
    level_network on;
    both_ends at;
    std::uint64_t held = 1, inline_after = 0;
    std::size_t heard = 0;
    bool ended = false;
    REQUIRE(on.run(promises(on, at, how, held, inline_after, heard, ended)));
    CHECK_EQ(held, 0u);
    // A write waits for its turn's end; the others go at once, the FIN with the bytes.
    CHECK_EQ(inline_after, how <= redeemed::by_nothing_more ? 0u : 1u);
  }
}

namespace {
task<void> aborts(level_network& on, both_ends& at, bool& reset, std::size_t& heard) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  co_await says(at.ours, buffers, 100, io::more);
  at.ours.abort();
  try {
    bool ended = false;
    co_await hears(at.peer, buffers, 1, heard, ended);
  } catch (const connection_failure& failed) {
    reset = failed.code() == io::error::connection_reset;
  }
}
} // namespace

TEST_CASE("netstack levels: an abort drops what was promised") {
  level_network on;
  both_ends at;
  bool reset = false;
  std::size_t heard = 0;
  REQUIRE(on.run(aborts(on, at, reset, heard)));
  CHECK(reset);
  CHECK_EQ(heard, 0u);
}

namespace {
constexpr std::size_t whole = 210'000;

// `piece` bytes at a time until `whole` are written.
task<void> streams(level_network& on, both_ends& at, bool owned, std::size_t piece,
                   io::write_mode how, bool& written) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  std::size_t heard = 0;
  bool ended = false;
  co_await when_all(
      [](net::tcp_stream& to, buffer_pool& from, bool lends, std::size_t each, io::write_mode level,
         bool& done) -> task<void> {
        for (std::size_t sent = 0; sent < whole; sent += each) {
          if (lends)
            (void)co_await to.write_owned(letters(from, each), {}, level);
          else
            (void)co_await io::write_all(to, letters(from, each), {}, level);
        }
        done = true; // nothing redeems the last ones but the close
        to.close();
      }(at.ours, buffers, owned, piece, how, written),
      hears(at.peer, buffers, whole + 1, heard, ended));
  CHECK_EQ(heard, whole);
  CHECK(ended);
}
} // namespace

namespace {
// How long a stream of `piece` bytes at a time takes on the clock of the simulation.
duration streamed(std::uint32_t send_buffer, bool owned, std::size_t piece, io::write_mode how) {
  level_network on(send_buffer);
  both_ends at;
  bool written = false;
  const instant began = on.w.now();
  REQUIRE(on.run(streams(on, at, owned, piece, how, written), seconds(60)));
  CHECK(written);
  return on.w.now() - began - seconds(1); // connect()'s pause
}
} // namespace

TEST_CASE("netstack levels: a stream of short writes takes no longer for being held") {
  // Against the same stream with io::flush, which holds nothing. A send buffer of fewer than
  // four segments is where joined bytes would wait for the peer's delayed acknowledgment (40
  // ms) at each filling: up to 500 times as long. In a larger one, what is held costs at most
  // a frame's time now and then, on a line whose round trip is a few frames' time.
  for (const std::uint32_t send_buffer : {2048u, 2920u, 4096u, 5000u, 5840u, 8192u, 16384u})
    for (const std::size_t piece : {100u, 300u, 700u, 1000u, 1400u})
      for (const bool owned : {false, true}) {
        const duration flushed = streamed(send_buffer, owned, piece, io::flush);
        for (const io::write_level level : {io::write, io::more}) {
          const duration took = streamed(send_buffer, owned, piece, level);
          if (send_buffer < 4 * 1460)
            CHECK_EQ(took.ns, flushed.ns);
          else
            CHECK((took.ns <= flushed.ns + flushed.ns / 2));
        }
      }
}

namespace {
// A card in front of the first host's: refuses while `full`, and keeps the size of each frame
// that it takes.
struct watched_card {
  explicit watched_card(net::stack& at)
      : on(&at), next(at.swap_transmitter({&watched_card::take, this})) {}
  watched_card(const watched_card&) = delete;
  watched_card& operator=(const watched_card&) = delete;
  ~watched_card() { (void)on->swap_transmitter(next); }
  static io::result<void> take(void* ctx, vtr::lease frame, std::uint32_t segment_size) noexcept {
    auto& self = *static_cast<watched_card*>(ctx);
    if (self.full)
      return std::unexpected(io::error::no_buffer_space);
    self.sizes.push_back(frame.size());
    if (std::exchange(self.loses, false))
      return {};
    return self.next.fn(self.next.ctx, std::move(frame), segment_size);
  }
  net::stack* on;
  net::stack::transmitter next;
  bool full = false;
  bool loses = false; // the next frame is taken and never arrives
  std::vector<std::size_t> sizes;
};
constexpr std::size_t tcp_data = 100; // what any frame with a write of these tests exceeds

// Two owned writes of three segments and a tail each. When the second begins nothing is on its
// way any more, so no acknowledgment comes that could let the first one's tail go.
task<void> lends_twice(level_network& on, both_ends& at, buffer_pool& buffers, bool& written) {
  co_await on.connect(at);
  for (int i = 0; i < 2; ++i) {
    (void)co_await at.ours.write_owned(letters(buffers, 5000), {}, io::more);
    (void)co_await on.ex.sleep_for(seconds(1));
  }
  written = true;
}
} // namespace

TEST_CASE("netstack levels: a promised tail doesn't keep out the owned write that follows it") {
  paged_buffer_pool<> buffers(8192); // first: the stack holds two of its leases to the end
  level_network on(32768);
  both_ends at;
  bool written = false;
  CHECK(on.run(lends_twice(on, at, buffers, written), seconds(30)));
  CHECK(written);
}

namespace {
struct refused_turn {
  std::uint64_t blocked = 0;
  std::vector<std::size_t> sizes; // of the frames that the card took afterwards
  bool idle = false;              // nothing is due once the connections are gone
};
// A slot goes from the turn's list to the blocked ones and is written to again there. The card
// then takes frames again (`recovers`), or the connection is aborted while it is refused.
task<void> meets_a_full_card(level_network& on, both_ends& at, bool recovers, refused_turn& saw) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  watched_card card(on.ours());
  both_ends other;
  other.listener = on.hosts[1]->net.tcp_listen(81);
  co_await when_all(accept_into(other.listener, &other.peer),
                    connect_into(on.ours(), {addr(2), 81}, &other.ours));
  (void)co_await on.ex.sleep_for(seconds(1));
  card.sizes.clear();
  card.full = true;
  const std::uint64_t before = on.ours().stats().tcp_output_blocked;
  co_await says(other.ours, buffers, 100, io::write); // stays in the turn beside it
  co_await says(at.ours, buffers, 100, io::write);
  co_await says(at.ours, buffers, 1460, io::write); // fills a segment, which is refused
  saw.blocked = on.ours().stats().tcp_output_blocked - before;
  co_await says(at.ours, buffers, 100, io::write);
  co_await says(at.ours, buffers, 100, io::more);
  if (!recovers)
    at.ours.abort();
  card.full = false;
  (void)co_await on.ex.sleep_for(seconds(5));
  saw.sizes = card.sizes;
  std::size_t heard = 0;
  bool ended = false;
  co_await hears(other.peer, buffers, 100, heard, ended);
  if (recovers)
    co_await hears(at.peer, buffers, 100 + 1760, heard, ended);
  CHECK_EQ(heard, recovers ? 1860u : 100u);
  at.ours.abort();
  other.ours.abort();
  (void)co_await on.ex.sleep_for(seconds(200)); // past every timer of the connections
  saw.idle = on.ours().next_deadline() > on.w.now();
  on.ours().swap_transmitter(card.next);
}
} // namespace

TEST_CASE("netstack levels: a card that refuses in the middle of a turn gets all of it later") {
  level_network on;
  both_ends at;
  refused_turn saw;
  REQUIRE(on.run(meets_a_full_card(on, at, true, saw)));
  CHECK_EQ(saw.blocked, 1u);
  // The four writes in a full segment (perhaps probed for once more: the line's round trip is
  // short and the peer's acknowledgment delayed) and one of some 300 bytes, the promise too;
  // and the other connection's 100 bytes.
  const auto between = [&saw](std::size_t least, std::size_t most) {
    return std::ranges::count_if(saw.sizes,
                                 [=](std::size_t size) { return size >= least && size < most; });
  };
  CHECK(between(1460, 2000) >= 1);
  CHECK_EQ(between(300, 400), 1);
  CHECK_EQ(between(tcp_data, 200), 1);
  CHECK(saw.idle);
}

TEST_CASE("netstack levels: a connection aborted while its turn is refused leaves both lists") {
  level_network on;
  both_ends at;
  refused_turn saw;
  REQUIRE(on.run(meets_a_full_card(on, at, false, saw)));
  CHECK_EQ(saw.blocked, 1u);
  CHECK_EQ(std::ranges::count_if(saw.sizes, [](std::size_t size) { return size > tcp_data; }), 1);
  CHECK(saw.idle);
}

namespace {
task<void> aborts_in_turn(level_network& on, both_ends& at, bool& due) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  co_await says(at.ours, buffers, 100, io::write);
  at.ours.abort();
  due = on.ours().next_deadline() <= on.w.now();
}
} // namespace

TEST_CASE("netstack levels: a connection aborted in its turn leaves nothing due") {
  level_network on;
  both_ends at;
  bool due = true;
  REQUIRE(on.run(aborts_in_turn(on, at, due)));
  CHECK(!due);
}

namespace {
// What the peer sent and nobody read when the stream was closed.
enum class unread : std::uint8_t { a_request, behind_a_gap };

// 100 bytes with `last`, then the end of the stream, in one turn and with input unread. `sizes`
// is what our card got from then on.
task<void> answers_unread(level_network& on, both_ends& at, unread what, bool aborts,
                          io::write_level last, std::vector<std::size_t>& sizes) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  watched_card theirs(on.hosts[1]->net);
  theirs.loses = what == unread::behind_a_gap;
  co_await says(at.peer, buffers, 100, io::flush);
  if (what == unread::behind_a_gap)
    co_await says(at.peer, buffers, 100, io::flush);
  theirs.full = true; // what was lost doesn't go again
  (void)co_await on.ex.sleep_for(milliseconds(1));
  watched_card card(on.ours());
  co_await says(at.ours, buffers, 100, last);
  if (aborts)
    at.ours.abort();
  else
    at.ours.close();
  sizes = card.sizes;
}
std::vector<std::size_t> sent_with_unread(unread what, bool aborts, io::write_level last) {
  level_network on;
  both_ends at;
  std::vector<std::size_t> sizes;
  REQUIRE(on.run(answers_unread(on, at, what, aborts, last, sizes)));
  return sizes;
}
} // namespace

TEST_CASE("netstack levels: what waits goes before the reset of a close with input unread") {
  for (const unread what : {unread::a_request, unread::behind_a_gap})
    for (const io::write_level last : {io::write, io::more}) {
      const auto sizes = sent_with_unread(what, false, last);
      REQUIRE(sizes.size() == 2);
      CHECK(sizes[0] > tcp_data);
      CHECK(sizes[1] < tcp_data); // the reset
    }
  CHECK_EQ(sent_with_unread(unread::a_request, true, io::write).size(), 1u); // an abort's only
}

namespace {
// With a request unread and 100 bytes on their way, which nobody acknowledges: 100 bytes more,
// which Nagle's algorithm keeps past the turn's end, and a close. `sizes[0]` is what our card got
// before the close, `sizes[1]` what the close sent.
task<void> closes_behind_nagle(level_network& on, both_ends& at,
                               std::array<std::vector<std::size_t>, 2>& sizes) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  at.ours.set_nodelay(false);
  co_await says(at.peer, buffers, 100, io::flush);
  (void)co_await on.ex.sleep_for(milliseconds(1));
  watched_card theirs(on.hosts[1]->net);
  theirs.full = true;
  watched_card card(on.ours());
  co_await says(at.ours, buffers, 100, io::flush);
  co_await says(at.ours, buffers, 100, io::write);
  (void)co_await on.ex.sleep_for(microseconds(1));
  sizes[0] = std::exchange(card.sizes, {});
  at.ours.close();
  sizes[1] = card.sizes;
}

// The same close with no byte on its way and a card that refuses: `later` is what the card gets
// once it takes frames again.
task<void> closes_at_a_full_card(level_network& on, both_ends& at, std::vector<std::size_t>& later,
                                 std::size_t& connections) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  co_await says(at.peer, buffers, 100, io::flush);
  (void)co_await on.ex.sleep_for(seconds(1));
  watched_card card(on.ours());
  card.full = true;
  co_await says(at.ours, buffers, 100, io::write);
  at.ours.close();
  card.full = false;
  (void)co_await on.ex.sleep_for(seconds(5));
  later = card.sizes;
  connections = on.ours().connections_in_use();
}
} // namespace

TEST_CASE("netstack levels: a close with input unread sends what Nagle's algorithm kept back") {
  level_network on;
  both_ends at;
  std::array<std::vector<std::size_t>, 2> sizes;
  REQUIRE(on.run(closes_behind_nagle(on, at, sizes)));
  CHECK_EQ(sizes[0].size(), 1u); // Nagle keeps the second 100
  REQUIRE(sizes[1].size() == 2);
  CHECK(sizes[1][0] > tcp_data);
  CHECK(sizes[1][1] < tcp_data); // the reset
}

TEST_CASE("netstack levels: a close with input unread at a card that refuses says nothing, and "
          "the connection is gone") {
  level_network on;
  both_ends at;
  std::vector<std::size_t> later;
  std::size_t connections = 1;
  REQUIRE(on.run(closes_at_a_full_card(on, at, later, connections)));
  CHECK(later.empty());
  CHECK_EQ(connections, 0u);
}

namespace {
// What a connection says of 100 bytes just written: held for the turn's end, but not while it
// waits for the card, which refused another connection's frame.
task<void> writes_behind_a_refusal(level_network& on, both_ends& at, std::array<bool, 2>& held,
                                   std::vector<std::size_t>& later) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  both_ends other;
  other.listener = on.hosts[1]->net.tcp_listen(81);
  co_await when_all(accept_into(other.listener, &other.peer),
                    connect_into(on.ours(), {addr(2), 81}, &other.ours));
  co_await says(at.ours, buffers, 100, io::write);
  held[0] = at.ours.send_marks().value().held;
  (void)co_await on.ex.sleep_for(seconds(1));
  watched_card card(on.ours());
  card.full = true;
  co_await says(other.ours, buffers, 100, io::flush); // refused
  co_await says(at.peer, buffers, 100, io::flush);    // its acknowledgment is refused as well
  (void)co_await on.ex.sleep_for(milliseconds(100));
  co_await says(at.ours, buffers, 100, io::write);
  held[1] = at.ours.send_marks().value().held;
  card.full = false;
  (void)co_await on.ex.sleep_for(seconds(5));
  later = card.sizes;
  on.ours().swap_transmitter(card.next);
}
} // namespace

TEST_CASE("netstack levels: what waits for a card that refuses isn't said to wait for the turn") {
  level_network on;
  both_ends at;
  std::array<bool, 2> held{};
  std::vector<std::size_t> later;
  REQUIRE(on.run(writes_behind_a_refusal(on, at, held, later)));
  CHECK(held[0]);
  CHECK(!held[1]);
  CHECK_EQ(std::ranges::count_if(later, [](std::size_t size) { return size > tcp_data; }), 2);
}

namespace {
// Answers everybody that it has no room.
struct refuses_all {
  buffer_pool* buffers;
  io::accept_gate* door;
  std::uint64_t* errors;
  io::admission admit(net::tcp_stream&, io::cancel_token) {
    return {.taken = false, .reply = letters(*buffers, 100)};
  }
  io::accept_gate& gate() noexcept { return *door; }
  std::uint64_t& accept_errors() noexcept { return *errors; }
  [[nodiscard]] std::uint64_t active() const noexcept { return 0; }
  [[nodiscard]] duration backoff() const noexcept { return milliseconds(100); }
  [[nodiscard]] duration reply_timeout() const noexcept { return seconds(1); }
};
task<void> stops_soon(level_network& on, io::cancel_source& stop) {
  (void)co_await on.ex.sleep_for(milliseconds(1));
  stop.request_cancel();
}

// The client's request is there before the server accepts.
task<void> asks_the_busy(level_network& on, both_ends& at, std::vector<std::size_t>& sizes) {
  paged_buffer_pool<> buffers(2048);
  io::cancel_source stop;
  auto door = on.ours().tcp_listen(80);
  co_await connect_into(on.hosts[1]->net, {addr(1), 80}, &at.peer);
  co_await says(at.peer, buffers, 100, io::flush);
  (void)co_await on.ex.sleep_for(seconds(1));
  watched_card card(on.ours());
  io::accept_gate gate;
  std::uint64_t errors = 0;
  co_await when_all(
      io::accept_loop(door, on.ex, refuses_all{&buffers, &gate, &errors}, stop.token()),
      stops_soon(on, stop));
  sizes = card.sizes;
}
} // namespace

TEST_CASE("netstack levels: an accept loop's refusal reaches a client whose request is unread") {
  level_network on;
  both_ends at;
  std::vector<std::size_t> sizes;
  REQUIRE(on.run(asks_the_busy(on, at, sizes)));
  REQUIRE(sizes.size() == 2);
  CHECK(sizes[0] > tcp_data);
  CHECK(sizes[1] < tcp_data);
}

namespace {
task<void> ends_after_a_part(level_network& on, both_ends& at, std::size_t& taken,
                             std::size_t& heard) {
  paged_buffer_pool<> buffers(16384);
  co_await on.connect(at);
  const auto wrote = co_await at.ours.write(letters(buffers, 10'000), {}, io::more | io::end);
  taken = wrote.status.value_or(0);
  bool ended = false;
  co_await hears(at.peer, buffers, taken, heard, ended);
}
} // namespace

TEST_CASE("netstack levels: the part that an ending write with io::more took doesn't wait") {
  level_network on;
  both_ends at;
  std::size_t taken = 0, heard = 0;
  CHECK(on.run(ends_after_a_part(on, at, taken, heard)));
  CHECK_EQ(taken, 8192u); // the send buffer: five full segments and a tail
  CHECK_EQ(heard, taken);
}

namespace {
task<void> writes_when_a_timer_is_due(level_network& on, both_ends& at, both_ends& other,
                                      std::vector<std::size_t>& sizes) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  other.listener = on.hosts[1]->net.tcp_listen(81);
  co_await when_all(accept_into(other.listener, &other.peer),
                    connect_into(on.ours(), {addr(2), 81}, &other.ours));
  (void)co_await on.ex.sleep_for(seconds(1));
  co_await says(other.peer, buffers, 100, io::flush);
  (void)co_await on.ex.sleep_for(milliseconds(1)); // it came, and its acknowledgment is delayed
  watched_card card(on.ours());
  (void)co_await on.ex.sleep_for(on.ours().next_deadline() - on.w.now());
  co_await says(at.ours, buffers, 100, io::write);
  on.ours().poll();
  sizes = card.sizes;
  on.ours().swap_transmitter(card.next);
}
} // namespace

TEST_CASE("netstack levels: what was written outside a poll goes before the timers of the next") {
  level_network on;
  both_ends at, other;
  std::vector<std::size_t> sizes;
  REQUIRE(on.run(writes_when_a_timer_is_due(on, at, other, sizes)));
  REQUIRE(sizes.size() == 2);
  CHECK(sizes[0] > tcp_data);
  CHECK(sizes[1] < tcp_data); // the other connection's delayed acknowledgment
}

namespace {
struct crowd {
  static constexpr std::size_t size = 150; // over two turns of a batch
  std::array<both_ends, size> all;
  io::cancel_source stop;
  std::size_t resumed = 0;
  std::array<std::uint64_t, size> frames{}; // sent when each was resumed
  std::uint64_t sent = 0;                   // when the poll that resumed them returned
};
task<void> answers_when_canceled(level_network& on, crowd& many, both_ends& at,
                                 buffer_pool& buffers, std::uint64_t before) {
  const auto got = co_await at.ours.read(buffers.try_acquire(), many.stop.token());
  CHECK(got.status == std::unexpected(io::error::canceled));
  many.frames[many.resumed++] = on.frames() - before;
  co_await says(at.ours, buffers, 100, io::write);
}
task<void> wakes_a_crowd(level_network& on, crowd& many) {
  paged_buffer_pool<> buffers(2048);
  net::tcp_listener door = on.hosts[1]->net.tcp_listen(80);
  for (both_ends& at : many.all)
    co_await when_all(accept_into(door, &at.peer),
                      connect_into(on.ours(), {addr(2), 80}, &at.ours));
  (void)co_await on.ex.sleep_for(seconds(1));
  exec::task_scope scope(on.ex);
  const std::uint64_t before = on.frames();
  for (both_ends& at : many.all)
    scope.spawn(answers_when_canceled(on, many, at, buffers, before));
  many.stop.request_cancel(); // all of them are woken for one poll
  on.ours().poll();
  many.sent = on.frames() - before;
  co_await scope.join();
}
} // namespace

TEST_CASE("netstack levels: a long batch of wakeups sends its first answers before its last") {
  level_network on(8192, crowd::size);
  crowd many;
  REQUIRE(on.run(wakes_a_crowd(on, many)));
  REQUIRE(many.resumed == crowd::size);
  CHECK_EQ(many.frames[63], 0u);
  CHECK_EQ(many.frames[64], 64u);
  CHECK_EQ(many.frames[127], 64u);
  CHECK_EQ(many.frames[128], 128u);
  CHECK_EQ(many.sent, crowd::size);
}

namespace {
task<void> promises_without_frames(level_network& on, both_ends& at, std::uint64_t& blocked) {
  paged_buffer_pool<> buffers(2048);
  co_await on.connect(at);
  auto& host = *on.hosts[0];
  host.pages.fail_after = 0;
  std::vector<lease> held;
  for (lease frame = host.tx.try_acquire(); frame; frame = host.tx.try_acquire())
    held.push_back(std::move(frame));
  co_await says(at.ours, buffers, 100, io::more);
  co_await says(at.ours, buffers, 100, io::write);
  blocked = on.ours().stats().tcp_output_blocked;
  host.pages.recover();
}
} // namespace

TEST_CASE("netstack levels: a write that sends nothing yet needs no frame") {
  level_network on;
  both_ends at;
  std::uint64_t blocked = 1;
  REQUIRE(on.run(promises_without_frames(on, at, blocked)));
  CHECK_EQ(blocked, 0u);
}

namespace {
task<void> flushes_too_much(level_network& on, both_ends& at, std::size_t& taken,
                            std::size_t& heard) {
  paged_buffer_pool<> buffers(16384);
  co_await on.connect(at);
  const auto wrote = co_await at.ours.write(letters(buffers, 10'000), {}, io::flush);
  taken = wrote.status.value_or(0);
  bool ended = false;
  co_await hears(at.peer, buffers, taken, heard, ended);
}
} // namespace

TEST_CASE("netstack levels: a flush taken in part leaves with its turn") {
  level_network on;
  both_ends at;
  std::size_t taken = 0, heard = 0;
  REQUIRE(on.run(flushes_too_much(on, at, taken, heard)));
  CHECK_EQ(taken, 8192u); // the send buffer: five full segments and a tail
  CHECK_EQ(heard, taken);
}

TEST_CASE("netstack levels: what a first run() wrote last leaves in the next one") {
  level_network on;
  both_ends at;
  paged_buffer_pool<> buffers(2048);
  REQUIRE(on.run(on.connect(at)));
  const std::uint64_t before = on.frames();
  REQUIRE(on.run(says(at.ours, buffers, 100, io::write)));
  std::size_t heard = 0;
  bool ended = false;
  REQUIRE(on.run(hears(at.peer, buffers, 100, heard, ended)));
  CHECK_EQ(heard, 100u);
  CHECK_EQ(on.frames() - before, 1u);
}
