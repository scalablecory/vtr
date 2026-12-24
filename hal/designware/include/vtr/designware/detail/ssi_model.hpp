// The bodies of testing/ssi_model.hpp's register model: register access and the bus. The
// behaviour they model is that header's comment. Included only by it.
#pragma once

namespace vtr::designware::testing {

inline std::uint32_t ssi_model::read(std::uint32_t off) noexcept {
  using namespace ssi_regs;
  if (gone)
    return 0xffff'ffffu;
  std::uint32_t result = 0;
  if (off >= dr0 && off < 0xf0 && off % 4 == 0) { // DR and its mirrors
    if (rx_.count == 0) {
      ++rx_under;
      latched_ |= int_rxu;
      update_irq();
      return 0;
    }
    result = rx_.pop();
    update_irq();
    return result;
  }
  switch (off) {
  case ssi_regs::ctrlr0:
    return ctrlr0;
  case ssi_regs::ctrlr1:
    return ctrlr1;
  case ssienr:
    return en_ ? 1u : 0u;
  case ssi_regs::ser:
    return ser;
  case ssi_regs::baudr:
    return baudr;
  case ssi_regs::txftlr:
    return txftlr;
  case ssi_regs::rxftlr:
    return rxftlr;
  case txflr:
    return tx_.count;
  case rxflr:
    return rx_.count;
  case sr:
    return (busy_ || (en_ && ser != 0 && tx_.count != 0) ? sr_busy : 0u) |
           (tx_.count < o_.tx_depth ? sr_tfnf : 0u) | (tx_.count == 0 ? sr_tfe : 0u) |
           (rx_.count != 0 ? sr_rfne : 0u) | (rx_.count == o_.rx_depth ? sr_rff : 0u);
  case ssi_regs::imr:
    return imr;
  case isr:
    return raw() & imr;
  case risr:
    return raw();
  case txoicr:
    result = (latched_ & int_txo) != 0 ? 1u : 0u;
    latched_ &= ~int_txo;
    break;
  case rxoicr:
    result = (latched_ & int_rxo) != 0 ? 1u : 0u;
    latched_ &= ~int_rxo;
    break;
  case rxuicr:
    result = (latched_ & int_rxu) != 0 ? 1u : 0u;
    latched_ &= ~int_rxu;
    break;
  case icr:
    result = (latched_ & (int_txo | int_rxo | int_rxu)) != 0 ? 1u : 0u;
    latched_ = 0;
    break;
  case ssi_regs::dmacr:
    return dmacr;
  case ssi_regs::dmatdlr:
    return dmatdlr;
  case ssi_regs::dmardlr:
    return dmardlr;
  case idr:
    return 0;
  case ssi_version_id:
    return 0x3430'322au; // "402*"
  case 0xf0:
    return rx_sample_dly;
  default:
    ++unknown;
    return 0;
  }
  update_irq();
  return result;
}

inline void ssi_model::write(std::uint32_t off, std::uint32_t value) noexcept {
  using namespace ssi_regs;
  if (gone)
    return;
  // Registers writable only while the block is disabled.
  auto config = [&](std::uint32_t& r, std::uint32_t masked) {
    if (en_)
      ++config_live;
    else
      r = masked;
  };
  if (off >= dr0 && off < 0xf0 && off % 4 == 0) {
    if (!en_) {
      ++lost_words;
    } else if (tx_.count >= o_.tx_depth) {
      ++tx_over;
      latched_ |= int_txo;
    } else {
      tx_.push(value);
      if (tx_.count > max_tx_level)
        max_tx_level = tx_.count;
    }
    kick();
    update_irq();
    return;
  }
  switch (off) {
  case ssi_regs::ctrlr0: {
    const std::uint32_t size = o_.dfs32 ? value & dfs32_mask : value & dfs_mask;
    const std::uint32_t kept = 0x00ff'fff0u | (o_.sste ? ctrlr0_sste : 0u);
    config(ctrlr0, (value & ~(dfs_mask | dfs32_mask) & kept) | size);
    break;
  }
  case ssi_regs::ctrlr1:
    config(ctrlr1, value & 0xffffu);
    break;
  case ssi_regs::baudr:
    config(baudr, value & 0xfffeu);
    break;
  case ssienr:
    if ((value & 1u) != 0 && !en_) {
      en_ = true;
      index_ = 0;
      stall_now_ = stall_after;
      overrun_now_ = overrun_after;
      stall_after = overrun_after = -1;
    } else if ((value & 1u) == 0 && en_) {
      en_ = busy_ = stalled_ = false;
      tx_.clear();
      rx_.clear();
      deselect_native();
    }
    kick();
    break;
  case ssi_regs::ser:
    if (busy_)
      ++ser_busy;
    ser = value & ((1u << o_.native_lines) - 1);
    kick();
    break;
  case ssi_regs::txftlr:
    if (value < o_.tx_depth)
      txftlr = value;
    break;
  case ssi_regs::rxftlr:
    if (value < o_.rx_depth)
      rxftlr = value;
    break;
  case ssi_regs::imr:
    imr = value & 0x3fu;
    break;
  case ssi_regs::dmacr:
    dmacr = value & (dmacr_rdmae | dmacr_tdmae);
    break;
  case ssi_regs::dmatdlr:
    if (value < o_.tx_depth)
      dmatdlr = value;
    break;
  case ssi_regs::dmardlr:
    if (value < o_.rx_depth)
      dmardlr = value;
    break;
  case 0xf0:
    rx_sample_dly = value & 0xffu;
    break;
  default:
    ++unknown;
    break;
  }
  update_irq();
}

inline void ssi_model::kick() noexcept {
  if (!en_ || busy_ || stalled_ || ser == 0 || tx_.count == 0)
    return;
  if (baudr == 0) {
    ++baud_zero;
    return;
  }
  if (native_on_ < 0) {
    std::uint32_t k = 0;
    while (((ser >> k) & 1u) == 0)
      ++k;
    native_on_ = static_cast<int>(k);
    ++native_selects;
    if (native_[k] != nullptr)
      native_[k]->select(config_for(k), hz());
  }
  shifting_ = tx_.pop();
  busy_ = true;
  if (first_word_at == time::instant::max())
    first_word_at = clock.at;
  const std::uint64_t ns = std::uint64_t{bits()} * baudr * 1'000'000'000ull / o_.clock_hz;
  due_ = clock.at + time::nanoseconds(static_cast<std::int64_t>(ns == 0 ? 1 : ns));
}

inline void ssi_model::finish_word() noexcept {
  using namespace ssi_regs;
  busy_ = false;
  last_word_at = clock.at;
  const std::uint32_t mask = bits() >= 32 ? ~0u : (1u << bits()) - 1u;
  spi::sim::target* t = current();
  const std::uint32_t miso = (t != nullptr ? t->exchange(shifting_ & mask) : ~0u) & mask;
  ++words;
  if (overrun_now_ >= 0 && index_ == static_cast<std::uint32_t>(overrun_now_)) {
    overrun_now_ = -1;
    latched_ |= int_rxo; // the word is lost
  } else if (rx_.count >= o_.rx_depth) {
    latched_ |= int_rxo;
  } else {
    rx_.push(miso);
    if (rx_.count > max_rx_level)
      max_rx_level = rx_.count;
  }
  ++index_;
  if (stall_now_ >= 0 && index_ == static_cast<std::uint32_t>(stall_now_)) {
    stall_now_ = -1;
    stalled_ = true;
  }
  if (tx_.count == 0 || (ctrlr0 & (ctrlr0_sste | ctrlr0_scph)) == ctrlr0_sste)
    deselect_native(); // SS_n follows the TX FIFO, or with SSTE each word
  update_irq();
}

} // namespace vtr::designware::testing
