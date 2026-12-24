// rp1 GPIO: bank 0 against decision 0088's contract suite (static and run-time pins) over the
// register model (gpio_model.hpp) on the simulated RP1, and what the contract does not
// reach: the order a pin is set up in, claims and give-back, Table 4's function select, the
// pads, the overrides, VOLTAGE_SELECT, and the cost of a bank without edges. The interrupt
// path is in rp1_gpio_irq_test.cpp.
#include "gpio_rig.hpp"

#include <cstdio>
#include <vtr/gpio/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using rp1::gpio_function;

namespace {

constexpr auto no_gpio_error = static_cast<gpio::error>(0xff);

// CTRL enables a level interrupt of pin n.
bool level_interrupt_on(gmodel& m, std::uint32_t n) {
  return (m.state(n).ctrl &
          (rp1::gpio_regs::ctrl_irq_level_low | rp1::gpio_regs::ctrl_irq_level_high)) != 0;
}

// Static pins: output 17, input 4, pulled down; polled (no MSI routed).
struct static_fixture {
  rig<> rg;
  decltype(rg.bank.take_output<17>(false)) out_ = rg.bank.take_output<17>(false);
  decltype(rg.bank.take_input<4>()) in_ = rg.bank.take_input<4>(gpio::pull::down);
  using output_type = bank_t::pin<gpio::static_index<17>>;
  using input_type = bank_t::pin<gpio::static_index<4>>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return rg.gm.wire(17); }
  void drive_input(bool v) { rg.gm.drive(4, v); }
  bool level_interrupt() { return level_interrupt_on(rg.gm, 4); }
  bool run(task<void> t) { return drive(rg.bank, std::move(t)); }
  bank_t& mux() { return rg.bank; }
  bank_t& pads() { return rg.bank; }
  std::uint32_t pin_count() { return bank_t::count; }
  gpio::pad_config unsupported_pad() { return {.drive_ma = 6}; }
};

// Run-time pins: output 27 (the last), input 0; IO_BANK0's source routed to line 5, so
// every interrupt is an MSI and IACK.
struct dynamic_fixture {
  rig<> rg;
  bool routed = rg.bank.route(msi_lines{}, 5).has_value();
  decltype(rg.bank.take_output(0, false)) out_ = rg.bank.take_output(27, false);
  decltype(rg.bank.take_input(0)) in_ = rg.bank.take_input(0, gpio::pull::down);
  using output_type = bank_t::pin<gpio::dynamic_index>;
  using input_type = bank_t::pin<gpio::dynamic_index>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return rg.gm.wire(27); }
  void drive_input(bool v) { rg.gm.drive(0, v); }
  bool level_interrupt() { return level_interrupt_on(rg.gm, 0); }
  bool run(task<void> t) { return drive(rg.bank, std::move(t)); }
  bank_t& mux() { return rg.bank; }
  bank_t& pads() { return rg.bank; }
  std::uint32_t pin_count() { return bank_t::count; }
  gpio::pad_config unsupported_pad() { return {.drive_ma = 16}; }
};

static_assert(gpio::digital_input<bank_t::pin<gpio::static_index<1>>>);
static_assert(gpio::digital_output<bank_t::pin<gpio::static_index<1>>>);
static_assert(gpio::toggle_output<bank_t::pin<gpio::static_index<1>>>); // RIO's XOR alias
static_assert(gpio::toggle_output<plain_bank::pin<gpio::dynamic_index>>);
static_assert(gpio::edge_input<bank_t::pin<gpio::dynamic_index>>);
static_assert(!gpio::edge_input<plain_bank::pin<gpio::dynamic_index>>);
static_assert(gpio::level_input<bank_t::pin<gpio::dynamic_index>>);
static_assert(!gpio::level_input<plain_bank::pin<gpio::dynamic_index>>);
static_assert(gpio::pin_mux<bank_t>);
static_assert(gpio::pad_control<bank_t>);
static_assert(io::event_source<bank_t>);
static_assert(!io::event_source<plain_bank>);
// A static pin is its bank and its RIO window; a run-time one its index too.
static_assert(sizeof(bank_t::pin<gpio::static_index<9>>) == sizeof(void*) + sizeof(window));
static_assert(sizeof(bank_t::pin<gpio::dynamic_index>) >
              sizeof(bank_t::pin<gpio::static_index<9>>));
// Without edges the bank is its blocks, their windows and its claims: no latches, waiters or
// counters.
static_assert(sizeof(plain_bank) == sizeof(rp1::gpio_blocks<window>) + 3 * sizeof(window) + 8);
static_assert(sizeof(bank_t) > sizeof(plain_bank) + 28 * sizeof(gpio::edge_latch));

template <class F>
void contract(F& f, const char* name) {
  const auto r = gpio::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  gpio contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
  CHECK(f.rg.clean());
  CHECK_EQ(f.rg.gm.state(17).contention + f.rg.gm.state(27).contention, 0u);
}

} // namespace

TEST_CASE("rp1 gpio: the bank passes the GPIO contract with static pins, polled") {
  for (const char* name : gpio::testing::case_names) {
    static_fixture f;
    REQUIRE(f.rg.started);
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("rp1 gpio: the bank passes the GPIO contract with run-time pins over MSI-X") {
  for (const char* name : gpio::testing::case_names) {
    dynamic_fixture f;
    REQUIRE(f.rg.started);
    REQUIRE(f.routed);
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("rp1 gpio: an output's level and enable come before its pad and function") {
  // Pin 6 resets pulled down, pin 7 pulled up: each output's line moves once, to its level.
  rig<> rg({.pull_up_at_reset = 1u << 7});
  REQUIRE(!rg.gm.wire(6));
  REQUIRE(rg.gm.wire(7));
  auto high = rg.bank.take_output(6, true);
  auto low = rg.bank.take_output(7, false);
  REQUIRE(high.has_value());
  REQUIRE(low.has_value());
  CHECK(rg.gm.wire(6));
  CHECK(!rg.gm.wire(7));
  CHECK_EQ(rg.gm.state(6).wire_changes, 1u);
  CHECK_EQ(rg.gm.state(7).wire_changes, 1u);
  // The pad: input on, output allowed, the reset's drive, Schmitt and pull kept.
  const auto pad = rg.bank.pad(6);
  REQUIRE(pad.has_value());
  CHECK(*pad == (rp1::pad_settings{.pull = rp1::pad_pull::down}));
  CHECK_EQ(rg.gm.state(6).ctrl, 5u | 4u << 5); // SYS_RIO, F_M at reset, nothing else
  CHECK_EQ(rg.gm.rio_oe(), (1u << 6) | (1u << 7));
  // Writes and toggles go through the aliases: the neighbours keep their levels.
  high->toggle();
  CHECK(!rg.gm.wire(6));
  CHECK(!rg.gm.wire(7));
  low->write(true);
  CHECK(rg.gm.wire(7));
  CHECK(!rg.gm.wire(6));
  // Given back driving high, then taken low: RIO_OUT still holds the old high, so the
  // level must be written before the enable or the line pulses high.
  high->write(true);
  {
    auto drop = std::move(*high);
  }
  CHECK(!rg.gm.wire(6)); // undriven: the pad's pull-down
  CHECK_EQ(rg.gm.rio_out() & (1u << 6), 1u << 6);
  const unsigned before = rg.gm.state(6).wire_changes;
  auto again = rg.bank.take_output(6, false);
  REQUIRE(again.has_value());
  CHECK(!rg.gm.wire(6));
  CHECK_EQ(rg.gm.state(6).wire_changes, before);
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: an input disables its pad's output, takes its pull, and reads the line") {
  rig<> rg({.pull_up_at_reset = 1u << 3});
  auto in = rg.bank.take_input(3, gpio::pull::down);
  REQUIRE(in.has_value());
  const auto pad = rg.bank.pad(3);
  REQUIRE(pad.has_value());
  CHECK(*pad == (rp1::pad_settings{.pull = rp1::pad_pull::down, .output_disable = true}));
  CHECK_EQ(rg.gm.rio_oe(), 0u);
  CHECK(!in->read());
  rg.gm.drive(3, true);
  CHECK(in->read());
  // leave keeps the pad's pull.
  auto kept = rg.bank.take_input(9);
  REQUIRE(kept.has_value());
  CHECK(rg.bank.pad(9)->pull == rp1::pad_pull::down);
  // A pad's input disabled reads 0 whatever the line.
  REQUIRE(rg.bank.set_pad(3, {.input_enable = false, .output_disable = true}).has_value());
  CHECK(!in->read());
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: pins are claimed once and given back without driving") {
  rig<> rg;
  auto a = rg.bank.take_output<12>(true);
  REQUIRE(a.has_value());
  CHECK(rg.bank.taken(12));
  CHECK_EQ(rg.bank.take_output(12, false).error_or(no_gpio_error), gpio::error::in_use);
  CHECK_EQ(rg.bank.take_gpio(28).error_or(no_gpio_error), gpio::error::invalid_argument);
  CHECK_EQ(rg.bank.take_input(99).error_or(no_gpio_error), gpio::error::invalid_argument);
  CHECK(rg.gm.wire(12));
  auto moved = std::move(*a);
  CHECK(rg.bank.taken(12));
  {
    auto gone = std::move(moved);
  }
  CHECK(!rg.bank.taken(12));
  CHECK_EQ(rg.gm.rio_oe(), 0u); // RIO stopped driving: the pad's pull-down takes the line
  CHECK(!rg.gm.wire(12));
  CHECK(rg.bank.take_gpio(12).has_value());
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: a pad that reads all ones fails the take and frees the pin") {
  rig<> rg;
  rg.fx.rp1.link_down();
  CHECK_EQ(rg.bank.take_output(5, true).error_or(no_gpio_error), gpio::error::fault);
  CHECK(!rg.bank.taken(5));
  CHECK_EQ(rg.bank.pad(5).error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(rg.bank.function(5).error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(rg.bank.select(gpio::dynamic_index{5}, gpio_function::a0).error_or(no_gpio_error),
           gpio::error::fault);
  CHECK_EQ(rg.bank.set_overrides(5, {}).error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(rg.bank.configure_pad(gpio::dynamic_index{5}, {.drive_ma = 8}).error_or(no_gpio_error),
           gpio::error::fault);
}

TEST_CASE("rp1 gpio: every function Table 4 names is selected; its empty cells are refused") {
  rig<> rg;
  // Pin 16's a3 and a8, pin 0's a4, pin 24's a3 and pin 22's a8 are empty.
  struct cell {
    std::uint32_t pin;
    gpio_function f;
  };
  for (const cell c :
       {cell{16, gpio_function::a3}, cell{16, gpio_function::a8}, cell{0, gpio_function::a4},
        cell{24, gpio_function::a3}, cell{22, gpio_function::a8}, cell{11, gpio_function::a4},
        cell{21, gpio_function::a8}}) {
    const unsigned writes = rg.gm.ctrl_writes;
    CHECK_EQ(rg.bank.select(gpio::dynamic_index{c.pin}, c.f).error_or(no_gpio_error),
             gpio::error::unsupported);
    CHECK_EQ(rg.gm.ctrl_writes, writes);
  }
  // Values that are no FUNCSEL, and a pin past the bank.
  CHECK_EQ(
      rg.bank.select(gpio::dynamic_index{3}, static_cast<gpio_function>(9)).error_or(no_gpio_error),
      gpio::error::invalid_argument);
  CHECK_EQ(rg.bank.select(gpio::dynamic_index{3}, static_cast<gpio_function>(30))
               .error_or(no_gpio_error),
           gpio::error::invalid_argument);
  CHECK_EQ(rg.bank.select(gpio::dynamic_index{28}, gpio_function::a0).error_or(no_gpio_error),
           gpio::error::invalid_argument);
  CHECK_EQ(rg.bank.function(28).error_or(no_gpio_error), gpio::error::invalid_argument);
  // Every other cell is taken, written into FUNCSEL alone (pin 13's INOVER stays).
  unsigned taken = 0;
  REQUIRE(rg.bank.set_overrides(13, {.input = rp1::override_mode::invert}).has_value());
  for (std::uint32_t pin = 0; pin < 28; ++pin)
    for (unsigned k = 0; k <= 8; ++k) {
      const auto f = static_cast<gpio_function>(k);
      if (!rp1::has_function(pin, f))
        continue;
      ++taken;
      REQUIRE(rg.bank.select(gpio::dynamic_index{pin}, f).has_value());
      CHECK_EQ(rg.gm.state(pin).ctrl, k | 4u << 5 | (pin == 13 ? 1u << 16 : 0u));
      CHECK(*rg.bank.function(pin) == f);
    }
  CHECK_EQ(taken, 28u * 9 - 16); // Table 4's 16 empty cells
  REQUIRE(rg.bank.select(gpio::static_index<13>{}, gpio_function::a2).has_value());
  CHECK(*rg.bank.function(13) == gpio_function::a2);
  REQUIRE(rg.bank.select(gpio::dynamic_index{13}, gpio_function::null).has_value());
  CHECK(*rg.bank.function(13) == gpio_function::null);
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: configure_pad sets each field it is given and keeps the rest") {
  rig<> rg;
  using gpio::pad_config;
  REQUIRE(rg.bank
              .set_pad(8, {.pull = rp1::pad_pull::keeper,
                           .drive = rp1::pad_drive::ma2,
                           .input_enable = false,
                           .output_disable = true})
              .has_value());
  REQUIRE(rg.bank.configure_pad(gpio::dynamic_index{8}, pad_config{.pull = gpio::pull::up})
              .has_value());
  CHECK(*rg.bank.pad(8) == (rp1::pad_settings{.pull = rp1::pad_pull::up,
                                              .drive = rp1::pad_drive::ma2,
                                              .input_enable = false,
                                              .output_disable = true}));
  struct drive_case {
    std::uint8_t ma;
    rp1::pad_drive d;
  };
  for (const drive_case c :
       {drive_case{2, rp1::pad_drive::ma2}, drive_case{4, rp1::pad_drive::ma4},
        drive_case{8, rp1::pad_drive::ma8}, drive_case{12, rp1::pad_drive::ma12}}) {
    REQUIRE(
        rg.bank.configure_pad(gpio::dynamic_index{8}, pad_config{.drive_ma = c.ma}).has_value());
    CHECK(rg.bank.pad(8)->drive == c.d);
  }
  REQUIRE(rg.bank
              .configure_pad(gpio::static_index<8>{}, {.pull = gpio::pull::none,
                                                       .slew = gpio::slew::fast,
                                                       .schmitt = gpio::schmitt::off})
              .has_value());
  CHECK(*rg.bank.pad(8) == (rp1::pad_settings{.pull = rp1::pad_pull::none,
                                              .drive = rp1::pad_drive::ma12,
                                              .slew_fast = true,
                                              .schmitt = false,
                                              .input_enable = false,
                                              .output_disable = true}));
  REQUIRE(rg.bank
              .configure_pad(gpio::static_index<8>{}, {.pull = gpio::pull::down,
                                                       .slew = gpio::slew::slow,
                                                       .schmitt = gpio::schmitt::on})
              .has_value());
  CHECK(rg.bank.pad(8)->pull == rp1::pad_pull::down);
  CHECK(!rg.bank.pad(8)->slew_fast);
  CHECK(rg.bank.pad(8)->schmitt);
  // A drive the pads lack is refused whole: nothing written.
  const unsigned writes = rg.gm.pad_writes;
  for (const std::uint8_t ma : {std::uint8_t{1}, std::uint8_t{6}, std::uint8_t{16}})
    CHECK_EQ(rg.bank.configure_pad(gpio::dynamic_index{8}, {.pull = gpio::pull::up, .drive_ma = ma})
                 .error_or(no_gpio_error),
             gpio::error::unsupported);
  CHECK_EQ(rg.gm.pad_writes, writes);
  CHECK_EQ(rg.bank.set_pad(28, {}).error_or(no_gpio_error), gpio::error::invalid_argument);
  CHECK_EQ(rg.bank.pad(28).error_or(no_gpio_error), gpio::error::invalid_argument);
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: the pad word round-trips every field (Table 21)") {
  for (unsigned w = 0; w < 256; ++w)
    CHECK_EQ(rp1::pad_word(rp1::decode_pad(w)), w);
  CHECK_EQ(rp1::pad_word({}), 0x52u); // input on, 4 mA, Schmitt
}

TEST_CASE("rp1 gpio: overrides change OUTOVER, OEOVER and INOVER alone") {
  rig<> rg;
  auto p = rg.bank.take_output(20, false);
  REQUIRE(p.has_value());
  REQUIRE(rg.bank.set_overrides(20, {.output = rp1::override_mode::invert}).has_value());
  CHECK(rg.gm.wire(20));
  REQUIRE(rg.bank
              .set_overrides(20, {.output = rp1::override_mode::low,
                                  .output_enable = rp1::override_mode::high,
                                  .input = rp1::override_mode::high})
              .has_value());
  CHECK(!rg.gm.wire(20));
  CHECK_EQ(rg.gm.state(20).ctrl, 5u | 4u << 5 | 2u << 12 | 3u << 14 | 3u << 16);
  REQUIRE(rg.bank.set_overrides(20, {.output_enable = rp1::override_mode::low}).has_value());
  rg.gm.drive(20, true); // the pin no longer drives: the outside sets the line
  CHECK(p->read());
  CHECK_EQ(rg.gm.state(20).contention, 0u);
  CHECK_EQ(rg.bank.set_overrides(28, {}).error_or(no_gpio_error), gpio::error::invalid_argument);
  CHECK(rg.clean());
}

TEST_CASE("rp1 gpio: VOLTAGE_SELECT is the composition's bank voltage") {
  rig<> low({.supply_1v8 = true}, rp1::bank_voltage::v1_8);
  CHECK_EQ(low.gm.voltage_select(), 1u);
  CHECK(low.clean());
  rig<> normal;
  CHECK_EQ(normal.gm.voltage_select(), 0u);
  CHECK(normal.clean());
}

TEST_CASE("rp1 gpio: the three blocks are claimed together or not at all") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pads = c.claim(rp1::block_id::pads_bank0);
  REQUIRE(pads.has_value());
  CHECK_EQ(rp1::claim_gpio(c).error_or(no_error), rp1::error::in_use);
  CHECK(!c.claimed(rp1::block_id::io_bank0));
  CHECK(!c.claimed(rp1::block_id::sys_rio0));
  {
    auto drop = std::move(*pads);
  }
  auto blocks = rp1::claim_gpio(c);
  REQUIRE(blocks.has_value());
  CHECK(c.claimed(rp1::block_id::io_bank0));
  CHECK(c.claimed(rp1::block_id::sys_rio0));
  CHECK(c.claimed(rp1::block_id::pads_bank0));
  chip stopped;
  CHECK_EQ(rp1::claim_gpio(stopped).error_or(no_error), rp1::error::not_started);
}
