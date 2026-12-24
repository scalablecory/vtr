// A register model of DW_apb_ssi as an SPI master (ssi.hpp's registers, the RP2040 datasheet
// 4.10), with the bus in virtual time and spi::sim::target models on its native SS_n lines
// and on GPIO chip selects. Used by designware_ssi_test directly and, behind RP1's endpoint
// model, by rp1_spi_test. Not for images. The bodies are in detail/ssi_model.hpp.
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
// mid-transaction drops the select (counted by the target's selects). With CTRLR0's SSTE
// (option `sste`) set and SCPH 0 it is deselected after every word. GPIO select:
// `drive_cs(i, level)` selects GPIO target i while its line is at its active level, with
// CTRLR0's mode and size as they are then.
// DMA (4.10's DMACR, DMATDLR, DMARDLR): dma_request(true) is the TX handshake, a burst
// while TDMAE, the block enabled and TXFLR at or below DMATDLR, a single while the FIFO has
// room; dma_request(false) the RX one, a burst while RDMAE and RXFLR above DMARDLR, a single
// while a word waits. DR takes the engine's 8-, 16- and 32-bit accesses alike.
// Read into the IP where 4.10 is silent (README, "To verify on hardware"): words written with
// SER clear wait for SER; the threshold probe; DFS_32's place; the singles.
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
#include <vtr/designware/testing/handshake.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// One DW_apb_ssi block and its bus (see the header comment).
class ssi_model {
public:
  // The block's build parameters.
  struct options {
    std::uint32_t clock_hz = 200'000'000; // ssi_clk
    std::uint32_t tx_depth = 32, rx_depth = 32;
    bool dfs32 = true;              // DFS_32 in 20:16 (SSI_MAX_XFER_SIZE 32)
    std::uint32_t native_lines = 4; // SS_n lines
    bool sste = false;              // CTRLR0 has SSTE, set at reset; else the bit reads 0
  };
  ssi_model() : ssi_model(options{}) {}
  explicit ssi_model(const options& opts) : o_(opts) {
    if (opts.sste)
      ctrlr0 |= ssi_regs::ctrlr0_sste;
  }
  ssi_model(const ssi_model&) = delete;
  ssi_model& operator=(const ssi_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  // Puts `device` (which must outlive the model) on SS_n `line`, or on GPIO select `line`.
  void connect_native(std::uint32_t line, spi::sim::target& device) noexcept {
    native_[line] = &device;
  }
  void connect_gpio(std::uint32_t line, spi::sim::target& device,
                    bool active_high = false) noexcept {
    gpio_[line] = {&device, active_high, false};
  }
  // GPIO chip select `line` driven to `level`.
  void drive_cs(std::uint32_t line, bool level) noexcept {
    gpio_line& g = gpio_[line];
    const bool asserted = level == g.active_high;
    ++cs_edges;
    if (asserted && !g.selected) {
      g.selected = true;
      selected_at = clock.at;
      first_word_at = time::instant::max();
      unsigned n = 0;
      for (const auto& x : gpio_)
        n += x.selected ? 1u : 0u;
      if (n > 1)
        ++multi_select;
      if (g.device != nullptr)
        g.device->select(config_for(o_.native_lines + line), hz());
    } else if (!asserted && g.selected) {
      g.selected = false;
      deselected_at = clock.at;
      if (g.device != nullptr)
        g.device->deselect();
    }
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    return busy_ ? due_ : time::instant::max();
  }
  // Runs the bus up to `until` and sets the clock there.
  void advance_to(time::instant until) noexcept {
    while (busy_ && due_ <= until) {
      clock.at = due_;
      finish_word();
      kick();
    }
    if (until > clock.at)
      clock.at = until;
  }
  // The DMA handshakes (see the header comment): TX when `tx`, else RX.
  [[nodiscard]] dma_request dma_request_for(bool tx) const noexcept {
    using namespace ssi_regs;
    if (gone || !en_)
      return dma_request::none;
    if (tx) {
      if ((dmacr & dmacr_tdmae) == 0)
        return dma_request::none;
      return tx_.count <= dmatdlr      ? dma_request::burst
             : tx_.count < o_.tx_depth ? dma_request::single
                                       : dma_request::none;
    }
    if ((dmacr & dmacr_rdmae) == 0)
      return dma_request::none;
    return rx_.count > dmardlr ? dma_request::burst
           : rx_.count > 0     ? dma_request::single
                               : dma_request::none;
  }
  [[nodiscard]] std::uint32_t hz() const noexcept { return baudr == 0 ? 0 : o_.clock_hz / baudr; }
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

  unsigned config_live = 0, ser_busy = 0, lost_words = 0, tx_over = 0, rx_under = 0, baud_zero = 0,
           multi_select = 0, unknown = 0, widths = 0;
  std::uint64_t words = 0, cs_edges = 0, native_selects = 0;
  // A GPIO select's last assertion, its first word's start, the last word's end, and its last
  // release.
  time::instant selected_at{}, first_word_at{}, last_word_at{}, deselected_at{};
  std::uint32_t max_tx_level = 0, max_rx_level = 0;
  std::uint32_t ctrlr0 = 0x0007, ctrlr1 = 0, ser = 0, baudr = 0, txftlr = 0, rxftlr = 0, imr = 0x3f,
                rx_sample_dly = 0, dmacr = 0, dmatdlr = 0, dmardlr = 0;

  // --- the block's side -----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept;
  void write(std::uint32_t off, std::uint32_t value) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(ssi_model& model) noexcept : m_(&model) {}
    template <class T>
    T read(std::uint32_t off) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      return static_cast<T>(m_->read(off));
    }
    template <class T>
    void write(std::uint32_t off, T value) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      m_->write(off, static_cast<std::uint32_t>(value));
    }

  private:
    ssi_model* m_;
  };

private:
  struct gpio_line {
    spi::sim::target* device = nullptr;
    bool active_high = false, selected = false;
  };
  template <std::size_t N>
  struct fifo {
    std::array<std::uint32_t, N> slots{};
    std::uint32_t head = 0, count = 0;
    void push(std::uint32_t x) noexcept {
      slots[(head + count) % N] = x;
      ++count;
    }
    std::uint32_t pop() noexcept {
      const std::uint32_t x = slots[head];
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
        return g.device;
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

} // namespace vtr::designware::testing

#include <vtr/designware/detail/ssi_model.hpp>
