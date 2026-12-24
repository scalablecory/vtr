// The bindings carry their chip select, mode and address to the controller; the simulated
// controllers deliver bytes to their targets and inject faults where they are told.
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::serial_bus;

namespace {

// Echoes back each byte plus one; records what it saw.
class echo_spi final : public sim::spi_target {
public:
  void select(const spi_config& c) noexcept override {
    cfg = c;
    ++selects;
  }
  std::uint8_t exchange(std::uint8_t b) noexcept override {
    seen.push_back(b);
    return static_cast<std::uint8_t>(b + 1);
  }
  void deselect() noexcept override { ++deselects; }
  spi_config cfg{};
  std::vector<std::uint8_t> seen;
  int selects = 0, deselects = 0;
};

// A one-byte register: written bytes set it, reads return it; NAKs on request.
class reg_i2c final : public sim::i2c_target {
public:
  bool start(bool read) noexcept override {
    starts.push_back(read);
    return !nak_address;
  }
  bool write(std::uint8_t b) noexcept override {
    if (nak_data_after == written)
      return false;
    ++written;
    value = b;
    return true;
  }
  std::uint8_t read() noexcept override { return value++; }
  void stop() noexcept override { ++stops; }
  std::vector<bool> starts;
  std::uint8_t value = 0;
  int written = 0, stops = 0, nak_data_after = -1;
  bool nak_address = false;
};

} // namespace

static_assert(spi_controller<sim::spi_controller<2>>);
static_assert(i2c_controller<sim::i2c_controller<2>>);
static_assert(spi_endpoint<spi_device<sim::spi_controller<2>>>);
static_assert(i2c_endpoint<i2c_device<sim::i2c_controller<2>>>);
static_assert(delay<sim::clock>);

TEST_CASE("serial_bus: an SPI binding carries its chip select and mode") {
  sim::spi_controller<2> bus;
  echo_spi a, b;
  REQUIRE(bus.attach(0, a));
  REQUIRE(bus.attach(1, b));
  CHECK(!bus.attach(2, a));
  spi_device dev(bus, spi_config{1, spi_mode::mode1, 1'000'000});
  const std::array<std::uint8_t, 2> w{0x10, 0x20};
  std::array<std::uint8_t, 2> r{};
  REQUIRE(dev.transfer(w, r));
  CHECK_EQ(b.selects, 1);
  CHECK_EQ(b.deselects, 1);
  CHECK_EQ(a.selects, 0);
  CHECK(b.cfg == (spi_config{1, spi_mode::mode1, 1'000'000}));
  // The write half's answers are dropped; the read half clocks out zeros.
  CHECK(b.seen == (std::vector<std::uint8_t>{0x10, 0x20, 0x00, 0x00}));
  CHECK_EQ(r[0], 1u);
  CHECK_EQ(r[1], 1u);
}

TEST_CASE("serial_bus: an SPI chip select with no device reads all ones") {
  sim::spi_controller<2> bus;
  spi_device dev(bus, spi_config{0, spi_mode::mode0, 0});
  std::array<std::uint8_t, 3> r{};
  REQUIRE(dev.transfer({}, r));
  CHECK_EQ(r[0], 0xFFu);
  CHECK_EQ(r[2], 0xFFu);
}

TEST_CASE("serial_bus: an injected SPI fault cuts the transfer at its byte") {
  sim::spi_controller<1> bus;
  echo_spi t;
  REQUIRE(bus.attach(0, t));
  spi_device dev(bus, spi_config{});
  bus.inject({.transaction = 1, .at_byte = 1, .error = bus_error::fault, .count = 1});
  const std::array<std::uint8_t, 3> w{1, 2, 3};
  REQUIRE(dev.transfer(w, {}));
  const auto e = dev.transfer(w, {});
  REQUIRE(!e);
  CHECK(e.error() == bus_error::fault);
  CHECK_EQ(t.deselects, 2); // the cut transfer still releases the select
  CHECK(t.seen == (std::vector<std::uint8_t>{1, 2, 3, 1}));
  REQUIRE(dev.transfer(w, {})); // count 1: the next one goes through
  CHECK_EQ(bus.injected(), 1u);
  CHECK_EQ(bus.transactions(), 3u);
}

TEST_CASE("serial_bus: an SPI fault past the last byte moves every byte, then fails") {
  sim::spi_controller<1> bus;
  echo_spi t;
  REQUIRE(bus.attach(0, t));
  spi_device dev(bus, spi_config{});
  bus.inject({.transaction = 0, .at_byte = 99, .error = bus_error::timeout, .count = 0});
  const std::array<std::uint8_t, 2> w{7, 8};
  for (int i = 0; i < 3; ++i) {
    const auto e = dev.transfer(w, {});
    REQUIRE(!e);
    CHECK(e.error() == bus_error::timeout);
  }
  CHECK_EQ(t.seen.size(), 6u);
  bus.clear();
  CHECK(dev.transfer(w, {}).has_value());
}

TEST_CASE("serial_bus: an I2C binding writes, then reads after a repeated start") {
  sim::i2c_controller<2> bus;
  reg_i2c t;
  REQUIRE(bus.attach(0x48, t));
  i2c_device dev(bus, 0x48);
  CHECK_EQ(dev.address(), 0x48u);
  const std::array<std::uint8_t, 1> w{0x40};
  std::array<std::uint8_t, 2> r{};
  REQUIRE(dev.write_read(w, r));
  CHECK(t.starts == (std::vector<bool>{false, true}));
  CHECK_EQ(t.stops, 1);
  CHECK_EQ(r[0], 0x40u);
  CHECK_EQ(r[1], 0x41u);
  REQUIRE(dev.read(r)); // read only: one start, with read
  CHECK(t.starts.back());
  CHECK_EQ(t.starts.size(), 3u);
  REQUIRE(dev.write(w)); // write only
  CHECK(!t.starts.back());
}

TEST_CASE("serial_bus: an I2C address nobody answers is NAKed") {
  sim::i2c_controller<2> bus;
  reg_i2c t;
  REQUIRE(bus.attach(0x48, t));
  i2c_device other(bus, 0x49);
  const auto e = other.write(std::array<std::uint8_t, 1>{1});
  REQUIRE(!e);
  CHECK(e.error() == bus_error::nak_address);
  t.nak_address = true;
  i2c_device dev(bus, 0x48);
  const auto e2 = dev.write(std::array<std::uint8_t, 1>{1});
  REQUIRE(!e2);
  CHECK(e2.error() == bus_error::nak_address);
  CHECK_EQ(t.stops, 1);
}

TEST_CASE("serial_bus: a target that refuses a byte ends the transaction with nak_data") {
  sim::i2c_controller<1> bus;
  reg_i2c t;
  t.nak_data_after = 1;
  REQUIRE(bus.attach(0x10, t));
  i2c_device dev(bus, 0x10);
  std::array<std::uint8_t, 1> r{};
  const auto e = dev.write_read(std::array<std::uint8_t, 3>{1, 2, 3}, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::nak_data);
  CHECK_EQ(t.written, 1);
  CHECK_EQ(t.starts.size(), 1u); // no repeated start after the NAK
}

TEST_CASE("serial_bus: injected I2C faults, at the address, a byte, the read and the stop") {
  sim::i2c_controller<1> bus;
  reg_i2c t;
  REQUIRE(bus.attach(0x10, t));
  i2c_device dev(bus, 0x10);
  const std::array<std::uint8_t, 2> w{5, 6};
  std::array<std::uint8_t, 2> r{};
  bus.inject({.transaction = 0, .at_byte = 0, .error = bus_error::nak_address});
  auto e = dev.write_read(w, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::nak_address);
  CHECK(t.starts.empty()); // never reached the target
  bus.inject({.transaction = 1, .at_byte = 1, .error = bus_error::nak_data});
  e = dev.write_read(w, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::nak_data);
  CHECK_EQ(t.written, 1);
  bus.inject({.transaction = 2, .at_byte = 2, .error = bus_error::nak_data});
  e = dev.write_read(w, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::nak_address); // the repeated START refused
  bus.inject({.transaction = 3, .at_byte = 3, .error = bus_error::nak_data});
  e = dev.write_read(w, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::arbitration); // no NAK while reading
  bus.inject({.transaction = 4, .at_byte = 50, .error = bus_error::timeout});
  const int written = t.written;
  e = dev.write_read(w, r);
  REQUIRE(!e);
  CHECK(e.error() == bus_error::timeout);
  CHECK_EQ(t.written, written + 2); // every byte moved before the failure
  CHECK(dev.write_read(w, r).has_value());
}

TEST_CASE("serial_bus: device errors keep the bus error they came from") {
  CHECK(to_device_error(bus_error::nak_address) == device_error::nak_address);
  CHECK(to_device_error(bus_error::nak_data) == device_error::nak_data);
  CHECK(to_device_error(bus_error::arbitration) == device_error::arbitration);
  CHECK(to_device_error(bus_error::timeout) == device_error::timeout);
  CHECK(to_device_error(bus_error::fault) == device_error::fault);
  CHECK(is_bus_error(device_error::fault));
  CHECK(!is_bus_error(device_error::wrong_id));
}

TEST_CASE("serial_bus: the simulated clock counts its waits") {
  sim::clock c;
  c.wait_us(100);
  c.wait_us(5);
  c.advance(10);
  CHECK_EQ(c.now_us(), 115u);
  CHECK_EQ(c.waits(), 2u);
  CHECK_EQ(c.waited_us(), 105u);
}

TEST_CASE("serial_bus: each error has a text of its own, a bus error the same as a device's") {
  CHECK_EQ(vtr::testing::error_text_fault(bus_error::nak_address, bus_error::fault), "");
  CHECK_EQ(vtr::testing::error_text_fault(device_error::nak_address, device_error::restarted), "");
  for (const bus_error e : {bus_error::nak_address, bus_error::nak_data, bus_error::arbitration,
                            bus_error::timeout, bus_error::fault})
    CHECK_EQ(std::string_view(describe(e)), describe(to_device_error(e)));
}
