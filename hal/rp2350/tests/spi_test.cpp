// The SPI master and slave against the PL022 model (testing/spi_model.hpp).
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/serial.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/spi_model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;
using testing::model_cs;
using testing::spi_model;
using bus = spi_model::sp::bus_type;
using master = spi_master<bus, model_cs>;

// The master is the HAT drivers' SPI controller, usable by serial_bus::spi_device as is,
// and its mode bits are serial_bus's (CPOL bit 1, CPHA bit 0).
static_assert(vtr::serial_bus::spi_controller<master>);
static_assert(vtr::serial_bus::spi_endpoint<vtr::serial_bus::spi_device<master>>);
static_assert(spi_cr0(spi_mode::mode1, 0) == (spi_regs::cr0_sph | spi_regs::cr0_dss_8));
static_assert(spi_cr0(spi_mode::mode2, 0) == (spi_regs::cr0_spo | spi_regs::cr0_dss_8));

// --- rates (12.3.4.6.1) --------------------------------------------------------------------

static_assert(spi_rate_for(150'000'000, 75'000'000).hz == 75'000'000); // CPSDVSR 2, SCR 0
static_assert(spi_rate_for(150'000'000, 80'000'000).hz == 75'000'000); // the fastest there is
static_assert(spi_rate_for(150'000'000, 10'000'000).hz == 9'375'000);  // 2 x 8
static_assert(spi_rate_for(150'000'000, 1'000'000).hz == 1'000'000);   // 2 x 75 or 6 x 25 ...
static_assert(spi_rate_for(150'000'000, 2'400).hz == 2'400);           // 250 x 250
static_assert(spi_rate_for(150'000'000, 2'307).hz == 2'306);           // 254 x 256: the slowest
static_assert(spi_rate_for(150'000'000, 2'306).cpsdvsr == 0);          // below it: refused
static_assert(spi_rate_for(150'000'000, 0).cpsdvsr == 0);

TEST_CASE("rp2350 spi: every rate chosen is at or below the request and the fastest that is") {
  for (std::uint32_t clk : {150'000'000u, 125'000'000u, 11'000'000u}) {
    for (std::uint32_t want = 2'500; want < 100'000'000; want = want * 3 / 2 + 7) {
      const spi_rate r = spi_rate_for(clk, want);
      if (r.cpsdvsr == 0) {
        CHECK(std::uint64_t{want} * 254 * 256 < clk); // only below the slowest
        continue;
      }
      CHECK(r.hz <= want);
      CHECK_EQ(r.cpsdvsr % 2u, 0u);
      CHECK_EQ(r.hz, clk / (r.cpsdvsr * (r.scr + 1u)));
      // The exact rate (not its floor) is at or below `want`, and no divider pair gives a
      // faster exact rate still at or below it: no smaller product p (1 + s).
      const std::uint64_t mine = std::uint64_t{r.cpsdvsr} * (r.scr + 1u);
      CHECK(clk <= std::uint64_t{want} * mine);
      bool better = false;
      for (unsigned p = 2; p <= 254 && !better; p += 2)
        for (unsigned s = 0; s < 256; ++s)
          if (clk <= std::uint64_t{want} * p * (s + 1)) {
            better = std::uint64_t{p} * (s + 1) < mine;
            break; // larger s only slower
          }
      CHECK(!better);
    }
  }
}

// --- master --------------------------------------------------------------------------------

namespace {
master make(spi_model& m) {
  master s(m.s.bus(), m.resets.bus(), block_reset::spi1, model_cs{&m}, m.clk_hz);
  CHECK(s.open());
  return s;
}
void check_clean(const spi_model& m) {
  CHECK_EQ(m.config_live, 0u);
  CHECK_EQ(m.fifo_misuse, 0u);
  CHECK_EQ(m.unselected, 0u);
  CHECK_EQ(m.cs_busy, 0u);
  CHECK_EQ(m.rx_lost, 0u);
  CHECK_EQ(m.s.faults(), 0u);
  for (const auto& d : m.devices) {
    CHECK_EQ(d.wrong_mode, 0u);
    CHECK_EQ(d.too_fast, 0u);
    CHECK(!d.selected);
  }
}
} // namespace

TEST_CASE("rp2350 spi master: a write then read is one selection, zeros clocked for the read") {
  spi_model m(2);
  m.devices[1].mode = spi_mode::mode1;
  m.devices[1].max_hz = 20'000'000;
  m.devices[1].replies = {0x10, 0x11, 0x12, 0xa1, 0xa2, 0xa3};
  auto s = make(m);
  const std::array<std::uint8_t, 3> w{0x80, 0x01, 0x02};
  std::array<std::uint8_t, 3> r{};
  REQUIRE(s.transfer({1, spi_mode::mode1, 20'000'000}, w, r).has_value());
  CHECK_EQ(m.devices[1].transactions.size(), 1u);
  CHECK(m.devices[1].transactions[0] == (std::vector<std::uint8_t>{0x80, 0x01, 0x02, 0, 0, 0}));
  CHECK(r == (std::array<std::uint8_t, 3>{0xa1, 0xa2, 0xa3})); // the write's replies dropped
  CHECK(m.devices[0].transactions.empty());
  CHECK_EQ(s.rate_hz(), 18'750'000u);
  CHECK(m.mode() == spi_mode::mode1);
  check_clean(m);
}

TEST_CASE("rp2350 spi master: devices of different modes and rates get their own, set while idle") {
  spi_model m(3);
  m.devices[0] = {spi_mode::mode0, 10'000'000, {}, {}, false, 0, 0};
  m.devices[1] = {spi_mode::mode3, 1'000'000, {}, {}, false, 0, 0};
  m.devices[2] = {spi_mode::mode2, 25'000'000, {}, {}, false, 0, 0};
  auto s = make(m);
  const std::array<std::uint8_t, 2> w{1, 2};
  for (int round = 0; round < 3; ++round)
    for (unsigned d = 0; d < 3; ++d)
      REQUIRE(s.transfer({d, m.devices[d].mode, m.devices[d].max_hz}, w, {}).has_value());
  for (unsigned d = 0; d < 3; ++d)
    CHECK_EQ(m.devices[d].transactions.size(), 3u);
  check_clean(m);
}

TEST_CASE("rp2350 spi master: long transfers keep at most eight frames in flight") {
  // The CPU is away for 40 ticks in the middle: everything in flight then lands in the
  // RX FIFO, which must have room for all of it.
  for (unsigned at : {5u, 20u, 33u, 61u}) {
    spi_model m(1);
    m.frame_ticks = 2;
    m.pause_at = at;
    m.pause_ticks = 40;
    m.devices[0].max_hz = 75'000'000;
    for (int i = 0; i < 64; ++i)
      m.devices[0].replies.push_back(static_cast<std::uint8_t>(i));
    auto s = make(m);
    std::array<std::uint8_t, 32> w{}, r{};
    for (unsigned i = 0; i < w.size(); ++i)
      w[i] = static_cast<std::uint8_t>(0x40 + i);
    REQUIRE(s.transfer({0, spi_mode::mode0, 75'000'000}, w, r).has_value());
    for (unsigned i = 0; i < r.size(); ++i)
      CHECK_EQ(r[i], 32u + i);
    CHECK_EQ(m.devices[0].transactions[0].size(), 64u);
    check_clean(m);
  }
}

TEST_CASE("rp2350 spi master: empty spans select and deselect; a bad request touches nothing") {
  spi_model m(1);
  auto s = make(m);
  REQUIRE(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, {}).has_value());
  CHECK_EQ(m.devices[0].transactions.size(), 1u);
  CHECK(m.devices[0].transactions[0].empty());
  const auto writes = m.s.writes();
  CHECK(s.transfer({1, spi_mode::mode0, 1'000'000}, {}, {}).error() == bus_error::fault); // no CS 1
  CHECK(s.transfer({0, spi_mode::mode0, 0}, {}, {}).error() == bus_error::fault);         // no rate
  CHECK(s.transfer({0, spi_mode::mode0, 1'000}, {}, {}).error() == bus_error::fault); // too slow
  CHECK_EQ(m.s.writes(), writes);
  CHECK_EQ(m.devices[0].transactions.size(), 1u);
  check_clean(m);
}

TEST_CASE("rp2350 spi master: a stuck shifter times out, deselects, and the next transfer works") {
  spi_model m(1);
  m.devices[0].replies = {0x55};
  auto s = make(m);
  m.stuck_clock = true;
  std::array<std::uint8_t, 1> r{};
  CHECK(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, r).error() == bus_error::timeout);
  CHECK(!m.devices[0].selected);
  // The SSP cannot flush its FIFOs: the driver resets the block before releasing the
  // select, so the stuck frame never goes out later with no device selected.
  CHECK_EQ(m.block_resets, 1u);
  CHECK_EQ(m.cs_busy, 0u);
  CHECK_EQ(m.tx_size(), 0u);
  CHECK(m.status_reads() < 2 * std::uint64_t{vtr::rp2350::max_polls}); // the wait has its bound
  m.stuck_clock = false;
  m.devices[0].replies = {0x77};
  REQUIRE(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, r).has_value());
  CHECK_EQ(r[0], 0x77u);
  CHECK_EQ(m.unselected, 0u);
  CHECK_EQ(m.devices[0].transactions.size(), 2u);
  CHECK_EQ(m.devices[0].transactions[1].size(), 1u);
  CHECK_EQ(m.config_live, 0u);
  CHECK_EQ(m.fifo_misuse, 0u);
  CHECK_EQ(m.rx_lost, 0u);
}

TEST_CASE("rp2350 spi master: a byte that somebody else left in the FIFO is no reply") {
  spi_model m(1);
  auto s = make(m);
  REQUIRE(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, {}).has_value()); // the SSP runs
  m.s.bus().write<std::uint32_t>(spi_regs::dr, 0xaa);
  m.tick();
  REQUIRE(m.rx_size() == 1u);
  m.devices[0].replies = {0x12, 0x34};
  std::array<std::uint8_t, 2> r{};
  REQUIRE(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, r).has_value());
  CHECK(r == (std::array<std::uint8_t, 2>{0x12, 0x34}));
  CHECK_EQ(m.rx_size(), 0u);
}

TEST_CASE("rp2350 spi master: a reply lost to an overrun is a fault, and the flag is cleared") {
  spi_model m(1);
  auto s = make(m);
  m.lose_next_reply = true;
  std::array<std::uint8_t, 2> r{};
  CHECK(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, r).error() == bus_error::fault);
  CHECK(!m.devices[0].selected);
  m.devices[0].replies = {0x12, 0x34};
  REQUIRE(s.transfer({0, spi_mode::mode0, 1'000'000}, {}, r).has_value());
  CHECK(r == (std::array<std::uint8_t, 2>{0x12, 0x34}));
}

TEST_CASE("rp2350 spi master: a new clk_peri rate reprograms the divider") {
  spi_model m(1);
  m.devices[0].max_hz = 10'000'000;
  auto s = make(m);
  REQUIRE(s.transfer({0, spi_mode::mode0, 10'000'000}, {}, {}).has_value());
  CHECK_EQ(m.rate_hz(), 9'375'000u);
  m.clk_hz = 11'000'000; // on the ROSC
  s.set_clock(11'000'000);
  REQUIRE(s.transfer({0, spi_mode::mode0, 10'000'000}, {}, {}).has_value());
  CHECK_EQ(m.rate_hz(), 5'500'000u);
  check_clean(m);
}

namespace {
// The GPIO model's three blocks behind one bus type, the block chosen by `which`.
struct gbus {
  testing::gpio_model* m;
  unsigned which;
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    return which == 0   ? m->io.bus().read<T>(off)
           : which == 1 ? m->pads.bus().read<T>(off)
                        : m->sio.bus().read<T>(off);
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T v) noexcept {
    if (which == 0)
      m->io.bus().write<T>(off, v);
    else if (which == 1)
      m->pads.bus().write<T>(off, v);
    else
      m->sio.bus().write<T>(off, v);
  }
};
} // namespace

TEST_CASE("rp2350 spi master: GPIO chip selects start high and go low only while selected") {
  testing::gpio_model g;
  gpio<gbus> io({gbus{&g, 0}, gbus{&g, 1}, gbus{&g, 2}});
  gpio_chip_selects<gbus, 4> cs(io, {9, 12, 13, 14});
  REQUIRE(cs.open());
  for (unsigned p : {9u, 12u, 13u, 14u}) {
    CHECK(g.level[p]);
    CHECK_EQ(g.transitions(p), 1u); // pulled low at reset, driven high once
  }
  cs.select(2);
  CHECK(!g.level[13]);
  CHECK(g.level[9] && g.level[12] && g.level[14]);
  cs.deselect(2);
  CHECK(g.level[13]);
  cs.select(4); // none: ignored
  CHECK_EQ(g.contention, 0u);
}

// --- slave ---------------------------------------------------------------------------------

TEST_CASE("rp2350 spi slave: bytes in both directions, the mode set before the enable") {
  spi_model m;
  spi_slave<bus> s(m.s.bus());
  s.open(spi_mode::mode3);
  CHECK(m.slave());
  CHECK(m.enabled());
  CHECK(m.mode() == spi_mode::mode3);
  CHECK_EQ(m.config_live, 0u);
  CHECK_EQ(spi_slave<bus>::max_sck_hz(150'000'000), 12'500'000u);
  REQUIRE(s.put(0xc1));
  REQUIRE(s.put(0xc2));
  CHECK_EQ(m.clock_in(0x31), 0xc1u);
  CHECK_EQ(m.clock_in(0x32), 0xc2u);
  CHECK_EQ(m.clock_in(0x33), 0u); // nothing queued: an underrun
  CHECK_EQ(m.underruns, 1u);
  std::uint8_t v = 0;
  for (unsigned want : {0x31u, 0x32u, 0x33u}) {
    REQUIRE(s.get(v));
    CHECK_EQ(v, want);
  }
  CHECK(!s.get(v));
  CHECK(!s.take_overrun());
  CHECK_EQ(m.fifo_misuse, 0u);
}

TEST_CASE("rp2350 spi slave: put refuses a full FIFO; a byte into a full RX FIFO is reported") {
  spi_model m;
  spi_slave<bus> s(m.s.bus());
  s.open(spi_mode::mode0);
  for (int i = 0; i < 8; ++i)
    CHECK(s.put(static_cast<std::uint8_t>(i)));
  CHECK(!s.put(8));
  for (int i = 0; i < 9; ++i)
    (void)m.clock_in(static_cast<std::uint8_t>(i));
  CHECK(s.take_overrun());
  CHECK(!s.take_overrun());
  std::uint8_t v = 0;
  for (int i = 0; i < 8; ++i)
    REQUIRE(s.get(v));
  CHECK_EQ(v, 7u); // the ninth was lost
  CHECK_EQ(m.fifo_misuse, 0u);
}
