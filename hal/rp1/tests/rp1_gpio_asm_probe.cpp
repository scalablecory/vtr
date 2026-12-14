// Compiled for AArch64 at -O2 by rp1_gpio_asm_check.py, which reads each function's code. The
// window is the one map_bars gives on hardware (rp1::mmio_window<>: SYS_RIO0's base found
// at run time), so a static pin's access is a constant offset from the base it holds.
#include <cstdint>
#include <vtr/rp1/gpio.hpp>

using namespace vtr;
using bank = rp1::gpio_bank<rp1::mmio_window<>>;

// take_output<17>()'s write(true): one store of 1 << 17 at RIO_OUT's set alias (0x2000).
extern "C" void probe_static_set(bank::pin<gpio::static_index<17>>& p) { p.write(true); }
// write(false): the clear alias (0x3000).
extern "C" void probe_static_clear(bank::pin<gpio::static_index<17>>& p) { p.write(false); }
// toggle(): the XOR alias (0x1000), no read.
extern "C" void probe_static_toggle(bank::pin<gpio::static_index<17>>& p) { p.toggle(); }
// A load of RIO_IN (0x08) and a bit test.
extern "C" bool probe_static_read(bank::pin<gpio::static_index<17>>& p) { return p.read(); }
// take_output(n) pays for its index: the mask is computed.
extern "C" void probe_dynamic_set(bank::pin<gpio::dynamic_index>& p) { p.write(true); }
