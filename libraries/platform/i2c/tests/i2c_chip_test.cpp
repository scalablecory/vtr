// i2c/chip.hpp: a chip's registers in one line each. What goes over the wire, where the
// buffers come from and go back to, every way a call can fail, and the asking again of
// when_ready.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using i2c::error;
using i2c::testing::recorder;
using time::milliseconds;

namespace {

using bus_type = i2c::sim::controller<4>;
template <std::size_t N>
using read_answer = i2c::result<std::array<std::byte, N>>;
using write_answer = i2c::result<void>;

// A recorder that refuses its address until `ready`.
struct sleeper final : i2c::sim::target {
  explicit sleeper(const bus_type& b) : bus(b) {}
  const bus_type& bus;
  time::instant ready{};
  int asked = 0;
  bool start(bool) noexcept override {
    ++asked;
    return bus.now() >= ready;
  }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0x5a; }
};

template <std::size_t Buffers = 4>
struct bench {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  fixed_buffer_pool<16, Buffers> pool;
  recorder part, other;
  bus_type bus;
  sleeper late{bus};

  bench() {
    bus.connect(i2c::address::seven(0x48), part);
    bus.connect(i2c::address::seven(0x49), other);
    bus.connect(i2c::address::seven(0x50), late);
  }
  auto chip(std::uint8_t at = 0x48) { return *i2c::chip_at(bus, pool, at, 100'000); }
  template <class T>
  T run(task<T> work) {
    return exec::run(time, std::move(work), world, bus);
  }
  // Every buffer is back.
  [[nodiscard]] bool settled() const { return pool.available() == Buffers; }
};

template <std::size_t N>
task<read_answer<N>> reads(i2c::chip auto& chip, std::uint8_t reg, io::cancel_token stop = {}) {
  co_return co_await i2c::read_register<N>(chip, reg, stop);
}
task<write_answer> writes(i2c::chip auto& chip, std::uint8_t reg, std::span<const std::byte> bytes,
                          io::cancel_token stop = {}) {
  co_return co_await i2c::write_register(chip, reg, bytes, stop);
}
template <class T>
task<void> keep(task<T> work, std::optional<T>& out) {
  out = co_await std::move(work);
}
// The first byte of registers of two chips, both asked at once.
struct pair_of_answers {
  std::optional<read_answer<1>> first, second;
};
task<pair_of_answers> reads_both(i2c::chip auto& one, i2c::chip auto& two) {
  pair_of_answers got;
  co_await when_all(keep(reads<1>(one, 0), got.first), keep(reads<1>(two, 0), got.second));
  co_return got;
}
// The same with a limit of 3 ms on each.
task<read_answer<1>> reads_soon(exec::executor& time, i2c::chip auto& chip) {
  co_return co_await io::within(time, milliseconds(3), [&](io::cancel_token stop) {
    return i2c::read_register<1>(chip, 0, stop);
  });
}
task<pair_of_answers> reads_both_soon(exec::executor& time, i2c::chip auto& one,
                                      i2c::chip auto& two) {
  pair_of_answers got;
  co_await when_all(keep(reads_soon(time, one), got.first),
                    keep(reads_soon(time, two), got.second));
  co_return got;
}
task<write_answer> writes_twice(i2c::chip auto& chip) {
  if (const auto first = co_await i2c::write_register(chip, 0, {}); !first)
    co_return first;
  co_return co_await i2c::write_register(chip, 1, {});
}
task<void> stops_after(exec::executor& time, time::duration after, io::cancel_source& stop) {
  co_await time.sleep_for(after);
  stop.request_cancel();
}
task<void> both(task<void> one, task<void> two) {
  co_await when_all(std::move(one), std::move(two));
}
// The value of an answer that is to be an error.
template <class T>
std::optional<error> error_of(const i2c::result<T>& answer) {
  return answer ? std::nullopt : std::optional(answer.error());
}

} // namespace

TEST_CASE("chip: a register is read in one transaction, its number first") {
  bench b;
  auto chip = b.chip();
  b.part.respond({0x12, 0x34, 0x56});
  const auto got = b.run(reads<3>(chip, 0x0f));
  REQUIRE(got.has_value());
  CHECK(*got == (std::array{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}}));
  CHECK(b.part.got({0x0f}));
  CHECK_EQ(b.part.starts, 2u); // the second is the repeated START
  CHECK_EQ(b.part.read_starts, 1u);
  CHECK_EQ(b.part.stops, 1u);
  CHECK(b.settled());
}

TEST_CASE("chip: a register is written in one transaction, its number first") {
  bench b;
  auto chip = b.chip();
  const std::array bytes{std::byte{0xaa}, std::byte{0xbb}};
  CHECK(b.run(writes(chip, 0x10, bytes)).has_value());
  CHECK(b.part.got({0x10, 0xaa, 0xbb}));
  CHECK_EQ(b.part.starts, 1u);
  CHECK_EQ(b.part.stops, 1u);
  CHECK(b.run(writes(chip, 0x77, {})).has_value()); // the number alone, as some chips want
  CHECK(b.part.got({0x10, 0xaa, 0xbb, 0x77}));
  CHECK(b.settled());
}

TEST_CASE("chip: what is written may change as soon as write_register has returned") {
  bench b;
  auto chip = b.chip();
  const auto work = [](i2c::chip auto& to) -> task<write_answer> {
    std::array bytes{std::byte{1}, std::byte{2}};
    auto sending = i2c::write_register(to, 0x10, bytes);
    bytes.fill(std::byte{0xee});
    co_return co_await sending;
  };
  CHECK(b.run(work(chip)).has_value());
  CHECK(b.part.got({0x10, 1, 2}));
}

TEST_CASE("chip: with no buffer to be had nothing is sent, and it says so") {
  bench<1> b;
  auto chip = b.chip();
  {
    const lease taken = b.pool.try_acquire();
    CHECK_EQ(error_of(b.run(reads<2>(chip, 0))), error::no_buffer_space);
    CHECK_EQ(error_of(b.run(writes(chip, 0, {}))), error::no_buffer_space);
    CHECK_EQ(b.bus.transactions(), 0u);
  }
  CHECK(b.run(reads<2>(chip, 0)).has_value());
}

TEST_CASE("chip: more bytes than a buffer holds are refused, and nothing is sent") {
  bench b;
  auto chip = b.chip();
  constexpr std::array<std::byte, 16> many{};
  CHECK(b.run(reads<15>(chip, 0)).has_value()); // with the number, a buffer full
  CHECK(b.run(writes(chip, 0, std::span(many).first(15))).has_value());
  const auto sent = b.bus.transactions();
  CHECK_EQ(error_of(b.run(reads<16>(chip, 0))), error::invalid_argument);
  CHECK_EQ(error_of(b.run(writes(chip, 0, many))), error::invalid_argument);
  CHECK_EQ(b.bus.transactions(), sent);
  CHECK(b.settled());
}

TEST_CASE("chip: a transaction's own failure comes through, and the buffer goes back") {
  bench b;
  auto chip = b.chip();
  auto nobody = b.chip(0x4a);
  CHECK_EQ(error_of(b.run(reads<2>(nobody, 0))), error::nack_address);
  b.part.nack_data_at = 1;
  const std::array bytes{std::byte{1}, std::byte{2}};
  CHECK_EQ(error_of(b.run(writes(chip, 0, bytes))), error::nack_data);
  b.part.nack_data_at = -1;
  for (const error why : {error::late, error::fault, error::timeout}) {
    b.bus.fail_next(why);
    CHECK_EQ(error_of(b.run(reads<2>(chip, 0))), why);
    CHECK_EQ(b.bus.last().stop_sent, why != error::timeout);
  }
  CHECK(b.settled());
}

TEST_CASE("chip: a stop that was requested ends a read and a write as canceled") {
  bench b;
  auto chip = b.chip();
  io::cancel_source stop;
  stop.request_cancel();
  CHECK_EQ(error_of(b.run(reads<2>(chip, 0, stop.token()))), error::canceled);
  CHECK_EQ(error_of(b.run(writes(chip, 0, {}, stop.token()))), error::canceled);
  CHECK(b.settled());
}

TEST_CASE(
    "chip: a limit on a read that waits for its turn is timed_out, and one that has it ends") {
  bench b;
  auto one = b.chip(), two = b.chip(0x49);
  b.bus.stall = true;
  const auto got = b.run(reads_both_soon(b.time, one, two));
  CHECK_EQ(error_of(*got.first), error::timeout); // on the bus already: the controller's bound
  CHECK_EQ(error_of(*got.second), error::timed_out);
  CHECK_EQ(b.bus.transactions(), 1u);
  b.bus.stall = false;
  CHECK(b.run(reads_soon(b.time, one)).has_value());
  CHECK(b.settled());
}

TEST_CASE("chip: two chips of one bus are read at the same time, each with its own answer") {
  bench b;
  auto one = b.chip(), two = b.chip(0x49);
  b.part.respond({1});
  b.other.respond({2});
  const auto got = b.run(reads_both(one, two));
  REQUIRE(got.first->has_value() && got.second->has_value());
  CHECK((**got.first)[0] == std::byte{1});
  CHECK((**got.second)[0] == std::byte{2});
  CHECK(b.settled());
}

TEST_CASE("chip: a pool of one buffer refuses the second of two reads at once") {
  bench<1> b;
  auto one = b.chip(), two = b.chip(0x49);
  const auto got = b.run(reads_both(one, two));
  CHECK(got.first->has_value());
  CHECK_EQ(error_of(*got.second), error::no_buffer_space);
  CHECK(b.settled());
}

TEST_CASE("chip_at: refuses what attach refuses, and takes a configuration of its own") {
  bench b;
  CHECK_EQ(i2c::chip_at(b.bus, b.pool, 0x78, 100'000).error(), error::invalid_argument);
  auto held = i2c::chip_at(b.bus, b.pool, 0x48, 100'000);
  REQUIRE(held.has_value());
  CHECK(held->device().clock_hz() <= 100'000);
  CHECK_EQ(i2c::chip_at(b.bus, b.pool, 0x48, 100'000).error(), error::in_use);

  recorder far;
  b.bus.connect(i2c::address::ten(0x123), far);
  far.respond({7});
  auto ten = i2c::chip_at(b.bus, b.pool, {.address = i2c::address::ten(0x123), .max_hz = 100'000});
  REQUIRE(ten.has_value());
  const auto got = b.run(reads<1>(*ten, 3));
  REQUIRE(got.has_value());
  CHECK((*got)[0] == std::byte{7});
}

TEST_CASE("when_ready: asks again every millisecond until the chip answers") {
  bench b;
  auto memory = b.chip(0x50);
  b.late.ready = time::instant{} + milliseconds(5);
  const auto got = b.run(
      i2c::when_ready(b.time, milliseconds(10), [&] { return i2c::read_register<1>(memory, 0); }));
  REQUIRE(got.has_value());
  CHECK((*got)[0] == std::byte{0x5a});
  CHECK(b.world.now() >= b.late.ready && b.world.now() < b.late.ready + milliseconds(2));
  CHECK(b.late.asked >= 5 && b.late.asked <= 8); // the last try has two STARTs
  CHECK(b.settled());
}

TEST_CASE("when_ready: a chip that never answers is nack_address at the limit") {
  bench b;
  auto memory = b.chip(0x50);
  b.late.ready = time::instant::max();
  const auto ask = [&] { return i2c::write_register(memory, 0, {}); };
  CHECK_EQ(error_of(b.run(i2c::when_ready(b.time, milliseconds(10), ask))), error::nack_address);
  CHECK(b.world.now() >= time::instant{} + milliseconds(10));
  CHECK(b.world.now() < time::instant{} + milliseconds(11));
  CHECK(b.late.asked >= 9 && b.late.asked <= 11);

  b.late.asked = 0;
  CHECK_EQ(error_of(b.run(i2c::when_ready(b.time, {}, ask))), error::nack_address);
  CHECK_EQ(b.late.asked, 1); // a limit of nothing is one try
}

TEST_CASE("when_ready: the last try is at the limit, not a pause before it") {
  bench b;
  auto memory = b.chip(0x50);
  b.late.ready = time::instant{} + time::microseconds(2500);
  const auto got = b.run(i2c::when_ready(b.time, time::microseconds(2600),
                                         [&] { return i2c::write_register(memory, 0, {}); }));
  CHECK(got.has_value());
  CHECK(b.world.now() < time::instant{} + milliseconds(3));
}

TEST_CASE("when_ready: any other failure is returned at once") {
  bench b;
  auto chip = b.chip();
  b.bus.fail_next(error::fault);
  CHECK_EQ(error_of(b.run(i2c::when_ready(b.time, milliseconds(10),
                                          [&] { return i2c::read_register<2>(chip, 0); }))),
           error::fault);
  CHECK_EQ(b.bus.transactions(), 1u);
}

TEST_CASE("when_ready: takes a task that does more than one thing") {
  bench b;
  auto memory = b.chip(0x50);
  b.late.ready = time::instant{} + milliseconds(2);
  const auto ask = [&] { return writes_twice(memory); };
  CHECK(b.run(i2c::when_ready(b.time, milliseconds(10), ask)).has_value());
}

TEST_CASE("when_ready: a stop ends the pause between two tries") {
  bench b;
  auto memory = b.chip(0x50);
  b.late.ready = time::instant::max();
  io::cancel_source stop;
  const auto ask = [&] { return i2c::write_register(memory, 0, {}); };
  std::optional<write_answer> answer;
  b.run(both(keep(i2c::when_ready(b.time, time::seconds(10), ask, stop.token()), answer),
             stops_after(b.time, time::microseconds(2500), stop)));
  REQUIRE(answer.has_value());
  CHECK_EQ(error_of(*answer), error::canceled);
  CHECK(b.world.now() < time::instant{} + milliseconds(3));
}
