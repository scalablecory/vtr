// tmp117::thermometer over the register model: what each look finds, does and says.
#include <array>
#include <cstdint>
#include <utility>
#include <vtr/i2c/i2c.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/tmp117.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

#include "bench.hpp"

using namespace vtr;
namespace sb = vtr::serial_bus;
namespace t = vtr::ti::tmp117;
using sb::device_error;
using ti_bench::thermometer_bench;

namespace {
constexpr t::config often{.cycle = 2, .average = t::averaging::x8}; // every 250 ms
constexpr std::uint32_t second = 1000;                              // in milliseconds
} // namespace

TEST_CASE("thermometer: the first look sets the sensor up, and then each value is new") {
  thermometer_bench b;
  b.part.celsius = 20;
  auto v = b.look(often);
  REQUIRE(!v);
  CHECK(v.error() == device_error::empty);
  CHECK_EQ(static_cast<unsigned>(b.part.reg(1) & t::cfg::writable), t::config_word(often, 0));
  for (const double celsius : {20.0, 31.25, -4.5}) {
    b.part.celsius = celsius;
    b.pass(second);
    v = b.look(often);
    REQUIRE(v);
    CHECK_EQ(v->celsius(), celsius);
    v = b.look(often); // no time has passed: the same value is not given twice
    REQUIRE(!v);
    CHECK(v.error() == device_error::empty);
  }
}

TEST_CASE("thermometer: a sensor that is plugged in later is found, and until then it says why") {
  thermometer_bench b;
  b.part.nak = true;
  for (int look = 0; look < 3; ++look) {
    const auto v = b.look(often);
    REQUIRE(!v);
    CHECK(v.error() == device_error::nak_address);
  }
  CHECK_EQ(b.clock.us.now_us(), 0u); // a missing sensor holds nobody up
  b.part.nak = false;
  b.part.power_on();
  const auto begun = b.look(often);
  REQUIRE(!begun);
  CHECK(begun.error() == device_error::empty);
  // The settings came after the factory's were loaded, which takes 1.5 ms.
  CHECK_EQ(b.clock.us.now_us(), 2000u);
  CHECK_EQ(b.part.ignored_writes, 0u);
  b.pass(second);
  CHECK(b.look(often).has_value());
}

TEST_CASE("thermometer: one that lost its power is set up again, and gives no value of before") {
  thermometer_bench b;
  (void)b.look(often);
  b.pass(second);
  REQUIRE(b.look(often));
  b.part.power_on(); // between two looks: the factory's settings are back
  b.pass(second);
  const auto v = b.look(often);
  REQUIRE(!v);
  CHECK(v.error() == device_error::empty);
  CHECK_EQ(static_cast<unsigned>(b.part.reg(1) & t::cfg::writable), t::config_word(often, 0));
  b.pass(second);
  CHECK(b.look(often).has_value());
}

TEST_CASE("thermometer: another part is left alone") {
  thermometer_bench b;
  b.part.device_id = 0x0190;
  const auto before = b.part.reg(1);
  const auto v = b.look(often);
  REQUIRE(!v);
  CHECK(v.error() == device_error::wrong_id);
  CHECK_EQ(b.part.reg(1), before);
}

TEST_CASE("thermometer: one that was exchanged for another part is not read any more") {
  thermometer_bench b;
  (void)b.look(often);
  b.pass(second);
  REQUIRE(b.look(often));
  b.part.power_on(); // the other part, with the factory's settings
  b.part.device_id = 0x0190;
  b.pass(second);
  for (const t::config& wanted : {often, t::config{}, often}) {
    const auto v = b.look(wanted);
    REQUIRE(!v);
    CHECK(v.error() == device_error::wrong_id);
  }
}

TEST_CASE("thermometer: the identity is asked also when the settings are right already") {
  thermometer_bench b;
  b.part.device_id = 0x0190;
  b.pass(second);
  for (int look = 0; look < 2; ++look) {
    const auto v = b.look(t::config{}); // the factory's settings
    REQUIRE(!v);
    CHECK(v.error() == device_error::wrong_id);
  }
  b.part.device_id = 0x0117;
  CHECK(b.look(t::config{}).has_value()); // what it measured meanwhile
  const auto before = b.wire.transactions();
  b.pass(second);
  CHECK(b.look(t::config{}).has_value());
  CHECK_EQ(b.wire.transactions() - before, 2u); // and it is asked no more
}

TEST_CASE("thermometer: a value that the bus failed to bring is there at the next look, once") {
  thermometer_bench b;
  (void)b.look(often);
  b.part.celsius = 31.25;
  b.pass(second);
  // The configuration comes, and its read clears Data_Ready; the temperature does not.
  b.wire.inject({.transaction = b.wire.transactions() + 1, .error = sb::bus_error::timeout});
  const auto lost = b.look(often);
  REQUIRE(!lost);
  CHECK(lost.error() == device_error::timeout);
  const auto v = b.look(often);
  REQUIRE(v);
  CHECK_EQ(v->celsius(), 31.25);
  const auto again = b.look(often);
  REQUIRE(!again);
  CHECK(again.error() == device_error::empty);
}

TEST_CASE("thermometer: a value that is owed is forgotten when the sensor starts anew") {
  thermometer_bench b;
  (void)b.look(often);
  b.pass(second);
  b.wire.inject({.transaction = b.wire.transactions() + 1, .error = sb::bus_error::timeout});
  const auto lost = b.look(often);
  REQUIRE(!lost);
  REQUIRE(lost.error() == device_error::timeout); // one is owed now
  b.part.power_on();
  b.pass(2);
  const auto v = b.look(often);
  REQUIRE(!v);
  CHECK(v.error() == device_error::empty);
}

TEST_CASE("thermometer: a failure at any transfer of the set-up is told, and mended by a look") {
  // Settings, identity, start, the settings written, read back.
  for (std::uint64_t at = 0; at < 5; ++at) {
    thermometer_bench b;
    b.pass(second);
    b.wire.inject({.transaction = at, .error = sb::bus_error::arbitration});
    const auto broken = b.look(often);
    REQUIRE(!broken);
    CHECK(broken.error() == device_error::arbitration);
    CHECK_EQ(b.wire.transactions(), at + 1);
    b.pass(second);
    (void)b.look(often);
    b.pass(second);
    CHECK(b.look(often).has_value());
  }
}

TEST_CASE("thermometer: a start that never ends is not_ready after ten milliseconds") {
  thermometer_bench b;
  b.part.eeprom_stuck = true;
  const auto v = b.look(often);
  REQUIRE(!v);
  CHECK(v.error() == device_error::not_ready);
  CHECK_EQ(b.clock.us.now_us(), 10'000u);
  CHECK_EQ(b.wire.transactions(), 2u + 11u); // a look at once and one after each millisecond
}

TEST_CASE("thermometer: settings that do not stay, and a value that cannot be, are said") {
  thermometer_bench b;
  b.pass(second);
  // Its power fails for a moment just before the settings are written, so it ignores them.
  b.power_fails_before = 3;
  const auto lost = b.look(often);
  REQUIRE(!lost);
  CHECK(lost.error() == device_error::verify_failed);
  CHECK_EQ(b.part.ignored_writes, 1u);

  thermometer_bench hot;
  (void)hot.look(often);
  hot.part.celsius = 200;
  hot.pass(second);
  const auto nonsense = hot.look(often);
  REQUIRE(!nonsense);
  CHECK(nonsense.error() == device_error::bad_value);
  hot.part.celsius = 25;
  hot.pass(second);
  CHECK(hot.look(often).has_value());
}

TEST_CASE("thermometer: a cycle out of range is refused before the bus, and the mode ignored") {
  thermometer_bench b;
  const auto v = b.look({.cycle = 8});
  REQUIRE(!v);
  CHECK(v.error() == device_error::out_of_range);
  CHECK_EQ(b.wire.transactions(), 0u);
  (void)b.look({.conversion_mode = t::mode::shutdown, .cycle = 2});
  CHECK_EQ(b.part.mode(), 0u);
}

TEST_CASE("thermometer: each failure of a controller has its own name for a device") {
  using i2c::error;
  const std::array<std::pair<error, device_error>, 9> named{
      {{error::nack_address, device_error::nak_address},
       {error::nack_data, device_error::nak_data},
       {error::arbitration_lost, device_error::arbitration},
       {error::bus_stuck, device_error::arbitration},
       {error::timeout, device_error::timeout},
       {error::clock_stretch_timeout, device_error::timeout},
       {error::fault, device_error::fault},
       {error::no_buffer_space, device_error::fault},
       {error::late, device_error::fault}}};
  for (const auto& [from, to] : named)
    CHECK(t::detail::error_of(from) == to);
}
