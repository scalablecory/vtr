// SPI0 and SPI1, Arm PrimeCell SSP (PL022) blocks (datasheet 12.3), 8-bit Motorola frames.
//
// spi_master: the HAT's SPI1, shared by the TDCs, DACs and the synthesizer, each with its
// own chip select on a SIO GPIO (the SSP's own CSn pulses high between frames when
// SPH = 0, modes 0 and 2, 12.3.4.10 and 12.3.4.12). A transfer selects the device, clocks out the
// write bytes and then zeros while it collects the read bytes, and deselects: the spi_controller
// contract of the HAT's bus interface (serial.hpp). It keeps at most eight frames in flight (the RX
// FIFO's depth), so the receive FIFO cannot overrun however slowly it is read.
//
// spi_slave: SPI0 as the Raspberry Pi's device: bytes the Pi clocks in are read with
// get, bytes for it to clock out are queued with put. SSPCLK (clk_peri) must be at least
// 12 times the Pi's SCK (12.3.4.4): 12.5 MHz at 150 MHz.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/serial.hpp>

namespace vtr::rp2350 {

namespace spi_regs { // Table 1152
inline constexpr std::uint32_t cr0 = 0x000, cr1 = 0x004, dr = 0x008, sr = 0x00c, cpsr = 0x010,
                               imsc = 0x014, ris = 0x018, mis = 0x01c, icr = 0x020, dmacr = 0x024;
// SSPCR0 (Table 1153): SCR 15:8, SPH 7, SPO 6, FRF 5:4 (0: Motorola), DSS 3:0 (7: 8 bits).
inline constexpr std::uint32_t cr0_sph = 1u << 7, cr0_spo = 1u << 6, cr0_dss_8 = 7,
                               cr0_scr_shift = 8;
// SSPCR1 (Table 1154).
inline constexpr std::uint32_t cr1_lbm = 1u << 0, cr1_sse = 1u << 1, cr1_ms = 1u << 2,
                               cr1_sod = 1u << 3;
// SSPSR (Table 1156).
inline constexpr std::uint32_t sr_tfe = 1u << 0, sr_tnf = 1u << 1, sr_rne = 1u << 2,
                               sr_rff = 1u << 3, sr_bsy = 1u << 4;
// SSPRIS / SSPICR (Tables 1159, 1161): receive overrun, receive timeout.
inline constexpr std::uint32_t ris_ror = 1u << 0, ris_rt = 1u << 1;
// SSPDMACR (Table 1162).
inline constexpr std::uint32_t dmacr_rxdmae = 1u << 0, dmacr_txdmae = 1u << 1;
inline constexpr unsigned fifo_depth = 8;
} // namespace spi_regs

// The SSP's bit rate: SSPCLK / (CPSDVSR * (1 + SCR)), CPSDVSR even 2 to 254, SCR 0 to 255.
struct spi_rate {
  std::uint8_t cpsdvsr = 0; // 0: none reaches the request
  std::uint8_t scr = 0;
  std::uint32_t hz = 0;
};
// The fastest rate whose exact value is at or below `max_hz` (the smallest divisor
// CPSDVSR x (1 + SCR); the lowest prescaler among equals). `hz` is the rate rounded down.
constexpr spi_rate spi_rate_for(std::uint32_t clk_hz, std::uint32_t max_hz) noexcept {
  spi_rate best;
  std::uint64_t best_div = 0;
  if (clk_hz == 0 || max_hz == 0)
    return best;
  for (std::uint32_t p = 2; p <= 254; p += 2) {
    const std::uint64_t step = std::uint64_t{p} * max_hz;
    const std::uint64_t div = (clk_hz + step - 1) / step; // 1 + SCR, rounded up
    if (div > 256)
      continue;
    if (best_div == 0 || p * div < best_div) {
      best_div = p * div;
      best = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(div - 1),
              static_cast<std::uint32_t>(clk_hz / best_div)};
    }
  }
  return best;
}

constexpr std::uint32_t spi_cr0(spi_mode m, std::uint8_t scr) noexcept {
  const auto v = static_cast<unsigned>(m);
  return std::uint32_t{scr} << spi_regs::cr0_scr_shift | ((v & 1u) ? spi_regs::cr0_sph : 0) |
         ((v & 2u) ? spi_regs::cr0_spo : 0) | spi_regs::cr0_dss_8;
}

// Chip selects: `count()` of them, `select(i)` and `deselect(i)`.
template <class C>
concept chip_selects = requires(C& c, unsigned i) {
  { c.count() } noexcept -> std::convertible_to<unsigned>;
  { c.select(i) } noexcept;
  { c.deselect(i) } noexcept;
};

// Active-low chip selects on SIO GPIOs. open() drives each high (deselected) before
// enabling its output, so no device sees a select pulse at start-up.
template <regs::bus GB, std::size_t N>
class gpio_chip_selects {
public:
  gpio_chip_selects(gpio<GB>& g, std::array<std::uint8_t, N> pins) noexcept : g_(&g), pins_(pins) {}
  bool open() noexcept {
    for (std::uint8_t p : pins_)
      if (!g_->output(p, true))
        return false;
    return true;
  }
  [[nodiscard]] unsigned count() const noexcept { return N; }
  void select(unsigned i) noexcept {
    if (i < N)
      g_->write(pins_[i], false);
  }
  void deselect(unsigned i) noexcept {
    if (i < N)
      g_->write(pins_[i], true);
  }

private:
  gpio<GB>* g_;
  std::array<std::uint8_t, N> pins_;
};

template <regs::bus B, chip_selects CS>
class spi_master {
public:
  // `clk_hz` is clk_peri's rate (clocks<B>::peri_hz()); `resets_bus` and `which` (spi0 or
  // spi1) reset the block after a timeout.
  spi_master(B bus, B resets_bus, block_reset which, CS cs, std::uint32_t clk_hz) noexcept
      : r_(bus), resets_(resets_bus), block_(which), cs_(cs), clk_hz_(clk_hz) {}

  // The SSP off as a master, its interrupts and DMA requests off, the selects released. Needs
  // clk_peri and the block out of reset. False, touching nothing, while a DMA exchange runs.
  [[nodiscard]] bool open() noexcept {
    if (exch_.active)
      return false;
    auto& b = r_.bus();
    b.template write<std::uint32_t>(spi_regs::cr1, 0);
    b.template write<std::uint32_t>(spi_regs::imsc, 0);
    b.template write<std::uint32_t>(spi_regs::dmacr, 0);
    for (unsigned i = 0; i < cs_.count(); ++i)
      cs_.deselect(i);
    current_ = {};
    return true;
  }
  // clk_peri changed (a reference switch): the next transfer reprograms the divider.
  void set_clock(std::uint32_t clk_hz) noexcept {
    clk_hz_ = clk_hz;
    current_ = {};
  }

  // One chip-select assertion: `w` clocked out, what arrives meanwhile dropped, then
  // `r.size()` zeros clocked out and what arrives kept in `r`. fault: a chip select past
  // the last, a rate below the slowest divider, or received data lost; timeout: the
  // shifter made no progress for max_polls status reads.
  [[nodiscard]] bus_result<void> transfer(const spi_config& cfg, std::span<const std::uint8_t> w,
                                          std::span<std::uint8_t> r) noexcept {
    if (cfg.chip_select >= cs_.count() || exch_.active)
      return std::unexpected(bus_error::fault);
    if (!program(cfg))
      return std::unexpected(bus_error::fault);
    auto& b = r_.bus();
    drain();
    cs_.select(cfg.chip_select);
    const std::size_t total = w.size() + r.size();
    std::size_t sent = 0, got = 0;
    unsigned idle = 0;
    bool stuck = false;
    while (got < total) {
      const std::uint32_t sr = b.template read<std::uint32_t>(spi_regs::sr);
      bool moved = false;
      if (sr & spi_regs::sr_rne) {
        const auto v = static_cast<std::uint8_t>(b.template read<std::uint32_t>(spi_regs::dr));
        if (got >= w.size())
          r[got - w.size()] = v;
        ++got;
        moved = true;
      }
      if (sent < total && sent - got < spi_regs::fifo_depth && (sr & spi_regs::sr_tnf)) {
        b.template write<std::uint32_t>(spi_regs::dr, sent < w.size() ? w[sent] : 0u);
        ++sent;
        moved = true;
      }
      idle = moved ? 0 : idle + 1;
      if (idle > max_polls) {
        stuck = true;
        break;
      }
    }
    // The last frame is in once its byte is: BSY clears with it (bounded all the same).
    for (unsigned i = 0;
         !stuck && (b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_bsy); ++i)
      stuck = i >= max_polls;
    if (!stuck) {
      cs_.deselect(cfg.chip_select);
      return {};
    }
    // A reply lost to an overrun (which the eight-frame bound rules out, short of another
    // reader of the FIFO) also stops the count short: fault, not timeout.
    const bool lost = (b.template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) != 0;
    // The PL022 cannot flush its FIFOs: the frames still queued would go out whenever the
    // clock came back, after the select is gone. Stop the SSP and reset the block (which
    // empties both FIFOs) before the select is released; the next transfer reprograms it.
    const bool reset_ok = reset_block();
    cs_.deselect(cfg.chip_select);
    if (lost || !reset_ok)
      return std::unexpected(bus_error::fault);
    return std::unexpected(bus_error::timeout);
  }

  // The rate the last transfer ran at.
  [[nodiscard]] std::uint32_t rate_hz() const noexcept { return current_.hz; }

  // --- DMA (12.3.4.13 and 12.6) ----------------------------------------------------------
  // A full-duplex frame moved by two DMA channels while the CPU does other work: `n` bytes
  // from `tx_addr` clocked out, the `n` that arrive meanwhile written to `rx_addr` (bus
  // addresses: the buffers belong to the exchange until it ends). The RX channel is paced
  // by the SSP's RX request, the TX channel by its TX request; as each received byte
  // needs a sent one, round-robin arbitration (12.6) keeps RX level with TX however busy
  // the other channels are, so the RX FIFO cannot overrun.
  // start_exchange selects the device and starts both; poll_exchange reports pending
  // (false) or done (true: the select released), or fault after a DMA bus error or an
  // overrun; abort_exchange (the caller's deadline passed) stops both channels, resets the
  // block so nothing queued goes out later, releases the select and returns timeout.
  // Each ends with the SSP's DMA requests off. fault from start_exchange: a bad request,
  // an exchange already running, or a channel that would not start (nothing selected).
  struct dma_channels {
    unsigned tx, rx;
    std::uint32_t dr; // the SSP's SSPDR bus address (base::spi1 + spi_regs::dr)
  };
  template <regs::bus DB>
  bus_result<void> start_exchange(const spi_config& cfg, dma<DB>& d, dma_channels ch,
                                  std::uint32_t tx_addr, std::uint32_t rx_addr,
                                  std::uint32_t n) noexcept {
    if (exch_.active || cfg.chip_select >= cs_.count() || n == 0 || ch.tx == ch.rx)
      return std::unexpected(bus_error::fault);
    if (!program(cfg))
      return std::unexpected(bus_error::fault);
    auto& b = r_.bus();
    drain();
    dma_config rx;
    rx.read = ch.dr;
    rx.write = rx_addr;
    rx.count = n;
    rx.incr_read = false;
    rx.treq = block_ == block_reset::spi0 ? dreq::spi0_rx : dreq::spi1_rx;
    dma_config tx;
    tx.read = tx_addr;
    tx.write = ch.dr;
    tx.count = n;
    tx.incr_write = false;
    tx.treq = block_ == block_reset::spi0 ? dreq::spi0_tx : dreq::spi1_tx;
    if (!dma<DB>::valid(ch.rx, rx) || !dma<DB>::valid(ch.tx, tx))
      return std::unexpected(bus_error::fault);
    cs_.select(cfg.chip_select);
    b.template write<std::uint32_t>(spi_regs::dmacr,
                                    spi_regs::dmacr_rxdmae | spi_regs::dmacr_txdmae);
    // RX first: it is waiting before the first frame can arrive.
    if (!d.start(ch.rx, rx)) {
      b.template write<std::uint32_t>(spi_regs::dmacr, 0);
      cs_.deselect(cfg.chip_select);
      return std::unexpected(bus_error::fault);
    }
    if (!d.start(ch.tx, tx)) {
      (void)d.abort(static_cast<std::uint16_t>(1u << ch.rx));
      b.template write<std::uint32_t>(spi_regs::dmacr, 0);
      cs_.deselect(cfg.chip_select);
      return std::unexpected(bus_error::fault);
    }
    exch_ = {true, cfg.chip_select, ch};
    return {};
  }
  template <regs::bus DB>
  bus_result<bool> poll_exchange(dma<DB>& d) noexcept {
    if (!exch_.active)
      return std::unexpected(bus_error::fault);
    const dma_state rs = d.state(exch_.ch.rx), ts = d.state(exch_.ch.tx);
    const bool lost =
        (r_.bus().template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) != 0;
    if (rs == dma_state::error || ts == dma_state::error || lost) {
      (void)stop_exchange(d);
      return std::unexpected(bus_error::fault);
    }
    // RX finishing means TX has: each received byte followed a sent one, and the counts
    // are equal. The last frame is in once the RX channel has its byte.
    if (rs == dma_state::running)
      return false;
    auto& b = r_.bus();
    for (unsigned i = 0; b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_bsy; ++i)
      if (i >= max_polls) {
        (void)stop_exchange(d);
        return std::unexpected(bus_error::timeout);
      }
    b.template write<std::uint32_t>(spi_regs::dmacr, 0);
    d.acknowledge(exch_.ch.rx);
    d.acknowledge(exch_.ch.tx);
    cs_.deselect(exch_.cs);
    exch_.active = false;
    return true;
  }
  template <regs::bus DB>
  bus_result<void> abort_exchange(dma<DB>& d) noexcept {
    if (!exch_.active)
      return std::unexpected(bus_error::fault);
    if (!stop_exchange(d))
      return std::unexpected(bus_error::fault);
    return std::unexpected(bus_error::timeout);
  }
  [[nodiscard]] bool exchanging() const noexcept { return exch_.active; }

private:
  // Both channels aborted, the SSP stopped and reset (its FIFOs emptied), the select
  // released. False if the abort or the reset did not finish.
  template <regs::bus DB>
  bool stop_exchange(dma<DB>& d) noexcept {
    const bool aborted =
        d.abort(static_cast<std::uint16_t>((1u << exch_.ch.rx) | (1u << exch_.ch.tx)));
    const bool reset = reset_block();
    cs_.deselect(exch_.cs);
    exch_.active = false;
    return aborted && reset;
  }
  bool reset_block() noexcept {
    r_.bus().template write<std::uint32_t>(spi_regs::cr1, 0);
    resets<B> rs(resets_);
    const bool ok = rs.cycle(reset_bit(block_));
    current_ = {}; // reprogram (and so re-enable) next time
    return ok;
  }
  // Words a failed transfer left behind, and its overrun flag.
  void drain() noexcept {
    auto& b = r_.bus();
    for (unsigned i = 0; i <= spi_regs::fifo_depth; ++i) {
      if ((b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_rne) == 0)
        break;
      (void)b.template read<std::uint32_t>(spi_regs::dr);
    }
    b.template write<std::uint32_t>(spi_regs::icr, spi_regs::ris_ror);
  }

  // CR0 and CPSR for the mode and rate, written with the SSP disabled (and idle) only
  // when they change.
  bool program(const spi_config& cfg) noexcept {
    const spi_rate rate = spi_rate_for(clk_hz_, cfg.max_hz);
    if (rate.cpsdvsr == 0)
      return false;
    const std::uint32_t cr0 = spi_cr0(cfg.mode, rate.scr);
    if (current_.hz == rate.hz && current_.cr0 == cr0 && current_.cpsdvsr == rate.cpsdvsr)
      return true;
    auto& b = r_.bus();
    for (unsigned i = 0; i < max_polls; ++i)
      if ((b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_bsy) == 0)
        break;
    b.template write<std::uint32_t>(spi_regs::cr1, 0);
    b.template write<std::uint32_t>(spi_regs::cpsr, rate.cpsdvsr);
    b.template write<std::uint32_t>(spi_regs::cr0, cr0);
    b.template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_sse);
    current_ = {rate.hz, cr0, rate.cpsdvsr};
    return true;
  }

  struct programmed {
    std::uint32_t hz = 0, cr0 = 0;
    std::uint8_t cpsdvsr = 0;
  };
  struct exchange {
    bool active = false;
    unsigned cs = 0;
    dma_channels ch{};
  };
  regs::block<B> r_;
  B resets_;
  block_reset block_;
  CS cs_;
  std::uint32_t clk_hz_;
  programmed current_{};
  exchange exch_{};
};

template <regs::bus B>
class spi_slave {
public:
  explicit spi_slave(B bus) noexcept : r_(bus) {}

  // A slave in `mode`, 8-bit frames: the mode bit written while the SSP is disabled
  // (Table 1154), the prescaler at 12.3.4.4's slave value. Received words and queued
  // replies of an earlier session are dropped by the block's reset, not here.
  void open(spi_mode mode) noexcept {
    auto& b = r_.bus();
    b.template write<std::uint32_t>(spi_regs::cr1, 0);
    b.template write<std::uint32_t>(spi_regs::imsc, 0);
    b.template write<std::uint32_t>(spi_regs::dmacr, 0);
    b.template write<std::uint32_t>(spi_regs::cpsr, 12);
    b.template write<std::uint32_t>(spi_regs::cr0, spi_cr0(mode, 0));
    b.template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms);
    b.template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms | spi_regs::cr1_sse);
  }
  void close() noexcept { r_.bus().template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms); }
  // The fastest SCK the Pi may use: SSPCLK / 12.
  [[nodiscard]] static constexpr std::uint32_t max_sck_hz(std::uint32_t clk_hz) noexcept {
    return clk_hz / 12;
  }

  // A byte for the Pi's next frame; false when the TX FIFO is full.
  bool put(std::uint8_t v) noexcept {
    if ((r_.bus().template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_tnf) == 0)
      return false;
    r_.bus().template write<std::uint32_t>(spi_regs::dr, v);
    return true;
  }
  // A byte the Pi sent; false when none waits.
  bool get(std::uint8_t& v) noexcept {
    if ((r_.bus().template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_rne) == 0)
      return false;
    v = static_cast<std::uint8_t>(r_.bus().template read<std::uint32_t>(spi_regs::dr));
    return true;
  }
  // Whether the Pi sent a byte into a full RX FIFO (it was lost) since the last call.
  bool take_overrun() noexcept {
    if ((r_.bus().template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) == 0)
      return false;
    r_.bus().template write<std::uint32_t>(spi_regs::icr, spi_regs::ris_ror);
    return true;
  }

private:
  regs::block<B> r_;
};

} // namespace vtr::rp2350
