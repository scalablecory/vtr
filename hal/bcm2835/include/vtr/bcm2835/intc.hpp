// The BCM2835 interrupt controller ("ARM control" interrupts, BCM2835 ARM Peripherals
// chapter 7) and the BCM2836 per-core local controller (BCM2836 "ARM local peripherals"
// QA7 note), over regs buses. On the BCM2836 and BCM2837 (Pi 2, Pi 3, Zero 2 W) the
// local controller is the root: each core's IRQ sees its generic timers, its four
// mailboxes, and one line for the whole BCM2835 controller (the "GPU interrupt"), routed
// to one core.
//
// Line numbers are the device tree's specifiers (`brcm,bcm2836-armctrl-ic`, two cells
// `<bank irq>`): bank 0 the ARM basic interrupts 0 to 7, bank 1 the GPU interrupts 0 to
// 31, bank 2 the GPU interrupts 32 to 63. `line(bank, irq)` flattens them to bank * 32 +
// irq, 0 to 95. The local controller's (`brcm,bcm2836-l1-intc`, `<irq flags>`): 0 to 3
// the timers (secure physical, non-secure physical, hypervisor, virtual), 4 to 7 the
// mailboxes, 8 the GPU interrupt, 9 the PMU.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace armctrl_regs { // offsets from the device tree's reg (0x7e00b200)
struct basic_pending : regs::reg<0x00, std::uint32_t, regs::access::ro> {};
struct pending1 : regs::reg<0x04, std::uint32_t, regs::access::ro> {};
struct pending2 : regs::reg<0x08, std::uint32_t, regs::access::ro> {};
struct fiq_control : regs::reg<0x0c, std::uint32_t, regs::access::rw> {};
// A 1 enables (or disables) that interrupt; 0 bits change nothing.
struct enable1 : regs::reg<0x10, std::uint32_t, regs::access::w1s> {};
struct enable2 : regs::reg<0x14, std::uint32_t, regs::access::w1s> {};
struct enable_basic : regs::reg<0x18, std::uint32_t, regs::access::w1s> {};
struct disable1 : regs::reg<0x1c, std::uint32_t, regs::access::w1c> {};
struct disable2 : regs::reg<0x20, std::uint32_t, regs::access::w1c> {};
struct disable_basic : regs::reg<0x24, std::uint32_t, regs::access::w1c> {};
} // namespace armctrl_regs

inline constexpr unsigned armctrl_lines = 96;
constexpr unsigned line(unsigned bank, unsigned irq) noexcept { return bank * 32 + irq; }

// The BCM2835 controller. The pending registers show interrupts that are raised and
// enabled; basic_pending bits 8 and 9 say pending1 or pending2 has any.
template <regs::bus B>
class armctrl {
public:
  explicit armctrl(B bus) noexcept : r_(bus) {}

  // Every interrupt disabled, FIQ off.
  void init() noexcept {
    r_.template write<armctrl_regs::fiq_control>(0);
    r_.template write<armctrl_regs::disable1>(0xffffffffu);
    r_.template write<armctrl_regs::disable2>(0xffffffffu);
    r_.template write<armctrl_regs::disable_basic>(0xffu);
  }
  // False for a line past armctrl_lines or a basic one past 7.
  bool enable(unsigned l) noexcept { return set(l, true); }
  bool disable(unsigned l) noexcept { return set(l, false); }

  // A pending line, or none: bank 0's lowest first, then a GPU interrupt basic_pending
  // shows as a shortcut, then the lowest of bank 1, then of bank 2.
  //
  // Bits 10 to 20 of basic_pending are shortcuts to GPU interrupts 7, 9, 10, 18, 19, 53
  // to 57 and 62 (USB, the PL011, the EMMC among them). Whether such an interrupt also
  // sets bit 8 or 9 is not settled by the manual, and Linux's irq-bcm2835 decodes the
  // shortcuts before the bank bits; so do we, so a shortcut interrupt is found either
  // way (P13B-8).
  [[nodiscard]] std::optional<unsigned> next_pending() noexcept {
    static constexpr std::uint8_t shortcut_irq[11] = {7, 9, 10, 18, 19, 53, 54, 55, 56, 57, 62};
    const std::uint32_t basic = r_.template read<armctrl_regs::basic_pending>().raw();
    if (const std::uint32_t arm = basic & 0xffu)
      return line(0, lowest(arm));
    if (const std::uint32_t s = (basic >> 10) & 0x7ffu) {
      const unsigned gpu = shortcut_irq[lowest(s)];
      return line(1 + gpu / 32, gpu % 32);
    }
    if (basic & (1u << 8))
      if (const std::uint32_t p = r_.template read<armctrl_regs::pending1>().raw())
        return line(1, lowest(p));
    if (basic & (1u << 9))
      if (const std::uint32_t p = r_.template read<armctrl_regs::pending2>().raw())
        return line(2, lowest(p));
    return std::nullopt;
  }

private:
  static unsigned lowest(std::uint32_t v) noexcept {
    return static_cast<unsigned>(__builtin_ctz(v));
  }
  bool set(unsigned l, bool on) noexcept {
    if (l >= armctrl_lines || (l < 32 && l >= 8))
      return false;
    const std::uint32_t bit = 1u << (l % 32);
    switch (l / 32) {
    case 0:
      on ? r_.template write<armctrl_regs::enable_basic>(bit)
         : r_.template write<armctrl_regs::disable_basic>(bit);
      break;
    case 1:
      on ? r_.template write<armctrl_regs::enable1>(bit)
         : r_.template write<armctrl_regs::disable1>(bit);
      break;
    default:
      on ? r_.template write<armctrl_regs::enable2>(bit)
         : r_.template write<armctrl_regs::disable2>(bit);
      break;
    }
    return true;
  }
  regs::block<B> r_;
};

namespace local_regs { // offsets from the local block (0x40000000)
struct control : regs::reg<0x00, std::uint32_t, regs::access::rw> {};
struct prescaler : regs::reg<0x08, std::uint32_t, regs::access::rw> {};
// Bits 1:0 the core the GPU interrupt goes to as IRQ, bits 3:2 as FIQ.
struct gpu_routing : regs::reg<0x0c, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t timer_control = 0x40;   // + 4 * core: bit n enables timer n's IRQ
inline constexpr std::uint32_t mailbox_control = 0x50; // + 4 * core: bit n mailbox n's IRQ
inline constexpr std::uint32_t irq_source = 0x60;      // + 4 * core (read only)
inline constexpr std::uint32_t mailbox_set = 0x80;     // + 16 * core + 4 * mailbox (write only)
inline constexpr std::uint32_t mailbox_clear = 0xc0;   // + 16 * core + 4 * mailbox (read, w1c)
} // namespace local_regs

namespace local_line {
inline constexpr unsigned timer_secure = 0, timer_physical = 1, timer_hyp = 2, timer_virtual = 3;
inline constexpr unsigned mailbox0 = 4, gpu = 8, pmu = 9;
} // namespace local_line
inline constexpr unsigned local_cores = 4;

template <regs::bus B>
class local_intc {
public:
  explicit local_intc(B bus) noexcept : r_(bus) {}

  // The GPU interrupt goes to `gpu_core`'s IRQ; every core's timer and mailbox interrupts
  // off. The counter's source and prescaler stay as the firmware set them (CNTFRQ_EL0
  // describes them).
  void init(unsigned gpu_core) noexcept {
    r_.template write<local_regs::gpu_routing>(gpu_core & 3);
    for (unsigned c = 0; c < local_cores; ++c) {
      w32(local_regs::timer_control + 4 * c, 0);
      w32(local_regs::mailbox_control + 4 * c, 0);
    }
  }
  // Timer `t` (local_line 0 to 3) raises `core`'s IRQ, or stops raising it.
  bool timer_irq(unsigned core, unsigned t, bool on) noexcept {
    return bit(local_regs::timer_control, core, t, on);
  }
  // Mailbox `m` (0 to 3) of `core` raises its IRQ when non-zero, or stops.
  bool mailbox_irq(unsigned core, unsigned m, bool on) noexcept {
    return bit(local_regs::mailbox_control, core, m, on);
  }
  // What raises `core`'s IRQ now: bit n is local line n.
  [[nodiscard]] std::uint32_t source(unsigned core) noexcept {
    return core < local_cores ? r32(local_regs::irq_source + 4 * core) : 0;
  }
  // Sets bits in a core's mailbox (the cross-core doorbell), and clears them (the
  // receiver, once handled).
  void send(unsigned core, unsigned m, std::uint32_t bits) noexcept {
    if (core < local_cores && m < 4)
      w32(local_regs::mailbox_set + 16 * core + 4 * m, bits);
  }
  [[nodiscard]] std::uint32_t mailbox(unsigned core, unsigned m) noexcept {
    return core < local_cores && m < 4 ? r32(local_regs::mailbox_clear + 16 * core + 4 * m) : 0;
  }
  void clear(unsigned core, unsigned m, std::uint32_t bits) noexcept {
    if (core < local_cores && m < 4)
      w32(local_regs::mailbox_clear + 16 * core + 4 * m, bits);
  }

private:
  bool bit(std::uint32_t base, unsigned core, unsigned n, bool on) noexcept {
    if (core >= local_cores || n >= 4)
      return false;
    const std::uint32_t off = base + 4 * core, v = r32(off);
    w32(off, on ? v | (1u << n) : v & ~(1u << n));
    return true;
  }
  std::uint32_t r32(std::uint32_t off) noexcept {
    return r_.bus().template read<std::uint32_t>(off);
  }
  void w32(std::uint32_t off, std::uint32_t v) noexcept {
    r_.bus().template write<std::uint32_t>(off, v);
  }
  regs::block<B> r_;
};

} // namespace vtr::bcm2835
