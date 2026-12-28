// Register model of the RP2350's watchdog (datasheet 12.9) with what it resets, and of core 1 as
// PSM forces it off (WDSEL, FRCE_OFF, DONE: 7.4), for tests and examples on a host. Not for images.
// Time is told by tick(); the ticks themselves come from the TICKS block, which is not here.
//
// Not modelled: a trigger by the program and the pause for a debugger, whose bits are kept, and
// the scratch registers but SCRATCH4, which is kept: an access to another is a fault of
// `registers`.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>
#include <vtr/rp2350/watchdog.hpp>

namespace vtr::rp2350::testing {

// The watchdog, its count, and what its end resets.
class watchdog_model {
public:
  using sp = space<4>;
  sp registers;
  sp psm;    // the power-on state machine's registers
  sp powman; // the power manager's BOOT0, the other place where the boot ROM looks

  // Whether the count reached its end. The chip would have started anew then; the model stands.
  bool ended = false;
  // Whether core 1 runs a program, and does not wait as it does after a reset; and whether it is
  // stuck, so that PSM never says that it is off.
  bool core1_runs = false, core1_stuck = false;

  watchdog_model() {
    namespace dog = watchdog_regs;
    registers.add(dog::ctrl::offset, 4, regs::access::rw, 7u << 24, &on_ctrl, nullptr, this);
    registers.add(dog::load::offset, 4, regs::access::wo, 0, nullptr, &on_load, this);
    registers.add<dog::reason>();
    registers.add(dog::scratch4, 4, regs::access::rw, 0);
    powman.add(dog::powman_boot0, 4, regs::access::rw, 0);
    psm.add<psm_regs::wdsel>();
    psm.add(psm_regs::frce_off::offset, 4, regs::access::rw, 0, nullptr, &on_force, this);
    psm.add(psm_regs::done::offset, 4, regs::access::ro, 0, &on_done, nullptr, this);
  }
  watchdog_model(const watchdog_model&) = delete;

  [[nodiscard]] bool enabled() const noexcept {
    return (registers.peek(watchdog_regs::ctrl::offset) & watchdog_regs::ctrl_enable) != 0;
  }
  // Microseconds left.
  [[nodiscard]] std::uint32_t left() const noexcept { return left_; }
  // `count` microseconds of its tick generator pass.
  void tick(std::uint64_t count) noexcept {
    if (!enabled() || ended)
      return;
    if (count < left_) {
      left_ -= static_cast<std::uint32_t>(count);
      return;
    }
    left_ = 0;
    ended = true;
  }
  // What the chip's new start finds after its end: stopped, and the reason noted.
  void begin_anew() noexcept {
    registers.poke(watchdog_regs::ctrl::offset, 7u << 24);
    registers.poke(watchdog_regs::reason::offset, watchdog_regs::reason_timer);
    ended = core1_runs = false;
    left_ = 0;
  }
  // Whether its end starts the whole chip anew, as the oscillators run on.
  [[nodiscard]] bool resets_all() const noexcept {
    return psm.peek(psm_regs::wdsel::offset) ==
           (psm_regs::everything & ~(psm_regs::rosc | psm_regs::xosc));
  }

private:
  static void on_force(void* of, sp::slot&, std::uint64_t value) noexcept {
    auto& self = *static_cast<watchdog_model*>(of);
    if ((value & psm_regs::proc1) != 0 && !self.core1_stuck)
      self.core1_runs = false;
  }
  static std::uint64_t on_done(void* of, sp::slot&) noexcept {
    const auto& self = *static_cast<watchdog_model*>(of);
    const std::uint64_t off = self.core1_stuck ? 0 : self.psm.peek(psm_regs::frce_off::offset);
    return psm_regs::everything & ~off;
  }
  static std::uint64_t on_ctrl(void* of, sp::slot& reg) noexcept {
    return (reg.value & ~std::uint64_t{watchdog_regs::load_most}) |
           static_cast<watchdog_model*>(of)->left_;
  }
  static void on_load(void* of, sp::slot&, std::uint64_t value) noexcept {
    static_cast<watchdog_model*>(of)->left_ =
        static_cast<std::uint32_t>(value) & watchdog_regs::load_most;
  }
  std::uint32_t left_ = 0;
};

} // namespace vtr::rp2350::testing
