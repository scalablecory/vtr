// For a program on a Raspberry Pi 2 (of the BCM2837) or 3 that is this platform's image: what
// pi::computer (hal/raspberry-pi, <vtr/raspberry_pi/computer.hpp>) asks of a start-up.
//
//   static vtr::raspberry_pi::computer<vtr::platform::raspberry_pi_start_up> computer;
//
// The platform itself does not include it: only an image that does pays for it, and needs
// raspberry-pi among its DEPS. Booted on QEMU's raspi3b, and on no real Pi yet.
#pragma once

#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/raspberry_pi/computer.hpp>

namespace vtr::platform {

// The start-up (above), whose contract is raspberry_pi::start_up's.
struct raspberry_pi_start_up {
  using memory = aarch64::noncoherent_memory;
  platform::clock clock;
  idle_source idle;

  static volatile void* map_registers(std::uint64_t at, std::uint64_t size) noexcept {
    return map_mmio(phys_addr{at}, size);
  }
  static volatile void* map_screen(std::uint64_t at, std::uint64_t size) noexcept {
    return aarch64::map_write_combining(phys_addr{at}, size);
  }
  static void open(unsigned line) noexcept { rearm_irq(line); } // before bind, which needs a gate
  // False on a board without the BCM2835's interrupt controller, a Raspberry Pi 4 for example.
  static bool bind(exec::basic_interrupt_source<raspberry_pi_start_up>& source, std::uint32_t bank,
                   std::uint32_t number, unsigned line) noexcept {
    devicetree::blob::specifier which{.provider = {}, .cells = {bank, number}, .count = 2};
    bool found = false;
    tree().each_compatible("brcm,bcm2836-armctrl-ic", [&](const devicetree::node& controller) {
      which.provider = controller;
      found = true;
      return false; // there is one
    });
    set_interrupt_sink(&source);
    return found && bind_irq(source, which, line);
  }
};
static_assert(raspberry_pi::start_up<raspberry_pi_start_up>);

} // namespace vtr::platform
