// A simulated ADC controller (decision 0099): inputs at voltages a test sets, an ideal
// converter of `bits` against `reference_uv` (adc::code_for), conversions taking
// `conversion` each in virtual time, a capture paced at its rate into a FIFO of `fifo`
// codes that poll() drains (samples landing in a full FIFO are lost: discontinuity), and
// fault injection. It meets adc::controller and passes the contract suite. Freestanding:
// fixed arrays, no allocation.
//
// Faults:
//   fail_next(error::conversion)  the next operation's first conversion is flagged
//   fail_next(error::timeout)     the next operation's conversions never come; it ends at
//                                 its bound
//   fail_next(error::samples_lost)  the next capture has a gap (discontinuity), as if the
//                                 program had come too late; a read has none to lose
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::adc::sim {

// The simulated converter's shape.
struct options {
  std::uint8_t bits = 12;
  std::uint32_t reference_uv = 3'300'000;
  time::duration conversion = time::microseconds(2); // also the fastest sample period
  std::uint32_t fifo = 4;                            // codes held for poll() to take
  time::duration slack = time::milliseconds(1);      // added to an operation's bound
};

namespace detail {
// One request: a read (samples 0) or a capture, and what has moved.
struct payload {
  bool cancel = false;
  std::uint32_t input = 0, samples = 0, rate_hz = 0;
  std::uint32_t stored = 0;   // samples appended
  std::uint64_t produced = 0; // conversions made since the operation started
  bool gap = false;
  std::uint32_t code = 0; // a read's result
};
} // namespace detail

// The simulated controller: Inputs channels, Depth requests queued at once.
template <std::size_t Inputs, std::size_t Depth = 4>
class converter {
  static_assert(Inputs >= 1);
  using queue_type = io::op_queue<detail::payload, Depth>;
  using slot = typename queue_type::slot;
  struct params {
    std::uint32_t input = 0, samples = 0, rate_hz = 0;
  };

public:
  // io::slot_awaiter's policies. For the awaiters only.
  template <bool Capture>
  struct ops {
    using backend_type = converter;
    using table_type = typename queue_type::table_type;
    using params_type = params;
    using result_type = std::conditional_t<Capture, completion, result<std::uint32_t>>;
    static table_type& table(converter& conv) noexcept { return conv.q_.table(); }
    static io::result<bool> submit(converter& conv, slot& op, const params& request) noexcept {
      return conv.submit(op, request, Capture);
    }
    static void cancel(converter&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(converter&, slot& op) noexcept {
      result<void> st{};
      if (0 > op.result)
        st = std::unexpected(static_cast<error>(-op.result));
      if constexpr (Capture) {
        return {st, op.payload.stored * sample_bytes, op.payload.gap, std::move(op.buffer)};
      } else {
        if (!st)
          return std::unexpected(st.error());
        return op.payload.code;
      }
    }
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept {
      const error e = why == io::error::no_buffer_space ? error::no_buffer_space
                      : why == io::error::canceled      ? error::canceled
                      : why == io::error::unsupported   ? error::unsupported
                                                        : error::invalid_argument;
      if constexpr (Capture)
        return {std::unexpected(e), 0, false, std::move(buffer)};
      else
        return std::unexpected(e);
    }
  };

  // One input (adc::channel).
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept : c_(std::exchange(other.c_, nullptr)), n_(other.n_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
        n_ = other.n_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    io::slot_awaiter<ops<false>> read(io::cancel_token cancel = {}) noexcept {
      return {*c_, vtr::lease{}, params{n_, 0, 0}, cancel};
    }
    io::slot_awaiter<ops<true>> capture(vtr::lease buffer, std::uint32_t samples,
                                        std::uint32_t rate_hz,
                                        io::cancel_token cancel = {}) noexcept {
      return {*c_, std::move(buffer), params{n_, samples, rate_hz}, cancel};
    }
    [[nodiscard]] std::uint8_t bits() const noexcept { return c_->opts_.bits; }
    [[nodiscard]] std::uint32_t reference_uv() const noexcept { return c_->opts_.reference_uv; }

  private:
    friend class converter;
    channel(converter* c, std::uint32_t n) noexcept : c_(c), n_(n) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->bound_[n_] = false;
      c_ = nullptr;
    }
    converter* c_ = nullptr;
    std::uint32_t n_ = 0;
  };
  using channel_type = channel;

  explicit converter(const options& opts = {}) noexcept : opts_(opts) {}
  converter(const converter&) = delete;
  converter& operator=(const converter&) = delete;

  [[nodiscard]] result<channel> attach(std::uint32_t input) noexcept {
    if (input >= Inputs)
      return std::unexpected(error::invalid_argument);
    if (bound_[input])
      return std::unexpected(error::in_use);
    bound_[input] = true;
    return channel(this, input);
  }

  // --- the far side and faults ------------------------------------------------------------
  void set_input(std::uint32_t input, std::uint64_t microvolts) noexcept {
    if (input < Inputs)
      input_uv_[input] = microvolts;
  }
  // The next operation to start fails: conversion (its first conversion flagged) or
  // timeout (no conversion comes). samples_lost: the next capture to start has a gap.
  void fail_next(error why) noexcept { fail_ = why; }
  // Conversions made, the lost ones included.
  [[nodiscard]] std::uint64_t conversions() const noexcept { return conversions_; }

  // --- io::event_source and virtual time --------------------------------------------------
  bool poll() noexcept;
  [[nodiscard]] time::instant now() const noexcept { return now_; }
  void advance_to(time::instant when) noexcept {
    if (when > now_)
      now_ = when;
  }
  [[nodiscard]] time::instant next_due() const noexcept;

private:
  io::result<bool> submit(slot& op, const params& p, bool capture) noexcept {
    if (capture && !check_capture(p.samples, p.rate_hz, op.buffer.tailroom()))
      return std::unexpected(io::error::invalid_argument);
    if (capture && time::nanoseconds(1'000'000'000 / p.rate_hz) < opts_.conversion)
      return std::unexpected(io::error::unsupported);
    op.payload = {};
    op.payload.input = p.input;
    op.payload.samples = capture ? p.samples : 0;
    op.payload.rate_hz = p.rate_hz;
    q_.push(op);
    return false;
  }
  [[nodiscard]] time::duration period(const detail::payload& p) const noexcept {
    return p.samples == 0 ? opts_.conversion : time::nanoseconds(1'000'000'000 / p.rate_hz);
  }
  // Conversions made by `t` since the operation started (none with a timeout injected).
  [[nodiscard]] std::uint64_t made_by(const detail::payload& p, time::instant t) const noexcept {
    if (never_ || t < started_ + opts_.conversion)
      return 0;
    return 1 + static_cast<std::uint64_t>((t - started_ - opts_.conversion).ns / period(p).ns);
  }
  void finish(std::int64_t result) noexcept {
    active_ = nullptr;
    q_.complete(active_id_, result);
  }
  bool step() noexcept;

  options opts_;
  queue_type q_;
  std::array<bool, Inputs> bound_{};
  std::array<std::uint64_t, Inputs> input_uv_{};
  time::instant now_{};
  // The running operation: its slot and id, when it started and its bound, its faults.
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant started_{}, deadline_{};
  bool never_ = false, flagged_ = false;
  error fail_{};
  std::uint64_t conversions_ = 0;
};

template <std::size_t Inputs, std::size_t Depth>
bool converter<Inputs, Depth>::poll() noexcept {
  bool any = false;
  for (;;) {
    if (q_.complete_canceled(-static_cast<std::int64_t>(error::canceled))) {
      any = true;
      continue;
    }
    if (active_ == nullptr) {
      io::op_id id{};
      slot* s = q_.front(id);
      if (s == nullptr)
        break;
      q_.pop(); // running: out of the queue, so a cancel reaches it through its flag
      active_ = s;
      active_id_ = id;
      started_ = now_;
      never_ = fail_ == error::timeout;
      flagged_ = fail_ == error::conversion;
      s->payload.gap = fail_ == error::samples_lost && s->payload.samples != 0;
      if (fail_ != error::samples_lost || s->payload.gap)
        fail_ = {};
      const std::uint32_t n = s->payload.samples == 0 ? 1 : s->payload.samples;
      deadline_ =
          now_ + opts_.conversion + period(s->payload) * (2 * std::int64_t{n}) + opts_.slack;
    }
    if (!step())
      break;
    any = true;
  }
  return any;
}

// Moves the running operation on; true if it completed.
template <std::size_t Inputs, std::size_t Depth>
bool converter<Inputs, Depth>::step() noexcept {
  detail::payload& p = active_->payload;
  const std::uint32_t code = code_for(input_uv_[p.input], opts_.bits, opts_.reference_uv);
  const std::uint64_t made = made_by(p, now_);
  if (made > p.produced) {
    conversions_ += made - p.produced;
    if (flagged_) {
      finish(-static_cast<std::int64_t>(error::conversion));
      return true;
    }
    if (p.samples == 0) {
      p.code = code;
      finish(0);
      return true;
    }
    std::uint64_t fresh = made - p.produced;
    if (fresh > opts_.fifo) { // the FIFO held only its depth: the rest were lost
      p.gap = true;
      fresh = opts_.fifo;
    }
    p.produced = made;
    for (std::uint64_t k = 0; k < fresh && p.stored < p.samples; ++k, ++p.stored) {
      auto two = active_->buffer.append(sample_bytes);
      two[0] = static_cast<std::byte>(code & 0xff);
      two[1] = static_cast<std::byte>(code >> 8);
    }
    if (p.stored == p.samples) {
      finish(0);
      return true;
    }
  }
  if (p.cancel) {
    finish(-static_cast<std::int64_t>(error::canceled));
    return true;
  }
  if (now_ >= deadline_) {
    finish(-static_cast<std::int64_t>(error::timeout));
    return true;
  }
  return false;
}

template <std::size_t Inputs, std::size_t Depth>
time::instant converter<Inputs, Depth>::next_due() const noexcept {
  if (active_ == nullptr)
    return q_.empty() ? time::instant::max() : now_;
  if (active_->payload.cancel || q_.any_canceled())
    return now_;
  if (never_)
    return deadline_;
  const detail::payload& p = active_->payload;
  const time::instant next =
      started_ + opts_.conversion + period(p) * static_cast<std::int64_t>(p.produced);
  return next < deadline_ ? next : deadline_;
}

} // namespace vtr::adc::sim
