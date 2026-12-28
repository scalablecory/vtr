// One slice of the RP2350's PWM block (datasheet 12.5) as decision 0088's pwm::controller: a
// counter with two outputs, A and B, for tasks.
//
//   rp2350::pwm_slice<registers> slice(registers(rp2350::base::pwm), 0, 150'000'000);
//   auto fan = slice.attach(0);                              // output A: GPIO 0 or 16
//   co_await fan->apply(pwm::duty(25'000, 0.30));
//   ...                                                      // slice.poll() in the loop
//
// The two outputs have one counter, so one period: an `apply` of another period is `unsupported`
// while the other output is enabled, also at 0 %. Their duties and polarities are their own.
//
// When a waveform is in effect:
//  - A new duty at the counter's next wrap. The chip takes it over then, so no pulse is cut.
//  - A new period or polarity: the output goes to its inactive level at the next wrap, and the
//    new waveform begins as soon as poll() has seen that. Between them the output is inactive
//    for as long as the loop takes to come round.
//  - From a stopped slice at once.
// From the first register written for it, an apply can no longer be withdrawn.
//
// A slice that waits for a wrap raises PWM_IRQ_WRAP_0 (pwm_interrupt_line). Its poll() then goes
// on; without the interrupt, poll() has to come round by itself. The wait has no limit in time:
// the counter runs from the processor's own clock, so it stands still only when the program does.
//
// The composition takes the block out of its reset, sets `function::pwm` on the pins
// (pwm_slice_of, pwm_output_of), and polls.
//
// An assumption about the hardware: TOP and CC written while the slice is stopped are in effect
// when it starts. The datasheet (12.5.2.3) says only that a running slice takes them over at its
// wrap; Raspberry Pi's reference of its SDK says of pwm_set_wrap that a write to a stopped one
// "is latched in immediately". Nothing here has run on a chip.
//
// Not here: phase-correct counting, counting the edges of pin B, the divider's sixteenths (their
// periods differ from one another by a clock cycle), slices 8 to 11, which no pin of the smaller
// package has.
//
// Context: one core, and no interrupt handler.
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <new>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

// The PWM block's registers (12.5.3, Tables 1184 to 1189).
namespace pwm_regs {
// Of each slice, 0x14 apart.
inline constexpr std::uint32_t csr = 0x00, div = 0x04, ctr = 0x08, cc = 0x0c, top = 0x10,
                               slice_size = 0x14;
inline constexpr std::uint32_t csr_en = 1u << 0, csr_ph_correct = 1u << 1, csr_a_inv = 1u << 2,
                               csr_b_inv = 1u << 3, csr_divmode = 3u << 4;
inline constexpr std::uint32_t div_int_shift = 4;
inline constexpr std::uint32_t cc_b_shift = 16;
// Of the block: a bit per slice.
inline constexpr std::uint32_t en = 0xf0, intr = 0xf4, irq0_inte = 0xf8, irq0_intf = 0xfc,
                               irq0_ints = 0x100;
} // namespace pwm_regs

// PWM_IRQ_WRAP_0's line at the processor (datasheet 3.2).
inline constexpr unsigned pwm_interrupt_line = 8;

// The slice (0 to 7) and the output (0: A, 1: B) of GPIO 0 to 31 (Table 1183).
[[nodiscard]] constexpr unsigned pwm_slice_of(unsigned pin) noexcept { return pin / 2 % 8; }
[[nodiscard]] constexpr unsigned pwm_output_of(unsigned pin) noexcept { return pin % 2; }

// A period as the counter counts it.
struct pwm_period {
  std::uint32_t divider = 0; // clock cycles a count, 1 to 255
  std::uint32_t counts = 0;  // TOP + 1
  friend constexpr bool operator==(const pwm_period&, const pwm_period&) = default;
};
// The fewest counts, for quarter steps of the duty; and the most, so that a duty of the whole
// period still fits CC's 16 bits.
inline constexpr std::uint32_t pwm_min_counts = 4, pwm_max_counts = 0xffff, pwm_max_divider = 255;

// The period for `ticks` clock cycles with the finest steps of the duty: the smallest divider that
// reaches so far, and with it the nearest. `ticks` is from pwm_min_counts to pwm_max_counts *
// pwm_max_divider.
[[nodiscard]] constexpr pwm_period pwm_period_of(std::uint32_t ticks) noexcept {
  const std::uint32_t divider = (ticks + pwm_max_counts - 1) / pwm_max_counts;
  const std::uint32_t counts = (ticks + divider / 2) / divider;
  // Between the longest period of one divider and the first of the next.
  const std::uint32_t longest = pwm_max_counts * (divider - 1), here = counts * divider;
  if (here <= longest || (here > ticks && ticks - longest < here - ticks && divider > 1))
    return {divider - 1, pwm_max_counts};
  return {divider, counts};
}

// See the top of this file. Neither copied nor moved: its outputs point at it. `Bus` is a
// regs::bus over the whole PWM block.
template <regs::bus Bus>
class pwm_slice {
public:
  // One output (a pwm::channel). Move-only; its end frees the output and leaves the pin as it
  // is. The slice outlives it.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept : of_(std::exchange(other.of_, nullptr)), n_(other.n_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        release();
        of_ = std::exchange(other.of_, nullptr);
        n_ = other.n_;
      }
      return *this;
    }
    ~channel() { release(); }

    // One that was moved from, or made without a slice, refuses with invalid_argument.
    [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept {
      return of_ == nullptr ? std::unexpected(pwm::error::invalid_argument) : of_->quantize(wave);
    }
    // Panics for a channel without a slice.
    pwm::apply_awaiter apply(const pwm::waveform& wave, io::cancel_token stop = {}) noexcept {
      if (of_ == nullptr)
        vtr::panic("rp2350: apply() of a PWM channel that was moved from");
      return {of_->outputs_[n_].slot, of_->quantize(wave), stop};
    }
    [[nodiscard]] pwm::waveform current() const noexcept {
      return of_ == nullptr ? pwm::waveform{} : of_->outputs_[n_].slot.current();
    }

  private:
    friend class pwm_slice;
    channel(pwm_slice* of, unsigned n) noexcept : of_(of), n_(n) {}
    void release() noexcept {
      if (of_ != nullptr)
        of_->outputs_[n_].taken = false;
      of_ = nullptr;
    }
    pwm_slice* of_ = nullptr;
    unsigned n_ = 0;
  };
  using channel_type = channel;

  // Slice `number`, 0 to 7, of the block at `bus`, which counts `clock_hz`, the processor's
  // clock, at most 1 GHz. Writes nothing.
  pwm_slice(Bus bus, unsigned number, std::uint32_t clock_hz) noexcept
      : bus_(bus), number_(number), clock_hz_(clock_hz) {}
  pwm_slice(const pwm_slice&) = delete;
  pwm_slice& operator=(const pwm_slice&) = delete;

  // An output, 0 for A and 1 for B: invalid_argument for another one, in_use when it is taken.
  // `idle` inverted: the output is high until the first apply is in effect, and stays so when
  // that is refused. The block is out of its reset then: this writes to it.
  [[nodiscard]] pwm::result<channel> attach(std::uint32_t which,
                                            pwm::polarity idle = pwm::polarity::normal) noexcept {
    if (which >= outputs_.size())
      return std::unexpected(pwm::error::invalid_argument);
    if (std::exchange(outputs_[which].taken, true))
      return std::unexpected(pwm::error::in_use);
    if (idle == pwm::polarity::inverted) {
      pwm::update_slot& slot = outputs_[which].slot;
      slot.~update_slot();
      ::new (&slot) pwm::update_slot(pwm::waveform{.polarity = idle});
      inverted_ |= inversion_of(which);
      write(pwm_regs::csr, inverted_ | (running_ ? pwm_regs::csr_en : 0u));
    }
    return channel(this, which);
  }

  // The slice stops where it is, and both pins go low, as they were before the first apply. For
  // the end of the program: what waits for an apply is not resumed. Touches nothing when nothing
  // was put out, so the block may be in its reset then.
  void stop() noexcept {
    if (!running_ && inverted_ == 0)
      return;
    set(pwm_regs::irq0_inte + alias_clr, bit());
    write(pwm_regs::csr, 0);
    write(pwm_regs::cc, 0);
    levels_ = {};
    period_ = {};
    inverted_ = 0;
    running_ = false;
  }

  // An io::event_source: takes the outputs' waveforms on, and resumes the applies that are
  // decided. True when it resumed one.
  bool poll() noexcept;

private:
  struct output {
    pwm::update_slot slot;
    bool taken = false;
    bool waiting = false; // for the wrap that takes CC over
  };

  [[nodiscard]] std::uint32_t bit() const noexcept { return 1u << number_; }
  [[nodiscard]] static constexpr std::uint32_t inversion_of(unsigned which) noexcept {
    return which == 0 ? pwm_regs::csr_a_inv : pwm_regs::csr_b_inv;
  }
  // A register of the slice, and one of the block.
  void write(std::uint32_t reg, std::uint32_t value) noexcept {
    set(pwm_regs::slice_size * number_ + reg, value);
  }
  void set(std::uint32_t offset, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(offset, value);
  }

  [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept;
  // A waveform as the counter makes it: `active` counts of the period.
  struct shape {
    pwm_period period;
    std::uint32_t active;
  };
  // Of an enabled one that quantize() takes. The quantized one has the same shape.
  [[nodiscard]] shape shape_of(const pwm::waveform& wave) const noexcept {
    const pwm_period period =
        pwm_period_of(static_cast<std::uint32_t>(pwm::to_ticks(wave.period_ns, clock_hz_)));
    const auto high = static_cast<std::uint32_t>(pwm::to_ticks(wave.duty_ns, clock_hz_));
    const std::uint32_t active = (high + period.divider / 2) / period.divider;
    return {period, active < period.counts ? active : period.counts};
  }
  [[nodiscard]] std::uint32_t to_ns(const pwm_period& period, std::uint32_t counts) const noexcept {
    return pwm::to_ns(std::uint64_t{counts} * period.divider, clock_hz_);
  }
  void write_level(unsigned n, std::uint32_t counts) noexcept {
    levels_[n] = static_cast<std::uint16_t>(counts);
    write(pwm_regs::cc, levels_[0] | std::uint32_t{levels_[1]} << pwm_regs::cc_b_shift);
  }
  // CC was written: the next wrap takes it over. A wrap between the two is not seen, and the
  // one after it is reported: late by a period, and never early.
  void await_wrap(unsigned n) noexcept {
    set(pwm_regs::intr, bit());
    set(pwm_regs::irq0_inte + alias_set, bit());
    outputs_[n].waiting = true;
  }
  // Whether output `n` needs the counter as it is.
  [[nodiscard]] bool runs(unsigned n) const noexcept {
    return outputs_[n].waiting || outputs_[n].slot.current().enabled;
  }
  // The next step of an output toward the waveform that is asked for.
  void advance(unsigned which) noexcept;

  Bus bus_;
  unsigned number_;
  std::uint32_t clock_hz_;
  std::array<output, 2> outputs_{};
  std::array<std::uint16_t, 2> levels_{}; // CC as written, in effect unless the output waits
  pwm_period period_{};                   // DIV and TOP as written
  std::uint32_t inverted_ = 0;            // CSR's two inversions as written
  bool running_ = false;                  // CSR's EN as written
};

template <regs::bus Bus>
pwm::result<pwm::waveform> pwm_slice<Bus>::quantize(const pwm::waveform& wave) const noexcept {
  const auto checked = pwm::quantize(wave, clock_hz_, pwm_min_counts,
                                     std::uint64_t{pwm_max_counts} * pwm_max_divider);
  if (!checked || !checked->enabled)
    return checked;
  const shape counted = shape_of(wave);
  pwm::waveform made = *checked;
  made.period_ns = to_ns(counted.period, counted.period.counts);
  made.duty_ns = to_ns(counted.period, counted.active);
  return made;
}

template <regs::bus Bus>
bool pwm_slice<Bus>::poll() noexcept {
  if ((outputs_[0].waiting || outputs_[1].waiting) &&
      (bus_.template read<std::uint32_t>(pwm_regs::intr) & bit()) != 0) {
    set(pwm_regs::irq0_inte + alias_clr, bit());
    set(pwm_regs::intr, bit());
    for (output& each : outputs_)
      if (std::exchange(each.waiting, false))
        each.slot.boundary(); // changes nothing for one that only went to its inactive level
  }
  bool any = false;
  for (unsigned n = 0; n < outputs_.size(); ++n) {
    pwm::update_slot& slot = outputs_[n].slot;
    while (slot.service()) // what was canceled or replaced before a register was written for it
      any = true;
    advance(n);
    while (slot.service()) // what a resumed task applies is for the next poll()
      any = true;
  }
  if (running_ && !runs(0) && !runs(1)) {
    write(pwm_regs::csr, inverted_);
    running_ = false;
  }
  return any;
}

template <regs::bus Bus>
void pwm_slice<Bus>::advance(unsigned which) noexcept {
  output& out = outputs_[which];
  pwm::update_slot& slot = out.slot;
  if (out.waiting)
    return;
  if (slot.dirty())
    slot.commit();
  if (!slot.committed())
    return;

  const pwm::waveform wanted = slot.target();
  const std::uint32_t inversion = inversion_of(which);
  const std::uint32_t turned =
      wanted.polarity == pwm::polarity::inverted ? inverted_ | inversion : inverted_ & ~inversion;
  const shape next = wanted.enabled ? shape_of(wanted) : shape{period_, 0};
  const bool other_period = next.period != period_;
  if (other_period && runs(1 - which))
    return slot.fail(pwm::error::unsupported);

  // Neither can change under a pulse: to the inactive level first.
  if ((other_period || turned != inverted_) && running_ && levels_[which] != 0) {
    write_level(which, 0);
    return await_wrap(which);
  }
  if (turned != inverted_) {
    inverted_ = turned;
    write(pwm_regs::csr, inverted_ | (running_ ? pwm_regs::csr_en : 0u));
  }
  if (wanted.enabled && (other_period || !running_)) {
    write(pwm_regs::csr, inverted_); // stopped: what follows is in effect at once
    write(pwm_regs::div, next.period.divider << pwm_regs::div_int_shift);
    write(pwm_regs::top, next.period.counts - 1);
    write(pwm_regs::ctr, 0);
    write_level(which, next.active);
    write(pwm_regs::csr, inverted_ | pwm_regs::csr_en);
    period_ = next.period;
    running_ = true;
  } else if (levels_[which] != next.active) {
    write_level(which, next.active);
    slot.written();
    return await_wrap(which);
  }
  slot.written();
  slot.boundary();
}

} // namespace vtr::rp2350
