// i2c/immediate.hpp over the simulated controller of serial-bus: the contract suite, with the
// cases that a bus done at once cannot pass, and what the suite does not reach: whose turn it
// is, a task that goes away, the shapes that are refused, the rate.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using i2c::error;
using i2c::message;
using i2c::segment_kind;
using i2c::testing::recorder;
using serial_bus::bus_error;

namespace {

// The contract's recorder at an address of the simulated serial-bus.
struct on_wire final : serial_bus::sim::i2c_target {
  recorder seen;
  std::size_t to_read = 0; // of this transaction, so that the last can be told
  bool start(bool read) noexcept override { return seen.start(read); }
  bool write(std::uint8_t byte) noexcept override { return seen.write(byte); }
  std::uint8_t read() noexcept override { return seen.read(--to_read == 0); }
  void stop() noexcept override { seen.stop(); }
};

// The driver: it does what it is asked before it returns, and logs the addresses.
struct driver {
  serial_bus::sim::i2c_controller<4> wire;
  on_wire first, second;
  std::vector<std::uint8_t> asked;
  driver() {
    wire.attach(0x50, first);
    wire.attach(0x51, second);
  }
  serial_bus::bus_result<void> write_read(std::uint8_t address, std::span<const std::uint8_t> w,
                                          std::span<std::uint8_t> r) noexcept {
    asked.push_back(address);
    first.to_read = second.to_read = r.size();
    return wire.write_read(address, w, r);
  }
};
static_assert(i2c::waiting_controller<driver> && !i2c::tells_rate<driver>);
static_assert(i2c::controller<i2c::immediate<driver>>);

struct bench {
  fixed_buffer_pool<64, 8> pool;
  driver sync;
  i2c::immediate<driver> bus{sync, 100'000};

  using controller_type = i2c::immediate<driver>;
  controller_type& controller() { return bus; }
  recorder& target() { return sync.first.seen; }
  recorder& second() { return sync.second.seen; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> work) {
    exec::run(std::move(work), bus);
    return true;
  }
  void fail_next(bus_error why, std::size_t at_byte) {
    sync.wire.inject(
        {.transaction = sync.wire.transactions(), .at_byte = at_byte, .error = why, .count = 1});
  }
  void inject(error why) {
    fail_next(why == error::timeout ? bus_error::timeout : bus_error::fault, 0);
  }
  void lose_arbitration(std::uint32_t after) { fail_next(bus_error::arbitration, after); }

  auto chip(std::uint8_t at) { return *i2c::chip_at(bus, pool, at, 100'000); }
  lease filled(std::uint32_t bytes) {
    lease buffer = pool.try_acquire();
    std::ranges::fill(buffer.append(bytes), std::byte{7});
    return buffer;
  }
};

// What this bus cannot do, by the contract's names: a probe has no bytes, which the driver's
// call cannot say; three segments are too many; and a driver does not say how far it came.
constexpr std::array<std::string_view, 4> cannot{"repeated_start", "probe", "nack_data",
                                                 "arbitration"};

template <std::size_t N>
task<i2c::result<std::array<std::byte, N>>> reads(i2c::chip auto& chip, std::uint8_t reg,
                                                  io::cancel_token stop = {}) {
  co_return co_await i2c::read_register<N>(chip, reg, stop);
}
task<i2c::completion> transfers(i2c::device auto& device, lease buffer, const message wire) {
  co_return co_await device.transfer(std::move(buffer), wire);
}
// Asks `times` times in a row, with no pause.
task<void> asks_on(i2c::chip auto& chip, int times) {
  for (int i = 0; i < times; ++i)
    (void)co_await i2c::read_register<1>(chip, 0);
}
task<void> both(task<void> one, task<void> two) {
  co_await when_all(std::move(one), std::move(two));
}
template <class T>
task<void> keep(task<T> work, std::optional<T>& out) {
  out = co_await std::move(work);
}
task<void> stops(io::cancel_source& stop) {
  stop.request_cancel();
  co_return;
}
task<i2c::result<std::array<std::byte, 1>>> stopped_in_the_queue(i2c::chip auto& chip) {
  io::cancel_source stop;
  std::optional<i2c::result<std::array<std::byte, 1>>> got;
  co_await when_all(keep(reads<1>(chip, 3, stop.token()), got), stops(stop));
  co_return *got;
}

} // namespace

TEST_CASE("immediate: passes the I2C contract, but for what a driver's call cannot say") {
  for (const char* const name : i2c::testing::case_names) {
    bench b;
    const auto report = i2c::testing::run_case(b, name);
    const bool expected = std::ranges::find(cannot, name) == cannot.end();
    if (report.ok() != expected)
      std::fprintf(stderr, "  %s, line %d: %s\n", name, report.line, report.expr);
    CHECK_EQ(report.ok(), expected);
    CHECK_EQ(b.pool.available(), 8u);
  }
}

TEST_CASE("immediate: a message that the driver cannot make is unsupported, and nothing is sent") {
  bench b;
  auto device = *b.bus.attach({i2c::address::seven(0x50), 100'000});
  const std::pair<message, std::uint32_t> wrong[] = {
      {message::probe(), 0},
      {message::write(1).then(segment_kind::write, 1), 2},
      {message::read(1).then(segment_kind::read, 1), 2},
      {message::read(1).then(segment_kind::write, 1), 2},
      {message::write(1).then(segment_kind::write, 1).then(segment_kind::read, 1), 3},
  };
  for (const auto& [wire, bytes] : wrong) {
    const auto done = exec::run(transfers(device, b.filled(bytes), wire), b.bus);
    REQUIRE(!done.status);
    CHECK(done.status.error() == error::unsupported);
    CHECK_EQ(done.buffer.size(), bytes); // it comes back as it was
  }
  CHECK(b.sync.asked.empty());
}

TEST_CASE("immediate: each failure of the driver has its name") {
  bench b;
  auto chip = b.chip(0x50);
  auto nobody = b.chip(0x60);
  CHECK(exec::run(reads<1>(nobody, 0), b.bus).error() == error::nack_address);
  const std::pair<bus_error, error> names[] = {
      {bus_error::nak_address, error::nack_address},
      {bus_error::nak_data, error::nack_data},
      {bus_error::arbitration, error::arbitration_lost},
      {bus_error::timeout, error::timeout},
      {bus_error::fault, error::fault},
  };
  for (const auto& [said, name] : names) {
    b.fail_next(said, 0);
    const auto got = exec::run(reads<1>(chip, 0), b.bus);
    REQUIRE(!got);
    CHECK(got.error() == name);
  }
  CHECK(exec::run(reads<1>(chip, 0), b.bus).has_value());
}

TEST_CASE("immediate: one transaction for each poll, so tasks that never pause take turns") {
  bench b;
  auto one = b.chip(0x50);
  auto two = b.chip(0x51);
  auto work = both(asks_on(one, 3), asks_on(two, 3));
  work.handle().resume();
  CHECK(b.sync.asked.empty()); // not before the first poll
  CHECK(b.bus.next_due() == time::instant::min());
  CHECK(b.bus.poll());
  CHECK_EQ(b.sync.asked.size(), 1u);
  while (b.bus.poll())
    ;
  CHECK(work.done());
  CHECK(b.sync.asked == (std::vector<std::uint8_t>{0x50, 0x51, 0x50, 0x51, 0x50, 0x51}));
  CHECK(b.bus.next_due() == time::instant::max());
}

TEST_CASE("immediate: a stop before its turn ends it, and nothing is sent") {
  bench b;
  auto chip = b.chip(0x50);
  const auto got = exec::run(stopped_in_the_queue(chip), b.bus);
  REQUIRE(!got);
  CHECK(got.error() == error::canceled);
  CHECK(b.sync.asked.empty());
}

TEST_CASE("immediate: a task that goes away while it waits takes its transaction with it") {
  bench b;
  auto one = b.chip(0x50);
  auto two = b.chip(0x51);
  auto stays = reads<1>(one, 0);
  stays.handle().resume();
  {
    auto goes = reads<1>(two, 0);
    goes.handle().resume();
    CHECK_EQ(b.pool.available(), 6u);
  }
  CHECK_EQ(b.pool.available(), 7u); // its buffer is back
  while (b.bus.poll())
    ;
  CHECK(stays.done());
  CHECK(b.sync.asked == std::vector<std::uint8_t>{0x50});
}

namespace {
// A driver that knows its rate.
struct rated : driver {
  std::uint32_t hz = 0;
  [[nodiscard]] std::uint32_t clock_hz() const noexcept { return hz; }
};
} // namespace

TEST_CASE("immediate: a chip that is slower than the bus is refused, and a closed driver too") {
  rated sync;
  i2c::immediate bus(sync);
  const auto at = [](std::uint8_t address, std::uint32_t hz) {
    return i2c::device_config{i2c::address::seven(address), hz};
  };
  CHECK(bus.attach(at(0x48, 400'000)).error() == error::fault); // it does not run yet
  sync.hz = 399'000;
  CHECK(bus.attach(at(0x48, 398'999)).error() == error::unsupported);
  CHECK(bus.attach({i2c::address::ten(0x148), 400'000}).error() == error::unsupported);
  auto first = bus.attach(at(0x48, 400'000));
  REQUIRE(first.has_value());
  CHECK_EQ(first->clock_hz(), 399'000u);
  // The addresses that share a bit or a word with it are free, and it is not.
  auto other_word = bus.attach(at(0x28, 400'000));
  auto other_bit = bus.attach(at(0x49, 400'000));
  CHECK(other_word.has_value() && other_bit.has_value());
  CHECK(bus.attach(at(0x48, 400'000)).error() == error::in_use);
  auto moved = std::move(*first);
  CHECK(bus.attach(at(0x48, 400'000)).error() == error::in_use);
  moved = {};
  CHECK(bus.attach(at(0x48, 400'000)).has_value());
  CHECK(bus.attach(at(0x28, 400'000)).error() == error::in_use);
}
