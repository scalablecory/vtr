// The PIO encoder, the block driver and the HAT's three programs, executed by the PIO
// model (testing/pio_model.hpp).
#include <cstdint>
#include <vector>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/testing/pio_model.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;
using namespace vtr::rp2350::pio;

TEST_CASE("pio: each error of a block and of a program has a text") {
  CHECK_EQ(vtr::testing::error_text_fault(pio_error::bad_program, pio_error::running), "");
  CHECK_EQ(vtr::testing::error_text_fault(asm_error::none, asm_error::wrap), "");
}
using testing::pio_model;
using bus = pio_model::sp::bus_type;

// CHECK_EQ's report of both values, then stop the case (the arguments have no effects).
#define REQUIRE_EQ(a, b)                                                                           \
  do {                                                                                             \
    CHECK_EQ(a, b);                                                                                \
    REQUIRE((a) == (b));                                                                           \
  } while (0)

namespace {
constexpr std::uint16_t one(assembler a) { return a.finish().code[0]; }
} // namespace

// --- encoder: Table 1014's fields, checked against hand-encoded words and the datasheet's
// pioasm output (11.5.2: 0xe081, 0xe101, 0xe100) -------------------------------------------

static_assert(one(assembler{}.set(set_dst::pindirs, 1)) == 0xe081);
static_assert(one(assembler{}.set(set_dst::pins, 1, {1})) == 0xe101);
static_assert(one(assembler{}.set(set_dst::pins, 0, {1})) == 0xe100);

TEST_CASE("rp2350 pio asm: each instruction's fields land where Table 1014 puts them") {
  CHECK_EQ(one(assembler{}.nop()), 0xa042u); // mov y, y
  CHECK_EQ(one(assembler{}.mov(mov_dst::x, mov_op::invert, mov_src::null)), 0xa02bu);
  CHECK_EQ(one(assembler{}.mov(mov_dst::osr, mov_op::reverse, mov_src::isr)), 0xa0f6u);
  CHECK_EQ(one(assembler{}.mov(mov_dst::pc, mov_src::status)), 0xa0a5u);
  CHECK_EQ(one(assembler{}.pull()), 0x80a0u);
  CHECK_EQ(one(assembler{}.pull(false, false)), 0x8080u);
  CHECK_EQ(one(assembler{}.pull(true, true)), 0x80e0u);
  CHECK_EQ(one(assembler{}.push()), 0x8020u);
  CHECK_EQ(one(assembler{}.push(false, false)), 0x8000u);
  CHECK_EQ(one(assembler{}.push(true, true)), 0x8060u);
  CHECK_EQ(one(assembler{}.out(out_dst::pins, 1)), 0x6001u);
  CHECK_EQ(one(assembler{}.out(out_dst::exec, 16)), 0x60f0u);
  CHECK_EQ(one(assembler{}.in(in_src::x, 32)), 0x4020u);
  CHECK_EQ(one(assembler{}.in(in_src::pins, 5, {31})), 0x5f05u);
  CHECK_EQ(one(assembler{}.wait(true, wait_src::gpio, 20)), 0x2094u);
  CHECK_EQ(one(assembler{}.wait(false, wait_src::pin, 3)), 0x2023u);
  CHECK_EQ(one(assembler{}.wait(true, wait_src::irq, 2, {}, irq_mode::rel)), 0x20d2u);
  CHECK_EQ(one(assembler{}.wait(true, wait_src::jmppin, 3)), 0x20e3u);
  CHECK_EQ(one(assembler{}.irq(false, true, 0, irq_mode::rel)), 0xc030u);
  CHECK_EQ(one(assembler{}.irq(true, false, 2)), 0xc042u);
  CHECK_EQ(one(assembler{}.irq(false, false, 7, irq_mode::next)), 0xc01fu);
  CHECK_EQ(one(assembler{}.set(set_dst::y, 31)), 0xe05fu);
}

TEST_CASE("rp2350 pio asm: labels resolve forward and backward; JMP conditions encode") {
  assembler a;
  auto top = a.make_label(), end = a.make_label();
  a.bind(top).jmp(jmp_cond::not_x, end); // 0: forward
  a.jmp(jmp_cond::x_dec, top);           // 1: backward
  a.jmp(jmp_cond::x_ne_y, top);          // 2
  a.jmp(jmp_cond::not_osre, end);        // 3
  a.bind(end).jmp(jmp_cond::pin, end);   // 4
  const program p = a.finish();
  REQUIRE(p.ok());
  CHECK_EQ(p.code[0], 0x0024u);
  CHECK_EQ(p.code[1], 0x0040u);
  CHECK_EQ(p.code[2], 0x00a0u);
  CHECK_EQ(p.code[3], 0x00e4u);
  CHECK_EQ(p.code[4], 0x00c4u);
  CHECK_EQ(p.wrap, 4u);
  CHECK_EQ(p.wrap_target, 0u);
}

TEST_CASE("rp2350 pio asm: side-set takes the field's top bits, the enable on top when optional") {
  // 11.5.1's spi_tx_fast: .side_set 1, `out pins, 1 side 0`, `jmp loop side 1`.
  assembler a(sideset{1, false, false});
  auto loop = a.make_label();
  a.bind(loop).out(out_dst::pins, 1, {0, 0});
  a.jmp(loop, {0, 1});
  const program p = a.finish();
  REQUIRE(p.ok());
  CHECK_EQ(p.code[0], 0x6001u);
  CHECK_EQ(p.code[1], 0x1000u);
  // .side_set 1 opt: `nop side 1` sets the enable (bit 12) and the data bit (11).
  CHECK_EQ(one(assembler(sideset{1, true, false}).nop({0, 1})), 0xb842u);
  CHECK_EQ(one(assembler(sideset{1, true, false}).nop({3, -1})), 0xa342u); // no side-set, delay 3
  CHECK_EQ(one(assembler(sideset{2, false, false}).nop({7, 2})), 0xb742u);
}

TEST_CASE("rp2350 pio asm: mistakes are recorded, and a program with one refuses to load") {
  CHECK(assembler(sideset{2, false, false}).nop({8, 0}).finish().error ==
        asm_error::delay); // 3 bits left
  CHECK(assembler(sideset{2, false, false}).nop({7, 0}).finish().ok());
  CHECK(assembler(sideset{1, true, false}).nop({8, 0}).finish().error ==
        asm_error::delay); // the enable too
  CHECK(assembler(sideset{1, false, false}).nop({15, 0}).finish().ok());
  CHECK(assembler(sideset{1, false, false}).nop().finish().error ==
        asm_error::side); // side-set needed
  CHECK(assembler(sideset{1, false, false}).nop({0, 2}).finish().error == asm_error::side);
  CHECK(assembler(sideset{5, true, false}).finish().error == asm_error::sideset_config);
  CHECK(assembler{}.nop({0, 1}).finish().error == asm_error::side); // no side-set configured
  CHECK(assembler{}.nop({32}).finish().error == asm_error::delay);
  CHECK(assembler{}.nop({31}).finish().ok());
  CHECK(assembler{}.in(in_src::x, 0).finish().error == asm_error::operand);
  CHECK(assembler{}.out(out_dst::x, 33).finish().error == asm_error::operand);
  CHECK(assembler{}.set(set_dst::x, 32).finish().error == asm_error::operand);
  CHECK(assembler{}.irq(false, false, 8).finish().error == asm_error::operand);
  CHECK(assembler{}.wait(true, wait_src::jmppin, 4).finish().error == asm_error::operand);
  CHECK(assembler{}.wait(true, wait_src::gpio, 32).finish().error == asm_error::operand);
  {
    assembler a;
    auto l = a.make_label();
    a.jmp(l);
    CHECK(a.finish().error == asm_error::label); // never bound
  }
  {
    assembler a;
    for (int i = 0; i < 33; ++i)
      a.nop();
    CHECK(a.finish().error == asm_error::too_long);
  }
  {
    assembler a;
    a.wrap();
    CHECK(a.finish().error == asm_error::wrap);
  }
  {
    assembler a;
    a.nop().nop().wrap().wrap_target().nop(); // target after the wrap
    CHECK(a.finish().error == asm_error::wrap);
  }
  CHECK(!program{}.ok()); // empty
}

// --- the block driver ----------------------------------------------------------------------

TEST_CASE("rp2350 pio: load relocates JMPs, refuses overlaps, bad programs and overflow") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(edge_capture_program, 10).has_value());
  CHECK_EQ(m.imem(10), static_cast<std::uint16_t>(edge_capture_program.code[0] + 10));
  CHECK_EQ(m.imem(16), edge_capture_program.code[6]); // IN X, 32: not a JMP, unchanged
  CHECK_EQ(m.imem(10) & 0x1fu, 21u);                  // w0's JMP PIN to w1 at 11 + 10
  CHECK(b.load(pps_divider_program, 20).error() == pio_error::no_room); // overlaps 10..23
  CHECK(b.load(pps_divider_program, 27).error() == pio_error::no_room); // 27 + 6 > 32
  CHECK(b.load(pps_divider_program, 24).has_value());
  CHECK(b.load(assembler{}.in(in_src::x, 0).finish(), 0).error() == pio_error::bad_program);
  b.unload(pps_divider_program, 24);
  CHECK(b.load(pps_placer_program, 24).has_value());
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("rp2350 pio: configure refuses a running SM, a bad SM and out-of-range fields") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 0).has_value());
  sm_config c;
  CHECK(b.configure(4, c, pps_divider_program, 0).error() == pio_error::bad_sm);
  c.set_count = 6;
  CHECK(b.configure(0, c, pps_divider_program, 0).error() == pio_error::bad_config);
  c.set_count = 1;
  c.push_threshold = 0;
  CHECK(b.configure(0, c, pps_divider_program, 0).error() == pio_error::bad_config);
  c.push_threshold = 32;
  c.clkdiv_int = 0;
  c.clkdiv_frac = 1;
  CHECK(b.configure(0, c, pps_divider_program, 0).error() == pio_error::bad_config);
  c.clkdiv_frac = 0;
  REQUIRE(b.configure(0, c, pps_divider_program, 0).has_value());
  b.enable(1);
  CHECK(b.configure(0, c, pps_divider_program, 0).error() == pio_error::running);
  b.disable(1);
  CHECK(b.configure(0, c, pps_divider_program, 0).has_value());
}

TEST_CASE("rp2350 pio: a wrapped square wave with delays runs at its cycle count") {
  // 11.5.2's squarewave_wrap: set pins 1 [1], set pins 0 [1], wrapped: period 4.
  assembler a;
  a.set(set_dst::pindirs, 1);
  a.wrap_target();
  a.set(set_dst::pins, 1, {1});
  a.set(set_dst::pins, 0, {1});
  a.wrap();
  const program p = a.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p, 3).has_value());
  sm_config c;
  c.set_base = 5;
  c.set_count = 1;
  REQUIRE(b.configure(1, c, p, 3).has_value());
  b.jump(1, 3);
  const std::uint64_t start = m.cycle;
  b.enable(2);
  m.run(41);
  const auto r = m.rises(5);
  REQUIRE(r.size() >= 9);
  CHECK_EQ(r[0] - start, 2u); // cycle 0 sets the direction, cycle 1 the level, held from 2
  for (std::size_t i = 1; i < r.size(); ++i)
    CHECK_EQ(r[i] - r[i - 1], 4u);
  CHECK_EQ(m.unsupported, 0u);
}

TEST_CASE("rp2350 pio: a clock divider of 2.5 runs 2 state machine cycles in 5") {
  assembler a;
  a.set(set_dst::pins, 1).set(set_dst::pins, 0);
  const program p = a.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p, 0).has_value());
  sm_config c;
  c.set_count = 1;
  c.clkdiv_int = 2;
  c.clkdiv_frac = 128;
  REQUIRE(b.configure(0, c, p, 0).has_value());
  b.exec(0, ins_set_pindirs_1);
  b.enable(1);
  m.run(100);
  // 100 system cycles at 2.5 per SM cycle: 40 instructions, 20 rising edges.
  CHECK_EQ(m.rises(0).size(), 20u);
}

TEST_CASE("rp2350 pio: autopull refills the OSR as the last bits go out, and stalls when empty") {
  // 11.5.4.2: an empty OSR is filled on an OUT cycle that then stalls; the refill after
  // the 32nd bit goes out happens on the same cycle as that OUT.
  assembler a;
  a.out(out_dst::pins, 8);
  const program p = a.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p, 0).has_value());
  sm_config c;
  c.autopull = true;
  c.out_count = 8;
  REQUIRE(b.configure(0, c, p, 0).has_value());
  b.exec(0, detail::one(assembler{}.mov(mov_dst::pindirs, mov_op::invert, mov_src::null)));
  REQUIRE(b.put(0, 0x44332211u));
  REQUIRE(b.put(0, 0x88776655u));
  b.enable(1);
  std::vector<std::uint32_t> out;
  for (int i = 0; i < 11; ++i) {
    m.run(1);
    out.push_back(m.pad_out & 0xffu);
  }
  const std::vector<std::uint32_t> want{0,    0x11, 0x22, 0x33, 0x44, 0x55,
                                        0x66, 0x77, 0x88, 0x88, 0x88};
  CHECK(out == want);
  const auto f = b.take_flags(0);
  CHECK(f.tx_stall);
  CHECK(!f.tx_over);
  CHECK_EQ(m.unsupported, 0u);
}

TEST_CASE("rp2350 pio: autopush sends the ISR at the threshold, first bits lowest") {
  assembler a;
  a.in(in_src::pins, 8);
  const program p = a.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p, 5).has_value());
  sm_config c;
  c.autopush = true;
  c.in_base = 3;
  REQUIRE(b.configure(3, c, p, 5).has_value());
  b.bypass_input_sync(0xffffffffu);
  b.enable(8);
  for (std::uint32_t v : {0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u}) {
    m.outside = v << 3;
    m.run(1);
  }
  std::uint32_t w = 0;
  REQUIRE(b.get(3, w));
  CHECK_EQ(w, 0x44332211u);
  REQUIRE(b.get(3, w));
  CHECK_EQ(w, 0x88776655u);
  CHECK(!b.get(3, w));
}

TEST_CASE("rp2350 pio: put refuses a full FIFO and get an empty one, with no flag raised") {
  pio_model m;
  block<bus> b(m.s.bus());
  for (std::uint32_t i = 0; i < 4; ++i)
    CHECK(b.put(2, i));
  CHECK(!b.put(2, 99));
  CHECK_EQ(b.tx_level(2), 4u);
  std::uint32_t w = 0;
  CHECK(!b.get(2, w));
  const auto f = b.take_flags(2);
  CHECK(!f.tx_over);
  CHECK(!f.rx_under);
  CHECK(!b.put(7, 1));
}

TEST_CASE("rp2350 pio: cleared FIFOs are empty and keep their depth") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 0).has_value());
  sm_config c;
  c.join_tx = true;
  REQUIRE(b.configure(1, c, pps_divider_program, 0).has_value());
  for (std::uint32_t i = 0; i < 8; ++i)
    REQUIRE(b.put(1, i));
  CHECK(!b.put(1, 8));
  REQUIRE(b.put(2, 1));
  b.clear_fifos(1);
  CHECK_EQ(b.tx_level(1), 0u);
  CHECK_EQ(b.tx_level(2), 1u); // another's is not touched
  for (std::uint32_t i = 0; i < 8; ++i)
    CHECK(b.put(1, i));
  CHECK(!b.put(1, 8));
}

TEST_CASE("rp2350 pio: an IRQ flag raises the interrupt line only where it is asked to") {
  assembler a;
  a.irq(false, false, 0, irq_mode::rel);
  const program p = a.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p, 0).has_value());
  REQUIRE(b.configure(2, sm_config{}, p, 0).has_value());
  b.enable(1u << 2);
  m.run(3);
  CHECK_EQ(b.irq_flags(), 1u << 2);
  CHECK(!m.interrupt());
  b.enable_irq_line(1u << 1, true);
  CHECK(!m.interrupt());
  b.enable_irq_line(1u << 2, true);
  CHECK(m.interrupt());
  b.enable_irq_line(1u << 2, false);
  CHECK(!m.interrupt());
}

TEST_CASE("rp2350 pio: the model passes over quiet cycles as if it had made each of them") {
  // Two state machines with dividers that never meet, one that follows a pin of the outside.
  assembler a;
  a.set(set_dst::pins, 1, {3}).set(set_dst::pins, 0);
  const program wave = a.finish();
  assembler f;
  f.wait(true, wait_src::pin, 0).set(set_dst::pins, 1).wait(false, wait_src::pin, 0);
  f.set(set_dst::pins, 0);
  const program follow = f.finish();
  pio_model together, single;
  for (pio_model* m : {&together, &single}) {
    block<bus> b(m->s.bus());
    REQUIRE(b.load(wave, 0).has_value());
    REQUIRE(b.load(follow, 8).has_value());
    sm_config c;
    c.set_count = 1;
    c.clkdiv_int = 24;
    c.clkdiv_frac = 106;
    REQUIRE(b.configure(0, c, wave, 0).has_value());
    c.set_base = 1;
    c.clkdiv_int = 7;
    c.clkdiv_frac = 1;
    c.in_base = 5;
    REQUIRE(b.configure(1, c, follow, 8).has_value());
    b.exec(0, ins_set_pindirs_1);
    b.exec(1, ins_set_pindirs_1);
    b.jump(1, 8);
    for (std::uint64_t i = 0; i < 40; ++i)
      m->stimulus.push_back({50 + 97 * i, 5, i % 2 == 0});
    b.enable(3);
  }
  together.run(5000);
  for (unsigned i = 0; i < 5000; ++i)
    single.run(1);
  REQUIRE(single.rises(1).size() == 20);
  CHECK_EQ(together.cycle, single.cycle);
  CHECK(together.rises(0) == single.rises(0));
  CHECK(together.falls(0) == single.falls(0));
  CHECK(together.rises(1) == single.rises(1));
  CHECK(together.falls(1) == single.falls(1));
}

TEST_CASE("rp2350 pio: IRQ WAIT holds a state machine until another clears the flag") {
  // SM0: irq wait 1, then set pins 1. SM1: (after 10 cycles of delay) irq clear 1.
  assembler a;
  auto hang = a.make_label();
  a.irq(false, true, 1);
  a.set(set_dst::pins, 1);
  a.bind(hang).jmp(hang);
  const program p0 = a.finish();
  assembler a1;
  auto h1 = a1.make_label();
  a1.nop({9});
  a1.irq(true, false, 1);
  a1.bind(h1).jmp(h1);
  const program p1 = a1.finish();
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(p0, 0).has_value());
  REQUIRE(b.load(p1, 8).has_value());
  sm_config c;
  c.set_count = 1;
  REQUIRE(b.configure(0, c, p0, 0).has_value());
  REQUIRE(b.configure(1, sm_config{}, p1, 8).has_value());
  b.exec(0, ins_set_pindirs_1);
  b.jump(1, 8);
  const std::uint64_t start = m.cycle;
  b.enable(3);
  m.run(5);
  CHECK_EQ(b.irq_flags() & 2u, 2u);
  CHECK(!m.level(0));
  m.run(20);
  REQUIRE_EQ(m.rises(0).size(), 1u);
  // SM1 clears at cycle 10 (after SM0's look in that cycle), SM0 goes on at 11 and sets
  // the pin at 12, which holds from 13.
  CHECK_EQ(m.rises(0)[0] - start, 13u);
  CHECK_EQ(b.irq_flags() & 2u, 0u);
}

TEST_CASE("rp2350 pio: a forced PULL on an empty FIFO stalls until a word comes") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 0).has_value());
  REQUIRE(b.configure(0, sm_config{}, pps_divider_program, 0).has_value());
  b.exec(0, ins_pull_block);
  CHECK(b.exec_stalled(0));
  REQUIRE(b.put(0, 1234));
  b.enable(1);
  m.run(1);
  CHECK(!b.exec_stalled(0));
  CHECK_EQ(m.osr(0), 1234u);
}

// --- edge capture --------------------------------------------------------------------------

namespace {
struct capture_rig {
  pio_model m;
  block<bus> b{m.s.bus()};
  std::uint64_t start = 0;
  explicit capture_rig(unsigned pin = 4, std::uint32_t x0 = 0xffffffffu, bool high = false) {
    if (high) { // high long before the start: the synchronisers see it
      m.outside = 1u << pin;
      m.run(4);
    }
    REQUIRE(b.load(edge_capture_program, 0).has_value());
    REQUIRE(edge_capture::setup(b, 0, 0, pin).has_value());
    if (x0 != 0xffffffffu)
      b.exec(0, detail::one(assembler{}.set(set_dst::x, x0)));
    start = m.cycle;
    b.enable(1);
  }
  std::vector<std::uint32_t> drain() {
    std::vector<std::uint32_t> v;
    std::uint32_t w = 0;
    while (b.get(0, w))
      v.push_back(w);
    return v;
  }
};
// The edge at SM cycle e is seen by the first even sample at or after e + 2 (the
// synchroniser), so the capture's sample s satisfies e + 2 <= s < e + 4.
void check_bracket(std::uint64_t edge, std::uint64_t sample) {
  CHECK(sample >= edge + edge_capture::sync_latency_cycles);
  CHECK(sample < edge + edge_capture::sync_latency_cycles + edge_capture::resolution_cycles);
  CHECK_EQ(sample % 2, 0u);
}
} // namespace

TEST_CASE("rp2350 pio edge capture: a rising edge at each phase is captured within 2 cycles") {
  for (std::uint64_t phase = 0; phase < 4; ++phase) {
    capture_rig r;
    const std::uint64_t e = 100 + phase;
    r.m.stimulus.push_back({r.start + e, 4, true});
    r.m.run(200);
    const auto w = r.drain();
    REQUIRE_EQ(w.size(), 1u);
    check_bracket(e, edge_capture::sample_cycle(w[0]));
  }
}

TEST_CASE("rp2350 pio edge capture: a train of pulses gives one capture per rising edge") {
  capture_rig r;
  std::vector<std::uint64_t> edges;
  for (std::uint64_t k = 0; k < 6; ++k) {
    const std::uint64_t rise = 50 + 137 * k, fall = rise + 20 + k;
    edges.push_back(rise);
    r.m.stimulus.push_back({r.start + rise, 4, true});
    r.m.stimulus.push_back({r.start + fall, 4, false});
    r.m.run(r.start + rise + 60 - r.m.cycle);
    std::uint32_t w = 0;
    REQUIRE(r.b.get(0, w)); // read as it comes: the FIFO holds 4
    check_bracket(rise, edge_capture::sample_cycle(w));
  }
  r.m.run(400);
  CHECK(r.drain().empty());
  CHECK_EQ(r.m.unsupported, 0u);
}

TEST_CASE("rp2350 pio edge capture: a pin high at the start is not an edge") {
  capture_rig r(4, 0xffffffffu, true); // already high
  r.m.run(100);
  CHECK(r.drain().empty());
  r.m.stimulus.push_back({r.m.cycle, 4, false});
  r.m.stimulus.push_back({r.m.cycle + 31, 4, true});
  const std::uint64_t e = r.m.cycle + 31 - r.start;
  r.m.run(100);
  const auto w = r.drain();
  REQUIRE_EQ(w.size(), 1u);
  check_bracket(e, edge_capture::sample_cycle(w[0]));
}

TEST_CASE("rp2350 pio edge capture: an edge whose sample falls just after X wraps is caught") {
  // Waiting for high, X reaches 0 at a1's decrement in cycle 2 X0 + 1; the sample of
  // cycle 2 X0 + 2 is then a2's, which must capture like a0's. So must w2's, waiting
  // for low after X wrapped at w1.
  for (std::uint32_t x0 : {3u, 5u, 8u}) {
    for (std::uint64_t e : {2 * std::uint64_t{x0} - 1, 2 * std::uint64_t{x0}}) {
      capture_rig r(4, x0);
      // Then two more edges, one at each phase: the timebase must hold after the wrap.
      r.m.stimulus.push_back({r.start + e, 4, true});
      r.m.stimulus.push_back({r.start + 25, 4, false});
      r.m.stimulus.push_back({r.start + 35, 4, true});
      r.m.stimulus.push_back({r.start + 45, 4, false});
      r.m.stimulus.push_back({r.start + 56, 4, true});
      r.m.run(80);
      const auto w = r.drain();
      REQUIRE_EQ(w.size(), 3u);
      auto sample = [&](std::uint32_t v) {
        return 2 * std::uint64_t{static_cast<std::uint32_t>(x0 - v)};
      };
      CHECK_EQ(sample(w[0]), 2 * std::uint64_t{x0} + 2);
      check_bracket(e, sample(w[0]));
      check_bracket(35, sample(w[1]));
      check_bracket(56, sample(w[2]));
    }
    // High from the start, X wraps at w1 (cycle 2 X0 + 1); the pin falls so that w2's
    // sample (cycle 2 X0 + 2) is the first to see it low, then rises again.
    capture_rig r(4, x0, true);
    const std::uint64_t fall = 2 * std::uint64_t{x0}, rise = fall + 9;
    r.m.stimulus.push_back({r.start + fall, 4, false});
    r.m.stimulus.push_back({r.start + rise, 4, true});
    r.m.run(60);
    const auto w = r.drain();
    REQUIRE_EQ(w.size(), 1u);
    check_bracket(rise, 2 * std::uint64_t{static_cast<std::uint32_t>(x0 - w[0])});
  }
}

TEST_CASE("rp2350 pio edge capture: the count stays on time through X's wrap in every loop") {
  // X starts at 5: it wraps in the first wait-for-low loop; edges after that, and later
  // wraps in the other loops, keep sample = 2 (X0 - V) modulo 2^33.
  for (std::uint32_t x0 : {5u, 2u, 1u, 0u}) {
    capture_rig r(4, x0);
    auto sample = [&](std::uint32_t v) {
      return 2 * std::uint64_t{static_cast<std::uint32_t>(x0 - v)};
    };
    // Pin low from the start: the wrap happens in w0/w1 or a0/a1 depending on when.
    const std::uint64_t e1 = 7, e2 = 40, e3 = 61;
    r.m.stimulus.push_back({r.start + e1, 4, true});
    r.m.stimulus.push_back({r.start + e1 + 9, 4, false});
    r.m.stimulus.push_back({r.start + e2, 4, true});
    r.m.stimulus.push_back({r.start + e2 + 3, 4, false});
    r.m.stimulus.push_back({r.start + e3, 4, true});
    r.m.run(120);
    const auto w = r.drain();
    REQUIRE_EQ(w.size(), 3u);
    check_bracket(e1, sample(w[0]));
    check_bracket(e2, sample(w[1]));
    check_bracket(e3, sample(w[2]));
  }
}

TEST_CASE("rp2350 pio edge capture: a full FIFO drops the capture but not the timebase") {
  capture_rig r;
  std::vector<std::uint64_t> rises;
  for (std::uint64_t k = 0; k < 6; ++k) {
    rises.push_back(20 + 30 * k);
    r.m.stimulus.push_back({r.start + rises.back(), 4, true});
    r.m.stimulus.push_back({r.start + rises.back() + 10, 4, false});
  }
  r.m.run(250);
  const auto flags = r.b.take_flags(0);
  CHECK(flags.rx_stall); // the fifth and sixth were dropped
  auto w = r.drain();
  REQUIRE_EQ(w.size(), 4u);
  for (std::size_t i = 0; i < 4; ++i)
    check_bracket(rises[i], edge_capture::sample_cycle(w[i]));
  // The next edge is still on the same count.
  const std::uint64_t e = r.m.cycle - r.start + 17;
  r.m.stimulus.push_back({r.start + e, 4, true});
  r.m.run(40);
  w = r.drain();
  REQUIRE_EQ(w.size(), 1u);
  check_bracket(e, edge_capture::sample_cycle(w[0]));
  CHECK(!r.b.take_flags(0).rx_stall); // the flag was taken
}

TEST_CASE("rp2350 pio edge capture: resolve picks the latest cycle at or before now") {
  constexpr std::uint64_t span = std::uint64_t{1} << 33;
  const std::uint32_t v = 0xffffffffu - 1000; // sample cycle 2000
  CHECK_EQ(edge_capture::resolve(v, 2000), 2000u);
  CHECK_EQ(edge_capture::resolve(v, 5000), 2000u);
  CHECK_EQ(edge_capture::resolve(v, span + 1999), 2000u);
  CHECK_EQ(edge_capture::resolve(v, span + 2000), span + 2000);
  CHECK_EQ(edge_capture::resolve(v, 7 * span + 3), 6 * span + 2000);
  CHECK_EQ(edge_capture::sample_cycle(0), 2 * std::uint64_t{0xffffffffu});
}

// --- PPS divider and placer ----------------------------------------------------------------

TEST_CASE("rp2350 pio pps divider: rising edges a period apart, high for the asked cycles") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 4).has_value());
  const pulse_train t{1000, 100};
  REQUIRE(pps_divider::setup(b, 2, 4, 21, t).has_value());
  const std::uint64_t start = m.cycle;
  b.enable(1u << 2);
  m.run(4500);
  const auto r = m.rises(21), f = m.falls(21);
  REQUIRE_EQ(r.size(), 5u);
  REQUIRE(f.size() >= 4);
  for (std::size_t i = 0; i < r.size(); ++i)
    CHECK_EQ(r[i] - start, 1000 * i + 1); // set in cycle 1000 i, high from the next
  for (std::size_t i = 0; i < 4; ++i)
    CHECK_EQ(f[i] - r[i], 100u);
  CHECK_EQ(m.unsupported, 0u);
}

TEST_CASE(
    "rp2350 pio pps divider: long periods stay exact (1.5 million cycles, 100 Hz at 150 MHz)") {
  // The 1 PPS's 150 000 000 cycles take the same path with larger counts; this keeps the
  // model's run short.
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 0).has_value());
  const pulse_train t{1'500'000, 150'000};
  REQUIRE(pps_divider::setup(b, 0, 0, 21, t).has_value());
  const std::uint64_t start = m.cycle;
  b.enable(1);
  m.run(4'500'001);
  const auto r = m.rises(21);
  REQUIRE_EQ(r.size(), 4u);
  CHECK_EQ(r[3] - start, 4'500'001u);
  CHECK_EQ(m.falls(21)[0] - start, 150'001u);
}

TEST_CASE("rp2350 pio pps divider: settings the program cannot produce are refused") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_divider_program, 0).has_value());
  CHECK(pps_divider::setup(b, 0, 0, 21, {1000, 2}).error() == pio_error::bad_config); // high < 3
  CHECK(pps_divider::setup(b, 0, 0, 21, {100, 98}).error() == pio_error::bad_config); // low < 3
  CHECK(pps_divider::setup(b, 0, 0, 21, {100, 101}).error() ==
        pio_error::bad_config); // high > period
  CHECK(pps_divider::setup(b, 0, 0, 32, {1000, 100}).error() == pio_error::bad_config);
  CHECK(pps_divider::setup(b, 0, 0, 21, {6, 3}).has_value()); // the shortest: Nh = Nl = 0
  const std::uint64_t start = m.cycle;
  b.enable(1);
  m.run(25);
  const auto r = m.rises(21);
  REQUIRE(r.size() >= 4);
  CHECK_EQ(r[1] - r[0], 6u);
  CHECK_EQ(r[0] - start, 1u);
  CHECK_EQ(m.falls(21)[0] - r[0], 3u);
}

TEST_CASE("rp2350 pio pps placer: a placement moves the following edges by exactly delta") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_placer_program, 0).has_value());
  const pulse_train t{1000, 100};
  REQUIRE(pps_placer::setup(b, 1, 0, 22, t).has_value());
  const std::uint64_t start = m.cycle;
  b.enable(2);
  // The low phase pulls its length 102 cycles after the rise: place during the high
  // phase of the second pulse (cycles 1000 to 1100) for the low phase that follows it.
  m.run(1050);
  REQUIRE(pps_placer::place(b, 1, t, 7));
  m.run(1000); // in the third pulse's high phase
  REQUIRE(pps_placer::place(b, 1, t, -5));
  m.run(2100);
  const auto r = m.rises(22), f = m.falls(22);
  REQUIRE(r.size() >= 5);
  CHECK_EQ(r[0] - start, 1u);
  CHECK_EQ(r[1] - start, 1001u);
  CHECK_EQ(r[2] - start, 2008u); // the low phase after the second pulse was 7 longer
  CHECK_EQ(r[3] - start, 3003u); // then 5 shorter
  CHECK_EQ(r[4] - start, 4003u); // then nominal again
  for (std::size_t i = 0; i < 5 && i < f.size(); ++i)
    CHECK_EQ(f[i] - r[i], 100u); // the high time does not move
  CHECK_EQ(m.unsupported, 0u);
}

TEST_CASE("rp2350 pio pps placer: placements past the period's room or a full FIFO are refused") {
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(pps_placer_program, 0).has_value());
  const pulse_train t{1000, 100};
  REQUIRE(pps_placer::setup(b, 0, 0, 22, t).has_value());
  const std::int64_t room = pps_placer::nominal_l(t);
  CHECK(!pps_placer::place(b, 0, t, -room - 1));
  CHECK(!pps_placer::place(b, 0, t, 0x100000000ll));
  for (int i = 0; i < 4; ++i)
    CHECK(pps_placer::place(b, 0, t, 1));
  CHECK(!pps_placer::place(b, 0, t, 1)); // full: refused, not dropped
  CHECK(!b.take_flags(0).tx_over);
}

TEST_CASE("rp2350 pio: capture and divider started together share one count") {
  // The OCXO PPS (SM1 on pin 21) wired back to the capture's pin (SM0 on 20): each
  // capture is the divider's rise plus the synchroniser and sample delay, on one count.
  pio_model m;
  block<bus> b(m.s.bus());
  REQUIRE(b.load(edge_capture_program, 0).has_value());
  REQUIRE(b.load(pps_divider_program, 14).has_value());
  REQUIRE(edge_capture::setup(b, 0, 0, 21).has_value());
  const pulse_train t{3000, 300};
  REQUIRE(pps_divider::setup(b, 1, 14, 21, t).has_value());
  const std::uint64_t start = m.cycle;
  b.enable(3);
  m.run(10000);
  std::vector<std::uint64_t> got;
  std::uint32_t w = 0;
  while (b.get(0, w))
    got.push_back(edge_capture::sample_cycle(w));
  const auto r = m.rises(21);
  REQUIRE_EQ(r.size(), 4u); // 1, 3001, 6001, 9001
  REQUIRE_EQ(got.size(), r.size());
  for (std::size_t i = 0; i < got.size(); ++i)
    check_bracket(r[i] - start, got[i]);
}
