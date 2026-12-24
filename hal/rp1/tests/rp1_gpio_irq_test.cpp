// rp1 GPIO interrupts end to end on the simulated RP1: a pin's edge or level becomes
// IO_BANK0's source, the endpoint's MSI-X vector 0 (IACK_EN), the bank's poll delivers it and
// acknowledges, and the acknowledge re-arms the vector. Also: IRQRESET per pin, an event
// during the handler, a level wait's one interrupt, cancel and give-back, spurious and stray
// interrupts, a dropped link, and polled operation.
#include "gpio_rig.hpp"

#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using gpio::edge;

namespace {

constexpr auto no_gpio_error = static_cast<gpio::error>(0xff);

// A rig with source 0 routed to line 5, an input on 4 and one on 9 (pulled down).
struct irq_rig : rig<> {
  bool routed = bank.route(msi_lines{}, 5).has_value();
  decltype(bank.take_input(0)) a = bank.take_input(4, gpio::pull::down);
  decltype(bank.take_input(0)) b = bank.take_input(9, gpio::pull::down);
  [[nodiscard]] unsigned msis() const { return fx.rp1.msis_for(0); }
  [[nodiscard]] bool ready() const { return started && routed && a && b; }
};

task<void> wait_edge_into(bank_t::pin<gpio::dynamic_index>& p, gpio::result<gpio::edge_event>& out,
                          io::cancel_token t = {}) {
  out = co_await p.wait_edge(t);
}
task<void> wait_level_into(bank_t::pin<gpio::dynamic_index>& p, bool high, gpio::result<void>& out,
                           io::cancel_token t = {}) {
  out = co_await p.wait_level(high, t);
}

} // namespace

TEST_CASE("rp1 gpio irq: an edge is an MSI on vector 0, and the acknowledge re-arms it") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  CHECK_EQ(r.gm.pcie_inte(), 1u << 4);
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 1u);
  CHECK_EQ(r.fx.rp1.msis()[0].data, 0x60u + 5); // line 5's message
  CHECK(r.fx.rp1.pcie().iack_masked(0));        // IACK_EN: masked until acknowledged
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(r.bank, wait_edge_into(*r.a, ev)));
  REQUIRE(ev.has_value());
  CHECK(ev->seen == edge::rising);
  CHECK_EQ(ev->count, 1u);
  CHECK(!r.fx.rp1.pcie().iack_masked(0)); // poll acknowledged
  CHECK(!r.gm.state(4).edge_high);        // IRQRESET cleared the latch
  CHECK(!r.fx.rp1.pcie().source(0));      // so the source dropped
  CHECK_EQ(r.msis(), 1u);                 // and no MSI came from the acknowledge
  r.gm.drive(4, false);                   // falling: not armed, no MSI
  CHECK_EQ(r.msis(), 1u);
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 2u); // re-armed: the next edge is a new MSI
  REQUIRE(drive(r.bank, wait_edge_into(*r.a, ev)));
  CHECK(ev.has_value() && ev->seen == edge::rising);
  CHECK_EQ(r.bank.stray(), 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: STATUS's two edge bits report both kinds; a burst is one observation") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::both).has_value());
  for (int i = 0; i < 3; ++i) {
    r.gm.drive(4, true);
    r.gm.drive(4, false);
  }
  CHECK_EQ(r.msis(), 1u); // masked after the first
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(r.bank, wait_edge_into(*r.a, ev)));
  REQUIRE(ev.has_value());
  CHECK(ev->seen == edge::both);
  CHECK_EQ(ev->count, 1u);
  REQUIRE(r.a->arm(edge::falling).has_value());
  r.gm.drive(4, true); // rising: latched in STATUS, but not enabled
  CHECK(!r.fx.rp1.pcie().source(0));
  r.gm.drive(4, false);
  REQUIRE(drive(r.bank, wait_edge_into(*r.a, ev)));
  CHECK(ev.has_value() && ev->seen == edge::falling); // the rising bit was filtered
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: IRQRESET clears only the pin it handles") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.gm.drive(9, true); // pin 9 latches an edge but is not armed
  r.gm.drive(4, true);
  (void)r.bank.poll();
  CHECK(!r.gm.state(4).edge_high);
  CHECK(r.gm.state(9).edge_high);
  // Arming discards what was latched before (IRQRESET first).
  REQUIRE(r.b->arm(edge::rising).has_value());
  CHECK(!r.gm.state(9).edge_high);
  CHECK(r.clean());
}

namespace {
// The hook's state: pin 9 rises once, at the first PCIE_INTS read.
struct during {
  irq_rig* owner;
  bool fired = false;
};
void raise_pin9(void* ctx) {
  auto* d = static_cast<during*>(ctx);
  if (d->fired)
    return;
  d->fired = true;
  d->owner->gm.drive(9, true);
}
} // namespace

TEST_CASE("rp1 gpio irq: an edge during the handler sends a new MSI at the acknowledge") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  REQUIRE(r.b->arm(edge::rising).has_value());
  during d{&r};
  r.gm.on_ints_read = &raise_pin9;
  r.gm.hook_ctx = &d;
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 1u);
  (void)r.bank.poll(); // handles pin 4; pin 9 rose after PCIE_INTS was read
  CHECK(d.fired);
  CHECK(r.fx.rp1.pcie().source(0));
  CHECK_EQ(r.msis(), 2u); // the acknowledge found the source high
  r.gm.on_ints_read = nullptr;
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(r.bank, wait_edge_into(*r.b, ev)));
  CHECK(ev.has_value() && ev->seen == edge::rising);
  CHECK(!r.fx.rp1.pcie().source(0));
  CHECK(r.clean());
}

namespace {
// Pin 4, armed for `armed`, makes one edge; while the poll handles it the line changes
// `before_reset` times between STATUS's read and IRQRESET, and `after_reset` times after it.
struct window_run {
  irq_rig rig;
  unsigned before_reset = 0, after_reset = 0;
  bool level = false;
  edge first = edge::none, second = edge::none; // what the first poll and the next one report
  unsigned status_reads = 0;                    // the first poll's

  void flip(unsigned times) {
    for (; times != 0; --times) {
      level = !level;
      rig.gm.drive(4, level);
    }
  }
  edge polled() {
    (void)rig.bank.poll();
    auto wait = rig.a->wait_edge();
    if (!wait.await_ready())
      return edge::none;
    const auto got = wait.await_resume();
    return got ? got->seen : edge::none;
  }
  void run(bool start_high, edge armed) {
    level = start_high;
    rig.gm.drive(4, level);
    CHECK(rig.a->arm(armed).has_value());
    rig.gm.hook_ctx = this;
    rig.gm.on_status_read = [](void* ctx, std::uint32_t) {
      auto* self = static_cast<window_run*>(ctx);
      self->flip(std::exchange(self->before_reset, 0));
    };
    rig.gm.on_irqreset = [](void* ctx, std::uint32_t) {
      auto* self = static_cast<window_run*>(ctx);
      self->flip(std::exchange(self->after_reset, 0));
    };
    flip(1);
    const unsigned reads = rig.gm.status_reads;
    first = polled();
    status_reads = rig.gm.status_reads - reads;
    second = polled();
    CHECK_EQ(polled(), edge::none);
    CHECK_EQ(rig.bank.stray(), 0u);
    CHECK_EQ(rig.bank.gone(), 0u);
    CHECK(rig.clean());
  }
};
} // namespace

TEST_CASE("rp1 gpio irq: an edge between STATUS's read and IRQRESET is delivered, once") {
  struct expected {
    unsigned before_reset, after_reset;
    bool missed_first; // the first poll reports the edge that IRQRESET cleared
    unsigned later;    // edges the next poll finds latched
  };
  for (const bool start_high : {false, true})
    for (const expected& e :
         {expected{1, 0, true, 0}, expected{0, 1, false, 1}, expected{1, 1, true, 1},
          expected{0, 2, false, 2}, expected{0, 0, false, 0}}) {
      window_run w;
      w.before_reset = e.before_reset;
      w.after_reset = e.after_reset;
      REQUIRE(w.rig.ready());
      w.run(start_high, edge::both);
      const edge away = start_high ? edge::falling : edge::rising;
      const edge back = start_high ? edge::rising : edge::falling;
      CHECK_EQ(w.first, e.missed_first ? edge::both : away);
      CHECK_EQ(w.second, e.later == 0     ? edge::none
                         : e.later == 2   ? edge::both
                         : e.missed_first ? away
                                          : back);
      CHECK_EQ(w.status_reads, 2u);
    }
}

TEST_CASE("rp1 gpio irq: a pulse between STATUS's read and IRQRESET leaves no trace") {
  window_run w;
  w.before_reset = 2;
  REQUIRE(w.rig.ready());
  w.run(false, edge::both);
  CHECK_EQ(w.first, edge::rising); // the fall and the second rise are lost
  CHECK_EQ(w.second, edge::none);
}

TEST_CASE("rp1 gpio irq: STATUS is read again only when an armed kind was not in it") {
  window_run one;
  REQUIRE(one.rig.ready());
  one.run(false, edge::rising);
  CHECK_EQ(one.first, edge::rising);
  CHECK_EQ(one.status_reads, 1u);
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::both).has_value());
  r.gm.drive(4, true);
  r.gm.drive(4, false);
  (void)r.bank.poll();
  CHECK_EQ(r.gm.status_reads, 1u);
}

TEST_CASE("rp1 gpio irq: a link that drops after IRQRESET is counted, and the edge kept") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::both).has_value());
  r.gm.drive(4, true);
  r.gm.hook_ctx = &r;
  r.gm.on_irqreset = [](void* ctx, std::uint32_t) {
    static_cast<irq_rig*>(ctx)->fx.rp1.link_down();
  };
  (void)r.bank.poll();
  CHECK_EQ(r.bank.gone(), 1u);
  auto wait = r.a->wait_edge();
  REQUIRE(wait.await_ready());
  const auto got = wait.await_resume();
  CHECK(got.has_value() && got->seen == edge::rising);
}

TEST_CASE("rp1 gpio irq: a level wait interrupts once and turns its interrupt off") {
  irq_rig r;
  REQUIRE(r.ready());
  gpio::result<void> got{std::unexpected(gpio::error::fault)};
  bool done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(wait_level_into(*r.a, true, got), &hook);
  CHECK(!done);
  CHECK_EQ(r.gm.state(4).ctrl & rp1::gpio_regs::ctrl_irq_level_high,
           rp1::gpio_regs::ctrl_irq_level_high);
  CHECK_EQ(r.gm.pcie_inte(), 1u << 4);
  (void)r.bank.poll();
  CHECK(!done); // the pin is low
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 1u);
  (void)r.bank.poll();
  CHECK(done);
  CHECK(got.has_value());
  CHECK_EQ(r.gm.state(4).ctrl & 0x0ff0'0000u, 0u); // no interrupt enabled
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  CHECK(!r.fx.rp1.pcie().source(0));
  CHECK_EQ(r.msis(), 1u); // the level stays, but sends nothing more
  (void)r.bank.poll();
  CHECK_EQ(r.msis(), 1u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a level already there completes the wait without an interrupt") {
  irq_rig r;
  REQUIRE(r.ready());
  gpio::result<void> got{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(r.bank, wait_level_into(*r.a, false, got), 1));
  CHECK(got.has_value());
  CHECK_EQ(r.gm.state(4).ctrl & 0x0ff0'0000u, 0u);
  CHECK_EQ(r.msis(), 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a level wait is canceled, refused while busy, and ended by give-back") {
  irq_rig r;
  REQUIRE(r.ready());
  io::cancel_source src;
  gpio::result<void> first{std::unexpected(gpio::error::fault)};
  gpio::result<void> second{std::unexpected(gpio::error::fault)};
  start_detached(wait_level_into(*r.a, true, first, src.token()));
  start_detached(wait_level_into(*r.a, true, second));
  CHECK_EQ(second.error_or(no_gpio_error), gpio::error::busy);
  src.request_cancel();
  (void)r.bank.poll();
  CHECK_EQ(first.error_or(no_gpio_error), gpio::error::canceled);
  CHECK_EQ(r.gm.state(4).ctrl & 0x0ff0'0000u, 0u);
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  // A token canceled before the wait completes it at once.
  gpio::result<void> early{std::unexpected(gpio::error::fault)};
  start_detached(wait_level_into(*r.a, true, early, src.token()));
  CHECK_EQ(early.error_or(no_gpio_error), gpio::error::canceled);
  // Giving the pin back ends a wait with disarmed.
  gpio::result<void> last{std::unexpected(gpio::error::fault)};
  start_detached(wait_level_into(*r.b, true, last));
  {
    auto drop = std::move(*r.b);
  }
  (void)r.bank.poll();
  CHECK_EQ(last.error_or(no_gpio_error), gpio::error::disarmed);
  CHECK_EQ(r.gm.state(9).ctrl & 0x0ff0'0000u, 0u);
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a pin given back while waited for can be waited for by its next owner") {
  irq_rig r;
  REQUIRE(r.ready());
  gpio::result<void> old{std::unexpected(gpio::error::fault)}, next = old;
  const std::uint32_t n = r.a->index().value(); // NOLINT(value-call)
  start_detached(wait_level_into(*r.a, true, old));
  {
    auto drop = std::move(*r.a);
  }
  // Off at the give-back, not at the poll that reports it.
  CHECK_EQ(r.gm.state(n).ctrl & 0x0ff0'0000u, 0u);
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  auto again = r.bank.take_input(n, gpio::pull::down);
  REQUIRE(again.has_value());
  start_detached(wait_level_into(*again, true, next));
  CHECK_EQ(next.error_or(no_gpio_error), gpio::error::fault); // not busy: it waits
  (void)r.bank.poll();
  CHECK_EQ(old.error_or(no_gpio_error), gpio::error::disarmed);
  CHECK_EQ(r.gm.pcie_inte(), 1u << n); // the old wait's end left the new one's interrupt on
  r.gm.drive(n, true);
  CHECK_EQ(r.msis(), 1u);
  (void)r.bank.poll();
  CHECK(next.has_value());
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a destroyed level waiter turns its interrupt off") {
  irq_rig r;
  REQUIRE(r.ready());
  {
    auto w = r.a->wait_level(true);
    REQUIRE(!w.await_ready());
    w.await_suspend(std::noop_coroutine()); // as a coroutine destroyed while suspended
    CHECK_EQ(r.gm.pcie_inte(), 1u << 4);
  }
  CHECK_EQ(r.gm.pcie_inte(), 0u);
  CHECK_EQ(r.gm.state(4).ctrl & 0x0ff0'0000u, 0u);
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a spurious MSI finds nothing and is acknowledged") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.fx.rp1.set_source(0, true); // the vector fires with no pin pending (6.2's overtaking IACK)
  r.fx.rp1.set_source(0, false);
  CHECK_EQ(r.msis(), 1u);
  CHECK(r.fx.rp1.pcie().iack_masked(0));
  CHECK(!r.bank.poll());
  CHECK(!r.fx.rp1.pcie().iack_masked(0));
  CHECK_EQ(r.bank.stray(), 0u);
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 2u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: disarming with an MSI unhandled still acknowledges it") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 1u);
  r.a->disarm(); // before any poll: the vector is still masked
  (void)r.bank.poll();
  CHECK(!r.fx.rp1.pcie().iack_masked(0));
  r.gm.drive(4, false);
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.gm.drive(4, true);
  CHECK_EQ(r.msis(), 2u);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a forced interrupt on an idle pin is stray, not an edge") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.gm.set_pcie_intf(1u << 4); // INTS set with STATUS holding no edge
  (void)r.bank.poll();
  CHECK_EQ(r.bank.stray(), 1u);
  CHECK(!r.a->wait_edge().await_ready()); // nothing latched
  r.gm.set_pcie_intf(0);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a dropped link delivers nothing and is counted") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.fx.rp1.link_down();
  CHECK(!r.bank.poll());
  CHECK_EQ(r.bank.gone(), 1u);
  CHECK(!r.a->wait_edge().await_ready());
  gpio::result<void> got{std::unexpected(gpio::error::canceled)};
  start_detached(wait_level_into(*r.a, true, got));
  CHECK_EQ(got.error_or(no_gpio_error), gpio::error::fault);
}

TEST_CASE("rp1 gpio irq: the poll that finds no chip ends every wait with fault") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  gpio::result<gpio::edge_event> edge_got{std::unexpected(gpio::error::busy)};
  gpio::result<void> level_got{std::unexpected(gpio::error::busy)};
  start_detached(wait_edge_into(*r.a, edge_got));
  start_detached(wait_level_into(*r.b, true, level_got));
  r.fx.rp1.link_down();
  CHECK(r.bank.poll());
  CHECK_EQ(edge_got.error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(level_got.error_or(no_gpio_error), gpio::error::fault);
  // The pin is still armed: a task that waits again sleeps until the next poll, no longer.
  edge_got = std::unexpected(gpio::error::busy);
  start_detached(wait_edge_into(*r.a, edge_got));
  CHECK_EQ(edge_got.error_or(no_gpio_error), gpio::error::busy);
  CHECK(r.bank.poll());
  CHECK_EQ(edge_got.error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(r.bank.gone(), 2u);
}

TEST_CASE("rp1 gpio irq: a disarm while the chip answers ends the wait with disarmed") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  gpio::result<gpio::edge_event> got{std::unexpected(gpio::error::busy)};
  start_detached(wait_edge_into(*r.a, got));
  r.a->disarm();
  CHECK(r.bank.poll());
  CHECK_EQ(got.error_or(no_gpio_error), gpio::error::disarmed);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: a link that drops during a poll loses no edge that poll delivered") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  REQUIRE(r.b->arm(edge::rising).has_value());
  gpio::result<gpio::edge_event> a_got{std::unexpected(gpio::error::busy)}, b_got = a_got;
  start_detached(wait_edge_into(*r.a, a_got));
  start_detached(wait_edge_into(*r.b, b_got));
  r.gm.drive(4, true);
  r.gm.drive(9, true);
  r.gm.hook_ctx = &r;
  r.gm.on_irqreset = [](void* ctx, std::uint32_t) {
    static_cast<irq_rig*>(ctx)->fx.rp1.link_down();
  };
  CHECK(r.bank.poll()); // pin 4's edge is read, then pin 9's STATUS is all ones
  CHECK(a_got.has_value() && a_got->seen == edge::rising);
  CHECK_EQ(b_got.error_or(no_gpio_error), gpio::error::fault);
}

TEST_CASE("rp1 gpio: an idle bank and its pins say whether the chip answers") {
  rig<plain_bank> r;
  REQUIRE(r.started);
  auto in = r.bank.take_input(4, gpio::pull::down);
  auto out = r.bank.take_output(9, true);
  REQUIRE(in.has_value() && out.has_value());
  CHECK(r.bank.present());
  CHECK(!in->level().value_or(true));
  r.gm.drive(4, true);
  CHECK(in->level().value_or(false));
  CHECK(out->level().value_or(false));
  r.fx.rp1.link_down();
  CHECK(in->read()); // all ones, as an open button
  CHECK_EQ(in->level().error_or(no_gpio_error), gpio::error::fault);
  CHECK_EQ(out->level().error_or(no_gpio_error), gpio::error::fault);
  CHECK(!r.bank.present());
}

TEST_CASE("rp1 gpio irq: a STATUS reading reserved bits is gone, not an edge") {
  irq_rig r;
  REQUIRE(r.ready());
  REQUIRE(r.a->arm(edge::rising).has_value());
  r.gm.drive(4, true);
  r.gm.on_ints_read = [](void* ctx) { static_cast<irq_rig*>(ctx)->fx.rp1.link_down(); };
  r.gm.hook_ctx = &r;
  (void)r.bank.poll(); // PCIE_INTS read fine, then the link dropped: STATUS is all ones
  CHECK_EQ(r.bank.gone(), 1u);
  CHECK(!r.a->wait_edge().await_ready());
}

TEST_CASE("rp1 gpio irq: unrouted, poll alone finds every event") {
  rig<> r;
  REQUIRE(r.started);
  auto a = r.bank.take_input(4, gpio::pull::down);
  REQUIRE(a.has_value());
  REQUIRE(a->arm(edge::rising).has_value());
  r.gm.drive(4, true);
  CHECK_EQ(r.fx.rp1.msi_count(), 0u);
  gpio::result<gpio::edge_event> ev{std::unexpected(gpio::error::fault)};
  REQUIRE(drive(r.bank, wait_edge_into(*a, ev)));
  CHECK(ev.has_value() && ev->seen == edge::rising);
  CHECK_EQ(r.bank.route(msi_lines{.empty = true}, 3).error_or(no_error), rp1::error::no_msi);
  CHECK(r.clean());
}

TEST_CASE("rp1 gpio irq: an idle bank's poll touches no register") {
  rig<> r;
  REQUIRE(r.started);
  const unsigned before = r.gm.ctrl_writes;
  r.fx.rp1.link_down(); // any access would count
  const unsigned gone = r.fx.rp1.gone_accesses;
  CHECK(!r.bank.poll());
  CHECK_EQ(r.fx.rp1.gone_accesses, gone);
  CHECK_EQ(r.gm.ctrl_writes, before);
}
