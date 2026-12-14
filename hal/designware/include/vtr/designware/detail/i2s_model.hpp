// The bodies of testing/i2s_model.hpp's register model: the frame clock, register access and
// the bus. The behaviour they model is that header's comment. Included only by it.
#pragma once

#include <span>

namespace vtr::designware::testing {

namespace detail {
// The bits a TCR or RCR WLEN code stands for (0, "ignore", as 32).
inline constexpr std::uint32_t i2s_wlen_bits(std::uint32_t code) noexcept {
  constexpr std::array<std::uint32_t, 8> bits{32, 12, 16, 20, 24, 32, 32, 32};
  return bits[code & 7u];
}
inline constexpr std::int32_t i2s_model_extend(std::uint32_t word, std::uint32_t bits) noexcept {
  const std::uint32_t mask = bits >= 32 ? ~0u : (1u << bits) - 1u;
  const std::uint32_t sign = 1u << (bits - 1);
  return static_cast<std::int32_t>(((word & mask) ^ sign) - sign);
}
} // namespace detail

inline void i2s_model::period(std::uint64_t& out_num, std::uint64_t& out_den) const noexcept {
  if (o_.master) {
    const std::uint32_t wss = (ccr >> i2s_regs::ccr_wss_shift) & 3u;
    const std::uint64_t slot_clocks = wss == 0 ? 16 : wss == 1 ? 24 : 32;
    out_num = 2 * slot_clocks * 1'000'000'000ull;
    out_den = o_.clock_hz == 0 ? 1 : o_.clock_hz;
  } else {
    out_num = 1'000'000'000ull;
    out_den = far_rate_ == 0 ? 1 : far_rate_;
  }
}

inline time::duration i2s_model::frame_time() const noexcept {
  std::uint64_t num = 1, den = 1;
  period(num, den);
  return time::nanoseconds(static_cast<std::int64_t>((num + den - 1) / den));
}

inline time::instant i2s_model::boundary(std::uint64_t k) const noexcept {
  std::uint64_t num = 1, den = 1;
  period(num, den);
  return origin_ + time::nanoseconds(static_cast<std::int64_t>(k * num / den));
}

// After anything that may start or stop the frame clock: a master's clock starts from now; a
// slave's runs from time zero. The next boundary is always after now.
inline void i2s_model::align() noexcept {
  const bool on = running();
  if (on && !clocked_) {
    origin_ = o_.master ? clock.at : time::instant{};
    next_ = 1;
  }
  clocked_ = on;
  if (!on)
    return;
  std::uint64_t num = 1, den = 1;
  period(num, den);
  const std::uint64_t elapsed = static_cast<std::uint64_t>((clock.at - origin_).ns);
  const std::uint64_t k = elapsed * den / num + 1;
  if (next_ < k)
    next_ = k;
}

inline void i2s_model::set_far_rate(std::uint32_t rate) noexcept {
  far_rate_ = rate;
  clocked_ = false;
  align();
}

inline time::instant i2s_model::next_due() const noexcept {
  if (!running() || !(tx_enabled() || rx_enabled()))
    return time::instant::max();
  return boundary(next_);
}

inline void i2s_model::advance_to(time::instant until) noexcept {
  while (running() && (tx_enabled() || rx_enabled())) {
    const time::instant due = boundary(next_);
    if (due > until)
      break;
    clock.at = due;
    ++next_;
    tick();
  }
  if (until > clock.at)
    clock.at = until;
}

// One frame boundary: a frame out of the TX FIFO (or silence), one into the RX FIFO (or
// dropped).
inline void i2s_model::tick() noexcept {
  if (tx_enabled()) {
    if (tx_.count != 0) {
      const std::uint32_t bits = detail::i2s_wlen_bits(tcr);
      std::array<std::int32_t, 2> frame{detail::i2s_model_extend(tx_.left[tx_.head], bits),
                                        detail::i2s_model_extend(tx_.right[tx_.head], bits)};
      tx_.pop();
      ++frames_played;
      if (sink_ != nullptr)
        sink_->frame(std::span<const std::int32_t>(frame));
    } else {
      ++silence_frames;
      if (sink_ != nullptr)
        sink_->silence(1);
    }
  }
  if (rx_enabled()) {
    std::array<std::int32_t, 2> frame{};
    if (source_ != nullptr)
      source_->frame(std::span<std::int32_t>(frame));
    ++frames_captured;
    const std::uint32_t bits = detail::i2s_wlen_bits(rcr);
    const std::uint32_t mask = bits >= 32 ? ~0u : (1u << bits) - 1u;
    if (rx_.count >= depth()) {
      rxfo_ = true;
      ++dropped_frames;
    } else {
      rx_.push(static_cast<std::uint32_t>(frame[0]) & mask,
               static_cast<std::uint32_t>(frame[1]) & mask);
    }
  }
  update_irq();
}

inline std::uint32_t i2s_model::isr() const noexcept {
  using namespace i2s_regs;
  std::uint32_t r = 0;
  if ((ier & 1u) != 0) {
    if (tx_.count <= (tfcr & fcr_mask))
      r |= int_txfe;
    if (rx_.count > (rfcr & fcr_mask))
      r |= int_rxda;
  }
  if (txfo_)
    r |= int_txfo;
  if (rxfo_)
    r |= int_rxfo;
  return r;
}

inline void i2s_model::update_irq() noexcept {
  const bool now = (isr() & ~imr & i2s_regs::int_all) != 0;
  if (now != irq_) {
    irq_ = now;
    if (on_irq != nullptr)
      on_irq(hook_ctx, now);
  }
}

inline std::uint32_t i2s_model::read(std::uint32_t off) noexcept {
  using namespace i2s_regs;
  if (gone)
    return 0xffff'ffffu;
  std::uint32_t result = 0;
  switch (off) {
  case i2s_regs::ier:
    return ier;
  case i2s_regs::irer:
    return irer;
  case i2s_regs::iter:
    return iter;
  case i2s_regs::cer:
    return cer;
  case i2s_regs::ccr:
    return ccr;
  case ch0 + lrbr:
  case ch0 + rrbr:
    if (rx_.count == 0) {
      ++rx_under;
      return 0;
    }
    if (off == ch0 + lrbr) {
      if (read_left_)
        ++order;
      read_left_ = true;
      return rx_.left[rx_.head];
    }
    if (!read_left_)
      ++order;
    read_left_ = false;
    result = rx_.right[rx_.head];
    rx_.pop();
    update_irq();
    return result;
  case ch0 + i2s_regs::rer:
    return rer;
  case ch0 + i2s_regs::ter:
    return ter;
  case ch0 + i2s_regs::rcr:
    return rcr;
  case ch0 + i2s_regs::tcr:
    return tcr;
  case ch0 + i2s_regs::isr:
    return isr();
  case ch0 + i2s_regs::imr:
    return imr;
  case ch0 + ror:
    result = rxfo_ ? 1u : 0u;
    rxfo_ = false;
    update_irq();
    return result;
  case ch0 + tor:
    result = txfo_ ? 1u : 0u;
    txfo_ = false;
    update_irq();
    return result;
  case ch0 + i2s_regs::rfcr:
    return rfcr;
  case ch0 + i2s_regs::tfcr:
    return tfcr;
  case comp_param_1:
    return (o_.apb_code & 3u) | (o_.depth_code & 3u) << comp1_depth_shift |
           (o_.master ? comp1_master : 0u) | (o_.tx ? comp1_tx : 0u) | (o_.rx ? comp1_rx : 0u) |
           (o_.tx_size_code & 7u) << comp1_tx_size_shift;
  case comp_param_2:
    return o_.rx_size_code & 7u;
  case comp_version:
    return 0x3131'312au; // "111*": 1.11a (unverified)
  case comp_type:
    return 0x4457'01a0u; // unverified
  default:
    ++unknown;
    return 0;
  }
}

inline void i2s_model::write(std::uint32_t off, std::uint32_t value) noexcept {
  using namespace i2s_regs;
  const std::uint32_t bit = value & 1u;
  switch (off) {
  case i2s_regs::ier:
    ier = bit;
    break;
  case i2s_regs::irer:
    irer = bit;
    if (bit == 0)
      stall = false;
    break;
  case i2s_regs::iter:
    iter = bit;
    if (bit == 0)
      stall = false;
    break;
  case i2s_regs::cer:
    cer = bit;
    break;
  case i2s_regs::ccr:
    if (o_.master && clock_source())
      ++config_live;
    ccr = value & 0x1fu;
    break;
  case rxffr:
  case ch0 + rff:
    if (bit != 0) {
      rx_.clear();
      read_left_ = false;
    }
    break;
  case txffr:
  case ch0 + tff:
    if (bit != 0) {
      tx_.clear();
      has_left_ = false;
    }
    break;
  case ch0 + lthr:
  case ch0 + rthr:
    if ((ier & ter & 1u) == 0) {
      ++lost_writes;
    } else if (off == ch0 + lthr) {
      if (has_left_)
        ++order;
      pending_left_ = value;
      has_left_ = true;
    } else if (!has_left_) {
      ++order;
    } else {
      has_left_ = false;
      if (tx_.count >= depth()) {
        ++tx_over;
        txfo_ = true;
      } else {
        tx_.push(pending_left_, value);
        if (txfo_next) {
          txfo_ = true;
          txfo_next = false;
        }
      }
    }
    break;
  case ch0 + i2s_regs::rer:
    rer = bit;
    break;
  case ch0 + i2s_regs::ter:
    ter = bit;
    break;
  case ch0 + i2s_regs::rcr:
    if (rx_enabled())
      ++config_live;
    rcr = value & 7u;
    break;
  case ch0 + i2s_regs::tcr:
    if (tx_enabled())
      ++config_live;
    tcr = value & 7u;
    break;
  case ch0 + i2s_regs::imr:
    imr = value & int_all;
    ++imr_writes;
    break;
  case ch0 + i2s_regs::rfcr:
    rfcr = value & fcr_mask;
    break;
  case ch0 + i2s_regs::tfcr:
    tfcr = value & fcr_mask;
    break;
  default:
    ++unknown;
    break;
  }
  align();
  update_irq();
}

} // namespace vtr::designware::testing
