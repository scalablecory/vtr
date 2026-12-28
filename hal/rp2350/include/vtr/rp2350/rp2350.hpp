// What every RP2350 block driver shares: the bus addresses of the blocks (RP2350
// datasheet, release 9 of 19 November 2026, section 2.2 "Address map"), the atomic set, clear and
// XOR aliases of a peripheral register (section 2.1.3), the RESETS block that holds a peripheral in
// reset until its driver releases it (section 7.5), and the bound every register wait has.
//
// The drivers are templates over a regs bus (decision 0025): a regs::mmio_bus at the
// block's address on the chip, a register model in the tests. A driver writes the atomic
// aliases through the same bus, at the register's offset plus 0x1000, 0x2000 or 0x3000.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::rp2350 {

// Block base addresses (datasheet 2.2.4 APB registers, 2.2.5 AHB registers, 2.2.6 SIO).
namespace base {
inline constexpr std::uintptr_t clocks = 0x40010000;
inline constexpr std::uintptr_t psm = 0x40018000;
inline constexpr std::uintptr_t resets = 0x40020000;
inline constexpr std::uintptr_t io_bank0 = 0x40028000;
inline constexpr std::uintptr_t pads_bank0 = 0x40038000;
inline constexpr std::uintptr_t xosc = 0x40048000;
inline constexpr std::uintptr_t pll_sys = 0x40050000;
inline constexpr std::uintptr_t pll_usb = 0x40058000;
inline constexpr std::uintptr_t uart0 = 0x40070000;
inline constexpr std::uintptr_t uart1 = 0x40078000;
inline constexpr std::uintptr_t spi0 = 0x40080000;
inline constexpr std::uintptr_t spi1 = 0x40088000;
inline constexpr std::uintptr_t i2c0 = 0x40090000;
inline constexpr std::uintptr_t i2c1 = 0x40098000;
inline constexpr std::uintptr_t adc = 0x400a0000;
inline constexpr std::uintptr_t pwm = 0x400a8000;
inline constexpr std::uintptr_t timer0 = 0x400b0000;
inline constexpr std::uintptr_t timer1 = 0x400b8000;
inline constexpr std::uintptr_t watchdog = 0x400d8000;
inline constexpr std::uintptr_t rosc = 0x400e8000;
inline constexpr std::uintptr_t powman = 0x40100000;
inline constexpr std::uintptr_t ticks = 0x40108000;
inline constexpr std::uintptr_t dma = 0x50000000;
inline constexpr std::uintptr_t pio0 = 0x50200000;
inline constexpr std::uintptr_t pio1 = 0x50300000;
inline constexpr std::uintptr_t pio2 = 0x50400000;
inline constexpr std::uintptr_t sio = 0xd0000000;
} // namespace base

// The chip that a program runs on, for what wants all of a driver's blocks in one call:
// `rp2350::clocks clocks(rp2350::mapped_chip{})`. A chip is any type whose `at(address)` gives
// the registers of the block at that address of `base`.
struct mapped_chip {
  using registers = regs::mmio_bus<>;
  [[nodiscard]] static registers at(std::uintptr_t block) noexcept { return registers(block); }
};

// The atomic aliases of a peripheral register (2.1.3): a write at offset + 0x1000 XORs,
// + 0x2000 sets and + 0x3000 clears the written bits, without a read. SIO has none (its
// GPIO registers have their own SET, CLR and XOR registers).
inline constexpr std::uint32_t alias_xor = 0x1000, alias_set = 0x2000, alias_clr = 0x3000;

template <regs::register_type R, regs::bus B>
void set_bits(B& bus, std::uint32_t mask) noexcept {
  bus.template write<std::uint32_t>(R::offset + alias_set, mask);
}
template <regs::register_type R, regs::bus B>
void clear_bits(B& bus, std::uint32_t mask) noexcept {
  bus.template write<std::uint32_t>(R::offset + alias_clr, mask);
}
template <regs::register_type R, regs::bus B>
void xor_bits(B& bus, std::uint32_t mask) noexcept {
  bus.template write<std::uint32_t>(R::offset + alias_xor, mask);
}

// Polls of a register that waits on hardware (a lock, a mux switch, a FIFO) end after
// this many reads: a block that never answers (unclocked, absent) is reported, never
// waited on forever.
inline constexpr unsigned max_polls = 100000;

// RESETS (datasheet 7.5.3, Tables 566 to 569): a bit per block in RESET (1 holds it in
// reset, the reset value) and RESET_DONE (1 once it is out of reset).
namespace resets_regs {
struct reset : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct wdsel : regs::reg<0x004, std::uint32_t, regs::access::rw> {};
struct reset_done : regs::reg<0x008, std::uint32_t, regs::access::ro> {};
} // namespace resets_regs

// The RESET bit of each block (Table 567).
enum class block_reset : std::uint8_t {
  adc = 0,
  busctrl = 1,
  dma = 2,
  hstx = 3,
  i2c0 = 4,
  i2c1 = 5,
  io_bank0 = 6,
  io_qspi = 7,
  jtag = 8,
  pads_bank0 = 9,
  pads_qspi = 10,
  pio0 = 11,
  pio1 = 12,
  pio2 = 13,
  pll_sys = 14,
  pll_usb = 15,
  pwm = 16,
  sha256 = 17,
  spi0 = 18,
  spi1 = 19,
  syscfg = 20,
  sysinfo = 21,
  tbman = 22,
  timer0 = 23,
  timer1 = 24,
  trng = 25,
  uart0 = 26,
  uart1 = 27,
  usbctrl = 28,
};

constexpr std::uint32_t reset_bit(block_reset b) noexcept {
  return std::uint32_t{1} << static_cast<unsigned>(b);
}

template <regs::bus B>
class resets {
public:
  explicit resets(B bus) noexcept : r_(bus) {}

  // Takes the blocks in `mask` out of reset and waits until RESET_DONE shows each; false
  // if one did not come out within max_polls reads (its clock is stopped).
  bool release(std::uint32_t mask) noexcept {
    clear_bits<resets_regs::reset>(r_.bus(), mask);
    for (unsigned i = 0; i < max_polls; ++i)
      if ((r_.template read<resets_regs::reset_done>().raw() & mask) == mask)
        return true;
    return false;
  }
  // Holds the blocks in `mask` in reset.
  void hold(std::uint32_t mask) noexcept { set_bits<resets_regs::reset>(r_.bus(), mask); }
  // Puts the blocks through a reset: held, then released (the state a driver's init
  // starts from).
  bool cycle(std::uint32_t mask) noexcept {
    hold(mask);
    return release(mask);
  }
  [[nodiscard]] bool in_reset(block_reset b) noexcept {
    return (r_.template read<resets_regs::reset_done>().raw() & reset_bit(b)) == 0;
  }

private:
  regs::block<B> r_;
};

} // namespace vtr::rp2350
