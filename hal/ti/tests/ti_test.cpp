// The DAC8830 and TMP117 drivers against their register models (testing/dac8830_model.hpp,
// testing/tmp117_model.hpp), on the simulated buses, with the HAT's wiring: two DACs on one
// SPI bus (coarse and fine), three sensors at 0x48, 0x49 and 0x4A on one I2C bus.
#include <array>
#include <cstdint>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/dac8830.hpp>
#include <vtr/ti/testing/dac8830_model.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/ti/tmp117.hpp>

using namespace vtr;
namespace sb = vtr::serial_bus;
namespace d = vtr::ti::dac8830;
namespace t = vtr::ti::tmp117;
namespace m = vtr::ti::testing;

namespace {

using spi_bus = sb::sim::spi_controller<4>;
using i2c_bus = sb::sim::i2c_controller<4>;
using spi_dev = sb::spi_device<spi_bus>;
using i2c_dev = sb::i2c_device<i2c_bus>;

struct dacs {
  spi_bus bus;
  m::dac8830_model coarse_hw, fine_hw;
  spi_dev coarse_dev{bus, {2, d::spi_mode_required, 25'000'000}};
  spi_dev fine_dev{bus, {3, d::spi_mode_required, 25'000'000}};
  d::dac<spi_dev> coarse{coarse_dev}, fine{fine_dev};
  dacs() {
    (void)bus.attach(2, coarse_hw);
    (void)bus.attach(3, fine_hw);
  }
};

struct sensors {
  sb::sim::clock clock;
  i2c_bus bus;
  m::tmp117_model ocxo{clock}, tcxo{clock}, ref{clock};
  i2c_dev ocxo_dev{bus, 0x48}, tcxo_dev{bus, 0x49}, ref_dev{bus, 0x4A};
  t::sensor<i2c_dev, sb::sim::clock> s48{ocxo_dev, clock}, s49{tcxo_dev, clock},
      s4a{ref_dev, clock};
  sensors() {
    (void)bus.attach(0x48, ocxo);
    (void)bus.attach(0x49, tcxo);
    (void)bus.attach(0x4A, ref);
  }
};

} // namespace

// --- DAC8830 ----------------------------------------------------------------------------

TEST_CASE("dac8830: a write loads the code MSB first, in mode 0") {
  dacs h;
  CHECK(!h.coarse.code().has_value()); // nothing written yet: not assumed
  REQUIRE(h.coarse.write(0x8123));
  CHECK_EQ(h.coarse_hw.latch, 0x8123u);
  CHECK_EQ(h.coarse_hw.wrong_mode, 0u);
  CHECK_EQ(h.coarse_hw.odd_words, 0u);
  CHECK(h.coarse.code() == std::optional<std::uint16_t>(0x8123));
  CHECK_EQ(h.fine_hw.updates, 0u); // the other chip select untouched
  REQUIRE(h.fine.write(0x0001));
  CHECK_EQ(h.fine_hw.latch, 1u);
  CHECK_EQ(h.coarse_hw.latch, 0x8123u);
  CHECK_EQ(h.coarse.writes(), 1u);
}

TEST_CASE("dac8830: the full range, and the output it gives") {
  dacs h;
  for (const std::uint32_t c : {0u, 1u, 0x7FFFu, 0x8000u, 0xFFFEu, 0xFFFFu}) {
    REQUIRE(h.coarse.write(static_cast<std::uint16_t>(c)));
    CHECK_EQ(h.coarse_hw.latch, c);
  }
  CHECK(h.coarse_hw.volts(4.096) == d::volts(0xFFFF, 4.096));
  CHECK(d::volts(0x8000, 4.096) == 2.048);
}

TEST_CASE("dac8830: a write cut short is an error and forgets the code") {
  dacs h;
  REQUIRE(h.coarse.write(0x1234));
  h.bus.inject({.transaction = 1, .at_byte = 1, .error = sb::bus_error::fault});
  const auto e = h.coarse.write(0xABCD);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::fault);
  // The DAC latched a mix of the old and the new word: the driver does not claim a code.
  CHECK_EQ(h.coarse_hw.latch, 0x34ABu);
  CHECK(!h.coarse.code().has_value());
  CHECK_EQ(h.coarse.failures(), 1u);
  REQUIRE(h.coarse.write(0xABCD)); // rewriting restores the output
  CHECK_EQ(h.coarse_hw.latch, 0xABCDu);
  CHECK(h.coarse.code() == std::optional<std::uint16_t>(0xABCD));
}

TEST_CASE("dac8830: a transfer that fails after the word is still unknown") {
  dacs h;
  h.bus.inject({.transaction = 0, .at_byte = 9, .error = sb::bus_error::timeout});
  REQUIRE(!h.fine.write(0x4000));
  CHECK_EQ(h.fine_hw.latch, 0x4000u); // the device may well have it...
  CHECK(!h.fine.code().has_value());  // ...but the driver cannot know
}

// --- TMP117 -----------------------------------------------------------------------------

TEST_CASE("tmp117: probe checks the identity and waits out the EEPROM load") {
  sensors h;
  const auto rev = h.s48.probe();
  REQUIRE(rev);
  CHECK_EQ(*rev, 0u);
  CHECK(h.clock.now_us() >= 1'500u); // waited for EEPROM_Busy to clear
  CHECK(h.clock.now_us() < 1'500u + 2 * t::timing{}.poll_us);
}

TEST_CASE("tmp117: a part with another identity is refused") {
  sensors h;
  h.tcxo.device_id = 0x0119; // a TMP119
  const auto r = h.s49.probe();
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::wrong_id);
  h.tcxo.device_id = 0x3117; // another die revision of the TMP117: accepted
  const auto r2 = h.s49.probe();
  REQUIRE(r2);
  CHECK_EQ(*r2, 3u);
}

TEST_CASE("tmp117: an absent sensor is nak_address") {
  sensors h;
  h.ref.nak = true;
  const auto r = h.s4a.probe();
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::nak_address);
  i2c_dev nobody{h.bus, 0x4B};
  t::sensor<i2c_dev, sb::sim::clock> s(nobody, h.clock);
  CHECK(s.probe().error() == sb::device_error::nak_address);
}

TEST_CASE("tmp117: an EEPROM that never finishes loading is not_ready, after a bounded wait") {
  sensors h;
  h.ocxo.eeprom_stuck = true;
  const auto r = h.s48.probe();
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::not_ready);
  CHECK_EQ(h.clock.waited_us(), t::eeprom_busy_max_us); // the last look comes when it is over
  CHECK_EQ(h.s48.timeouts(), 1u);
}

TEST_CASE("tmp117: configure writes the configuration and reads it back") {
  sensors h;
  REQUIRE(h.s48.probe());
  const t::config c{t::mode::shutdown, 2, t::averaging::x32, true};
  REQUIRE(h.s48.configure(c));
  CHECK_EQ(h.ocxo.reg(1) & t::cfg::writable, t::config_word(c, 1));
  CHECK_EQ(h.ocxo.mode(), 1u);
  CHECK(h.s48.configuration() == c);
}

TEST_CASE("tmp117: a configuration written during the EEPROM load fails its read-back") {
  sensors h; // no probe: the POR load is still running, and the write is ignored
  const auto r = h.s48.configure({t::mode::shutdown, 4, t::averaging::none, false});
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::verify_failed);
  CHECK_EQ(h.ocxo.ignored_writes, 1u);
}

TEST_CASE("tmp117: a configuration out of range is refused before the bus") {
  sensors h;
  const auto before = h.bus.transactions();
  const auto r = h.s48.configure({t::mode::shutdown, 8, t::averaging::none, false});
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::out_of_range);
  CHECK_EQ(h.bus.transactions(), before);
}

TEST_CASE("tmp117: valid refuses a cycle over 7 and a mode or averaging past its enumerators") {
  CHECK(t::config{}.valid());
  CHECK(t::config{t::mode::continuous, 7, t::averaging::x64, true}.valid());
  CHECK(!t::config{t::mode::shutdown, 8, t::averaging::none, false}.valid());
  CHECK(!t::config{static_cast<t::mode>(2), 4, t::averaging::x8, false}.valid());
  CHECK(!t::config{t::mode::shutdown, 4, static_cast<t::averaging>(4), false}.valid());
  // Masked into the register, averaging 4 would be written as 0 and read back as such.
  sensors h;
  const auto before = h.bus.transactions();
  const auto r = h.s48.configure({t::mode::shutdown, 4, static_cast<t::averaging>(4), false});
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::out_of_range);
  CHECK_EQ(h.bus.transactions(), before);
}

TEST_CASE("tmp117: measure runs one conversion and reads it") {
  sensors h;
  REQUIRE(h.s49.probe());
  REQUIRE(h.s49.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  h.tcxo.celsius = 41.3;
  const std::uint64_t t0 = h.clock.now_us();
  const auto v = h.s49.measure();
  REQUIRE(v);
  CHECK_EQ(v->raw, static_cast<std::int16_t>(std::lround(41.3 * 128)));
  CHECK(v->celsius() > 41.29 && v->celsius() < 41.31);
  CHECK_EQ(v->millicelsius(), 41296);
  CHECK(h.clock.now_us() - t0 >= 15'500u); // it waited for the conversion
  CHECK(h.clock.now_us() - t0 < 15'500u + 2 * t::timing{}.poll_us);
  CHECK_EQ(h.tcxo.mode(), 1u); // back in shutdown
  CHECK_EQ(h.tcxo.conversions, 1u);
}

TEST_CASE("tmp117: measure does not take an earlier conversion for its own") {
  sensors h;
  h.ocxo.celsius = 20.0;
  h.clock.advance(5'000'000); // the part converts by itself from power-on; nobody looks
  REQUIRE(h.s48.probe());     // and does not read the configuration
  h.ocxo.celsius = 30.0;
  for (int round = 0; round < 3; ++round) { // one that starts late would stay late
    const auto v = h.s48.measure();
    REQUIRE(v);
    CHECK_EQ(v->raw, (30 + round) * 128);
    h.clock.advance(1'000'000);
    h.ocxo.celsius += 1.0;
  }
}

namespace {
// A bus on which each transaction takes its time, as on wires.
struct slow_dev {
  i2c_dev& chip;
  sb::sim::clock& clock;
  std::uint32_t takes_us;
  sb::bus_result<void> write_read(std::span<const std::uint8_t> out,
                                  std::span<std::uint8_t> in) noexcept {
    clock.advance(takes_us);
    return chip.write_read(out, in);
  }
  sb::bus_result<void> write(std::span<const std::uint8_t> out) noexcept {
    return write_read(out, {});
  }
  sb::bus_result<void> read(std::span<std::uint8_t> in) noexcept { return write_read({}, in); }
};
} // namespace

TEST_CASE("tmp117: measure is new also while the sensor converts by itself") {
  // The conversion of its own ends before, between and after the transfers of measure().
  int ended_before_ours = 0;
  for (std::uint32_t at_us = 0; at_us < 18'000; at_us += 100) {
    sensors h;
    slow_dev dev{h.ocxo_dev, h.clock, 300};
    t::sensor<slow_dev, sb::sim::clock> sensor{dev, h.clock};
    h.ocxo.celsius = 20.0;
    REQUIRE(sensor.probe());
    REQUIRE(sensor.configure({t::mode::continuous, 0, t::averaging::none, false}));
    h.clock.advance(at_us);
    h.ocxo.celsius = 30.0; // 20 is what a conversion before this moment has
    const auto before = h.ocxo.conversions;
    const std::uint64_t start = h.clock.now_us();
    const auto v = sensor.measure();
    REQUIRE(v);
    CHECK_EQ(v->raw, 30 * 128);
    CHECK(h.clock.now_us() - start >= 15'500u); // it is a conversion of measure()'s own
    ended_before_ours += h.ocxo.conversions - before == 2 ? 1 : 0;
  }
  CHECK(ended_before_ours > 0);
}

TEST_CASE("tmp117: negative temperatures") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  h.ocxo.celsius = -40.0078125;
  const auto v = h.s48.measure();
  REQUIRE(v);
  CHECK_EQ(v->raw, -5121);
  CHECK_EQ(v->millicelsius(), -40007);
}

TEST_CASE("tmp117: a conversion that never finishes is not_ready, after a bounded wait") {
  sensors h;
  REQUIRE(h.s4a.probe());
  REQUIRE(h.s4a.configure({t::mode::shutdown, 0, t::averaging::x8, false}));
  h.ref.never_converts = true;
  const std::uint64_t waited = h.clock.waited_us();
  const auto v = h.s4a.measure();
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::not_ready);
  CHECK_EQ(h.clock.waited_us() - waited, t::conversion_max_us * 8);
}

TEST_CASE("tmp117: a register that still holds its reset value is not a reading") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  const auto v = h.s48.read();
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::not_ready);
}

TEST_CASE("tmp117: an implausible reading is bad_value and counted") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  h.ocxo.celsius = 200.0;
  const auto v = h.s48.measure();
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::bad_value);
  CHECK_EQ(h.s48.implausible(), 1u);
}

TEST_CASE("tmp117: Data_Ready clears when it is read") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  REQUIRE(h.s48.start_one_shot());
  h.clock.advance(16'000);
  CHECK(h.s48.data_ready() == sb::result<bool>(true));
  CHECK(h.s48.data_ready() == sb::result<bool>(false));
  CHECK(h.s48.read().has_value()); // the result stays readable
}

TEST_CASE("tmp117: continuous mode keeps converting") {
  sensors h;
  REQUIRE(h.s49.probe());
  REQUIRE(h.s49.configure({t::mode::continuous, 0, t::averaging::none, false}));
  h.tcxo.celsius = 30.0;
  h.clock.advance(16'000);
  auto v = h.s49.read();
  REQUIRE(v);
  CHECK_EQ(v->raw, 30 * 128);
  h.tcxo.celsius = 31.0;
  h.clock.advance(16'000);
  v = h.s49.read();
  REQUIRE(v);
  CHECK_EQ(v->raw, 31 * 128);
}

TEST_CASE("tmp117: the three sensors answer at their own addresses") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s49.probe());
  REQUIRE(h.s4a.probe());
  const t::config c{t::mode::shutdown, 0, t::averaging::none, false};
  REQUIRE(h.s48.configure(c));
  REQUIRE(h.s49.configure(c));
  REQUIRE(h.s4a.configure(c));
  h.ocxo.celsius = 50.0;
  h.tcxo.celsius = 35.0;
  h.ref.celsius = 28.0;
  CHECK_EQ(h.s48.measure()->raw, 50 * 128);
  CHECK_EQ(h.s49.measure()->raw, 35 * 128);
  CHECK_EQ(h.s4a.measure()->raw, 28 * 128);
  CHECK_EQ(h.ocxo.eeprom_programs + h.tcxo.eeprom_programs + h.ref.eeprom_programs, 0u);
  CHECK_EQ(h.ocxo.bad_pointer + h.tcxo.bad_pointer + h.ref.bad_pointer, 0u);
}

TEST_CASE("tmp117: bus errors reach the caller, from every operation") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  const auto n = h.bus.transactions();
  h.bus.inject({.transaction = n, .at_byte = 1, .error = sb::bus_error::nak_data});
  auto r = h.s48.configure({t::mode::shutdown, 1, t::averaging::none, false});
  REQUIRE(!r);
  CHECK(r.error() == sb::device_error::nak_data);
  h.bus.inject({.transaction = n + 1, .at_byte = 2, .error = sb::bus_error::arbitration});
  const auto v = h.s48.read();
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::arbitration);
  h.bus.inject({.transaction = n + 2, .at_byte = 0, .error = sb::bus_error::timeout, .count = 0});
  const auto started = h.s48.start_one_shot();
  REQUIRE(!started);
  CHECK(started.error() == sb::device_error::timeout);
  CHECK(h.s48.measure().error() == sb::device_error::timeout);
  CHECK(h.s48.probe().error() == sb::device_error::timeout);
  CHECK(h.s48.data_ready().error() == sb::device_error::timeout);
  CHECK(h.s48.soft_reset().error() == sb::device_error::timeout);
  h.bus.clear();
  CHECK(h.s48.probe().has_value()); // the bus works again
}

TEST_CASE("tmp117: an error while waiting for the conversion ends the wait") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 0, t::averaging::none, false}));
  // The start's two transfers go through; the first poll fails, for good.
  h.bus.inject({.transaction = h.bus.transactions() + 2,
                .at_byte = 0,
                .error = sb::bus_error::nak_address,
                .count = 0});
  const auto waits = h.clock.waits(), before = h.bus.transactions();
  const auto v = h.s48.measure();
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::nak_address);
  CHECK_EQ(h.bus.transactions() - before, 3u); // no spin on a failing bus: one look
  CHECK_EQ(h.clock.waits() - waits, 0u);       // which comes at once
}

namespace {
constexpr t::config often{.cycle = 2, .average = t::averaging::x8}; // every 250 ms
constexpr std::uint32_t second_us = 1'000'000;
} // namespace

TEST_CASE("tmp117: latest sets the sensor up at the first look, and then each value is new") {
  sensors h;
  h.ocxo.celsius = 20;
  auto v = h.s48.latest(often);
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::empty);
  CHECK_EQ(h.ocxo.mode(), 0u);
  CHECK(h.s48.configuration().cycle == 2);
  for (const double celsius : {20.0, 31.25, -4.5}) {
    h.ocxo.celsius = celsius;
    h.clock.advance(second_us);
    v = h.s48.latest(often);
    REQUIRE(v);
    CHECK_EQ(v->celsius(), celsius);
    v = h.s48.latest(often); // no time has passed: the same value is not given twice
    REQUIRE(!v);
    CHECK(v.error() == sb::device_error::empty);
  }
}

TEST_CASE("tmp117: latest finds a sensor that is plugged in later, and says why until then") {
  sensors h;
  h.ocxo.nak = true;
  for (int look = 0; look < 3; ++look) {
    const auto v = h.s48.latest(often);
    REQUIRE(!v);
    CHECK(v.error() == sb::device_error::nak_address);
  }
  CHECK_EQ(h.clock.waits(), 0u); // a missing sensor holds nobody up
  h.ocxo.nak = false;
  h.ocxo.power_on();
  CHECK(h.s48.latest(often).error() == sb::device_error::empty);
  h.clock.advance(second_us);
  CHECK(h.s48.latest(often).has_value());
}

TEST_CASE(
    "tmp117: latest sets a sensor up again that lost its power, and gives no value of before") {
  sensors h;
  (void)h.s48.latest(often);
  h.clock.advance(second_us);
  REQUIRE(h.s48.latest(often));
  h.ocxo.power_on(); // between two looks: the factory's settings are back
  h.clock.advance(second_us);
  const auto v = h.s48.latest(often);
  REQUIRE(!v);
  CHECK(v.error() == sb::device_error::empty);
  CHECK_EQ(static_cast<unsigned>(h.ocxo.reg(1) & t::cfg::writable), t::config_word(often, 0));
  h.clock.advance(second_us);
  CHECK(h.s48.latest(often).has_value());
}

TEST_CASE("tmp117: latest leaves another part alone, and passes a failing set-up on") {
  sensors h;
  h.ocxo.device_id = 0x0190;
  const auto before = h.ocxo.reg(1);
  CHECK(h.s48.latest(often).error() == sb::device_error::wrong_id);
  CHECK_EQ(h.ocxo.reg(1), before);
  h.ocxo.device_id = 0x0117;
  // Configuration, identity, EEPROM, and then the write of the configuration fails.
  h.clock.advance(second_us);
  h.bus.inject({.transaction = h.bus.transactions() + 3, .error = sb::bus_error::timeout});
  CHECK(h.s48.latest(often).error() == sb::device_error::timeout);
  CHECK(h.s48.latest(often).error() == sb::device_error::empty);
}

TEST_CASE("tmp117: latest gives a measurement that the bus failed to bring at the next look") {
  sensors h;
  (void)h.s48.latest(often);
  h.ocxo.celsius = 31.25;
  h.clock.advance(second_us);
  // The configuration comes, and its read clears Data_Ready; the temperature does not.
  h.bus.inject({.transaction = h.bus.transactions() + 1, .error = sb::bus_error::timeout});
  CHECK(h.s48.latest(often).error() == sb::device_error::timeout);
  const auto v = h.s48.latest(often);
  REQUIRE(v);
  CHECK_EQ(v->celsius(), 31.25);
  CHECK(h.s48.latest(often).error() == sb::device_error::empty); // once
}

TEST_CASE("tmp117: latest owes nothing from before the sensor was set up or started anew") {
  for (int way = 0; way < 4; ++way) {
    sensors h;
    (void)h.s48.latest(often);
    h.clock.advance(second_us);
    h.bus.inject({.transaction = h.bus.transactions() + 1, .error = sb::bus_error::timeout});
    REQUIRE(h.s48.latest(often).error() == sb::device_error::timeout); // one is owed now
    if (way == 0) {
      REQUIRE(h.s48.configure(often));
    } else if (way == 1) {
      REQUIRE(h.s48.soft_reset());
    } else if (way == 2) {
      REQUIRE(h.s48.start_one_shot());
    } else {
      h.ocxo.power_on();
      h.clock.advance(2'000);
    }
    CHECK(h.s48.latest(way == 0 || way == 3 ? often : t::config{}).error() ==
          sb::device_error::empty);
  }
}

TEST_CASE("tmp117: latest asks who is there also when the settings are right already") {
  sensors h;
  h.ocxo.device_id = 0x0190;
  h.clock.advance(second_us);
  CHECK(h.s48.latest(t::config{}).error() == sb::device_error::wrong_id); // the factory's settings
  CHECK(h.s48.latest(t::config{}).error() == sb::device_error::wrong_id);
  h.ocxo.device_id = 0x0117;
  CHECK(h.s48.latest(t::config{}).has_value()); // what it measured meanwhile
  const auto before = h.bus.transactions();
  h.clock.advance(second_us);
  CHECK(h.s48.latest(t::config{}).has_value());
  CHECK_EQ(h.bus.transactions() - before, 2u); // and asks it no more
  h.ocxo.device_id = 0x0190;                   // until a probe() finds another part
  CHECK(h.s48.probe().error() == sb::device_error::wrong_id);
  h.clock.advance(second_us);
  CHECK(h.s48.latest(t::config{}).error() == sb::device_error::wrong_id);
}

TEST_CASE("tmp117: latest refuses a cycle out of range before the bus, and ignores the mode") {
  sensors h;
  CHECK(h.s48.latest({.cycle = 8}).error() == sb::device_error::out_of_range);
  CHECK_EQ(h.bus.transactions(), 0u);
  CHECK(h.s48.latest({.conversion_mode = t::mode::shutdown, .cycle = 2}).error() ==
        sb::device_error::empty);
  CHECK_EQ(h.ocxo.mode(), 0u);
}

TEST_CASE("tmp117: soft reset reloads the factory configuration") {
  sensors h;
  REQUIRE(h.s48.probe());
  REQUIRE(h.s48.configure({t::mode::shutdown, 7, t::averaging::x64, true}));
  REQUIRE(h.s48.soft_reset());
  CHECK_EQ(static_cast<unsigned>(h.ocxo.reg(1) & t::cfg::writable), 0x0220u);
  CHECK(h.s48.configuration() == (t::config{t::mode::continuous, 4, t::averaging::x8, false}));
  CHECK(h.clock.now_us() >= t::reset_us);
}

TEST_CASE("tmp117: decode_temperature at the edges") {
  const auto dec = [](std::uint8_t a, std::uint8_t b) {
    const std::array<std::uint8_t, 2> x{a, b};
    return t::decode_temperature(x);
  };
  CHECK(dec(0x80, 0x00).error() == sb::device_error::not_ready);
  CHECK(dec(0x7F, 0xFF).error() == sb::device_error::bad_value);
  CHECK(dec(0x80, 0x01).error() == sb::device_error::bad_value);
  CHECK_EQ(dec(0x50, 0x00)->raw, 160 * 128); // +160 °C: the last accepted
  CHECK(dec(0x50, 0x01).error() == sb::device_error::bad_value);
  CHECK_EQ(dec(0xE2, 0x00)->raw, -60 * 128); // -60 °C
  CHECK(dec(0xE1, 0xFF).error() == sb::device_error::bad_value);
  CHECK_EQ(dec(0x00, 0x00)->raw, 0);
  CHECK_EQ(dec(0xFF, 0xFF)->raw, -1);
}
