// A register model of the Si5340 (Si5341/40 Rev D data sheet and Family Reference Manual,
// "RM"), for tests, examples and simulated boards: an I2C target on
// vtr/serial_bus/sim.hpp. Not for images.
//
// The I2C side (RM 8): a write's first byte sets the register address within the current
// page, later bytes are written with auto-increment that wraps at 0xFF within the page; a
// read continues from the address last set. Register 0x01 on every page is PAGE, 0xFE on
// every page DEVICE_READY (0x0F once ready, tRDY after power-up).
//
// What the model checks (counters the tests require to stay zero):
//   early            an access to any register but DEVICE_READY before it reads 0x0F
//   before_io_vdd    a register write other than PAGE before IO_VDD_SEL (0x0943[0]) is set
//   wrong_preamble   a preamble value for another device revision (RM 7.2)
//   body_early       a configuration write within 300 ms after the preamble's last write
//   out_of_order     a soft reset without a preamble before it, or a postamble without a
//                    soft reset
// The device side: SOFT_RST (0x001C[0], self-clearing) calibrates (SYSINCAL for cal_us) and
// relocks (LOL for lock_us); the N dividers' numerators and denominators are staged and
// made active by Nx_UPDATE (0x030C + 11n, bit 0) or N_UPDATE (0x0338, bit 1); the output of
// N0 integrates its phase over simulated time, so a frequency step shows as a phase slope
// and nothing else. A start of the chip leaves the sticky SYSINCAL and LOL flags up (0x0011),
// also when it then locks by itself (nvm_plan). Faults: never ready, never locked, another
// part, grade or revision, a bypassed phase interpolator, NAKs.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::skyworks::testing {

namespace sb = vtr::serial_bus;

// One Si5340: attach it to its address on a sim::i2c_controller. frequency() and
// phase_cycles() say what its first output does.
class si5340_model final : public sb::sim::i2c_target {
public:
  // The model's frequency plan for N0: Fvco 14 GHz, N0 = 700 (NUM 700 x 2^31, DEN 2^31,
  // as ClockBuilder Pro shifts them), R0 = 2: 10 MHz.
  static constexpr double fvco = 14.0e9;
  static constexpr double r0 = 2.0;
  static constexpr std::uint64_t nominal_num = std::uint64_t{700} << 31;
  static constexpr std::uint32_t nominal_den = std::uint32_t{1} << 31;

  // `clock` must outlive the model.
  explicit si5340_model(const sb::sim::clock& clock) noexcept : clock_(&clock) { power_on(); }

  // Faults and identity.
  bool never_ready = false;
  bool never_locks = false;
  bool nak = false;
  bool nvm_plan = false; // from the next power_on() on, it locks by itself on a plan of its own
  std::uint64_t ready_after_us = 12'000; // within tRDY (15 ms)
  std::uint64_t cal_us = 30'000, lock_us = 100'000;
  // What the driver did.
  std::uint64_t early = 0, before_io_vdd = 0, wrong_preamble = 0, body_early = 0, out_of_order = 0,
                soft_resets = 0, writes = 0;
  // Bring-up order: the time of each step (0: not seen).
  std::uint64_t io_vdd_at = 0, preamble_at = 0, body_at = 0, soft_reset_at = 0, postamble_at = 0;
  // Every numerator N0 was given by an update, in order (the first is the nominal).
  std::array<std::uint64_t, 64> n0_history{};
  std::size_t n0_updates = 0;

  void power_on() noexcept {
    for (auto& p : mem_)
      p = {};
    set(0x0002, 0x40);
    set(0x0003, 0x53);
    set(0x0004, 1); // grade B
    set(0x0005, 2); // revision D values
    set(0x000B, 0x74);
    set(0x0102, 0x00);
    for (unsigned n = 0; n < 4; ++n) {
      put_le(0x0302 + 11 * n, nominal_num, 6);
      put_le(0x0308 + 11 * n, nominal_den, 4);
      active_num_[n] = nominal_num;
      active_den_[n] = nominal_den;
    }
    powered_at_ = clock_->now_us();
    page_ = 0;
    io_vdd_ = false;
    phase_ = 0;
    phase_t_ = clock_->now_us();
    in_preamble_ = reset_seen_ = false;
    lol_until_ = cal_until_ = ~std::uint64_t{0}; // unconfigured: not locked
    if (nvm_plan) {
      cal_until_ = powered_at_ + ready_after_us + cal_us;
      lol_until_ = powered_at_ + ready_after_us + lock_us;
    }
    sticky_ = 0x09; // a start sets SYSINCAL and LOL, which stay until they are cleared
    record_n0();
  }

  // A register by its page and address (0xPPAA), past the bus.
  [[nodiscard]] std::uint8_t peek(std::uint16_t reg) const noexcept {
    return mem_[reg >> 8 & 0x0F][reg & 0xFF];
  }
  void set(std::uint16_t reg, std::uint8_t value) noexcept {
    mem_[reg >> 8 & 0x0F][reg & 0xFF] = value;
  }
  // The numerator divider N0 to N3 runs with.
  [[nodiscard]] std::uint64_t active_num(unsigned divider) const noexcept {
    return active_num_[divider & 3];
  }
  [[nodiscard]] bool outputs_enabled() const noexcept { return (peek(0x0102) & 1u) != 0; }
  [[nodiscard]] bool ready() const noexcept {
    return !never_ready && clock_->now_us() >= powered_at_ + ready_after_us;
  }
  // N0's output frequency, Hz, and its phase in cycles since power-on, now.
  [[nodiscard]] double frequency() const noexcept {
    return fvco * static_cast<double>(active_den_[0]) / (r0 * static_cast<double>(active_num_[0]));
  }
  [[nodiscard]] long double phase_cycles() const noexcept {
    return phase_ + static_cast<long double>(frequency()) *
                        static_cast<long double>(clock_->now_us() - phase_t_) * 1e-6L;
  }

  bool start(bool) noexcept override {
    if (nak)
      return false;
    index_ = 0;
    return true;
  }
  bool write(std::uint8_t byte) noexcept override {
    if (index_++ == 0) {
      addr_ = byte;
      return true;
    }
    store(byte);
    addr_ = static_cast<std::uint8_t>(addr_ + 1);
    return true;
  }
  std::uint8_t read() noexcept override {
    const std::uint8_t a = addr_;
    addr_ = static_cast<std::uint8_t>(addr_ + 1);
    if (a == 0xFE)
      return ready() ? 0x0F : 0x00;
    if (!ready())
      ++early;
    if (a == 0x01)
      return page_;
    const auto full = static_cast<std::uint16_t>(page_ << 8 | a);
    if (full == 0x000C || full == 0x0011)
      return status(full == 0x0011);
    return peek(full);
  }

private:
  void put_le(unsigned a, std::uint64_t v, unsigned bytes) noexcept {
    for (unsigned i = 0; i < bytes; ++i)
      set(static_cast<std::uint16_t>(a + i), static_cast<std::uint8_t>(v >> (8 * i)));
  }
  [[nodiscard]] std::uint64_t get_le(unsigned a, unsigned bytes) const noexcept {
    std::uint64_t v = 0;
    for (unsigned i = bytes; i-- > 0;)
      v = v << 8 | peek(static_cast<std::uint16_t>(a + i));
    return v;
  }
  [[nodiscard]] std::uint8_t status(bool sticky) noexcept {
    const std::uint64_t now = clock_->now_us();
    std::uint8_t s = 0;
    if (now < cal_until_)
      s |= 0x01;
    if (never_locks || now < lol_until_)
      s |= 0x08;
    sticky_ |= s;
    return sticky ? sticky_ : s;
  }
  void record_n0() noexcept {
    if (n0_updates < n0_history.size())
      n0_history[n0_updates] = active_num_[0];
    ++n0_updates;
  }
  void activate(unsigned n) noexcept {
    if (n == 0) { // integrate the phase up to now at the old frequency
      phase_ = phase_cycles();
      phase_t_ = clock_->now_us();
    }
    active_num_[n] = get_le(0x0302 + 11 * n, 6) & ((std::uint64_t{1} << 44) - 1);
    active_den_[n] = static_cast<std::uint32_t>(get_le(0x0308 + 11 * n, 4));
    if (n == 0)
      record_n0();
  }
  void store(std::uint8_t v) noexcept {
    const std::uint8_t a = addr_;
    if (a == 0xFE)
      return;
    if (!ready())
      ++early;
    if (a == 0x01) {
      page_ = v;
      return;
    }
    const auto full = static_cast<std::uint16_t>(page_ << 8 | a);
    const std::uint64_t now = clock_->now_us();
    ++writes;
    if (full >= 0x0002 && full <= 0x0005) // the identity is read-only
      return;
    if (full == 0x0943) {
      set(full, static_cast<std::uint8_t>(v & 1u));
      if ((v & 1u) != 0 && !io_vdd_) {
        io_vdd_ = true;
        io_vdd_at = now;
      }
      return;
    }
    if (!io_vdd_)
      ++before_io_vdd;
    const bool new_values = peek(0x0005) >= 2;
    switch (full) {
    case 0x0B24:
      if (v == 0xC0 || v == 0xD8) {
        if (v != (new_values ? 0xC0 : 0xD8))
          ++wrong_preamble;
        in_preamble_ = true;
        reset_seen_ = false;
      } else if (v == 0xC3 || v == 0xDB) {
        if (v != (new_values ? 0xC3 : 0xDB))
          ++wrong_preamble;
        if (!reset_seen_)
          ++out_of_order;
        postamble_at = now;
        in_preamble_ = false;
      }
      set(full, v);
      return;
    case 0x0B25:
    case 0x0502:
    case 0x0505:
    case 0x0957:
      set(full, v);
      return;
    case 0x0B4E:
      set(full, v);
      if (in_preamble_ && v == 0x1A)
        preamble_at = now;
      return;
    case 0x001C:
      if ((v & 1u) != 0) {
        if (!in_preamble_ || preamble_at == 0)
          ++out_of_order;
        ++soft_resets;
        soft_reset_at = now;
        reset_seen_ = true;
        cal_until_ = now + cal_us;
        lol_until_ = now + lock_us;
      }
      return; // self-clearing
    case 0x0011:
    case 0x0012:
      if (full == 0x0011)
        sticky_ &= v;
      else
        set(full, static_cast<std::uint8_t>(peek(full) & v));
      return;
    default:
      break;
    }
    if (in_preamble_ && !reset_seen_) {
      if (body_at == 0)
        body_at = now;
      if (preamble_at == 0 || now < preamble_at + 300'000)
        ++body_early;
    }
    for (unsigned n = 0; n < 4; ++n)
      if (full == 0x030C + 11 * n) {
        if ((v & 1u) != 0)
          activate(n);
        return; // self-clearing
      }
    if (full == 0x0338) {
      if ((v & 2u) != 0)
        for (unsigned n = 0; n < 4; ++n)
          activate(n);
      return;
    }
    set(full, v);
  }

  const sb::sim::clock* clock_;
  std::array<std::array<std::uint8_t, 256>, 16> mem_{};
  std::array<std::uint64_t, 4> active_num_{};
  std::array<std::uint32_t, 4> active_den_{};
  std::uint64_t powered_at_ = 0, cal_until_ = 0, lol_until_ = 0, phase_t_ = 0;
  long double phase_ = 0;
  std::uint8_t page_ = 0, addr_ = 0, sticky_ = 0;
  unsigned index_ = 0;
  bool io_vdd_ = false, in_preamble_ = false, reset_seen_ = false;
};

} // namespace vtr::skyworks::testing
