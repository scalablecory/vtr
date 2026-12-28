// The GPSDO HAT's clock start-up on the host, over the clock-tree register model: the
// clocks come up from the 12 MHz TCXO on XIN, then move to the 10 MHz OCXO through the
// board's XIN mux (GPIO 28, XIN_SEL). On the board the buses are regs::mmio_bus at the
// blocks' addresses (rp2350::base) and the mux is a GPIO write.
#include <cstdio>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/testing/clocks_model.hpp>

namespace m = vtr::rp2350::testing;
using namespace vtr::rp2350;

int main() {
  m::clocks_model hw;
  using bus = m::clocks_model::sp::bus_type;
  clocks<bus> c({hw.clocks.bus(), hw.xosc.bus(), hw.pll_sys.bus(), hw.pll_usb.bus(),
                 hw.resets.bus(), hw.rosc.bus()});
  if (!c.start(plan_12mhz)) {
    std::puts("rp2350 example: start failed");
    return 1;
  }
  std::printf("TCXO: XIN %u Hz, clk_sys %llu Hz, clk_usb %llu Hz\n", plan_12mhz.xin_hz,
              static_cast<unsigned long long>(hw.sys_hz()),
              static_cast<unsigned long long>(hw.usb_hz()));
  // The OCXO is warm: XIN_SEL high selects it.
  if (!c.switch_reference(plan_10mhz, [&] { hw.set_xin(10'000'000); })) {
    std::puts("rp2350 example: switch to the OCXO failed");
    return 1;
  }
  std::printf("OCXO: XIN %u Hz, clk_sys %llu Hz, clk_usb %llu Hz, glitches %u\n", plan_10mhz.xin_hz,
              static_cast<unsigned long long>(hw.sys_hz()),
              static_cast<unsigned long long>(hw.usb_hz()), hw.glitches());
  return hw.glitches() == 0 ? 0 : 1;
}
