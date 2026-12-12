// The Cadence UART driver against a register model written from UG1085's UART chapter:
// the control register's enable and disable pairs (disable wins), the status register's
// FIFO bits, the FIFO register. A write the block would refuse is a recorded fault.
#include <cstdint>
#include <deque>
#include <string>
#include <vtr/cadence/uart.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::cadence;
namespace u = vtr::cadence::uart_regs;

namespace {
using space = regs::sim_space<16>;
struct model {
  space s;
  std::string sent;
  std::deque<char> received;
  unsigned room = 64; // transmit FIFO space
  bool drains = true;
  std::uint32_t imr = 0, latched = 0;
  // The status latches RTRIG while the FIFO holds RXWM characters or more (RXWM 0 never).
  std::uint32_t status() {
    const auto wm = s.peek(u::rxwm::offset);
    if (wm && received.size() >= wm)
      latched |= u::int_rtrig;
    return latched;
  }
  bool irq() { return (imr & status()) != 0; }
  model() {
    s.add<u::cr>(0x128); // reset: both directions disabled (UG1085 reset value)
    s.add<u::mr>();
    s.add<u::ier>(
        0, nullptr,
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          static_cast<model*>(c)->imr |= static_cast<std::uint32_t>(w);
        },
        this);
    s.add<u::idr>(
        0, nullptr,
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          static_cast<model*>(c)->imr &= ~static_cast<std::uint32_t>(w);
        },
        this);
    s.add<u::imr>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t { return static_cast<model*>(c)->imr; },
        nullptr, this);
    s.add<u::cisr>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          return static_cast<model*>(c)->status();
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          static_cast<model*>(c)->latched &= ~static_cast<std::uint32_t>(w);
        },
        this);
    s.add<u::rxwm>(0x20);
    s.add<u::baudgen>(0x28b);
    s.add<u::bauddiv>(0xf);
    s.add<u::sr>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<model*>(c);
          std::uint64_t v = 0;
          if (m.received.empty())
            v |= 1u << 1;
          if (m.room == 0)
            v |= 1u << 4;
          return v;
        },
        nullptr, this);
    s.add(
        u::fifo::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<model*>(c);
          if (m.received.empty())
            return 0;
          const char ch = m.received.front();
          m.received.pop_front();
          return static_cast<std::uint8_t>(ch);
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          auto& m = *static_cast<model*>(c);
          if (!m.tx_enabled())
            return;
          m.sent.push_back(static_cast<char>(w & 0xff));
          if (!m.drains && m.room)
            --m.room;
        },
        this);
  }
  bool tx_enabled() const {
    const auto cr = s.peek(u::cr::offset);
    return (cr & u::txen) && !(cr & u::txdis);
  }
};
} // namespace

TEST_CASE("cadence uart: divisors for 115200 from QEMU's 100 MHz and a 50 MHz clock") {
  const auto a = uart_baud(100'000'000, 115200);
  REQUIRE(a.has_value());
  const std::uint64_t ra = 100'000'000 / (a->cd * (a->bdiv + 1ull));
  CHECK(ra > 115200 - 116 && ra < 115200 + 116); // within 0.1%
  const auto b = uart_baud(50'000'000, 115200);
  REQUIRE(b.has_value());
  CHECK(b->bdiv >= 4);
  CHECK(b->bdiv <= 254);
  CHECK(!uart_baud(100'000'000, 0));
  CHECK(!uart_baud(0, 115200));
  CHECK(!uart_baud(1000, 115200)); // the clock is too slow for any divisor
  // 864 kHz: the nearest pair (CD 1, BDIV 7) gives 108000 baud, 6.25% off.
  CHECK(!uart_baud(864'000, 115200));
  CHECK(uart_baud(864'000, 108000).has_value());
}

TEST_CASE("cadence uart: init enables both directions in 8N1 and sends") {
  model m;
  uart<space::bus_type> d(m.s.bus());
  CHECK(!d.put('x') || m.sent.empty()); // disabled at reset: nothing goes out
  REQUIRE(d.init(100'000'000, 115200));
  CHECK_EQ(m.s.peek(u::mr::offset), u::mode_8n1);
  CHECK_EQ(m.s.peek(u::cr::offset), u::rxen | u::txen);
  const auto s = uart_baud(100'000'000, 115200);
  CHECK_EQ(m.s.peek(u::baudgen::offset), s->cd);
  CHECK_EQ(m.s.peek(u::bauddiv::offset), s->bdiv);
  for (char c : std::string_view("zcu102\n"))
    CHECK(d.put(c));
  CHECK_EQ(m.sent, std::string("zcu102\n"));
  m.received = {'a'};
  CHECK_EQ(d.get(), 'a');
  CHECK_EQ(d.get(), -1);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("cadence uart: the receive interrupt rises with one character and clears once drained") {
  model m;
  uart<space::bus_type> d(m.s.bus());
  REQUIRE(d.init(100'000'000, 115200));
  CHECK_EQ(m.imr, 0u); // init leaves every interrupt off
  m.received = {'a'};
  CHECK(!m.irq());
  m.latched = 0;
  d.enable_receive_interrupt();
  CHECK_EQ(m.s.peek(u::rxwm::offset), 1u); // one character is enough (reset value 32)
  CHECK_EQ(m.imr, u::int_rtrig);
  CHECK(m.irq());
  // The handler drains, then acknowledges: the line falls.
  CHECK_EQ(d.get(), 'a');
  CHECK_EQ(d.ack(), u::int_rtrig);
  CHECK(!m.irq());
  // Acknowledging before draining leaves it raised (a level source): nothing is lost.
  m.received = {'b', 'c'};
  CHECK(d.ack() != 0);
  CHECK(m.irq());
  d.disable_interrupts();
  CHECK_EQ(m.imr, 0u);
  CHECK(!m.irq());
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("cadence uart: an unreachable rate leaves it untouched") {
  model m;
  uart<space::bus_type> d(m.s.bus());
  CHECK(!d.init(1000, 115200));
  CHECK_EQ(m.s.writes(), 0u);
}

TEST_CASE("cadence uart: a FIFO that never drains drops and counts, bounded") {
  model m;
  m.drains = false;
  m.room = 2;
  uart<space::bus_type> d(m.s.bus());
  REQUIRE(d.init(100'000'000, 115200));
  CHECK(d.put('a'));
  CHECK(d.put('b'));
  const auto reads = m.s.reads();
  CHECK(!d.put('c'));
  CHECK_EQ(d.dropped(), 1u);
  CHECK(m.s.reads() - reads <= uart_max_polls + 1);
  CHECK_EQ(m.sent, std::string("ab"));
}
