// Compile-fail tests (gpio_refused_*): each case must not compile; case 0, the allowed
// uses, must.
#include <cstdint>
#include <vtr/gpio/gpio.hpp>

using namespace vtr;

struct no_toggle_layout {
  static constexpr std::uint32_t level = 0x34, set = 0x1c, clear = 0x28, stride = 4;
};

void f(gpio::claims<32>& c, gpio::mmio_pin<regs::mmio_bus<>, no_toggle_layout,
                                           gpio::static_index<4>>& p) {
#if VTR_CASE == 1 // the same static pin twice in one claim
  (void)c.claim_static<3, 3>();
#elif VTR_CASE == 2 // a static pin past the bank
  (void)c.claim_static<32>();
#elif VTR_CASE == 3 // toggle on a layout without a toggle register
  p.toggle();
#else
  (void)c.claim_static<3, 4, 31>();
  p.write(true);
  (void)p.read();
#endif
}
