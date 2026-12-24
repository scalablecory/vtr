// Register model of the TMP117 (SNOSD82D), written from its datasheet, for tests, examples
// and simulated boards: a byte-level target on the simulated I2C bus of
// vtr/serial_bus/sim.hpp. Not for images.
//
// Modelled: registers 0x00 to 0x08 and 0x0F behind the pointer; a POR load of 1.5 ms
// (EEPROM_Busy set, configuration and limit writes ignored); conversions of 15.5 ms per
// averaged conversion; Data_Ready set at the end of one and cleared by reading the
// configuration or temperature register; one-shot mode returns to shutdown afterwards;
// the soft reset reloads the EEPROM's values (2 ms). Not modelled: the alert limits'
// comparison, the ALERT pin, EEPROM programming's effect on the stored values, SMBus
// timeout and general-call reset. Fault switches: another identity (`device_id`), a
// conversion that never finishes, an EEPROM that stays busy, an address that is NAKed.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::ti::testing {

namespace sb = vtr::serial_bus;

// One TMP117: attach it to an address of a sim::i2c_controller and set the temperature it
// measures. It converts in the simulated clock's time.
class tmp117_model final : public sb::sim::i2c_target {
public:
  // `clock` must outlive the model.
  explicit tmp117_model(const sb::sim::clock& clock) noexcept : clock_(&clock) { power_on(); }

  // The die's temperature, °C.
  double celsius = 25.0;
  // Faults.
  std::uint16_t device_id = 0x0117;
  bool never_converts = false;
  bool eeprom_stuck = false;
  bool nak = false;
  // What the driver did.
  std::uint64_t ignored_writes = 0, conversions = 0, eeprom_programs = 0, bad_pointer = 0;

  void power_on() noexcept {
    regs_ = {};
    regs_[0x00] = 0x8000;
    regs_[0x01] = 0x0220;
    regs_[0x02] = 0x6000;
    regs_[0x03] = 0x8000;
    regs_[0x05] = 0x1234;
    regs_[0x06] = 0x5678;
    regs_[0x08] = 0x9ABC;
    busy_until_ = clock_->now_us() + 1'500;
    pointer_ = 0;
    converting_ = false;
    schedule_continuous();
  }

  [[nodiscard]] std::uint16_t reg(std::uint8_t at) const noexcept { return regs_[at & 0x0F]; }
  [[nodiscard]] unsigned mode() const noexcept { return (regs_[1] >> 10) & 3u; }

  bool start(bool read) noexcept override {
    if (nak)
      return false;
    (void)read; // the pointer carries over from the last write
    update();
    index_ = 0;
    return true;
  }
  bool write(std::uint8_t byte) noexcept override {
    if (index_ == 0) {
      if (byte > 0x0F || (byte > 0x08 && byte != 0x0F))
        ++bad_pointer;
      pointer_ = byte & 0x0F;
    } else if (index_ == 1) {
      hi_ = byte;
    } else if (index_ == 2) {
      store(static_cast<std::uint16_t>(hi_ << 8 | byte));
    }
    ++index_;
    return true;
  }
  std::uint8_t read() noexcept override {
    if (index_ == 0) {
      latched_ = value(pointer_);
      if (pointer_ == 0x00 || pointer_ == 0x01) // Data_Ready, and the alert flags, cleared
        regs_[1] &= static_cast<std::uint16_t>(~0xE000u);
    }
    const auto b = static_cast<std::uint8_t>(index_ == 0   ? latched_ >> 8
                                             : index_ == 1 ? latched_
                                                           : 0xFF);
    ++index_;
    return b;
  }

private:
  [[nodiscard]] bool busy() const noexcept {
    return eeprom_stuck || clock_->now_us() < busy_until_;
  }
  [[nodiscard]] std::uint16_t value(std::uint8_t r) const noexcept {
    if (r == 0x0F)
      return device_id;
    std::uint16_t v = regs_[r];
    if (r == 0x01) {
      v = static_cast<std::uint16_t>(v & ~0x1000u);
      if (busy())
        v |= 0x1000;
      if (((v >> 10) & 3u) == 2) // MOD 10 reads back 00
        v = static_cast<std::uint16_t>(v & ~0x0C00u);
    }
    if (r == 0x04)
      v = static_cast<std::uint16_t>((v & 0x8000u) | (busy() ? 0x4000u : 0u));
    return v;
  }
  static std::uint32_t averages(std::uint16_t c) noexcept {
    constexpr std::array<std::uint32_t, 4> n{1, 8, 32, 64};
    return n[(c >> 5) & 3u];
  }
  static std::uint64_t cycle_us(std::uint16_t c) noexcept {
    constexpr std::array<std::uint64_t, 8> t{15'500,    125'000,   250'000,   500'000,
                                             1'000'000, 4'000'000, 8'000'000, 16'000'000};
    return t[(c >> 7) & 7u];
  }
  void schedule_continuous() noexcept {
    const unsigned m = mode();
    if (m == 0 || m == 2) {
      converting_ = true;
      done_at_ = std::max(busy_until_, clock_->now_us()) + 15'500 * averages(regs_[1]);
    }
  }
  void store(std::uint16_t v) noexcept {
    if (pointer_ == 0x00 || pointer_ == 0x0F)
      return; // read-only
    if (pointer_ == 0x04) {
      regs_[4] = static_cast<std::uint16_t>(v & 0x8000u);
      return;
    }
    if (busy()) { // POR load or programming: configuration and limits are not written
      ++ignored_writes;
      return;
    }
    if ((regs_[4] & 0x8000u) != 0)
      ++eeprom_programs;
    if (pointer_ != 0x01) {
      regs_[pointer_] = v;
      return;
    }
    if ((v & 0x0002u) != 0) { // soft reset
      power_on();
      busy_until_ = clock_->now_us() + 2'000;
      schedule_continuous();
      return;
    }
    regs_[1] = static_cast<std::uint16_t>((regs_[1] & 0xF000u) | (v & 0x0FFCu));
    const unsigned m = mode();
    if (m == 3) {
      converting_ = true;
      done_at_ = clock_->now_us() + 15'500 * averages(regs_[1]);
    } else if (m == 1) {
      converting_ = false;
    } else {
      schedule_continuous();
    }
  }
  void update() noexcept {
    while (converting_ && !never_converts && clock_->now_us() >= done_at_)
      complete();
  }
  void complete() noexcept {
    ++conversions;
    const long raw = std::lround(celsius * 128.0);
    regs_[0] = static_cast<std::uint16_t>(static_cast<std::int16_t>(raw < -32768  ? -32768
                                                                    : raw > 32767 ? 32767
                                                                                  : raw));
    regs_[1] |= 0x2000;
    if (mode() == 3) {
      regs_[1] = static_cast<std::uint16_t>((regs_[1] & ~0x0C00u) | 0x0400u); // to shutdown
      converting_ = false;
    } else {
      done_at_ += std::max<std::uint64_t>(cycle_us(regs_[1]), 15'500 * averages(regs_[1]));
    }
  }

  const sb::sim::clock* clock_;
  std::array<std::uint16_t, 16> regs_{};
  std::uint64_t busy_until_ = 0, done_at_ = 0;
  std::uint16_t latched_ = 0;
  std::uint8_t pointer_ = 0, hi_ = 0;
  unsigned index_ = 0;
  bool converting_ = false;
};

} // namespace vtr::ti::testing
