// A simulated PWM controller (decision 0088): channels with a counter at clock_hz,
// double-buffered period and duty registers loaded at period boundaries, virtual time, an
// output level a test can sample, and fault injection. It meets pwm::controller and passes
// the contract suite. Freestanding: fixed arrays, no allocation.
//
// A channel's counter runs from the time its waveform was enabled; its boundaries are
// every period after that. poll() loads the shadow registers when the slot asks
// (written()), reports a boundary when one passes with a new waveform loaded, and resumes
// the decided applies. A disabled channel has no period: a waveform loaded into it takes
// effect at once, and the counter starts then.
//
// Faults:
//   fail_next(e)   the next load of a channel's shadow registers fails with e
//   stop_clock     the counters stop: no boundary comes, and an apply waiting on one
//                  fails with timeout when the bound expires (restart_clock() resumes)
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/pwm/pwm.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pwm::sim {

struct options {
  std::uint32_t clock_hz = 100'000'000;
  std::uint64_t min_ticks = 2;
  std::uint64_t max_ticks = 0xffff'ffffu;
  bool can_invert = true;
  time::duration bound = time::milliseconds(100); // per apply, past the boundary it awaits
  // Takes a loaded apply as past withdrawing, as the hardware drivers do (update_slot's
  // commit()). Off, a cancel or a newer apply before the boundary is loaded over it.
  bool commits = false;
};

template <std::size_t Channels>
class controller {
  static_assert(Channels >= 1);

public:
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& o) noexcept : c_(std::exchange(o.c_, nullptr)), n_(o.n_) {}
    channel& operator=(channel&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
        n_ = o.n_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    [[nodiscard]] result<waveform> quantize(const waveform& w) const noexcept {
      return pwm::quantize(w, c_->opts_.clock_hz, c_->opts_.min_ticks, c_->opts_.max_ticks,
                           c_->opts_.can_invert);
    }
    apply_awaiter apply(const waveform& w, io::cancel_token t = {}) noexcept {
      return {c_->ch_[n_].slot, quantize(w), t};
    }
    [[nodiscard]] waveform current() const noexcept { return c_->ch_[n_].slot.current(); }
    [[nodiscard]] std::uint32_t index() const noexcept { return n_; }

  private:
    friend class controller;
    channel(controller* c, std::uint32_t n) noexcept : c_(c), n_(n) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->ch_[n_].bound = false;
      c_ = nullptr;
    }
    controller* c_ = nullptr;
    std::uint32_t n_ = 0;
  };
  using channel_type = channel;

  explicit controller(const options& o = {}) noexcept : opts_(o) {}
  controller(const controller&) = delete;
  controller& operator=(const controller&) = delete;

  [[nodiscard]] result<channel> attach(std::uint32_t n) noexcept {
    if (n >= Channels)
      return std::unexpected(error::invalid_argument);
    if (ch_[n].bound)
      return std::unexpected(error::in_use);
    ch_[n].bound = true;
    return channel(this, n);
  }

  // --- io::event_source and virtual time ------------------------------------------------
  bool poll() noexcept {
    bool any = false;
    for (bool again = true; again;) {
      again = false;
      for (std::size_t i = 0; i < Channels; ++i)
        again = step(ch_[i]) || again;
      any = any || again;
    }
    return any;
  }
  [[nodiscard]] time::instant now() const noexcept { return now_; }
  void advance_to(time::instant t) noexcept {
    if (t > now_)
      now_ = t;
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    time::instant due = time::instant::max();
    for (const state& s : ch_) {
      time::instant d = time::instant::max();
      if (s.slot.dirty() || s.slot.due())
        d = now_;
      else if (s.slot.changing())
        d = stop_clock ? s.deadline : next_boundary(s);
      if (d < due)
        due = d;
    }
    return due;
  }

  // --- faults and observation -----------------------------------------------------------
  void fail_next(error e) noexcept {
    fail_armed_ = true;
    fail_ = e;
  }
  bool stop_clock = false;

  // The output of channel n now: active for the first duty of each period.
  [[nodiscard]] bool level(std::uint32_t n) const noexcept { return level_at(n, now_); }
  [[nodiscard]] bool level_at(std::uint32_t n, time::instant t) const noexcept {
    const state& s = ch_[n];
    const waveform& w = s.slot.current();
    const bool inverted = w.polarity == polarity::inverted;
    if (!w.enabled || t < s.origin)
      return inverted;
    const std::uint64_t into = static_cast<std::uint64_t>((t - s.origin).ns) % w.period_ns;
    return (into < w.duty_ns) != inverted;
  }
  // Where channel n's current period started.
  [[nodiscard]] time::instant period_start(std::uint32_t n) const noexcept {
    const state& s = ch_[n];
    const waveform& w = s.slot.current();
    if (!w.enabled || now_ < s.origin)
      return s.origin;
    const std::int64_t k = (now_ - s.origin).ns / w.period_ns;
    return s.origin + time::nanoseconds(k * w.period_ns);
  }
  [[nodiscard]] std::uint32_t loads(std::uint32_t n) const noexcept { return ch_[n].loads; }

private:
  struct state {
    update_slot slot;
    bool bound = false;
    time::instant origin{};    // a boundary of the waveform in effect
    time::instant loaded_at{}; // when the shadow registers were last loaded
    time::instant deadline = time::instant::max();
    std::uint32_t loads = 0;
  };

  // The first boundary of the waveform in effect after the shadow registers were loaded:
  // when what they hold takes effect.
  [[nodiscard]] time::instant next_boundary(const state& s) const noexcept {
    const waveform& w = s.slot.current();
    if (!w.enabled)
      return s.loaded_at;
    const std::int64_t p = w.period_ns;
    const std::int64_t k = s.loaded_at < s.origin ? 0 : (s.loaded_at - s.origin).ns / p + 1;
    return s.origin + time::nanoseconds(k * p);
  }

  bool step(state& s) noexcept {
    if (s.slot.changing()) {
      if (stop_clock && s.slot.current().enabled) {
        if (now_ >= s.deadline) {
          s.deadline = time::instant::max();
          s.slot.fail(error::timeout);
          return true;
        }
      } else if (const time::instant b = next_boundary(s); b <= now_) {
        s.slot.boundary(); // the new waveform's counter starts at that boundary
        s.origin = b;
        s.deadline = time::instant::max();
        return true;
      }
    }
    if (s.slot.service())
      return true;
    if (s.slot.dirty()) {
      if (fail_armed_) {
        fail_armed_ = false;
        s.slot.fail(fail_);
        s.slot.written(); // the restore of what is in effect
        return true;
      }
      if (opts_.commits)
        s.slot.commit();
      s.slot.written();
      s.loaded_at = now_;
      ++s.loads;
      if (s.slot.changing())
        s.deadline = next_boundary(s) + opts_.bound;
      else
        s.slot.boundary(); // what is in effect: no boundary is watched for
      return true;
    }
    return false;
  }

  options opts_;
  std::array<state, Channels> ch_{};
  time::instant now_{};
  bool fail_armed_ = false;
  error fail_ = error::fault;
};

} // namespace vtr::pwm::sim
