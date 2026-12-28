// The DMA driver against the DMA model (testing/dma_model.hpp), with the SPI and PIO models
// behind it: SPI frames to and from a TDC, the edge captures streamed into a ring.
#include <cstdint>
#include <vector>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/testing/dma_model.hpp>
#include <vtr/rp2350/testing/pio_model.hpp>
#include <vtr/rp2350/testing/spi_model.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;

TEST_CASE("rp2350 dma: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(dma_error::bad_config, dma_error::overrun), "");
}

using testing::dma_model;
using dbus = dma_model::sp::bus_type;
using dma_t = dma<dbus>;

namespace {
constexpr std::uint32_t ram = dma_model::sram_base;

void fill(dma_model& m, std::uint32_t addr, std::uint32_t n, std::uint8_t seed) {
  for (std::uint32_t i = 0; i < n; ++i)
    *m.mem(addr + i) = static_cast<std::uint8_t>(seed + i * 7);
}
std::uint32_t word(dma_model& m, std::uint32_t addr) {
  std::uint32_t v = 0;
  for (unsigned i = 0; i < 4; ++i)
    v |= std::uint32_t{*m.mem(addr + i)} << (8 * i);
  return v;
}
// Polls until the channel leaves `running`, at most `n` times.
dma_state wait(dma_t& d, unsigned ch, unsigned n = 10'000) {
  dma_state s = d.state(ch);
  for (unsigned i = 0; i < n && s == dma_state::running; ++i)
    s = d.state(ch);
  return s;
}
dma_config copy(std::uint32_t from, std::uint32_t to, std::uint32_t n) {
  dma_config c;
  c.read = from;
  c.write = to;
  c.count = n;
  return c;
}
} // namespace

// --- the controller ---------------------------------------------------------------------------

TEST_CASE("rp2350 dma: the numbers that the driver and the model share are the data sheet's") {
  // Table 1254, "DREQs".
  CHECK_EQ(dreq::pio_tx(0, 0), 0u);
  CHECK_EQ(dreq::pio_tx(0, 3), 3u);
  CHECK_EQ(dreq::pio_tx(1, 0), 8u);
  CHECK_EQ(dreq::pio_tx(2, 3), 19u);
  // Table 1253, "Control register aliases": CTRL, WRITE_ADDR, TRANS_COUNT and READ_ADDR_TRIG from
  // 0x30 in alias 3, and CTRL at 0x10 in alias 1.
  CHECK_EQ(dma_regs::ch(0, dma_regs::al3_trans_count), 0x38u);
  CHECK_EQ(dma_regs::ch(1, dma_regs::al3_read_addr_trig), 0x7cu);
  CHECK_EQ(dma_regs::ch(1, dma_regs::al1_ctrl), 0x50u);
}

TEST_CASE("rp2350 dma: a copy runs to completion and reports done once") {
  dma_model m;
  dma_t d(m.s.bus());
  fill(m, ram, 64, 3);
  REQUIRE(d.start(2, copy(ram, ram + 0x100, 64)).has_value());
  CHECK(wait(d, 2) == dma_state::done);
  for (unsigned i = 0; i < 64; ++i)
    CHECK_EQ(*m.mem(ram + 0x100 + i), *m.mem(ram + i));
  CHECK_EQ(d.remaining(2), 0u);
  d.acknowledge(2);
  CHECK(d.state(2) == dma_state::idle);
  CHECK_EQ(m.completions[2], 1u);
  CHECK_EQ(m.live + m.unaligned + m.refused, 0u);
}

TEST_CASE("rp2350 dma: a register sees a narrow write in each of its lanes") {
  dma_model m;
  dma_t d(m.s.bus());
  std::uint32_t seen = 0;
  m.ports.push_back({0x5020'0000u, 0x100, [](std::uint32_t) { return 0u; },
                     [&seen](std::uint32_t, std::uint32_t v) { seen = v; }});
  *m.mem(ram) = 0x34;
  *m.mem(ram + 1) = 0x12;
  dma_config c = copy(ram, 0x5020'0010u, 1);
  c.incr_write = false;
  c.size = dma_size::half;
  REQUIRE(d.start(0, c).has_value());
  CHECK(wait(d, 0) == dma_state::done);
  CHECK_EQ(seen, 0x1234'1234u);
  c.size = dma_size::byte;
  REQUIRE(d.start(0, c).has_value());
  CHECK(wait(d, 0) == dma_state::done);
  CHECK_EQ(seen, 0x3434'3434u);
}

TEST_CASE("rp2350 dma: a config the hardware cannot do is refused with nothing written") {
  dma_model m;
  dma_t d(m.s.bus());
  dma_config c = copy(ram, ram + 0x100, 0); // zero count (RP2350-E8)
  CHECK(d.start(0, c).error() == dma_error::bad_config);
  c = copy(ram + 2, ram + 0x100, 4);
  c.size = dma_size::word; // unaligned
  CHECK(d.start(0, c).error() == dma_error::bad_config);
  c = copy(ram, ram + 0x100, 4);
  c.chain_to = 0; // itself
  CHECK(d.start(0, c).error() == dma_error::bad_config);
  CHECK(d.start(16, copy(ram, ram + 4, 1)).error() == dma_error::bad_config);
  c = copy(ram, ram + 0x104, 4);
  c.ring_bits = 4; // the ring's address not aligned to its 16 bytes
  CHECK(d.start(0, c).error() == dma_error::bad_config);
  c = copy(ram, ram + 4, dma_regs::count_max + 1);
  CHECK(d.start(0, c).error() == dma_error::bad_config);
  CHECK_EQ(m.s.writes(), 0u);
}

TEST_CASE("rp2350 dma: a running channel is not reprogrammed") {
  dma_model m;
  dma_t d(m.s.bus());
  dma_config c = copy(ram, ram + 0x100, 4);
  c.treq = 5; // a request never asserted: it waits
  REQUIRE(d.start(1, c).has_value());
  CHECK(d.state(1) == dma_state::running);
  CHECK(d.start(1, copy(ram, ram + 0x200, 4)).error() == dma_error::busy);
  CHECK(d.arm(1, copy(ram, ram + 0x200, 4)).error() == dma_error::busy);
  CHECK_EQ(m.live, 0u);
  CHECK(d.abort(1u << 1));
}

TEST_CASE("rp2350 dma: a chained channel runs when the first completes") {
  dma_model m;
  dma_t d(m.s.bus());
  fill(m, ram, 32, 9);
  REQUIRE(d.arm(5, copy(ram + 0x100, ram + 0x200, 32)).has_value());
  CHECK_EQ(m.triggers[5], 0u); // armed, not started
  dma_config first = copy(ram, ram + 0x100, 32);
  first.chain_to = 5;
  REQUIRE(d.start(4, first).has_value());
  CHECK(wait(d, 4) == dma_state::done);
  CHECK(wait(d, 5) == dma_state::done);
  for (unsigned i = 0; i < 32; ++i)
    CHECK_EQ(*m.mem(ram + 0x200 + i), *m.mem(ram + i));
  CHECK_EQ(m.triggers[5], 1u);
  // Channels started together.
  REQUIRE(d.arm(6, copy(ram, ram + 0x300, 8)).has_value());
  REQUIRE(d.arm(7, copy(ram, ram + 0x400, 8)).has_value());
  d.trigger((1u << 6) | (1u << 7));
  CHECK(wait(d, 6) == dma_state::done);
  CHECK(wait(d, 7) == dma_state::done);
  CHECK_EQ(*m.mem(ram + 0x407), *m.mem(ram + 7));
  // A finished channel not acknowledged, then armed again: idle until triggered, not done.
  REQUIRE(d.arm(6, copy(ram, ram + 0x300, 8)).has_value());
  CHECK(d.state(6) == dma_state::idle);
  d.trigger(1u << 6);
  CHECK(wait(d, 6) == dma_state::done);
}

TEST_CASE("rp2350 dma: a high-priority channel is served before the others") {
  dma_model m;
  m.bandwidth = 1;
  dma_t d(m.s.bus());
  REQUIRE(d.start(0, copy(ram, ram + 0x1000, 64)).has_value());
  dma_config hi = copy(ram, ram + 0x2000, 64);
  hi.high_priority = true;
  REQUIRE(d.start(1, hi).has_value());
  CHECK(wait(d, 1) == dma_state::done);
  CHECK(d.remaining(0) > 32u); // the other got few turns meanwhile
  CHECK(wait(d, 0) == dma_state::done);
}

TEST_CASE(
    "rp2350 dma: a bus error halts the channel without chaining; it restarts only once cleared") {
  dma_model m;
  dma_t d(m.s.bus());
  REQUIRE(d.arm(1, copy(ram, ram + 0x300, 4)).has_value());
  dma_config c = copy(0x10000000, ram + 0x100, 4); // nothing there for the DMA
  c.chain_to = 1;
  REQUIRE(d.start(0, c).has_value());
  CHECK(wait(d, 0) == dma_state::error);
  CHECK(d.error(0) == dma_error::read_error);
  CHECK_EQ(m.triggers[1], 0u); // 12.6.7.1: no CHAIN_TO
  CHECK(d.start(0, copy(ram, ram + 0x100, 4)).error() == dma_error::busy);
  REQUIRE(d.clear_error(0));
  REQUIRE(d.start(0, copy(ram, ram + 0x100, 4)).has_value());
  CHECK(wait(d, 0) == dma_state::done);
  // A write error.
  REQUIRE(d.start(3, copy(ram, 0x60000000, 4)).has_value());
  CHECK(wait(d, 3) == dma_state::error);
  CHECK(d.error(3) == dma_error::write_error);
  CHECK_EQ(m.refused, 0u);
}

TEST_CASE("rp2350 dma: abort stops a stuck channel and its chain does not fire (RP2350-E5)") {
  dma_model m;
  dma_t d(m.s.bus());
  REQUIRE(d.arm(9, copy(ram, ram + 0x300, 4)).has_value());
  dma_config c = copy(ram, ram + 0x100, 16);
  c.treq = dreq::spi1_rx; // three requests, then none: the channel waits for ever
  c.chain_to = 9;
  unsigned requests = 3;
  m.dreqs[dreq::spi1_rx] = [&requests] { return requests > 0 && requests-- > 0; };
  REQUIRE(d.start(8, c).has_value());
  m.step(50);
  CHECK(d.state(8) == dma_state::running);
  CHECK_EQ(d.remaining(8), 13u); // and it was the last channel to write
  REQUIRE(d.abort(1u << 8));
  m.step(50);
  CHECK(d.state(8) == dma_state::idle);
  CHECK_EQ(m.triggers[9], 0u);
  CHECK(!m.busy(9));
  CHECK_EQ(m.intr(), 0u);
  // And the channel can be used again at once: the restart is not lost in the abort's end.
  fill(m, ram + 0x400, 4, 0x40);
  REQUIRE(d.start(8, copy(ram + 0x400, ram + 0x500, 4)).has_value());
  CHECK(wait(d, 8) == dma_state::done);
  CHECK_EQ(*m.mem(ram + 0x503), *m.mem(ram + 0x403));
  CHECK_EQ(m.abort_triggers, 0u);
  CHECK_EQ(m.abort_enabled, 0u); // the erratum's workaround: EN is clear before
}

TEST_CASE("rp2350 dma: a channel restarted straight after its abort transfers its data") {
  dma_model m;
  dma_t d(m.s.bus());
  dma_config c = copy(ram, ram + 0x100, 16);
  c.treq = dreq::spi1_rx;
  REQUIRE(d.start(8, c).has_value());
  REQUIRE(d.abort(1u << 8));
  fill(m, ram + 0x400, 4, 0x11);
  REQUIRE(d.start(8, copy(ram + 0x400, ram + 0x500, 4)).has_value());
  CHECK(wait(d, 8) == dma_state::done);
  CHECK_EQ(*m.mem(ram + 0x500), 0x11u);
  CHECK_EQ(m.abort_triggers, 0u);
}

TEST_CASE("rp2350 dma: an abort that never finishes is reported, bounded") {
  dma_model m;
  m.abort_steps = max_polls * 2;
  dma_t d(m.s.bus());
  dma_config c = copy(ram, ram + 0x100, 16);
  c.treq = dreq::spi1_rx;
  REQUIRE(d.start(8, c).has_value());
  CHECK(!d.abort(1u << 8));
}

TEST_CASE("rp2350 dma: a disarmed channel is not started by a chain") {
  dma_model m;
  dma_t d(m.s.bus());
  REQUIRE(d.arm(9, copy(ram, ram + 0x300, 4)).has_value());
  dma_config first = copy(ram, ram + 0x100, 16);
  first.chain_to = 9;
  first.treq = dreq::spi1_rx;
  bool request = false;
  m.dreqs[dreq::spi1_rx] = [&request] { return request; };
  REQUIRE(d.start(8, first).has_value());
  REQUIRE(d.disarm(9));
  request = true;
  CHECK(wait(d, 8) == dma_state::done);
  m.step(20);
  CHECK_EQ(m.triggers[9], 0u);
  CHECK(d.state(9) == dma_state::idle);
  // Armed again, the same chain starts it.
  REQUIRE(d.arm(9, copy(ram, ram + 0x300, 4)).has_value());
  REQUIRE(d.start(8, first).has_value());
  CHECK(wait(d, 8) == dma_state::done);
  CHECK(wait(d, 9) == dma_state::done);
}

TEST_CASE("rp2350 dma: a channel that is disarmed while it runs gets to its end first") {
  dma_model m;
  dma_t d(m.s.bus());
  fill(m, ram, 8, 5);
  // Started at each step of the disarming, before it and in the middle of it.
  for (unsigned at = 0; at < 12; ++at) {
    REQUIRE(d.arm(9, copy(ram, ram + 0x300, 8)).has_value());
    const unsigned before = m.completions[9];
    unsigned left = at;
    m.on_step = [&] {
      if (left-- == 0)
        m.s.bus().write<std::uint32_t>(dma_regs::multi_chan_trigger, 1u << 9);
    };
    REQUIRE(d.disarm(9));
    m.on_step = nullptr;
    m.step(30);
    CHECK(!m.busy(9));
    const bool ran = m.completions[9] != before;
    CHECK_EQ(d.remaining(9), 0u); // never cut in its middle
    CHECK_EQ(d.state(9) == dma_state::done, ran);
    d.acknowledge(9);
  }
  // One that waits for ever cannot be let to its end: it goes on, and the caller hears so.
  dma_config stuck = copy(ram, ram + 0x100, 4);
  stuck.treq = dreq::spi1_rx;
  REQUIRE(d.start(9, stuck).has_value());
  CHECK(!d.disarm(9));
  CHECK(m.busy(9));
}

TEST_CASE("rp2350 dma: a channel raises the interrupt line only where it is asked to") {
  dma_model m;
  dma_t d(m.s.bus());
  d.enable_interrupt(3, true);
  d.enable_interrupt(4, true);
  d.enable_interrupt(4, false);
  REQUIRE(d.start(4, copy(ram, ram + 0x100, 4)).has_value());
  CHECK(wait(d, 4) == dma_state::done);
  CHECK_EQ(m.pending(), 0u);
  REQUIRE(d.start(3, copy(ram, ram + 0x100, 4)).has_value());
  CHECK(wait(d, 3) == dma_state::done);
  CHECK_EQ(m.pending(), 1u << 3);
  d.acknowledge(3);
  CHECK_EQ(m.pending(), 0u);
  CHECK_EQ(d.read_address(3), ram + 4);
}

TEST_CASE("rp2350 dma: a channel that writes another's count and address starts it, and a zero "
          "address does not") {
  dma_model m;
  dma_t d(m.s.bus());
  const auto put = [&](std::uint32_t at, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
      *m.mem(at + i) = static_cast<std::uint8_t>(v >> (8 * i));
  };
  fill(m, ram + 0x40, 4, 0x21);
  // Two sets of {count, address}: memory to copy, then nothing.
  put(ram, 4);
  put(ram + 4, ram + 0x40);
  put(ram + 8, 0);
  put(ram + 12, 0);
  dma_config data = copy(ram + 0x80, ram + 0x100, 1);
  data.chain_to = 1;
  REQUIRE(d.arm(0, data).has_value());
  dma_config loader = copy(ram, base::dma + dma_regs::ch(0, dma_regs::al3_trans_count), 2);
  loader.size = dma_size::word;
  loader.ring_bits = 3;
  REQUIRE(d.start(1, loader).has_value());
  m.step(100);
  CHECK_EQ(m.triggers[0], 1u);
  CHECK_EQ(m.triggers[1], 2u); // at first, and by the chain
  CHECK_EQ(word(m, ram + 0x100), word(m, ram + 0x40));
  CHECK_EQ(*m.mem(ram + 0x104), 0u);
  CHECK(!m.active());
  CHECK_EQ(m.live + m.unaligned + m.refused, 0u);
}

// --- SPI frames to and from a TDC ---------------------------------------------------------------

namespace {
using sbus = testing::spi_model::sp::bus_type;
using master = spi_master<sbus, testing::model_cs>;
constexpr std::uint32_t spi1_base = 0x40088000;

struct spi_rig {
  dma_model dm;
  testing::spi_model sm{1};
  dma_t d{dm.s.bus()};
  master s{sm.s.bus(), sm.resets.bus(), block_reset::spi1, testing::model_cs{&sm}, sm.clk_hz};
  master::dma_channels ch{0, 1, spi1_base + spi_regs::dr};
  spi_rig() {
    sm.devices[0].mode = spi_mode::mode1;
    sm.devices[0].max_hz = 20'000'000;
    dm.ports.push_back(
        {spi1_base, 0x1000,
         [this](std::uint32_t off) { return sm.s.bus().read<std::uint32_t>(off); },
         [this](std::uint32_t off, std::uint32_t v) { sm.s.bus().write<std::uint32_t>(off, v); }});
    dm.dreqs[dreq::spi1_tx] = [this] {
      return (sm.s.peek(spi_regs::dmacr) & spi_regs::dmacr_txdmae) &&
             sm.tx_size() < spi_regs::fifo_depth;
    };
    dm.dreqs[dreq::spi1_rx] = [this] {
      return (sm.s.peek(spi_regs::dmacr) & spi_regs::dmacr_rxdmae) && sm.rx_size() > 0;
    };
    dm.on_step = [this] { sm.tick(); };
    CHECK(s.open());
  }
  // Polls the exchange to its end, at most `n` times.
  bus_result<bool> run(unsigned n = 10'000) {
    bus_result<bool> r = s.poll_exchange(d);
    for (unsigned i = 0; i < n && r && !*r; ++i)
      r = s.poll_exchange(d);
    return r;
  }
};
const spi_config tdc{0, spi_mode::mode1, 20'000'000};
} // namespace

TEST_CASE("rp2350 dma: an SPI frame to and from a TDC runs by DMA, the select held across it") {
  spi_rig r;
  r.sm.devices[0].replies = {0xee, 0x12, 0x34, 0x56};
  const std::uint8_t cmd[4] = {0x81, 0, 0, 0}; // a 24-bit register read
  for (unsigned i = 0; i < 4; ++i)
    *r.dm.mem(ram + i) = cmd[i];
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x40, 4).has_value());
  CHECK(r.sm.devices[0].selected);
  CHECK(r.s.transfer(tdc, cmd, {}).error() == bus_error::fault); // one at a time
  auto res = r.run();
  REQUIRE(res.has_value());
  CHECK(*res);
  CHECK(!r.sm.devices[0].selected);
  CHECK_EQ(*r.dm.mem(ram + 0x41), 0x12u);
  CHECK_EQ(*r.dm.mem(ram + 0x43), 0x56u);
  REQUIRE(r.sm.devices[0].transactions.size() == 1u);
  CHECK(r.sm.devices[0].transactions[0] == std::vector<std::uint8_t>(cmd, cmd + 4));
  CHECK_EQ(r.sm.s.peek(spi_regs::dmacr), 0u); // requests off again
  CHECK_EQ(r.sm.rx_lost + r.sm.unselected + r.sm.cs_busy + r.sm.config_live + r.sm.fifo_misuse, 0u);
  CHECK_EQ(r.sm.devices[0].wrong_mode + r.sm.devices[0].too_fast, 0u);
  // The polled transfer works after it.
  r.sm.devices[0].replies = {0x00, 0x77};
  std::uint8_t one[1]{};
  const std::uint8_t c1[1] = {0x02};
  REQUIRE(r.s.transfer(tdc, c1, one).has_value());
  CHECK_EQ(one[0], 0x77u);
}

TEST_CASE("rp2350 dma: 64 bytes with the shifter slow never overrun the RX FIFO") {
  spi_rig r;
  r.sm.frame_ticks = 3;
  for (unsigned i = 0; i < 64; ++i)
    r.sm.devices[0].replies.push_back(static_cast<std::uint8_t>(i));
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 64).has_value());
  auto res = r.run();
  REQUIRE(res.has_value() && *res);
  for (unsigned i = 0; i < 64; ++i)
    CHECK_EQ(*r.dm.mem(ram + 0x100 + i), i);
  CHECK_EQ(r.sm.rx_lost, 0u);
}

TEST_CASE("rp2350 dma: the exchange's RX keeps up with other channels taking the bus") {
  // One transfer a step for every channel; two long copies compete in turn. TX gets no
  // more turns than RX, so RX stays level and the RX FIFO never overruns.
  spi_rig r;
  r.dm.bandwidth = 1;
  REQUIRE(r.d.start(4, copy(ram + 0x2000, ram + 0x4000, 0x1000)).has_value());
  REQUIRE(r.d.start(5, copy(ram + 0x6000, ram + 0x8000, 0x1000)).has_value());
  for (unsigned i = 0; i < 64; ++i)
    r.sm.devices[0].replies.push_back(static_cast<std::uint8_t>(i + 1));
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 64).has_value());
  auto res = r.run(100'000);
  REQUIRE(res.has_value() && *res);
  CHECK_EQ(r.sm.rx_lost, 0u);
  CHECK_EQ(*r.dm.mem(ram + 0x13f), 64u);
}

TEST_CASE("rp2350 dma: an SPI exchange past its deadline is aborted and nothing goes out later") {
  spi_rig r;
  r.sm.stuck_clock = true;
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 16).has_value());
  auto res = r.run(500);
  REQUIRE(res.has_value());
  CHECK(!*res); // still pending
  CHECK(r.s.abort_exchange(r.d).error() == bus_error::timeout);
  CHECK(!r.sm.devices[0].selected);
  CHECK(!r.s.exchanging());
  CHECK_EQ(r.sm.block_resets, 1u);
  CHECK_EQ(r.sm.tx_size(), 0u);
  CHECK(!r.dm.busy(0));
  CHECK(!r.dm.busy(1));
  // The clock comes back: nothing is clocked out unselected.
  r.sm.stuck_clock = false;
  r.dm.step(200);
  CHECK_EQ(r.sm.unselected, 0u);
  // And the next exchange works.
  r.sm.devices[0].replies = {0x01, 0x02};
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 2).has_value());
  res = r.run();
  REQUIRE(res.has_value() && *res);
  CHECK_EQ(*r.dm.mem(ram + 0x101), 0x02u);
}

TEST_CASE("rp2350 dma: open during an SPI exchange is refused and the exchange completes") {
  spi_rig r;
  r.sm.devices[0].replies = {0x01, 0x02, 0x03, 0x04};
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 4).has_value());
  CHECK(!r.s.open());
  CHECK(r.sm.devices[0].selected);
  auto res = r.run();
  REQUIRE(res.has_value() && *res);
  CHECK_EQ(*r.dm.mem(ram + 0x103), 0x04u);
  CHECK(!r.sm.devices[0].selected);
  CHECK(r.s.open()); // nothing runs
}

TEST_CASE("rp2350 dma: a DMA bus error in an exchange is a fault with the select released") {
  spi_rig r;
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, 0x10000000, ram + 0x100, 4).has_value());
  auto res = r.run();
  CHECK(!res.has_value());
  CHECK(res.error() == bus_error::fault);
  CHECK(!r.sm.devices[0].selected);
  CHECK(!r.s.exchanging());
  CHECK_EQ(r.sm.tx_size(), 0u);
  // The errored channel was cleared with the abort: idle, and the next exchange works.
  CHECK(r.d.state(r.ch.tx) == dma_state::idle);
  CHECK(r.d.state(r.ch.rx) == dma_state::idle);
  r.sm.devices[0].replies = {0x05, 0x06};
  REQUIRE(r.s.start_exchange(tdc, r.d, r.ch, ram, ram + 0x100, 2).has_value());
  res = r.run();
  REQUIRE(res.has_value() && *res);
  CHECK_EQ(*r.dm.mem(ram + 0x101), 0x06u);
  // Bad requests touch nothing.
  CHECK(r.s.start_exchange(tdc, r.d, r.ch, ram, ram, 0).error() == bus_error::fault);
  CHECK(r.s.start_exchange(tdc, r.d, {2, 2, r.ch.dr}, ram, ram, 4).error() == bus_error::fault);
  CHECK(r.s.start_exchange({3, spi_mode::mode1, 1'000'000}, r.d, r.ch, ram, ram, 4).error() ==
        bus_error::fault);
  CHECK(!r.sm.devices[0].selected);
}

// --- the PIO edge captures into a ring
// ------------------------------------------------------------

namespace {
using pbus = testing::pio_model::sp::bus_type;
constexpr std::uint32_t pio0_base = 0x50200000, ring_addr = ram + 0x1000;

struct ring_rig {
  dma_model dm;
  testing::pio_model pm;
  pio::block<pbus> b{pm.s.bus()};
  dma_t d{dm.s.bus()};
  fifo_ring ring;
  std::uint64_t start = 0;
  static constexpr pio::pulse_train pps{300, 30};
  explicit ring_rig(std::uint32_t sequence = 0) {
    dm.ports.push_back(
        {pio0_base, 0x1000,
         [this](std::uint32_t off) { return pm.s.bus().read<std::uint32_t>(off); },
         [this](std::uint32_t off, std::uint32_t v) { pm.s.bus().write<std::uint32_t>(off, v); }});
    dm.dreqs[dreq::pio0_rx(0)] = [this] { return pm.rx_size(0) > 0; };
    dm.on_step = [this] { pm.run(10); };
    // The divider's output (SM1, pin 21) wired back to the capture (SM0).
    REQUIRE(b.load(pio::edge_capture_program, 0).has_value());
    REQUIRE(b.load(pio::pps_divider_program, 14).has_value());
    REQUIRE(pio::edge_capture::setup(b, 0, 0, 21).has_value());
    REQUIRE(pio::pps_divider::setup(b, 1, 14, 21, pps).has_value());
    REQUIRE(ring.start(d, 3, pio0_base + pio::regs_::rxf0, dreq::pio0_rx(0), ring_addr, 3, sequence)
                .has_value());
    start = pm.cycle;
    b.enable(3);
  }
  // Takes every word waiting: their sample cycles.
  std::vector<std::uint64_t> take() {
    std::vector<std::uint64_t> v;
    auto p = ring.pending(d);
    REQUIRE(p.has_value());
    for (std::uint32_t i = 0; i < p->count; ++i)
      v.push_back(pio::edge_capture::sample_cycle(
          word(dm, ring_addr + 4 * ((p->first + i) % ring.entries()))));
    ring.consume(p->count);
    return v;
  }
};
} // namespace

TEST_CASE("rp2350 dma: the edge captures stream into the ring, in order, past many wraps") {
  ring_rig r;
  std::vector<std::uint64_t> got;
  for (unsigned round = 0; round < 40; ++round) {
    r.dm.step(100); // 1000 cycles: three or four edges, under the ring's eight
    for (std::uint64_t s : r.take())
      got.push_back(s);
  }
  const auto rises = r.pm.rises(21);
  REQUIRE(got.size() + 1 >= rises.size()); // the last edge may still be in flight
  REQUIRE(got.size() > 100u);              // the ring of eight wrapped many times
  for (std::size_t i = 1; i < got.size(); ++i)
    CHECK_EQ(got[i] - got[i - 1], 300u);
  CHECK(r.pm.rx_size(0) <= 1u); // the FIFO kept empty: no capture dropped
  CHECK_EQ(r.dm.live + r.dm.unaligned, 0u);
}

TEST_CASE("rp2350 dma: a ring whose sequence ends every two laps restarts itself, positions kept") {
  // The same as the default ring's reload every 2^28 - 8 words, sixteen words at a time.
  ring_rig r(16);
  std::vector<std::uint64_t> got;
  for (unsigned round = 0; round < 40; ++round) {
    r.dm.step(100);
    for (std::uint64_t s : r.take())
      got.push_back(s);
  }
  REQUIRE(got.size() > 100u); // six reloads and more
  for (std::size_t i = 1; i < got.size(); ++i)
    CHECK_EQ(got[i] - got[i - 1], 300u);
  CHECK(r.dm.completions[3] >= 6u);
}

TEST_CASE("rp2350 dma: a consumer lapped by the captures is told, and resyncs") {
  ring_rig r;
  r.dm.step(100);
  (void)r.take();
  r.dm.step(400); // twelve edges or more: more than the ring holds
  auto p = r.ring.pending(r.d);
  CHECK(!p.has_value());
  CHECK(p.error() == dma_error::overrun);
  r.ring.resync(r.d);
  r.dm.step(100);
  const auto v = r.take();
  REQUIRE(v.size() >= 2u);
  for (std::size_t i = 1; i < v.size(); ++i)
    CHECK_EQ(v[i] - v[i - 1], 300u);
}

// The count reloads every `period` words (MODE trigger-self): a period that is a multiple
// of the ring keeps word k at k mod entries across the reload. (2^28 words take too long
// to run through the model; this is checked here instead.)
static_assert(fifo_ring::period(1) % 2 == 0 && fifo_ring::period(13) % 8192 == 0);
static_assert(fifo_ring::period(3) <= dma_regs::count_max &&
              fifo_ring::period(3) > dma_regs::count_max - 8);

TEST_CASE("rp2350 dma: a ring the DMA cannot do is refused") {
  dma_model m;
  dma_t d(m.s.bus());
  fifo_ring ring;
  CHECK(ring.start(d, 0, 0x50200020, dreq::pio0_rx(0), ring_addr + 4, 3).error() ==
        dma_error::bad_config);
  CHECK(ring.start(d, 0, 0x50200020, dreq::pio0_rx(0), ring_addr, 0).error() ==
        dma_error::bad_config);
  CHECK(ring.start(d, 0, 0x50200020, dreq::pio0_rx(0), ring_addr, 14).error() ==
        dma_error::bad_config);
  CHECK(ring.start(d, 0, 0x50200020, dreq::pio0_rx(0), ring_addr, 3, 8).error() ==
        dma_error::bad_config);
  CHECK(ring.start(d, 0, 0x50200020, dreq::pio0_rx(0), ring_addr, 3, 20).error() ==
        dma_error::bad_config);
  CHECK_EQ(m.s.writes(), 0u);
}
