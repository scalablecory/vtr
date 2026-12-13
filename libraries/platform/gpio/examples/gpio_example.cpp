// A button and an LED on a simulated bank: the LED is a static pin, the button a run-time
// one armed for falling edges (pressed pulls it low); each press toggles the LED.
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/sim.hpp>

namespace gpio = vtr::gpio;

namespace {
using bank_t = gpio::sim::bank<32>;

vtr::task<void> follow(bank_t::pin<gpio::dynamic_index>& button,
                       bank_t::pin<gpio::static_index<17>>& led, int presses) {
  for (int i = 0; i < presses; ++i) {
    auto ev = co_await button.wait_edge();
    if (!ev)
      co_return;
    led.toggle();
    std::printf("press %d: LED %s\n", i + 1, led.read() ? "on" : "off");
  }
}
} // namespace

int main() {
  bank_t bank;
  auto led = bank.take_output<17>(false);
  auto button = bank.take_input(4, gpio::pull::up);
  if (!led || !button || !button->arm(gpio::edge::falling))
    return 1;
  struct hook_t : vtr::detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  vtr::start_detached(follow(*button, *led, 3), &hook);
  for (int i = 0; i < 3; ++i) {
    bank.drive(4, false); // pressed
    bank.poll();
    bank.drive(4, true); // released
    bank.poll();
  }
  std::printf("LED is %s after three presses\n", bank.level(17) ? "on" : "off");
  return hook.done && bank.level(17) ? 0 : 1;
}
