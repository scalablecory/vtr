// The bodies of spi.hpp's functions. Their declarations and contracts are in
// `../spi.hpp`, which includes this file at its end; included first, it includes
// spi.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/rp2350/spi.hpp> // IWYU pragma: keep

namespace vtr::rp2350 {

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

template <regs::bus GB, std::size_t N>
bool gpio_chip_selects<GB, N>::open() noexcept {
  for (std::uint8_t p : pins_)
    if (!g_->output(p, true))
      return false;
  return true;
}

template <regs::bus GB, std::size_t N>
void gpio_chip_selects<GB, N>::select(unsigned i) noexcept {
  if (i < N)
    g_->write(pins_[i], false);
}

template <regs::bus GB, std::size_t N>
void gpio_chip_selects<GB, N>::deselect(unsigned i) noexcept {
  if (i < N)
    g_->write(pins_[i], true);
}

template <regs::bus B, chip_selects CS>
bool spi_master<B, CS>::open() noexcept {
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

template <regs::bus B, chip_selects CS>
void spi_master<B, CS>::set_clock(std::uint32_t clk_hz) noexcept {
  clk_hz_ = clk_hz;
  current_ = {};
}

template <regs::bus B, chip_selects CS>
bus_result<void> spi_master<B, CS>::transfer(const spi_config& cfg, std::span<const std::uint8_t> w,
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
  for (unsigned i = 0; !stuck && (b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_bsy);
       ++i)
    stuck = i >= max_polls;
  if (!stuck) {
    cs_.deselect(cfg.chip_select);
    return {};
  }
  // A reply lost to an overrun (which the eight-frame bound rules out, short of another
  // reader of the FIFO) also stops the count short: fault, not timeout.
  const bool lost = (r_.bus().template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) != 0;
  // The PL022 cannot flush its FIFOs: the frames still queued would go out whenever the
  // clock came back, after the select is gone. Stop the SSP and reset the block (which
  // empties both FIFOs) before the select is released; the next transfer reprograms it.
  const bool reset_ok = reset_block();
  cs_.deselect(cfg.chip_select);
  if (lost || !reset_ok)
    return std::unexpected(bus_error::fault);
  return std::unexpected(bus_error::timeout);
}

template <regs::bus B, chip_selects CS>
std::uint32_t spi_master<B, CS>::clock_hz(std::uint32_t max_hz) const noexcept {
  return spi_rate_for(clk_hz_, max_hz).hz;
}

template <regs::bus B, chip_selects CS>
template <regs::bus DB>
bus_result<void> spi_master<B, CS>::start_exchange(const spi_config& cfg, dma<DB>& d,
                                                   dma_channels ch, std::uint32_t tx_addr,
                                                   std::uint32_t rx_addr,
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
  b.template write<std::uint32_t>(spi_regs::dmacr, spi_regs::dmacr_rxdmae | spi_regs::dmacr_txdmae);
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

template <regs::bus B, chip_selects CS>
template <regs::bus DB>
bus_result<bool> spi_master<B, CS>::poll_exchange(dma<DB>& d) noexcept {
  if (!exch_.active)
    return std::unexpected(bus_error::fault);
  const dma_state rs = d.state(exch_.ch.rx), ts = d.state(exch_.ch.tx);
  const bool lost = (r_.bus().template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) != 0;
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

template <regs::bus B, chip_selects CS>
template <regs::bus DB>
bus_result<void> spi_master<B, CS>::abort_exchange(dma<DB>& d) noexcept {
  if (!exch_.active)
    return std::unexpected(bus_error::fault);
  if (!stop_exchange(d))
    return std::unexpected(bus_error::fault);
  return std::unexpected(bus_error::timeout);
}

template <regs::bus B, chip_selects CS>
template <regs::bus DB>
bool spi_master<B, CS>::stop_exchange(dma<DB>& d) noexcept {
  const bool aborted =
      d.abort(static_cast<std::uint16_t>((1u << exch_.ch.rx) | (1u << exch_.ch.tx)));
  const bool reset = reset_block();
  cs_.deselect(exch_.cs);
  exch_.active = false;
  return aborted && reset;
}

template <regs::bus B, chip_selects CS>
bool spi_master<B, CS>::reset_block() noexcept {
  r_.bus().template write<std::uint32_t>(spi_regs::cr1, 0);
  resets<B> rs(resets_);
  const bool ok = rs.cycle(reset_bit(block_));
  current_ = {}; // reprogram (and so re-enable) next time
  return ok;
}

template <regs::bus B, chip_selects CS>
void spi_master<B, CS>::drain() noexcept {
  auto& b = r_.bus();
  for (unsigned i = 0; i <= spi_regs::fifo_depth; ++i) {
    if ((b.template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_rne) == 0)
      break;
    (void)b.template read<std::uint32_t>(spi_regs::dr);
  }
  b.template write<std::uint32_t>(spi_regs::icr, spi_regs::ris_ror);
}

template <regs::bus B, chip_selects CS>
bool spi_master<B, CS>::program(const spi_config& cfg) noexcept {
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

template <regs::bus B>
void spi_slave<B>::open(spi_mode mode) noexcept {
  auto& b = r_.bus();
  b.template write<std::uint32_t>(spi_regs::cr1, 0);
  b.template write<std::uint32_t>(spi_regs::imsc, 0);
  b.template write<std::uint32_t>(spi_regs::dmacr, 0);
  b.template write<std::uint32_t>(spi_regs::cpsr, 12);
  b.template write<std::uint32_t>(spi_regs::cr0, spi_cr0(mode, 0));
  b.template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms);
  b.template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms | spi_regs::cr1_sse);
}

template <regs::bus B>
constexpr std::uint32_t spi_slave<B>::max_sck_hz(std::uint32_t clk_hz) noexcept {
  return clk_hz / 12;
}

template <regs::bus B>
bool spi_slave<B>::put(std::uint8_t v) noexcept {
  if ((r_.bus().template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_tnf) == 0)
    return false;
  r_.bus().template write<std::uint32_t>(spi_regs::dr, v);
  return true;
}

template <regs::bus B>
bool spi_slave<B>::get(std::uint8_t& v) noexcept {
  if ((r_.bus().template read<std::uint32_t>(spi_regs::sr) & spi_regs::sr_rne) == 0)
    return false;
  v = static_cast<std::uint8_t>(r_.bus().template read<std::uint32_t>(spi_regs::dr));
  return true;
}

template <regs::bus B>
bool spi_slave<B>::take_overrun() noexcept {
  if ((r_.bus().template read<std::uint32_t>(spi_regs::ris) & spi_regs::ris_ror) == 0)
    return false;
  r_.bus().template write<std::uint32_t>(spi_regs::icr, spi_regs::ris_ror);
  return true;
}

} // namespace vtr::rp2350
