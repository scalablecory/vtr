// The UARTs: hal/arm's PL011 port on the RP2350's clk_peri against hal/arm's PL011 model
// (12.1: a PL011 r1p5), the pins, and the receiver's UART switch against the GPIO model.
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/testing/gpio_bus.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/uart.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::rp2350;
using testing::gbus;
using testing::gpio_model;
using vtr::arm::testing::pl011_model;

namespace {
struct sink {
  std::vector<std::uint8_t> got;
  bool room() const noexcept { return true; }
  void put(std::uint8_t b) noexcept { got.push_back(b); }
  void mark_break() noexcept {}
};
struct source {
  std::vector<std::uint8_t> data;
  std::size_t at = 0;
  bool get(std::uint8_t& b) noexcept {
    if (at == data.size())
      return false;
    b = data[at++];
    return true;
  }
  bool waiting() const noexcept { return false; }
};
} // namespace

// UARTCLK is clk_peri (12.1); the divisor is the PL011's (12.1.3.2: clk / (16 baud), a
// 6-bit fraction).
static_assert(vtr::arm::pl011::baud_divisor(150'000'000, 115'200)->integer == 81);
static_assert(vtr::arm::pl011::baud_divisor(150'000'000, 115'200)->fraction == 24);
static_assert(vtr::arm::pl011::baud_divisor(150'000'000, 9'600)->integer == 976);
static_assert(vtr::arm::pl011::baud_divisor(150'000'000, 921'600)->integer == 10);
// The fastest is clk_peri / 16 (12.1.1).
static_assert(vtr::arm::pl011::baud_divisor(150'000'000, 9'375'000).has_value());
static_assert(!vtr::arm::pl011::baud_divisor(150'000'000, 10'000'000).has_value());

TEST_CASE("rp2350 uart: both ports run at the receiver's and the Pi's rates from clk_peri") {
  pl011_model recv, pi_side, gnss, pi;
  recv.peer = &gnss;
  gnss.peer = &recv;
  pi_side.peer = &pi;
  pi.peer = &pi_side;
  uart<pl011_model::space::bus_type> u1(recv.bus()), u0(pi_side.bus());
  REQUIRE(u1.open(150'000'000, 115'200));
  REQUIRE(u0.open(150'000'000, 115'200));
  CHECK_EQ(recv.reg(0x024), 81u);
  CHECK_EQ(recv.reg(0x028), 24u);
  CHECK(recv.enabled());
  CHECK_EQ(recv.reg(uart_regs::dmacr), 0u); // no DMA requests
  // The receiver's NMEA in, a command out.
  for (char c : std::string_view("$GNRMC"))
    recv.receive(static_cast<std::uint8_t>(c)); // from the module's TXD
  sink in;
  source out{{'$', 'P', 'Q'}};
  const auto e = u1.service(in, out);
  CHECK_EQ(e.received, 6u);
  CHECK_EQ(in.got.size(), 6u);
  CHECK_EQ(in.got[1], 'G');
  CHECK_EQ(e.sent, 3u);
  while (!u1.drained()) {
  }
  CHECK_EQ(gnss.rx.size(), 3u);
  // The Pi's port, independently.
  REQUIRE(u0.put('x'));
  while (!u0.drained()) {
  }
  REQUIRE(pi.rx.size() == 1u);
  CHECK_EQ(pi.rx.front(), 'x');
  CHECK_EQ(recv.misuse + pi_side.misuse, 0u);
  // A rate clk_peri cannot give is refused, nothing changed.
  CHECK(!u1.open(150'000'000, 20'000'000));
  CHECK_EQ(recv.reg(0x024), 81u);
}

TEST_CASE("rp2350 uart: the pins are function 2, RX pulled up and TX driven") {
  gpio_model m;
  auto g = testing::make_gpio(m);
  REQUIRE(connect_uart(g, uart0_pins));
  REQUIRE(connect_uart(g, uart1_pins));
  for (unsigned p : {0u, 1u, 4u, 5u})
    CHECK_EQ(m.ctrl(p) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::uart));
  CHECK(m.pad(1) & gpio_regs::pad_pue);
  CHECK(m.pad(5) & gpio_regs::pad_pue);
  CHECK(m.pad(1) & gpio_regs::pad_od);
  CHECK(!(m.pad(4) & gpio_regs::pad_od));
  CHECK_EQ(testing::faults(m), 0u);
}

TEST_CASE("rp2350 uart: the receiver's switch keeps UART_SEL low and TX undriven while unpowered") {
  gpio_model m;
  auto g = testing::make_gpio(m);
  m.peripheral_out[4] = 1; // UART1's TX idles high when connected
  uart_switch<gbus> sw(g);
  sw.open();
  CHECK(!m.level[2]);
  CHECK(!m.driven(4));
  CHECK(!(m.pad(5) & gpio_regs::pad_pue)); // no pull-up into the unpowered module
  CHECK(!(m.pad(4) & gpio_regs::pad_pue));
  CHECK(!sw.give_to_pi(true)); // refused unpowered
  CHECK(!m.level[2]);
  sw.set_powered(true);
  CHECK(m.driven(4));
  CHECK_EQ(m.ctrl(4) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::uart));
  CHECK_EQ(m.ctrl(5) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::uart));
  CHECK(!m.level[2]);
  // To the Pi: TX released before UART_SEL rises.
  m.changes.clear();
  REQUIRE(sw.give_to_pi(true));
  CHECK(m.level[2]);
  CHECK(!m.driven(4));
  CHECK_EQ(m.ctrl(5) & gpio_regs::ctrl_funcsel_mask, static_cast<std::uint32_t>(function::uart));
  REQUIRE(m.changes.size() == 2u);
  CHECK_EQ(m.changes[0].pin, 4u);
  CHECK_EQ(m.changes[1].pin, 2u);
  // Back: UART_SEL falls before TX is driven.
  m.changes.clear();
  REQUIRE(sw.give_to_pi(false));
  REQUIRE(m.changes.size() == 2u);
  CHECK_EQ(m.changes[0].pin, 2u);
  CHECK_EQ(m.changes[1].pin, 4u);
  // Powered off while the Pi has it: UART_SEL low, TX and RX released.
  REQUIRE(sw.give_to_pi(true));
  sw.set_powered(false);
  CHECK(!sw.pi_has_receiver());
  CHECK(!m.level[2]);
  CHECK(!m.driven(4));
  CHECK(!(m.pad(5) & gpio_regs::pad_pue));
  CHECK_EQ(testing::faults(m), 0u);
}
