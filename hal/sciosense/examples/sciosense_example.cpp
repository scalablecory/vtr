// An AS6500 on a simulated SPI bus: started with the HAT's configuration (10 MHz REFCLK,
// 1 ps LSB), two edges captured on STOP1 and STOP2, drained on its interrupt, and turned
// into time against the reference by gpsdo's converter.
#include <cstdio>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;
namespace a = vtr::sciosense::as6500;

int main() {
  sb::sim::clock clock;
  sb::sim::spi_controller<2> spi;
  vtr::sciosense::testing::as6500_model hw(clock);
  (void)spi.attach(0, hw);
  sb::spi_device dev(spi, {0, a::spi_mode_required, 20'000'000});
  a::tdc tdc1(dev, clock);
  if (!tdc1.start({}))
    return 1;
  hw.stop(0, 10'000'000, 12'345); // GNSS PPS: 1 s after the index reset, plus 12.345 ns
  hw.stop(1, 10'000'000, 12'845); // ensemble PPS read-back, 500 ps later
  if (!hw.interrupt_low())
    return 1;
  vtr::gpsdo::converter_config cc = tdc1.converter();
  cc.coarse_per_ref = 15;
  const vtr::gpsdo::tdc_converter conv(cc);
  vtr::gpsdo::ref_time t[2]{};
  const auto rep = tdc1.drain([&](unsigned ch, vtr::gpsdo::tdc_raw x) {
    const auto r = conv.convert(x, {150'000'000 - 15, 30});
    if (r)
      t[ch - 1] = *r;
  });
  if (!rep || rep->results != 2)
    return 1;
  const double dt = vtr::gpsdo::interval(t[0], t[1]).seconds(10'000'000);
  std::printf("STOP1 at %.12f s, STOP2 %.1f ps later\n", t[0].seconds(10'000'000), dt * 1e12);
  return dt > 499e-12 && dt < 501e-12 ? 0 : 1;
}
