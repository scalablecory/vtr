// i2s/stream.hpp on the simulated controller: every frame reaches the far end once, in order and
// in every width of sample; a function that is late hears of the gap; each way a stream ends;
// what is refused before it begins.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/exec/run.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/i2s/stream.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using i2s::error;
using i2s::stereo;
using time::milliseconds;

namespace {

// Hears what is played, and sends frames that count up: left n, right -n, in the wire's bits.
struct far_end final : i2s::sim::sink, i2s::sim::source {
  std::vector<stereo> played;
  std::uint64_t silent = 0;
  std::int32_t sent = 0;
  void frame(std::span<const std::int32_t> samples) noexcept override {
    played.push_back({samples[0], samples[1]});
  }
  void silence(std::uint64_t frames) noexcept override { silent += frames; }
  void frame(std::span<std::int32_t> samples) noexcept override {
    ++sent;
    samples[0] = sent;
    samples[1] = -sent;
  }
};

constexpr i2s::stream_config bits16{.frame_rate = 48'000, .sample_bits = 16};
constexpr std::size_t twenty_ms = i2s::bytes_for(milliseconds(20), bits16);

struct bench {
  std::array<std::byte, twenty_ms * 2> bytes; // outlives the controller that uses it
  far_end far;
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  i2s::sim::controller<>::port port;
  io::cancel_source stop;
  std::span<std::byte> memory{std::span(bytes).first(twenty_ms)};

  explicit bench(const i2s::stream_config& form = bits16) {
    controller.connect(&far, &far);
    auto opened = controller.open(form);
    REQUIRE(opened.has_value());
    port = std::move(*opened);
  }
  template <class T>
  T run(task<T> work) {
    world.after(milliseconds(2000), [this, run = runs] {
      if (run != runs)
        return; // that one ended long ago
      stuck = true;
      port.stop();
    });
    T got = exec::run(time, std::move(work), world, controller);
    ++runs;
    CHECK(!stuck); // what goes on for ever is ended by the stop above
    return got;
  }
  int runs = 0;
  bool stuck = false;
  // As if the program had done something else for a while.
  void busy(int ms) { controller.advance_to(controller.now() + milliseconds(ms)); }
};

// A count in 32-bit full scale for samples of `bits` bits, in which it wraps, and as the wire
// has it.
std::int32_t scaled(std::int32_t count, int bits) {
  return static_cast<std::int32_t>(static_cast<std::uint32_t>(count) << (32 - bits));
}
std::int32_t wired(std::int32_t count, int bits) { return scaled(count, bits) >> (32 - bits); }

// Frames that count up.
struct counting {
  int bits;
  std::int32_t next = 0;
  void operator()(i2s::frames block) {
    for (stereo& frame : block) {
      ++next;
      frame = {scaled(next, bits), scaled(-next, bits)};
    }
  }
};

// Whether the task threw a std::runtime_error, seen where a program would see it.
task<bool> throws(task<error> work) {
  try {
    (void)co_await std::move(work);
  } catch (const std::runtime_error&) {
    co_return true;
  }
  co_return false;
}

// Silence for `ms` milliseconds.
task<error> silence(bench& b, int ms) {
  co_return co_await io::within(b.time, milliseconds(ms), [&b](io::cancel_token stop) {
    return i2s::play(b.port, b.memory, [](i2s::frames) {}, stop);
  });
}

// Runs two sounds at once.
task<std::pair<error, error>> both(task<error> one, task<error> other) {
  const auto [first, second] = co_await when_all(std::move(one), std::move(other));
  co_return std::pair(first, second);
}

// Silence, or a recording that nobody looks at, begun again at once whenever it ends, up to a
// hundred times or until it is canceled.
task<error> plays_again(bench& b, int& out_begun) {
  error end = error::stopped;
  while (end != error::canceled && ++out_begun < 100)
    end = co_await i2s::play(b.port, b.memory, [](i2s::frames) {}, b.stop.token());
  co_return end;
}
task<error> records_again(bench& b, int& out_begun) {
  const std::span<std::byte> memory = std::span(b.bytes).last(twenty_ms);
  error end = error::stopped;
  while (end != error::canceled && ++out_begun < 100)
    end = co_await i2s::record(b.port, memory, [](i2s::heard) {}, b.stop.token());
  co_return end;
}

// One frame of the program's own.
task<error> writes_a_frame(bench& b, std::span<std::byte, 4> memory) {
  vtr::lease one = vtr::lease::borrow(memory);
  (void)one.append(4);
  const i2s::completion done = co_await b.port.write(std::move(one));
  co_return done.status.error_or(error{});
}

// Runs `sound` when as many writes wait for the port as it takes, and returns its end.
task<error> behind_a_full_queue(bench& b, task<error> sound) {
  static_assert(i2s::sim::controller<>::queue_depth == 8);
  std::array<std::array<std::byte, 4>, 8> own{};
  const auto ends = co_await when_all(
      writes_a_frame(b, own[0]), writes_a_frame(b, own[1]), writes_a_frame(b, own[2]),
      writes_a_frame(b, own[3]), writes_a_frame(b, own[4]), writes_a_frame(b, own[5]),
      writes_a_frame(b, own[6]), writes_a_frame(b, own[7]), std::move(sound));
  co_return std::get<8>(ends);
}

} // namespace

TEST_CASE("i2s stream: what is played reaches the far end once, in order, in every width") {
  for (const int bits : {8, 16, 20, 24, 32}) {
    bench b({.frame_rate = 48'000, .sample_bits = static_cast<std::uint8_t>(bits)});
    b.world.after(milliseconds(95), [&b] { b.stop.request_cancel(); });
    counting count{.bits = bits};
    CHECK_EQ(b.run(i2s::play(b.port, b.memory, std::ref(count), b.stop.token())), error::canceled);
    REQUIRE(b.far.played.size() > 4000);
    std::int32_t wrong = 0, at = 0;
    for (const stereo& frame : b.far.played) {
      ++at;
      wrong += frame == stereo{wired(at, bits), wired(-at, bits)} ? 0 : 1;
    }
    CHECK_EQ(wrong, 0);
    CHECK_EQ(b.far.silent, 0u);
    CHECK_EQ(b.controller.in_flight(), 0u);
  }
}

TEST_CASE("i2s stream: what is heard is shown once, in order, in 32-bit full scale") {
  for (const int bits : {8, 16, 20, 24, 32}) {
    bench b({.frame_rate = 48'000, .sample_bits = static_cast<std::uint8_t>(bits)});
    b.world.after(milliseconds(95), [&b] { b.stop.request_cancel(); });
    std::int32_t wrong = 0, at = 0, gaps = 0;
    const error end = b.run(i2s::record(
        b.port, b.memory,
        [&](i2s::heard block) {
          gaps += block.after_gap() ? 1 : 0;
          for (const auto [left, right] : block) {
            ++at;
            wrong += left == scaled(at, bits) && right == scaled(-at, bits) ? 0 : 1;
          }
        },
        b.stop.token()));
    CHECK_EQ(end, error::canceled);
    CHECK(at > 4000);
    CHECK_EQ(wrong, 0);
    CHECK_EQ(gaps, 0);
  }
}

TEST_CASE("i2s stream: a player that is late is told so once, two calls later") {
  bench b;
  std::vector<bool> gaps;
  b.world.after(milliseconds(135), [&b] { b.stop.request_cancel(); }); // each half again
  (void)b.run(i2s::play(
      b.port, b.memory,
      [&](i2s::frames block) {
        gaps.push_back(block.after_gap());
        if (gaps.size() == 4)
          b.busy(30); // the other half has only 10 ms to play
      },
      b.stop.token()));
  REQUIRE(gaps.size() >= 9);
  int told = 0;
  for (const bool gap : gaps)
    told += gap ? 1 : 0;
  CHECK_EQ(told, 1);
  CHECK(b.far.silent > 0);
  CHECK(gaps[5]); // the fourth call was late, and its block has been played before the sixth
}

TEST_CASE("i2s stream: a player has the time of the other half, and no more") {
  for (const int ms : {9, 11, 20}) { // of the 10 that the other half plays
    bench b;
    int calls = 0, told = 0;
    b.world.after(milliseconds(135), [&b] { b.stop.request_cancel(); });
    (void)b.run(i2s::play(
        b.port, b.memory,
        [&](i2s::frames block) {
          told += block.after_gap() ? 1 : 0;
          if (++calls == 4)
            b.busy(ms);
        },
        b.stop.token()));
    CHECK_EQ(told, ms > 10 ? 1 : 0);
    CHECK_EQ(b.far.silent > 0, ms > 10);
  }
}

TEST_CASE("i2s stream: a second sound on a port that went on tells of the pause before it") {
  for (const bool playing : {true, false}) {
    bench b;
    std::vector<bool> gaps;
    const auto look = [&](auto block) { gaps.push_back(block.after_gap()); };
    for (const std::size_t told : {std::size_t{99}, playing ? std::size_t{2} : std::size_t{0}}) {
      gaps.clear();
      b.stop.reset();
      b.world.after(milliseconds(125), [&b] { b.stop.request_cancel(); }); // 50 of them pause
      CHECK_EQ(b.run(playing ? i2s::play(b.port, b.memory, look, b.stop.token())
                             : i2s::record(b.port, b.memory, look, b.stop.token())),
               error::canceled);
      REQUIRE(gaps.size() > 4);
      for (std::size_t at = 0; at < gaps.size(); ++at)
        CHECK_EQ(gaps[at], at == told);
      b.busy(50);
    }
  }
}

TEST_CASE("i2s stream: a listener that is late is told how the block came after a loss") {
  bench b;
  std::vector<std::int32_t> first;
  std::vector<bool> gaps;
  b.world.after(milliseconds(95), [&b] { b.stop.request_cancel(); });
  (void)b.run(i2s::record(
      b.port, b.memory,
      [&](i2s::heard block) {
        first.push_back((*block.begin()).left >> 16);
        gaps.push_back(block.after_gap());
        if (gaps.size() == 2)
          b.busy(30);
      },
      b.stop.token()));
  REQUIRE(gaps.size() >= 5);
  int told = 0;
  for (std::size_t i = 1; i < gaps.size(); ++i) {
    told += gaps[i] ? 1 : 0;
    CHECK_EQ(gaps[i], first[i] != first[i - 1] + 480); // told where frames are missing
  }
  CHECK_EQ(told, 1);
}

TEST_CASE("i2s stream: what the function leaves out is silence, also behind a break") {
  bench b;
  b.world.after(milliseconds(35), [&b] { b.stop.request_cancel(); });
  int block_number = 0;
  (void)b.run(i2s::play(
      b.port, b.memory,
      [&](i2s::frames block) {
        CHECK_EQ(block.size(), 480u);
        ++block_number;
        int at = 0;
        for (stereo& frame : block) {
          if (block_number <= 2) {
            frame = {1 << 16, 1 << 16};
            continue;
          }
          ++at; // from the third block on, which is where the first one was: 2, nothing, 3
          if (at == 1)
            frame = {2 << 16, 2 << 16};
          if (at == 3) {
            frame = {3 << 16, 3 << 16};
            break;
          }
        }
      },
      b.stop.token()));
  std::vector<stereo> wanted(960, stereo{1, 1});
  wanted.resize(1440);
  wanted[960] = {2, 2};
  wanted[962] = {3, 3};
  REQUIRE(b.far.played.size() >= wanted.size());
  b.far.played.resize(wanted.size());
  CHECK(b.far.played == wanted);
}

TEST_CASE("i2s stream: it ends with what ended it, and nothing is left in the port") {
  const auto silent = [](i2s::frames) {};
  {
    bench b;
    b.world.after(milliseconds(33), [&b] { b.port.stop(); });
    CHECK_EQ(b.run(i2s::play(b.port, b.memory, silent)), error::stopped);
    CHECK_EQ(b.controller.in_flight(), 0u);
  }
  {
    bench b;
    b.world.after(milliseconds(33), [&b] { b.controller.fail_next(error::fault); });
    CHECK_EQ(b.run(i2s::play(b.port, b.memory, silent)), error::fault);
    CHECK_EQ(b.controller.in_flight(), 0u);
    b.world.after(milliseconds(33), [&b] { b.controller.fail_next(error::fault); });
    CHECK_EQ(b.run(i2s::record(b.port, b.memory, [](i2s::heard) {})), error::fault);
    CHECK_EQ(b.controller.in_flight(), 0u);
  }
  {
    bench b;
    CHECK_EQ(b.run(silence(b, 50)), error::timed_out);
  }
}

TEST_CASE("i2s stream: a stop leaves the port open, and the next sound begins without a gap") {
  bench b;
  b.world.after(milliseconds(33), [&b] { b.stop.request_cancel(); });
  counting count{.bits = 16};
  CHECK_EQ(b.run(i2s::play(b.port, b.memory, std::ref(count), b.stop.token())), error::canceled);
  const std::size_t before = b.far.played.size();
  CHECK(before < 33 * 48 + 2); // cut at the stop
  b.stop.reset();
  b.world.after(milliseconds(33), [&b] { b.stop.request_cancel(); });
  CHECK_EQ(b.run(i2s::play(b.port, b.memory, std::ref(count), b.stop.token())), error::canceled);
  CHECK(b.far.played.size() > before);
}

TEST_CASE("i2s stream: a stopped player leaves the listener on the same port alone") {
  bench b;
  b.world.after(milliseconds(33), [&b] { b.stop.request_cancel(); });
  io::cancel_source later;
  b.world.after(milliseconds(95), [&later] { later.request_cancel(); });
  int blocks = 0;
  const auto [played, heard] = b.run(both(i2s::play(
                                              b.port, b.memory, [](i2s::frames) {}, b.stop.token()),
                                          i2s::record(
                                              b.port, std::span(b.bytes).last(twenty_ms),
                                              [&](i2s::heard) { ++blocks; }, later.token())));
  CHECK_EQ(blocks, 9); // of 10 ms each
  CHECK_EQ(played, error::canceled);
  CHECK_EQ(heard, error::canceled);
}

TEST_CASE("i2s stream: nothing is asked for or played with a stop that was there before") {
  bench b;
  b.stop.request_cancel();
  int asked = 0;
  CHECK_EQ(b.run(i2s::play(
               b.port, b.memory, [&](i2s::frames) { ++asked; }, b.stop.token())),
           error::canceled);
  CHECK_EQ(asked, 0);
  CHECK_EQ(b.run(i2s::record(
               b.port, b.memory, [&](i2s::heard) { ++asked; }, b.stop.token())),
           error::canceled);
  CHECK_EQ(asked, 0);
  CHECK(b.far.played.empty());
}

TEST_CASE("i2s stream: what the function throws ends both halves and comes out of the await") {
  for (const bool playing : {true, false})
    for (const int which : {1, 2, 3}) { // in the first call of play() nothing plays yet
      bench b;
      int calls = 0;
      const auto fails = [&](auto) {
        if (++calls == which)
          throw std::runtime_error("no sound");
      };
      CHECK(b.run(throws(playing ? i2s::play(b.port, b.memory, fails)
                                 : i2s::record(b.port, b.memory, fails))));
      CHECK_EQ(calls, which);
      CHECK_EQ(b.controller.in_flight(), 0u);
    }
}

TEST_CASE("i2s stream: a throw ends the sound at once, and what waits is not played") {
  bench b;
  int calls = 0;
  (void)b.run(throws(i2s::play(b.port, b.memory, [&](i2s::frames) {
    if (++calls == 3)
      throw std::runtime_error("no sound");
  })));
  // The third call came when the first block had been played, and the second had just begun.
  CHECK(b.far.played.size() < 480 + 48);
}

TEST_CASE("i2s stream: a port that is stopped from inside the function calls it no more") {
  for (const bool playing : {true, false})
    for (const int which : {1, 2, 3}) {
      if (playing && which == 1)
        continue; // nothing plays yet, so nothing is stopped
      bench b;
      int calls = 0;
      const auto stops = [&](auto) {
        if (++calls == which)
          b.port.stop();
      };
      CHECK_EQ(b.run(playing ? i2s::play(b.port, b.memory, stops)
                             : i2s::record(b.port, b.memory, stops)),
               error::stopped);
      CHECK_EQ(calls, which);
      CHECK_EQ(b.controller.in_flight(), 0u);
    }
}

TEST_CASE("i2s stream: a first block that the port refuses ends the sound") {
  bench b;
  int asked = 0;
  CHECK_EQ(
      b.run(behind_a_full_queue(b, i2s::play(b.port, b.memory, [&](i2s::frames) { ++asked; }))),
      error::no_buffer_space);
  CHECK_EQ(asked, 1); // the other half does not ask
}

TEST_CASE("i2s stream: a player and a listener that begin again at once do not end each other") {
  bench b;
  b.world.after(milliseconds(40), [&b] { b.controller.fail_next(error::fault); });
  b.world.after(milliseconds(200), [&b] { b.stop.request_cancel(); });
  int played = 0, heard = 0;
  (void)b.run(both(plays_again(b, played), records_again(b, heard)));
  CHECK_EQ(played, 2);
  CHECK_EQ(heard, 2);
}

TEST_CASE("i2s stream: a player that is destroyed leaves the listener on the same port alone") {
  bench b;
  int asked = 0, blocks = 0;
  std::optional<task<error>> playing;
  b.world.after(milliseconds(1), [&] {
    playing.emplace(i2s::play(b.port, b.memory, [&](i2s::frames) { ++asked; }));
    playing->handle().resume();
  });
  b.world.after(milliseconds(33), [&] { playing.reset(); });
  b.world.after(milliseconds(95), [&b] { b.stop.request_cancel(); });
  CHECK_EQ(b.run(i2s::record(
               b.port, std::span(b.bytes).last(twenty_ms), [&](i2s::heard) { ++blocks; },
               b.stop.token())),
           error::canceled);
  CHECK_EQ(blocks, 9); // of 10 ms each
  CHECK_EQ(asked, 5);  // two at 1 ms, and one at 11, 21 and 31
}

TEST_CASE("i2s stream: a failure is told although the other half was canceled, in either order") {
  struct {
    int stops = 0;
    void stop() noexcept { ++stops; }
  } port;
  for (const bool failure_first : {false, true}) {
    i2s::detail::stream_end end;
    i2s::detail::half_ended(port, end, failure_first ? error::fault : error::canceled);
    CHECK(end.over);
    CHECK_EQ(port.stops, failure_first ? 1 : 0);
    i2s::detail::half_ended(port, end, failure_first ? error::canceled : error::fault);
    CHECK_EQ(end.why, error::fault);
    CHECK_EQ(port.stops, 1);
    port.stops = 0;
  }
}

TEST_CASE("i2s stream: a second loop over a block adds to the first, in every width") {
  for (const int bits : {8, 16, 24, 32}) {
    bench b({.frame_rate = 48'000, .sample_bits = static_cast<std::uint8_t>(bits)});
    b.world.after(milliseconds(15), [&b] { b.stop.request_cancel(); });
    (void)b.run(i2s::play(
        b.port, b.memory,
        [&](i2s::frames block) {
          std::int32_t at = 0;
          for (stereo& frame : block)
            frame.left = scaled(-(++at % 50), bits);
          for (stereo& frame : block) {
            frame.left += scaled(3, bits);
            frame.right = scaled(9, bits);
          }
        },
        b.stop.token()));
    constexpr std::int32_t block = twenty_ms / 2 / 8; // the first one, in the widest form
    REQUIRE(b.far.played.size() >= block);
    int wrong = 0;
    for (std::int32_t at = 1; at <= block; ++at)
      wrong += b.far.played[static_cast<std::size_t>(at - 1)] == stereo{3 - at % 50, 9} ? 0 : 1;
    CHECK_EQ(wrong, 0);
  }
}

TEST_CASE("i2s stream: another number of channels, and a memory for one frame, are refused") {
  const auto silent = [](i2s::frames) {};
  bench four({.frame_rate = 48'000, .channels = 4, .format = i2s::format::dsp_a});
  CHECK_EQ(four.run(i2s::play(four.port, four.memory, silent)), error::unsupported);
  CHECK_EQ(four.run(i2s::record(four.port, four.memory, [](i2s::heard) {})), error::unsupported);
  bench b;
  int asked = 0;
  CHECK_EQ(b.run(i2s::play(b.port, b.memory.first(7), [&](i2s::frames) { ++asked; })),
           error::invalid_argument);
  CHECK_EQ(asked, 0);
  b.world.after(milliseconds(1), [&b] { b.stop.request_cancel(); });
  CHECK_EQ(b.run(i2s::play(b.port, b.memory.first(8), silent, b.stop.token())), error::canceled);
}

TEST_CASE("i2s stream: bytes_for is two halves of whole frames, of one at least") {
  CHECK_EQ(i2s::bytes_for(milliseconds(20), bits16), 960u * 4);
  CHECK_EQ(i2s::bytes_for(milliseconds(20), {.frame_rate = 48'000, .sample_bits = 24}), 960u * 8);
  CHECK_EQ(i2s::bytes_for(milliseconds(10), {.frame_rate = 44'100}), 442u * 4); // 441, made even
  CHECK_EQ(i2s::bytes_for(milliseconds(0), bits16), 2u * 4);
  CHECK_EQ(i2s::bytes_for(milliseconds(-5), bits16), 2u * 4);
}
