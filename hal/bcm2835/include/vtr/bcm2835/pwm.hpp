// The BCM2835 PWM block (`brcm,bcm2835-pwm`, 0x7e20c000), two channels, as decision 0088's
// pwm::controller. Written from the BCM2835 ARM Peripherals manual, chapter 9:
//   CTL   0x00  channel 1 in bits 7:0, channel 2 in 15:8: PWEN 0, MODE 1, RPTL 2, SBIT 3,
//               POLA 4, USEF 5, CLRF 6 (channel 1's only), MSEN 7
//   STA   0x04  BERR 8 (write 1 to clear), STA1..4 9..12, the FIFO's flags below them
//   DMAC  0x08, FIF1 0x18: the FIFO and its DMA (not used)
//   RNG1  0x10, RNG2 0x20  a period, in PWM clocks
//   DAT1  0x14, DAT2 0x24  the clocks of it the output is active (MSEN 1)
// The PWM clock is the clock manager's generator (cprman.hpp, clocks::pwm).
//
//   pwm_on(pin)          which channel a pin carries, and by which function
//   pwm_block<B, Clock>  the controller: attach(n) (a pwm::channel), poll() (an
//                        io::event_source), next_due()
//
// What the manual leaves open, and how the driver is right either way:
//   When a new RNG or DAT takes effect. Assumed: when the running period ends. No status
//     bit or interrupt says when that was, so an apply completes by time: one period
//     (the longer of the old and the new) and the synchroniser's delay after the last
//     write, or at the end of the first period after a start, which is known. That is
//     never before the waveform is in effect, and up to a period after. Were a write to
//     take effect at once, a pulse could be cut short, but the active time would still
//     never pass the period: DAT and RNG are written in the order that keeps DAT <= RNG.
//   What a stopped channel (PWEN 0) puts out when POLA is set. So a channel disabled with
//     inverted polarity is not stopped: it runs with DAT 0, the inactive level by either
//     reading, and a short RNG. Enabling it again takes one new period at that level (RNG
//     has to be in effect before DAT). With normal polarity the level is SBIT's, 0: the
//     channel is stopped, and an apply to it is in effect at once.
//   How fast registers may be written. STA.BERR reports writes "faster than the
//     synchroniser block can cope with", which may corrupt them. The driver leaves
//     pwm_write_clocks PWM clocks between any two writes, then looks at BERR; it clears it
//     and writes again up to pwm_write_tries times, then fails the apply with fault and
//     writes the waveform that was in effect back, trying every pwm_retry until it holds.
//     Until then the output may be anything, and a corrupted RNG may outlast the time the
//     next apply is given.
//
// A change of duty alone is one write, so each period has the old duty or the new. A change
// of period is two: if the running period ends between them, one period has the new value
// of one and the old of the other (never active for longer than it lasts). A polarity
// change goes through the inactive level: DAT 0 for a period, then POLA, then the waveform.
// While an apply waits for its boundary a newer one waits behind it.
//
// What is owned, and until when:
//   the generator  from construction to destruction; the constructor refuses one that runs
//                  (the firmware's analogue audio uses this block and its clock)
//   a channel      attach() to the channel object's end; its output goes on after that
//   the waveform   until the next apply, or the block's destruction, which stops both
//                  channels and the clock where they are. A pin that must then hold a level
//                  goes back to being a GPIO output first.
// A PWM clock that stops is not noticed: nothing in the block shows it.
//
// Errors: the constructor throws. The pwm concepts' operations are noexcept and give
// pwm::error values (attach, quantize, and an apply's outcome).
// Not offered: the FIFO and its DMA, the serialiser and the spread-pulse mode (MSEN 0).
// Context: one core. There is no interrupt: poll() must run at next_due().
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/error.hpp>
#include <vtr/bcm2835/gpclk.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace pwm_regs {
inline constexpr std::uint32_t ctl = 0x00, sta = 0x04, dmac = 0x08, fifo = 0x18;
[[nodiscard]] constexpr std::uint32_t rng(std::uint32_t channel) noexcept {
  return 0x10 + 0x10 * channel;
}
[[nodiscard]] constexpr std::uint32_t dat(std::uint32_t channel) noexcept {
  return 0x14 + 0x10 * channel;
}
// CTL's bits of one channel, to be shifted by ctl_shift(channel).
inline constexpr std::uint32_t ctl_pwen = 1u << 0, ctl_mode = 1u << 1, ctl_pola = 1u << 4,
                               ctl_usef = 1u << 5, ctl_msen = 1u << 7;
[[nodiscard]] constexpr std::uint32_t ctl_shift(std::uint32_t channel) noexcept {
  return 8 * channel;
}
inline constexpr std::uint32_t sta_berr = 1u << 8;
} // namespace pwm_regs

inline constexpr std::uint32_t pwm_channels = 2;
inline constexpr std::uint32_t pwm_min_ticks = 2, pwm_max_ticks = 0xffff'ffffu; // RNG
// The RNG of a channel disabled with inverted polarity (the register's reset value).
inline constexpr std::uint32_t pwm_idle_ticks = 32;
// The manual names 100 MHz as nominal; the limit is the general-purpose clocks', whose
// generator this is a copy of.
inline constexpr std::uint64_t pwm_max_hz = gpclk_max_hz;
// PWM clocks between two register writes, and from a write to its effect: no source gives
// the synchroniser's depth.
inline constexpr std::uint32_t pwm_write_clocks = 16;
inline constexpr unsigned pwm_write_tries = 3;
inline constexpr time::duration pwm_retry = time::milliseconds(1);

// A pin's PWM output: channel `channel` through `function`.
struct pwm_pin {
  std::uint8_t channel;
  gpio_function function;
};

// The PWM channel pin `pin` can carry (9.5), or nothing. Pins 52 and 53 are the SD card's
// on the Pi boards, 40, 41 and 45 their analogue audio's.
[[nodiscard]] constexpr std::optional<pwm_pin> pwm_on(std::uint32_t pin) noexcept {
  switch (pin) {
  case 12:
  case 40:
    return pwm_pin{0, gpio_function::alt0};
  case 13:
  case 41:
  case 45:
    return pwm_pin{1, gpio_function::alt0};
  case 18:
    return pwm_pin{0, gpio_function::alt5};
  case 19:
    return pwm_pin{1, gpio_function::alt5};
  case 52:
    return pwm_pin{0, gpio_function::alt1};
  case 53:
    return pwm_pin{1, gpio_function::alt1};
  default:
    return std::nullopt;
  }
}

// The PWM clock: a tick of every period and duty. The crystal undivided by default.
struct pwm_config {
  clock_source source = clock_source::osc;
  std::uint32_t hz = 19'200'000;
  std::uint8_t mash = 0; // 1 to 3: a fractional divisor, whose jitter the output shows

  // A rate, and a MASH the generator has: `bad_config` from the constructor otherwise.
  // Whether the source reaches the rate is the constructor's to find.
  [[nodiscard]] constexpr bool valid() const noexcept { return hz != 0 && mash <= 3; }
};

// The controller (see the header comment). Neither copied nor moved: its channels point at
// it, and must not outlive it. `clocks` and `clock` must outlive it.
template <regs::bus B, time::clock Clock>
class pwm_block {
public:
  // One channel (pwm::channel). Move-only.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept
        : block_(std::exchange(other.block_, nullptr)), index_(other.index_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        reset();
        block_ = std::exchange(other.block_, nullptr);
        index_ = other.index_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept {
      return block_->quantize(wave);
    }
    pwm::apply_awaiter apply(const pwm::waveform& wave, io::cancel_token cancel = {}) noexcept {
      return {block_->channels_[index_].slot, quantize(wave), cancel};
    }
    [[nodiscard]] pwm::waveform current() const noexcept {
      return block_->channels_[index_].slot.current();
    }
    [[nodiscard]] std::uint32_t index() const noexcept { return index_; }

  private:
    friend class pwm_block;
    channel(pwm_block* block, std::uint32_t index) noexcept : block_(block), index_(index) {}
    void reset() noexcept {
      if (block_ != nullptr)
        block_->channels_[index_].bound = false;
      block_ = nullptr;
    }
    pwm_block* block_ = nullptr; // null when moved from: only assignment and destruction then
    std::uint32_t index_ = 0;
  };
  using channel_type = channel;

  // Runs the PWM clock and leaves both channels stopped.
  // Throws: `invalid_argument` (`bad_rate`, `too_fast`, `bad_config`), `state_conflict`
  // (`no_source`; `in_use` when the generator runs already) and `io_failure` (`stuck`, the
  // generator does not stop).
  pwm_block(B bus, cprman<B>& clocks, Clock& clock, const pwm_config& config = {});
  pwm_block(const pwm_block&) = delete;
  pwm_block& operator=(const pwm_block&) = delete;
  ~pwm_block();

  // Binds channel `index`: invalid_argument past pwm_channels, in_use when bound.
  [[nodiscard]] pwm::result<channel> attach(std::uint32_t index) noexcept;
  // What a channel would make of `wave`, at the PWM clock's rate.
  [[nodiscard]] pwm::result<pwm::waveform> quantize(const pwm::waveform& wave) const noexcept {
    return pwm::quantize(wave, hz_, pwm_min_ticks, pwm_max_ticks);
  }

  // --- io::event_source -------------------------------------------------------------------
  bool poll() noexcept;
  // When poll() must run next: the next write, the next boundary waited for, or now for an
  // apply that is decided already (canceled or replaced while another one waits).
  [[nodiscard]] time::instant next_due() const noexcept;

  [[nodiscard]] std::uint32_t clock_hz() const noexcept { return hz_; }
  // Writes BERR reported, each written again.
  [[nodiscard]] std::uint64_t bus_errors() const noexcept { return bus_errors_; }
  // Writes given up on after pwm_write_tries.
  [[nodiscard]] std::uint64_t faults() const noexcept { return faults_; }

private:
  // One channel: its applies, what its registers hold, and the boundary it waits for.
  struct channel_state {
    pwm::update_slot slot;
    std::uint32_t range = 0, duty = 0; // RNG and DAT as written; trusted while the flags say
    bool range_known = false, duty_known = false;
    std::uint32_t period = 0;  // the RNG in effect at the last boundary known
    std::uint32_t longest = 0; // the longest RNG that may be running since
    bool pending = false;      // RNG or DAT written since the last boundary known to have passed
    bool waiting = false;      // until `boundary`; nothing is written meanwhile
    bool anchored = false;     // `anchor` is when the running period began
    bool bound = false;        // attached
    time::instant anchor{}, last_write{}, boundary{};
  };
  // The register write under way: done once BERR stays clear pwm_write_clocks later.
  struct write_state {
    bool active = false;
    bool cleared = false; // BERR was cleared; the value is to be written again
    std::uint8_t channel = 0;
    std::uint8_t tries = 0;
    std::uint32_t offset = 0, value = 0;
  };

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(off, value);
  }
  [[nodiscard]] bool on(std::uint32_t index) const noexcept {
    return (ctl_ >> pwm_regs::ctl_shift(index) & pwm_regs::ctl_pwen) != 0;
  }
  [[nodiscard]] bool inverted(std::uint32_t index) const noexcept {
    return (ctl_ >> pwm_regs::ctl_shift(index) & pwm_regs::ctl_pola) != 0;
  }
  [[nodiscard]] time::duration ticks_time(std::uint32_t ticks) const noexcept;
  // Whether plan() has something to do for a channel.
  [[nodiscard]] bool wants(std::uint32_t index) const noexcept;

  // Begins the write of `value`; its end is next_write_.
  void begin_write(std::uint32_t index, std::uint32_t offset, std::uint32_t value,
                   time::instant now) noexcept;
  // The write under way: checks it, repeats it or gives it up. False while it is too early.
  bool step_write(time::instant now) noexcept;
  void written() noexcept;
  // Takes a channel one step towards its target: a write begun, a wait begun, or an apply
  // decided. False when there is nothing to do.
  bool plan(std::uint32_t index, time::instant now) noexcept;
  // Begins the write of CTL that runs the channel with a polarity, or stops it.
  void begin_control(std::uint32_t index, bool run, bool invert, time::instant now) noexcept;
  void wait_boundary(channel_state& state) noexcept;

  B bus_;
  cprman<B>* clocks_;
  Clock* clock_;
  std::uint32_t hz_ = 0;
  time::duration write_gap_{};
  std::array<channel_state, pwm_channels> channels_{};
  write_state write_{};
  time::instant next_write_{}; // no write, and no look at BERR, before this
  std::uint32_t ctl_ = 0;      // CTL as last written without an error
  bool ctl_known_ = true;      // false: a write of CTL failed and ctl_ is to be restored
  bool ctl_upset_ = false;     // BERR on a write of CTL, and none has held since
  std::uint32_t first_ = 0;    // the channel plan() looks at first, so neither starves
  std::uint64_t bus_errors_ = 0, faults_ = 0;
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/pwm_impl.hpp> // IWYU pragma: export
