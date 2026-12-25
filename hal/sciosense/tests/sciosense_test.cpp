// The AS6500 driver against its register model (testing/as6500_model.hpp), wired as on the
// HAT: two converters on one SPI bus, chip selects 0 and 1.
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace sb = vtr::serial_bus;
namespace a = vtr::sciosense::as6500;
namespace m = vtr::sciosense::testing;

namespace {

using spi_bus = sb::sim::spi_controller<4>;
using spi_dev = sb::spi_device<spi_bus>;
using driver = a::tdc<spi_dev, sb::sim::clock>;

struct rig {
  sb::sim::clock clock;
  spi_bus bus;
  m::as6500_model hw1{clock}, hw2{clock};
  spi_dev dev1{bus, {0, a::spi_mode_required, 20'000'000}};
  spi_dev dev2{bus, {1, a::spi_mode_required, 20'000'000}};
  driver tdc1{dev1, clock}, tdc2{dev2, clock};
  rig() {
    (void)bus.attach(0, hw1);
    (void)bus.attach(1, hw2);
  }
};

struct seen {
  unsigned channel;
  gpsdo::tdc_raw raw;
  friend bool operator==(const seen&, const seen&) = default;
};

} // namespace

TEST_CASE("as6500: the configuration image, byte by byte") {
  const auto img = a::config_image({});
  REQUIRE(img);
  CHECK_EQ((*img)[0], 0x9Fu); // RSTIDX, REFCLK and the four STOP pins
  CHECK_EQ((*img)[1], 0x0Fu); // four hits, standard resolution
  CHECK_EQ((*img)[2], 0x00u);
  CHECK_EQ((*img)[3], 0xA0u); // 100000 = 0x0186A0, low byte first
  CHECK_EQ((*img)[4], 0x86u);
  CHECK_EQ((*img)[5], 0x01u);
  for (unsigned i = 0; i < 11; ++i)
    CHECK_EQ((*img)[6 + i], a::fixed_cfg6_to_16[i]);
  a::config c;
  c.stops = 0x5;
  c.refclk_pin = false;
  c.rstidx_pin = false;
  c.high_resolution = a::resolution::x4;
  c.common_fifo_read = true;
  c.blockwise_fifo_read = true;
  c.divisions = 0xF'FFFF;
  const auto img2 = a::config_image(c);
  REQUIRE(img2);
  CHECK_EQ((*img2)[0], 0x05u);
  CHECK_EQ((*img2)[1], 0x85u);
  CHECK_EQ((*img2)[2], 0xC0u);
  CHECK_EQ((*img2)[5], 0x0Fu);
}

TEST_CASE("as6500: configurations the chip cannot hold are refused") {
  a::config c;
  c.divisions = 0;
  CHECK(a::config_image(c).error() == sb::device_error::out_of_range);
  c.divisions = 1u << 20;
  CHECK(a::config_image(c).error() == sb::device_error::out_of_range);
  c = {};
  c.stops = 0x10;
  CHECK(a::config_image(c).error() == sb::device_error::out_of_range);
  c = {};
  c.refid_bits = 25;
  CHECK(a::config_image(c).error() == sb::device_error::out_of_range);
  rig r;
  CHECK(r.tdc1.start(c).error() == sb::device_error::out_of_range);
  CHECK_EQ(r.bus.transactions(), 0u); // nothing sent
}

TEST_CASE("as6500: start resets, writes, verifies, then initializes") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  CHECK(r.tdc1.started());
  CHECK_EQ(r.hw1.power_resets, 1u);
  CHECK_EQ(r.hw1.inits, 1u);
  CHECK(r.hw1.measuring);
  CHECK(r.hw1.cfg == *a::config_image({}));
  CHECK_EQ(r.hw1.wrong_mode, 0u);
  CHECK_EQ(r.hw1.early, 0u); // tPOR waited after the reset
  CHECK_EQ(r.hw1.bad_opcode + r.hw1.bad_address, 0u);
  CHECK_EQ(r.bus.transactions(), 4u); // power, write, read back, init
  CHECK(r.clock.now_us() >= 2 * a::t_por_us);
  CHECK(!r.hw2.measuring); // the other converter untouched
}

TEST_CASE("as6500: the driver waits tPOR after init before the next command") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  r.hw1.stop(0, 1, 2);
  REQUIRE(r.tdc1.read_channel(1));
  CHECK_EQ(r.hw1.early, 0u);
  REQUIRE(r.tdc1.restart());
  REQUIRE(r.tdc1.read_channel(1).error() == sb::device_error::empty);
  CHECK_EQ(r.hw1.early, 0u);
}

TEST_CASE("as6500: nothing on MISO is wrong_id, and measurement is not started") {
  rig r;
  r.hw1.absent = true;
  CHECK(r.tdc1.start({}).error() == sb::device_error::wrong_id);
  CHECK(!r.tdc1.started());
  rig r2;
  r2.hw2.miso_stuck_low = true;
  CHECK(r2.tdc2.start({}).error() == sb::device_error::wrong_id);
  CHECK_EQ(r2.hw2.inits, 0u);
  CHECK(!r2.hw2.measuring);
  // No device at all on the chip select: the bus reads all ones.
  spi_dev none{r.bus, {3, a::spi_mode_required, 1'000'000}};
  driver d(none, r.clock);
  CHECK(d.start({}).error() == sb::device_error::wrong_id);
}

TEST_CASE("as6500: a configuration that does not stick is verify_failed, and init is not sent") {
  rig r;
  r.hw1.ignore_config_writes = true;
  CHECK(r.tdc1.start({}).error() == sb::device_error::verify_failed);
  CHECK_EQ(r.hw1.inits, 0u);
  CHECK(!r.hw1.measuring);
  CHECK(!r.tdc1.started());
}

TEST_CASE("as6500: bus errors during start stop it where they happen") {
  for (std::uint64_t at = 0; at < 4; ++at) {
    rig r;
    r.bus.inject({.transaction = at, .at_byte = 1, .error = sb::bus_error::fault});
    const auto e = r.tdc1.start({});
    REQUIRE(!e);
    CHECK(e.error() == sb::device_error::fault);
    CHECK(!r.tdc1.started());
    CHECK_EQ(r.bus.transactions(), at + 1); // nothing after the failure
  }
}

TEST_CASE("as6500: read_channel gives a channel's result, then empty") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  REQUIRE(r.hw1.stop(1, 0x123456, 54321));
  CHECK(r.tdc1.read_channel(1).error() == sb::device_error::empty);
  const auto x = r.tdc1.read_channel(2);
  REQUIRE(x);
  CHECK(*x == (gpsdo::tdc_raw{0x123456, 54321}));
  CHECK(r.tdc1.read_channel(2).error() == sb::device_error::empty);
  CHECK(r.tdc1.read_channel(0).error() == sb::device_error::out_of_range);
  CHECK(r.tdc1.read_channel(5).error() == sb::device_error::out_of_range);
}

TEST_CASE("as6500: a result out of range is bad_value") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  REQUIRE(r.hw1.stop(0, 7, 100'000)); // TSTOP at REFCLK_DIVISIONS: never reported
  CHECK(r.tdc1.read_channel(1).error() == sb::device_error::bad_value);
  a::config c;
  c.refid_bits = 20;
  REQUIRE(r.tdc1.start(c));
  REQUIRE(r.hw1.stop(0, 1u << 20, 5)); // wider than the configured index
  CHECK(r.tdc1.read_channel(1).error() == sb::device_error::bad_value);
}

TEST_CASE("as6500: drain reads every channel until all are empty, each in order") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  std::vector<seen> want;
  for (std::uint32_t i = 0; i < 3; ++i) {
    REQUIRE(r.hw1.stop(0, 10 + i, 1000 + i));
    REQUIRE(r.hw1.stop(3, 20 + i, 2000 + i));
  }
  REQUIRE(r.hw1.stop(2, 30, 3000));
  CHECK(r.hw1.interrupt_low());
  std::vector<seen> got;
  const auto rep = r.tdc1.drain([&](unsigned ch, gpsdo::tdc_raw x) { got.push_back({ch, x}); });
  REQUIRE(rep);
  CHECK_EQ(rep->results, 7u);
  CHECK_EQ(rep->rounds, 4u); // three with results, one that found all empty
  CHECK(!rep->pending);
  CHECK_EQ(rep->full, 0u);
  CHECK(!r.hw1.interrupt_low());
  const std::vector<seen> expect{{1, {10, 1000}}, {3, {30, 3000}}, {4, {20, 2000}}, {1, {11, 1001}},
                                 {4, {21, 2001}}, {1, {12, 1002}}, {4, {22, 2002}}};
  CHECK(got == expect);
}

TEST_CASE("as6500: drain with nothing to read takes one round") {
  rig r;
  REQUIRE(r.tdc2.start({}));
  int calls = 0;
  const auto rep = r.tdc2.drain([&](unsigned, gpsdo::tdc_raw) { ++calls; });
  REQUIRE(rep);
  CHECK_EQ(rep->rounds, 1u);
  CHECK_EQ(calls, 0);
}

TEST_CASE("as6500: a full FIFO is flagged; the stops it rejected are gone") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  for (std::uint32_t i = 0; i < 20; ++i)
    (void)r.hw1.stop(0, i, i);
  CHECK_EQ(r.hw1.dropped, 4u);
  std::uint32_t n = 0, last = 0;
  const auto rep = r.tdc1.drain([&](unsigned, gpsdo::tdc_raw x) {
    ++n;
    last = x.refid;
  });
  REQUIRE(rep);
  CHECK_EQ(n, 16u);
  CHECK_EQ(last, 15u);
  CHECK_EQ(rep->full, 0x1u);
  CHECK_EQ(r.tdc1.full_drains(), 1u);
  // The two stops after the read from the full FIFO restart it and are not stored.
  CHECK(!r.hw1.stop(0, 100, 1));
  CHECK(!r.hw1.stop(0, 101, 1));
  CHECK(r.hw1.stop(0, 102, 1));
}

TEST_CASE("as6500: at 4x resolution the FIFO is four deep") {
  rig r;
  a::config c;
  c.high_resolution = a::resolution::x4;
  REQUIRE(r.tdc1.start(c));
  for (std::uint32_t i = 0; i < 5; ++i)
    (void)r.hw1.stop(1, i, i);
  const auto rep = r.tdc1.drain([](unsigned, gpsdo::tdc_raw) {});
  REQUIRE(rep);
  CHECK_EQ(rep->results, 4u);
  CHECK_EQ(rep->full, 0x2u);
  CHECK_EQ(rep->rounds, 5u);
}

TEST_CASE("as6500: a converter that keeps producing ends the drain at its bound") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  std::uint32_t k = 0;
  (void)r.hw1.stop(0, k, k);
  // Every result read brings another: an INTERRUPT that never goes high.
  const auto rep = r.tdc1.drain([&](unsigned, gpsdo::tdc_raw) {
    ++k;
    (void)r.hw1.stop(0, k, k);
  });
  REQUIRE(rep);
  CHECK(rep->pending);
  CHECK_EQ(rep->rounds, a::fifo_depth(a::resolution::standard) + 1);
  const auto rep2 = r.tdc1.drain([](unsigned, gpsdo::tdc_raw) {}, 3);
  REQUIRE(rep2);
  CHECK_EQ(rep2->rounds, 2u); // one result, then empty
}

TEST_CASE("as6500: results out of range are counted, not delivered") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  REQUIRE(r.hw1.stop(0, 1, 99'999));
  REQUIRE(r.hw1.stop(0, 2, 0xFF'FFFF)); // stop all ones, index not: not the empty marker
  REQUIRE(r.hw1.stop(0, 3, 5));
  std::vector<seen> got;
  const auto rep = r.tdc1.drain([&](unsigned ch, gpsdo::tdc_raw x) { got.push_back({ch, x}); });
  REQUIRE(rep);
  CHECK_EQ(rep->results, 2u);
  CHECK_EQ(rep->rejected, 1u);
  CHECK(got == (std::vector<seen>{{1, {1, 99'999}}, {1, {3, 5}}}));
  CHECK_EQ(r.tdc1.rejected(), 1u);
}

TEST_CASE("as6500: a bus error ends the drain; earlier rounds were delivered") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  for (std::uint32_t i = 0; i < 3; ++i)
    REQUIRE(r.hw1.stop(0, i, i));
  r.bus.inject(
      {.transaction = r.bus.transactions() + 1, .at_byte = 10, .error = sb::bus_error::timeout});
  unsigned n = 0;
  const auto rep = r.tdc1.drain([&](unsigned, gpsdo::tdc_raw) { ++n; });
  REQUIRE(!rep);
  CHECK(rep.error() == sb::device_error::timeout);
  CHECK_EQ(n, 1u);
  CHECK_EQ(r.tdc1.lost_bursts(), 1u);
  // The second result was popped by the failed burst: lost. The third is still there.
  const auto x = r.tdc1.read_channel(1);
  REQUIRE(x);
  CHECK_EQ(x->refid, 2u);
}

TEST_CASE("as6500: a MISO that is held low gives an error and no edge") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  r.hw1.miso_stuck_low = true;
  unsigned n = 0;
  const std::size_t before = r.bus.transactions();
  const auto rep = r.tdc1.drain([&](unsigned, gpsdo::tdc_raw) { ++n; });
  REQUIRE(!rep);
  CHECK(rep.error() == sb::device_error::wrong_id);
  CHECK_EQ(n, 0u);
  CHECK_EQ(r.bus.transactions() - before, 1u); // not until the bound
  CHECK_EQ(r.tdc1.lost_bursts(), 1u);
  CHECK(r.tdc1.started());
}

TEST_CASE("as6500: a MISO that is held low during a drain leaves the edges before it") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  REQUIRE(r.hw1.stop(0, 7, 70));
  std::vector<seen> got;
  const auto rep = r.tdc1.drain([&](unsigned ch, gpsdo::tdc_raw x) {
    got.push_back({ch, x});
    r.hw1.miso_stuck_low = true;
  });
  REQUIRE(!rep);
  CHECK(rep.error() == sb::device_error::wrong_id);
  CHECK(got == (std::vector<seen>{{1, {7, 70}}}));
}

TEST_CASE("as6500: edges at index 0 and time 0 on three channels are edges, on four an error") {
  for (const unsigned zeros : {3u, 4u}) {
    rig r;
    REQUIRE(r.tdc1.start({}));
    for (unsigned ch = 0; ch < zeros; ++ch)
      REQUIRE(r.hw1.stop(ch, 0, 0));
    unsigned n = 0;
    const auto rep = r.tdc1.drain([&](unsigned, gpsdo::tdc_raw) { ++n; });
    CHECK_EQ(rep.has_value(), zeros == 3);
    CHECK_EQ(n, zeros == 3 ? 3u : 0u);
  }
}

TEST_CASE("as6500: check passes while the settings are there, and takes no edge") {
  rig r;
  const auto unasked = r.tdc1.check();
  REQUIRE(!unasked);
  CHECK(unasked.error() == sb::device_error::sequence);
  CHECK_EQ(r.bus.transactions(), 0u);
  REQUIRE(r.tdc1.start({.stops = 0b0101, .divisions = 80'000}));
  REQUIRE(r.hw1.stop(2, 5, 50));
  CHECK(r.tdc1.check());
  CHECK(r.tdc1.started());
  const auto x = r.tdc1.read_channel(3);
  REQUIRE(x);
  CHECK_EQ(x->refid, 5u);
}

TEST_CASE("as6500: check says that a converter lost its settings, and start brings it back") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  r.hw1.power_on();
  r.clock.wait_us(a::t_por_us);
  const auto lost = r.tdc1.check();
  REQUIRE(!lost);
  CHECK(lost.error() == sb::device_error::restarted);
  CHECK(!r.tdc1.started());
  REQUIRE(r.tdc1.start({}));
  CHECK(r.tdc1.check());
  CHECK_EQ(r.hw1.early, 0u);
}

TEST_CASE("as6500: check tells a silent wire and a failed bus from a lost setting") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  r.hw1.absent = true;
  const auto gone = r.tdc1.check();
  REQUIRE(!gone);
  CHECK(gone.error() == sb::device_error::wrong_id);
  r.hw1.absent = false;
  r.hw1.miso_stuck_low = true;
  const auto held = r.tdc1.check();
  REQUIRE(!held);
  CHECK(held.error() == sb::device_error::wrong_id);
  r.hw1.miso_stuck_low = false;
  r.bus.inject({.transaction = r.bus.transactions(), .error = sb::bus_error::timeout});
  const auto failed = r.tdc1.check();
  REQUIRE(!failed);
  CHECK(failed.error() == sb::device_error::timeout);
  // The wire is back, and the settings were never gone.
  CHECK(r.tdc1.started());
  CHECK(r.tdc1.check());
}

TEST_CASE("as6500: decoding agrees with gpsdo::decode_result on the HAT's configuration") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  REQUIRE(r.hw1.stop(0, 0xFF'FFFE, 99'999)); // the widest index
  const auto x = r.tdc1.read_channel(1);
  REQUIRE(x);
  const std::array<std::uint8_t, 6> bytes{0xFF, 0xFF, 0xFE, 0x01, 0x86, 0x9F};
  const auto y = gpsdo::decode_result(bytes, r.tdc1.converter());
  REQUIRE(y);
  CHECK(*x == *y);
  CHECK_EQ(r.tdc1.converter().divisions, 100'000u);
}

TEST_CASE("as6500: the two converters on one bus are independent") {
  rig r;
  REQUIRE(r.tdc1.start({}));
  a::config c;
  c.stops = 0x3;
  REQUIRE(r.tdc2.start(c));
  CHECK(!r.hw2.stop(2, 1, 1)); // STOP3 disabled on converter 2
  REQUIRE(r.hw2.stop(1, 4, 4));
  REQUIRE(r.hw1.stop(1, 5, 5));
  CHECK_EQ(r.tdc2.read_channel(2)->refid, 4u);
  CHECK_EQ(r.tdc1.read_channel(2)->refid, 5u);
}
