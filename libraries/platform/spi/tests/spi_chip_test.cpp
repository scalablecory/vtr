// spi/chip.hpp: a chip's commands in one line each. What goes over the wire, where the buffers
// come from and go back to, every way a call can fail, and what a missing chip looks like.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using spi::error;
using spi::testing::recorder;
using time::microseconds;

namespace {

template <std::size_t N>
using read_answer = spi::result<std::array<std::byte, N>>;
using write_answer = spi::result<void>;

template <std::size_t Buffers = 4>
struct bench {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  fixed_buffer_pool<16, Buffers> pool;
  recorder part, other;
  spi::sim::controller<3> bus; // nothing at chip select 2

  bench() {
    bus.connect(0, &part);
    bus.connect(1, &other);
  }
  auto chip(std::uint32_t select = 0) {
    return *spi::chip_at(bus, pool, {.chip_select = select, .max_hz = 1'000'000});
  }
  template <class T>
  T run(task<T> work) {
    return exec::run(time, std::move(work), world, bus);
  }
  // Every buffer is back.
  [[nodiscard]] bool settled() const { return pool.available() == Buffers; }
};

template <std::size_t N>
task<read_answer<N>> asks(spi::chip auto& chip, std::uint8_t first, io::cancel_token stop = {}) {
  co_return co_await spi::command<N>(chip, first, stop);
}
task<write_answer> tells(spi::chip auto& chip, std::uint8_t first, std::span<const std::byte> data,
                         io::cancel_token stop = {}) {
  co_return co_await spi::command(chip, first, data, stop);
}
task<write_answer> tells(spi::chip auto& chip, std::uint8_t first, io::cancel_token stop = {}) {
  co_return co_await spi::command(chip, first, stop);
}
task<read_answer<2>> asks_soon(exec::executor& time, spi::chip auto& chip) {
  co_return co_await io::within(
      time, microseconds(5), [&](io::cancel_token stop) { return spi::command<2>(chip, 0, stop); });
}
template <class T>
task<void> keep(task<T> work, std::optional<T>& out) {
  out = co_await std::move(work);
}
struct pair_of_answers {
  std::optional<read_answer<1>> first, second;
};
task<pair_of_answers> asks_both(spi::chip auto& one, spi::chip auto& two) {
  pair_of_answers got;
  co_await when_all(keep(asks<1>(one, 0x11), got.first), keep(asks<1>(two, 0x22), got.second));
  co_return got;
}
// The value of an answer that is to be an error.
template <class T>
std::optional<error> error_of(const spi::result<T>& answer) {
  return answer ? std::nullopt : std::optional(answer.error());
}

} // namespace

TEST_CASE("chip: a command and its answer go under one chip select") {
  bench b;
  auto chip = b.chip();
  b.part.respond({0x77, 0x12, 0x34, 0x56}); // the first comes in while the command goes out
  const auto got = b.run(asks<3>(chip, 0x9f));
  REQUIRE(got.has_value());
  CHECK(*got == (std::array{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}}));
  CHECK_EQ(b.part.received_count, 4u);
  CHECK_EQ(b.part.received[0], 0x9fu);
  CHECK_EQ(b.part.selects, 1u);
  CHECK(!b.part.selected);
  CHECK(b.settled());
}

TEST_CASE("chip: a command takes its data along, or goes alone") {
  bench b;
  auto chip = b.chip();
  const std::array data{std::byte{0xaa}, std::byte{0xbb}};
  CHECK(b.run(tells(chip, 0x02, data)).has_value());
  CHECK(b.part.got({0x02, 0xaa, 0xbb}));
  CHECK_EQ(b.part.selects, 1u);
  CHECK(b.run(tells(chip, 0x06)).has_value());
  CHECK(b.part.got({0x06}));
  CHECK_EQ(b.part.selects, 2u);
  CHECK(b.settled());
}

TEST_CASE("chip: with no buffer to be had nothing is sent, and it says so") {
  bench<1> b;
  auto chip = b.chip();
  {
    const lease taken = b.pool.try_acquire();
    CHECK_EQ(error_of(b.run(asks<2>(chip, 0))), error::no_buffer_space);
    CHECK_EQ(error_of(b.run(tells(chip, 0))), error::no_buffer_space);
    CHECK_EQ(b.bus.transactions(), 0u);
  }
  CHECK(b.run(asks<2>(chip, 0)).has_value());
}

TEST_CASE("chip: more bytes than a buffer holds are refused, and nothing is sent") {
  bench b;
  auto chip = b.chip();
  constexpr std::array<std::byte, 16> many{};
  CHECK(b.run(asks<15>(chip, 0)).has_value()); // with the command, a buffer full
  CHECK(b.run(tells(chip, 0, std::span(many).first(15))).has_value());
  const auto sent = b.bus.transactions();
  CHECK_EQ(error_of(b.run(asks<16>(chip, 0))), error::invalid_argument);
  CHECK_EQ(error_of(b.run(tells(chip, 0, many))), error::invalid_argument);
  CHECK_EQ(b.bus.transactions(), sent);
  CHECK(b.settled());
}

TEST_CASE("chip: a transfer's own failure comes through, and the buffer goes back") {
  bench b;
  auto chip = b.chip();
  for (const error why : {error::fault, error::timeout}) {
    b.bus.fail_next(why, 1);
    CHECK_EQ(error_of(b.run(asks<2>(chip, 0))), why);
    b.bus.fail_next(why, 1);
    CHECK_EQ(error_of(b.run(tells(chip, 0))), why);
  }
  CHECK(b.settled());
}

TEST_CASE("chip: a stop that was requested ends both kinds of command as canceled") {
  bench b;
  auto chip = b.chip();
  io::cancel_source stop;
  stop.request_cancel();
  CHECK_EQ(error_of(b.run(asks<2>(chip, 0, stop.token()))), error::canceled);
  CHECK_EQ(error_of(b.run(tells(chip, 0, stop.token()))), error::canceled);
  CHECK_EQ(b.part.words, 0u);
  CHECK(b.settled());
}

TEST_CASE("chip: a limit ends a command on the bus as timed_out") {
  bench b;
  auto chip = b.chip();
  CHECK_EQ(error_of(b.run(asks_soon(b.time, chip))), error::timed_out); // 24 us at 1 MHz
  CHECK(b.world.now() < time::instant{} + microseconds(24));
  CHECK(b.settled());
}

TEST_CASE("chip: two chips of one bus are asked at the same time, each with its own answer") {
  bench b;
  auto one = b.chip(), two = b.chip(1);
  b.part.respond({0xff, 1});
  b.other.respond({0xff, 2});
  const auto got = b.run(asks_both(one, two));
  REQUIRE(got.first->has_value() && got.second->has_value());
  CHECK((**got.first)[0] == std::byte{1});
  CHECK((**got.second)[0] == std::byte{2});
  CHECK_EQ(b.part.received[0], 0x11u);
  CHECK_EQ(b.other.received[0], 0x22u);
  CHECK(b.settled());
}

TEST_CASE("chip: a chip that is not there gives an answer, and it is silent") {
  bench b;
  auto nobody = b.chip(2);
  for (const bool level : {false, true}) {
    b.bus.stick_miso(level);
    const auto got = b.run(asks<3>(nobody, 0x9f));
    REQUIRE(got.has_value());
    CHECK((*got)[0] == std::byte{level ? std::uint8_t{0xff} : std::uint8_t{0}});
    CHECK(spi::silent(*got));
  }
}

TEST_CASE("chip_at: refuses what attach refuses") {
  bench b;
  CHECK_EQ(spi::chip_at(b.bus, b.pool, {.chip_select = 3, .max_hz = 1}).error(),
           error::invalid_argument);
  CHECK_EQ(spi::chip_at(b.bus, b.pool, {.chip_select = 0}).error(), error::invalid_argument);
  auto held = spi::chip_at(b.bus, b.pool, {.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(held.has_value());
  CHECK(held->device().clock_hz() <= 1'000'000);
  CHECK_EQ(spi::chip_at(b.bus, b.pool, {.chip_select = 0, .max_hz = 1'000'000}).error(),
           error::in_use);
}

TEST_CASE("chip: words of more than 8 bits are for the device's own transfer") {
  bench b;
  auto wide = spi::chip_at(b.bus, b.pool, {.chip_select = 0, .word_bits = 12, .max_hz = 1'000'000});
  REQUIRE(wide.has_value());
  CHECK_EQ(error_of(b.run(asks<2>(*wide, 0))), error::invalid_argument);
  CHECK_EQ(b.part.words, 0u);
}

TEST_CASE("silent: all ones or all zeros, and nothing else") {
  const auto told = [](std::initializer_list<std::uint8_t> values) {
    std::array<std::byte, 4> bytes{};
    std::size_t count = 0;
    for (const std::uint8_t v : values)
      bytes[count++] = std::byte{v};
    return spi::silent(std::span(bytes).first(count));
  };
  CHECK(told({0xff, 0xff, 0xff}));
  CHECK(told({0, 0, 0}));
  CHECK(told({0xff}));
  CHECK(!told({0xff, 0xff, 0xfe}));
  CHECK(!told({0, 0, 1}));
  CHECK(!told({0xff, 0}));
  CHECK(!told({0xaa, 0xaa})); // the same twice, and yet a chip's
  CHECK(!told({}));
}
