// bcm2835 SPI0: the controller against decision 0088's SPI contract suite over the
// register model (spi0_model.hpp), and what the contract does not reach: the divider, CS
// written whole before TA, active-high chip selects and their idle level, transfers
// longer than the FIFO with the in-flight cap, the idle time between transactions, the
// setup and hold the block can give, a stall, a stray byte, the queue and abandoned
// transfers.
#include <cstdio>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/bcm2835/testing/spi0_model.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::drive;
using bcm2835::testing::spi0_model;
using spi::error;
using spi::message;
using spi::testing::recorder;

namespace {

using model_bus = spi0_model::space::bus_type;
using spi_t = bcm2835::spi0<model_bus, bcm2835::testing::vclock>;

constexpr bcm2835::spi0_config board{.core_hz = 250'000'000};

struct fixture {
  fixture() {
    m.connect(0, t0);
    m.connect(1, t1);
  }
  using controller_type = spi_t;
  fixed_buffer_pool<256, 16> pool;
  recorder t0, t1;
  spi0_model m;
  spi_t ctl{m.s.bus(), m.clock, board};
  spi_t& controller() { return ctl; }
  recorder& target(std::uint32_t cs) { return cs == 0 ? t0 : t1; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, m, std::move(t)); }
  void inject(error e, std::uint32_t after) {
    if (e == error::timeout) {
      m.stall_armed = true;
      m.stall_after = after;
    } else {
      m.extra_next = true;
    }
  }
};

static_assert(spi::controller<spi_t>);
static_assert(spi::device<spi_t::device>);

lease filled(fixture& f, std::uint32_t n, std::uint8_t first = 1) {
  lease l = f.buffer();
  auto s = l.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(first + i);
  return l;
}

template <class D>
task<void> send(D& d, lease l, message m, spi::completion& out, io::cancel_token t = {}) {
  out = co_await d.transfer(std::move(l), m, t);
}

spi::device_config at(std::uint32_t cs, std::uint32_t hz = 1'000'000) {
  return {.chip_select = cs, .max_hz = hz};
}

} // namespace

TEST_CASE("spi0: the controller passes the SPI contract over the register model") {
  for (const char* name : spi::testing::case_names) {
    fixture f;
    const auto r = spi::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.m.violations, 0u);
    CHECK_EQ(f.m.s.faults(), 0u);
  }
}

namespace {
using irq_spi_t = bcm2835::spi0<model_bus, bcm2835::testing::vclock, 8, true>;

// The fixture with an interrupt-driven controller, polled only when its line is high or a
// bound has come.
struct irq_fixture : fixture {
  using controller_type = irq_spi_t;
  irq_spi_t irq_ctl{m.s.bus(), m.clock, board};
  bcm2835::testing::line_run last;
  bool dead = false; // the line never reaches the CPU
  irq_spi_t& controller() { return irq_ctl; }
  bool run(task<void> t) {
    last = bcm2835::testing::drive_on_line(
        irq_ctl, m, [this] { return !dead && m.irq(); }, std::move(t));
    return last.done;
  }
};
} // namespace

TEST_CASE("spi0: interrupt-driven, it passes the SPI contract and releases its line") {
  for (const char* name : spi::testing::case_names) {
    irq_fixture f;
    const auto r = spi::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.m.violations, 0u);
    CHECK_EQ(f.last.stuck_high, 0u);
    CHECK(!f.m.irq());
  }
}

TEST_CASE("spi0: interrupts refill at three quarters full, and the end is one more") {
  irq_fixture f;
  auto d = f.irq_ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.bytes, 200u);
  // The start, a wake at 48, 96, 144 and 192 bytes, and DONE.
  CHECK_EQ(f.last.polls, 1u + 4u + 1u);
  // At the last byte, not at the bound: 1600 clocks of 1 us.
  CHECK_EQ(f.m.clock.t.ns, 1'600'000);
  // The write that released the chip select left neither interrupt on.
  CHECK_EQ(f.m.cs & (bcm2835::spi0_regs::cs_intd | bcm2835::spi0_regs::cs_intr), 0u);
}

TEST_CASE("spi0: its interrupts lost, a transfer the FIFO holds ends at the bound") {
  irq_fixture f;
  f.dead = true;
  auto d = f.irq_ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 40), message::exchange(40), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 40u);
  CHECK_EQ(f.last.polls, 2u);
  CHECK(f.m.clock.t.ns > 2 * 40 * 8 * 1'000);
  // Longer than the FIFO, nobody refills it: timeout at the bound, the buffer back.
  CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.buffer.size(), 200u);
  CHECK(c.transferred < 200u);
  CHECK_EQ(f.irq_ctl.timeouts(), 1u);
  // With the line back, the next transfer is whole.
  f.dead = false;
  CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("spi0: the divider is the smallest even one at or below the device's rate") {
  static_assert(bcm2835::spi0_divider(250'000'000, 1'000'000) == 250);
  static_assert(bcm2835::spi0_divider(250'000'000, 10'000'000) == 26); // 25 is odd
  static_assert(bcm2835::spi0_divider(250'000'000, 500'000'000) == 2);
  static_assert(bcm2835::spi0_divider(250'000'000, 3'815) == 65532);
  static_assert(bcm2835::spi0_divider(65536, 1) == 65536); // written as 0
  static_assert(bcm2835::spi0_divider(250'000'000, 3'814) == 0);
  fixture f;
  auto d = f.ctl.attach(at(0, 10'000'000));
  REQUIRE(d.has_value());
  CHECK_EQ(d->clock_hz(), 250'000'000u / 26);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.m.cdiv, 26u);
  auto slow = f.ctl.attach(at(1, 3'815));
  REQUIRE(slow.has_value());
  CHECK(f.run(send(*slow, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.cdiv, 65532u);
  CHECK_EQ(f.ctl.attach(at(0, 1'000)).error(), error::unsupported);
  CHECK_EQ(f.m.violations, 0u);
  // 65536 is written as 0.
  spi0_model m(65'536'000);
  recorder t;
  m.connect(0, t);
  spi_t ctl{m.s.bus(), m.clock, {.core_hz = 65'536'000}};
  auto slowest = ctl.attach(at(0, 1'000));
  REQUIRE(slowest.has_value());
  CHECK(drive(ctl, m, send(*slowest, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(m.clk_writes, 1u);
  CHECK_EQ(m.cdiv, 0u);
  CHECK_EQ(m.violations, 0u);
}

TEST_CASE("spi0: what the block cannot do is unsupported at attach") {
  fixture f;
  spi::device_config c = at(0);
  c.word_bits = 16;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c = at(0);
  c.order = spi::bit_order::lsb_first;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c = at(0);
  c.duplex = spi::duplex::half;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c = at(0); // 1 MHz: half a clock is 500 ns
  c.cs_setup_ns = 501;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c.cs_setup_ns = 500;
  c.cs_hold_ns = 500;
  CHECK(f.ctl.attach(c).has_value());
  CHECK_EQ(f.ctl.attach(at(2)).error(), error::invalid_argument);
  bcm2835::spi0<model_bus, bcm2835::testing::vclock> nocore(f.m.s.bus(), f.m.clock, {});
  CHECK_EQ(nocore.attach(at(1)).error(), error::unsupported);
}

TEST_CASE("spi0: an active-high chip select idles low from attach and is asserted high") {
  fixture f;
  spi::device_config c = at(1);
  c.cs = spi::cs_polarity::active_high;
  auto hi = f.ctl.attach(c);
  auto lo = f.ctl.attach(at(0));
  REQUIRE(hi.has_value());
  REQUIRE(lo.has_value());
  CHECK(!f.m.line(1)); // idle low as soon as it is bound
  CHECK(f.m.line(0));  // the other stays active low: idle high
  spi::completion r;
  CHECK(f.run(send(*hi, filled(f, 2), message::write(2), r)));
  CHECK(r.status.has_value());
  CHECK(f.t1.config.cs == spi::cs_polarity::active_high);
  CHECK(f.run(send(*lo, filled(f, 2), message::write(2), r)));
  CHECK(f.t0.config.cs == spi::cs_polarity::active_low);
  CHECK(!f.m.line(1) && f.m.line(0));
}

TEST_CASE("spi0: a transfer longer than the FIFO moves every byte, none lost at RXF") {
  fixture f;
  auto d = f.ctl.attach(at(0, 20'000'000));
  REQUIRE(d.has_value());
  f.t0.respond({});
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 200u);
  CHECK_EQ(f.m.bytes, 200u);
  CHECK_EQ(f.t0.selects, 1u);
  CHECK(f.m.rx.count == 0 && f.m.tx.count == 0);
  CHECK_EQ(f.m.violations, 0u);
}

TEST_CASE("spi0: a device's next transaction waits out its chip select's idle time") {
  fixture f;
  spi::device_config c = at(0);
  c.cs_idle_ns = 50'000;
  auto d = f.ctl.attach(c);
  REQUIRE(d.has_value());
  spi::completion r;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), r)));
  const auto end1 = f.m.clock.t;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), r)));
  // 8 us for the byte, after at least 50 us of idle.
  CHECK((f.m.clock.t - end1).ns >= 50'000 + 8'000);
  CHECK_EQ(f.m.transactions, 2u);
}

TEST_CASE("spi0: the cancel of a queued transfer makes poll() due") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  io::cancel_source s;
  spi::completion a, b;
  f.m.stall_armed = true; // the one in flight ends only at its bound
  f.m.stall_after = 1;
  start_detached(send(*d, filled(f, 4), message::write(4), a));
  start_detached(send(*d, filled(f, 4), message::write(4), b, s.token()));
  f.ctl.poll();
  CHECK(f.ctl.next_due() > f.m.clock.t);
  s.request_cancel();
  CHECK(f.ctl.next_due() <= f.m.clock.t);
  f.ctl.poll();
  REQUIRE(!b.status);
  CHECK_EQ(b.status.error(), error::canceled);
  CHECK(f.ctl.next_due() > f.m.clock.t); // the one in flight goes on
  bcm2835::testing::settle(f.ctl, f.m);
}

TEST_CASE("spi0: a canceled wait for one chip select's idle time does not delay another's") {
  fixture f;
  spi::device_config slow = at(0);
  slow.cs_idle_ns = 1'000'000'000;
  auto d = f.ctl.attach(slow), other = f.ctl.attach(at(1));
  REQUIRE((d.has_value() && other.has_value()));
  spi::completion r, r2, r3;
  REQUIRE(f.run(send(*d, filled(f, 1), message::write(1), r)));
  io::cancel_source s;
  start_detached(send(*d, filled(f, 1), message::write(1), r2, s.token()));
  f.ctl.poll(); // waits out chip select 0's second
  s.request_cancel();
  f.ctl.poll();
  REQUIRE(f.ctl.in_flight() == 0u);
  start_detached(send(*other, filled(f, 1), message::write(1), r3));
  CHECK(f.ctl.next_due() <= f.m.clock.t);
  bcm2835::testing::settle(f.ctl, f.m);
}

TEST_CASE("spi0: a stall is timeout at the bound with the chip select released") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  f.m.stall_armed = true;
  f.m.stall_after = 2;
  const auto t0 = f.m.clock.t;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.transferred, 2u);
  CHECK_EQ(f.ctl.timeouts(), 1u);
  CHECK(!f.t0.selected);
  // Twice 34 clocks of 1 us and the slack.
  CHECK_EQ((f.m.clock.t - t0).ns, 2 * 34 * 1'000 + time::milliseconds(2).ns);
}

TEST_CASE("spi0: a byte more than was sent is fault") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  f.m.extra_next = true;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::fault);
  CHECK(f.m.rx.empty()); // cleared on release
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("spi0: a full queue refuses at once; an abandoned transfer keeps its lease") {
  spi0_model m;
  recorder t;
  m.connect(0, t);
  bcm2835::spi0<model_bus, bcm2835::testing::vclock, 2> ctl(m.s.bus(), m.clock, board);
  fixed_buffer_pool<64, 4> pool;
  auto d = ctl.attach(at(0));
  REQUIRE(d.has_value());
  auto one = [&] {
    lease l = pool.try_acquire();
    l.append(1);
    return l;
  };
  spi::completion c1, c2, c3;
  bcm2835::testing::done_hook h3;
  {
    auto t1 = send(*d, one(), message::write(1), c1);
    t1.handle().resume();
    start_detached(send(*d, one(), message::write(1), c2));
    start_detached(send(*d, one(), message::write(1), c3), &h3);
    CHECK(h3.done);
    CHECK_EQ(c3.status.error(), error::no_buffer_space);
    c3.buffer.reset();
    ctl.poll();
  }
  CHECK_EQ(ctl.table_stats().abandoned, 1u);
  CHECK_EQ(pool.available(), 2u);
  bcm2835::testing::settle(ctl, m);
  CHECK_EQ(ctl.in_flight(), 0u);
  CHECK(c2.status.has_value());
  c2.buffer.reset();
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(t.deselects, 2u);
}
