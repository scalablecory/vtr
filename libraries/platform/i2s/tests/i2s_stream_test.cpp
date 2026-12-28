// i2s/stream.hpp on the simulated controller: every frame reaches the far end once, in order and
// in every width of sample; a function that is late hears of the gap; each way a stream ends;
// what is refused before it begins.
#include <array>
#include <cstdint>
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
    return exec::run(time, std::move(work), world, controller);
  }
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

TEST_CASE("i2s stream: a player that is late is told so once, by the next block") {
  bench b;
  std::vector<bool> gaps;
  b.world.after(milliseconds(75), [&b] { b.stop.request_cancel(); });
  (void)b.run(i2s::play(
      b.port, b.memory,
      [&](i2s::frames block) {
        gaps.push_back(block.after_gap());
        if (gaps.size() == 4)
          b.busy(30); // the other half has only 10 ms to play
      },
      b.stop.token()));
  REQUIRE(gaps.size() >= 6);
  int told = 0;
  for (const bool gap : gaps)
    told += gap ? 1 : 0;
  CHECK_EQ(told, 1);
  CHECK(b.far.silent > 0);
  CHECK(!gaps[0] && !gaps[1] && !gaps[2] && !gaps[3]);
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
  b.world.after(milliseconds(25), [&b] { b.stop.request_cancel(); });
  int block_number = 0;
  (void)b.run(i2s::play(
      b.port, b.memory,
      [&](i2s::frames block) {
        CHECK_EQ(block.size(), 480u);
        ++block_number;
        int at = 0;
        for (stereo& frame : block) {
          if (block_number == 1)
            frame = {1 << 16, 1 << 16};
          else if (at == 0)
            frame = {2 << 16, 2 << 16};
          if (block_number > 1 && ++at == 2)
            break;
        }
      },
      b.stop.token()));
  REQUIRE(b.far.played.size() >= 960);
  int ones = 0, twos = 0, rest = 0;
  for (std::size_t i = 0; i < 960; ++i) {
    const std::int32_t left = b.far.played[i].left;
    ones += left == 1 ? 1 : 0;
    twos += left == 2 ? 1 : 0;
    rest += left == 0 ? 1 : 0;
  }
  CHECK_EQ(ones, 480);
  CHECK_EQ(twos, 1);
  CHECK_EQ(rest, 479);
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
    const auto limited = [&]() -> task<error> {
      co_return co_await io::within(b.time, milliseconds(50), [&](io::cancel_token stop) {
        return i2s::play(b.port, b.memory, silent, stop);
      });
    };
    CHECK_EQ(b.run(limited()), error::timed_out);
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
  for (const bool playing : {true, false}) {
    bench b;
    int calls = 0;
    const auto third_throws = [&](auto) {
      if (++calls == 3)
        throw std::runtime_error("the third");
    };
    CHECK(b.run(throws(playing ? i2s::play(b.port, b.memory, third_throws)
                               : i2s::record(b.port, b.memory, third_throws))));
    CHECK_EQ(calls, 3);
    CHECK_EQ(b.controller.in_flight(), 0u);
  }
}

TEST_CASE("i2s stream: another number of channels, and a memory for one frame, are refused") {
  const auto silent = [](i2s::frames) {};
  bench four({.frame_rate = 48'000, .channels = 4, .format = i2s::format::dsp_a});
  CHECK_EQ(four.run(i2s::play(four.port, four.memory, silent)), error::unsupported);
  CHECK_EQ(four.run(i2s::record(four.port, four.memory, [](i2s::heard) {})), error::unsupported);
  bench b;
  CHECK_EQ(b.run(i2s::play(b.port, b.memory.first(7), silent)), error::invalid_argument);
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
