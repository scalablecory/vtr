// adc_block's template bodies (adc.hpp has the contracts).
#pragma once

#include <vtr/rp1/adc.hpp>

namespace vtr::rp1 {

template <window W, time::clock Clock, std::size_t Depth>
template <bool Capture>
auto adc_block<W, Clock, Depth>::ops<Capture>::finish(adc_block&, slot& op) noexcept
    -> result_type {
  adc::result<void> status{};
  if (0 > op.result)
    status = std::unexpected(static_cast<adc::error>(-op.result));
  if constexpr (Capture) {
    return {status, op.payload.stored * adc::sample_bytes, op.payload.gap, std::move(op.buffer)};
  } else {
    if (!status)
      return std::unexpected(status.error());
    return op.payload.code;
  }
}

template <window W, time::clock Clock, std::size_t Depth>
template <bool Capture>
auto adc_block<W, Clock, Depth>::ops<Capture>::fail(io::error why, vtr::lease&& buffer) noexcept
    -> result_type {
  const adc::error e = why == io::error::no_buffer_space ? adc::error::no_buffer_space
                       : why == io::error::canceled      ? adc::error::canceled
                       : why == io::error::unsupported   ? adc::error::unsupported
                       : why == io::error::io_failure    ? adc::error::fault
                                                         : adc::error::invalid_argument;
  if constexpr (Capture)
    return {std::unexpected(e), 0, false, std::move(buffer)};
  else
    return std::unexpected(e);
}

template <window W, time::clock Clock, std::size_t Depth>
adc::result<void> adc_block<W, Clock, Depth>::start() noexcept {
  using namespace adc_regs;
  if (q_.in_flight() != 0)
    return std::unexpected(adc::error::in_use);
  started_ = false;
  if (!is_adc(p_.id()) || !cfg_.valid())
    return std::unexpected(adc::error::invalid_argument);
  const std::uint32_t hz = p_.clock_hz();
  if (hz < adc_conversion_cycles * 1'000u)
    return std::unexpected(adc::error::unsupported); // unknown (0) or too slow to bound
  if (rd(cs) == 0xffff'ffffu) {
    ++stats_.gone;
    return std::unexpected(adc::error::fault);
  }
  wr(inte, 0);
  wr(adc_regs::div, 0);
  wr(cs, cs_en | cs_err_sticky);
  wr(fcs, fcs_en | fcs_err | (1u << fcs_thresh_shift) | fcs_over | fcs_under);
  drain();
  started_ = true;
  return {};
}

template <window W, time::clock Clock, std::size_t Depth>
auto adc_block<W, Clock, Depth>::attach(std::uint32_t input) noexcept -> adc::result<channel> {
  if (input >= adc_inputs)
    return std::unexpected(adc::error::invalid_argument);
  if (bound_ & (1u << input))
    return std::unexpected(adc::error::in_use);
  if (!started_)
    return std::unexpected(adc::error::fault);
  bound_ |= 1u << input;
  return channel(this, input);
}

template <window W, time::clock Clock, std::size_t Depth>
time::duration adc_block<W, Clock, Depth>::cycles(std::uint64_t cycles_x256) const noexcept {
  const std::uint64_t hz = p_.clock_hz();
  return time::nanoseconds(
      static_cast<std::int64_t>((cycles_x256 * 1'000'000'000 + hz * 256 - 1) / (hz * 256)));
}

template <window W, time::clock Clock, std::size_t Depth>
io::result<bool> adc_block<W, Clock, Depth>::submit(slot& op, const detail::adc_params& req,
                                                    bool capture) noexcept {
  if (!started_)
    return std::unexpected(io::error::io_failure);
  std::uint32_t div = 0;
  if (capture) {
    if (!adc::check_capture(req.samples, req.rate_hz, op.buffer.tailroom()))
      return std::unexpected(io::error::invalid_argument);
    // A sample every 1 + INT + FRAC / 256 cycles: DIV = clk x 256 / rate - 256, rounded.
    const std::uint64_t x256 = (std::uint64_t{p_.clock_hz()} * 256 + req.rate_hz / 2) / req.rate_hz;
    if (x256 < std::uint64_t{adc_conversion_cycles} * 256 ||
        x256 - 256 > (std::uint64_t{adc_regs::div_int_max} << 8 | 0xff))
      return std::unexpected(io::error::unsupported);
    div = static_cast<std::uint32_t>(x256 - 256);
  }
  op.payload = {};
  op.payload.input = req.input;
  op.payload.samples = capture ? req.samples : 0;
  op.payload.div = div;
  q_.push(op);
  return false;
}

// Reads and drops whatever the FIFO holds, and clears OVER and UNDER.
template <window W, time::clock Clock, std::size_t Depth>
void adc_block<W, Clock, Depth>::drain() noexcept {
  using namespace adc_regs;
  const std::uint32_t f = rd(fcs);
  if (f == 0xffff'ffffu) {
    ++stats_.gone;
    return;
  }
  const std::uint32_t level = (f & fcs_level_mask) >> fcs_level_shift;
  for (std::uint32_t i = 0; i < level && i < adc_fifo_depth; ++i)
    (void)rd(fifo);
  if (f & (fcs_over | fcs_under))
    wr(fcs, (f & (fcs_en | fcs_err | fcs_thresh_mask)) | fcs_over | fcs_under);
}

template <window W, time::clock Clock, std::size_t Depth>
void adc_block<W, Clock, Depth>::begin(slot& op, io::op_id id, time::instant now) noexcept {
  using namespace adc_regs;
  active_ = &op;
  active_id_ = id;
  drain();
  const detail::adc_payload& p = op.payload;
  const std::uint32_t sel =
      (p.input << cs_ainsel_shift) | cs_en | (p.input == adc_temperature_input ? cs_ts_en : 0u);
  const time::duration conversion = cycles(std::uint64_t{adc_conversion_cycles} * 256);
  if (p.samples == 0) {
    wr(cs, sel | cs_start_once);
    deadline_ = now + cfg_.conversion_bound;
    look_ = now + conversion;
  } else {
    const time::duration period = cycles(std::uint64_t{p.div} + 256);
    wr(adc_regs::div, p.div);
    wr(cs, sel | cs_start_many);
    deadline_ = now + conversion + period * (2 * static_cast<std::int64_t>(p.samples)) + cfg_.slack;
    look_ = now + conversion;
  }
  if (cfg_.interrupts)
    wr(inte, int_fifo);
}

// Ends the running operation with `result` (0 or a negated adc::error).
template <window W, time::clock Clock, std::size_t Depth>
void adc_block<W, Clock, Depth>::finish(std::int64_t result, time::instant now) noexcept {
  using namespace adc_regs;
  const bool many = active_->payload.samples != 0;
  if (many || result != 0) {
    // START_MANY off (or the converter left with a failed one-shot); a conversion in flight
    // lands within one conversion time, and the next operation drains it.
    wr(cs, cs_en);
    quiet_until_ = now + cycles(std::uint64_t{adc_conversion_cycles} * 256);
  }
  if (cfg_.interrupts)
    wr(inte, 0);
  active_ = nullptr;
  q_.complete(active_id_, result);
}

// Takes what the FIFO holds for the running operation; true if it completed.
template <window W, time::clock Clock, std::size_t Depth>
bool adc_block<W, Clock, Depth>::step(time::instant now) noexcept {
  using namespace adc_regs;
  detail::adc_payload& op = active_->payload;
  const std::uint32_t f = rd(fcs);
  if (f == 0xffff'ffffu) {
    ++stats_.gone;
    finish(-static_cast<std::int64_t>(adc::error::fault), now);
    return true;
  }
  if (f & fcs_over) { // the FIFO filled while poll() was away: samples lost
    ++stats_.overflows;
    op.gap = true;
    wr(fcs, (f & (fcs_en | fcs_err | fcs_thresh_mask)) | fcs_over);
  }
  const std::uint32_t level = (f & fcs_level_mask) >> fcs_level_shift;
  for (std::uint32_t i = 0; i < level && i < adc_fifo_depth; ++i) {
    const std::uint32_t entry = rd(fifo);
    if (entry == 0xffff'ffffu) {
      ++stats_.gone;
      finish(-static_cast<std::int64_t>(adc::error::fault), now);
      return true;
    }
    if (entry & fifo_err) {
      finish(-static_cast<std::int64_t>(adc::error::conversion), now);
      return true;
    }
    const std::uint32_t code = entry & fifo_code;
    if (op.samples == 0) {
      op.code = code;
      finish(0, now);
      return true;
    }
    auto two = active_->buffer.append(adc::sample_bytes);
    two[0] = static_cast<std::byte>(code & 0xff);
    two[1] = static_cast<std::byte>(code >> 8);
    if (++op.stored == op.samples) {
      finish(0, now);
      return true;
    }
  }
  if (op.cancel) {
    finish(-static_cast<std::int64_t>(adc::error::canceled), now);
    return true;
  }
  if (now >= deadline_) {
    ++stats_.timeouts;
    finish(-static_cast<std::int64_t>(adc::error::timeout), now);
    return true;
  }
  // Polled: look again before the FIFO can fill (half its depth of periods).
  const time::duration period = op.samples == 0
                                    ? cycles(std::uint64_t{adc_conversion_cycles} * 256)
                                    : cycles(std::uint64_t{op.div} + 256) * (adc_fifo_depth / 2);
  look_ = now + period;
  return false;
}

template <window W, time::clock Clock, std::size_t Depth>
bool adc_block<W, Clock, Depth>::poll() noexcept {
  const time::instant now = clock_->now();
  bool any = false;
  for (int round = 0; round < static_cast<int>(Depth) + 2; ++round) {
    if (q_.complete_canceled(-static_cast<std::int64_t>(adc::error::canceled))) {
      any = true;
      continue;
    }
    if (active_ == nullptr) {
      if (now < quiet_until_)
        break;
      io::op_id id{};
      slot* s = q_.front(id);
      if (s == nullptr)
        break;
      q_.pop(); // running: out of the queue, so a cancel reaches it through its flag
      begin(*s, id, now);
      break; // its first conversion is a conversion time away
    }
    if (!step(now))
      break;
    any = true;
  }
  p_.acknowledge(0);
  return any;
}

template <window W, time::clock Clock, std::size_t Depth>
time::instant adc_block<W, Clock, Depth>::next_due() const noexcept {
  if (q_.any_canceled())
    return time::instant::min();
  if (active_ == nullptr) {
    if (q_.empty())
      return time::instant::max();
    return quiet_until_;
  }
  if (active_->payload.cancel)
    return time::instant::min();
  if (cfg_.interrupts)
    return deadline_;
  return look_ < deadline_ ? look_ : deadline_;
}

} // namespace vtr::rp1
