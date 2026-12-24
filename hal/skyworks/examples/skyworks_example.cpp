// The HAT's ensemble synthesizer on a simulated I2C bus: an Si5340 brought up in the order
// the reference manual gives, its outputs enabled, then steered: +5e-8 for 2 s moves the
// 10 MHz output's phase by 100 ns (one cycle), continuously.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp>

namespace sb = vtr::serial_bus;
namespace s = vtr::skyworks::si534x;

int main() {
  sb::sim::clock clock;
  sb::sim::i2c_controller<1> i2c;
  vtr::skyworks::testing::si5340_model hw(clock);
  (void)i2c.attach(0x74, hw);
  sb::i2c_device dev(i2c, s::i2c_address(0, 0));
  s::synth syn(dev, clock);
  // A stand-in for the ClockBuilder Pro export: LVCMOS outputs, as the HAT's notes give.
  constexpr std::array<s::reg_write, 3> list{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3B}}};
  const auto id = syn.bring_up(list);
  if (!id || !syn.enable_outputs(true))
    return 1;
  std::printf("Si%04X grade %c rev %u: locked at %.1f ms\n", id->part, 'A' + id->grade,
              id->revision, static_cast<double>(clock.now_us()) / 1e3);
  auto ens = s::dco<decltype(syn)>::open(syn, 0, 1e-6);
  if (!ens)
    return 1;
  const long double p0 = hw.phase_cycles();
  const auto y = ens->set_offset(5e-8);
  if (!y)
    return 1;
  clock.advance(2'000'000);
  if (!ens->set_offset(0))
    return 1;
  const double moved = static_cast<double>(hw.phase_cycles() - p0) - 2e7;
  std::printf("offset %.3e for 2 s: the output moved %.6f cycles (%.3f ns)\n", *y, moved,
              moved * 100.0);
  return moved > 0.999 && moved < 1.001 ? 0 : 1;
}
