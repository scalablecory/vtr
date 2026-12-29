// Register model of the RP2350's ADC (datasheet 12.4) with a time that passes, for tests and
// examples on a host: `registers.bus()` is the driver's bus, and advance() lets clk_adc run. Not
// for images.
//
// Modelled: EN, and READY some cycles after it (12.4.3); TS_EN; START_ONCE, and START_MANY with
// DIV's pace; a conversion of 96 cycles that takes the input's voltage at its start; AINSEL;
// RESULT, ERR and ERR_STICKY; the FIFO of 8 with its ERR bits, LEVEL, EMPTY, FULL, THRESH, OVER and
// UNDER; INTR, INTE, INTF and INTS. A conversion that runs when START_MANY is cleared still lands.
// The converter is an ideal one, with `noise` on top. What goes wrong, as the datasheet has it:
//
//   2.1.4      without clk_adc an access ends in a bus fault: here in a panic with that name
//   12.4.3.2   a trigger that comes while a conversion runs is ignored
//   12.4.3.4   a sample that comes to a full FIFO is lost, and the FIFO keeps what it has
//
// Not modelled: round robin, 8-bit samples, DREQ (a write of any is counted in `unmodelled`); what
// the crossing into clk_adc costs, beyond `cycles_per_access`.
//
// Each assumption of adc.hpp has a knob: `ready_after`, `ready_lags`, `settles_after`,
// `hangs_for_good`.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/adc.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The block, and what lies at its inputs.
class adc_model {
public:
  static constexpr std::uint32_t depth = 8;
  using sp = space<9>;
  sp registers;

  std::array<std::uint64_t, 5> input_uv{0, 0, 0, 0, 706'000}; // 27 degrees at the sensor
  std::uint32_t reference_uv = 3'300'000;
  std::uint32_t sensor_lowers_uv = 0; // the reference, while TS_EN is set: the sensor's current
  // Added to each code, one after the other and again from the first.
  std::array<int, 4> noise{};

  // --- what the chip may do otherwise -------------------------------------------------------
  std::uint32_t ready_after = 100;      // cycles from EN to READY
  std::uint32_t ready_lags = 0;         // cycles for which READY stays up after a start
  std::uint32_t settles_after = 48'000; // cycles from TS_EN to a sensor that is right
  bool hangs_for_good = false;          // EN off and on does not end a hang
  // --- faults to plant ----------------------------------------------------------------------
  bool flag_next = false; // the next conversion has ERR
  bool hang_next = false; // the next conversion never ends
  bool dead = false;      // clk_adc stands still: any access is a bus fault

  // --- what was seen ------------------------------------------------------------------------
  unsigned unmodelled = 0;
  unsigned started_busy = 0; // a START_ONCE while a conversion ran, or before READY
  unsigned conversions = 0;
  unsigned lost = 0; // samples for which the FIFO had no room
  // How far clk_adc runs with each access of the driver. 0 where a board has its own time.
  std::uint32_t cycles_per_access = 1;

  adc_model() {
    namespace r = adc_regs;
    using regs::access;
    registers.add(r::cs, 4, access::rw, 0, &on_status, &on_control, this);
    registers.add(r::result, 4, access::ro);
    registers.add(r::fcs, 4, access::rw, 0, &on_fifo_status, &on_fifo_control, this);
    registers.add(r::fifo, 4, access::ro, 0, &on_pop, nullptr, this);
    registers.add(r::div, 4, access::rw, 0, nullptr, &on_plain, this);
    registers.add(r::intr, 4, access::ro, 0, &on_raw, nullptr, this);
    registers.add(r::inte, 4, access::rw, 0, nullptr, &on_plain, this);
    registers.add(r::intf, 4, access::rw, 0, nullptr, &on_plain, this);
    registers.add(r::ints, 4, access::ro, 0, &on_masked, nullptr, this);
  }
  adc_model(const adc_model&) = delete;

  // What an access becomes while clk_adc stands: it stalls, and after 65,535 cycles the bridge
  // gives it up (2.1.4).
  [[noreturn]] static void bus_fault() noexcept {
    vtr::panic("adc_model: a bus fault: the ADC was accessed while clk_adc stood still");
  }
  // clk_adc runs for so many cycles.
  void advance(std::uint64_t cycles) noexcept {
    if (dead)
      return;
    for (const std::uint64_t end = now_ + cycles * 256;;) {
      const std::uint64_t next = sampled_ ? done_at_ : began_at_;
      if (!busy_ || hung_ || next > end) {
        now_ = end;
        return;
      }
      now_ = next;
      if (sampled_)
        land();
      else
        sample();
    }
  }
  // Cycles until a conversion ends that raises the interrupt, or 0 when none will.
  [[nodiscard]] std::uint64_t until_interrupt() const noexcept {
    if (dead || hung_ || !busy_ || (reg(adc_regs::inte) & 1u) == 0)
      return 0;
    const std::uint64_t first = done_at_ - now_;
    const std::uint32_t missing = threshold() > level_ ? threshold() - level_ : 1;
    const bool many = (reg(adc_regs::cs) & adc_regs::cs_start_many) != 0;
    if (threshold() == 0 || (missing > 1 && !many))
      return 0;
    return (first + (missing - 1) * period() + 255) / 256;
  }
  [[nodiscard]] bool interrupt() const noexcept { return masked() != 0; }
  [[nodiscard]] bool powered() const noexcept { return (reg(adc_regs::cs) & adc_regs::cs_en) != 0; }

  // As after a reset of the block.
  void reset() noexcept {
    for (const std::uint32_t at : {adc_regs::cs, adc_regs::result, adc_regs::fcs, adc_regs::div,
                                   adc_regs::inte, adc_regs::intf})
      registers.poke(at, 0);
    was_ = head_ = level_ = 0;
    busy_ = hung_ = over_ = under_ = failed_ = sticky_ = false;
  }

private:
  [[nodiscard]] std::uint32_t reg(std::uint32_t which) const noexcept {
    return static_cast<std::uint32_t>(registers.peek(which));
  }
  [[nodiscard]] std::uint32_t threshold() const noexcept {
    return (reg(adc_regs::fcs) >> adc_regs::fcs_thresh_shift) & 0xf;
  }
  [[nodiscard]] std::uint32_t raw() const noexcept {
    return threshold() != 0 && level_ >= threshold() ? 1u : 0u;
  }
  [[nodiscard]] std::uint32_t masked() const noexcept {
    return (raw() | reg(adc_regs::intf)) & reg(adc_regs::inte);
  }
  // From one start to the next with START_MANY, in 256ths of a cycle: DIV = 0 is one conversion
  // behind the other. Else the first trigger counts that comes after the conversion's last cycle
  // (12.4.3.2: "generally n will be >= 96", so one in that cycle is taken as too early).
  [[nodiscard]] std::uint64_t period() const noexcept {
    const std::uint32_t div = reg(adc_regs::div) & 0xff'ffffu;
    if (div == 0)
      return conversion;
    const std::uint64_t shortest = std::uint64_t{div >> adc_regs::div_int_shift} + 1;
    return (std::uint64_t{div} + 256) * (conversion / 256 / shortest + 1);
  }
  void begin(std::uint64_t at) noexcept {
    busy_ = true;
    began_at_ = at;
    done_at_ = at + conversion;
    hung_ = hang_next;
    hang_next = false;
    sampled_ = false;
    if (at <= now_)
      sample();
  }
  // The input is taken at the start: AINSEL can change while it converts.
  void sample() noexcept {
    held_ = code();
    sampled_ = true;
  }
  [[nodiscard]] std::uint32_t code() noexcept {
    const std::uint32_t input =
        (reg(adc_regs::cs) & adc_regs::cs_ainsel_mask) >> adc_regs::cs_ainsel_shift;
    if (input >= input_uv.size())
      return 0;
    if (input == 4 && ((reg(adc_regs::cs) & adc_regs::cs_ts_en) == 0 || began_at_ < warm_at_))
      return 0;
    const bool sensor_on = (reg(adc_regs::cs) & adc_regs::cs_ts_en) != 0;
    const std::uint32_t full = reference_uv - (sensor_on ? sensor_lowers_uv : 0);
    const std::int64_t ideal = static_cast<std::int64_t>(input_uv[input] * 4096 / full) +
                               noise[conversions % noise.size()];
    return static_cast<std::uint32_t>(ideal < 0 ? 0 : ideal > 4095 ? 4095 : ideal);
  }
  void land() noexcept {
    const std::uint32_t got = held_;
    ++conversions;
    failed_ = flag_next;
    sticky_ = sticky_ || failed_;
    flag_next = false;
    registers.poke(adc_regs::result, got);
    const std::uint32_t fcs = reg(adc_regs::fcs);
    if ((fcs & adc_regs::fcs_en) != 0) {
      if (level_ == depth) {
        over_ = true;
        ++lost;
      } else {
        const bool marked = failed_ && (fcs & adc_regs::fcs_err) != 0;
        entries_[(head_ + level_) % depth] = got | (marked ? adc_regs::fifo_err : 0u);
        ++level_;
      }
    }
    busy_ = false;
    if ((reg(adc_regs::cs) & adc_regs::cs_start_many) != 0)
      begin(began_at_ + period());
  }

  // Of each access.
  static adc_model& self(void* of) noexcept {
    auto& it = *static_cast<adc_model*>(of);
    if (it.dead)
      bus_fault();
    return it;
  }
  static void on_plain(void* of, sp::slot&, std::uint64_t) noexcept { (void)self(of); }
  static std::uint64_t on_status(void* of, sp::slot& reg) noexcept {
    adc_model& it = self(of);
    it.advance(it.cycles_per_access);
    const bool runs = it.busy_ && it.now_ >= it.began_at_ + std::uint64_t{it.ready_lags} * 256;
    const bool up = it.powered() && it.now_ >= it.awake_at_ && !runs;
    return reg.value | (up ? adc_regs::cs_ready : 0u) | (it.failed_ ? adc_regs::cs_err : 0u) |
           (it.sticky_ ? adc_regs::cs_err_sticky : 0u);
  }
  static void on_control(void* of, sp::slot& reg, std::uint64_t written) noexcept {
    adc_model& it = self(of);
    const auto now = static_cast<std::uint32_t>(written);
    const std::uint32_t was = it.was_;
    if ((now & adc_regs::cs_rrobin_mask) != 0)
      ++it.unmodelled;
    if ((now & adc_regs::cs_err_sticky) != 0)
      it.sticky_ = false;
    const std::uint32_t kept =
        adc_regs::cs_en | adc_regs::cs_ts_en | adc_regs::cs_start_many | adc_regs::cs_ainsel_mask;
    reg.value = it.was_ = now & kept;
    if ((now & ~was & adc_regs::cs_en) != 0)
      it.awake_at_ = it.now_ + std::uint64_t{it.ready_after} * 256;
    if ((now & ~was & adc_regs::cs_ts_en) != 0)
      it.warm_at_ = it.now_ + std::uint64_t{it.settles_after} * 256;
    if ((now & adc_regs::cs_en) == 0) {
      it.busy_ = it.busy_ && it.hangs_for_good;
      return;
    }
    if (it.busy_ && it.began_at_ > it.now_ && (now & adc_regs::cs_start_many) == 0)
      it.busy_ = false; // the next of a series had not begun
    if ((now & (adc_regs::cs_start_once | (adc_regs::cs_start_many & ~was))) == 0)
      return;
    if (it.busy_ || it.now_ < it.awake_at_)
      ++it.started_busy;
    else
      it.begin(it.now_);
  }
  static std::uint64_t on_fifo_status(void* of, sp::slot& reg) noexcept {
    adc_model& it = self(of);
    it.advance(it.cycles_per_access);
    return reg.value | (it.level_ == 0 ? adc_regs::fcs_empty : 0u) |
           (it.level_ == depth ? adc_regs::fcs_full : 0u) | (it.under_ ? adc_regs::fcs_under : 0u) |
           (it.over_ ? adc_regs::fcs_over : 0u) | it.level_ << adc_regs::fcs_level_shift;
  }
  static void on_fifo_control(void* of, sp::slot& reg, std::uint64_t written) noexcept {
    adc_model& it = self(of);
    if ((written & (adc_regs::fcs_shift | adc_regs::fcs_dreq_en)) != 0)
      ++it.unmodelled;
    it.over_ = it.over_ && (written & adc_regs::fcs_over) == 0;
    it.under_ = it.under_ && (written & adc_regs::fcs_under) == 0;
    reg.value = written & (adc_regs::fcs_en | adc_regs::fcs_err |
                           std::uint64_t{0xf} << adc_regs::fcs_thresh_shift);
  }
  static std::uint64_t on_pop(void* of, sp::slot&) noexcept {
    adc_model& it = self(of);
    it.advance(it.cycles_per_access);
    if (it.level_ == 0) {
      it.under_ = true;
      return 0;
    }
    const std::uint32_t entry = it.entries_[it.head_];
    it.head_ = (it.head_ + 1) % depth;
    --it.level_;
    return entry;
  }
  static std::uint64_t on_raw(void* of, sp::slot&) noexcept { return self(of).raw(); }
  static std::uint64_t on_masked(void* of, sp::slot&) noexcept { return self(of).masked(); }

  static constexpr std::uint64_t conversion = 96 * 256;
  // Times in 256ths of a cycle.
  std::uint64_t now_ = 0, began_at_ = 0, done_at_ = 0, awake_at_ = 0, warm_at_ = 0;
  std::uint32_t was_ = 0;            // CS before the write that a hook sees
  std::uint32_t held_ = 0;           // the code of the conversion that runs
  bool busy_ = false, hung_ = false; // a conversion runs, or is to begin at began_at_
  bool sampled_ = false;             // and its input has been taken
  bool over_ = false, under_ = false, failed_ = false, sticky_ = false;
  std::array<std::uint32_t, depth> entries_{};
  std::uint32_t head_ = 0, level_ = 0;
};

} // namespace vtr::rp2350::testing
