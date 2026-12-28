// The mini UART as a serial::receiver, on the register model.
#include <cstdio>
#include <string>
#include <vtr/bcm2835/aux_uart_receiver.hpp>
#include <vtr/bcm2835/testing/models.hpp>
#include <vtr/serial/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace b = vtr::bcm2835;
using bus = b::testing::space::bus_type;
using receiver = b::mini_uart_receiver<bus, bus>;
static_assert(vtr::serial::receiver<receiver>);

struct rig {
  static constexpr std::size_t depth = 8;
  b::testing::aux_model hw;
  receiver port{hw.aux.bus(), hw.mu.bus()};

  rig() { set_up(); }
  void set_up() {
    if (!port.init(250'000'000, 115'200))
      std::puts("no divisor");
  }
  receiver& uart() { return port; }
  void arrives_before_it_is_set_up(char c) {
    arrives(c);
    set_up();
  }
  void arrives(char c) { hw.arrives(c); }
  bool raised() { return hw.interrupts(); }
  void passes() { hw.passes(); }
  std::string out() {
    return hw.sent.substr(0, hw.sent.size() - (8 - hw.fifo_room) - (hw.on_wire ? 1 : 0));
  }
};
static_assert(vtr::serial::sender<receiver>);

struct sending_rig : rig {
  sending_rig() { hw.drains = false; }
};

} // namespace

TEST_CASE("mini uart receiver: it keeps what a serial receiver promises") {
  CHECK_EQ(vtr::serial::testing::broken_promise<rig>(), "");
}

TEST_CASE("mini uart receiver: it keeps what a serial sender promises") {
  CHECK_EQ(vtr::serial::testing::broken_sender_promise<sending_rig>(), "");
}

TEST_CASE("mini uart receiver: the zero that it makes of a BREAK is damage, at its place") {
  rig on;
  for (const char c : {'1', '\0', '5'})
    on.arrives(c);
  const auto all = vtr::serial::testing::take_all(on);
  CHECK_EQ(all.values, "15");
  CHECK_EQ(all.placed, 1u);
  CHECK(all.what == vtr::serial::flaw::damaged);
}

TEST_CASE("mini uart receiver: a loss that a sender saw first is told all the same") {
  rig on;
  for (int i = 0; i < 9; ++i)
    on.arrives('a');
  CHECK(on.port.put('x')); // it reads the register that has the flag, which clears it
  const auto all = vtr::serial::testing::take_all(on);
  CHECK_EQ(all.unplaced, 1u);
  CHECK(all.what == vtr::serial::flaw::lost);
}
