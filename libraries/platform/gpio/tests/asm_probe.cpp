// Compiled at -O2 by asm_check.py, which reads the instructions of each function.
#include <cstdint>
#include <vtr/gpio/gpio.hpp>

using namespace vtr;

// The BCM2835's layout (ARM Peripherals 6.1): GPSET0 0x1c, GPCLR0 0x28, GPLEV0 0x34.
struct bcm_layout {
  static constexpr std::uint32_t level = 0x34, set = 0x1c, clear = 0x28, stride = 4;
};
// A layout with an XOR register, as the RP2350's SIO.
struct xor_layout {
  static constexpr std::uint32_t level = 0x04, set = 0x18, clear = 0x20, toggle = 0x28,
                                 stride = 4;
};
using fixed = regs::fixed_mmio_bus<0x3f200000>;

// One store of the constant mask (1 << 17) to the constant GPSET0.
extern "C" void probe_static_set() {
  gpio::mmio_pin<fixed, bcm_layout, gpio::static_index<17>>(fixed{}, {}).write(true);
}
// Pin 40 is in the second word: one store to GPCLR1.
extern "C" void probe_static_clear_word1() {
  gpio::mmio_pin<fixed, bcm_layout, gpio::static_index<40>>(fixed{}, {}).write(false);
}
// One store to the XOR register.
extern "C" void probe_static_toggle() {
  gpio::mmio_pin<fixed, xor_layout, gpio::static_index<3>>(fixed{}, {}).toggle();
}
// A load and a bit test.
extern "C" bool probe_static_read() {
  return gpio::mmio_pin<fixed, bcm_layout, gpio::static_index<17>>(fixed{}, {}).read();
}
// A run-time index pays for its index: the word and the mask are computed.
extern "C" void probe_dynamic_set(std::uint32_t pin) {
  gpio::mmio_pin<fixed, bcm_layout, gpio::dynamic_index>(fixed{}, {pin}).write(true);
}
