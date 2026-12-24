// The bodies of ssi.hpp's ssi_controller (the contract is there).
#pragma once

#include <vtr/designware/ssi.hpp>

namespace vtr::designware {

// --- set-up -----------------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::sticks(std::uint32_t reg, std::uint32_t v) noexcept {
  wr(reg, v);
  return rd(reg) == v;
}

// The FIFO behind TXFTLR or RXFTLR: a threshold below the depth sticks, one at or above it
// is not written (unverified: Linux spi-dw-core's dw_spi_hw_init probe). The largest value
// that sticks, found by halving, is the depth less one; 0 when even 1 does not stick.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
std::uint32_t ssi_controller<B, Clock, Cs, Depth, Dma>::depth_of(std::uint32_t reg) noexcept {
  if (!sticks(reg, 1))
    return 0;
  std::uint32_t lo = 1, hi = 257;
  while (hi - lo > 1) {
    const std::uint32_t mid = (lo + hi) / 2;
    if (sticks(reg, mid))
      lo = mid;
    else
      hi = mid;
  }
  wr(reg, 0);
  return lo + 1;
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
spi::result<void> ssi_controller<B, Clock, Cs, Depth, Dma>::start() noexcept {
  using namespace ssi_regs;
  if (q_.in_flight() != 0)
    return std::unexpected(spi::error::in_use);
  tx_depth_ = rx_depth_ = max_bits_ = 0;
  if (!cfg_.valid())
    return std::unexpected(spi::error::invalid_argument);
  wr(ssienr, 0);
  wr(imr, 0);
  mask_ = 0;
  // The word size: DFS in 3:0, or (unverified: Linux spi-dw-core's probe) DFS_32 in 20:16
  // when 3:0 does not take a write.
  wr(ctrlr0, dfs_mask);
  std::uint32_t v = rd(ctrlr0);
  if (v == 0xffff'ffffu)
    return std::unexpected(spi::error::fault);
  if ((v & dfs_mask) == dfs_mask) {
    dfs32_ = false;
  } else {
    wr(ctrlr0, dfs32_mask);
    v = rd(ctrlr0);
    if (v == 0xffff'ffffu || (v & dfs32_mask) != dfs32_mask)
      return std::unexpected(spi::error::fault);
    dfs32_ = true;
  }
  const std::uint32_t tx = depth_of(txftlr), rx = depth_of(rxftlr);
  if (tx < 2 || rx < 2)
    return std::unexpected(spi::error::fault);
  wr(ser, 0);
  max_bits_ = dfs32_ ? 32 : 16;
  tx_depth_ = tx;
  rx_depth_ = rx;
  return {};
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
spi::result<typename ssi_controller<B, Clock, Cs, Depth, Dma>::device>
ssi_controller<B, Clock, Cs, Depth, Dma>::attach(const spi::device_config& cfg) noexcept {
  if (auto r = spi::check_config(cfg); !r)
    return std::unexpected(r.error());
  if (!started())
    return std::unexpected(spi::error::fault);
  const std::uint32_t cs = cfg.chip_select;
  if (cs >= cfg_.native_selects + cs_.count() || cs >= ssi_max_selects)
    return std::unexpected(spi::error::invalid_argument);
  const std::uint32_t baud = ssi_divider(cfg_.clock_hz, cfg.max_hz);
  if (baud == 0 || cfg.order != spi::bit_order::msb_first || cfg.duplex != spi::duplex::full ||
      cfg.word_bits < 4 || cfg.word_bits > max_bits_)
    return std::unexpected(spi::error::unsupported);
  if (native(cs)) {
    // The block's own select: active low, about half a clock before and after the data.
    const std::uint64_t half_ns = std::uint64_t{baud} * 1'000'000'000u / (2ull * cfg_.clock_hz);
    if (cfg.cs == spi::cs_polarity::active_high || cfg.cs_setup_ns > half_ns ||
        cfg.cs_hold_ns > half_ns)
      return std::unexpected(spi::error::unsupported);
  }
  if ((bound_ >> cs & 1u) != 0)
    return std::unexpected(spi::error::in_use);
  bound_ |= 1u << cs;
  released_[cs] = time::instant::min();
  if (!native(cs))
    drive_select(cfg, false); // the line idles at its polarity from now
  return device(this, cfg, baud);
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::drive_select(const spi::device_config& c,
                                                            bool asserted) noexcept {
  const bool high = (c.cs == spi::cs_polarity::active_high) == asserted;
  cs_.drive(c.chip_select - cfg_.native_selects, high);
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
io::result<bool>
ssi_controller<B, Clock, Cs, Depth, Dma>::submit(slot& s, const detail::ssi_params& p) noexcept {
  if (!spi::check(p.config, s.buffer.size(), p.msg))
    return std::unexpected(io::error::invalid_argument);
  if (!started()) // a start() after the attach was refused
    return std::unexpected(io::error::io_failure);
  const std::uint32_t words = s.buffer.size() / spi::word_bytes(p.config.word_bits);
  // A native select needs the FIFO's burst, or the DMA path (decided when it starts).
  if (!Dma::enabled && native(p.config.chip_select) && (words > tx_depth_ || words > rx_depth_))
    return std::unexpected(io::error::unsupported);
  s.payload.params = p;
  s.payload.cancel = false;
  s.payload.transferred = 0;
  q_.push(s);
  return false;
}

// --- the event source ---------------------------------------------------------------------

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::poll() noexcept {
  bool any = false;
  for (;;) {
    if (q_.complete_canceled(-static_cast<std::int64_t>(spi::error::canceled))) {
      any = true;
      continue;
    }
    if (active_ == nullptr) {
      if (!start_next())
        break;
      continue;
    }
    const slot* before = active_;
    if (!step())
      break;
    any = any || active_ != before;
  }
  return any;
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
time::instant ssi_controller<B, Clock, Cs, Depth, Dma>::next_due() const noexcept {
  if (q_.any_canceled())
    return time::instant::min(); // a queued one completes at the next poll()
  if (active_ == nullptr)
    return q_.empty() ? time::instant::max() : idle_until_;
  const time::instant polled = poll_due_ < deadline_ ? poll_due_ : deadline_;
  if (dma_on()) {
    // The setup waits for the FIFO to fill and the running transfer for the chains, which
    // only the DMA engine's line announces; once they are done, BUSY.
    if (phase_ == phase::setup)
      return phase_due_ > polled ? phase_due_ : polled;
    if (phase_ == phase::running) {
      if constexpr (Dma::enabled)
        return cfg_.interrupts && !dmas_.done ? deadline_ : polled;
    }
  }
  if (phase_ != phase::running)
    return phase_due_;
  // Polled, or every word back with BUSY still set (no interrupt says when it clears).
  if (!cfg_.interrupts || got_ == words_)
    return polled;
  return deadline_;
}

// --- a transaction --------------------------------------------------------------------------

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
time::duration ssi_controller<B, Clock, Cs, Depth, Dma>::word_time() const noexcept {
  const detail::ssi_params& p = active_->payload.params;
  const std::uint64_t ns =
      std::uint64_t{p.config.word_bits} * p.baudr * 1'000'000'000ull / cfg_.clock_hz;
  return time::nanoseconds(static_cast<std::int64_t>(ns == 0 ? 1 : ns));
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::start_next() noexcept {
  using namespace ssi_regs;
  io::op_id id{};
  slot* s = q_.front(id);
  if (s == nullptr) {
    idle_until_ = time::instant::min(); // what was waited for is gone, canceled
    return false;
  }
  const spi::device_config& config = s->payload.params.config;
  const std::uint32_t cs = config.chip_select;
  const time::instant now = clock_->now();
  idle_until_ = released_[cs] == time::instant::min()
                    ? time::instant::min()
                    : released_[cs] + time::nanoseconds(config.cs_idle_ns);
  if (now < idle_until_)
    return false; // the select has not been idle long enough
  q_.pop();
  active_ = s;
  active_id_ = id;
  words_ = static_cast<std::uint32_t>(s->buffer.size()) / spi::word_bytes(config.word_bits);
  sent_ = got_ = 0;
  const std::uint32_t frame = config.word_bits - 1u;
  std::uint32_t c0 = dfs32_ ? frame << dfs32_shift : frame;
  if (spi::cpha(config.mode))
    c0 |= ctrlr0_scph;
  if (spi::cpol(config.mode))
    c0 |= ctrlr0_scpol;
  const std::uint32_t divider = s->payload.params.baudr;
  wr(ssienr, 0);
  // Whole, not modified: with SSTE set, a native select would end after each word.
  wr(ctrlr0, c0 & ~ctrlr0_sste);
  wr(baudr, divider);
  wr(txftlr, tx_depth_ / 2);
  rx_tl_ = mask_ = ~0u;
  const std::uint64_t period = std::uint64_t{divider} * 1'000'000'000ull / cfg_.clock_hz + 1;
  const std::uint64_t bits = std::uint64_t{config.word_bits} * words_ + 2;
  deadline_ = now + time::nanoseconds(static_cast<std::int64_t>(2 * bits * period)) +
              time::nanoseconds(config.cs_setup_ns) + time::nanoseconds(config.cs_hold_ns) +
              cfg_.slack;
  poll_due_ = now;
  if constexpr (Dma::enabled) {
    const ssi_dma_start how = begin_dma();
    if (how == ssi_dma_start::started) {
      wr(ser, 0); // SER selects the line once the engine has filled the FIFO
      wr(ssienr, 1);
      if (!native(cs))
        drive_select(config, true);
      phase_ = phase::setup;
      phase_due_ = now + time::nanoseconds(native(cs) ? 0 : config.cs_setup_ns);
      update_mask();
      return true;
    }
    if (native(cs) && (words_ > tx_depth_ || words_ > rx_depth_))
      return complete(0,
                      how == ssi_dma_start::broken ? spi::error::fault : spi::error::unsupported);
  }
  // Every word in with SER clear, then SER selects the line (unverified: Linux spi-dw-core
  // holds a master's words while SER is clear; 4.10 does not say).
  if (native(cs)) {
    wr(ser, 0);
    wr(ssienr, 1);
    feed(tx_depth_);
    wr(ser, 1u << cs);
    phase_ = phase::running;
  } else {
    wr(ser, 1);
    wr(ssienr, 1);
    drive_select(config, true);
    phase_ = phase::setup;
    phase_due_ = now + time::nanoseconds(config.cs_setup_ns);
  }
  return true;
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::step() noexcept {
  const time::instant now = clock_->now();
  switch (phase_) {
  case phase::setup:
    if (dma_on())
      return step_setup_dma(now);
    if (now < phase_due_)
      return false;
    phase_ = phase::running;
    return true;
  case phase::running:
    return dma_on() ? step_running_dma(now) : step_running(now);
  case phase::hold:
    if (now < phase_due_)
      return false;
    release();
    return complete(static_cast<std::uint32_t>(active_->buffer.size()), spi::error{});
  default:
    return complete(0, spi::error::fault);
  }
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
spi::segment_kind
ssi_controller<B, Clock, Cs, Depth, Dma>::kind_of(std::uint32_t word) const noexcept {
  const detail::ssi_params& p = active_->payload.params;
  const std::uint32_t at = word * spi::word_bytes(p.config.word_bits);
  std::uint32_t end = 0;
  for (std::size_t k = 0; k < p.msg.count; ++k) {
    end += p.msg.segments[k].bytes;
    if (at < end)
      return p.msg.segments[k].kind;
  }
  return p.msg.segments[p.msg.count - 1].kind;
}

// Words into DR while `room` lasts and the RX FIFO has room for every word in flight.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::feed(std::uint32_t room) noexcept {
  const spi::device_config& c = active_->payload.params.config;
  std::span<const std::byte> buf = active_->buffer.bytes();
  while (room > 0 && sent_ < words_ && sent_ - got_ < rx_depth_) {
    const std::uint32_t w = kind_of(sent_) == spi::segment_kind::read
                                ? c.fill & spi::word_mask(c.word_bits)
                                : spi::load_word(buf, sent_, c.word_bits);
    wr(ssi_regs::dr0, w);
    ++sent_;
    --room;
  }
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::drain(std::uint32_t n) noexcept {
  const std::uint8_t bits = active_->payload.params.config.word_bits;
  std::span<std::byte> buf = active_->buffer.bytes();
  for (; n > 0 && got_ < sent_; --n) {
    const std::uint32_t w = rd(ssi_regs::dr0);
    if (kind_of(got_) != spi::segment_kind::write)
      spi::store_word(buf, got_, bits, w);
    ++got_;
  }
}

// IMR and RXFTLR for what the transaction waits on (the header comment's "Interrupts");
// written only when they change. Every word sent brings one back, so RXFI alone paces the
// refill: while words remain, some are in flight (feed leaves none waiting with room).
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::update_mask() noexcept {
  using namespace ssi_regs;
  if (!cfg_.interrupts)
    return;
  std::uint32_t m = int_rxo;
  const std::uint32_t inflight = dma_on() ? 0u : sent_ - got_; // the engine paces DMA
  if (inflight != 0) {
    m |= int_rxf;
    const std::uint32_t half = rx_depth_ / 2;
    const std::uint32_t tl = (inflight < half ? inflight : half) - 1;
    if (tl != rx_tl_) {
      wr(rxftlr, tl);
      rx_tl_ = tl;
    }
  }
  if (m != mask_) {
    wr(imr, m);
    mask_ = m;
  }
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::step_running(time::instant now) noexcept {
  using namespace ssi_regs;
  const std::uint32_t wb = spi::word_bytes(active_->payload.params.config.word_bits);
  const std::uint32_t raw = rd(risr);
  const std::uint32_t rx_level = raw == 0xffff'ffffu ? raw : rd(rxflr);
  if (raw == 0xffff'ffffu || rx_level > rx_depth_) { // a dropped link
    ++stats_.gone;
    release();
    return complete(got_ * wb, spi::error::fault);
  }
  if ((raw & int_rxo) != 0) { // a received word was lost
    (void)rd(rxoicr);
    ++stats_.overruns;
    release();
    return complete(got_ * wb, spi::error::fault);
  }
  drain(rx_level);
  if (!native(active_->payload.params.config.chip_select) && sent_ < words_) {
    const std::uint32_t level = rd(txflr);
    if (level > tx_depth_) {
      ++stats_.gone;
      release();
      return complete(got_ * wb, spi::error::fault);
    }
    feed(tx_depth_ - level);
  }
  if (got_ == words_) {
    const std::uint32_t status = rd(sr);
    if (status != 0xffff'ffffu && (status & sr_busy) == 0) {
      if (native(active_->payload.params.config.chip_select)) {
        release();
        return complete(static_cast<std::uint32_t>(active_->buffer.size()), spi::error{});
      }
      phase_ = phase::hold;
      phase_due_ = now + time::nanoseconds(active_->payload.params.config.cs_hold_ns);
      return true;
    }
  }
  if (now >= deadline_) {
    ++stats_.timeouts;
    release();
    return complete(got_ * wb, spi::error::timeout);
  }
  const std::uint32_t left = words_ - got_, half = rx_depth_ / 2;
  poll_due_ = now + word_time() * (left == 0 ? 1 : left < half ? left : half);
  update_mask();
  return false;
}

// --- the DMA path (the header comment's "DMA") ----------------------------------------------

// The chains started, then the handshake levels and DMACR; or the path's refusal.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
ssi_dma_start ssi_controller<B, Clock, Cs, Depth, Dma>::begin_dma() noexcept {
  using namespace ssi_regs;
  const spi::device_config& c = active_->payload.params.config;
  const std::uint32_t burst = dma_burst();
  const ssi_dma_start how = dma_.begin(active_->buffer, active_->payload.params.msg, c.word_bits,
                                       c.fill & spi::word_mask(c.word_bits), burst);
  if (how != ssi_dma_start::started) {
    ++stats_.dma_refused;
    return how;
  }
  if constexpr (Dma::enabled)
    dmas_ = {.on = true, .done = false, .quarantine = false};
  ++stats_.dma;
  wr(dmatdlr, tx_depth_ - burst);
  wr(dmardlr, burst - 1);
  wr(dmacr, dmacr_tdmae | dmacr_rdmae);
  return how;
}

// The chains stopped (a no-op once done) and DMACR cleared; a channel that would not stop
// keeps the lease (complete() retains it).
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::end_dma() noexcept {
  if constexpr (Dma::enabled) {
    if (!dma_.finish()) {
      dmas_.quarantine = true;
      ++stats_.quarantined;
    }
    wr(ssi_regs::dmacr, 0);
    dmas_.on = false;
  }
}

// SER waits for the engine to put the first words in the TX FIFO (and a GPIO select's setup
// time); bounded by the transaction's deadline.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::step_setup_dma(time::instant now) noexcept {
  using namespace ssi_regs;
  const std::uint32_t level = rd(txflr);
  if (level == 0xffff'ffffu || level > tx_depth_) {
    ++stats_.gone;
    release();
    return complete(0, spi::error::fault);
  }
  if (dma_.poll() == ssi_dma_state::failed) {
    ++stats_.dma_faults;
    release();
    return complete(dma_.received(), spi::error::fault);
  }
  const std::uint32_t want = tx_depth_ - dma_burst() + 1;
  if (now >= phase_due_ && level >= (words_ < want ? words_ : want)) {
    const std::uint32_t cs = active_->payload.params.config.chip_select;
    wr(ser, native(cs) ? 1u << cs : 1u);
    phase_ = phase::running;
    poll_due_ = now;
    return true;
  }
  if (now >= deadline_) {
    ++stats_.timeouts;
    release();
    return complete(dma_.received(), spi::error::timeout);
  }
  poll_due_ = now + word_time();
  return false;
}

// RXOI and a dropped link as by the FIFO; then the chains: done, and BUSY clear, ends it.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::step_running_dma(time::instant now) noexcept {
  using namespace ssi_regs;
  const std::uint32_t raw = rd(risr);
  if (raw == 0xffff'ffffu) {
    ++stats_.gone;
    release();
    return complete(dma_.received(), spi::error::fault);
  }
  if ((raw & int_rxo) != 0) { // the engine fell behind: a received word was lost
    (void)rd(rxoicr);
    ++stats_.overruns;
    release();
    return complete(dma_.received(), spi::error::fault);
  }
  const ssi_dma_state st = dma_.poll();
  if (st == ssi_dma_state::failed) {
    ++stats_.dma_faults;
    release();
    return complete(dma_.received(), spi::error::fault);
  }
  if (st == ssi_dma_state::done) {
    if constexpr (Dma::enabled)
      dmas_.done = true;
    const std::uint32_t status = rd(sr);
    if (status != 0xffff'ffffu && (status & sr_busy) == 0) {
      const spi::device_config& c = active_->payload.params.config;
      if (native(c.chip_select)) {
        release();
        return complete(static_cast<std::uint32_t>(active_->buffer.size()), spi::error{});
      }
      end_dma();
      phase_ = phase::hold;
      phase_due_ = now + time::nanoseconds(c.cs_hold_ns);
      return true;
    }
  }
  if (now >= deadline_) {
    ++stats_.timeouts;
    release();
    return complete(dma_.received(), spi::error::timeout);
  }
  poll_due_ = now + word_time() * (rx_depth_ / 2);
  return false;
}

// The block disabled (the transfer stopped, both FIFOs flushed), then the select released
// (SER cleared, or the GPIO line to its idle level), and the interrupts masked. A DMA
// path's chains are stopped first, so the engine touches DR no more.
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
void ssi_controller<B, Clock, Cs, Depth, Dma>::release() noexcept {
  const spi::device_config& c = active_->payload.params.config;
  if (dma_on())
    end_dma();
  wr(ssi_regs::ssienr, 0);
  if (native(c.chip_select))
    wr(ssi_regs::ser, 0);
  else
    drive_select(c, false);
  if (cfg_.interrupts && mask_ != 0) {
    wr(ssi_regs::imr, 0);
    mask_ = 0;
  }
  released_[c.chip_select] = clock_->now();
}

template <regs::bus B, time::clock Clock, ssi_chip_selects Cs, std::size_t Depth, ssi_dma Dma>
bool ssi_controller<B, Clock, Cs, Depth, Dma>::complete(std::uint32_t transferred,
                                                        spi::error e) noexcept {
  slot* s = std::exchange(active_, nullptr);
  const auto total = static_cast<std::uint32_t>(s->buffer.size());
  s->payload.transferred = transferred < total ? transferred : total;
  phase_ = phase::idle;
  const std::int64_t result = e == spi::error{} ? 0 : -static_cast<std::int64_t>(e);
  if constexpr (Dma::enabled) {
    if (std::exchange(dmas_.quarantine, false)) { // the lease stays with the slot
      if (auto waiter = q_.table().complete_retained(active_id_,
                                                     -static_cast<std::int64_t>(spi::error::fault)))
        waiter.resume();
      return true;
    }
  }
  q_.complete(active_id_, result);
  return true;
}

} // namespace vtr::designware
