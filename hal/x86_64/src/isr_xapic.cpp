// Interrupt entry in an image that also runs without the x2APIC (local_apic.hpp): the same
// dispatch as isr.cpp's, ended through whichever APIC interface setup enabled. Compiled
// with -mgeneral-regs-only, as isr.cpp is and for its reason. Linked with xapic.cpp, which
// refers to xapic_enabled.
#include "isr_dispatch.hpp"
#include "xapic.hpp"

namespace vtr::x86_64::detail {

bool xapic_enabled = false;

namespace {
struct either_eoi {
  void operator()() const noexcept {
    if (xapic_enabled)
      xapic_register(xapic_eoi) = 0;
    else
      x2apic_eoi{}();
  }
};
} // namespace

extern "C" void vtr_isr_route(interrupt_frame* f) noexcept { dispatch(f, either_eoi{}); }

} // namespace vtr::x86_64::detail
