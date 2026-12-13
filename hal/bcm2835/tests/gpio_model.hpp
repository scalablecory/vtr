// A register model of the BCM2835 GPIO block and the PM block's pad registers, written
// from the BCM2835 ARM Peripherals manual (chapter 6) and the Raspberry Pi documentation's
// "GPIO pads control". Unlike QEMU's model (which keeps GPLEV as the last GPSET and GPCLR
// written to any pin and implements no event detection or pulls), it has:
// - a wire level per pin: its output latch while it is an output, else the level the test
//   drives from outside (drive()), else its pull (up 1, down 0; none keeps the level);
// - synchronous edge detection: a wire change sets the pin's GPEDS bit when GPREN (rising)
//   or GPFEN (falling) enables it, and asynchronous (GPAREN, GPAFEN) and level (GPHEN,
//   GPLEN) detection the same way, though the driver leaves those alone;
// - GPPUD's sequence checked: a GPPUDCLK bit asserted latches GPPUD's control into the
//   pin only if at least 150 bus accesses passed since GPPUD was written (else
//   pud_violations counts it and the pin keeps its pull), and GPPUD or GPPUDCLK released
//   less than 150 accesses after the clock was asserted is a violation too.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::model {

struct gpio_model {
  using space = regs::sim_space<64>;
  space s;
  static constexpr std::uint32_t pins = gpio_pin_count;
  std::array<bool, pins> out{}, driven{}, external{}, wire{};
  std::array<std::uint8_t, pins> pull{}; // gpio_regs::pud_* (off: keeps the level)
  std::uint32_t pud = 0;
  std::uint64_t pud_written_at = 0, clk_asserted_at = 0;
  unsigned pud_violations = 0, pulls_latched = 0;
  bool clk_on = false;

  gpio_model() {
    namespace r = gpio_regs;
    for (std::uint32_t i = 0; i < 6; ++i)
      s.add(r::fsel + i * 4, 4, regs::access::rw, 0, nullptr, &on_fsel, this);
    for (std::uint32_t w = 0; w < 2; ++w) {
      s.add(r::set + w * 4, 4, regs::access::wo, 0, nullptr, &on_set, this);
      s.add(r::clear + w * 4, 4, regs::access::wo, 0, nullptr, &on_clear, this);
      s.add(r::level + w * 4, 4, regs::access::ro, 0, &on_level, nullptr, this);
      s.add(r::event + w * 4, 4, regs::access::w1c);
      for (const std::uint32_t en :
           {r::rising, r::falling, r::high, r::low, r::async_rising, r::async_falling})
        s.add(en + w * 4, 4, regs::access::rw, 0, nullptr, &on_enable, this);
      s.add(r::pudclk + w * 4, 4, regs::access::rw, 0, nullptr, &on_pudclk, this);
    }
    s.add(r::pud, 4, regs::access::rw, 0, nullptr, &on_pud, this);
  }

  // --- the test's side ------------------------------------------------------------------
  void drive(std::uint32_t n, bool level) {
    driven[n] = true;
    external[n] = level;
    update(n);
  }
  void release(std::uint32_t n) {
    driven[n] = false;
    update(n);
  }
  [[nodiscard]] gpio_function function(std::uint32_t n) const {
    return static_cast<gpio_function>((s.peek(gpio_regs::fsel + (n / 10) * 4) >> (3 * (n % 10))) &
                                      7u);
  }
  [[nodiscard]] bool status(std::uint32_t n) const {
    return ((s.peek(gpio_regs::event + (n / 32) * 4) >> (n % 32)) & 1u) != 0;
  }
  [[nodiscard]] bool enabled(std::uint32_t reg, std::uint32_t n) const {
    return ((s.peek(reg + (n / 32) * 4) >> (n % 32)) & 1u) != 0;
  }

private:
  static gpio_model& self(void* c) { return *static_cast<gpio_model*>(c); }
  // At least gpio_pud_settle_reads accesses came strictly between access `then` and `now`.
  static bool settled(std::uint64_t now, std::uint64_t then) noexcept {
    return now - then > gpio_pud_settle_reads;
  }
  static void on_fsel(void* c, space::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    const std::uint32_t first = (sl.offset / 4) * 10;
    for (std::uint32_t n = first; n < first + 10 && n < pins; ++n)
      m.update(n);
  }
  static void on_set(void* c, space::slot& sl, std::uint64_t w) noexcept {
    self(c).latch(sl.offset - gpio_regs::set, static_cast<std::uint32_t>(w), true);
  }
  static void on_clear(void* c, space::slot& sl, std::uint64_t w) noexcept {
    self(c).latch(sl.offset - gpio_regs::clear, static_cast<std::uint32_t>(w), false);
  }
  static std::uint64_t on_level(void* c, space::slot& sl) noexcept {
    auto& m = self(c);
    const std::uint32_t first = (sl.offset - gpio_regs::level) * 8;
    std::uint32_t v = 0;
    for (std::uint32_t i = 0; i < 32 && first + i < pins; ++i)
      v |= m.wire[first + i] ? 1u << i : 0u;
    return v;
  }
  static void on_enable(void* c, space::slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    for (std::uint32_t n = 0; n < pins; ++n)
      m.level_detect(n);
  }
  static void on_pud(void* c, space::slot&, std::uint64_t w) noexcept {
    auto& m = self(c);
    if (m.clk_on && !settled(m.s.reads() + m.s.writes(), m.clk_asserted_at))
      ++m.pud_violations; // the control changed before the hold time passed
    m.pud = static_cast<std::uint32_t>(w & 3u);
    m.pud_written_at = m.s.reads() + m.s.writes();
  }
  static void on_pudclk(void* c, space::slot& sl, std::uint64_t w) noexcept {
    auto& m = self(c);
    const std::uint64_t now = m.s.reads() + m.s.writes();
    if (w == 0) {
      if (m.clk_on && !settled(now, m.clk_asserted_at))
        ++m.pud_violations;
      m.clk_on = false;
      return;
    }
    if (!settled(now, m.pud_written_at)) {
      ++m.pud_violations; // the control was not set up long enough: nothing latched
      return;
    }
    m.clk_on = true;
    m.clk_asserted_at = now;
    const std::uint32_t first = (sl.offset - gpio_regs::pudclk) * 8;
    for (std::uint32_t i = 0; i < 32 && first + i < pins; ++i)
      if ((w >> i) & 1u) {
        m.pull[first + i] = static_cast<std::uint8_t>(m.pud);
        ++m.pulls_latched;
        m.update(first + i);
      }
  }

  void latch(std::uint32_t word_off, std::uint32_t mask, bool level) {
    const std::uint32_t first = word_off * 8;
    for (std::uint32_t i = 0; i < 32 && first + i < pins; ++i)
      if ((mask >> i) & 1u) {
        out[first + i] = level;
        update(first + i);
      }
  }
  void update(std::uint32_t n) {
    bool level = wire[n];
    if (function(n) == gpio_function::output)
      level = out[n];
    else if (driven[n])
      level = external[n];
    else if (pull[n] == gpio_regs::pud_up)
      level = true;
    else if (pull[n] == gpio_regs::pud_down)
      level = false;
    if (level != wire[n]) {
      wire[n] = level;
      const std::uint32_t bit = 1u << (n % 32), off = (n / 32) * 4;
      if ((level && (enabled(gpio_regs::rising, n) || enabled(gpio_regs::async_rising, n))) ||
          (!level && (enabled(gpio_regs::falling, n) || enabled(gpio_regs::async_falling, n))))
        s.raise(gpio_regs::event + off, bit);
    }
    level_detect(n);
  }
  void level_detect(std::uint32_t n) {
    if ((wire[n] && enabled(gpio_regs::high, n)) || (!wire[n] && enabled(gpio_regs::low, n)))
      s.raise(gpio_regs::event + (n / 32) * 4, 1u << (n % 32));
  }
};

// The PM block's three PADS words (0x2c, 0x30, 0x34): a write without the password is
// ignored and counted.
struct pads_model {
  using space = regs::sim_space<8>;
  space s;
  std::uint32_t group[3] = {0x1b, 0x1b, 0x1b}; // the reset value: 8 mA, hysteresis, fast
  unsigned bad_passwords = 0;
  pads_model() {
    for (std::uint32_t g = 0; g < 3; ++g)
      s.add(
          pads_regs::group0 + g * 4, 4, regs::access::rw, 0,
          [](void* c, space::slot& sl) noexcept -> std::uint64_t {
            return static_cast<pads_model*>(c)->group[(sl.offset - pads_regs::group0) / 4];
          },
          [](void* c, space::slot& sl, std::uint64_t w) noexcept {
            auto& m = *static_cast<pads_model*>(c);
            if ((w & 0xff000000u) != pads_regs::password) {
              ++m.bad_passwords;
              return;
            }
            m.group[(sl.offset - pads_regs::group0) / 4] = static_cast<std::uint32_t>(w & 0x1fu);
          },
          this);
  }
};

} // namespace vtr::bcm2835::model
