// spi/immediate.hpp over the simulated controller of serial-bus: the contract suite, with the
// cases that a bus done at once cannot pass, and what the suite does not reach: whose turn it
// is, a task that goes away, the configurations and shapes that are refused, the rate.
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
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/immediate.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using serial_bus::bus_error;
using spi::device_config;
using spi::error;
using spi::message;
using spi::segment_kind;
using spi::testing::recorder;

namespace {

// The contract's recorder at a chip select of the simulated serial-bus.
struct on_wire final : serial_bus::sim::spi_target {
  recorder seen;
  void select(const serial_bus::spi_config& to) noexcept override {
    seen.select({.chip_select = to.chip_select,
                 .mode = static_cast<spi::mode>(to.mode),
                 .max_hz = to.max_hz},
                to.max_hz);
  }
  std::uint8_t exchange(std::uint8_t out) noexcept override {
    return static_cast<std::uint8_t>(seen.exchange(out));
  }
  void deselect() noexcept override { seen.deselect(); }
};

// The driver: it does what it is asked before it returns, and logs the chip selects.
struct driver {
  serial_bus::sim::spi_controller<2> wire;
  on_wire parts[2];
  std::vector<unsigned> asked;
  driver() {
    wire.attach(0, parts[0]);
    wire.attach(1, parts[1]);
  }
  serial_bus::bus_result<void> transfer(const serial_bus::spi_config& to,
                                        std::span<const std::uint8_t> w,
                                        std::span<std::uint8_t> r) noexcept {
    asked.push_back(to.chip_select);
    return wire.transfer(to, w, r);
  }
};
static_assert(spi::waiting_controller<driver> && !spi::tells_rate<driver> &&
              !spi::counts_selects<driver>);
static_assert(spi::controller<spi::immediate<driver>>);

struct bench {
  fixed_buffer_pool<256, 8> pool;
  driver sync;
  spi::immediate<driver> bus{sync};

  using controller_type = spi::immediate<driver>;
  controller_type& controller() { return bus; }
  recorder& target(std::uint32_t select) { return sync.parts[select].seen; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> work) {
    exec::run(std::move(work), bus);
    return true;
  }
  void fail_next(bus_error why, std::size_t at_byte) {
    sync.wire.inject(
        {.transaction = sync.wire.transactions(), .at_byte = at_byte, .error = why, .count = 1});
  }
  void inject(error why, std::uint32_t after) {
    fail_next(why == error::timeout ? bus_error::timeout : bus_error::fault, after);
  }

  auto chip(std::uint32_t select) {
    return *spi::chip_at(bus, pool, {.chip_select = select, .max_hz = 1'000'000});
  }
  lease filled(std::uint32_t bytes) {
    lease buffer = pool.try_acquire();
    std::ranges::fill(buffer.append(bytes), std::byte{7});
    return buffer;
  }
};

// What this bus cannot do, by the contract's names: a driver sends zeros while it reads, and
// the contract wants ones; and it keeps no byte that comes in while it writes.
constexpr std::array<std::string_view, 2> cannot{"read_bytes", "exchange"};

template <std::size_t N>
task<spi::result<std::array<std::byte, N>>> asks(spi::chip auto& chip, std::uint8_t first,
                                                 io::cancel_token stop = {}) {
  co_return co_await spi::command<N>(chip, first, stop);
}
task<spi::completion> transfers(spi::device auto& device, lease buffer, const message wire) {
  co_return co_await device.transfer(std::move(buffer), wire);
}
// Asks `times` times in a row, with no pause.
task<void> asks_on(spi::chip auto& chip, int times) {
  for (int i = 0; i < times; ++i)
    (void)co_await spi::command<1>(chip, 0);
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
task<spi::result<std::array<std::byte, 1>>> stopped_in_the_queue(spi::chip auto& chip) {
  io::cancel_source stop;
  std::optional<spi::result<std::array<std::byte, 1>>> got;
  co_await when_all(keep(asks<1>(chip, 3, stop.token()), got), stops(stop));
  co_return *got;
}

} // namespace

TEST_CASE("immediate: passes the SPI contract, but for what a driver's call cannot say") {
  for (const char* const name : spi::testing::case_names) {
    bench b;
    const auto report = spi::testing::run_case(b, name);
    const bool expected = std::ranges::find(cannot, name) == cannot.end();
    if (report.ok() != expected)
      std::fprintf(stderr, "  %s, line %d: %s\n", name, report.line, report.expr);
    CHECK_EQ(report.ok(), expected);
    CHECK_EQ(b.pool.available(), 8u);
  }
}

TEST_CASE("immediate: a read alone keeps what comes in, and the count is right") {
  bench b;
  auto device = *b.bus.attach({.chip_select = 1, .max_hz = 1'000'000});
  b.target(1).respond({0x12, 0x34});
  const auto done = exec::run(transfers(device, b.filled(2), message::read(2)), b.bus);
  REQUIRE(done.status.has_value());
  CHECK_EQ(done.transferred, 2u);
  CHECK(done.buffer.bytes()[0] == std::byte{0x12} && done.buffer.bytes()[1] == std::byte{0x34});
  CHECK(b.target(1).got({0, 0}));
}

TEST_CASE("immediate: a message that the driver cannot make is unsupported, and nothing is sent") {
  bench b;
  auto device = *b.bus.attach({.chip_select = 0, .max_hz = 1'000'000});
  const message wrong[] = {
      message::exchange(3),
      message::write(1).then(segment_kind::write, 2),
      message::write(1).then(segment_kind::exchange, 2),
      message::read(1).then(segment_kind::read, 2),
      message::exchange(1).then(segment_kind::read, 2),
      message::write(1).then(segment_kind::read, 1).then(segment_kind::read, 1),
  };
  for (const message& wire : wrong) {
    const auto done = exec::run(transfers(device, b.filled(3), wire), b.bus);
    REQUIRE(!done.status);
    CHECK(done.status.error() == error::unsupported);
    CHECK_EQ(done.buffer.size(), 3u); // it comes back as it was
  }
  CHECK(b.sync.asked.empty());
}

TEST_CASE("immediate: a configuration that the driver's call cannot express is unsupported") {
  bench b;
  const device_config plain{.chip_select = 0, .max_hz = 1'000'000};
  const auto refused = [&](auto change) {
    device_config config = plain;
    change(config);
    const auto device = b.bus.attach(config);
    return !device && device.error() == error::unsupported;
  };
  CHECK(refused([](device_config& c) { c.word_bits = 7; }));
  CHECK(refused([](device_config& c) { c.word_bits = 16; }));
  CHECK(refused([](device_config& c) { c.order = spi::bit_order::lsb_first; }));
  CHECK(refused([](device_config& c) { c.duplex = spi::duplex::half; }));
  CHECK(refused([](device_config& c) { c.cs = spi::cs_polarity::active_high; }));
  CHECK(refused([](device_config& c) { c.fill = 0xff; }));
  CHECK(refused([](device_config& c) { c.cs_setup_ns = 1; }));
  CHECK(refused([](device_config& c) { c.cs_hold_ns = 1; }));
  CHECK(refused([](device_config& c) { c.cs_idle_ns = 1; }));
  CHECK(b.bus.attach(plain).has_value()); // none of them kept the chip select
}

TEST_CASE("immediate: each failure of the driver has its name") {
  bench b;
  auto chip = b.chip(0);
  for (const auto& [said, name] :
       {std::pair{bus_error::timeout, error::timeout}, std::pair{bus_error::fault, error::fault},
        std::pair{bus_error::arbitration, error::fault}}) {
    b.fail_next(said, 0);
    const auto got = exec::run(asks<1>(chip, 0), b.bus);
    REQUIRE(!got);
    CHECK(got.error() == name);
  }
  CHECK(exec::run(asks<1>(chip, 0), b.bus).has_value());
}

TEST_CASE("immediate: one transaction for each poll, so tasks that never pause take turns") {
  bench b;
  auto one = b.chip(0);
  auto two = b.chip(1);
  auto work = both(asks_on(one, 3), asks_on(two, 3));
  work.handle().resume();
  CHECK(b.sync.asked.empty()); // not before the first poll
  CHECK(b.bus.next_due() == time::instant::min());
  CHECK(b.bus.poll());
  CHECK_EQ(b.sync.asked.size(), 1u);
  while (b.bus.poll())
    ;
  CHECK(work.done());
  CHECK(b.sync.asked == (std::vector<unsigned>{0, 1, 0, 1, 0, 1}));
  CHECK(b.bus.next_due() == time::instant::max());
}

TEST_CASE("immediate: a stop before its turn ends it, and nothing is sent") {
  bench b;
  auto chip = b.chip(0);
  const auto got = exec::run(stopped_in_the_queue(chip), b.bus);
  REQUIRE(!got);
  CHECK(got.error() == error::canceled);
  CHECK(b.sync.asked.empty());
}

TEST_CASE("immediate: a task that goes away while it waits takes its transaction with it") {
  bench b;
  auto one = b.chip(0);
  auto two = b.chip(1);
  auto stays = asks<1>(one, 0);
  stays.handle().resume();
  {
    auto goes = asks<1>(two, 0);
    goes.handle().resume();
    CHECK_EQ(b.pool.available(), 6u);
  }
  CHECK_EQ(b.pool.available(), 7u); // its buffer is back
  while (b.bus.poll())
    ;
  CHECK(stays.done());
  CHECK(b.sync.asked == std::vector<unsigned>{0});
}

namespace {
// A driver that knows its clocks and its chip selects.
struct told : driver {
  std::uint32_t selects = 2;
  [[nodiscard]] std::uint32_t clock_hz(std::uint32_t max_hz) const noexcept {
    return max_hz < 2'000 ? 0 : max_hz / 2;
  }
  [[nodiscard]] std::uint32_t chip_selects() const noexcept { return selects; }
};
} // namespace

TEST_CASE("immediate: a driver that tells its clocks and its chip selects is asked") {
  told sync;
  spi::immediate bus(sync);
  CHECK(bus.attach({.chip_select = 0, .max_hz = 1'999}).error() == error::unsupported);
  CHECK(bus.attach({.chip_select = 2, .max_hz = 2'000}).error() == error::invalid_argument);
  auto last = bus.attach({.chip_select = 1, .max_hz = 3'000});
  REQUIRE(last.has_value());
  CHECK_EQ(last->clock_hz(), 1'500u);
  CHECK(last->rate(8'000).has_value());
  CHECK_EQ(last->clock_hz(), 4'000u);
  CHECK_EQ(last->config().max_hz, 8'000u);
  CHECK(last->rate(1'999).error() == error::unsupported);
  CHECK(last->rate(0).error() == error::invalid_argument);
  CHECK_EQ(last->clock_hz(), 4'000u); // a refusal changes nothing
  CHECK_EQ(last->config().max_hz, 8'000u);
  auto moved = std::move(*last);
  CHECK(last->rate(8'000).error() == error::invalid_argument);
  CHECK(bus.attach({.chip_select = 1, .max_hz = 3'000}).error() == error::in_use);
  moved = {};
  CHECK(bus.attach({.chip_select = 1, .max_hz = 3'000}).has_value());
  sync.selects = 100; // more than this bus can tell apart
  CHECK(bus.attach({.chip_select = 31, .max_hz = 3'000}).has_value());
  CHECK(bus.attach({.chip_select = 32, .max_hz = 3'000}).error() == error::invalid_argument);
}
