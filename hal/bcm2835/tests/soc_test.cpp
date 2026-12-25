// bcm2835 clocks, temperature and board detection over register models: CPRMAN's PLLs and
// generators (clock_models.hpp, QEMU raspi3b's reset values), the manual's rules for
// changing a generator, the temperature sensor's start-up and bounded wait, and the board
// revision code decoded and checked against a composition.
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/revision.hpp>
#include <vtr/bcm2835/testing/clock_models.hpp>
#include <vtr/bcm2835/thermal.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::clock_error;
using bcm2835::clock_source;

TEST_CASE("bcm2835: each error of the clocks and of the thermometer has a text") {
  using bcm2835::thermal_error;
  CHECK_EQ(testing::error_text_fault(clock_error::invalid_argument, clock_error::busy), "");
  CHECK_EQ(testing::error_text_fault(thermal_error::not_valid, thermal_error::not_valid), "");
}
namespace clocks = bcm2835::clocks;
namespace chans = bcm2835::pll_channels;

namespace {
using cprman_t = bcm2835::cprman<bcm2835::testing::cprman_model::space::bus_type>;
constexpr std::uint32_t osc = 19'200'000;
} // namespace

TEST_CASE("bcm2835 cprman: the PLLs and channels as QEMU raspi3b starts them") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  // PLLD: 19.2 MHz * (52 + 0x15556 / 2^20) = 1'000'000'012 (truncated), * 2 (prescaler).
  CHECK_EQ(c.pll_rate(bcm2835::plls::d), 2'000'000'024ull);
  CHECK_EQ(c.pll_rate(bcm2835::plls::c), 2'400'000'000ull);
  CHECK_EQ(c.pll_rate(bcm2835::plls::a), 2'250'000'000ull);
  CHECK_EQ(c.pll_rate(bcm2835::plls::h), 864'000'000ull); // no prescaler bit (ANA1 bit 11)
  CHECK_EQ(c.pll_rate(bcm2835::plls::b), 0ull);           // PDIV 0
  CHECK_EQ(c.channel_rate(chans::plld_per), 500'000'006ull);
  CHECK_EQ(c.channel_rate(chans::pllc_per), 1'200'000'000ull);
  CHECK_EQ(c.channel_rate(chans::pllc_core1), 0ull);                 // disabled
  CHECK_EQ(c.channel_rate(chans::plla_per), 2'250'000'000ull / 256); // DIV 0 is 256
  CHECK_EQ(m.violations, 0u);
}

TEST_CASE("bcm2835 cprman: a powered-down or reset PLL gives 0, and so do its channels") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  m.s.poke(bcm2835::plls::d.ctrl, 0x21034 | bcm2835::cprman_regs::pll_pwrdn);
  CHECK_EQ(c.pll_rate(bcm2835::plls::d), 0ull);
  CHECK_EQ(c.channel_rate(chans::plld_per), 0ull);
  m.s.poke(bcm2835::plls::d.ctrl, 0x21034);
  m.s.poke(bcm2835::plls::d.cm, 0x20a | bcm2835::cprman_regs::pll_anarst);
  CHECK_EQ(c.pll_rate(bcm2835::plls::d), 0ull);
  CHECK_EQ(c.source_rate(clock_source::plld, bcm2835::clock_parents::periph), 0ull);
}

TEST_CASE("bcm2835 cprman: the generators' rates from their sources and divisors") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  // UART: PLLD per / 10.4167 (MASH 1) = 48 MHz less 375 Hz (QEMU's own figure).
  const auto u = c.state(clocks::uart);
  CHECK(u.source == clock_source::plld);
  CHECK(u.enabled);
  CHECK(u.busy);
  CHECK_EQ(u.mash, 1);
  CHECK_EQ(c.rate(clocks::uart), 47'999'625ull);
  CHECK_EQ(c.rate(clocks::emmc), 200'000'000ull); // PLLC per / 6
  CHECK_EQ(c.rate(clocks::tsens), 1'920'000ull);  // the crystal / 10
  CHECK_EQ(c.rate(clocks::timer), 1'000'002ull);  // the crystal / 19.19995
  // QEMU starts the VPU's generator with ENAB clear (CTL 0x245): 0, as QEMU reports it.
  CHECK(!c.state(clocks::vpu).enabled);
  CHECK_EQ(c.rate(clocks::vpu), 0ull);
  CHECK_EQ(c.rate(clocks::gp0), 0ull); // stopped
  CHECK_EQ(m.violations, 0u);
}

TEST_CASE("bcm2835 cprman: MASH 0 ignores the fraction; a fraction finer than DIVF is cut") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  auto& g = m.gen(clocks::gp1.ctl);
  g.ctl = 1 | bcm2835::cprman_regs::enab; // the crystal, MASH 0
  g.div = (19u << 12) | 0x800;            // 19.5
  CHECK_EQ(c.rate(clocks::gp1), osc / 19ull);
  g.ctl |= 1u << 9; // MASH 1: the fraction counts
  CHECK_EQ(c.rate(clocks::gp1), osc * 4096ull / ((19u << 12) | 0x800));
  // EMMC's DIVF is 8 bits (bits 11:4): bits 3:0 do not count.
  auto& e = m.gen(clocks::emmc.ctl);
  e.ctl |= 1u << 9;
  e.div = (6u << 12) | 0x80f;
  CHECK_EQ(c.rate(clocks::emmc), 1'200'000'000ull * 4096 / ((6u << 12) | 0x800));
  e.div = 0;
  CHECK_EQ(c.rate(clocks::emmc), 0ull);
}

TEST_CASE("bcm2835 cprman: set_rate stops, waits, divides, selects, then enables alone") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  // GP0 at 1 MHz from the crystal, integer divisor.
  const auto r = c.set_rate(clocks::gp0, clock_source::osc, 1'000'000, 0);
  REQUIRE(r.has_value());
  CHECK_EQ(*r, osc / 19ull); // 19.2 rounds to 19 with MASH 0
  const auto s = c.state(clocks::gp0);
  CHECK(s.source == clock_source::osc);
  CHECK(s.enabled);
  CHECK_EQ(s.mash, 0);
  CHECK_EQ(s.divisor, 19u << 12);
  CHECK_EQ(c.rate(clocks::gp0), osc / 19ull);
  // Now a running generator: 25 MHz from PLLD per with MASH 1 (500 / 25 = 20.0).
  const auto r2 = c.set_rate(clocks::gp0, clock_source::plld, 25'000'000, 1);
  REQUIRE(r2.has_value());
  CHECK_EQ(c.state(clocks::gp0).divisor, 20u << 12);
  CHECK_EQ(*r2, c.rate(clocks::gp0));
  // A fractional divisor with MASH 2: 48 MHz from PLLD per is 10.4167.
  const auto r3 = c.set_rate(clocks::pcm, clock_source::plld, 48'000'000, 2);
  REQUIRE(r3.has_value());
  CHECK_EQ(c.state(clocks::pcm).divisor, 0xa6abu);
  CHECK_EQ(*r3, 47'999'625ull); // 500'000'006 * 4096 / 0xa6ab
  CHECK_EQ(m.violations, 0u);
  CHECK_EQ(m.bad_passwords, 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 cprman: a generator that does not stop is reported, nothing written after") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  REQUIRE(c.set_rate(clocks::gp2, clock_source::osc, 2'000'000, 0).has_value());
  m.stuck_busy = true;
  const auto div = m.gen(clocks::gp2.ctl).div;
  const auto reads = m.s.reads();
  CHECK(c.set_rate(clocks::gp2, clock_source::osc, 4'000'000, 0).error() == clock_error::busy);
  CHECK_EQ(m.gen(clocks::gp2.ctl).div, div);
  CHECK_EQ(c.timeouts(), 1u);
  CHECK(m.s.reads() - reads <= bcm2835::cprman_max_polls + 8); // bounded
  CHECK_EQ(m.violations, 0u);
}

TEST_CASE("bcm2835 cprman: refusals before anything is written") {
  bcm2835::testing::cprman_model m;
  cprman_t c{m.s.bus(), osc};
  const auto writes = m.s.writes();
  // The firmware's generator.
  CHECK(c.set_rate(clocks::vpu, clock_source::pllc, 100'000'000).error() ==
        clock_error::unsupported);
  CHECK(c.stop(clocks::vpu).error() == clock_error::unsupported);
  // Sources the generator cannot take: ground, the test inputs, a PLL for an
  // oscillator-only generator.
  CHECK(c.set_rate(clocks::gp0, clock_source::gnd, 1'000).error() == clock_error::unsupported);
  CHECK(c.set_rate(clocks::gp0, clock_source::testdebug1, 1'000).error() ==
        clock_error::unsupported);
  CHECK(c.set_rate(clocks::tsens, clock_source::plld, 2'000'000).error() ==
        clock_error::unsupported);
  CHECK(c.set_rate(clocks::gp0, static_cast<clock_source>(9), 1'000).error() ==
        clock_error::unsupported);
  // A source that is off (PLLA per disabled; QEMU starts it running, DIV 0 being 256).
  CHECK(c.set_rate(clocks::gp0, clock_source::plla, 1'000'000).has_value());
  m.s.poke(chans::plla_per.reg, 0x100);
  CHECK(c.set_rate(clocks::gp0, clock_source::plla, 1'000'000).error() == clock_error::no_source);
  // A rate of 0, a MASH past 3.
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 0).error() == clock_error::invalid_argument);
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 1'000'000, 4).error() ==
        clock_error::invalid_argument);
  // Divisors past DIVI's range, and under MASH's minimum (MASH 3 needs at least 5).
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 4'000).error() == clock_error::out_of_range);
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 19'200'000, 0).has_value() == true);
  const auto w2 = m.s.writes();
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 19'200'000 / 4, 3).error() ==
        clock_error::out_of_range);
  CHECK(c.set_rate(clocks::gp0, clock_source::osc, 19'200'000 / 2, 2).error() ==
        clock_error::out_of_range);
  CHECK_EQ(m.s.writes(), w2);
  CHECK(c.set_rate(clocks::tsens, clock_source::osc, 19'200'000 / 40).error() ==
        clock_error::out_of_range); // TSENS's DIVI has 5 bits: 31 at most
  CHECK(w2 > writes);
}

TEST_CASE("bcm2835 cprman: divisor_for rounds to the generator's fraction width") {
  using C = cprman_t;
  CHECK_EQ(*C::divisor_for(clocks::gp0, 500'000'000, 48'000'000, 1), 0xa6abu);
  CHECK_EQ(*C::divisor_for(clocks::gp0, 500'000'000, 48'000'000, 0), 10u << 12);
  CHECK_EQ(*C::divisor_for(clocks::emmc, 500'000'000, 48'000'000, 1), 0xa6b0u); // 8 bits
  CHECK_EQ(*C::divisor_for(clocks::gp0, osc, osc, 0), 1u << 12);
  CHECK_EQ(*C::divisor_for(clocks::gp0, 4095 * 4800, 4800, 0), 4095u << 12); // DIVI's max
  // 4095.56 rounds to 4096, past DIVI's 12 bits.
  CHECK(C::divisor_for(clocks::gp0, osc, osc / 4095, 0).error() == clock_error::out_of_range);
  CHECK(C::divisor_for(clocks::gp0, osc, osc / 4096, 0).error() == clock_error::out_of_range);
  CHECK(C::divisor_for(clocks::gp0, 0, 1, 0).error() == clock_error::no_source);
}

// --- temperature sensor -------------------------------------------------------------------

namespace {
using thermal_t = bcm2835::thermal<bcm2835::testing::thermal_model::space::bus_type>;
}

TEST_CASE("bcm2835 thermal: started from reset in two writes, read once valid") {
  bcm2835::testing::thermal_model m;
  thermal_t t{m.s.bus(), bcm2835::thermal_bcm2837};
  CHECK(t.init());
  CHECK_EQ(m.starts, 1u);
  CHECK(m.ctl & bcm2835::thermal_regs::rstb);
  CHECK(m.ctl & bcm2835::thermal_regs::regulen);
  CHECK_EQ((m.ctl >> bcm2835::thermal_regs::ctrl_shift) & 7u, 1u);
  CHECK_EQ((m.ctl >> bcm2835::thermal_regs::rstdelay_shift) & 0xffu, 0xfeu);
  CHECK_EQ(m.s.writes(), 2u);
  const auto mc = t.read();
  REQUIRE(mc.has_value());
  CHECK(*mc >= 52'000 - 538 && *mc <= 52'000 + 538); // one count of the ADC
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 thermal: a sensor the firmware started is left alone") {
  bcm2835::testing::thermal_model m;
  m.ctl = bcm2835::thermal_regs::rstb | (1u << 2);
  thermal_t t{m.s.bus(), bcm2835::thermal_bcm2837};
  CHECK(!t.init());
  CHECK_EQ(m.s.writes(), 0u);
  // Powered down counts as not started.
  m.ctl |= bcm2835::thermal_regs::pwrdn;
  CHECK(t.init());
}

TEST_CASE("bcm2835 thermal: no valid conversion is a bounded failure") {
  bcm2835::testing::thermal_model m;
  thermal_t t{m.s.bus(), bcm2835::thermal_bcm2837};
  CHECK(t.read().error() == bcm2835::thermal_error::not_valid); // never started
  CHECK_EQ(m.s.reads(), bcm2835::thermal_max_polls);
  (void)t.init();
  m.never_valid = true;
  CHECK(t.read().error() == bcm2835::thermal_error::not_valid);
  CHECK_EQ(t.timeouts(), 2u);
}

TEST_CASE("bcm2835 thermal: the conversion at its ends, with each SoC's coefficients") {
  // Which SoC it is has to be said: the offsets differ.
  static_assert(
      !std::is_constructible_v<thermal_t,
                               decltype(std::declval<bcm2835::testing::thermal_model&>().s.bus())>);
  bcm2835::testing::thermal_model m;
  thermal_t t{m.s.bus(), bcm2835::thermal_bcm2835}; // Linux's bcm2835.dtsi and bcm2836.dtsi
  CHECK_EQ(t.convert(0), 407'000);
  CHECK_EQ(t.convert(1023), 407'000 - 538 * 1023);
  CHECK_EQ(t.convert(0xffffffffu), t.convert(1023)); // DATA is 10 bits
  thermal_t q{m.s.bus(), bcm2835::thermal_bcm2837};  // Linux's bcm2837.dtsi
  CHECK_EQ(q.convert(0), 412'000);
  CHECK_EQ(q.convert(719), 25'178); // QEMU's count for 25 C
  thermal_t big{m.s.bus(), {.slope = INT32_MAX, .offset = INT32_MAX}};
  CHECK_EQ(big.convert(1023), INT32_MAX); // saturates
  thermal_t small{m.s.bus(), {.slope = INT32_MIN, .offset = INT32_MIN}};
  CHECK_EQ(small.convert(1023), INT32_MIN);
}

// --- board revision -----------------------------------------------------------------------

TEST_CASE("bcm2835 revision: new-style codes decode every field") {
  const auto r = bcm2835::decode_revision(0xa02082); // QEMU raspi3b
  CHECK(r.new_style);
  CHECK(r.type == bcm2835::board_type::pi3_b);
  CHECK(r.soc == bcm2835::soc::bcm2837);
  CHECK(r.maker == bcm2835::manufacturer::sony_uk);
  CHECK_EQ(r.memory_mb, 1024u);
  CHECK_EQ(r.revision, 2);
  CHECK(!r.warranty_voided);
  const auto p4 = bcm2835::decode_revision(0xb03115); // QEMU raspi4b
  CHECK(p4.type == bcm2835::board_type::pi4_b);
  CHECK(p4.soc == bcm2835::soc::bcm2711);
  CHECK(p4.maker == bcm2835::manufacturer::sony_uk);
  CHECK_EQ(p4.memory_mb, 2048u);
  CHECK_EQ(p4.revision, 5);
  const auto z = bcm2835::decode_revision(0x902120); // Zero 2 W
  CHECK(z.type == bcm2835::board_type::zero_2_w);
  CHECK(z.soc == bcm2835::soc::bcm2837);
  CHECK_EQ(z.memory_mb, 512u);
  // The flags.
  const auto f = bcm2835::decode_revision(0xe2a02082u | (1u << 25));
  CHECK(f.overvoltage_disallowed);
  CHECK(f.otp_program_disallowed);
  CHECK(f.otp_read_disallowed);
  CHECK(f.warranty_voided);
  CHECK(f.type == bcm2835::board_type::pi3_b);
  // Fields with no name: memory 7, maker 6, processor 5, type 0x07, 0x1b.
  const auto u = bcm2835::decode_revision(0x00f6507fu | (1u << 23));
  CHECK_EQ(u.memory_mb, 0u);
  CHECK(u.maker == bcm2835::manufacturer::unknown);
  CHECK(u.soc == bcm2835::soc::unknown);
  CHECK(u.type == bcm2835::board_type::unknown);
  CHECK(bcm2835::decode_revision(0x8001b0u).type == bcm2835::board_type::unknown);
  CHECK(bcm2835::decode_revision(0x8001a0u).type == bcm2835::board_type::cm5_lite);
}

TEST_CASE("bcm2835 revision: old-style codes are the first Pi's") {
  const auto b = bcm2835::decode_revision(0x000e);
  CHECK(!b.new_style);
  CHECK(b.type == bcm2835::board_type::b);
  CHECK(b.soc == bcm2835::soc::bcm2835);
  CHECK_EQ(b.memory_mb, 512u);
  CHECK_EQ(b.revision, 2);
  const auto w = bcm2835::decode_revision(0x1000013); // warranty bit
  CHECK(w.warranty_voided);
  CHECK(w.type == bcm2835::board_type::b_plus);
  CHECK(w.maker == bcm2835::manufacturer::embest);
  for (const std::uint32_t none : {0x0u, 0x1u, 0xau, 0x16u, 0x7fffffu}) {
    const auto x = bcm2835::decode_revision(none);
    CHECK(x.type == bcm2835::board_type::unknown);
    CHECK(x.soc == bcm2835::soc::unknown);
  }
}

TEST_CASE("bcm2835 revision: names, compatibles and the core of each SoC") {
  CHECK(bcm2835::board_name(bcm2835::board_type::pi3_b) == "Raspberry Pi 3 Model B");
  CHECK(bcm2835::board_name(bcm2835::board_type::zero_2_w) == "Raspberry Pi Zero 2 W");
  CHECK(bcm2835::board_name(bcm2835::board_type::unknown) == "unknown board");
  CHECK(bcm2835::board_compatible(bcm2835::board_type::pi3_b) == "raspberrypi,3-model-b");
  CHECK(bcm2835::board_compatible(bcm2835::board_type::pi4_b) == "raspberrypi,4-model-b");
  CHECK(bcm2835::board_compatible(bcm2835::board_type::a).empty());
  CHECK(bcm2835::soc_compatible(bcm2835::soc::bcm2837) == "brcm,bcm2837");
  CHECK(bcm2835::soc_compatible(bcm2835::soc::unknown).empty());
  CHECK(bcm2835::soc_name(bcm2835::soc::bcm2711) == "BCM2711");
  CHECK_EQ(bcm2835::soc_core_part(bcm2835::soc::bcm2837), 0xd03u); // Cortex-A53
  CHECK_EQ(bcm2835::soc_core_part(bcm2835::soc::bcm2711), 0xd08u); // Cortex-A72
  CHECK_EQ(bcm2835::soc_core_part(bcm2835::soc::bcm2835), 0u);
}

TEST_CASE("bcm2835 revision: the running board checked against the composition's") {
  using bcm2835::board_match;
  using bcm2835::board_type;
  using bcm2835::soc;
  const auto p3 = bcm2835::decode_revision(0xa02082);
  CHECK(bcm2835::check_board(p3, board_type::pi3_b, soc::bcm2837) == board_match::same_board);
  // The Zero 2 W image on QEMU's raspi3b: the same SoC, another board.
  CHECK(bcm2835::check_board(p3, board_type::zero_2_w, soc::bcm2837) == board_match::same_soc);
  // A Pi 3 image on a Pi 4.
  CHECK(bcm2835::check_board(bcm2835::decode_revision(0xb03115), board_type::pi3_b, soc::bcm2837) ==
        board_match::other_soc);
  CHECK(bcm2835::check_board(bcm2835::decode_revision(0x00f05000u | (1u << 23)), board_type::pi3_b,
                             soc::bcm2837) == board_match::unknown);
  CHECK(bcm2835::match_name(board_match::other_soc) == "another SoC");
}
