// rp1_pwm_test's register model of one RP1 PWM block (RP1 Peripherals 3.4, Tables 25 to
// 50) as an rp1_model block, in the virtual time of designware's vclock.
//
// Modelled (from 3.4): GLOBAL_CTRL's CHANn_EN latched with CHANn_CTRL by SET_UPDATE, which
// self-clears `update_latency` later (or, with `clock_stopped`, never: clk_pwm not
// running; clearing it lets the pending update latch); a channel's
// counter preloaded with PHASE when it is enabled; MODE 0 (zero) and 1 (trailing edge,
// 3.4.4.1) with INVERT; RANGE and DUTY written to a shadow taken at the channel's next
// counter overflow (Table 26), which sets CHANn_RELOAD; INTR (write one to clear), INTE,
// INTF and INTS as (INTR | INTF) & INTE, whose level is the block's interrupt (`on_irq`).
// Readings the datasheet leaves open, each on the README's "To verify on hardware" list:
// a period of RANGE + 1 counts (pwm.hpp's header comment); a stopped channel's output at
// its INVERT level; INTS as (INTR | INTF) & INTE (the RP2040's convention).
//
// Not modelled (each use counted in `unmodelled_use`): the other modes, BIND, USEFIFO and
// SDM, the FIFO registers (FIFO_CTRL, DUTY_FIFO) and COMMON_RANGE and COMMON_DUTY. FIFO_EMPTY
// reads 1. clk_pwm's rate must divide 1 GHz (a whole number of nanoseconds a count).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/rp1/pwm.hpp>
#include <vtr/rp1/testing/block_models.hpp>
#include <vtr/time/time.hpp>

namespace rp1_tests {

class pwm_model final : public vtr::rp1::testing::block_device {
public:
  // One period a channel finished: its counts and the counts the output was high.
  struct period_record {
    std::uint64_t ticks = 0, high = 0;
  };
  static constexpr std::size_t log_size = 16;

  explicit pwm_model(std::uint32_t clock_hz = 50'000'000) : tick_ns_(1'000'000'000 / clock_hz) {}

  vtr::designware::testing::vclock clock;
  bool clock_stopped = false; // SET_UPDATE never clears and the counters stand
  // SET_UPDATE's crossing into the PWM clock domain: it latches and reads 0 after this.
  vtr::time::duration update_latency = vtr::time::nanoseconds(100);
  void* hook_ctx = nullptr;
  void (*on_irq)(void* ctx, bool level) = nullptr; // the INTS level, on every change

  unsigned unmodelled_use = 0;       // a register or field the model does not have
  unsigned phase_past_range = 0;     // PHASE written above the channel's RANGE (3.4.5's note)
  unsigned invert_while_running = 0; // CTRL.INVERT changed on a running channel
  unsigned set_updates = 0;
  unsigned shadow_writes = 0; // writes of a CHANn_RANGE or CHANn_DUTY

  // --- the observation side -----------------------------------------------------------------
  [[nodiscard]] bool level(std::uint32_t n) const noexcept {
    const chan& c = ch_[n];
    const bool inv = (c.ctrl & vtr::rp1::pwm_regs::ctrl_invert) != 0;
    if (!c.running)
      return inv;
    const std::uint64_t count = static_cast<std::uint64_t>((clock.at - c.origin).ns) / tick_ns_;
    const bool high =
        (c.ctrl & vtr::rp1::pwm_regs::ctrl_mode_mask) == vtr::rp1::pwm_regs::mode_trailing_edge &&
        count < c.duty;
    return high != inv;
  }
  [[nodiscard]] bool running(std::uint32_t n) const noexcept { return ch_[n].running; }
  [[nodiscard]] std::uint32_t active_range(std::uint32_t n) const noexcept { return ch_[n].range; }
  [[nodiscard]] std::uint32_t active_duty(std::uint32_t n) const noexcept { return ch_[n].duty; }
  // The periods channel n finished, oldest first, the last log_size of them.
  [[nodiscard]] std::size_t periods(std::uint32_t n) const noexcept { return ch_[n].logged; }
  [[nodiscard]] period_record period(std::uint32_t n, std::size_t i) const noexcept {
    const chan& c = ch_[n];
    const std::size_t first = c.logged > log_size ? c.logged - log_size : 0;
    return c.log[(first + i) % log_size];
  }
  [[nodiscard]] bool irq() const noexcept { return masked() != 0; }

  // --- time ---------------------------------------------------------------------------------
  [[nodiscard]] vtr::time::instant next_due() const noexcept {
    vtr::time::instant due = vtr::time::instant::max();
    if (clock_stopped)
      return due;
    if (update_pending_)
      due = update_at_;
    for (const chan& c : ch_)
      if (c.running && end_of(c) < due)
        due = end_of(c);
    return due;
  }
  void advance_to(vtr::time::instant t) noexcept {
    for (;;) {
      vtr::time::instant first = vtr::time::instant::max();
      std::uint32_t which = 0;
      if (!clock_stopped)
        for (std::uint32_t n = 0; n < ch_.size(); ++n)
          if (ch_[n].running && end_of(ch_[n]) < first) {
            first = end_of(ch_[n]);
            which = n;
          }
      if (update_pending_ && !clock_stopped && update_at_ <= first && update_at_ <= t) {
        clock.at = update_at_;
        latch();
        continue;
      }
      if (first > t)
        break;
      clock.at = first;
      overflow(which);
    }
    clock.at = t;
  }

  // --- the block's registers ----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept override {
    using namespace vtr::rp1::pwm_regs;
    if (off == global_ctrl)
      return en_written_ | (update_pending_ ? set_update : 0u);
    if (off == intr)
      return intr_ | fifo_empty;
    if (off == inte)
      return inte_;
    if (off == intf)
      return intf_;
    if (off == ints)
      return masked();
    if (off >= chan_ctrl(0) && off < intr) {
      const chan& c = ch_[(off - chan_ctrl(0)) / 16];
      switch ((off - chan_ctrl(0)) % 16) {
      case 0:
        return c.ctrl_written;
      case 4:
        return c.range_shadow;
      case 8:
        return c.phase;
      default:
        return c.duty_shadow;
      }
    }
    ++unmodelled_use;
    return 0;
  }
  void write(std::uint32_t off, std::uint32_t v) noexcept override {
    using namespace vtr::rp1::pwm_regs;
    if (off == global_ctrl) {
      en_written_ = v & chan_en_mask;
      if (v & set_update) {
        ++set_updates;
        if (!update_pending_)
          update_at_ = clock.at + update_latency;
        update_pending_ = true;
      }
    } else if (off == intr) {
      intr_ &= ~(v & (reload_mask | 0x3u));
    } else if (off == inte) {
      inte_ = v & 0x1ffu;
    } else if (off == intf) {
      intf_ = v & 0x1ffu;
    } else if (off >= chan_ctrl(0) && off < intr) {
      chan& c = ch_[(off - chan_ctrl(0)) / 16];
      switch ((off - chan_ctrl(0)) % 16) {
      case 0: {
        const std::uint32_t mode = v & ctrl_mode_mask;
        if ((mode != mode_zero && mode != mode_trailing_edge) ||
            (v & (ctrl_bind | ctrl_usefifo | ctrl_sdm)) != 0)
          ++unmodelled_use;
        c.ctrl_written = v;
        break;
      }
      case 4:
        c.range_shadow = v;
        ++shadow_writes;
        break;
      case 8:
        if (v > c.range_shadow)
          ++phase_past_range;
        c.phase = v;
        break;
      default:
        c.duty_shadow = v;
        ++shadow_writes;
        break;
      }
    } else {
      ++unmodelled_use;
    }
    signal();
  }

private:
  static constexpr std::uint32_t fifo_empty = 1u << 2;
  struct chan {
    bool running = false;
    std::uint32_t ctrl = 0, ctrl_written = 0x100; // FIFO_POP_MASK resets to 1 (Table 31)
    std::uint32_t range = 0, duty = 0;            // in effect
    std::uint32_t range_shadow = 0, duty_shadow = 0, phase = 0;
    vtr::time::instant origin{}; // when the count was 0 in the period running
    std::array<period_record, log_size> log{};
    std::size_t logged = 0;
  };

  [[nodiscard]] vtr::time::instant end_of(const chan& c) const noexcept {
    return c.origin + vtr::time::nanoseconds(
                          static_cast<std::int64_t>((std::uint64_t{c.range} + 1) * tick_ns_));
  }
  [[nodiscard]] std::uint32_t masked() const noexcept { return (intr_ | intf_) & inte_; }
  void signal() noexcept {
    const bool level = irq();
    if (level != last_irq_ && on_irq != nullptr)
      on_irq(hook_ctx, level);
    last_irq_ = level;
  }
  // SET_UPDATE: the enables and CTRL together.
  void latch() noexcept {
    for (std::uint32_t n = 0; n < ch_.size(); ++n) {
      chan& c = ch_[n];
      const bool en = (en_written_ >> n & 1u) != 0;
      if (c.running && en && ((c.ctrl ^ c.ctrl_written) & vtr::rp1::pwm_regs::ctrl_invert) != 0)
        ++invert_while_running;
      c.ctrl = c.ctrl_written;
      if (en && !c.running) {
        c.running = true;
        c.range = c.range_shadow;
        c.duty = c.duty_shadow;
        c.origin = clock.at - vtr::time::nanoseconds(
                                  static_cast<std::int64_t>(std::uint64_t{c.phase} * tick_ns_));
      } else if (!en) {
        c.running = false;
      }
    }
    update_pending_ = false;
  }
  void overflow(std::uint32_t n) noexcept {
    chan& c = ch_[n];
    const std::uint64_t ticks = std::uint64_t{c.range} + 1;
    const bool trailing =
        (c.ctrl & vtr::rp1::pwm_regs::ctrl_mode_mask) == vtr::rp1::pwm_regs::mode_trailing_edge;
    c.log[c.logged % log_size] = {ticks, trailing ? (c.duty < ticks ? c.duty : ticks) : 0};
    ++c.logged;
    c.origin = end_of(c);
    c.range = c.range_shadow;
    c.duty = c.duty_shadow;
    intr_ |= vtr::rp1::pwm_regs::reload(n);
    signal();
  }

  std::uint64_t tick_ns_;
  std::array<chan, vtr::rp1::pwm_channels> ch_{};
  std::uint32_t en_written_ = 0, intr_ = 0, inte_ = 0, intf_ = 0;
  bool update_pending_ = false, last_irq_ = false;
  vtr::time::instant update_at_{}; // when a pending SET_UPDATE latches
};

} // namespace rp1_tests
