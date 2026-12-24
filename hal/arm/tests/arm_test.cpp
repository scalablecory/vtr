// Host tests of hal/arm: the GICv2 distributor and CPU interface, the GICv2m frame and the
// PL011 UART against simulated register spaces written from IHI 0048B and DDI 0183. A
// write the hardware would refuse (a read-only register, an undeclared offset, the wrong
// width) is a recorded fault. The PL011 port and its byte stream run against
// vtr/arm/testing/pl011_model.hpp, two models wired to each other, with the shared stream
// contract.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include <vtr/arm/gicv2.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
using sim = regs::sim_space<64>;
// A GICv2 with 64 lines (TYPER.ITLinesNumber 1); IAR returns queued IDs, then spurious;
// SGIR records what was written.
struct gic_model {
  sim dist, cpu;
  std::uint32_t queue[4]{};
  unsigned head = 0, tail = 0;
  std::vector<std::uint32_t> eois, sgis;
  gic_model() {
    namespace g = arm::gic;
    dist.add<g::d::ctlr>(0);
    dist.add<g::d::typer>(1);
    for (std::uint32_t i = 0; i < 2; ++i) {
      dist.add(g::d::isenabler + 4 * i, 4, regs::access::w1s, 0);
      dist.add(g::d::icenabler + 4 * i, 4, regs::access::w1s, 0);
      dist.add(g::d::ispendr + 4 * i, 4, regs::access::w1s, 0);
      dist.add(g::d::icpendr + 4 * i, 4, regs::access::w1s, 0);
      dist.add(g::d::icactiver + 4 * i, 4, regs::access::w1s, 0);
    }
    for (std::uint32_t i = 0; i < 4; ++i)
      dist.add(g::d::cpendsgir + 4 * i, 4, regs::access::w1s, 0);
    for (std::uint32_t i = 0; i < 16; ++i) {
      dist.add(g::d::ipriorityr + 4 * i, 4, regs::access::rw, 0);
      dist.add(g::d::itargetsr + 4 * i, 4, i < 8 ? regs::access::ro : regs::access::rw, 0);
    }
    for (std::uint32_t i = 0; i < 4; ++i)
      dist.add(g::d::icfgr + 4 * i, 4, regs::access::rw, 0);
    dist.add<g::d::sgir>(
        0, nullptr,
        [](void* ctx, sim::slot&, std::uint64_t v) noexcept {
          static_cast<gic_model*>(ctx)->sgis.push_back(static_cast<std::uint32_t>(v));
        },
        this);
    cpu.add<g::c::ctlr>(0);
    cpu.add<g::c::pmr>(0);
    cpu.add<g::c::bpr>(3);
    cpu.add<g::c::iar>(
        g::spurious,
        [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<gic_model*>(ctx);
          return m.head == m.tail ? g::spurious : m.queue[m.head++ % 4];
        },
        nullptr, this);
    cpu.add<g::c::eoir>(
        0, nullptr,
        [](void* ctx, sim::slot&, std::uint64_t v) noexcept {
          static_cast<gic_model*>(ctx)->eois.push_back(static_cast<std::uint32_t>(v));
        },
        this);
  }
  void raise(std::uint32_t iar) { queue[tail++ % 4] = iar; }
};
} // namespace

TEST_CASE("arm gicv2: init masks and routes every SPI, then enables both halves") {
  gic_model g;
  arm::gic::gicv2 gic(g.dist.bus(), g.cpu.bus());
  gic.init();
  CHECK_EQ(g.dist.faults(), 0u);
  CHECK_EQ(g.cpu.faults(), 0u);
  CHECK_EQ(gic.lines(), 64u);
  CHECK_EQ(g.dist.peek(arm::gic::d::icenabler), 0xffffffffu);
  CHECK_EQ(g.dist.peek(arm::gic::d::icenabler + 4), 0xffffffffu);
  CHECK_EQ(g.dist.peek(arm::gic::d::icpendr + 4), 0xffffffffu);
  // P13B-12: nothing left active, no SGI left pending by an earlier stage.
  CHECK_EQ(g.dist.peek(arm::gic::d::icactiver), 0xffffffffu);
  CHECK_EQ(g.dist.peek(arm::gic::d::icactiver + 4), 0xffffffffu);
  for (std::uint32_t i = 0; i < 4; ++i)
    CHECK_EQ(g.dist.peek(arm::gic::d::cpendsgir + 4 * i), 0xffffffffu);
  CHECK_EQ(g.dist.peek(arm::gic::d::ipriorityr + 60), 0xa0a0a0a0u);
  CHECK_EQ(g.dist.peek(arm::gic::d::itargetsr + 32), 0x01010101u); // SPIs 32..35
  CHECK_EQ(g.dist.peek(arm::gic::d::itargetsr + 60), 0x01010101u);
  CHECK_EQ(g.dist.peek(arm::gic::d::ctlr::offset), 1u);
  CHECK_EQ(g.cpu.peek(arm::gic::c::pmr::offset), 0xf0u);
  CHECK_EQ(g.cpu.peek(arm::gic::c::bpr::offset), 0u);
  CHECK_EQ(g.cpu.peek(arm::gic::c::ctlr::offset), 1u);
}

TEST_CASE("arm gicv2: enable, edge configuration, pending, acknowledge and end") {
  gic_model g;
  arm::gic::gicv2 gic(g.dist.bus(), g.cpu.bus());
  gic.init();
  gic.enable(27); // the virtual timer's PPI
  gic.enable(40);
  CHECK_EQ(g.dist.peek(arm::gic::d::isenabler), 1u << 27);
  CHECK_EQ(g.dist.peek(arm::gic::d::isenabler + 4), 1u << 8);
  gic.set_edge(40, true);
  gic.set_edge(41, true);
  gic.set_edge(41, false);
  CHECK_EQ(g.dist.peek(arm::gic::d::icfgr + 8), 2u << 16); // SPI 40: bits 17:16 of ICFGR2
  gic.set_edge(27, true);                                  // not an SPI: ignored
  CHECK_EQ(g.dist.peek(arm::gic::d::icfgr + 4), 0u);
  gic.set_pending(33);
  CHECK_EQ(g.dist.peek(arm::gic::d::ispendr + 4), 2u);
  gic.disable(40);
  CHECK_EQ(g.dist.peek(arm::gic::d::icenabler + 4) & (1u << 8), 1u << 8);
  // IDs past the GIC's lines change nothing (and do not fault).
  gic.enable(64);
  gic.set_pending(1000);
  CHECK_EQ(g.dist.faults(), 0u);
  g.raise(40);
  const auto iar = gic.acknowledge();
  CHECK_EQ(iar & 0x3ff, 40u);
  gic.end(iar);
  CHECK_EQ(gic.acknowledge(), arm::gic::spurious);
  REQUIRE(g.eois.size() == 1);
  CHECK_EQ(g.eois[0], 40u);
}

// M3 review M3A-10: an SPI outside the core's share is ended and counted, not dropped
// silently; the timer and the core's own lines go to their handlers.
TEST_CASE("arm gicv2: take_pending sorts timer, own lines and foreign SPIs, and ends each") {
  gic_model g;
  arm::gic::gicv2 gic(g.dist.bus(), g.cpu.bus());
  gic.init();
  for (std::uint32_t id : {27u, 41u, 50u})
    g.raise(id);
  arm::gic::taken counts;
  int timers = 0;
  std::vector<std::uint32_t> lines;
  arm::gic::take_pending(
      gic, 27, 40, 4, counts, [&] { ++timers; }, [&](std::uint32_t l) { lines.push_back(l); });
  CHECK_EQ(timers, 1);
  REQUIRE(lines.size() == 1);
  CHECK_EQ(lines[0], 1u);
  CHECK_EQ(counts.timer, 1u);
  CHECK_EQ(counts.device, 1u);
  CHECK_EQ(counts.foreign, 1u);
  CHECK_EQ(counts.spurious, 0u);
  CHECK(g.eois == std::vector<std::uint32_t>({27u, 41u, 50u}));
  // An entry with nothing pending is spurious.
  arm::gic::take_pending(gic, 27, 40, 4, counts, [] {}, [](std::uint32_t) {});
  CHECK_EQ(counts.spurious, 1u);
}

// The others: an SGI (its IAR carries the sender's CPU in bits 12:10, and EOIR must get the
// whole value back) and a wired SPI are offered to on_other; what it claims counts as a
// device interrupt, what it refuses as foreign.
TEST_CASE("arm gicv2: take_pending offers SGIs and wired SPIs to on_other and ends the whole IAR") {
  gic_model g;
  arm::gic::gicv2 gic(g.dist.bus(), g.cpu.bus());
  gic.init();
  const std::uint32_t sgi_from_cpu2 = (2u << 10) | 0u;
  g.raise(sgi_from_cpu2);
  g.raise(33); // a wired SPI, claimed
  g.raise(34); // a wired SPI nobody bound
  arm::gic::taken counts;
  std::vector<std::uint32_t> offered;
  arm::gic::take_pending(
      gic, 27, 48, 8, counts, [] {}, [](std::uint32_t) {},
      [&](std::uint32_t id) {
        offered.push_back(id);
        return id != 34;
      });
  CHECK(offered == std::vector<std::uint32_t>({0u, 33u, 34u}));
  CHECK_EQ(counts.device, 2u);
  CHECK_EQ(counts.foreign, 1u);
  CHECK(g.eois == std::vector<std::uint32_t>({sgi_from_cpu2, 33u, 34u}));
}

TEST_CASE("arm gicv2: SGIs go to the cores in the target list, or to this core alone") {
  namespace gg = arm::gic;
  gic_model g;
  gg::gicv2 gic(g.dist.bus(), g.cpu.bus());
  gic.init();
  CHECK(gic.send_sgi(0, 0x4));   // CPU 2
  CHECK(gic.send_sgi(15, 0x81)); // CPUs 0 and 7
  CHECK(!gic.send_sgi(16, 0x1)); // no SGI 16
  CHECK(!gic.send_sgi(1, 0));    // nobody
  CHECK(gic.send_sgi_self(3));   // TargetListFilter 2
  CHECK(!gic.send_sgi_self(16));
  CHECK(g.sgis == std::vector<std::uint32_t>({0x40000u, 0x81000fu, 0x2000003u}));
  CHECK_EQ(g.dist.faults(), 0u);
}

TEST_CASE("arm gicv2: a wired specifier decodes to its SPI and trigger, or to nothing") {
  namespace gg = arm::gic;
  CHECK_EQ(gg::decode_spi(0, 121, 4).id, 153u); // raspi4b's PL011: SPI 121, level high
  CHECK(!gg::decode_spi(0, 121, 4).edge);
  CHECK_EQ(gg::decode_spi(0, 21, 1).id, 53u); // rising edge
  CHECK(gg::decode_spi(0, 21, 1).edge);
  CHECK_EQ(gg::decode_spi(1, 11, 4).id, 0u);  // a PPI: banked, not bound this way
  CHECK_EQ(gg::decode_spi(0, 21, 2).id, 0u);  // falling edge: the GIC cannot take it
  CHECK_EQ(gg::decode_spi(0, 21, 8).id, 0u);  // low level
  CHECK_EQ(gg::decode_spi(0, 988, 4).id, 0u); // past ID 1019
  CHECK_EQ(gg::decode_spi(0, 987, 4).id, 1019u);
  static_assert(gg::decode_spi(0, 0, 0x104).id == 32); // the CPU mask bits 15:8 are ignored
}

TEST_CASE("arm gicv2: a second core's interface, its CPU mask and per-SPI routing") {
  namespace g = arm::gic;
  // The SPI targets as the byte registers route() writes (the hardware takes both widths;
  // the model, one per offset), so init's word writes there are refused and counted.
  regs::sim_space<128> dist;
  sim cpu;
  dist.add<g::d::ctlr>(0);
  dist.add<g::d::typer>(1);
  for (std::uint32_t i = 0; i < 2; ++i) {
    dist.add(g::d::isenabler + 4 * i, 4, regs::access::w1s, 0);
    dist.add(g::d::icenabler + 4 * i, 4, regs::access::w1s, 0);
    dist.add(g::d::ispendr + 4 * i, 4, regs::access::w1s, 0);
    dist.add(g::d::icpendr + 4 * i, 4, regs::access::w1s, 0);
    dist.add(g::d::icactiver + 4 * i, 4, regs::access::w1s, 0);
  }
  for (std::uint32_t i = 0; i < 4; ++i)
    dist.add(g::d::cpendsgir + 4 * i, 4, regs::access::w1s, 0);
  for (std::uint32_t i = 0; i < 16; ++i)
    dist.add(g::d::ipriorityr + 4 * i, 4, regs::access::rw, 0);
  for (std::uint32_t i = 0; i < 8; ++i) // banked: this CPU's bit in each byte (CPU 2)
    dist.add(g::d::itargetsr + 4 * i, 4, regs::access::ro, 0x04040404u);
  for (std::uint32_t id = 32; id < 64; ++id)
    dist.add(g::d::itargetsr + id, 1, regs::access::rw, 0);
  for (std::uint32_t i = 0; i < 4; ++i)
    dist.add(g::d::icfgr + 4 * i, 4, regs::access::rw, 0);
  cpu.add<g::c::ctlr>(0);
  cpu.add<g::c::pmr>(0);
  cpu.add<g::c::bpr>(3);
  g::gicv2 gic(dist.bus(), cpu.bus());
  gic.init();
  const unsigned faults = dist.faults();
  CHECK_EQ(gic.this_cpu_mask(), 4u);
  gic.route(40, 4);
  gic.route(41, 2);
  gic.route(27, 4); // a PPI: its target is fixed, nothing written
  gic.route(64, 4); // past the lines
  CHECK_EQ(dist.faults(), faults);
  CHECK_EQ(dist.peek(g::d::itargetsr + 40), 4u);
  CHECK_EQ(dist.peek(g::d::itargetsr + 41), 2u);
  CHECK_EQ(dist.peek(g::d::itargetsr + 42), 0u);
  // init_cpu: this core's banked SGIs and PPIs off and not pending, their priorities, its
  // interface on; the distributor and the SPIs left alone.
  cpu.poke(g::c::ctlr::offset, 0);
  cpu.poke(g::c::pmr::offset, 0);
  dist.poke(g::d::icenabler + 4, 0);
  dist.poke(g::d::ipriorityr, 0);
  dist.poke(g::d::ipriorityr + 32, 0x11111111u);
  dist.poke(g::d::icactiver, 0);
  dist.poke(g::d::icactiver + 4, 0);
  for (std::uint32_t i = 0; i < 4; ++i)
    dist.poke(g::d::cpendsgir + 4 * i, 0);
  gic.init_cpu();
  CHECK_EQ(dist.peek(g::d::icenabler), 0xffffffffu);
  CHECK_EQ(dist.peek(g::d::icpendr), 0xffffffffu);
  // P13B-12: what an earlier stage left active, and its pending SGIs, cleared (banked).
  CHECK_EQ(dist.peek(g::d::icactiver), 0xffffffffu);
  CHECK_EQ(dist.peek(g::d::icactiver + 4), 0u); // SPIs: the distributor's, init's
  for (std::uint32_t i = 0; i < 4; ++i)
    CHECK_EQ(dist.peek(g::d::cpendsgir + 4 * i), 0xffffffffu);
  CHECK_EQ(dist.peek(g::d::icenabler + 4), 0u);
  CHECK_EQ(dist.peek(g::d::ipriorityr), 0xa0a0a0a0u);
  CHECK_EQ(dist.peek(g::d::ipriorityr + 28), 0xa0a0a0a0u);
  CHECK_EQ(dist.peek(g::d::ipriorityr + 32), 0x11111111u);
  CHECK_EQ(cpu.peek(g::c::pmr::offset), 0xf0u);
  CHECK_EQ(cpu.peek(g::c::ctlr::offset), 1u);
  CHECK_EQ(dist.faults(), faults);
  // A driver object of its own on a started core (init never ran on it) still knows the
  // controller's lines, so enable and route reach the SPIs.
  g::gicv2 other(dist.bus(), cpu.bus());
  other.init_cpu();
  CHECK_EQ(other.lines(), 64u);
  other.route(42, 4);
  CHECK_EQ(dist.peek(g::d::itargetsr + 42), 4u);
}

TEST_CASE("arm gicv2m: the frame's SPI range, and frames outside the SPIs refused") {
  sim f;
  f.add<arm::gic::v2m::typer>((80u << 16) | 64u);
  const auto m = arm::gic::msi_frame::probe(f.bus());
  CHECK_EQ(m.base, 80u);
  CHECK_EQ(m.count, 64u);
  for (const std::uint32_t bad : {(16u << 16) | 8u, (1000u << 16) | 64u, (80u << 16) | 0u}) {
    sim b;
    b.add<arm::gic::v2m::typer>(bad);
    CHECK_EQ(arm::gic::msi_frame::probe(b.bus()).count, 0u);
  }
}

TEST_CASE("arm pl011: init unmasks nothing and turns the transmitter on; a stuck FIFO drops") {
  struct model {
    sim s;
    std::string out;
    unsigned full_reads = 0; // FR reads that report the FIFO full
  } u;
  namespace p = arm::pl011;
  u.s.add<p::dr>(
      0, nullptr,
      [](void* ctx, sim::slot&, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->out.push_back(static_cast<char>(v));
      },
      &u);
  u.s.add<p::fr>(
      0,
      [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
        auto& m = *static_cast<model*>(ctx);
        if (m.full_reads == 0)
          return 0;
        --m.full_reads;
        return 1u << 5;
      },
      nullptr, &u);
  u.s.add<p::cr>(0x300); // RXE and TXE: the firmware left the UART disabled
  u.s.add<p::imsc>(0x50);
  p::uart uart(u.s.bus());
  uart.init();
  CHECK_EQ(u.s.peek(0x030), 0x301u);
  CHECK_EQ(u.s.peek(0x038), 0u);
  u.full_reads = 3;
  CHECK(uart.put('h'));
  CHECK(uart.put('i'));
  CHECK(u.out == "hi");
  u.full_reads = 1'000'000; // never drains
  CHECK(!uart.put('!'));
  CHECK_EQ(uart.dropped(), 1u);
  CHECK(u.out == "hi");
  CHECK_EQ(u.s.faults(), 0u);
}

TEST_CASE("arm pl011: put_some fills the transmit FIFO, takes nothing while it is full") {
  arm::testing::pl011_model m;
  m.step_on_fr = false; // the transmit FIFO keeps what it is given
  arm::pl011::uart uart(m.bus());
  uart.init();
  const std::string text(40, 'x');
  CHECK_EQ(uart.put_some(text.data(), text.size()), std::size_t{arm::testing::pl011_model::depth});
  CHECK_EQ(uart.put_some(text.data(), text.size()), 0u); // full: nothing waits
  m.step();                                              // one character leaves
  CHECK_EQ(uart.put_some(text.data(), text.size()), 1u);
  CHECK_EQ(uart.put_some(text.data(), 0), 0u);
  CHECK_EQ(m.tx.size(), std::size_t{arm::testing::pl011_model::depth});
  CHECK_EQ(m.misuse, 0u); // no write to DR with the FIFO full
}

TEST_CASE("arm pl011: the baud divisor, rounded to 1/64, and rates it cannot give") {
  namespace p = arm::pl011;
  // 48 MHz (raspi4b's UART clock), 115200: 26.042 -> 26 + 3/64.
  const auto d = p::baud_divisor(48'000'000, 115200);
  REQUIRE(d.has_value());
  CHECK_EQ(d->integer, 26u);
  CHECK_EQ(d->fraction, 3u);
  // 3 MHz (raspi3b's), 115200: 1.628 -> 1 + 40/64, 0.16% fast.
  const auto s = p::baud_divisor(3'000'000, 115200);
  REQUIRE(s.has_value());
  CHECK_EQ(s->integer, 1u);
  CHECK_EQ(s->fraction, 40u);
  // DDI 0183's example: 4 MHz, 230400 -> 1.085 -> 1 + 5/64.
  CHECK_EQ(p::baud_divisor(4'000'000, 230400)->fraction, 5u);
  CHECK(!p::baud_divisor(1'000'000, 115200).has_value()); // divisor under 1
  CHECK(!p::baud_divisor(48'000'000, 0).has_value());
  CHECK(!p::baud_divisor(0, 115200).has_value());
  CHECK(!p::baud_divisor(200'000'000'000ull, 9).has_value()); // past 65535
  CHECK_EQ(p::baud_divisor(16 * 65535, 1)->integer, 65535u);
  // 1.8 MHz at 115200 is 0.977: under one, refused; 2.4 MHz is 1.302 -> 1 + 19/64, 0.2%.
  CHECK(!p::baud_divisor(1'800'000, 115200).has_value());
  CHECK_EQ(p::baud_divisor(2'400'000, 115200)->fraction, 19u);
}

TEST_CASE(
    "arm pl011: open programs the line disabled, then enables it with the receive interrupts") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  m.s.poke(0x030, 0x301); // the console left it running
  p::uart u(m.bus());
  CHECK(!u.open(1'000'000, 115200)); // impossible: nothing changes
  CHECK_EQ(m.reg(0x030), 0x301u);
  REQUIRE(u.open(48'000'000, 115200));
  CHECK_EQ(m.reg(0x024), 26u);
  CHECK_EQ(m.reg(0x028), 3u);
  CHECK_EQ(m.reg(0x02c), 0x70u); // FIFOs on, eight bits
  CHECK_EQ(m.reg(0x034), 0x10u); // receive at half full, transmit at an eighth
  CHECK_EQ(m.reg(0x030), 0x301u);
  CHECK_EQ(m.reg(0x038), p::int_receive);
  CHECK_EQ(m.misuse, 0u);           // nothing reprogrammed while enabled
  REQUIRE(u.open(0, 115200, true)); // the firmware's rate kept, loopback
  CHECK_EQ(m.reg(0x024), 26u);
  CHECK_EQ(m.reg(0x030), 0x381u);
  u.close();
  CHECK_EQ(m.reg(0x030), 0x301u); // loopback off, the console's transmitter on
  CHECK_EQ(m.reg(0x038), 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

namespace {
struct byte_sink {
  std::string got;
  unsigned breaks = 0;
  std::size_t limit = 1000;
  bool room() const { return got.size() < limit; }
  void put(std::uint8_t b) { got.push_back(static_cast<char>(b)); }
  void mark_break() {
    ++breaks;
    got.push_back('|');
  }
};
struct byte_source {
  std::string left;
  bool wait = false;
  bool get(std::uint8_t& b) {
    if (left.empty())
      return false;
    b = static_cast<std::uint8_t>(left.front());
    left.erase(0, 1);
    return true;
  }
  bool waiting() const { return wait; }
};
} // namespace

TEST_CASE("arm pl011: service sorts received characters, breaks, errors and overruns") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  m.step_on_fr = false; // the transmit FIFO keeps what it is given
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  for (std::uint16_t v :
       {std::uint16_t{'a'}, std::uint16_t('x' | p::dr_fe), std::uint16_t('y' | p::dr_pe),
        std::uint16_t{p::dr_be}, std::uint16_t('c' | p::dr_oe), std::uint16_t{'d'}})
    m.receive(v);
  m.latched |= p::int_oe; // the loss that c's flag tells of
  byte_sink in;
  byte_source out{"hello"};
  const auto e = u.service(in, out);
  CHECK(in.got == "a|cd"); // the break in its place, the bad characters gone
  CHECK_EQ(e.received, 3u);
  CHECK_EQ(e.breaks, 1u);
  CHECK_EQ(e.errors, 2u);
  CHECK_EQ(e.overruns, 1u);
  CHECK_EQ(e.sent, 5u);
  CHECK_EQ(m.tx.size(), 5u);
  CHECK_EQ(m.latched & p::int_be, 0u); // cleared through ICR
  // Nothing more to send: the transmit interrupt masked; the receive ones stay.
  CHECK_EQ(m.reg(0x038), p::int_receive);
  // A transmission starts by writing the FIFO, not by unmasking the interrupt (which an
  // untouched empty FIFO never raises); with more than the FIFO takes, the transmit
  // interrupt stays on until the rest is out.
  out.left = std::string(40, 'm');
  CHECK_EQ(u.send(out), 27u); // the 32-entry FIFO held 5 already
  CHECK_EQ(m.reg(0x038), p::int_receive | p::int_tx);
  m.tx.clear(); // the line took them
  CHECK_EQ(u.service(in, out).sent, 13u);
  CHECK_EQ(m.reg(0x038), p::int_receive);
  // A caller waiting for the transmitter to drain keeps the interrupt with nothing to send.
  out.wait = true;
  (void)u.send(out);
  CHECK_EQ(m.reg(0x038), p::int_receive | p::int_tx);
  out.wait = false;
  (void)u.send(out);
  CHECK_EQ(m.reg(0x038), p::int_receive);
  // A latched overrun (the FIFO lost a character) is counted once and cleared.
  m.latched |= p::int_oe;
  CHECK_EQ(u.service(in, out).overruns, 1u);
  CHECK_EQ(m.latched, 0u);
  CHECK_EQ(m.misuse, 0u);
}

TEST_CASE("arm pl011: one overrun counts once, though a later character's flag tells of it too") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  for (unsigned i = 0; i <= m.depth; ++i) // the last one finds the FIFO full
    m.receive('a');
  byte_sink in;
  byte_source out;
  unsigned overruns = u.service(in, out).overruns;
  CHECK_EQ(overruns, 1u);
  m.receive('b');
  REQUIRE(m.rx.front() == ('b' | p::dr_oe));
  overruns += u.service(in, out).overruns;
  CHECK_EQ(overruns, 1u);
  CHECK(in.got.back() == 'b'); // the flag says nothing against this character
  CHECK_EQ(in.got.size(), std::size_t{m.depth} + 1);
}

TEST_CASE("arm pl011: without room the receive interrupts are masked until room_again") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  for (char c : std::string_view("abcdef"))
    m.receive(static_cast<std::uint8_t>(c));
  byte_sink in;
  in.limit = 4;
  byte_source out;
  (void)u.service(in, out);
  CHECK(in.got == "abcd");
  CHECK_EQ(m.rx.size(), 2u); // waiting in the FIFO, not read and lost
  CHECK_EQ(m.reg(0x038), 0u);
  in.limit = 100;
  u.room_again();
  CHECK_EQ(m.reg(0x038), p::int_receive);
  (void)u.service(in, out);
  CHECK(in.got == "abcdef");
  CHECK_EQ(m.misuse, 0u);
}

// QEMU's receive interrupt is an edge (a character into an empty FIFO): one arriving
// after the drain's last look must not have its interrupt cleared by the service that
// drained (found by kernel_uart_bulk_virt_qemu: reception stopped after a few bytes).
TEST_CASE("arm pl011: a character arriving after the drain keeps its receive interrupt") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  m.edge_rx = true;
  m.step_on_fr = false;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  m.receive('a');
  m.arrive_on_empty.push_back('b');
  byte_sink in;
  in.limit = 100;
  byte_source out;
  (void)u.service(in, out);
  CHECK(in.got == "a");
  REQUIRE(m.rx.size() == 1u);
  CHECK((m.raw_status() & m.reg(0x038) & p::int_receive) != 0); // MIS: the next one comes
  (void)u.service(in, out);
  CHECK(in.got == "ab");
  CHECK_EQ(m.misuse, 0u);
}

// P13B-1: a mask of 0 (a full ring, nothing to send) is a state of the open port; a send
// longer than the FIFO after it still unmasks the transmit interrupt for the rest.
TEST_CASE("arm pl011: a full receive ring does not keep the transmit interrupt masked") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  m.step_on_fr = false;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  for (int i = 0; i < 8; ++i)
    m.receive('r');
  byte_sink in;
  in.limit = 4;
  byte_source out;
  (void)u.service(in, out);
  CHECK_EQ(m.reg(0x038), 0u); // receive masked, nothing to send
  out.left = std::string(40, 'm');
  CHECK_EQ(u.send(out), 32u);
  CHECK_EQ(m.reg(0x038), p::int_tx); // the 8 left go out by interrupt
  m.tx.clear();
  CHECK_EQ(u.service(in, out).sent, 8u);
  CHECK_EQ(m.reg(0x038), 0u);
  in.limit = 100;
  u.room_again();
  CHECK_EQ(m.reg(0x038), p::int_receive);
  // Closed, nothing unmasks.
  u.close();
  out.left = std::string(40, 'm');
  m.tx.clear();
  (void)u.send(out);
  u.room_again();
  CHECK_EQ(m.reg(0x038), 0u);
}

TEST_CASE("arm pl011: a receiver that never empties holds service for max_service_bytes at most") {
  namespace p = arm::pl011;
  arm::testing::pl011_model m;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200));
  for (int i = 0; i < 1000; ++i) // more than any FIFO: a receiver gone wrong
    m.rx.push_back('r');
  byte_sink in;
  in.limit = 1'000'000;
  byte_source out;
  const auto e = u.service(in, out);
  CHECK_EQ(e.received, p::max_service_bytes);
  CHECK_EQ(m.rx.size(), 1000u - p::max_service_bytes);
  CHECK(e.rx_left); // the caller polls again: no interrupt need come for the rest
}

namespace {
namespace p = arm::pl011;
struct fake_clock {
  std::int64_t* ns;
  time::instant now() const noexcept { return {*ns += 1000}; }
};
using port_t = p::port<arm::testing::pl011_model::space::bus_type, fake_clock>;

// Two ports on two models wired to each other: the stream contract's two ends. With
// `irq_only`, a port is polled only as a composition with a real interrupt line would
// poll it: when its UART's masked interrupt status is non-zero, or after a kick.
struct uart_pair {
  using stream_type = port_t::stream;
  arm::testing::pl011_model ma, mb;
  std::int64_t ns = 0;
  port_t a{ma.bus(), fake_clock{&ns}}, b{mb.bus(), fake_clock{&ns}};
  fixed_buffer_pool<2048, 64> pool;
  unsigned kicks = 0;
  bool kicked = false, irq_only = false;
  explicit uart_pair(bool interrupts_only = false, bool edge_rx = false)
      : irq_only(interrupts_only) {
    ma.peer = &mb;
    mb.peer = &ma;
    ma.edge_rx = mb.edge_rx = edge_rx;
    (void)a.open(48'000'000, 115200);
    (void)b.open(48'000'000, 115200);
    const auto kick = [](void* c) noexcept {
      auto& f = *static_cast<uart_pair*>(c);
      ++f.kicks;
      f.kicked = true;
    };
    a.set_kick(kick, this);
    b.set_kick(kick, this);
  }
  task<std::pair<stream_type, stream_type>> connect() {
    co_return std::pair{a.connect(), b.connect()};
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  static bool fires(const arm::testing::pl011_model& m) {
    return (m.raw_status() & m.reg(0x038)) != 0;
  }
  void step() {
    ma.step();
    mb.step();
    const bool k = std::exchange(kicked, false);
    if (!irq_only || k || fires(ma))
      a.poll();
    if (!irq_only || k || fires(mb))
      b.poll();
  }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < 4'000'000 && !hook.done; ++i)
      step();
    return hook.done;
  }
};

void print(const io::testing::report& r) {
  if (!r.ok())
    std::printf("  %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
}
} // namespace

static_assert(io::converted_stream<port_t::stream>);

TEST_CASE("arm pl011 stream: the byte stream contract, BREAK as end of stream") {
  for (const char* name : io::testing::stream_case_names) {
    auto f = std::make_unique<uart_pair>();
    const auto r = io::testing::run_stream_case(*f, name);
    print(r);
    CHECK(r.ok());
    CHECK_EQ(f->ma.misuse + f->mb.misuse, 0u);
    CHECK_EQ(f->a.counters().errors + f->b.counters().errors, 0u);
  }
}

// The same contract with the ports polled only when their interrupts fire (or a kick
// asks): every interrupt mask the port sets is exercised.
TEST_CASE("arm pl011 stream: the byte stream contract, polled by interrupts only") {
  for (const bool edge : {false, true}) // the level interrupts of DDI 0183, then QEMU's
    for (const char* name : io::testing::stream_case_names) {
      auto f = std::make_unique<uart_pair>(true, edge);
      const auto r = io::testing::run_stream_case(*f, name);
      print(r);
      CHECK(r.ok());
      CHECK_EQ(f->ma.misuse + f->mb.misuse, 0u);
    }
}

namespace {
// The helpers record a thrown failure (decision 0096) as its code, with an empty lease:
// the stream released it while throwing.
task<void> read_one(port_t::stream& s, uart_pair& f, io::cancel_token t,
                    io::completion<std::size_t>& out) {
  try {
    out = co_await s.read(f.buffer(), t);
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
  }
}
task<void> write_text(port_t::stream& s, uart_pair& f, std::string_view text,
                      io::completion<std::size_t>& out) {
  auto l = f.buffer();
  std::memcpy(l.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  try {
    out = co_await io::write_all(s, std::move(l));
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
  }
}
// shutdown_write() on `s`: the code it threw, or none.
io::error shutdown_code(port_t::stream& s) {
  try {
    s.shutdown_write();
  } catch (const vtr::failure& e) {
    return e.code();
  }
  return {};
}
} // namespace

TEST_CASE("arm pl011 stream: a canceled read kicks the poller and completes canceled from poll") {
  uart_pair f;
  auto a = f.a.connect();
  io::cancel_source src;
  io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(read_one(a, f, src.token(), c), &hook);
  f.step();
  CHECK(!hook.done); // nothing to read: suspended
  const unsigned before = f.kicks;
  src.request_cancel();
  CHECK_EQ(f.kicks, before + 1);
  CHECK(!hook.done); // not resumed inside request_cancel
  f.step();
  REQUIRE(hook.done);
  CHECK(!c.status.has_value());
  CHECK(c.status.error() == io::error::canceled);
  CHECK(!c.buffer.empty());
}

namespace {
task<void> read_into(port_t::stream& s, lease l, io::completion<std::size_t>& out) {
  try {
    out = co_await s.read(std::move(l));
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
  }
}
} // namespace

TEST_CASE("arm pl011 stream: a second read while one waits fails; a full lease is refused") {
  uart_pair f;
  auto a = f.a.connect();
  // A lease with no spare room cannot take a byte: invalid_argument, not a false EOF.
  auto full = f.buffer();
  (void)full.append(full.tailroom());
  io::completion<std::size_t> c0{};
  start_detached(read_into(a, std::move(full), c0));
  REQUIRE(!c0.status.has_value());
  CHECK(c0.status.error() == io::error::invalid_argument);
  io::completion<std::size_t> c1{}, c2{};
  struct hook_t : detached_hook {
    bool done = false;
  } h1, h2;
  hook_t* hooks[] = {&h1, &h2};
  for (auto* h : hooks)
    h->on_done = [](detached_hook* d) noexcept { static_cast<hook_t*>(d)->done = true; };
  start_detached(read_one(a, f, {}, c1), &h1);
  start_detached(read_one(a, f, {}, c2), &h2);
  CHECK(!h1.done);
  REQUIRE(h2.done);
  CHECK(c2.status.error() == io::error::no_buffer_space);
  a.close(); // the first read completes closed at the next poll
  f.step();
  REQUIRE(h1.done);
  CHECK(c1.status.error() == io::error::closed);
}

TEST_CASE("arm pl011 stream: shutdown waits for the transmitter, never cutting bytes off") {
  uart_pair f;
  auto a = f.a.connect();
  auto b = f.b.connect();
  // b is not read: its ring (512) and FIFO (32) fill, then a's FIFO holds the last 16
  // with a's ring empty: the BREAK would have to go behind them.
  std::string text(560, 'z');
  for (std::size_t i = 0; i < text.size(); ++i)
    text[i] = static_cast<char>('a' + i % 26);
  io::completion<std::size_t> w{};
  start_detached(write_text(a, f, text, w));
  for (int i = 0; i < 5000; ++i)
    f.step();
  CHECK(shutdown_code(a) == io::error{});
  for (int i = 0; i < 100; ++i)
    f.step();
  CHECK(f.a.counters().drain_waits > 0); // b's side is full: the BREAK waits
  CHECK_EQ(f.ma.breaks_sent, 0u);
  // b reads everything: then the BREAK, after the last byte.
  std::string got;
  for (int round = 0; round < 50; ++round) {
    io::completion<std::size_t> r{};
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(read_one(b, f, {}, r), &hook);
    for (int i = 0; i < 20000 && !hook.done; ++i)
      f.step();
    REQUIRE(hook.done);
    REQUIRE(r.status.has_value());
    if (*r.status == 0)
      break;
    got.append(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
  }
  CHECK_EQ(got.size(), 560u);
  CHECK(got == text);
  CHECK_EQ(f.ma.breaks_sent, 1u);
  CHECK_EQ(f.ma.misuse + f.mb.misuse, 0u);
}

TEST_CASE(
    "arm pl011 stream: bytes after the BREAK are dropped and counted; a new stream starts clean") {
  uart_pair f;
  auto b = f.b.connect();
  for (char c : std::string_view("ok"))
    f.mb.receive(static_cast<std::uint8_t>(c));
  f.mb.receive(p::dr_be);
  f.mb.receive('!');
  f.step();
  io::completion<std::size_t> r1{}, r2{};
  start_detached(read_one(b, f, {}, r1));
  REQUIRE(r1.status.has_value());
  CHECK_EQ(*r1.status, 2u);
  start_detached(read_one(b, f, {}, r2));
  REQUIRE(r2.status.has_value());
  CHECK_EQ(*r2.status, 0u); // end of file, and again
  CHECK_EQ(f.b.counters().after_eof, 1u);
  CHECK_EQ(f.b.counters().breaks, 1u);
  b.close();
  auto again = f.b.connect();
  f.mb.receive('n');
  f.step();
  io::completion<std::size_t> r3{};
  start_detached(read_one(again, f, {}, r3));
  REQUIRE(r3.status.has_value());
  CHECK_EQ(*r3.status, 1u);
}

TEST_CASE("arm pl011 stream: a stopped port fails what waits, and a closed handle fails at once") {
  uart_pair f;
  auto a = f.a.connect();
  io::completion<std::size_t> r{};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(read_one(a, f, {}, r), &hook);
  f.step();
  CHECK(!hook.done);
  f.a.stop();
  f.step();
  REQUIRE(hook.done);
  CHECK(r.status.error() == io::error::closed);
  CHECK_EQ(f.ma.reg(0x038), 0u);
  port_t::stream moved = std::move(a);
  io::completion<std::size_t> w{};
  start_detached(write_text(a, f, "x", w)); // the moved-from handle
  CHECK(w.status.error() == io::error::closed);
  CHECK(shutdown_code(moved) == io::error::closed); // the port is stopped: state_conflict
}

namespace {
struct done_hook : detached_hook {
  bool done = false;
  done_hook() {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};
} // namespace

// P13B-1 at the stream: the peer sends more than the receive ring takes while nobody
// reads, then the application writes a reply longer than the FIFO and only then reads.
// Polled by interrupts only, the reply must still go out, and every byte come in (the
// receive interrupts back on once the reader makes room).
TEST_CASE("arm pl011 stream: a reply after a full receive ring is sent, and the ring refills") {
  // With QEMU's receive interrupt, the characters left in the FIFO raise nothing when the
  // ring empties: the read that makes room has to bring a poll.
  for (const bool edge : {false, true}) {
    uart_pair f(true, edge);
    auto a = f.a.connect();
    auto b = f.b.connect();
    const std::string burst(600, 'p');
    io::completion<std::size_t> pw{};
    start_detached(write_text(b, f, burst, pw));
    for (int i = 0; i < 4000; ++i)
      f.step();
    CHECK_EQ(f.a.counters().received, 512u); // the ring is full; the rest waits
    CHECK_EQ(f.ma.reg(0x038), 0u);
    std::string reply(100, 'w');
    for (std::size_t i = 0; i < reply.size(); ++i)
      reply[i] = static_cast<char>('a' + i % 26);
    io::completion<std::size_t> w{};
    done_hook wh;
    start_detached(write_text(a, f, reply, w), &wh);
    // b reads the reply.
    std::string got_b;
    while (got_b.size() < reply.size()) {
      io::completion<std::size_t> r{};
      done_hook h;
      start_detached(read_one(b, f, {}, r), &h);
      for (int i = 0; i < 20000 && !h.done; ++i)
        f.step();
      REQUIRE(h.done);
      REQUIRE(r.status.has_value());
      got_b.append(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
    }
    CHECK(wh.done);
    CHECK(got_b == reply);
    // a reads the whole burst: the receive interrupts come back as the ring empties.
    std::size_t got_a = 0;
    while (got_a < burst.size()) {
      io::completion<std::size_t> r{};
      done_hook h;
      start_detached(read_one(a, f, {}, r), &h);
      for (int i = 0; i < 20000 && !h.done; ++i)
        f.step();
      REQUIRE(h.done);
      REQUIRE(r.status.has_value());
      REQUIRE(*r.status > 0);
      got_a += *r.status;
    }
    CHECK_EQ(got_a, burst.size());
    CHECK_EQ(f.ma.misuse + f.mb.misuse, 0u);
  }
}

// Characters in the FIFO before the port opened (the host typing early): QEMU raised RX
// for the first and open's ICR cleared it, so connect must bring a poll.
TEST_CASE("arm pl011 stream: characters waiting at open are read without a new interrupt") {
  uart_pair f(true, true);
  f.a.stop();
  for (char c : std::string_view("early"))
    f.ma.receive(static_cast<std::uint8_t>(c));
  REQUIRE(f.a.open(48'000'000, 115200));
  auto a = f.a.connect();
  io::completion<std::size_t> r{};
  done_hook h;
  start_detached(read_one(a, f, {}, r), &h);
  for (int i = 0; i < 1000 && !h.done; ++i)
    f.step();
  REQUIRE(h.done);
  REQUIRE(r.status.has_value());
  CHECK(std::string_view(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size()) ==
        "early");
}

// QEMU with its FIFOs off (as after a reset) holds one character and keeps the rest until
// DR is read; switching the FIFOs on empties them without that. The one it held is lost.
TEST_CASE("arm pl011 stream: characters typed before the FIFOs were on do not stop the port") {
  arm::testing::pl011_model m;
  m.edge_rx = true;
  std::int64_t ns = 0;
  port_t port{m.bus(), fake_clock{&ns}};
  m.type("early");
  REQUIRE(m.host_stopped);
  REQUIRE(port.open(48'000'000, 115200));
  auto s = port.connect();
  port.poll(); // for connect's kick
  m.type(" late");
  port.poll();
  fixed_buffer_pool<64, 1> pool;
  auto read = s.read(pool.try_acquire());
  REQUIRE(read.await_ready());
  const auto got = read.await_resume();
  CHECK(std::string_view(reinterpret_cast<const char*>(got.buffer.bytes().data()),
                         got.buffer.size()) == "arly late");
  CHECK_EQ(m.misuse, 0u);
}

TEST_CASE(
    "arm pl011 stream: connect over an open stream gives an open one; the old one is closed") {
  uart_pair f;
  auto a = f.a.connect();
  auto far = f.b.connect();
  a = f.a.connect(); // the same handle again
  io::completion<std::size_t> w{}, r{};
  start_detached(write_text(a, f, "on", w));
  REQUIRE(w.status.has_value());
  for (int i = 0; i < 50; ++i)
    f.step();
  start_detached(read_one(far, f, {}, r));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 2u);
  CHECK_EQ(f.ma.breaks_sent, 0u); // the old handle ended nothing

  auto newer = std::move(a); // the port follows a handle that moves
  {
    auto newest = f.a.connect();
    io::completion<std::size_t> w2{}, w3{};
    start_detached(write_text(newer, f, "x", w2));
    CHECK(w2.status.error() == io::error::closed);
    newer.close(); // closes nothing: the port is newest's
    start_detached(write_text(newest, f, "y", w3));
    CHECK(w3.status.has_value());
  }
  for (int i = 0; i < 400; ++i)
    f.step();
  CHECK_EQ(f.ma.breaks_sent, 1u); // newest's end
  auto last = f.a.connect();      // the port does not look for newest, which is gone
  io::completion<std::size_t> w4{};
  start_detached(write_text(last, f, "z", w4));
  CHECK(w4.status.has_value());
}

TEST_CASE("arm pl011: characters in a FIFO that was on before open are kept") {
  arm::testing::pl011_model m;
  p::uart u(m.bus());
  REQUIRE(u.open(48'000'000, 115200)); // the firmware's, for one
  m.receive('k');
  REQUIRE(u.open(48'000'000, 115200));
  byte_sink in;
  byte_source out;
  (void)u.service(in, out);
  CHECK(in.got == "k");
  CHECK_EQ(m.misuse, 0u);
}

// What waits on a stream belongs to that stream: it must not take the next one's bytes.
TEST_CASE("arm pl011 stream: a new stream ends what waits on the old one, open or closed") {
  for (const bool close_first : {false, true}) {
    uart_pair f;
    auto old = f.a.connect();
    io::completion<std::size_t> r{}, w{};
    done_hook rh, wh;
    start_detached(read_one(old, f, {}, r), &rh);
    f.ma.step_on_fr = false; // the line stands still, and the rings are full: the write waits
    start_detached(write_text(old, f, std::string(700, 'w'), w), &wh);
    REQUIRE(!rh.done && !wh.done);
    if (close_first)
      old.close();
    auto next = f.a.connect();
    f.ma.receive('n');
    f.a.poll();
    REQUIRE(rh.done && wh.done);
    CHECK(r.status.error() == io::error::closed);
    CHECK(w.status.error() == io::error::closed);
    io::completion<std::size_t> r2{};
    start_detached(read_one(next, f, {}, r2));
    REQUIRE(r2.status.has_value());
    CHECK_EQ(*r2.status, 1u);
  }
}

// P13B-14: the BREAK is taken in steps at polls; nothing spins on the clock.
TEST_CASE("arm pl011 stream: shutdown and close never wait on the clock") {
  uart_pair f(true);
  auto a = f.a.connect();
  auto b = f.b.connect();
  io::completion<std::size_t> w{};
  start_detached(write_text(a, f, "bye", w));
  for (int i = 0; i < 200; ++i)
    f.step();
  const std::int64_t before = f.ns;
  CHECK(shutdown_code(a) == io::error{});
  CHECK(f.ns - before < 10'000); // a few clock reads, not two character times (173 us)
  CHECK(f.kicked);               // the next step comes from the poller
  for (int i = 0; i < 400; ++i) {
    const std::int64_t t = f.ns;
    f.step();
    CHECK(f.ns - t < 10'000);
  }
  CHECK_EQ(f.ma.breaks_sent, 1u);
  io::completion<std::size_t> r1{}, r2{};
  start_detached(read_one(b, f, {}, r1));
  REQUIRE(r1.status.has_value());
  CHECK_EQ(*r1.status, 3u);
  start_detached(read_one(b, f, {}, r2));
  REQUIRE(r2.status.has_value());
  CHECK_EQ(*r2.status, 0u);           // the BREAK: end of file
  CHECK_EQ(f.ma.reg(0x02c) & 1u, 0u); // released
  // A close with the BREAK still held (stop right after) releases the line.
  auto again = f.a.connect();
  again.close();
  f.step();
  f.a.stop();
  CHECK_EQ(f.ma.reg(0x02c) & 1u, 0u);
}
