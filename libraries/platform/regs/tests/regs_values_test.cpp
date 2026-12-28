// Fields that are values, whose access comes from the register: what each operation writes, on
// a simulated register and on the bus; waiting with a bound; groups of registers; and a
// model's hooks as lambdas.
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>
#include <vtr/regs/array.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/regs/wait.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::regs;
using namespace std::chrono_literals;

namespace {
enum class speed : std::uint8_t { slow, fast, faster, fastest };

struct control : reg<0x00, std::uint32_t, access::rw, ro<12>, w1c<8, 9>, w1s<10>, sc<31>> {
  static constexpr bit<0> enable{};
  static constexpr bits<1, 2, speed> rate{};
  static constexpr bits<16, 8> count{};
  static constexpr bits<8, 2> errors{};
  static constexpr bit<8> write_error{};
  static constexpr bit<10> ring{};
  static constexpr bit<12> busy{};
  static constexpr bit<31> reset{};
};
struct status : reg<0x04, std::uint32_t, access::w1c> {
  static constexpr bit<0> rx{};
  static constexpr bit<1> tx{};
};
struct command : reg<0x08, std::uint32_t, access::wo> {
  static constexpr bits<0, 8> op{};
  static constexpr bits<8, 8> argument{};
};
struct popped : reg<0x0c, std::uint32_t, access::rw, rc<0>> {
  static constexpr bit<4> plain{};
};
struct byte_wide : reg<0x10, std::uint8_t, access::rw> {
  static constexpr bits<0, 4> low{};
  static constexpr bits<4, 4> high{};
};
struct wide : reg<0x18, std::uint64_t, access::rw, w1c<63>> {
  static constexpr bits<0, 63> most{};
  static constexpr bit<63> top{};
};

// One of eight, at an offset from the start of its group.
struct transfer : reg<0x0c, std::uint32_t, access::rw> {
  static constexpr bit<3> on{};
};

struct one_access {
  bool write;
  std::uint32_t offset;
  std::uint64_t value;
  bool operator==(const one_access&) const = default;
};

// The device, and a list of what the driver did to it.
struct bench {
  sim_space<8> chip;
  std::vector<one_access> seen;
  auto device() {
    auto note = [this](bool write, std::uint32_t offset, unsigned, std::uint64_t value) {
      seen.push_back({write, offset, value});
    };
    return block(traced_bus(chip.bus(), note));
  }
};

template <class Device, class Field>
concept settable = requires(Device device, Field field) { device.set(field, true); };
template <class Device, class Field>
concept clearable = requires(Device device, Field field) { device.clear(field); };
template <class Device, class Field>
concept triggerable = requires(Device device, Field field) { device.trigger(field); };
template <class Device, class Field>
concept gettable = requires(Device device, Field field) { device.get(field); };
template <class Value, class Field>
concept has_set = requires(Value v, Field field) { v.set(field(true)); };
template <class Value, class Field>
concept has_named_set = requires(Value v) { v.template set<Field>(true); };

using device = block<mmio_bus<>>;
} // namespace

TEST_CASE("regs: a field that is a value has the access of its bits") {
  CHECK(settable<device, decltype(control::enable)>);
  CHECK(!clearable<device, decltype(control::enable)>);
  CHECK(!triggerable<device, decltype(control::enable)>);

  CHECK(!settable<device, decltype(control::write_error)>);
  CHECK(clearable<device, decltype(control::write_error)>);
  CHECK(!settable<device, decltype(control::reset)>);
  CHECK(triggerable<device, decltype(control::reset)>);
  CHECK(triggerable<device, decltype(control::ring)>);
  CHECK(!settable<device, decltype(control::busy)>); // read only
  CHECK(gettable<device, decltype(control::busy)>);

  CHECK(clearable<device, decltype(status::rx)>); // from its register
  CHECK(!gettable<device, decltype(command::op)>);
  CHECK(!gettable<device, decltype(popped::plain)>); // the read takes the event beside it
}

TEST_CASE("regs: set with several fields is one read and one write, and flags stay up") {
  bench b;
  REQUIRE(b.chip.add(control{}));
  auto uart = b.device();
  const std::uint32_t flags = 1u << 31 | 1u << 12 | 1u << 10 | 3u << 8;
  b.chip.poke(control::offset, flags | 7u << 16 | 6u);

  uart.set(control::enable(true), control::rate(speed::fast));

  CHECK(b.seen == std::vector<one_access>(
                      {{false, 0, flags | 7u << 16 | 6u}, {true, 0, 1u << 12 | 7u << 16 | 3u}}));
  CHECK_EQ(b.chip.peek(control::offset), flags | 7u << 16 | 3u);
  CHECK(uart.get(control::enable));
  CHECK(uart.get(control::rate) == speed::fast);
  uart.set(control::count, 0x1ff); // wider than the field: cut
  CHECK_EQ(uart.get(control::count), 0xffu);
  CHECK_EQ(uart.get(control::errors), 3u);
  CHECK_EQ(b.chip.faults(), 0u);
}

TEST_CASE("regs: clear and trigger of a field that is a value touch its bits only") {
  bench b;
  REQUIRE(b.chip.add(control{}));
  REQUIRE(b.chip.add(status{}));
  auto uart = b.device();
  b.chip.poke(control::offset, 3u << 8 | 5u);

  uart.clear(control::write_error);
  CHECK_EQ(b.chip.peek(control::offset), 1u << 9 | 5u);
  uart.trigger(control::reset);
  CHECK_EQ(b.chip.peek(control::offset), 1u << 31 | 1u << 9 | 5u);
  uart.trigger(control::ring);
  CHECK_EQ(b.chip.peek(control::offset), 1u << 31 | 1u << 10 | 1u << 9 | 5u);

  b.seen.clear();
  b.chip.poke(status::offset, 3);
  uart.clear(status::rx);
  CHECK(b.seen == std::vector<one_access>({{true, status::offset, 1}})); // no read
  CHECK(!uart.get(status::rx));
  CHECK(uart.get(status::tx));
}

TEST_CASE("regs: set reads nothing where there is nothing to keep") {
  bench b;
  REQUIRE(b.chip.add(command{}));
  REQUIRE(b.chip.add(byte_wide{}));
  auto uart = b.device();
  uart.set(command::op(0x21), command::argument(7));
  uart.set(byte_wide::low(0xa), byte_wide::high(0x5)); // the whole register
  CHECK(b.seen ==
        std::vector<one_access>({{true, command::offset, 0x721}, {true, byte_wide::offset, 0x5a}}));
}

TEST_CASE("regs: a register of 64 bits keeps the flag in its last bit") {
  bench b;
  REQUIRE(b.chip.add(wide{}));
  auto uart = b.device();
  b.chip.poke(wide::offset, 1ull << 63 | 5);
  uart.set(wide::most, 0x7fff'ffff'ffff'ffffull);
  CHECK_EQ(b.chip.peek(wide::offset), ~0ull);
  uart.clear(wide::top);
  CHECK_EQ(b.chip.peek(wide::offset), 0x7fff'ffff'ffff'ffffull);
}

TEST_CASE("regs: a value read whole gives its fields, and one is written whole") {
  bench b;
  REQUIRE(b.chip.add(control{}));
  auto uart = b.device();
  uart.write(control{}, 0x0003'0005u);
  const auto seen = uart.read(control{});
  CHECK(seen.get(control::enable));
  CHECK(seen.get(control::rate) == speed::faster);
  CHECK_EQ(seen.get(control::count), 3u);
  // A value that is built to be written whole sets flags too: that is meant.
  uart.write(value<control>().set(control::write_error(true), control::count(9)));
  CHECK_EQ(b.seen.back().value, 9u << 16 | 1u << 8);
  b.chip.poke(control::offset, 1u << 12);
  uart.write(control{}, 5u);
  CHECK(uart.get(control::busy)); // the chip's own, whatever is written
}

TEST_CASE("regs: modify's value sets plain fields, not flags or read-only ones") {
  CHECK(has_set<change<control>, decltype(control::enable)>);
  CHECK(!has_set<change<control>, decltype(control::write_error)>);
  CHECK(!has_set<change<control>, decltype(control::reset)>);
  CHECK(!has_set<change<control>, decltype(control::busy)>);
  CHECK(has_named_set<change<control>, decltype(control::enable)>);
  CHECK(!has_named_set<change<control>, decltype(control::write_error)>);

  bench b;
  REQUIRE(b.chip.add(control{}));
  auto uart = b.device();
  b.chip.poke(control::offset, 1u << 8 | 1u << 16);
  uart.modify<control>(
      [](auto& c) { c.set(control::count(c.get(control::count) + 1)).set(control::enable(true)); });
  CHECK_EQ(b.chip.peek(control::offset), 1u << 8 | 2u << 16 | 1u);
  uart.modify<control>([](auto& c) { c = value<control>(6); }); // whole
  CHECK_EQ(b.chip.peek(control::offset), 1u << 8 | 6u);
}

namespace {
// Moves on by a millisecond at each reading, as if each look took so long.
struct slow_clock {
  std::chrono::milliseconds at{0};
  std::chrono::milliseconds now() noexcept { return at += 1ms; }
};
} // namespace

TEST_CASE("regs: a wait ends when the field is as wanted, or at its limit") {
  sim_space<1> chip;
  int looks = 0, full_for = 3;
  REQUIRE(chip.add(status{}, on_read([&] { return status::rx(++looks <= full_for); })));
  block uart(chip.bus());

  slow_clock clock;
  CHECK(wait_until(uart, status::rx, false, 100ms, clock));
  CHECK_EQ(looks, 4);

  looks = 0, full_for = 1'000'000;
  CHECK(!wait_until(uart, status::rx, false, 10ms, clock));
  CHECK_EQ(looks, 10);
}

TEST_CASE("regs: a wait looks once more after the limit") {
  // The limit passes before the first look, as when an interrupt took the time.
  sim_space<1> chip;
  int looks = 0;
  REQUIRE(chip.add(status{}, on_read([&] { return status::rx(++looks == 1); })));
  block uart(chip.bus());
  slow_clock clock;
  CHECK(wait_until(uart, status::rx, true, 0ms, clock)); // there at the only look
  looks = 1;
  CHECK(!wait_until(uart, status::rx, true, 0ms, clock));
  CHECK_EQ(looks, 2);
}

TEST_CASE("regs: a group of registers is reached by its number, and there is no ninth of eight") {
  using channels = array<0x100, 0x40, 8>;
  sim_space<2> chip;
  REQUIRE(chip.add(0x100 + 0x0c, 4, access::rw));
  REQUIRE(chip.add(0x100 + 7 * 0x40 + 0x0c, 4, access::rw));
  block dma(chip.bus());

  at(dma, channels{}, 0).set(transfer::on(true));
  CHECK_EQ(chip.peek(0x10c), 8u);
  CHECK_EQ(chip.peek(0x2cc), 0u);
  auto last = at(dma, channels{}, 7);
  last.set(transfer::on(true));
  CHECK_EQ(chip.peek(0x2cc), 8u);
  CHECK(last.get(transfer::on));
  CHECK_EQ(chip.faults(), 0u);
  CHECK(vtr::testing::panics([&dma] { (void)at(dma, channels{}, 8); }));
}

TEST_CASE("regs: a model's hooks are lambdas, one for reads and one for writes") {
  sim_space<2> chip;
  std::vector<std::uint32_t> written;
  std::uint32_t next = 40;
  REQUIRE(chip.add(control{}, on_read([&next] { return ++next; }),
                   on_write([&written](std::uint32_t v) { written.push_back(v); })));
  block uart(chip.bus());
  CHECK_EQ(uart.read(control{}).raw(), 41u);
  uart.write(control{}, 5u);
  CHECK(written == std::vector<std::uint32_t>({5u}));
  CHECK_EQ(chip.peek(control::offset), 5u); // the model keeps what was written

  CHECK(!chip.add(control{})); // taken
  REQUIRE(chip.add(status{}));
  const auto [full, said] = vtr::testing::panics_with([&chip] { (void)chip.add(command{}); });
  CHECK(full);
  CHECK(said.find("no slot is left") != std::string::npos);
}

TEST_CASE("regs: a copy of a simulated chip has its own hooks") {
  sim_space<1> chip;
  REQUIRE(chip.add(status{}, on_read([n = 0u]() mutable { return ++n; })));
  sim_space<1> copy = chip;
  block one(chip.bus()), two(copy.bus());
  CHECK_EQ(one.read(status{}).raw(), 1u);
  CHECK_EQ(one.read(status{}).raw(), 2u);
  CHECK_EQ(two.read(status{}).raw(), 1u);
}
