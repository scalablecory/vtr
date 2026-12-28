// gpio: the simulated bank against the contract suite (static and run-time pins), the
// claims, the edge latch's ownership rules (abandoned and destroyed waiters, saturation),
// the bank's faults (a stuck line, a lost interrupt, a pin without edge detection,
// refused pad options, contention), and mmio_pin over a register model.
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/gpio/testing/contract.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>

using namespace vtr;
using gpio::edge;
using gpio::edge_event;
using gpio::error;

namespace {

using bank64 = gpio::sim::bank<64>;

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

// Static pins: output 5, input 40 (the second word).
struct static_fixture {
  bank64 bank;
  decltype(bank.take_output<5>(false)) out_ = bank.take_output<5>(false);
  decltype(bank.take_input<40>()) in_ = bank.take_input<40>(gpio::pull::down);
  using output_type = bank64::pin<gpio::static_index<5>>;
  using input_type = bank64::pin<gpio::static_index<40>>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return bank.level(5); }
  void drive_input(bool v) { bank.drive(40, v); }
  bool level_interrupt() { return bank.state(40).level_watched; }
  bool run(task<void> t) { return drive(bank, std::move(t)); }
  bank64& mux() { return bank; }
  bank64& pads() { return bank; }
  std::uint32_t pin_count() { return 64; }
  gpio::pad_config unsupported_pad() { return {.drive_ma = 3}; }
};

// Run-time pins: output 63, input 0.
struct dynamic_fixture {
  bank64 bank;
  decltype(bank.take_output(0, false)) out_ = bank.take_output(63, false);
  decltype(bank.take_input(0)) in_ = bank.take_input(0, gpio::pull::down);
  using output_type = bank64::pin<gpio::dynamic_index>;
  using input_type = bank64::pin<gpio::dynamic_index>;
  output_type& output() { return *out_; }
  input_type& input() { return *in_; }
  bool output_line() { return bank.level(63); }
  void drive_input(bool v) { bank.drive(0, v); }
  bool level_interrupt() { return bank.state(0).level_watched; }
  bool run(task<void> t) { return drive(bank, std::move(t)); }
};

static_assert(gpio::digital_input<bank64::pin<gpio::static_index<1>>>);
static_assert(gpio::toggle_output<bank64::pin<gpio::static_index<1>>>);
static_assert(gpio::edge_input<bank64::pin<gpio::dynamic_index>>);
static_assert(gpio::level_input<bank64::pin<gpio::dynamic_index>>);
static_assert(gpio::pin_mux<bank64>);
static_assert(gpio::pad_control<bank64>);
static_assert(io::event_source<bank64>);
// A static pin carries only its bank; a run-time one its index too.
static_assert(sizeof(bank64::pin<gpio::static_index<9>>) == sizeof(void*));
static_assert(sizeof(bank64::pin<gpio::dynamic_index>) == 2 * sizeof(void*));

template <class F>
void contract(F& f, const char* name) {
  const auto r = gpio::testing::run_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  gpio contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

task<void> wait_into(bank64::pin<gpio::dynamic_index>& p, gpio::result<edge_event>& out) {
  out = co_await p.wait_edge();
}
task<void> level_into(bank64::pin<gpio::dynamic_index>& p, bool level, gpio::result<void>& out,
                      io::cancel_token t = {}) {
  out = co_await p.wait_level(level, t);
}
// As level_into, then waits for the other level of the same pin.
task<void> level_twice(bank64::pin<gpio::dynamic_index>& p, int& reached) {
  if (co_await p.wait_level(true))
    ++reached;
  if (co_await p.wait_level(false))
    ++reached;
}
task<void> wait_latch(gpio::edge_latch& l, gpio::result<edge_event>& out) {
  out = co_await gpio::edge_awaiter(l, {});
}

} // namespace

TEST_CASE("gpio: the simulated bank passes the contract with static pins") {
  for (const char* name : gpio::testing::case_names) {
    static_fixture f;
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("gpio: the simulated bank passes the contract with run-time pins") {
  for (const char* name : gpio::testing::case_names) {
    dynamic_fixture f;
    REQUIRE(f.out_.has_value());
    REQUIRE(f.in_.has_value());
    contract(f, name);
  }
}

TEST_CASE("gpio: claims hand each pin out once; static claims are all or nothing") {
  gpio::claims<40> c;
  CHECK(c.claim(3).has_value());
  CHECK_EQ(c.claim(3).error(), error::in_use);
  CHECK_EQ(c.claim(40).error(), error::invalid_argument);
  CHECK_EQ((c.claim_static<4, 3>().error()), error::in_use);
  CHECK(!c.taken(4)); // nothing of a refused static claim is taken
  CHECK((c.claim_static<4, 39>().has_value()));
  CHECK(c.taken(39));
  c.release(3);
  CHECK(c.claim(3).has_value());
  c.release(1000); // past the bank: ignored
}

TEST_CASE("gpio: a pin is released when its handle goes, and can be taken again") {
  bank64 b;
  {
    auto p = b.take_output<7>(true);
    REQUIRE(p.has_value());
    CHECK(b.taken(7));
    CHECK_EQ(b.take_output(7, false).error(), error::in_use);
    CHECK(b.level(7));
    auto moved = std::move(*p);
    CHECK(b.taken(7));
  }
  CHECK(!b.taken(7));
  CHECK_EQ(b.state(7).fn, gpio::sim::function::input); // released: no longer driven
  CHECK(b.take_input(7).has_value());
  CHECK_EQ(b.take_input(64).error(), error::invalid_argument);
}

TEST_CASE("gpio: a waiter destroyed while suspended leaves the latch free and its edges") {
  bank64 b;
  auto in = b.take_input(4, gpio::pull::down);
  REQUIRE(in.has_value());
  REQUIRE(in->arm(edge::rising).has_value());
  gpio::result<edge_event> ev{std::unexpected(error::fault)};
  {
    auto t = wait_into(*in, ev);
    t.handle().resume(); // suspended in wait_edge
    b.poll();
    CHECK(!t.handle().done());
  } // destroyed: abandons the wait
  b.drive(4, true);
  b.poll(); // the edge is latched with no waiter
  auto again = wait_into(*in, ev);
  CHECK(drive(b, std::move(again)));
  REQUIRE(ev.has_value());
  CHECK_EQ(ev->seen, edge::rising);
}

TEST_CASE("gpio: a latch destroyed under a suspended waiter is not touched again") {
  gpio::result<edge_event> ev{std::unexpected(error::fault)};
  auto* latch = new gpio::edge_latch;
  latch->arm(edge::rising);
  auto t = wait_latch(*latch, ev);
  t.handle().resume();
  CHECK(latch->waiting());
  delete latch; // the bank went away first (a composition error, but not a use after free)
  t = {};       // the awaiter's destructor does not reach the latch
  CHECK(!ev.has_value());
}

TEST_CASE("gpio: an edge latch ignores what it is not armed for; disarm empties it") {
  gpio::edge_latch l;
  l.arm(edge::both);
  l.deliver(edge::rising);
  l.deliver(edge::falling);
  l.deliver(edge::none);
  CHECK(l.pending());
  l.disarm();
  CHECK(!l.pending());
  l.deliver(edge::rising); // disarmed: ignored
  CHECK(!l.pending());
  l.arm(edge::rising);
  l.deliver(edge::falling); // not armed for it
  CHECK(!l.pending());
  l.deliver(edge::rising);
  CHECK(l.pending());
  l.arm(edge::both); // arming again discards what was latched
  CHECK(!l.pending());
}

TEST_CASE("gpio: a driver ends a wait with its own error, and the latch stays armed") {
  gpio::edge_latch latch;
  latch.arm(edge::rising);
  latch.end(error::fault); // nobody waits: nothing to end
  gpio::result<edge_event> ev{std::unexpected(error::busy)};
  auto t = wait_latch(latch, ev);
  t.handle().resume();
  CHECK(!latch.service()); // the end before the wait does not reach it
  latch.end(error::fault);
  CHECK(latch.service());
  CHECK_EQ(ev.error_or(error::busy), error::fault);
  CHECK_EQ(latch.armed(), edge::rising);
  latch.deliver(edge::rising); // kept for the next wait
  CHECK(latch.pending());
}

TEST_CASE("gpio: an end loses no edge that is latched, and wins over a cancel") {
  gpio::edge_latch latch;
  latch.arm(edge::rising);
  gpio::result<edge_event> ev{std::unexpected(error::busy)};
  auto t = wait_latch(latch, ev);
  t.handle().resume();
  latch.deliver(edge::rising);
  latch.end(error::fault);
  CHECK(latch.service());
  CHECK(ev.has_value() && ev->seen == edge::rising);

  io::cancel_source stop;
  gpio::edge_awaiter canceled(latch, stop.token());
  REQUIRE(!canceled.await_ready());
  canceled.await_suspend(std::noop_coroutine());
  latch.end(error::fault);
  stop.request_cancel();
  CHECK(latch.service());
  CHECK_EQ(canceled.await_resume().error_or(error::busy), error::fault);
}

TEST_CASE("gpio: an edge latched before the wait completes it without suspending") {
  gpio::edge_latch l;
  l.arm(edge::rising);
  l.deliver(edge::rising);
  l.deliver(edge::rising);
  gpio::edge_awaiter a(l, {});
  CHECK(a.await_ready());
  const auto ev = a.await_resume();
  REQUIRE(ev.has_value());
  CHECK_EQ(ev->seen, edge::rising);
  CHECK_EQ(ev->count, 2u);
  CHECK(!l.pending());
}

TEST_CASE("gpio: each pin's level wait completes on its own, several in one poll") {
  bank64 b;
  auto p0 = b.take_input(0, gpio::pull::down), p1 = b.take_input(1, gpio::pull::down),
       p2 = b.take_input(63, gpio::pull::down);
  REQUIRE((p0 && p1 && p2));
  const gpio::result<void> waiting{std::unexpected(error::fault)};
  gpio::result<void> r0 = waiting, r1 = waiting;
  int reached = 0;
  start_detached(level_into(*p0, true, r0));
  start_detached(level_into(*p1, true, r1));
  start_detached(level_twice(*p2, reached));
  CHECK(!b.poll());
  b.drive(1, true); // the middle of the three
  CHECK(b.poll());
  CHECK(r1.has_value());
  CHECK(!r0.has_value());
  CHECK_EQ(reached, 0);
  b.drive(0, true);
  b.drive(63, true);
  CHECK(b.poll()); // both, and the second wait of pin 63 begins inside its resumption
  CHECK(r0.has_value());
  CHECK_EQ(reached, 1);
  CHECK(!b.state(0).level_watched);
  CHECK(b.state(63).level_watched);
  b.drive(63, false);
  CHECK(b.poll());
  CHECK_EQ(reached, 2);
  CHECK(!b.poll());
}

TEST_CASE("gpio: a pulse gone before the poll does not complete a level wait") {
  bank64 b;
  auto in = b.take_input(5, gpio::pull::down);
  REQUIRE(in.has_value());
  gpio::result<void> got{std::unexpected(error::fault)};
  start_detached(level_into(*in, true, got));
  b.drive(5, true);
  b.drive(5, false);
  CHECK(!b.poll());
  CHECK(!got.has_value());
  b.drive(5, true);
  CHECK(b.poll());
  CHECK(got.has_value());
}

TEST_CASE("gpio: giving a pin back ends its level wait with disarmed, also a canceled one") {
  bank64 b;
  gpio::result<void> got{}, canceled{};
  io::cancel_source src;
  {
    auto in = b.take_input(6, gpio::pull::down), other = b.take_input(7, gpio::pull::down);
    REQUIRE((in && other));
    start_detached(level_into(*in, true, got));
    start_detached(level_into(*other, true, canceled, src.token()));
  }
  CHECK(!b.state(6).level_watched);
  src.request_cancel();
  CHECK(got.has_value()); // reported by the poll, not from the pin's destructor
  CHECK(b.poll());
  CHECK_EQ(got.error_or(error::fault), error::disarmed);
  CHECK_EQ(canceled.error_or(error::fault), error::disarmed);
  {
    auto third = b.take_input(7, gpio::pull::down);
    REQUIRE(third.has_value());
    src.reset();
    start_detached(level_into(*third, true, canceled, src.token()));
    b.drive(7, true); // the level comes, and the stop: the level is still there afterwards
    src.request_cancel();
    CHECK(b.poll());
    CHECK_EQ(canceled.error_or(error::fault), error::canceled);
  }
  // The pin can be waited on again by its next owner: it is at the level, so no poll is
  // needed.
  auto again = b.take_input(6, gpio::pull::up);
  REQUIRE(again.has_value());
  start_detached(level_into(*again, true, got));
  CHECK(got.has_value());
}

TEST_CASE("gpio: the next owner of a pin given back while waited for may wait before the poll") {
  for (const bool old_task_destroyed : {false, true}) {
    bank64 b;
    gpio::result<void> old{std::unexpected(error::fault)}, next = old;
    task<void> first;
    {
      auto in = b.take_input(6, gpio::pull::down);
      REQUIRE(in.has_value());
      first = level_into(*in, true, old);
      first.handle().resume();
    }
    auto again = b.take_input(6, gpio::pull::down);
    REQUIRE(again.has_value());
    start_detached(level_into(*again, true, next));
    CHECK_EQ(next.error_or(error::canceled), error::fault); // not busy: it waits
    if (old_task_destroyed) {
      first = {};
    } else {
      CHECK(b.poll());
      CHECK_EQ(old.error_or(error::fault), error::disarmed);
    }
    CHECK(b.state(6).level_watched); // the old wait's end left the new one's interrupt on
    b.drive(6, true);
    CHECK(b.poll());
    CHECK(next.has_value());
    CHECK(!b.state(6).level_watched);
    CHECK(!b.poll());
  }
}

TEST_CASE("gpio: a level waiter destroyed while suspended leaves the pin free, interrupt off") {
  bank64 b;
  auto in = b.take_input(4, gpio::pull::down), other = b.take_input(3, gpio::pull::down);
  REQUIRE((in && other));
  gpio::result<void> got{std::unexpected(error::fault)}, first = got;
  start_detached(level_into(*other, true, first)); // stays in the list behind the abandoned one
  {
    auto t = level_into(*in, true, got);
    t.handle().resume();
    CHECK(b.state(4).level_watched);
  }
  CHECK(!b.state(4).level_watched);
  b.drive(4, true);
  CHECK(!b.poll());
  CHECK(drive(b, level_into(*in, true, got)));
  CHECK(got.has_value());
  b.drive(3, true);
  CHECK(b.poll());
  CHECK(first.has_value());
}

TEST_CASE("gpio: a stuck line does not follow writes, and read-back shows it") {
  bank64 b;
  auto out = b.take_output(12, false);
  REQUIRE(out.has_value());
  b.stick(12, true);
  out->write(false);
  CHECK(out->read()); // the driver reads the line back and sees the short
  b.unstick(12);
  CHECK(!out->read());
}

TEST_CASE("gpio: a lost interrupt delays the wait until it fires; polls are bounded") {
  bank64 b;
  auto in = b.take_input(2, gpio::pull::down);
  REQUIRE(in.has_value());
  REQUIRE(in->arm(edge::rising).has_value());
  b.lose_interrupts = true;
  gpio::result<edge_event> ev{std::unexpected(error::fault)};
  auto t = wait_into(*in, ev);
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  b.drive(2, true);
  for (int i = 0; i < 50; ++i)
    b.poll();
  CHECK(!hook.done);
  CHECK_EQ(b.edges_delivered(), 0u);
  b.lose_interrupts = false;
  b.poll();
  CHECK(hook.done);
  REQUIRE(ev.has_value());
  CHECK_EQ(ev->seen, edge::rising);
}

TEST_CASE("gpio: a pin without edge detection refuses arm") {
  bank64 b;
  b.no_edges(3);
  auto in = b.take_input(3);
  REQUIRE(in.has_value());
  CHECK_EQ(in->arm(edge::rising).error(), error::unsupported);
  CHECK(in->arm(edge::none).has_value()); // disarming is always possible
}

TEST_CASE("gpio: a refused pad option changes nothing") {
  bank64 b;
  b.unsupported_pads(gpio::sim::pad_slew);
  const auto before = b.state(1);
  CHECK_EQ(
      b.configure_pad(gpio::dynamic_index{1}, {.pull = gpio::pull::up, .slew = gpio::slew::fast})
          .error(),
      error::unsupported);
  CHECK_EQ(b.state(1).pull, before.pull);
  CHECK(b.configure_pad(gpio::static_index<1>{}, {.pull = gpio::pull::up, .drive_ma = 8})
            .has_value());
  CHECK_EQ(b.state(1).pull, gpio::pull::up);
  CHECK_EQ(b.state(1).drive_ma, 8);
  CHECK(b.level(1)); // pulled up, undriven
  CHECK(b.select(gpio::dynamic_index{1}, gpio::sim::function::alt3).has_value());
  CHECK_EQ(b.state(1).fn, gpio::sim::function::alt3);
}

TEST_CASE("gpio: an output fighting an outside driver is counted") {
  bank64 b;
  auto out = b.take_output(20, true);
  REQUIRE(out.has_value());
  b.drive(20, false);
  CHECK(b.level(20)); // the output wins in the model
  CHECK_EQ(b.state(20).contention, 1u);
}

namespace {
struct bcm_layout {
  static constexpr std::uint32_t level = 0x34, set = 0x1c, clear = 0x28, stride = 4;
};
struct xor_layout {
  static constexpr std::uint32_t level = 0x34, set = 0x1c, clear = 0x28, toggle = 0x40, stride = 4;
};
using space = regs::sim_space<16>;
void add_bank(space& s) {
  for (std::uint32_t w = 0; w < 2; ++w) {
    s.add(0x1c + 4 * w, 4, regs::access::wo);
    s.add(0x28 + 4 * w, 4, regs::access::wo);
    s.add(0x34 + 4 * w, 4, regs::access::ro);
    s.add(0x40 + 4 * w, 4, regs::access::wo);
  }
}
} // namespace

TEST_CASE("gpio: mmio_pin writes its bit to the set or clear word of its bank") {
  space s;
  add_bank(s);
  gpio::mmio_pin<space::bus_type, bcm_layout, gpio::static_index<17>> a(s.bus(), {});
  gpio::mmio_pin<space::bus_type, bcm_layout, gpio::dynamic_index> b(s.bus(), {40});
  a.write(true);
  CHECK_EQ(s.peek(0x1c), 1u << 17);
  b.write(false);
  CHECK_EQ(s.peek(0x2c), 1u << 8);
  b.write(true);
  CHECK_EQ(s.peek(0x20), 1u << 8);
  s.poke(0x38, 1u << 8);
  CHECK(b.read());
  CHECK(!a.read());
  gpio::mmio_pin<space::bus_type, xor_layout, gpio::static_index<33>> t(s.bus(), {});
  t.toggle();
  CHECK_EQ(s.peek(0x44), 1u << 1);
  CHECK_EQ(s.faults(), 0u);
  static_assert(!gpio::toggle_output<decltype(a)>);
  static_assert(gpio::toggle_output<decltype(t)>);
  static_assert(gpio::digital_input<decltype(b)>);
}

TEST_CASE("gpio: bank_bit's arithmetic, constant for static pins") {
  using fsel = gpio::bank_bit<gpio::static_index<53>, 10, 3>; // GPFSEL5, pin 53
  static_assert(fsel::word({}) == 5 && fsel::shift({}) == 9 && fsel::mask({}) == 7u << 9);
  using dyn = gpio::bank_bit<gpio::dynamic_index, 10, 3>;
  CHECK_EQ(dyn::word({53}), 5u);
  CHECK_EQ(dyn::shift({53}), 9u);
  using whole = gpio::bank_bit<gpio::dynamic_index, 1, 32>;
  CHECK_EQ(whole::mask({4}), ~0u);
}

TEST_CASE("gpio: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::canceled, error::timed_out), "");
}
