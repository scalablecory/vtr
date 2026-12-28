// The PL011 as a serial::receiver, on the register model: the receiver's contract with a UART as
// DDI 0183 has it and with QEMU's, and lines through serial::port.
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/arm/pl011_receiver.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/contract.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace {

namespace pl011 = vtr::arm::pl011;
using model = vtr::arm::testing::pl011_model;
using receiver = pl011::receiver<model::space::bus_type>;
static_assert(vtr::serial::receiver<receiver>);

constexpr std::uint64_t clock_hz = 48'000'000;

// QEMU's UART interrupts when a character comes into an empty FIFO, and never again for it.
template <bool Qemu>
struct rig {
  static constexpr std::size_t depth = model::depth;
  model hw;
  receiver port{hw.bus()};

  rig() {
    hw.edge_rx = Qemu;
    hw.shifts = true;
    hw.step_on_fr = false; // what is sent leaves by passes() alone
    set_up();
  }
  void set_up() {
    if (!port.open(clock_hz, 115'200))
      std::puts("not opened");
  }
  receiver& uart() { return port; }
  void arrives_before_it_is_set_up(char c) { // with the FIFOs off, as after a reset
    hw.bus().write<std::uint32_t>(pl011::cr::offset, 0);
    hw.bus().write<std::uint32_t>(pl011::lcr_h::offset, 0);
    arrives(c);
    set_up();
  }
  void arrives(char c) { hw.receive(static_cast<std::uint8_t>(c)); }
  void arrives_late(char c) { hw.arrive_on_empty.push_back(static_cast<std::uint8_t>(c)); }
  void arrives_damaged(char c) {
    hw.receive(static_cast<std::uint16_t>(static_cast<std::uint8_t>(c) | pl011::dr_fe));
  }
  void arrives_break() { hw.receive(pl011::dr_be | pl011::dr_fe); } // both flags, as 3.3.1 says
  bool raised() { return (hw.raw_status() & hw.reg(0x038)) != 0; }
  void passes() { hw.step(); }
  std::string out() { return {hw.wire.begin(), hw.wire.end() - (hw.shifting ? 1 : 0)}; }
};
static_assert(vtr::serial::sender<receiver>);

struct still_clock {
  vtr::time::instant at{};
  [[nodiscard]] vtr::time::instant now() const noexcept { return at; }
};

vtr::task<void> collect(auto& port, std::string& out) {
  std::array<char, 40> room;
  for (int i = 0; i < 2; ++i) {
    const std::string_view line = co_await port.read_line(room);
    out.append(line).append("|");
  }
}

} // namespace

TEST_CASE("pl011 receiver: it keeps what a serial receiver promises, on the TRM's UART") {
  CHECK_EQ(vtr::serial::testing::broken_promise<rig<false>>(), "");
}

TEST_CASE("pl011 receiver: it keeps what a serial receiver promises, on QEMU's UART") {
  CHECK_EQ(vtr::serial::testing::broken_promise<rig<true>>(), "");
}

TEST_CASE("pl011 receiver: it keeps what a serial sender promises, on both") {
  CHECK_EQ(vtr::serial::testing::broken_sender_promise<rig<false>>(), "");
  CHECK_EQ(vtr::serial::testing::broken_sender_promise<rig<true>>(), "");
}

TEST_CASE("pl011 receiver: a character with a wrong parity is damaged too") {
  rig<false> on;
  on.hw.receive(static_cast<std::uint16_t>('b' | pl011::dr_pe));
  const auto got = on.port.take();
  REQUIRE(got.has_value());
  CHECK(got->what == vtr::serial::flaw::damaged);
  CHECK(got->placed);
}

TEST_CASE("pl011 receiver: an overrun whose characters somebody took is told after a set-up") {
  rig<false> on;
  for (std::size_t i = 0; i < model::depth + 1; ++i)
    on.arrives('a');
  on.hw.rx.clear(); // by whoever had the UART before
  on.set_up();
  on.port.listen(true);
  const auto got = on.port.take();
  REQUIRE(got.has_value());
  CHECK(got->what == vtr::serial::flaw::lost);
  CHECK(!on.port.take().has_value());
}

TEST_CASE("pl011 receiver: a port gives the lines around a damaged one, and sends") {
  still_clock clock;
  model hw;
  vtr::serial::port<receiver> port(clock, hw.bus());
  REQUIRE(port.uart().open(clock_hz, 115'200));
  port.start();
  clock.at += vtr::serial::line_pause(115'200);
  (void)port.poll();
  std::string got;
  vtr::start_detached(collect(port, got));
  hw.type("one\r\n");
  hw.receive(static_cast<std::uint16_t>('t' | pl011::dr_fe));
  hw.type("wo\r\nthree\r\n");
  (void)port.poll();
  CHECK_EQ(got, "one|three|");
  CHECK_EQ(port.stats().damaged, 1u);
  CHECK(port.uart().put('x'));
  hw.step();
  REQUIRE(!hw.wire.empty());
  CHECK_EQ(hw.wire.front(), std::uint8_t{'x'});
}
