// A knob that dims the lamp of a Raspberry Pi Pico 2, on a simulated board.
#include <cstdio>
#include <vtr/adc/volts.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pwm/pwm.hpp>

namespace pico = vtr::pico2;

// guide: dimmer
constexpr pico::parts wires(pico::adc<26>, pico::pwm<25>); // the knob, and the board's lamp

// The lamp gets as bright as the knob is turned.
vtr::task<void> follow(auto& knob, auto& lamp) {
  const auto volts = co_await vtr::adc::read_volts(knob);
  if (volts)
    (void)co_await lamp.apply(vtr::pwm::duty(1'000, *volts / vtr::adc::most_volts(knob)));
}
// guide: end

int main() {
  pico::testing::sim_pico board;
  pico::basic_computer computer(board.chip(), wires);
  auto [knob, lamp] = computer.start();
  for (const double volts : {0.0, 1.1, 3.27}) {
    board.adc.apply(26, volts);
    computer.run(follow(knob, lamp));
    std::printf("%.2f V at the knob: the lamp is on for %u %% of the time\n", volts,
                static_cast<unsigned>(lamp.current().duty_ns / 10'000));
  }
  std::printf("%u faults\n", board.faults());
}
