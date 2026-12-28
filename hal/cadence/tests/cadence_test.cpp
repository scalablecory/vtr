// The Cadence UART driver against a register model written from UG1085's UART chapter:
// the control register's enable and disable pairs (disable wins), the status register's
// FIFO bits, the FIFO register. A write the block would refuse is a recorded fault.
#include <cstdint>
#include <deque>
#include <string>
#include <vtr/cadence/uart.hpp>
#include <vtr/cadence/uart_receiver.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/serial/testing/contract.hpp>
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
  bool on_wire = false; // a character has left the FIFO and is not out yet
  // Without `drains`: the time of one character passes on the wire.
  void passes() {
    on_wire = room < depth;
    room += on_wire ? 1 : 0;
  }
  unsigned reset_reads = 3;  // a reset is over after this many reads of the control register
  unsigned resetting = 0;    // reads left of a reset under way
  bool lost_enables = false; // an enable written during a reset
  std::uint32_t imr = 0, latched = 0;
  // false: RTRIG latched while the FIFO holds RXWM characters or more (a level source,
  // as QEMU models it; RXWM 0 never). true: latched when a character arriving brings the
  // level to RXWM (UG1085's event).
  bool event = false;
  // Characters that arrive just after an SR read found the receive FIFO empty (the
  // moment between a drain's last look and what the handler does next).
  std::deque<char> arrive_after_empty;
  std::uint32_t status() {
    const auto wm = s.peek(u::rxwm::offset);
    if (!event && wm && received.size() >= wm)
      latched |= u::int_rtrig;
    return latched;
  }
  static constexpr std::size_t depth = 64;
  void arrive(char c) {
    if (received.size() == depth) {
      latched |= 1u << 5; // ROVR, until it is written back
      return;
    }
    received.push_back(c);
    const auto wm = s.peek(u::rxwm::offset);
    if (event && wm && received.size() == wm)
      latched |= u::int_rtrig;
  }
  bool irq() { return (imr & status()) != 0; }
  model() {
    // reset: both directions disabled (UG1085 reset value); RXRST and TXRST empty the
    // FIFOs (self-clearing).
    s.add(
        u::cr::offset, 4, regs::access::rw, 0x128,
        [](void* c, space::slot& sl) noexcept -> std::uint64_t {
          auto& m = *static_cast<model*>(c);
          if (m.resetting != 0)
            --m.resetting;
          else
            sl.value &= ~std::uint64_t{u::rxrst | u::txrst};
          return sl.value;
        },
        [](void* c, space::slot& sl, std::uint64_t w) noexcept {
          auto& m = *static_cast<model*>(c);
          if (w & u::rxrst)
            m.received.clear();
          if (w & u::txrst)
            m.room = 64;
          m.lost_enables |= m.resetting != 0 && (w & u::txen);
          m.resetting = w & (u::rxrst | u::txrst) ? m.reset_reads : 0;
          sl.value = w;
        },
        this);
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
          if (m.received.empty()) {
            v |= 1u << 1;
            if (!m.arrive_after_empty.empty()) {
              m.arrive(m.arrive_after_empty.front());
              m.arrive_after_empty.pop_front();
            }
          }
          if (m.room == depth)
            v |= 1u << 3;
          if (m.room == 0)
            v |= 1u << 4;
          if (m.on_wire)
            v |= 1u << 11;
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

// The UART as a serial::receiver, with RTRIG as an event or as a level.
template <bool Event>
struct receiver_rig {
  static constexpr std::size_t depth = model::depth;
  model hw;
  uart_receiver<space::bus_type> port{hw.s.bus()};

  receiver_rig() {
    hw.event = Event;
    set_up();
  }
  void set_up() { CHECK(port.init(100'000'000, 115'200)); }
  auto& uart() { return port; }
  void arrives_before_it_is_set_up(char c) {
    hw.arrive(c);
    set_up();
  }
  void arrives(char c) { hw.arrive(c); }
  void arrives_late(char c) { hw.arrive_after_empty.push_back(c); }
  void arrives_damaged(char c) {
    hw.arrive(c);
    hw.latched |= 1u << 6; // FRAME
  }
  bool raised() { return hw.irq(); }
  void passes() { hw.passes(); }
  std::string out() {
    return hw.sent.substr(0, hw.sent.size() - (depth - hw.room) - (hw.on_wire ? 1 : 0));
  }
};
static_assert(serial::receiver<uart_receiver<space::bus_type>>);
static_assert(serial::sender<uart_receiver<space::bus_type>>);
struct sending_rig : receiver_rig<true> {
  sending_rig() { hw.drains = false; }
};
} // namespace

TEST_CASE("cadence uart receiver: it keeps what a serial receiver promises") {
  CHECK_EQ(serial::testing::broken_promise<receiver_rig<true>>(), "");
  CHECK_EQ(serial::testing::broken_promise<receiver_rig<false>>(), "");
}

TEST_CASE("cadence uart receiver: it keeps what a serial sender promises") {
  CHECK_EQ(serial::testing::broken_sender_promise<sending_rig>(), "");
}

TEST_CASE("cadence uart receiver: a wrong parity is damage, and a loss beside it is told as one") {
  receiver_rig<true> on;
  on.arrives('a');
  on.hw.latched |= 1u << 7; // PARE
  auto all = serial::testing::take_all(on);
  CHECK(all.what == serial::flaw::damaged);
  CHECK_EQ(all.unplaced, 1u);
  on.arrives('b');
  on.hw.latched |= 1u << 7 | 1u << 5;
  all = serial::testing::take_all(on);
  CHECK(all.what == serial::flaw::lost);
  CHECK_EQ(all.unplaced, 1u);
}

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

TEST_CASE(
    "cadence uart: init enables only after the reset is over, and gives up on one that stays") {
  {
    model m;
    uart<space::bus_type> d(m.s.bus());
    REQUIRE(d.init(100'000'000, 115200));
    CHECK(!m.lost_enables);
    CHECK(m.tx_enabled());
  }
  model m;
  m.reset_reads = 10 * uart_max_polls;
  uart<space::bus_type> d(m.s.bus());
  CHECK(!d.init(100'000'000, 115200));
  CHECK(!m.tx_enabled());
  CHECK(m.resetting >= 8 * uart_max_polls); // bounded
}

TEST_CASE("cadence uart: init enables both directions in 8N1 and sends") {
  model m;
  uart<space::bus_type> d(m.s.bus());
  CHECK(!d.put('x') || m.sent.empty()); // disabled at reset: nothing goes out
  m.received = {'o', 'l', 'd'};         // an earlier stage's characters
  m.room = 5;                           // and its transmit FIFO, still filling
  REQUIRE(d.init(100'000'000, 115200));
  CHECK(m.received.empty()); // both FIFOs reset
  CHECK_EQ(m.room, 64u);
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
  // The handler acknowledges, then drains. A level source latches again at once while the
  // FIFO still holds the character: one later entry finds nothing, nothing is lost.
  std::string got;
  CHECK_EQ(d.receive([&](char c) { got.push_back(c); }), 1u);
  CHECK_EQ(got, std::string("a"));
  CHECK_EQ(d.receive([&](char c) { got.push_back(c); }), 0u);
  CHECK(!m.irq());
  m.received = {'b', 'c'};
  CHECK(m.irq());
  CHECK_EQ(d.receive([&](char c) { got.push_back(c); }), 2u);
  CHECK_EQ(got, std::string("abc"));
  d.disable_interrupts();
  CHECK_EQ(m.imr, 0u);
  CHECK(!m.irq());
  CHECK_EQ(m.s.faults(), 0u);
}

// P13B-6: RTRIG as UG1085 describes it, an event. A character that arrives just after
// the drain found the FIFO empty must leave an interrupt pending, not wait unseen.
TEST_CASE("cadence uart: a character arriving after the drain is not stranded (RTRIG an event)") {
  model m;
  m.event = true;
  uart<space::bus_type> d(m.s.bus());
  REQUIRE(d.init(100'000'000, 115200));
  d.enable_receive_interrupt();
  m.arrive('a');
  REQUIRE(m.irq());
  m.arrive_after_empty = {'b'};
  std::string got;
  CHECK_EQ(d.receive([&](char c) { got.push_back(c); }), 1u);
  CHECK_EQ(got, std::string("a"));
  REQUIRE(m.received.size() == 1u); // 'b' came in behind the drain
  CHECK(m.irq());                   // and is signalled
  CHECK_EQ(d.receive([&](char c) { got.push_back(c); }), 1u);
  CHECK_EQ(got, std::string("ab"));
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
  uart<space::bus_type> d(m.s.bus());
  REQUIRE(d.init(100'000'000, 115200));
  m.room = 2; // after init, whose TXRST empties the FIFO
  CHECK(d.put('a'));
  CHECK(d.put('b'));
  const auto reads = m.s.reads();
  CHECK(!d.put('c'));
  CHECK_EQ(d.dropped(), 1u);
  CHECK(m.s.reads() - reads <= uart_max_polls + 1);
  CHECK_EQ(m.sent, std::string("ab"));
}
