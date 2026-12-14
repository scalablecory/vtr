// A register model of DW_apb_ssi as an SPI master (ssi.hpp's registers, the RP2040 datasheet
// 4.10), with the bus in virtual time and spi::sim::target models on its native SS_n lines
// and on GPIO chip selects. Used by designware_ssi_test directly and, behind RP1's endpoint
// model, by rp1_spi_test. Not for images.
//
// Modelled: SSIENR (0 flushes both FIFOs and stops the transfer); CTRLR0, CTRLR1 and BAUDR
// writable only while disabled (a write while enabled is counted in `config_live` and
// ignored); CTRLR0's word size in DFS (3:0) or, with `dfs32`, DFS_32 (20:16) with 3:0 reading
// 0; SCPH and SCPOL; SER; BAUDR's SCKDV with bit 0 reading 0 (0 stops the clock: counted in
// `baud_zero` when words wait); TXFTLR and RXFTLR keeping their value on a write at or above
// the depth; the TX and RX FIFOs, `tx_depth` and `rx_depth` deep; TXFLR, RXFLR, SR; RISR with
// TXEI (TXFLR at or below TXFTLR) and RXFI (RXFLR above RXFTLR) as levels and TXOI, RXUI,
// RXOI latched until their clear (or ICR) is read; ISR and IMR; the interrupt output
// (`on_irq`). A word leaves the TX FIFO when it starts and takes word_bits clocks of SCKDV
// ssi_clk cycles; its received word goes into the RX FIFO when it ends, or is lost (RXOI)
// when the FIFO is full. A transfer needs SSIENR, a bit in SER and a word in the TX FIFO.
// Native select: the target on SER's lowest set bit is selected when a word starts with none
// selected, and deselected when a word ends with the TX FIFO empty, so a FIFO that runs dry
// mid-transaction drops the select (counted by the target's selects). GPIO select:
// `drive_cs(i, level)` selects GPIO target i while its line is at its active level, with
// CTRLR0's mode and size as they are then.
// Read into the IP where 4.10 is silent (README, "To verify on hardware"): words written with
// SER clear wait for SER; the threshold probe; DFS_32's place.
// Misuse counted: `config_live`, `ser_busy` (SER written while a word shifts), `lost_words` (DR
// written while disabled), `tx_over`, `rx_under`, `baud_zero`, `multi_select` (two GPIO
// selects asserted at once), `unknown`, `widths`.
// Faults: `stall_after` (the next transfer stops shifting after that many words, until
// disabled), `overrun_after` (the word at that index of the next transfer is lost with RXOI),
// `gone` (reads all ones).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

class ssi_model {
public:
  struct options {
    std::uint32_t clock_hz = 200'000'000; // ssi_clk
    std::uint32_t tx_depth = 32, rx_depth = 32;
    bool dfs32 = true;              // DFS_32 in 20:16 (SSI_MAX_XFER_SIZE 32)
    std::uint32_t native_lines = 4; // SS_n lines
  };
  ssi_model() : ssi_model(options{}) {}
  explicit ssi_model(const options& o) : o_(o) {}
  ssi_model(const ssi_model&) = delete;
  ssi_model& operator=(const ssi_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  void connect_native(std::uint32_t line, spi::sim::target& t) noexcept { native_[line] = &t; }
  void connect_gpio(std::uint32_t line, spi::sim::target& t, bool active_high = false) noexcept {
    gpio_[line] = {&t, active_high, false};
  }
  // GPIO chip select `line` driven to `level`.
  void drive_cs(std::uint32_t line, bool level) noexcept {
    gpio_line& g = gpio_[line];
    const bool asserted = level == g.active_high;
    ++cs_edges;
    if (asserted && !g.selected) {
      g.selected = true;
      selected_at = clock.t;
      first_word_at = time::instant::max();
      unsigned n = 0;
      for (const auto& x : gpio_)
        n += x.selected ? 1u : 0u;
      if (n > 1)
        ++multi_select;
      if (g.t != nullptr)
        g.t->select(config_for(o_.native_lines + line), hz());
    } else if (!asserted && g.selected) {
      g.selected = false;
      deselected_at = clock.t;
      if (g.t != nullptr)
        g.t->deselect();
    }
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    return busy_ ? due_ : time::instant::max();
  }
  void advance_to(time::instant t) noexcept {
    while (busy_ && due_ <= t) {
      clock.t = due_;
      finish_word();
      kick();
    }
    if (t > clock.t)
      clock.t = t;
  }
  [[nodiscard]] std::uint32_t hz() const noexcept {
    return baudr == 0 ? 0 : o_.clock_hz / baudr;
  }
  [[nodiscard]] bool irq() const noexcept { return irq_; }
  [[nodiscard]] bool enabled() const noexcept { return en_; }
  [[nodiscard]] unsigned violations() const noexcept {
    return config_live + ser_busy + lost_words + tx_over + rx_under + baud_zero + multi_select +
           unknown + widths;
  }

  vclock clock;
  void (*on_irq)(void* ctx, bool level) = nullptr;
  void* hook_ctx = nullptr;
  int stall_after = -1, overrun_after = -1;
  bool gone = false;

  unsigned config_live = 0, ser_busy = 0, lost_words = 0, tx_over = 0, rx_under = 0,
           baud_zero = 0, multi_select = 0, unknown = 0, widths = 0;
  std::uint64_t words = 0, cs_edges = 0, native_selects = 0;
  // A GPIO select's last assertion, its first word's start, the last word's end, and its last
  // release.
  time::instant selected_at{}, first_word_at{}, last_word_at{}, deselected_at{};
  std::uint32_t max_tx_level = 0, max_rx_level = 0;
  std::uint32_t ctrlr0 = 0x0007, ctrlr1 = 0, ser = 0, baudr = 0, txftlr = 0, rxftlr = 0,
                imr = 0x3f, rx_sample_dly = 0;

  // --- the block's side -----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept;
  void write(std::uint32_t off, std::uint32_t v) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(ssi_model& m) noexcept : m_(&m) {}
    template <class T>
    T read(std::uint32_t off) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      return static_cast<T>(m_->read(off));
    }
    template <class T>
    void write(std::uint32_t off, T v) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      m_->write(off, static_cast<std::uint32_t>(v));
    }

  private:
    ssi_model* m_;
  };

private:
  struct gpio_line {
    spi::sim::target* t = nullptr;
    bool active_high = false, selected = false;
  };
  template <std::size_t N>
  struct fifo {
    std::array<std::uint32_t, N> v{};
    std::uint32_t head = 0, count = 0;
    void push(std::uint32_t x) noexcept {
      v[(head + count) % N] = x;
      ++count;
    }
    std::uint32_t pop() noexcept {
      const std::uint32_t x = v[head];
      head = (head + 1) % N;
      --count;
      return x;
    }
    void clear() noexcept { head = count = 0; }
  };

  [[nodiscard]] std::uint32_t bits() const noexcept {
    return (o_.dfs32 ? (ctrlr0 >> ssi_regs::dfs32_shift) & 0x1fu : ctrlr0 & 0xfu) + 1;
  }
  [[nodiscard]] spi::device_config config_for(std::uint32_t cs) const noexcept {
    spi::device_config c;
    c.chip_select = cs;
    c.mode = static_cast<spi::mode>(((ctrlr0 & ssi_regs::ctrlr0_scpol) != 0 ? 2u : 0u) |
                                    ((ctrlr0 & ssi_regs::ctrlr0_scph) != 0 ? 1u : 0u));
    c.word_bits = static_cast<std::uint8_t>(bits());
    c.max_hz = hz();
    return c;
  }
  [[nodiscard]] std::uint32_t raw() const noexcept {
    using namespace ssi_regs;
    std::uint32_t r = latched_;
    if (en_ && tx_.count <= txftlr)
      r |= int_txe;
    if (rx_.count > rxftlr)
      r |= int_rxf;
    return r;
  }
  void update_irq() noexcept {
    const bool now = (raw() & imr) != 0;
    if (now != irq_) {
      irq_ = now;
      if (on_irq != nullptr)
        on_irq(hook_ctx, now);
    }
  }
  void deselect_native() noexcept {
    if (native_on_ >= 0 && native_[static_cast<std::size_t>(native_on_)] != nullptr)
      native_[static_cast<std::size_t>(native_on_)]->deselect();
    native_on_ = -1;
  }
  // The target on the bus: a selected GPIO line's, else the selected SS_n line's (with GPIO
  // selects, SS_n still toggles but nothing listens on it).
  spi::sim::target* current() noexcept {
    for (auto& g : gpio_)
      if (g.selected)
        return g.t;
    if (native_on_ >= 0)
      return native_[static_cast<std::size_t>(native_on_)];
    return nullptr;
  }
  void kick() noexcept;
  void finish_word() noexcept;

  options o_;
  std::array<spi::sim::target*, 16> native_{};
  std::array<gpio_line, 8> gpio_{};
  fifo<256> tx_, rx_;
  std::uint32_t latched_ = 0, shifting_ = 0, index_ = 0;
  bool en_ = false, busy_ = false, stalled_ = false, irq_ = false;
  int native_on_ = -1, stall_now_ = -1, overrun_now_ = -1;
  time::instant due_{};
};

inline std::uint32_t ssi_model::read(std::uint32_t off) noexcept {
  using namespace ssi_regs;
  if (gone)
    return 0xffff'ffffu;
  std::uint32_t v = 0;
  if (off >= dr0 && off < 0xf0 && off % 4 == 0) { // DR and its mirrors
    if (rx_.count == 0) {
      ++rx_under;
      latched_ |= int_rxu;
      update_irq();
      return 0;
    }
    v = rx_.pop();
    update_irq();
    return v;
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
    v = (latched_ & int_txo) != 0 ? 1u : 0u;
    latched_ &= ~int_txo;
    break;
  case rxoicr:
    v = (latched_ & int_rxo) != 0 ? 1u : 0u;
    latched_ &= ~int_rxo;
    break;
  case rxuicr:
    v = (latched_ & int_rxu) != 0 ? 1u : 0u;
    latched_ &= ~int_rxu;
    break;
  case icr:
    v = (latched_ & (int_txo | int_rxo | int_rxu)) != 0 ? 1u : 0u;
    latched_ = 0;
    break;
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
  return v;
}

inline void ssi_model::write(std::uint32_t off, std::uint32_t v) noexcept {
  using namespace ssi_regs;
  if (gone)
    return;
  auto config = [&](std::uint32_t& r, std::uint32_t value) {
    if (en_)
      ++config_live;
    else
      r = value;
  };
  if (off >= dr0 && off < 0xf0 && off % 4 == 0) {
    if (!en_) {
      ++lost_words;
    } else if (tx_.count >= o_.tx_depth) {
      ++tx_over;
      latched_ |= int_txo;
    } else {
      tx_.push(v);
      if (tx_.count > max_tx_level)
        max_tx_level = tx_.count;
    }
    kick();
    update_irq();
    return;
  }
  switch (off) {
  case ssi_regs::ctrlr0: {
    const std::uint32_t size = o_.dfs32 ? v & dfs32_mask : v & dfs_mask;
    config(ctrlr0, (v & ~(dfs_mask | dfs32_mask) & 0x00ff'fff0u) | size);
    break;
  }
  case ssi_regs::ctrlr1:
    config(ctrlr1, v & 0xffffu);
    break;
  case ssi_regs::baudr:
    config(baudr, v & 0xfffeu);
    break;
  case ssienr:
    if ((v & 1u) != 0 && !en_) {
      en_ = true;
      index_ = 0;
      stall_now_ = stall_after;
      overrun_now_ = overrun_after;
      stall_after = overrun_after = -1;
    } else if ((v & 1u) == 0 && en_) {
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
    ser = v & ((1u << o_.native_lines) - 1);
    kick();
    break;
  case ssi_regs::txftlr:
    if (v < o_.tx_depth)
      txftlr = v;
    break;
  case ssi_regs::rxftlr:
    if (v < o_.rx_depth)
      rxftlr = v;
    break;
  case ssi_regs::imr:
    imr = v & 0x3fu;
    break;
  case 0xf0:
    rx_sample_dly = v & 0xffu;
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
    first_word_at = clock.t;
  const std::uint64_t ns = std::uint64_t{bits()} * baudr * 1'000'000'000ull / o_.clock_hz;
  due_ = clock.t + time::nanoseconds(static_cast<std::int64_t>(ns == 0 ? 1 : ns));
}

inline void ssi_model::finish_word() noexcept {
  using namespace ssi_regs;
  busy_ = false;
  last_word_at = clock.t;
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
  if (tx_.count == 0)
    deselect_native(); // SS_n follows the TX FIFO
  update_irq();
}

} // namespace vtr::designware::testing
