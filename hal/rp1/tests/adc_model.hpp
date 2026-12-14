// rp1_adc_test's register model of RP1's ADC as an rp1_model block, in the virtual time of
// designware's vclock. Its layout is the RP2040's (RP2040 datasheet 4.9.6), which adc.hpp
// takes for RP1 (unverified; the RP1 datasheet documents no ADC registers).
//
// Modelled: CS.EN, TS_EN (input 4 reads 0 V without it), START_ONCE (one conversion
// `conversion_cycles` of the clock later; RESULT, READY and, with FCS.EN, a FIFO entry) and
// START_MANY (conversions every max(conversion_cycles, 1 + INT + FRAC / 256) cycles while it
// is set; clearing it lets the conversion in flight land); AINSEL; ERR and ERR_STICKY; FCS's
// EN, ERR (the entry's bit 15), LEVEL, THRESH, EMPTY, FULL, OVER (an entry pushed into a
// full FIFO is dropped) and UNDER (a read of the empty FIFO), both write one to clear; DIV;
// INTR.FIFO (LEVEL >= THRESH, THRESH not 0), INTE, INTF, INTS as (INTR | INTF) & INTE, whose
// level is the block's interrupt (`on_irq`). The converter is ideal: an input of V
// microvolts gives floor(V x 4096 / reference), clamped.
// Faults: `flag_next` (the next conversion has ERR), `stall_next` (the next conversion
// started never finishes), `clock_stopped` (no conversion finishes).
// Not modelled (each use counted in `unmodelled_use`): RROBIN, SHIFT, DREQ_EN, a write to
// RESULT or FIFO.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/rp1/adc.hpp>
#include <vtr/rp1/testing/block_models.hpp>
#include <vtr/time/time.hpp>

namespace rp1_tests {

class adc_model final : public vtr::rp1::testing::block_device {
public:
  explicit adc_model(std::uint32_t clock_hz = 48'000'000, std::uint32_t reference_uv = 3'300'000)
      : clock_hz_(clock_hz), reference_uv_(reference_uv) {}

  vtr::designware::testing::vclock clock;
  std::array<std::uint64_t, vtr::rp1::adc_inputs> input_uv{}; // the far side of each input
  std::uint32_t conversion_cycles = vtr::rp1::adc_conversion_cycles;
  bool clock_stopped = false;
  bool flag_next = false;  // the next conversion has ERR
  bool stall_next = false; // the next conversion started never finishes (a later start
                           // replaces it)
  void* hook_ctx = nullptr;
  void (*on_irq)(void* ctx, bool level) = nullptr; // the INTS level, on every change

  unsigned unmodelled_use = 0;
  unsigned cs_reads = 0;    // reads of CS (3.3.1.1: each one slows RIO)
  unsigned conversions = 0; // finished, the dropped ones included
  unsigned dropped = 0;     // entries pushed into a full FIFO
  unsigned fifo_underflows = 0;

  [[nodiscard]] bool irq() const noexcept { return masked() != 0; }
  [[nodiscard]] bool running() const noexcept { return busy_; }

  // --- time ---------------------------------------------------------------------------------
  [[nodiscard]] vtr::time::instant next_due() const noexcept {
    return busy_ && !clock_stopped ? done_at_ : vtr::time::instant::max();
  }
  void advance_to(vtr::time::instant t) noexcept {
    while (busy_ && !clock_stopped && done_at_ <= t) {
      clock.at = done_at_;
      convert();
    }
    clock.at = t;
  }

  // --- the block's registers ----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept override {
    using namespace vtr::rp1::adc_regs;
    switch (off) {
    case cs:
      ++cs_reads;
      return cs_ | (busy_ ? 0u : cs_ready) | (err_ ? cs_err : 0u) |
             (err_sticky_ ? cs_err_sticky : 0u);
    case result:
      return result_;
    case fcs:
      return fcs_ | (level_ == 0 ? fcs_empty : 0u) | (level_ == depth ? fcs_full : 0u) |
             (over_ ? fcs_over : 0u) | (under_ ? fcs_under : 0u) | (level_ << fcs_level_shift);
    case fifo: {
      if (level_ == 0) {
        under_ = true;
        ++fifo_underflows;
        return 0;
      }
      const std::uint32_t e = fifo_[head_];
      head_ = (head_ + 1) % depth;
      --level_;
      signal();
      return e;
    }
    case vtr::rp1::adc_regs::div:
      return div_;
    case intr:
      return intr_value();
    case inte:
      return inte_;
    case intf:
      return intf_;
    case ints:
      return masked();
    default:
      ++unmodelled_use;
      return 0;
    }
  }
  void write(std::uint32_t off, std::uint32_t v) noexcept override {
    using namespace vtr::rp1::adc_regs;
    switch (off) {
    case cs: {
      if (v & cs_rrobin_mask)
        ++unmodelled_use;
      if (v & cs_err_sticky)
        err_sticky_ = false;
      const bool many_was = (cs_ & cs_start_many) != 0;
      cs_ = v & (cs_en | cs_ts_en | cs_start_many | cs_ainsel_mask);
      if (many_was && !(cs_ & cs_start_many) && busy_ && started_at_ > clock.at)
        busy_ = false; // the next free-running conversion had not begun
      if (!(cs_ & cs_en))
        break;
      if ((v & cs_start_once) && (!busy_ || stalled_))
        begin(conversion_cycles);
      if ((cs_ & cs_start_many) && !many_was && (!busy_ || stalled_))
        begin(conversion_cycles);
      break;
    }
    case fcs:
      if (v & (fcs_shift | fcs_dreq_en))
        ++unmodelled_use;
      if (v & fcs_over)
        over_ = false;
      if (v & fcs_under)
        under_ = false;
      fcs_ = v & (fcs_en | fcs_err | fcs_thresh_mask);
      break;
    case vtr::rp1::adc_regs::div:
      div_ = v & 0xff'ffffu;
      break;
    case inte:
      inte_ = v & int_fifo;
      break;
    case intf:
      intf_ = v & int_fifo;
      break;
    default:
      ++unmodelled_use;
      break;
    }
    signal();
  }

private:
  static constexpr std::uint32_t depth = vtr::rp1::adc_fifo_depth;

  [[nodiscard]] std::uint32_t intr_value() const noexcept {
    const std::uint32_t thresh =
        (fcs_ & vtr::rp1::adc_regs::fcs_thresh_mask) >> vtr::rp1::adc_regs::fcs_thresh_shift;
    return thresh != 0 && level_ >= thresh ? vtr::rp1::adc_regs::int_fifo : 0u;
  }
  [[nodiscard]] std::uint32_t masked() const noexcept { return (intr_value() | intf_) & inte_; }
  void signal() noexcept {
    const bool level = irq();
    if (level != last_irq_ && on_irq != nullptr)
      on_irq(hook_ctx, level);
    last_irq_ = level;
  }
  [[nodiscard]] vtr::time::duration span(std::uint64_t cycles_x256) const noexcept {
    return vtr::time::nanoseconds(
        static_cast<std::int64_t>(cycles_x256 * 1'000'000'000 / (std::uint64_t{clock_hz_} * 256)));
  }
  void begin(std::uint32_t cycles) noexcept {
    busy_ = true;
    started_at_ = clock.at;
    sampled_cs_ = cs_;
    stalled_ = stall_next;
    stall_next = false;
    done_at_ = stalled_ ? vtr::time::instant::max() : clock.at + span(std::uint64_t{cycles} * 256);
  }
  // The code of the input the conversion sampled (AINSEL and TS_EN as its start found them).
  [[nodiscard]] std::uint32_t code_now() const noexcept {
    const std::uint32_t input =
        (sampled_cs_ & vtr::rp1::adc_regs::cs_ainsel_mask) >> vtr::rp1::adc_regs::cs_ainsel_shift;
    if (input >= vtr::rp1::adc_inputs)
      return 0;
    if (input == vtr::rp1::adc_temperature_input && !(sampled_cs_ & vtr::rp1::adc_regs::cs_ts_en))
      return 0; // the sensor unpowered
    const std::uint64_t code = (input_uv[input] << 12) / reference_uv_;
    return static_cast<std::uint32_t>(code > 4095 ? 4095 : code);
  }
  void convert() noexcept {
    using namespace vtr::rp1::adc_regs;
    ++conversions;
    const bool flagged = flag_next;
    flag_next = false;
    err_ = flagged;
    err_sticky_ = err_sticky_ || flagged;
    result_ = code_now();
    if (fcs_ & fcs_en) {
      if (level_ == depth) {
        over_ = true;
        ++dropped;
      } else {
        fifo_[(head_ + level_) % depth] = result_ | (flagged && (fcs_ & fcs_err) ? fifo_err : 0u);
        ++level_;
      }
    }
    busy_ = false;
    if (cs_ & cs_start_many) { // the next one starts a period after this one did
      const std::uint64_t x256 = std::uint64_t{div_} + 256;
      const std::uint64_t conv_x256 = std::uint64_t{conversion_cycles} * 256;
      busy_ = true;
      started_at_ = started_at_ + span(x256 > conv_x256 ? x256 : conv_x256); // >= now
      done_at_ = started_at_ + span(conv_x256);
      sampled_cs_ = cs_;
    }
    signal();
  }

  std::uint32_t clock_hz_, reference_uv_;
  std::uint32_t sampled_cs_ = 0; // CS when the conversion in progress started
  std::uint32_t cs_ = 0, fcs_ = 0, div_ = 0, inte_ = 0, intf_ = 0, result_ = 0;
  bool busy_ = false, stalled_ = false, err_ = false, err_sticky_ = false, over_ = false,
       under_ = false;
  bool last_irq_ = false;
  std::array<std::uint32_t, depth> fifo_{};
  std::uint32_t head_ = 0, level_ = 0;
  vtr::time::instant started_at_{}, done_at_{};
};

} // namespace rp1_tests
