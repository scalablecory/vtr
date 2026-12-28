// What a chip's driver is written with (driver.hpp): the bytes that each call puts on the bus,
// what comes back, how long a wait lasts, and which failures it does not hide. And the
// controller made of pins (pin_spi.hpp), against a chip that looks at the wires.
#include <array>
#include <climits>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/serial_bus/driver.hpp>
#include <vtr/serial_bus/pin_spi.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>

namespace sb = vtr::serial_bus;
using vtr::time::microseconds;
using vtr::time::milliseconds;
using vtr::time::nanoseconds;
using byte_list = std::vector<std::uint8_t>;

namespace {

// Registers of a byte each, and a record of every transaction. The first byte written chooses
// the register, and each byte after it moves to the next.
struct chip_model final : sb::sim::i2c_target {
  std::array<std::uint8_t, 256> registers{};
  std::vector<byte_list> writes; // the bytes of each write part, one list for each
  int stops = 0;
  std::uint8_t next = 0;
  bool start(bool read) noexcept override {
    if (!read)
      writes.emplace_back();
    return true;
  }
  bool write(std::uint8_t byte) noexcept override {
    if (writes.back().empty())
      next = byte;
    else
      registers[next++] = byte;
    writes.back().push_back(byte);
    return true;
  }
  std::uint8_t read() noexcept override { return registers[next++]; }
  void stop() noexcept override { ++stops; }
};

struct bench {
  sb::sim::clock clock;
  sb::sim::i2c_controller<1> bus;
  chip_model model;
  sb::i2c_device<sb::sim::i2c_controller<1>> chip{bus, 0x48};
  bench() { bus.attach(0x48, model); }
};

namespace reg {
constexpr sb::register_of<std::uint8_t> status{0x02};
constexpr sb::register_of<std::uint16_t> big{0x10};
constexpr sb::register_of<std::uint16_t, std::endian::little> little{0x20};
constexpr sb::register_of<std::int16_t> cold{0x30};
constexpr sb::register_of<std::uint32_t> wide{0x40};
constexpr sb::register_of<std::uint32_t, std::endian::little> wide_little{0x50};
} // namespace reg

} // namespace

static_assert(sb::bytes(0x1234, 0x1ff, -1) == std::array<std::uint8_t, 3>{0x34, 0xff, 0xff});
static_assert(sizeof(reg::wide) == 1); // a constant that holds the number alone
static_assert(sb::register_value<std::int32_t> && !sb::register_value<bool> &&
              !sb::register_value<std::uint64_t>);

TEST_CASE("driver: a register is read by its number, in one transaction, in its byte order") {
  bench b;
  b.model.registers[0x02] = 0xa5;
  b.model.registers[0x10] = b.model.registers[0x20] = 0x12;
  b.model.registers[0x11] = b.model.registers[0x21] = 0x34;
  b.model.registers[0x30] = 0xff;
  b.model.registers[0x31] = 0x80;
  for (std::uint8_t i = 0; i < 4; ++i)
    b.model.registers[0x40 + i] = b.model.registers[0x50 + i] = static_cast<std::uint8_t>(i + 1);
  CHECK_EQ(sb::read_register(b.chip, reg::status).value_or(0), 0xa5u);
  CHECK_EQ(b.model.stops, 1); // a repeated START, and no STOP between
  CHECK((b.model.writes == std::vector<byte_list>{{0x02}}));
  CHECK_EQ(sb::read_register(b.chip, reg::big).value_or(0), 0x1234u);
  CHECK_EQ(sb::read_register(b.chip, reg::little).value_or(0), 0x3412u);
  CHECK_EQ(sb::read_register(b.chip, reg::cold).value_or(0), -128);
  CHECK_EQ(sb::read_register(b.chip, reg::wide).value_or(0), 0x01020304u);
  CHECK_EQ(sb::read_register(b.chip, reg::wide_little).value_or(0), 0x04030201u);
}

TEST_CASE("driver: a register is written with its number in front, in its byte order") {
  bench b;
  REQUIRE(sb::write_register(b.chip, reg::status, 0x5a));
  REQUIRE(sb::write_register(b.chip, reg::big, 0x1234));
  REQUIRE(sb::write_register(b.chip, reg::little, 0x1234));
  REQUIRE(sb::write_register(b.chip, reg::cold, -2));
  REQUIRE(sb::write_register(b.chip, reg::wide, 0x01020304u));
  CHECK((b.model.writes == std::vector<byte_list>{{0x02, 0x5a},
                                                  {0x10, 0x12, 0x34},
                                                  {0x20, 0x34, 0x12},
                                                  {0x30, 0xff, 0xfe},
                                                  {0x40, 0x01, 0x02, 0x03, 0x04}}));
  CHECK_EQ(b.model.stops, 5); // one transaction each
}

TEST_CASE("driver: read_registers fills what it is given, from the first number on") {
  bench b;
  for (std::uint8_t i = 0; i < 7; ++i)
    b.model.registers[0x60 + i] = static_cast<std::uint8_t>(0xc0 + i);
  std::array<std::uint8_t, 7> out{};
  REQUIRE(sb::read_registers(b.chip, 0x60, out));
  CHECK((out == std::array<std::uint8_t, 7>{0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6}));
  CHECK_EQ(b.model.stops, 1);
}

TEST_CASE("driver: a bus's error comes back as it was from every call") {
  for (const auto why :
       {sb::device_error::nak_address, sb::device_error::nak_data, sb::device_error::arbitration,
        sb::device_error::timeout, sb::device_error::fault}) {
    bench b;
    b.bus.inject({.transaction = 0, .error = why, .count = 0});
    std::array<std::uint8_t, 2> out{};
    CHECK(sb::read_register(b.chip, reg::big).error() == why);
    CHECK(sb::write_register(b.chip, reg::big, 1).error() == why);
    CHECK(sb::read_registers(b.chip, 0, out).error() == why);
    CHECK(sb::write<4>(b.chip, sb::bytes(1), out).error() == why);
    CHECK_EQ(b.bus.transactions(), 4u); // and nothing is asked twice
  }
}

TEST_CASE("driver: write puts the head and the body into one transaction") {
  bench b;
  const std::array<std::uint8_t, 4> data{1, 2, 3, 4};
  REQUIRE(sb::write<4>(b.chip, sb::bytes(0x0123 >> 8, 0x0123), data));
  REQUIRE(sb::write<4>(b.chip, sb::bytes(0x07), std::span(data).first(1)));
  REQUIRE(sb::write<4>(b.chip, sb::bytes(0x08), {}));
  CHECK((b.model.writes == std::vector<byte_list>{{0x01, 0x23, 1, 2, 3, 4}, {0x07, 1}, {0x08}}));
  CHECK_EQ(b.model.stops, 3);
}

TEST_CASE("driver: write refuses a body that is longer than its limit, and sends nothing") {
  bench b;
  const std::array<std::uint8_t, 5> data{};
  CHECK(sb::write<4>(b.chip, sb::bytes(0), data).error() == sb::device_error::out_of_range);
  CHECK_EQ(b.bus.transactions(), 0u);
}

TEST_CASE("driver: probe tells a missing chip from a bus that does not work") {
  bench b;
  CHECK(sb::probe(b.bus, 0x48).has_value());
  CHECK(sb::probe(b.bus, 0x49).error() == sb::device_error::nak_address);
  CHECK(b.model.writes.empty()); // it reads, and writes nothing
  b.bus.inject({.transaction = b.bus.transactions(), .error = sb::device_error::arbitration});
  CHECK(sb::probe(b.bus, 0x49).error() == sb::device_error::nak_address); // no target: first
  b.bus.inject({.transaction = b.bus.transactions(), .error = sb::device_error::arbitration});
  CHECK(sb::probe(b.bus, 0x48).error() == sb::device_error::arbitration);
}

// --- waits ------------------------------------------------------------------------------

namespace {
// A question with an answer from `ready_at` on, which counts how often it was asked.
struct question {
  const sb::sim::clock& clock;
  std::uint64_t ready_at;
  int& asked;
  sb::result<bool> operator()() noexcept {
    ++asked;
    return clock.now_us() >= ready_at;
  }
};
} // namespace

TEST_CASE("driver: wait_until asks at once, and pauses only after a no") {
  sb::sim::clock clock;
  int asked = 0;
  CHECK(sb::wait_until(clock, milliseconds(10), milliseconds(1), question{clock, 0, asked}));
  CHECK_EQ(asked, 1);
  CHECK_EQ(clock.waited_us(), 0u);
  CHECK(sb::wait_until(clock, milliseconds(10), milliseconds(1), question{clock, 2500, asked}));
  CHECK_EQ(clock.waited_us(), 3000u);
}

TEST_CASE("driver: wait_until asks for the last time when its limit is over") {
  sb::sim::clock clock;
  int asked = 0;
  CHECK(sb::wait_until(clock, milliseconds(10), milliseconds(3), question{clock, 10'000, asked}));
  CHECK_EQ(asked, 5); // at 0, 3, 6, 9 and 10 ms
  CHECK_EQ(clock.waited_us(), 10'000u);

  const auto start = clock.now_us();
  asked = 0;
  const auto late = sb::wait_until(clock, milliseconds(10), milliseconds(3),
                                   question{clock, start + 10'001, asked});
  CHECK(late.error() == sb::device_error::not_ready);
  CHECK_EQ(asked, 5);
  CHECK_EQ(clock.now_us() - start, 10'000u);
}

TEST_CASE("driver: wait_until ends for odd limits and pauses too") {
  sb::sim::clock clock;
  int asked = 0;
  const auto wait = [&](vtr::time::duration limit, vtr::time::duration every) {
    asked = 0;
    return sb::wait_until(clock, limit, every, question{clock, ~0ull, asked}).error();
  };
  CHECK(wait({}, milliseconds(1)) == sb::device_error::not_ready);
  CHECK_EQ(asked, 1);
  CHECK(wait(milliseconds(-5), milliseconds(1)) == sb::device_error::not_ready);
  CHECK_EQ(asked, 1);
  CHECK_EQ(clock.waited_us(), 0u);
  CHECK(wait(microseconds(7), {}) == sb::device_error::not_ready); // no pause is one of 1 us
  CHECK_EQ(asked, 8);
  CHECK(wait(nanoseconds(1500), nanoseconds(1)) == sb::device_error::not_ready);
  CHECK_EQ(asked, 3); // rounded up: 2 us, in steps of 1
  const auto before = clock.waited_us();
  CHECK(wait(vtr::time::seconds(100'000), vtr::time::seconds(3000)) == sb::device_error::not_ready);
  CHECK_EQ(clock.waited_us() - before, std::uint64_t{UINT32_MAX}); // what a delay can count
}

TEST_CASE("driver: an error in the question ends the wait at once") {
  sb::sim::clock clock;
  int asked = 0;
  const auto done =
      sb::wait_until(clock, milliseconds(10), milliseconds(1), [&]() noexcept -> sb::result<bool> {
        if (++asked == 3)
          return std::unexpected(sb::device_error::timeout);
        return false;
      });
  CHECK(done.error() == sb::device_error::timeout);
  CHECK_EQ(asked, 3);
  CHECK_EQ(clock.waited_us(), 2000u);
}

TEST_CASE("driver: when_ready asks a chip that refuses its address again, each millisecond") {
  sb::sim::clock clock;
  int asked = 0;
  const auto answers_at = [&](std::uint64_t us) {
    asked = 0;
    return [&, us]() noexcept -> sb::result<void> {
      ++asked;
      if (clock.now_us() < us)
        return std::unexpected(sb::device_error::nak_address);
      return {};
    };
  };
  CHECK(sb::when_ready(clock, milliseconds(10), answers_at(0)));
  CHECK_EQ(asked, 1);
  CHECK_EQ(clock.waited_us(), 0u);
  CHECK(sb::when_ready(clock, milliseconds(10), answers_at(4500)));
  CHECK_EQ(asked, 6);
  CHECK_EQ(clock.now_us(), 5000u);
  // One that never answers: nak_address, after the whole limit and not before.
  const auto gone = sb::when_ready(clock, microseconds(10'500), answers_at(~0ull));
  CHECK(gone.error() == sb::device_error::nak_address);
  CHECK_EQ(asked, 12); // at 0, 1 ... 10 and 10.5 ms
  CHECK_EQ(clock.now_us(), 15'500u);
}

TEST_CASE("driver: when_ready repeats nothing but a refused address") {
  for (const auto why :
       {sb::device_error::nak_data, sb::device_error::arbitration, sb::device_error::timeout,
        sb::device_error::fault, sb::device_error::not_ready, sb::device_error::out_of_range}) {
    sb::sim::clock clock;
    int asked = 0;
    const auto done = sb::when_ready(clock, milliseconds(10), [&]() noexcept -> sb::result<void> {
      ++asked;
      return std::unexpected(why);
    });
    CHECK(done.error() == why);
    CHECK_EQ(asked, 1);
    CHECK_EQ(clock.waited_us(), 0u);
  }
}

namespace {
// A chip that starts something at each command and is deaf until it is done, so also to its
// address in the middle of a transaction.
struct starts_at_a_command final : sb::sim::i2c_target {
  explicit starts_at_a_command(const sb::sim::clock& time) noexcept : clock(&time) {}
  const sb::sim::clock* clock;
  std::uint64_t deaf_until = 0;
  int started = 0;
  bool start(bool) noexcept override { return clock->now_us() >= deaf_until; }
  bool write(std::uint8_t) noexcept override {
    ++started;
    deaf_until = clock->now_us() + 2'500;
    return true;
  }
  std::uint8_t read() noexcept override { return 0x5a; }
};
} // namespace

TEST_CASE("driver: a command goes out once when when_ready is around the read alone") {
  sb::sim::clock clock;
  sb::sim::i2c_controller<1> bus;
  starts_at_a_command target{clock};
  REQUIRE(bus.attach(0x40, target));
  sb::i2c_device chip{bus, 0x40};
  std::array<std::uint8_t, 1> in{};
  // Around both the chip never gets to its answer: each repeat starts it anew.
  const auto both =
      sb::when_ready(clock, milliseconds(10), [&] { return chip.write_read(sb::bytes(0xf3), in); });
  CHECK(both.error() == sb::device_error::nak_address);
  CHECK(target.started > 1);

  clock.advance(10'000);
  target.started = 0;
  REQUIRE(chip.write(sb::bytes(0xf3)));
  REQUIRE(sb::when_ready(clock, milliseconds(10), [&] { return chip.read(in); }));
  CHECK_EQ(target.started, 1);
  CHECK_EQ(in[0], 0x5a);
}

// --- the controller made of pins --------------------------------------------------------

namespace {

// The wires, as a chip on them sees them: it checks the clock's rest, shifts bits in on one
// edge and out on the other, and answers with each byte that it got before, plus one.
struct wires {
  sb::sim::clock clock;
  bool level_clock = true, level_out = false;
  std::array<bool, 2> level_select{};
  sb::spi_mode mode = sb::spi_mode::mode0;
  int chip = -1; // the one that is selected
  int selects = 0;
  bool rested = true;             // the clock stood at its rest whenever a select moved
  std::uint64_t edge_at = 0;      // the last edge of the clock
  std::uint64_t shortest = ~0ull; // the shortest time between two edges, or edge and select
  byte_list got;
  unsigned shift_in = 0, shift_out = 0;
  int edges = 0;
  bool answer = true;
  std::uint64_t shown_at = 0; // when the chip changed its answer

  bool cpol() const { return (static_cast<unsigned>(mode) & 2u) != 0; }
  bool cpha() const { return (static_cast<unsigned>(mode) & 1u) != 0; }
  void gap() {
    shortest = std::min(shortest, clock.now_us() - edge_at);
    edge_at = clock.now_us();
  }
  void set_clock(bool level) {
    if (level == level_clock)
      return;
    level_clock = level;
    if (chip < 0)
      return;
    gap();
    const bool leading = level != cpol();
    if (leading == !cpha()) { // the edge at which each side reads
      shift_in = (shift_in << 1 | (level_out ? 1u : 0u)) & 0xff;
      if (++edges % 8 == 0) {
        got.push_back(static_cast<std::uint8_t>(shift_in));
        shift_out = (shift_in + 1) & 0xff;
      }
    } else { // the edge at which the chip shows its next bit
      show();
    }
  }
  // A line takes some time to change: in the microsecond of its edge it is still wrong.
  bool answered() const { return clock.now_us() > shown_at ? answer : !answer; }
  void show() {
    shown_at = clock.now_us();
    answer = (shift_out & 0x80) != 0;
    shift_out = shift_out << 1 & 0xff;
  }
  void set_select(int which, bool level) {
    rested = rested && level_clock == cpol();
    if (!level) {
      ++selects;
      chip = which;
      edges = 0;
      shift_out = 0;
      edge_at = clock.now_us();
      if (!cpha())
        show();
    } else if (chip == which) {
      gap();
      chip = -1;
    }
    level_select[static_cast<std::size_t>(which)] = level;
  }
};
struct clock_pin {
  wires& on;
  void write(bool level) noexcept { on.set_clock(level); }
};
struct out_pin {
  wires& on;
  void write(bool level) noexcept { on.level_out = level; }
};
struct in_pin {
  wires& on;
  bool read() noexcept { return on.answered(); }
};
struct select_pin {
  wires& on;
  int which;
  void write(bool level) noexcept { on.set_select(which, level); }
};

struct pin_bench {
  wires seen;
  clock_pin clock{seen};
  out_pin out{seen};
  in_pin in{seen};
  select_pin first{seen, 0}, second{seen, 1};
  sb::pin_spi<sb::sim::clock, clock_pin, out_pin, in_pin, select_pin, select_pin> bus{
      seen.clock, clock, out, in, first, second};
};

} // namespace

static_assert(sb::spi_controller<decltype(pin_bench::bus)>);

TEST_CASE("pin_spi: at rest every select is high and the clock low") {
  pin_bench b;
  CHECK((b.seen.level_select == std::array{true, true}));
  CHECK(!b.seen.level_clock);
}

TEST_CASE("pin_spi: bytes go both ways in all four modes, one select for each transfer") {
  pin_bench b;
  b.seen.rested = true; // from here on: at first the clock's level was anything
  for (const auto mode : {sb::spi_mode::mode0, sb::spi_mode::mode1, sb::spi_mode::mode2,
                          sb::spi_mode::mode3, sb::spi_mode::mode0}) {
    b.seen.mode = mode;
    b.seen.got.clear();
    b.seen.selects = 0;
    sb::spi_device chip(b.bus, {.chip_select = 0, .mode = mode, .max_hz = 1'000'000});
    std::array<std::uint8_t, 2> in{};
    REQUIRE(chip.transfer(sb::bytes(0xa5, 0x3c), in));
    CHECK((b.seen.got == byte_list{0xa5, 0x3c, 0x00, 0x00}));
    CHECK((in == std::array<std::uint8_t, 2>{0x3d, 0x01})); // each byte before it, plus one
    CHECK_EQ(b.seen.selects, 1);
    CHECK((b.seen.level_select == std::array{true, true}));
  }
  CHECK(b.seen.rested);
}

TEST_CASE("pin_spi: the second select means the second chip") {
  pin_bench b;
  int chip = -1;
  struct watching {
    wires& on;
    int& chip;
    void write(bool level) noexcept {
      chip = on.chip;
      on.set_clock(level);
    }
  } clock{b.seen, chip};
  sb::pin_spi bus(b.seen.clock, clock, b.out, b.in, b.first, b.second);
  REQUIRE(bus.transfer({.chip_select = 1, .max_hz = 1000}, sb::bytes(1), {}));
  CHECK_EQ(chip, 1);
  REQUIRE(bus.transfer({.chip_select = 0, .max_hz = 1000}, sb::bytes(1), {}));
  CHECK_EQ(chip, 0);
}

TEST_CASE("pin_spi: the clock is never faster than the chip takes") {
  struct {
    std::uint32_t max_hz;
    std::uint64_t half_us;
  } const cases[] = {{1, 500'000}, {100'000, 5}, {300'000, 2}, {500'000, 1}, {UINT32_MAX, 1}};
  for (const auto& c : cases) {
    pin_bench b;
    REQUIRE(b.bus.transfer({.max_hz = c.max_hz}, sb::bytes(0x55), {}));
    CHECK_EQ(b.seen.shortest, c.half_us);
  }
}

TEST_CASE("pin_spi: a select that is not there or no speed is a fault, and no pin moves") {
  pin_bench b;
  const auto before = b.seen.clock.now_us();
  CHECK(b.bus.transfer({.chip_select = 2, .max_hz = 1000}, sb::bytes(1), {}).error() ==
        sb::device_error::fault);
  CHECK(b.bus.transfer({.chip_select = 0}, sb::bytes(1), {}).error() == sb::device_error::fault);
  CHECK_EQ(b.seen.selects, 0);
  CHECK_EQ(b.seen.clock.now_us(), before);
}
