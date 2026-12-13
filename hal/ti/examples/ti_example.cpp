// The HAT's TI parts on simulated buses: the coarse and fine DAC8830s set, and the TMP117
// by the OCXO probed, configured for one-shot conversions and read.
#include "../tests/dac8830_model.hpp"
#include "../tests/tmp117_model.hpp"
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/dac8830.hpp>
#include <vtr/ti/tmp117.hpp>

namespace sb = vtr::serial_bus;
namespace d = vtr::ti::dac8830;
namespace t = vtr::ti::tmp117;

int main() {
  sb::sim::spi_controller<4> spi;
  vtr::ti::model::dac8830_model coarse_hw, fine_hw;
  (void)spi.attach(2, coarse_hw);
  (void)spi.attach(3, fine_hw);
  sb::spi_device coarse_dev(spi, {2, d::spi_mode_required, 25'000'000});
  sb::spi_device fine_dev(spi, {3, d::spi_mode_required, 25'000'000});
  d::dac coarse(coarse_dev), fine(fine_dev);
  if (!coarse.write(0x8A00) || !fine.write(0x8000))
    return 1;
  std::printf("coarse DAC %.6f V, fine DAC %.6f V\n", coarse_hw.volts(4.096), fine_hw.volts(4.096));

  sb::sim::clock clock;
  sb::sim::i2c_controller<3> i2c;
  vtr::ti::model::tmp117_model ocxo_hw(clock);
  ocxo_hw.celsius = 62.5;
  (void)i2c.attach(0x48, ocxo_hw);
  sb::i2c_device ocxo_dev(i2c, 0x48);
  t::sensor ocxo(ocxo_dev, clock);
  if (!ocxo.probe() || !ocxo.configure({t::mode::shutdown, 0, t::averaging::x8, false}))
    return 1;
  const auto v = ocxo.measure();
  if (!v)
    return 1;
  std::printf("OCXO sensor %.4f C after %llu us\n", v->celsius(),
              static_cast<unsigned long long>(clock.now_us()));
  return v->raw == 62 * 128 + 64 ? 0 : 1;
}
