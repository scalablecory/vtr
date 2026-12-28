// Register model of the RP2350's PWM block (datasheet 12.5), slices 0 to 7, for tests and examples
// on a host: `registers.bus()` is the driver's bus, and advance() lets the processor's clock run.
// Not for images.
//
// Modelled: counting from 0 to TOP at the clock divided by DIV's whole part (0: 256), an output
// high while the count is below CC, the two inversions, the copies of CC and TOP that a running
// slice takes over at its wrap, INTR (write one to clear), and INTE, INTF and INTS of the first
// interrupt. A stopped slice stands: its outputs keep their level, and CC and TOP go through at
// once (pwm.hpp says where that is from).
//
// Not modelled: phase-correct counting, the divider's sixteenths, the modes that count edges of
// pin B (a write of any is counted in `unmodelled`); the register EN, the second interrupt and
// slices 8 to 11 (an access is a fault of `registers`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The block and what its eight slices put out.
class pwm_model {
public:
  static constexpr unsigned slices = 8;
  using sp = space<48>;
  sp registers;

  // What the program did to an output that was active: its slice was stopped, or its period,
  // divider or polarity changed at once. Each cuts or stretches a pulse.
  unsigned cut = 0;
  unsigned unmodelled = 0;

  pwm_model() {
    namespace r = pwm_regs;
    using regs::access;
    for (std::uint32_t n = 0; n < slices; ++n) {
      const std::uint32_t at = r::slice_size * n;
      registers.add(at + r::csr, 4, access::rw, 0, nullptr, &on_csr, this);
      registers.add(at + r::div, 4, access::rw, 1u << r::div_int_shift, nullptr, &on_div, this);
      registers.add(at + r::ctr, 4, access::rw, 0, &on_count, &on_ctr, this);
      registers.add(at + r::cc, 4, access::rw, 0, nullptr, &on_shadow, this);
      registers.add(at + r::top, 4, access::rw, 0xffff, nullptr, &on_shadow, this);
    }
    registers.add(r::intr, 4, access::w1c);
    registers.add(r::irq0_inte, 4, access::rw);
    registers.add(r::irq0_intf, 4, access::rw);
    registers.add(r::irq0_ints, 4, access::ro, 0, &on_ints, nullptr, this);
  }
  pwm_model(const pwm_model&) = delete;

  // The clock runs for `cycles`.
  void advance(std::uint64_t cycles) noexcept {
    for (unsigned n = 0; n < slices; ++n)
      if (running(n))
        run(n, cycles);
  }
  // Cycles until a wrap raises the interrupt, or 0 when none that is awaited will come.
  [[nodiscard]] std::uint64_t until_interrupt() const noexcept {
    std::uint64_t least = 0;
    for (unsigned n = 0; n < slices; ++n)
      if (running(n) && ((registers.peek(pwm_regs::irq0_inte) >> n) & 1u) != 0)
        if (const std::uint64_t left = to_wrap(n); least == 0 || left < least)
          least = left;
    return least;
  }
  [[nodiscard]] bool interrupt() const noexcept {
    return ((registers.peek(pwm_regs::intr) | registers.peek(pwm_regs::irq0_intf)) &
            registers.peek(pwm_regs::irq0_inte)) != 0;
  }

  [[nodiscard]] bool running(unsigned slice) const noexcept {
    return (reg(slice, pwm_regs::csr) & pwm_regs::csr_en) != 0;
  }
  // Output `out` (0: A, 1: B) now.
  [[nodiscard]] bool level(unsigned slice, unsigned out) const noexcept {
    return (at_[slice].count < active(slice, out)) != inverted(slice, out);
  }
  // The clock cycles of the period that runs, and how many of them the output is high.
  [[nodiscard]] std::uint64_t period(unsigned slice) const noexcept {
    return (std::uint64_t{at_[slice].top} + 1) * divider(slice);
  }
  [[nodiscard]] std::uint64_t high(unsigned slice, unsigned out) const noexcept {
    const std::uint64_t all = period(slice);
    if (!running(slice))
      return level(slice, out) ? all : 0;
    const std::uint64_t on = std::uint64_t{active(slice, out)} * divider(slice);
    const std::uint64_t held = on < all ? on : all;
    return inverted(slice, out) ? all - held : held;
  }
  // The wraps of a slice since the start.
  [[nodiscard]] std::uint64_t wraps(unsigned slice) const noexcept { return at_[slice].wraps; }

  // As after a reset of the block.
  void reset() noexcept {
    for (std::uint32_t n = 0; n < slices; ++n) {
      const std::uint32_t at = pwm_regs::slice_size * n;
      registers.poke(at + pwm_regs::csr, 0);
      registers.poke(at + pwm_regs::div, 1u << pwm_regs::div_int_shift);
      registers.poke(at + pwm_regs::cc, 0);
      registers.poke(at + pwm_regs::top, 0xffff);
      at_[n] = {};
      csr_was_[n] = 0;
    }
    registers.poke(pwm_regs::intr, 0);
    registers.poke(pwm_regs::irq0_inte, 0);
    registers.poke(pwm_regs::irq0_intf, 0);
  }

private:
  struct slice_state {
    std::uint32_t count = 0;
    std::uint32_t part = 0;             // clock cycles since the last count
    std::uint32_t top = 0xffff, cc = 0; // the copies that the counter uses
    std::uint64_t wraps = 0;
  };

  [[nodiscard]] std::uint32_t reg(unsigned slice, std::uint32_t which) const noexcept {
    return static_cast<std::uint32_t>(registers.peek(pwm_regs::slice_size * slice + which));
  }
  [[nodiscard]] std::uint32_t divider(unsigned slice) const noexcept {
    const std::uint32_t whole = (reg(slice, pwm_regs::div) >> pwm_regs::div_int_shift) & 0xff;
    return whole == 0 ? 256 : whole;
  }
  [[nodiscard]] std::uint32_t active(unsigned slice, unsigned out) const noexcept {
    return (at_[slice].cc >> (out * pwm_regs::cc_b_shift)) & 0xffff;
  }
  [[nodiscard]] bool inverted(unsigned slice, unsigned out) const noexcept {
    return (reg(slice, pwm_regs::csr) & (out == 0 ? pwm_regs::csr_a_inv : pwm_regs::csr_b_inv)) !=
           0;
  }
  [[nodiscard]] std::uint64_t to_wrap(unsigned slice) const noexcept {
    const slice_state& now = at_[slice];
    // A count past TOP goes on to the counter's end.
    const std::uint64_t end = now.count > now.top ? 0x10000 : std::uint64_t{now.top} + 1;
    return (end - now.count) * divider(slice) - now.part;
  }
  void take_over(unsigned slice) noexcept {
    at_[slice].top = reg(slice, pwm_regs::top) & 0xffff;
    at_[slice].cc = reg(slice, pwm_regs::cc);
  }
  void run(unsigned slice, std::uint64_t cycles) noexcept {
    slice_state& now = at_[slice];
    for (std::uint64_t left = to_wrap(slice); cycles >= left; left = to_wrap(slice)) {
      cycles -= left;
      now.count = now.part = 0;
      take_over(slice);
      registers.raise(pwm_regs::intr, 1u << slice);
      const std::uint64_t whole = cycles / period(slice); // nothing changes in these
      cycles -= whole * period(slice);
      now.wraps += 1 + whole;
    }
    const std::uint64_t passed = now.part + cycles;
    now.count += static_cast<std::uint32_t>(passed / divider(slice));
    now.part = static_cast<std::uint32_t>(passed % divider(slice));
  }

  static pwm_model& self(void* of) noexcept { return *static_cast<pwm_model*>(of); }
  static unsigned slice_at(const sp::slot& reg) noexcept {
    return reg.offset / pwm_regs::slice_size;
  }
  static void on_csr(void* of, sp::slot& reg, std::uint64_t value) noexcept {
    pwm_model& block = self(of);
    const unsigned n = slice_at(reg);
    if ((value & (pwm_regs::csr_ph_correct | pwm_regs::csr_divmode)) != 0)
      ++block.unmodelled;
    const std::uint32_t was = block.csr_was_[n];
    const auto changed = static_cast<std::uint32_t>(value) ^ was;
    if ((was & pwm_regs::csr_en) != 0) {
      if ((changed & (pwm_regs::csr_en | pwm_regs::csr_a_inv)) != 0 && block.active(n, 0) != 0)
        ++block.cut;
      if ((changed & (pwm_regs::csr_en | pwm_regs::csr_b_inv)) != 0 && block.active(n, 1) != 0)
        ++block.cut;
    }
    if ((value & pwm_regs::csr_en) == 0)
      block.take_over(n);
    block.csr_was_[n] = static_cast<std::uint32_t>(value);
  }
  static void on_div(void* of, sp::slot& reg, std::uint64_t value) noexcept {
    pwm_model& block = self(of);
    const unsigned n = slice_at(reg);
    if ((value & ((1u << pwm_regs::div_int_shift) - 1)) != 0)
      ++block.unmodelled;
    if (block.running(n) && block.at_[n].cc != 0)
      ++block.cut;
    block.at_[n].part = 0;
  }
  static void on_ctr(void* of, sp::slot& reg, std::uint64_t value) noexcept {
    pwm_model& block = self(of);
    const unsigned n = slice_at(reg);
    if (block.running(n) && block.at_[n].cc != 0)
      ++block.cut;
    block.at_[n].count = static_cast<std::uint32_t>(value & 0xffff);
    block.at_[n].part = 0;
  }
  static std::uint64_t on_count(void* of, sp::slot& reg) noexcept {
    return self(of).at_[slice_at(reg)].count;
  }
  static void on_shadow(void* of, sp::slot& reg, std::uint64_t) noexcept {
    pwm_model& block = self(of);
    if (const unsigned n = slice_at(reg); !block.running(n))
      block.take_over(n);
  }
  static std::uint64_t on_ints(void* of, sp::slot&) noexcept {
    const sp& all = self(of).registers;
    return (all.peek(pwm_regs::intr) | all.peek(pwm_regs::irq0_intf)) &
           all.peek(pwm_regs::irq0_inte);
  }

  std::array<slice_state, slices> at_{};
  std::array<std::uint32_t, slices> csr_was_{}; // before the write that a hook sees
};

} // namespace vtr::rp2350::testing
