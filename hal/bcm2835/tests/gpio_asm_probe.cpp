// Compiled for AArch64 at -O2 by gpio_asm_check.py, which reads each function's code.
// The bus is the one the kernel-image platform uses (regs::mmio_bus<>, the base from the
// device tree at run time), and regs::fixed_mmio_bus for a base known when building.
#include <cstdint>
#include <vtr/bcm2835/gpio.hpp>

using namespace vtr;
using bus = regs::mmio_bus<>;
using fixed = regs::fixed_mmio_bus<0x3f200000>;
using bank = bcm2835::gpio_bank<bus>;
using fixed_bank = bcm2835::gpio_bank<fixed>;

// take_gpio<17>()'s write(true): one store of the constant 1 << 17 at GPSET0 (0x1c) from
// the base the pin holds (and the load of that base).
extern "C" void probe_static_set(bank::pin<gpio::static_index<17>>& p) { p.write(true); }
// Pin 40's write(false): GPCLR1 (0x2c), mask 1 << 8.
extern "C" void probe_static_clear_word1(bank::pin<gpio::static_index<40>>& p) { p.write(false); }
// A load of GPLEV0 (0x34) and a bit test.
extern "C" bool probe_static_read(bank::pin<gpio::static_index<17>>& p) { return p.read(); }
// With a fixed base: one store of the constant to a constant address.
extern "C" void probe_fixed_set(fixed_bank::pin<gpio::static_index<17>>& p) { p.write(true); }
// take_gpio(n) pays for its index: the word and the mask are computed.
extern "C" void probe_dynamic_set(bank::pin<gpio::dynamic_index>& p) { p.write(true); }
