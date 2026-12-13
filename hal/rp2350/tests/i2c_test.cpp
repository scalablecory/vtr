// The I2C master against the DW_apb_i2c model (tests/i2c_model.hpp): the HAT's three
// TMP117s (0x48 to 0x4a) and the Si5340 (0x74) on I2C1.
#include "i2c_model.hpp"
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;
using model::count_delay;
using model::i2c_device;
using model::i2c_model;
using model::model_lines;
using bus = i2c_model::sp::bus_type;
using master = i2c_master<bus, model_lines, count_delay>;

static_assert(vtr::serial_bus::i2c_controller<master>);
static_assert(vtr::serial_bus::i2c_endpoint<vtr::serial_bus::i2c_device<master>>);

namespace {
constexpr std::uint32_t clk = 150'000'000;

std::vector<i2c_device> hat() {
  std::vector<i2c_device> d(4);
  for (unsigned i = 0; i < 3; ++i) {
    d[i].addr = static_cast<std::uint8_t>(0x48 + i);
    d[i].reg_bytes = 2;
    d[i].mem[0] = static_cast<std::uint8_t>(0x0c + i); // temperature, MSB first
    d[i].mem[1] = 0x80;
    d[i].mem[0x0f * 2] = 0x01; // device ID 0x0117
    d[i].mem[0x0f * 2 + 1] = 0x17;
  }
  d[3].addr = 0x74;
  for (unsigned i = 0; i < 256; ++i)
    d[3].mem[i] = static_cast<std::uint8_t>(i ^ 0x5a);
  return d;
}

struct rig {
  i2c_model m{hat()};
  std::uint64_t waited = 0;
  master i2c{m.s.bus(), m.resets.bus(), block_reset::i2c1, model_lines{&m}, count_delay{&waited},
             clk,       400'000};
  rig() { REQUIRE(i2c.open()); }
};

void check_clean(const i2c_model& m) {
  CHECK_EQ(m.config_live, 0u);
  CHECK_EQ(m.lost_cmds, 0u);
  CHECK_EQ(m.rx_under, 0u);
  CHECK_EQ(m.rx_over, 0u);
  CHECK_EQ(m.s.faults(), 0u);
  CHECK_EQ(m.s.alias_reads, 0u);
}

std::array<std::uint8_t, 2> read_temp(master& i2c, std::uint8_t addr, bool& ok) {
  std::array<std::uint8_t, 2> r{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  ok = i2c.write_read(addr, ptr, r).has_value();
  return r;
}
} // namespace

// --- timing (12.2.14) -------------------------------------------------------------------------

TEST_CASE("rp2350 i2c: the SCL counts meet the mode's low and high times and the rate") {
  for (std::uint32_t c : {150'000'000u, 125'000'000u, 48'000'000u, 24'000'000u, 12'000'000u,
                          6'000'000u, 2'000'000u}) {
    for (std::uint32_t baud : {100'000u, 400'000u, 1'000'000u}) {
      const i2c_timing t = i2c_timing_for(c, baud);
      REQUIRE(t.ok);
      const double ns = 1e9 / c;
      const double low = (t.lcnt + 1) * ns, high = (t.hcnt + t.spklen + 7) * ns;
      CHECK(low >= (baud <= 100'000 ? 4'700 : baud <= 400'000 ? 1'300 : 500));
      CHECK(high >= (baud <= 100'000 ? 4'000 : baud <= 400'000 ? 600 : 260));
      CHECK(1e9 / (low + high) <= baud * 1.0001);
      CHECK(t.hz <= baud);
      CHECK(t.lcnt > t.spklen + 7u);
      CHECK(t.hcnt > t.spklen + 5u);
      CHECK(t.spklen * ns >= 50.0);
      CHECK(t.sda_hold <= t.lcnt - 2u);
      CHECK_EQ(t.fast, baud > 100'000);
    }
  }
  CHECK(i2c_timing_for(150'000'000, 400'000).hz > 390'000); // and not much below
  CHECK(!i2c_timing_for(150'000'000, 0).ok);
  CHECK(!i2c_timing_for(150'000'000, 3'400'000).ok); // high speed is not supported
  CHECK(!i2c_timing_for(150'000'000, 1'000).ok);     // LCNT past 16 bits
}

TEST_CASE("rp2350 i2c: open programs the fast-mode counts with the block disabled") {
  rig r;
  const i2c_timing t = i2c_timing_for(clk, 400'000);
  CHECK_EQ(r.m.s.peek(i2c_regs::fs_scl_hcnt), t.hcnt);
  CHECK_EQ(r.m.s.peek(i2c_regs::fs_scl_lcnt), t.lcnt);
  CHECK_EQ(r.m.s.peek(i2c_regs::fs_spklen), t.spklen);
  CHECK_EQ(r.m.s.peek(i2c_regs::con),
           0x165u); // master, fast, RESTART_EN, slave disabled, TX_EMPTY_CTRL
  CHECK(!r.m.enabled());
  check_clean(r.m);
}

// --- transfers ----------------------------------------------------------------------------

TEST_CASE(
    "rp2350 i2c: each TMP117 reads back its temperature: pointer, repeated START, two bytes") {
  rig r;
  for (unsigned i = 0; i < 3; ++i) {
    bool ok = false;
    const auto t = read_temp(r.i2c, static_cast<std::uint8_t>(0x48 + i), ok);
    REQUIRE(ok);
    CHECK_EQ(t[0], 0x0cu + i);
    CHECK_EQ(t[1], 0x80u);
  }
  CHECK_EQ(r.m.starts, 3u);
  CHECK_EQ(r.m.restarts, 3u);
  CHECK_EQ(r.m.stops, 3u);
  CHECK(r.m.last_read_nakd);
  // The ID register through serial_bus's device.
  vtr::serial_bus::i2c_device<master> dev(r.i2c, 0x49);
  std::array<std::uint8_t, 2> id{};
  const std::array<std::uint8_t, 1> ptr{0x0f};
  REQUIRE(dev.write_read(ptr, id).has_value());
  CHECK_EQ(id[0], 0x01u);
  CHECK_EQ(id[1], 0x17u);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: a write alone ends in a STOP, and the device holds what was written") {
  rig r;
  const std::array<std::uint8_t, 4> w{0x21, 0xaa, 0xbb, 0xcc};
  REQUIRE(r.i2c.write_read(0x74, w, {}).has_value());
  CHECK_EQ(r.m.devices[3].mem[0x21], 0xaau);
  CHECK_EQ(r.m.devices[3].mem[0x23], 0xccu);
  CHECK_EQ(r.m.restarts, 0u);
  CHECK_EQ(r.m.stops, 1u);
  // A read alone: no write half, no repeated START; the pointer carries on from 0x24.
  std::array<std::uint8_t, 1> one{};
  REQUIRE(r.i2c.write_read(0x74, {}, one).has_value());
  CHECK_EQ(one[0], 0x24u ^ 0x5au);
  CHECK_EQ(r.m.restarts, 0u);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: a read longer than the RX FIFO never overflows it") {
  rig r;
  r.m.commands_per_tick = 8; // the bus running ahead of the CPU between its register reads
  std::array<std::uint8_t, 100> big{};
  const std::array<std::uint8_t, 1> ptr{0x10};
  REQUIRE(r.i2c.write_read(0x74, ptr, big).has_value());
  for (unsigned i = 0; i < big.size(); ++i)
    CHECK_EQ(big[i], ((0x10 + i) & 0xff) ^ 0x5au);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: misuse is refused with nothing sent") {
  rig r;
  std::array<std::uint8_t, 1> b{};
  CHECK(r.i2c.write_read(0x80, b, {}).error() == bus_error::fault);
  CHECK(r.i2c.write_read(0x48, {}, {}).error() == bus_error::fault);
  CHECK_EQ(r.m.starts, 0u);
  // Not opened: refused, nothing written.
  i2c_model m2{hat()};
  std::uint64_t w = 0;
  master closed{m2.s.bus(), m2.resets.bus(), block_reset::i2c1, model_lines{&m2}, count_delay{&w},
                clk,        400'000};
  CHECK(closed.write_read(0x48, b, {}).error() == bus_error::fault);
  CHECK_EQ(m2.s.writes(), 0u);
  // A rate no counts reach: open refuses.
  master slow{
      m2.s.bus(), m2.resets.bus(), block_reset::i2c1, model_lines{&m2}, count_delay{&w}, clk,
      1'000};
  CHECK(!slow.open());
}

// --- NAKs ---------------------------------------------------------------------------------

TEST_CASE("rp2350 i2c: an address nobody acknowledges is nak_address, with a STOP, and the bus "
          "works after") {
  rig r;
  std::array<std::uint8_t, 2> t{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  CHECK(r.i2c.write_read(0x4b, ptr, t).error() == bus_error::nak_address);
  CHECK_EQ(r.m.stops, 1u);
  CHECK_EQ(r.m.tx_size(), 0u);
  bool ok = false;
  const auto v = read_temp(r.i2c, 0x48, ok);
  CHECK(ok);
  CHECK_EQ(v[0], 0x0cu);
  check_clean(r.m);
}

TEST_CASE(
    "rp2350 i2c: a refused data byte is nak_data, the rest not sent, and the bus works after") {
  rig r;
  r.m.devices[3].nak_after = 2; // the register address and one byte
  const std::array<std::uint8_t, 4> w{0x30, 1, 2, 3};
  CHECK(r.i2c.write_read(0x74, w, {}).error() == bus_error::nak_data);
  CHECK_EQ(r.m.devices[3].mem[0x30], 1u);
  CHECK_EQ(r.m.devices[3].mem[0x31], 0x31u ^ 0x5au); // never written
  CHECK_EQ(r.m.stops, 1u);
  r.m.devices[3].nak_after = ~0u;
  REQUIRE(r.i2c.write_read(0x74, w, {}).has_value());
  CHECK_EQ(r.m.devices[3].mem[0x32], 3u);
  check_clean(r.m);
}

// --- the clock and the bus ------------------------------------------------------------------

TEST_CASE("rp2350 i2c: a device stretching the clock within the bound is waited for") {
  rig r;
  r.m.stretch_ticks = max_polls / 2;
  bool ok = false;
  const auto v = read_temp(r.i2c, 0x4a, ok);
  CHECK(ok);
  CHECK_EQ(v[0], 0x0eu);
  check_clean(r.m);
}

TEST_CASE(
    "rp2350 i2c: a device stretching past the bound is aborted: timeout, and the bus works after") {
  rig r;
  r.m.stretch_ticks = max_polls + max_polls / 2;
  bool ok = false;
  (void)read_temp(r.i2c, 0x4a, ok);
  CHECK(!ok);
  CHECK_EQ(r.m.block_resets, 0u); // ABORT finished once the stretch ended
  CHECK(!r.m.enabled());
  r.m.stretch_ticks = 0;
  std::array<std::uint8_t, 2> t{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  auto res = r.i2c.write_read(0x4a, ptr, t);
  CHECK(res.has_value());
  CHECK_EQ(t[0], 0x0eu);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: the timeout of a stretched transfer is reported as timeout") {
  rig r;
  r.m.stretch_ticks = max_polls + max_polls / 2;
  std::array<std::uint8_t, 2> t{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  CHECK(r.i2c.write_read(0x4a, ptr, t).error() == bus_error::timeout);
}

TEST_CASE("rp2350 i2c: arbitration lost is reported, the lines checked, and the bus works after") {
  rig r;
  r.m.arb_lose_at = 1; // the pointer byte
  bool ok = false;
  std::array<std::uint8_t, 2> t{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  CHECK(r.i2c.write_read(0x48, ptr, t).error() == bus_error::arbitration);
  CHECK_EQ(r.m.to_gpio_calls, 1u);
  CHECK_EQ(r.m.scl_pulses, 0u); // the lines were idle: nothing clocked
  CHECK(!r.m.pins_gpio);        // handed back to the block
  r.m.arb_lose_at = ~0u;
  (void)read_temp(r.i2c, 0x48, ok);
  CHECK(ok);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: a device holding SDA low is clocked free and the bus STOPped (12.2.13.1)") {
  rig r;
  r.m.sda_stuck_pulses = 5;
  bool ok = false;
  (void)read_temp(r.i2c, 0x48, ok);
  CHECK(!ok);
  CHECK_EQ(r.m.scl_pulses, 6u); // five to free SDA, one for the STOP
  CHECK_EQ(r.m.gpio_stops, 1u);
  CHECK(!r.m.pins_gpio);
  (void)read_temp(r.i2c, 0x48, ok);
  CHECK(ok);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: SDA still low after nine pulses is arbitration, the recovery bounded") {
  rig r;
  r.m.sda_stuck_pulses = 1000; // never lets go
  std::array<std::uint8_t, 1> b{};
  CHECK(r.i2c.write_read(0x74, b, {}).error() == bus_error::arbitration);
  CHECK_EQ(r.m.scl_pulses, 9u);
  CHECK_EQ(r.m.gpio_stops, 0u);
  CHECK(!r.m.pins_gpio);
  CHECK(r.i2c.recover().error() == bus_error::arbitration);
  CHECK_EQ(r.m.scl_pulses, 18u);
}

TEST_CASE("rp2350 i2c: SCL held low: ABORT never ends, the block is reset, arbitration, bounded") {
  rig r;
  r.m.scl_stuck = true;
  std::array<std::uint8_t, 1> b{};
  CHECK(r.i2c.write_read(0x74, b, {}).error() == bus_error::arbitration);
  CHECK_EQ(r.m.block_resets, 1u);
  CHECK(r.waited < 1'000u); // twenty half periods of 5 us, no more
  CHECK(!r.m.pins_gpio);
  // The block was reprogrammed after its reset: the next transfer, once SCL is free, works.
  r.m.scl_stuck = false;
  REQUIRE(r.i2c.write_read(0x74, b, {}).has_value());
  CHECK_EQ(r.m.s.peek(i2c_regs::con), 0x165u);
  check_clean(r.m);
}

TEST_CASE("rp2350 i2c: SCL held low mid-transfer: the block never disables, and is reset") {
  rig r;
  std::array<std::uint8_t, 8> big{};
  const std::array<std::uint8_t, 1> ptr{0x00};
  r.m.hold_bus(); // a transfer on the bus when SCL went low
  CHECK(r.i2c.write_read(0x74, ptr, big).error() == bus_error::arbitration);
  CHECK_EQ(r.m.block_resets, 1u);
  CHECK_EQ(r.m.starts, 0u);      // nothing queued to a block that never disabled
  CHECK_EQ(r.m.config_live, 0u); // nor its address changed
  r.m.scl_stuck = false;
  REQUIRE(r.i2c.write_read(0x74, ptr, big).has_value());
  check_clean(r.m);
}
