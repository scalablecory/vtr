// What a TCP stream of the stack does with the write levels (decision 0293): the short writes
// of one turn leave together as it ends, a flush and an end leave before the call returns, and
// what was written with io::more waits, but never so that a writer waits for it.
#include "ipv4_test.hpp"

#include <algorithm>
#include <array>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {

struct both_ends {
  net::tcp_listener listener;
  net::tcp_stream ours, peer;
};

// Two hosts whose stacks send without Nagle's algorithm. A write is counted by the frames that
// the first host's card was given.
struct level_network : sim_network {
  explicit level_network(std::uint32_t send_buffer = 8192) {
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
