// bcm2835 GPIO: the bank against decision 0088's contract suite (static and run-time pins)
// over the register model (gpio_model.hpp), and what the contract does not reach: a pin's
// level written before its function, claims and give-back, GPFSEL fields, GPPUD's
// sequence, the pad groups, how a status bit becomes an edge kind, stray status bits, and
// the cost of the bank without edges.
#include <cstdio>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/testing/gpio_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::gpio_function;
using gpio::edge;

namespace {

using model_bus = bcm2835::testing::gpio_model::space::bus_type;
using bank_t = bcm2835::gpio_bank<model_bus, true>;
using level_bank = bcm2835::gpio_bank<model_bus, true, true>;
using model_t = bcm2835::testing::gpio_model;
namespace gpio_regs = bcm2835::gpio_regs;

constexpr auto no_gpio_error = static_cast<gpio::error>(0xff);

// The pin's level detector is on.
bool level_detector_on(const model_t& m, std::uint32_t n) {
  return m.enabled(gpio_regs::high, n) || m.enabled(gpio_regs::low, n);
}

template <class B>
bool drive(B& b, task<void> t, int max_polls = 1000) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  for (int i = 0; i < max_polls && !hook.done; ++i)
    b.poll();
  return hook.done;
}

// Static pins of a bank with level waits: output 17, input 40 (the second word), pulled down.
struct static_fixture {
  bcm2835::testing::gpio_model m;
  level_bank bank{m.s.bus()};
  decltype(bank.take_output<17>(false)) out_ = bank.take_output<17>(false);
  decltype(bank.take_input<40>()) in_ = bank.take_input<40>(gpio::pull::down);
  using output_type = level_bank::pin<gpio::static_index<17>>;
  using input_type = level_bank::pin<gpio::static_index<40>>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return m.wire[17]; }
  void drive_input(bool v) { m.drive(40, v); }
  bool level_interrupt() { return level_detector_on(m, 40); }
  bool run(task<void> t) { return drive(bank, std::move(t)); }
  level_bank& mux() { return bank; }
  level_bank& pads() { return bank; }
  std::uint32_t pin_count() { return bcm2835::gpio_pin_count; }
  gpio::pad_config unsupported_pad() { return {.drive_ma = 8}; }
};

// Run-time pins of a bank without level waits: output 53 (the last), input 0.
struct dynamic_fixture {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  decltype(bank.take_output(0, false)) out_ = bank.take_output(53, false);
  decltype(bank.take_input(0)) in_ = bank.take_input(0, gpio::pull::down);
  using output_type = bank_t::pin<gpio::dynamic_index>;
  using input_type = bank_t::pin<gpio::dynamic_index>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return m.wire[53]; }
  void drive_input(bool v) { m.drive(0, v); }
  bool run(task<void> t) { return drive(bank, std::move(t)); }
};

static_assert(gpio::digital_input<bank_t::pin<gpio::static_index<1>>>);
static_assert(gpio::digital_output<bank_t::pin<gpio::static_index<1>>>);
static_assert(!gpio::toggle_output<bank_t::pin<gpio::static_index<1>>>); // no toggle register
static_assert(gpio::edge_input<bank_t::pin<gpio::dynamic_index>>);
static_assert(!gpio::edge_input<bcm2835::gpio_bank<model_bus>::pin<gpio::dynamic_index>>);
static_assert(gpio::pin_mux<bank_t>);
static_assert(gpio::pad_control<bank_t>);
static_assert(io::event_source<bank_t>);
// A static pin is its bank and its bus; a run-time one its index too.
static_assert(sizeof(bank_t::pin<gpio::static_index<9>>) == 2 * sizeof(void*));
static_assert(sizeof(bank_t::pin<gpio::dynamic_index>) == 3 * sizeof(void*));
// Without edges the bank is its bus and its claims: no latches, no enable copies.
static_assert(sizeof(bcm2835::gpio_bank<model_bus>) == sizeof(model_bus) + 8);
static_assert(sizeof(bank_t) > 54 * sizeof(gpio::edge_latch));
// Without level waits it has no list of them and no copies of their enables.
static_assert(gpio::level_input<level_bank::pin<gpio::static_index<1>>>);
static_assert(!gpio::level_input<bank_t::pin<gpio::static_index<1>>>);
static_assert(sizeof(level_bank) == sizeof(bank_t) + sizeof(void*) + 16);

template <class F>
void contract(F& f, const char* name) {
  const auto r = gpio::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  gpio contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
  CHECK_EQ(f.m.s.faults(), 0u);
  CHECK_EQ(f.m.pud_violations, 0u);
}

} // namespace

TEST_CASE("bcm2835 gpio: the bank passes the GPIO contract with static pins") {
  for (const char* name : gpio::testing::case_names) {
    static_fixture f;
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("bcm2835 gpio: the bank passes the GPIO contract with run-time pins") {
  for (const char* name : gpio::testing::case_names) {
    dynamic_fixture f;
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("bcm2835 gpio: an output's level is set before its function, so the line moves once") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  m.drive(17, true); // the line is high from outside while the pin is an input
  m.release(17);     // no pull: the line keeps its level
  REQUIRE(m.wire[17]);
  m.s.poke(bcm2835::gpio_regs::rising, 1u << 17); // watch the line through the model
  m.s.poke(bcm2835::gpio_regs::falling, 1u << 17);
  auto p = bank.take_output<17>(true);
  REQUIRE(p.has_value());
  CHECK(m.wire[17]);
  CHECK(!m.status(17)); // never dropped to the output latch's reset value
  CHECK(m.function(17) == gpio_function::output);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: pins are claimed once and given back as inputs") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  {
    auto a = bank.take_output<17>(true);
    REQUIRE(a.has_value());
    CHECK(bank.take_gpio<17>().error() == gpio::error::in_use);
    CHECK(bank.take_gpio(17).error() == gpio::error::in_use);
    CHECK(bank.take_gpio(54).error() == gpio::error::invalid_argument);
    auto moved = std::move(*a); // the claim moves with the pin
    CHECK(!*a);
    CHECK(bank.taken(17));
    CHECK(m.wire[17]);
  }
  CHECK(!bank.taken(17));
  CHECK(m.function(17) == gpio_function::input); // stopped driving
  // A pin in an alternative function keeps it when given back.
  REQUIRE(bank.select(gpio::static_index<14>{}, gpio_function::alt0).has_value());
  {
    auto u = bank.take_gpio<14>();
  }
  CHECK(m.function(14) == gpio_function::alt0);
  // take_gpio leaves the pin as it is.
  auto t = bank.take_gpio(14);
  REQUIRE(t.has_value());
  CHECK(m.function(14) == gpio_function::alt0);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: the function select writes one 3-bit field and keeps its neighbours") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  const gpio_function all[] = {gpio_function::input, gpio_function::output, gpio_function::alt0,
                               gpio_function::alt1,  gpio_function::alt2,   gpio_function::alt3,
                               gpio_function::alt4,  gpio_function::alt5};
  // Every function on the pins at the edges of the GPFSEL words (9, 10, 19, 29, 30, 53).
  for (const std::uint32_t n : {0u, 9u, 10u, 19u, 29u, 30u, 49u, 53u})
    for (const auto f : all) {
      REQUIRE(bank.select(gpio::dynamic_index{n}, f).has_value());
      CHECK(m.function(n) == f);
      CHECK(*bank.function(n) == f);
    }
  CHECK(m.function(8) == gpio_function::input);
  CHECK(m.function(11) == gpio_function::input);
  CHECK(m.function(48) == gpio_function::input);
  CHECK(m.function(9) == gpio_function::alt5);
  CHECK(bank.select(gpio::dynamic_index{54}, gpio_function::alt0).error() ==
        gpio::error::invalid_argument);
  CHECK(bank.function(54).error() == gpio::error::invalid_argument);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: the pull follows GPPUD's set-up and hold; group options are refused") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  REQUIRE(bank.configure_pad(gpio::dynamic_index{40}, {.pull = gpio::pull::up}).has_value());
  CHECK_EQ(m.pull[40], bcm2835::gpio_regs::pud_up);
  CHECK(m.wire[40]);
  REQUIRE(bank.configure_pad(gpio::static_index<3>{}, {.pull = gpio::pull::down}).has_value());
  CHECK_EQ(m.pull[3], bcm2835::gpio_regs::pud_down);
  REQUIRE(bank.configure_pad(gpio::dynamic_index{40}, {.pull = gpio::pull::none}).has_value());
  CHECK_EQ(m.pull[40], bcm2835::gpio_regs::pud_off);
  CHECK_EQ(m.pulls_latched, 3u);
  CHECK_EQ(m.pud_violations, 0u);
  CHECK_EQ(m.s.peek(bcm2835::gpio_regs::pud), 0u); // released after
  CHECK_EQ(m.s.peek(bcm2835::gpio_regs::pudclk + 4), 0u);
  // Drive, slew and hysteresis are per group: refused, and nothing is written.
  const auto writes = m.s.writes();
  CHECK(
      bank.configure_pad(gpio::dynamic_index{3}, {.pull = gpio::pull::up, .drive_ma = 4}).error() ==
      gpio::error::unsupported);
  CHECK(bank.configure_pad(gpio::dynamic_index{3}, {.slew = gpio::slew::fast}).error() ==
        gpio::error::unsupported);
  CHECK(bank.configure_pad(gpio::dynamic_index{3}, {.schmitt = gpio::schmitt::on}).error() ==
        gpio::error::unsupported);
  CHECK(bank.configure_pad(gpio::dynamic_index{54}, {.pull = gpio::pull::up}).error() ==
        gpio::error::invalid_argument);
  CHECK_EQ(m.s.writes(), writes);
  CHECK_EQ(m.pull[3], bcm2835::gpio_regs::pud_down);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 pads: drive, slew and hysteresis per group, with the password") {
  bcm2835::testing::pads_model m;
  bcm2835::pads<bcm2835::testing::pads_model::space::bus_type> p{m.s.bus()};
  CHECK_EQ(bcm2835::pad_group_of(0), 0u);
  CHECK_EQ(bcm2835::pad_group_of(27), 0u);
  CHECK_EQ(bcm2835::pad_group_of(28), 1u);
  CHECK_EQ(bcm2835::pad_group_of(45), 1u);
  CHECK_EQ(bcm2835::pad_group_of(46), 2u);
  REQUIRE(p.configure(1, {.drive_ma = 16, .slew = gpio::slew::slow, .schmitt = gpio::schmitt::off})
              .has_value());
  CHECK_EQ(m.group[1], 7u); // 16 mA, slew limited, no hysteresis
  CHECK_EQ(m.group[0], 0x1bu);
  REQUIRE(p.configure(1, {.drive_ma = 2}).has_value()); // the others are left
  CHECK_EQ(m.group[1], 0u);
  REQUIRE(p.configure(2, {.slew = gpio::slew::fast, .schmitt = gpio::schmitt::on}).has_value());
  CHECK_EQ(m.group[2], 0x1bu);
  const auto s = p.settings(1);
  REQUIRE(s.has_value());
  CHECK_EQ(s->drive_ma, 2);
  CHECK(s->slew == gpio::slew::slow);
  CHECK(s->schmitt == gpio::schmitt::off);
  CHECK_EQ(p.settings(0)->drive_ma, 8);
  // Refused whole, nothing written: a group past the three, an odd or out-of-range drive,
  // a pull (per pin).
  const auto writes = m.s.writes();
  CHECK(p.configure(3, {.drive_ma = 4}).error() == gpio::error::invalid_argument);
  CHECK(p.configure(0, {.drive_ma = 3}).error() == gpio::error::unsupported);
  CHECK(p.configure(0, {.drive_ma = 18}).error() == gpio::error::unsupported);
  CHECK(p.configure(0, {.drive_ma = 1}).error() == gpio::error::unsupported);
  CHECK(p.configure(0, {.pull = gpio::pull::up, .drive_ma = 4}).error() ==
        gpio::error::unsupported);
  CHECK(p.settings(3).error() == gpio::error::invalid_argument);
  CHECK_EQ(m.s.writes(), writes);
  CHECK_EQ(m.bad_passwords, 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

namespace {
task<void> wait_into(bank_t::pin<gpio::dynamic_index>& p, gpio::result<gpio::edge_event>& out) {
  out = co_await p.wait_edge();
}
} // namespace

TEST_CASE("bcm2835 gpio: a pin armed for both edges reports the kind its level shows") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  auto in = bank.take_input(22, gpio::pull::none);
  REQUIRE(in.has_value());
  REQUIRE(in->arm(edge::both).has_value());
  CHECK(m.enabled(bcm2835::gpio_regs::rising, 22));
  CHECK(m.enabled(bcm2835::gpio_regs::falling, 22));
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  // One rise between polls: rising.
  m.drive(22, true);
  REQUIRE(drive(bank, wait_into(*in, ev)));
  CHECK(ev.has_value() && ev->seen == edge::rising && ev->count == 1);
  // One fall: falling.
  m.drive(22, false);
  REQUIRE(drive(bank, wait_into(*in, ev)));
  CHECK(ev.has_value() && ev->seen == edge::falling);
  // A pulse (two edges, the level back where it was): both.
  m.drive(22, true);
  m.drive(22, false);
  REQUIRE(drive(bank, wait_into(*in, ev)));
  CHECK(ev.has_value() && ev->seen == edge::both);
  CHECK(!m.status(22)); // acknowledged
  in->disarm();
  CHECK(!m.enabled(bcm2835::gpio_regs::rising, 22));
  CHECK(!m.enabled(bcm2835::gpio_regs::falling, 22));
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: an edge in the middle of a poll is reported once") {
  using point = model_t::point;
  struct row {
    point at;
    unsigned skip;
    edge first, second; // what the two polls report; none: nothing left for the second
  };
  // The pin rises, and falls again at each step of the poll that finds the rise: before the
  // acknowledge the fall is that poll's, after it the next one's.
  for (const row& r : {row{point::status_read, 0, edge::both, edge::none},
                       row{point::level_read, 0, edge::both, edge::none},
                       row{point::status_cleared, 0, edge::rising, edge::falling},
                       row{point::level_read, 1, edge::rising, edge::falling}}) {
    model_t m;
    bank_t bank{m.s.bus()};
    auto in = bank.take_input(22, gpio::pull::none);
    auto other = bank.take_input(21, gpio::pull::none);
    REQUIRE((in && other));
    REQUIRE(in->arm(edge::both).has_value());
    REQUIRE(other->arm(edge::both).has_value());
    const auto seen_by_poll = [&bank](bank_t::pin<gpio::dynamic_index>& p) {
      (void)bank.poll();
      gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
      auto t = wait_into(p, ev);
      t.handle().resume(); // completes at once if the poll delivered an edge
      return ev ? ev->seen : edge::none;
    };
    m.drive(22, true);
    m.drive(21, true);
    m.move_at(r.at, r.skip, 22, false);
    CHECK_EQ(seen_by_poll(*in), r.first);
    CHECK(!m.move_pending());
    CHECK_EQ(seen_by_poll(*in), r.second);
    CHECK_EQ(seen_by_poll(*in), edge::none);
    CHECK_EQ(seen_by_poll(*other), edge::rising); // the pin beside it, which did not move
    // What follows is told from the right level.
    m.drive(22, true);
    CHECK_EQ(seen_by_poll(*in), edge::rising);
    CHECK_EQ(m.s.faults(), 0u);
  }
}

TEST_CASE("bcm2835 gpio: a pin armed for one kind needs no level read") {
  model_t m;
  bank_t bank{m.s.bus()};
  auto in = bank.take_input(3, gpio::pull::none);
  REQUIRE(in.has_value());
  REQUIRE(in->arm(edge::rising).has_value());
  m.drive(3, true);
  const auto reads = m.s.reads();
  (void)bank.poll();
  CHECK_EQ(m.s.reads() - reads, 2u); // the two status words
}

// --- level waits ----------------------------------------------------------------------------

namespace {
using level_pin = level_bank::pin<gpio::dynamic_index>;
task<void> level_into(level_pin& p, bool level, gpio::result<void>& out) {
  out = co_await p.wait_level(level);
}
const gpio::result<void> waiting{std::unexpected(gpio::error::fault)};
} // namespace

TEST_CASE("bcm2835 gpio: a level wait turns its detector off before it clears the status") {
  model_t m;
  level_bank bank{m.s.bus()};
  auto high = bank.take_input(9, gpio::pull::down), low = bank.take_input(33, gpio::pull::up);
  REQUIRE((high && low));
  gpio::result<void> got_high = waiting, got_low = waiting;
  start_detached(level_into(*high, true, got_high));
  start_detached(level_into(*low, false, got_low));
  CHECK(m.enabled(gpio_regs::high, 9));
  CHECK(!m.enabled(gpio_regs::low, 9));
  CHECK(m.enabled(gpio_regs::low, 33));
  CHECK(!bank.poll()); // neither pin is there
  m.drive(9, true);
  CHECK(m.status(9)); // the interrupt
  CHECK(bank.poll());
  CHECK(got_high.has_value());
  CHECK(!got_low.has_value());
  CHECK(!m.status(9)); // the level holds, and interrupts no more
  CHECK(!level_detector_on(m, 9));
  CHECK(level_detector_on(m, 33));
  m.drive(33, false);
  CHECK(bank.poll());
  CHECK(got_low.has_value());
  CHECK(!m.status(33));
  CHECK_EQ(bank.stray(), 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: a pin at the level before its detector is on completes at the next poll") {
  model_t m;
  level_bank bank{m.s.bus()};
  auto in = bank.take_input(9, gpio::pull::down);
  REQUIRE(in.has_value());
  gpio::result<void> got = waiting;
  m.move_at(model_t::point::level_read, 0, 9, true); // just after wait_level looked
  start_detached(level_into(*in, true, got));
  CHECK(!got.has_value());
  CHECK(m.status(9));
  CHECK(bank.poll());
  CHECK(got.has_value());
  CHECK(!m.status(9));
}

TEST_CASE("bcm2835 gpio: a pulse gone before the poll leaves the level wait waiting") {
  model_t m;
  level_bank bank{m.s.bus()};
  auto in = bank.take_input(9, gpio::pull::down);
  REQUIRE(in.has_value());
  gpio::result<void> got = waiting;
  start_detached(level_into(*in, true, got));
  m.drive(9, true);
  m.drive(9, false);
  CHECK(!bank.poll());
  CHECK(!got.has_value());
  CHECK(!m.status(9));
  CHECK(level_detector_on(m, 9));
  m.drive(9, true);
  CHECK(bank.poll());
  CHECK(got.has_value());
  CHECK_EQ(bank.stray(), 0u);
}

TEST_CASE("bcm2835 gpio: a pin waits for edges or for a level, not both") {
  model_t m;
  level_bank bank{m.s.bus()};
  auto in = bank.take_input(9, gpio::pull::down), other = bank.take_input(10, gpio::pull::down);
  REQUIRE((in && other));
  gpio::result<void> got = waiting;
  REQUIRE(other->arm(edge::rising).has_value());
  for (const edge kind : {edge::rising, edge::falling}) {
    REQUIRE(in->arm(kind).has_value());
    REQUIRE(drive(bank, level_into(*in, true, got), 1));
    CHECK_EQ(got.error_or(no_gpio_error), gpio::error::unsupported);
  }
  CHECK(!level_detector_on(m, 9));
  in->disarm();
  start_detached(level_into(*in, true, got));
  CHECK_EQ(in->arm(edge::falling).error_or(no_gpio_error), gpio::error::unsupported);
  CHECK(!m.enabled(gpio_regs::falling, 9));
  CHECK(level_detector_on(m, 9)); // the refused arm left the wait alone, as does a disarm
  in->disarm();
  m.drive(9, true);
  CHECK(bank.poll());
  CHECK(got.has_value());
  CHECK(in->arm(edge::falling).has_value());
}

TEST_CASE("bcm2835 gpio: a level wait ends with its pin or its task, its detector off") {
  model_t m;
  level_bank bank{m.s.bus()};
  gpio::result<void> got{};
  {
    auto in = bank.take_input(9, gpio::pull::down);
    REQUIRE(in.has_value());
    start_detached(level_into(*in, true, got));
  }
  CHECK(!level_detector_on(m, 9));
  CHECK(bank.poll());
  CHECK_EQ(got.error_or(no_gpio_error), gpio::error::disarmed);
  auto in = bank.take_input(9, gpio::pull::down);
  REQUIRE(in.has_value());
  {
    auto t = level_into(*in, true, got);
    t.handle().resume();
    CHECK(level_detector_on(m, 9));
    m.drive(9, true);
    CHECK(m.status(9));
  }
  CHECK(!level_detector_on(m, 9));
  CHECK(!m.status(9)); // nothing left for the next poll to count as stray
  CHECK(!bank.poll());
  CHECK_EQ(bank.stray(), 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: a pin given back while waited for can be waited for by its next owner") {
  model_t m;
  level_bank bank{m.s.bus()};
  gpio::result<void> old = waiting, next = waiting;
  {
    auto in = bank.take_input(9, gpio::pull::down);
    REQUIRE(in.has_value());
    start_detached(level_into(*in, true, old));
  }
  auto in = bank.take_input(9, gpio::pull::down);
  REQUIRE(in.has_value());
  start_detached(level_into(*in, true, next)); // before the poll that reports the old wait
  CHECK_EQ(next.error_or(no_gpio_error), gpio::error::fault); // not busy: it waits
  CHECK(bank.poll());
  CHECK_EQ(old.error_or(no_gpio_error), gpio::error::disarmed);
  CHECK(level_detector_on(m, 9)); // the old wait's end left the new one's detector on
  m.drive(9, true);
  CHECK(bank.poll());
  CHECK(next.has_value());
  CHECK(!level_detector_on(m, 9));
  CHECK_EQ(bank.stray(), 0u);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: a status bit nobody armed is cleared and counted") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  auto in = bank.take_input(5);
  REQUIRE(in.has_value());
  REQUIRE(in->arm(edge::rising).has_value());
  m.s.raise(bcm2835::gpio_regs::event + 4, 1u << 3); // pin 35, armed by someone else
  m.s.raise(bcm2835::gpio_regs::event, 1u << 9);     // pin 9
  CHECK(!bank.poll());
  CHECK_EQ(bank.stray(), 2u);
  CHECK(!m.status(35));
  CHECK(!m.status(9));
  // An edge on the armed pin is not taken for a stray one.
  m.drive(5, true);
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(bank, wait_into(*in, ev)));
  CHECK(ev.has_value() && ev->seen == edge::rising);
  CHECK_EQ(bank.stray(), 2u);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("bcm2835 gpio: a detector nobody owns is turned off, so it cannot hold the line") {
  // Each of the six detectors, left on for pin 9 (and 41, the second word) by firmware.
  for (const std::uint32_t enable :
       {gpio_regs::rising, gpio_regs::falling, gpio_regs::high, gpio_regs::low,
        gpio_regs::async_rising, gpio_regs::async_falling}) {
    model_t m;
    bank_t bank{m.s.bus()};
    for (const std::uint32_t n : {9u, 41u}) {
      auto regs = m.s.bus(); // as firmware's own store, so the model sees it
      const std::uint32_t at = enable + (n / 32) * 4, bit = 1u << (n % 32);
      const bool rises = enable != gpio_regs::falling && enable != gpio_regs::low &&
                         enable != gpio_regs::async_falling;
      m.drive(n, !rises);
      regs.template write<std::uint32_t>(at, bit | 2u); // bit 1: a pin that stays quiet
      m.drive(n, rises);
      REQUIRE(m.status(n));
      const auto counted = bank.stray();
      CHECK(!bank.poll());
      CHECK_EQ(bank.stray(), counted + (enable == gpio_regs::low ? 2u : 1u));
      CHECK(!m.status(n));
      CHECK_EQ(m.s.peek(at), enable == gpio_regs::low ? 0u : 2u); // only the pins that fired
      CHECK(!bank.poll());
      CHECK_EQ(bank.stray(), counted + (enable == gpio_regs::low ? 2u : 1u));
    }
    CHECK_EQ(m.s.faults(), 0u);
  }
}

TEST_CASE("bcm2835 gpio: a pin armed over a detector firmware left on reports its own edges only") {
  for (const std::uint32_t enable :
       {gpio_regs::high, gpio_regs::low, gpio_regs::async_rising, gpio_regs::async_falling}) {
    model_t m;
    bank_t bank{m.s.bus()};
    m.s.bus().template write<std::uint32_t>(enable, 1u << 5);
    auto in = bank.take_input(5, gpio::pull::down);
    REQUIRE(in.has_value());
    const bool fires_high = enable == gpio_regs::high || enable == gpio_regs::async_rising;
    m.drive(5, !fires_high);
    REQUIRE(in->arm(fires_high ? edge::falling : edge::rising).has_value());
    CHECK(!m.enabled(enable, 5));
    m.drive(5, fires_high); // the edge the pin is not armed for
    CHECK(!m.status(5));
    CHECK(!bank.poll());
    gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
    auto t = wait_into(*in, ev);
    t.handle().resume();
    CHECK(!ev.has_value());
    CHECK(!t.handle().done());
    CHECK_EQ(bank.stray(), 0u);
    CHECK_EQ(m.s.faults(), 0u);
  }
}

TEST_CASE("bcm2835 gpio: giving back an armed pin disarms it and clears its status") {
  bcm2835::testing::gpio_model m;
  bank_t bank{m.s.bus()};
  {
    auto in = bank.take_input(30);
    REQUIRE(in.has_value());
    REQUIRE(in->arm(edge::falling).has_value());
    m.drive(30, true);
    m.drive(30, false);
    CHECK(m.status(30));
  }
  CHECK(!m.enabled(bcm2835::gpio_regs::falling, 30));
  CHECK(!m.status(30));
  CHECK(!bank.poll());
  CHECK_EQ(bank.stray(), 0u);
}
