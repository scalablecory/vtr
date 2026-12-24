// bcm2835 AUX SPI: SPI1 and SPI2 against decision 0088's SPI contract suite over the
// register model (aux_spi_model.hpp), and what the contract does not reach: the speed
// field, AUX_ENABLES shared with the mini UART, the chip select held across FIFO entries
// (TXHOLD) and released by the last (IO), 12- and 24-bit words, the modes the block has,
// a stall, a stray word and the queue.
#include <cstdio>
#include <vtr/bcm2835/aux_spi.hpp>
#include <vtr/bcm2835/testing/aux_spi_model.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::aux_spi_model;
using bcm2835::testing::drive;
using spi::error;
using spi::message;
using spi::testing::recorder;

namespace {

using model_bus = aux_spi_model::space::bus_type;
using aux_t = bcm2835::aux_spi<model_bus, model_bus, bcm2835::testing::vclock>;

struct fixture {
  explicit fixture(unsigned which = 1)
      : m(which), ctl(m.aux.bus(), m.s.bus(), m.clock, cfg(which)) {
    m.connect(0, t0);
    m.connect(1, t1);
  }
  static bcm2835::aux_spi_config cfg(unsigned which) {
    return {.which = which, .core_hz = 250'000'000};
  }
  using controller_type = aux_t;
  fixed_buffer_pool<256, 16> pool;
  recorder t0, t1;
  aux_spi_model m;
  aux_t ctl;
  aux_t& controller() { return ctl; }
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

static_assert(spi::controller<aux_t>);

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

TEST_CASE("aux spi: SPI1 and SPI2 pass the SPI contract over the register model") {
  for (unsigned which : {1u, 2u})
    for (const char* name : spi::testing::case_names) {
      fixture f(which);
      const auto r = spi::testing::run_case(f, name);
      if (!r.ok())
        std::fprintf(stderr, "  spi contract case %s (SPI%u) failed at line %d: %s\n", r.suite_case,
                     which, r.line, r.expr);
      CHECK(r.ok());
      CHECK_EQ(f.m.violations, 0u);
      CHECK_EQ(f.m.s.faults() + f.m.aux.faults(), 0u);
    }
}

namespace {
using irq_aux_t = bcm2835::aux_spi<model_bus, model_bus, bcm2835::testing::vclock, 8, true>;

// The fixture with an interrupt-driven controller, polled only when its line is high or a
// bound has come.
struct irq_fixture : fixture {
  using controller_type = irq_aux_t;
  irq_aux_t irq_ctl{m.aux.bus(), m.s.bus(), m.clock, cfg(1)};
  bcm2835::testing::line_run last;
  bool dead = false; // the line never reaches the CPU
  irq_aux_t& controller() { return irq_ctl; }
  bool run(task<void> t) {
    last = bcm2835::testing::drive_on_line(
        irq_ctl, m, [this] { return !dead && m.irq(); }, std::move(t));
    return last.done;
  }
};
} // namespace

TEST_CASE("aux spi: interrupt-driven, it passes the SPI contract and releases its line") {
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

TEST_CASE("aux spi: interrupts refill every three words, and the end is one more") {
  irq_fixture f;
  auto d = f.irq_ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 16), message::write(16), c)));
  CHECK(c.status.has_value());
  // The start with four words, a wake for each three after, and the idle interrupt.
  CHECK_EQ(f.last.polls, 1u + 4u + 1u);
  CHECK_EQ(f.m.words, 16u);
}

TEST_CASE("aux spi: its interrupts lost, a transfer the FIFO holds ends at the bound") {
  irq_fixture f;
  f.dead = true;
  auto d = f.irq_ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 4u);
  CHECK_EQ(f.last.polls, 2u);
  CHECK(f.m.clock.t.ns > 2 * 4 * 8 * 1'000);
  // Longer than the FIFO, nobody refills it: timeout at the bound, the buffer back.
  CHECK(f.run(send(*d, filled(f, 16), message::write(16), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.buffer.size(), 16u);
  CHECK(c.transferred < 16u);
  CHECK_EQ(f.irq_ctl.timeouts(), 1u);
  // With the line back, the next transfer is whole.
  f.dead = false;
  CHECK(f.run(send(*d, filled(f, 16), message::write(16), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("aux spi: a poll that comes late finds no word lost") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  bcm2835::testing::done_hook hook;
  start_detached(send(*d, filled(f, 16), message::exchange(16), c), &hook);
  for (int i = 0; i < 20 && !hook.done; ++i) {
    f.ctl.poll();
    f.m.advance_to(f.m.clock.t + time::microseconds(50)); // six words' time
  }
  REQUIRE(hook.done);
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.violations, 0u); // a word into a full receive FIFO would be one
}

TEST_CASE("aux spi: the speed field and AUX_ENABLES") {
  static_assert(bcm2835::aux_spi_speed(250'000'000, 1'000'000) == 124);
  static_assert(bcm2835::aux_spi_speed(250'000'000, 125'000'000) == 0);
  static_assert(bcm2835::aux_spi_speed(250'000'000, 30'518) == 4095);
  static_assert(bcm2835::aux_spi_speed(250'000'000, 30'517) == -1);
  static_assert(bcm2835::aux_spi_speed(250'000'000, 3'000'000) == 41); // 2.976 MHz
  fixture one(1), two(2);
  CHECK_EQ(one.m.aux.peek(bcm2835::aux_spi_regs::enables), 3u); // the mini UART kept
  CHECK_EQ(two.m.aux.peek(bcm2835::aux_spi_regs::enables), 5u);
  auto d = one.ctl.attach(at(0, 3'000'000));
  REQUIRE(d.has_value());
  CHECK_EQ(d->clock_hz(), 250'000'000u / 84);
  CHECK_EQ(one.ctl.attach(at(1, 30'000)).error(), error::unsupported);
}

TEST_CASE("aux spi: the chip select stays asserted across entries; the last releases it") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 10), message::write_read(3, 7), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.selects, 1u); // one assertion for ten entries
  CHECK_EQ(f.t0.selects, 1u);
  CHECK_EQ(f.t0.deselects, 1u);
  CHECK_EQ(f.t0.received_count, 10u);
  CHECK_EQ(f.m.asserted, -1);
}

TEST_CASE("aux spi: words of 12 and 24 bits, and the modes it has") {
  fixture f;
  spi::device_config c = at(0);
  c.word_bits = 24;
  auto d = f.ctl.attach(c);
  REQUIRE(d.has_value());
  f.t0.respond({0xabcdef});
  lease l = f.buffer();
  auto s = l.append(4);
  s[0] = std::byte{0x56};
  s[1] = std::byte{0x34};
  s[2] = std::byte{0x12};
  s[3] = std::byte{0xff}; // above the word: not sent
  spi::completion r;
  CHECK(f.run(send(*d, std::move(l), message::exchange(4), r)));
  REQUIRE(r.status.has_value());
  CHECK(f.t0.got({0x123456}));
  CHECK(r.buffer.bytes()[0] == std::byte{0xef} && r.buffer.bytes()[3] == std::byte{0});
  // 12 bits: MSB-aligned at bit 23 in the entry, read back right-aligned.
  fixture g;
  spi::device_config c12 = at(1);
  c12.word_bits = 12;
  auto d12 = g.ctl.attach(c12);
  REQUIRE(d12.has_value());
  g.t1.respond({0xabc, 0x123});
  lease l12 = g.buffer();
  auto s12 = l12.append(4);
  s12[0] = std::byte{0x56};
  s12[1] = std::byte{0xf4}; // 0xf456: the top nibble is above the word
  s12[2] = std::byte{0x89};
  s12[3] = std::byte{0x07};
  CHECK(g.run(send(*d12, std::move(l12), message::exchange(4), r)));
  REQUIRE(r.status.has_value());
  CHECK(g.t1.got({0x456, 0x789}));
  CHECK(r.buffer.bytes()[0] == std::byte{0xbc} && r.buffer.bytes()[1] == std::byte{0x0a});
  CHECK(r.buffer.bytes()[2] == std::byte{0x23} && r.buffer.bytes()[3] == std::byte{0x01});
  CHECK_EQ(g.m.violations, 0u);
  r.buffer.reset(); // back to g's pool before g goes
  c.word_bits = 25;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c = at(1);
  c.mode = spi::mode::mode1; // CPHA: the block has none
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c.mode = spi::mode::mode2;
  CHECK(f.ctl.attach(c).has_value());
  c = at(2);
  c.cs = spi::cs_polarity::active_high;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  CHECK_EQ(f.ctl.attach(at(3)).error(), error::invalid_argument);
}

TEST_CASE("aux spi: a device's next transaction waits out its chip select's idle time") {
  fixture f;
  spi::device_config c = at(0);
  c.cs_idle_ns = 50'000;
  auto d = f.ctl.attach(c);
  REQUIRE(d.has_value());
  spi::completion r;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), r)));
  const auto end1 = f.m.clock.t;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), r)));
  CHECK(r.status.has_value());
  // 8 us for the word, after at least 50 us of idle.
  CHECK((f.m.clock.t - end1).ns >= 50'000 + 8'000);
  CHECK_EQ(f.m.selects, 2u);
}

TEST_CASE("aux spi: a set-up of a whole clock and a hold of half a clock are what it gives") {
  fixture f; // 1 MHz: a clock is 1000 ns
  spi::device_config c = at(0);
  c.cs_setup_ns = 1001;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c.cs_setup_ns = 1000;
  c.cs_hold_ns = 501;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c.cs_hold_ns = 500;
  CHECK(f.ctl.attach(c).has_value());
}

TEST_CASE("aux spi: the cancel of a queued transfer makes poll() due") {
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

TEST_CASE("aux spi: a canceled wait for a chip select's idle time does not delay another's") {
  fixture f;
  spi::device_config slow = at(0);
  slow.cs_idle_ns = 1'000'000'000;
  auto d = f.ctl.attach(slow), other = f.ctl.attach(at(1));
  REQUIRE((d.has_value() && other.has_value()));
  io::cancel_source s;
  spi::completion c, c2;
  REQUIRE(f.run(send(*d, filled(f, 1), message::write(1), c)));
  start_detached(send(*d, filled(f, 1), message::write(1), c, s.token()));
  f.ctl.poll(); // waits out chip select 0's second
  s.request_cancel();
  f.ctl.poll();
  REQUIRE(f.ctl.in_flight() == 0u);
  start_detached(send(*other, filled(f, 1), message::write(1), c2));
  CHECK(f.ctl.next_due() <= f.m.clock.t);
  bcm2835::testing::settle(f.ctl, f.m);
}

TEST_CASE("aux spi: a stall is timeout; a stray word is fault; the bus works after") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  f.m.stall_armed = true;
  f.m.stall_after = 1;
  const auto t0 = f.m.clock.t;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write(3), c)));
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.transferred, 1u);
  CHECK_EQ(f.ctl.timeouts(), 1u);
  CHECK_EQ(f.m.asserted, -1);
  CHECK_EQ((f.m.clock.t - t0).ns, 2 * 26 * 1'000 + time::milliseconds(2).ns);
  f.m.extra_next = true;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::fault);
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.violations, 0u);
}
