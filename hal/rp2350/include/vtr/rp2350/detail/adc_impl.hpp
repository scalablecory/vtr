// adc_block's bodies (adc.hpp has the contracts).
#pragma once

#include <vtr/rp2350/adc.hpp>

namespace vtr::rp2350 {

template <regs::bus Bus, class Clock, std::size_t Depth>
template <bool Capture>
auto adc_block<Bus, Clock, Depth>::ops<Capture>::finish(adc_block&, slot& op) noexcept
    -> result_type {
  adc::result<void> status{};
  if (op.result < 0)
    status = std::unexpected(static_cast<adc::error>(-op.result));
  if constexpr (Capture) {
    return {status, op.payload.stored * adc::sample_bytes, op.payload.gap, std::move(op.buffer)};
  } else {
    if (!status)
      return std::unexpected(status.error());
    return op.payload.sum;
  }
}

template <regs::bus Bus, class Clock, std::size_t Depth>
template <bool Capture>
auto adc_block<Bus, Clock, Depth>::ops<Capture>::fail(io::error why, vtr::lease&& buffer) noexcept
    -> result_type {
  const adc::error said = why == io::error::no_buffer_space ? adc::error::no_buffer_space
                          : why == io::error::canceled      ? adc::error::canceled
                          : why == io::error::unsupported   ? adc::error::unsupported
                          : why == io::error::io_failure    ? adc::error::fault
                                                            : adc::error::invalid_argument;
  if constexpr (Capture)
    return {std::unexpected(said), 0, false, std::move(buffer)};
  else
    return std::unexpected(said);
}

// Waits until no conversion runs. False after so many looks.
template <regs::bus Bus, class Clock, std::size_t Depth>
bool adc_block<Bus, Clock, Depth>::make_ready(unsigned looks) noexcept {
  for (; looks != 0; --looks)
    if ((get(adc_regs::cs) & adc_regs::cs_ready) != 0)
      return true;
  return false;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
adc::result<void> adc_block<Bus, Clock, Depth>::start() noexcept {
  if (!config_.valid())
    return std::unexpected(adc::error::invalid_argument);
  put(adc_regs::inte, 0);
  put(adc_regs::cs, idle());
  if (!make_ready(max_polls)) {
    put(adc_regs::cs, 0);
    return std::unexpected(adc::error::timeout);
  }
  settled_ = clock_->now() + config_.settle;
  started_ = true;
  return {};
}

template <regs::bus Bus, class Clock, std::size_t Depth>
void adc_block<Bus, Clock, Depth>::stop() noexcept {
  if (!std::exchange(started_, false))
    return;
  put(adc_regs::inte, 0);
  put(adc_regs::cs, 0);
  sensor_ = false;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
auto adc_block<Bus, Clock, Depth>::attach(std::uint32_t input) noexcept -> adc::result<channel> {
  if (input >= adc_inputs)
    return std::unexpected(adc::error::invalid_argument);
  if ((bound_ & (1u << input)) != 0)
    return std::unexpected(adc::error::in_use);
  if (!started_)
    return std::unexpected(adc::error::fault);
  if (input == adc_temperature_input && !std::exchange(sensor_, true)) {
    bus_.template write<std::uint32_t>(adc_regs::cs + alias_set, adc_regs::cs_ts_en);
    settled_ = clock_->now() + config_.settle;
  }
  bound_ |= 1u << input;
  return channel(this, input);
}

template <regs::bus Bus, class Clock, std::size_t Depth>
io::result<bool> adc_block<Bus, Clock, Depth>::submit(slot& op,
                                                      const detail::adc_params& wanted) noexcept {
  if (!started_)
    return std::unexpected(io::error::io_failure);
  std::uint64_t period = 0;
  if (wanted.converts == 0) { // a capture, or a sum of nothing
    if (!adc::check_capture(wanted.samples, wanted.rate_hz, op.buffer.tailroom()))
      return std::unexpected(io::error::invalid_argument);
    // Cycles from one sample to the next in 256ths, rounded.
    period = (std::uint64_t{config_.clock_hz} * 256 + wanted.rate_hz / 2) / wanted.rate_hz;
    constexpr std::uint64_t least = std::uint64_t{adc_conversion_cycles} * 256;
    if (period < least ||
        period - 256 > (std::uint64_t{adc_regs::div_int_max} << adc_regs::div_int_shift | 0xff))
      return std::unexpected(io::error::unsupported);
    // A trigger that comes while a conversion runs is ignored, so the next pace after one
    // conversion behind the other is a cycle longer (12.4.3.2).
    if (period < least + 256)
      period = period < least + 128 ? least : least + 256;
  } else if (wanted.converts > adc_most_in_a_sum) {
    return std::unexpected(io::error::invalid_argument);
  }
  op.payload = {.input = wanted.input,
                .converts = wanted.converts,
                .samples = wanted.samples,
                .period = static_cast<std::uint32_t>(period)};
  queue_.push(op);
  return false;
}

// After a converter that did not answer: off and on.
template <regs::bus Bus, class Clock, std::size_t Depth>
void adc_block<Bus, Clock, Depth>::revive() noexcept {
  put(adc_regs::cs, 0);
  put(adc_regs::cs, idle());
  settled_ = clock_->now() + config_.settle;
}

// The conversions of a read, one after the other, each of 2 microseconds.
template <regs::bus Bus, class Clock, std::size_t Depth>
adc::result<std::uint32_t>
adc_block<Bus, Clock, Depth>::convert(const detail::adc_payload& op) noexcept {
  // A look takes four of the processor's cycles at the least, so these are more than 26
  // microseconds at 150 MHz. They are looks and no time, for a timer that stands still.
  constexpr unsigned looks = 1000;
  std::uint32_t sum = 0;
  for (std::uint32_t left = op.converts; left != 0; --left) {
    if (!make_ready(looks)) {
      revive();
      return std::unexpected(adc::error::timeout);
    }
    set_fifo(1);
    // What a request before this one has left. READY was up, so no more comes.
    for (std::uint32_t old = level_of(get(adc_regs::fcs)); old != 0; --old)
      (void)get(adc_regs::fifo);
    put(adc_regs::cs, idle() | adc_regs::cs_start_once | op.input << adc_regs::cs_ainsel_shift);
    // The FIFO tells that the conversion has ended. READY may still be up from before it.
    unsigned look = looks;
    while (level_of(get(adc_regs::fcs)) == 0)
      if (--look == 0) {
        revive();
        return std::unexpected(adc::error::timeout);
      }
    const std::uint32_t entry = get(adc_regs::fifo);
    if ((entry & adc_regs::fifo_err) != 0)
      return std::unexpected(adc::error::conversion);
    sum += entry & adc_regs::fifo_code;
  }
  return sum;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
void adc_block<Bus, Clock, Depth>::begin_capture() noexcept {
  const detail::adc_payload& op = capture_->payload;
  // Half the FIFO, so that poll() has the time of four samples to come.
  set_fifo(op.samples < adc_fifo_depth / 2 ? op.samples : adc_fifo_depth / 2);
  for (std::uint32_t old = level_of(get(adc_regs::fcs)); old != 0; --old)
    (void)get(adc_regs::fifo);
  put(adc_regs::div, op.period == adc_conversion_cycles * 256 ? 0 : op.period - 256);
  put(adc_regs::cs, idle() | adc_regs::cs_start_many | op.input << adc_regs::cs_ainsel_shift);
  put(adc_regs::inte, adc_regs::int_fifo);
  // Twice the time in which the FIFO fills: the interrupt comes when half of it has.
  const std::uint64_t cycles = std::uint64_t{op.period} * 2 * adc_fifo_depth / 256;
  patience_ =
      config_.slack +
      time::nanoseconds(static_cast<std::int64_t>(cycles * 1'000'000'000 / config_.clock_hz));
  deadline_ = clock_->now() + patience_;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
void adc_block<Bus, Clock, Depth>::end_capture(adc::result<void> how) noexcept {
  put(adc_regs::inte, 0);
  if (!how && how.error() == adc::error::timeout) {
    revive();
  } else {
    put(adc_regs::cs, idle());
    // One more conversion may have begun just now, with READY still up. When its time has passed,
    // with two counts more of a clock of microseconds, its sample is in the FIFO, which the next
    // request empties. A sensor that was attached meanwhile may need longer.
    const time::instant ended =
        clock_->now() + time::microseconds(2) +
        time::nanoseconds(std::int64_t{adc_conversion_cycles} * 1'000'000'000 / config_.clock_hz);
    settled_ = settled_ < ended ? ended : settled_;
  }
  capture_ = nullptr;
  queue_.complete(capture_id_, code_of(how));
}

// Takes what the FIFO has for the capture. True when that ended it.
template <regs::bus Bus, class Clock, std::size_t Depth>
bool adc_block<Bus, Clock, Depth>::go_on() noexcept {
  detail::adc_payload& op = capture_->payload;
  if (op.cancel) { // before a sample is stored: its buffer may have ended with its task
    end_capture(std::unexpected(adc::error::canceled));
    return true;
  }
  const std::uint32_t seen = get(adc_regs::fcs);
  // OVER is that a sample came to a full FIFO, which keeps what it has (12.4.3.4): so what was lost
  // comes after what is there now. It is a gap when a sample after that is still wanted.
  const auto lost = [&](std::uint32_t fcs) {
    if ((fcs & adc_regs::fcs_over) == 0)
      return false;
    bus_.template write<std::uint32_t>(adc_regs::fcs + alias_set, adc_regs::fcs_over);
    return true;
  };
  if (lost(seen) && op.stored + level_of(seen) < op.samples)
    op.gap = true;
  for (std::uint32_t left = level_of(seen); left != 0; --left) {
    const std::uint32_t entry = get(adc_regs::fifo);
    if ((entry & adc_regs::fifo_err) != 0) {
      end_capture(std::unexpected(adc::error::conversion));
      return true;
    }
    const auto two = capture_->buffer.append(adc::sample_bytes);
    two[0] = static_cast<std::byte>(entry & 0xff);
    two[1] = static_cast<std::byte>((entry & adc_regs::fifo_code) >> 8);
    if (++op.stored == op.samples) {
      end_capture({});
      return true;
    }
  }
  const time::instant now = clock_->now();
  if (level_of(seen) != 0) {
    deadline_ = now + patience_;
    // One that was lost after `seen` and before the first was taken. When all that is still wanted
    // came between the two, this tells of a gap that is behind the series: nothing here says which
    // side of the lost one a sample in the FIFO is from. It takes a register access that is longer
    // than a sample.
    if (lost(get(adc_regs::fcs)))
      op.gap = true;
  }
  if (now >= deadline_) {
    end_capture(std::unexpected(adc::error::timeout));
    return true;
  }
  if (const std::uint32_t missing = op.samples - op.stored; missing < adc_fifo_depth / 2) {
    // The last ones, fewer than half the FIFO, raise the interrupt too.
    const std::uint32_t kept = adc_regs::fcs_en | adc_regs::fcs_err;
    put(adc_regs::fcs, kept | missing << adc_regs::fcs_thresh_shift);
  }
  return false;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
bool adc_block<Bus, Clock, Depth>::poll() noexcept {
  if (queue_.complete_canceled(-static_cast<std::int64_t>(adc::error::canceled)))
    return true;
  if (capture_ != nullptr && started_)
    return go_on();
  if (capture_ != nullptr && capture_->payload.cancel) { // after stop(): no register is touched
    capture_ = nullptr;
    queue_.complete(capture_id_, -static_cast<std::int64_t>(adc::error::canceled));
    return true;
  }
  if (!started_ || queue_.empty() || clock_->now() < settled_)
    return false;
  io::op_id id{};
  slot* const next = queue_.front(id);
  if (next == nullptr)
    return false;
  if (next->payload.samples != 0) {
    // At most the last conversion of a capture before it runs yet.
    if (!make_ready(max_polls / 100)) {
      revive();
      queue_.pop();
      queue_.complete(id, -static_cast<std::int64_t>(adc::error::timeout));
      return true;
    }
    queue_.pop();
    capture_ = next;
    capture_id_ = id;
    begin_capture();
    return false;
  }
  queue_.pop();
  adc::result<void> how{};
  if (const auto sum = convert(next->payload))
    next->payload.sum = *sum;
  else
    how = std::unexpected(sum.error());
  queue_.complete(id, code_of(how));
  return true;
}

template <regs::bus Bus, class Clock, std::size_t Depth>
time::instant adc_block<Bus, Clock, Depth>::next_deadline() const noexcept {
  if (queue_.any_canceled() || (capture_ != nullptr && capture_->payload.cancel))
    return time::instant::min();
  if (!started_)
    return time::instant::max();
  if (capture_ != nullptr)
    return deadline_;
  return queue_.empty() ? time::instant::max() : settled_;
}

} // namespace vtr::rp2350
