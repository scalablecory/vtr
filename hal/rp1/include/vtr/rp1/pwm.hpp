// RP1's PWM blocks (RP1 Peripherals 3.4, Tables 24 to 50: PWM0 and PWM1, four channels
// each, clocked from clk_pwm, 2.5.5) as decision 0088's pwm::controller, on a claimed block
// of the endpoint layer (rp1.hpp).
//
// What it gives:
//   pwm_block<W, Clock>   the controller on one claimed block: start(), attach(n) (a
//                         pwm::channel), poll() (an io::event_source), next_due(), route()
//   pwm_pin_function(pin, channel)  Table 4's cell carrying PWM0's channel on a bank 0 pin
//
// A channel runs in trailing-edge mode (3.4.4.1: the count runs 0 to RANGE and reloads, the
// output high while the count is below DUTY), inverted by CTRL.INVERT for pwm::polarity::
// inverted. A period is RANGE + 1 counts of clk_pwm (unverified: 3.4.4.1's "increments ...
// until it reaches RANGE. It then reloads at 0" read as RANGE + 1 counts; Linux pwm-rp1
// writes the period's counts without the -1), so periods of pwm_min_ticks to pwm_max_ticks
// counts are reached, and a duty of DUTY counts.
//
// When a waveform takes effect (decision 0088's update_slot decides the applies):
//  - From a stopped channel: CTRL, RANGE, DUTY and PHASE 0 are written, then the channel's
//    CHANn_EN with GLOBAL_CTRL.SET_UPDATE (Table 26: enables and CTRL change together on it).
//    The waveform is in effect when SET_UPDATE reads back 0 (it self-clears in the PWM clock
//    domain), which poll() checks every `update_poll`; a SET_UPDATE still set after
//    `update_bound` (clk_pwm stopped) fails the apply with timeout and clears CHANn_EN.
//  - On a running channel, same polarity: RANGE and DUTY are written, then CHANn_RELOAD is
//    cleared (INTR, write one to clear); both take effect at the channel's next counter
//    overflow (Table 26), which sets CHANn_RELOAD (Table 47). The overflow seen after the
//    clear is the boundary: an overflow between the writes and the clear only makes the
//    report one period late, never early.
//  - Disabling: DUTY 0 is written (the output goes to its inactive level at the next
//    overflow, which is when the disabled waveform is in effect); then CHANn_EN is cleared
//    with SET_UPDATE.
//  - A polarity change on a running channel goes through the inactive level: DUTY 0 to the
//    next overflow, the channel stopped, then started with the new CTRL (INVERT applied
//    mid-period would be a runt).
// A wait for an overflow is bounded by twice the old period plus `slack`; past it the apply
// fails with timeout and the waveform in effect is written again.
//
// Interrupts: the block has one level source (Table 2: PWM0 vector 5, PWM1 vector 41).
// With `interrupts`, INTE holds the CHANn_RELOAD bits of the channels waiting for an
// overflow (and nothing when none waits); poll(), run when the line is raised, then
// acknowledges the source. Without, poll() must run at next_due().
//
// Errors (decision 0096 item 4: outcomes are values): start() is invalid_argument for a
// block that is not PWM or a config valid() refuses, unsupported when clk_pwm's rate is not
// known (0) or above 1 GHz, fault when GLOBAL_CTRL reads all ones; attach() is fault before
// start(), then the concept's errors. A register reading all ones while an apply waits
// fails it with fault.
//
// The pins: the composition selects PWM0's function on the channel's pin
// (gpio_bank::select with pwm_pin_function). PWM1 has no pins in bank 0 (3.4.1).
//
// Not offered: the other modes of Table 31 (phase-correct, PDM, PPM, the serialisers,
// leading edge), the duty FIFO and its DMA, BIND and COMMON_RANGE, the sigma-delta
// modulator, PHASE offsets between channels.
//
// Context: one core, as gpio.hpp.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rp1 {

// PWM's registers (3.4.5, Table 25) and fields.
namespace pwm_regs {
inline constexpr std::uint32_t global_ctrl = 0x00, fifo_ctrl = 0x04, common_range = 0x08,
                               common_duty = 0x0c, duty_fifo = 0x10, intr = 0x54, inte = 0x58,
                               intf = 0x5c, ints = 0x60;
[[nodiscard]] constexpr std::uint32_t chan_ctrl(std::uint32_t channel) noexcept {
  return 0x14 + 16 * channel;
}
[[nodiscard]] constexpr std::uint32_t chan_range(std::uint32_t channel) noexcept {
  return 0x18 + 16 * channel;
}
[[nodiscard]] constexpr std::uint32_t chan_phase(std::uint32_t channel) noexcept {
  return 0x1c + 16 * channel;
}
[[nodiscard]] constexpr std::uint32_t chan_duty(std::uint32_t channel) noexcept {
  return 0x20 + 16 * channel;
}
// GLOBAL_CTRL (Table 26): CHANn_EN at bit n; SET_UPDATE (self-clearing).
inline constexpr std::uint32_t set_update = 1u << 31, chan_en_mask = 0xf;
[[nodiscard]] constexpr std::uint32_t chan_en(std::uint32_t channel) noexcept {
  return 1u << channel;
}
// CHANn_CTRL (Table 31): MODE 2:0, INVERT, BIND, USEFIFO, SDM, DITHER, FIFO_POP_MASK.
inline constexpr std::uint32_t ctrl_mode_mask = 0x7, mode_zero = 0, mode_trailing_edge = 1,
                               ctrl_invert = 1u << 3, ctrl_bind = 1u << 4, ctrl_usefifo = 1u << 5,
                               ctrl_sdm = 1u << 6, ctrl_fifo_pop_mask = 1u << 8;
// INTR, INTE, INTF, INTS (Tables 47 to 50): CHANn_RELOAD at bit 5 + n (write one to clear).
[[nodiscard]] constexpr std::uint32_t reload(std::uint32_t channel) noexcept {
  return 1u << (5 + channel);
}
inline constexpr std::uint32_t reload_mask = 0xfu << 5;
} // namespace pwm_regs

inline constexpr std::uint32_t pwm_channels = 4; // 3.4.2
// A period's counts: RANGE 1 up to RANGE 0xffff_fffe, so a duty of the whole period (DUTY
// RANGE + 1) still fits DUTY's 32 bits.
inline constexpr std::uint64_t pwm_min_ticks = 2, pwm_max_ticks = 0xffff'ffff;

// Whether `id` is a PWM block.
[[nodiscard]] constexpr bool is_pwm(block_id id) noexcept {
  return id == block_id::pwm0 || id == block_id::pwm1;
}

// The function of bank 0 pin `pin` that carries PWM0's channel `channel` (Table 4: GPIO 12
// to 15 a0 for channels 0 to 3, GPIO 18 and 19 a3 for channels 2 and 3); nothing when no
// cell of the pin does.
[[nodiscard]] constexpr std::optional<gpio_function>
pwm_pin_function(std::uint32_t pin, std::uint32_t channel) noexcept {
  if (pin >= 12 && pin <= 15 && channel == pin - 12)
    return gpio_function::a0;
  if ((pin == 18 && channel == 2) || (pin == 19 && channel == 3))
    return gpio_function::a3;
  return std::nullopt;
}

// A controller's configuration; copied in.
struct pwm_config {
  time::duration update_bound = time::milliseconds(1); // SET_UPDATE's self-clear
  time::duration update_poll = time::microseconds(10); // how often it is read meanwhile
  time::duration slack = time::milliseconds(2);        // added to an overflow wait's bound
  bool interrupts = false; // INTE set while a channel waits: the block's source wakes poll()
  // Refuses a bound or poll interval that is not positive and a negative slack.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return update_bound > time::duration::zero() && update_poll > time::duration::zero() &&
           slack >= time::duration::zero();
  }
};

// What the controller counted since it was built.
struct pwm_stats {
  std::uint64_t timeouts = 0; // applies failed by a bound
  std::uint64_t gone = 0;     // register reads of all ones
};

// One PWM block (see the header comment). Neither copied nor moved: its channels point at
// it. It keeps the block claimed; the chip and `clock` must outlive it.
template <window W, time::clock Clock>
class pwm_block {
public:
  // One channel of the block (pwm::channel). Move-only; destroying it frees the channel and
  // leaves its output as it is.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept : b_(std::exchange(other.b_, nullptr)), n_(other.n_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        reset();
        b_ = std::exchange(other.b_, nullptr);
        n_ = other.n_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept {
      return b_ == nullptr ? std::unexpected(pwm::error::invalid_argument) : b_->quantize(wave);
    }
    pwm::apply_awaiter apply(const pwm::waveform& wave, io::cancel_token cancel = {}) noexcept {
      return {b_->ch_[n_].slot, quantize(wave), cancel};
    }
    [[nodiscard]] pwm::waveform current() const noexcept {
      return b_ == nullptr ? pwm::waveform{} : b_->ch_[n_].slot.current();
    }
    [[nodiscard]] std::uint32_t index() const noexcept { return n_; }

  private:
    friend class pwm_block;
    channel(pwm_block* b, std::uint32_t n) noexcept : b_(b), n_(n) {}
    void reset() noexcept {
      if (b_ != nullptr)
        b_->bound_ &= ~(1u << n_);
      b_ = nullptr;
    }
    pwm_block* b_ = nullptr;
    std::uint32_t n_ = 0;
  };
  using channel_type = channel;

  // Nothing is written until start().
  pwm_block(peripheral<W>&& block, Clock& clock, const pwm_config& config = {}) noexcept
      : p_(std::move(block)), clock_(&clock), cfg_(config) {}
  pwm_block(const pwm_block&) = delete;
  pwm_block& operator=(const pwm_block&) = delete;

  // Stops every channel (CHANn_EN off with SET_UPDATE), masks and clears the reload
  // interrupts. Errors in the header comment; a refusal before any access for the first two.
  // Any refusal but in_use leaves the block not started.
  [[nodiscard]] pwm::result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return started_; }
  // Binds channel n: invalid_argument past pwm_channels, in_use when bound, fault before
  // start().
  [[nodiscard]] pwm::result<channel> attach(std::uint32_t index) noexcept;
  // What a channel would make of `wave` at clk_pwm (pwm::quantize between pwm_min_ticks and
  // pwm_max_ticks).
  [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept {
    return pwm::quantize(wave, p_.clock_hz(), pwm_min_ticks, pwm_max_ticks);
  }

  // --- io::event_source ---------------------------------------------------------------------
  // Moves every channel's update on and resumes the applies it decided, then acknowledges
  // the block's source. True if it resumed one.
  bool poll() noexcept;
  // When poll() must run again at the latest (instant::max() when nothing waits).
  [[nodiscard]] time::instant next_due() const noexcept;
  // peripheral::route for the block's source.
  template <class L>
  result<void> route(const L& lines, unsigned line) noexcept {
    return p_.route(0, lines, line);
  }

  [[nodiscard]] const peripheral<W>& block() const noexcept { return p_; }
  [[nodiscard]] const pwm_stats& stats() const noexcept { return stats_; }

private:
  // Where a channel's hardware is: stopped, running, or waiting for an overflow (a new
  // RANGE and DUTY, or DUTY 0 before a stop) or for SET_UPDATE (a start or a stop).
  enum class stage : std::uint8_t { off, running, load, quiet, starting, stopping };
  // One channel: its applies, its stage, what its registers hold, and its wait's ends.
  struct chan_state {
    pwm::update_slot slot;
    stage at = stage::off;
    bool invert = false;               // CTRL.INVERT as written
    std::uint32_t range = 0, duty = 0; // RANGE and DUTY as written
    std::uint64_t period_ticks = 0;    // the counts of the period in effect
    time::instant deadline{}, due{};   // the wait's bound and its next poll
    std::uint32_t begun = 0;           // the poll that began the wait (not checked in it)
  };

  std::uint32_t rd(std::uint32_t off) noexcept {
    return p_.registers().template read<std::uint32_t>(off);
  }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    p_.registers().template write<std::uint32_t>(off, v);
  }
  [[nodiscard]] std::uint64_t ticks(std::uint32_t ns) const noexcept {
    return pwm::to_ticks(ns, p_.clock_hz());
  }
  [[nodiscard]] time::duration overflow_bound(std::uint64_t period_ticks) const noexcept;
  [[nodiscard]] time::duration overflow_poll(std::uint64_t period_ticks) const noexcept;

  void step(std::uint32_t n, time::instant now, std::uint32_t& intr, std::uint32_t global) noexcept;
  void wait_on(std::uint32_t n, time::instant now, time::instant deadline,
               time::instant next) noexcept;
  void plan(std::uint32_t n, time::instant now) noexcept;
  void load(std::uint32_t n, const pwm::waveform& w, time::instant now) noexcept;
  void begin_start(std::uint32_t n, const pwm::waveform& w, time::instant now) noexcept;
  void begin_stop(std::uint32_t n, bool invert, time::instant now) noexcept;
  void begin_wait(std::uint32_t n, stage kind, time::instant now) noexcept;
  void fail(std::uint32_t n, pwm::error e) noexcept;
  void update_mask() noexcept;

  peripheral<W> p_; // the claim
  Clock* clock_;
  pwm_config cfg_;
  std::array<chan_state, pwm_channels> ch_{};
  std::uint32_t bound_ = 0;  // a bit per attached channel
  std::uint32_t global_ = 0; // GLOBAL_CTRL's CHANn_EN bits as written
  std::uint32_t inte_ = 0;   // INTE as written
  std::uint32_t epoch_ = 0;  // poll() calls, for chan_state::begun
  bool started_ = false;
  pwm_stats stats_{};
};

} // namespace vtr::rp1

#include <vtr/rp1/detail/pwm.hpp>
