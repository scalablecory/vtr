// DW_apb_ssi transfers by DW_axi_dmac (axi_dmac.hpp): the DMA path ssi_controller takes
// when it is built with one (ssi.hpp, "DMA"). Two claimed channels, one each way, paced by
// the block's DMA handshakes (dma_tx_req, dma_rx_req and their singles, levels against
// DMATDLR and DMARDLR), moving words between the transfer's lease and DR.
//
// A transaction becomes two chains, one block per message segment:
//   TX: a write or exchange segment from the lease; a read segment from the fill word
//       (the scratch word, not incremented); every block into DR, fixed.
//   RX: from DR, fixed; a read or exchange segment into the lease; a write segment into
//       the sink word (the scratch word after it, not incremented).
// The item width is the word's (spi::word_bytes: 1, 2 or 4 bytes), so an 8-bit word is a
// byte access to DR. The lease is mapped both ways for the transfer (TX reads it ahead of
// RX writing it, word by word). The RX channel runs at a higher priority than TX, so the
// engine drains the RX FIFO before it fills TX further. `burst` is the MSIZE both use;
// ssi_controller writes DMATDLR at the TX FIFO's depth less it and DMARDLR at it less one.
//
// unverified: DW_apb_ssi's DMA handshake on RP1 (RP1 Peripherals 3.6 says only that the
// instances have DMA), DR taking 8- and 16-bit writes, and RP1's handshake numbers
// (rp1/dma.hpp). README, "To verify on hardware".
//
// Context: one core; used only from ssi_controller's poll().
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/designware/ssi.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/spi/spi.hpp>

namespace vtr::designware {

// Where the block's DR and handshakes are, as the engine sees them; and 8 bytes the engine
// reaches (4-byte aligned) for the fill and sink words, owned by the caller while the path
// exists.
struct ssi_dma_config {
  dma_addr dr{};
  std::uint8_t tx_handshake = 0, rx_handshake = 0;
  std::span<std::byte> scratch{};
  std::uint8_t priority = 0; // TX's; RX runs one above (at most 7)
  // Refuses a scratch under 8 bytes or not 4-byte aligned, one handshake for both
  // directions, a priority past 7.
  [[nodiscard]] bool valid() const noexcept {
    return scratch.size() >= 8 && (reinterpret_cast<std::uintptr_t>(scratch.data()) & 3u) == 0 &&
           tx_handshake != rx_handshake && priority <= 7;
  }
};

// Two channels of a DW_axi_dmac as an ssi_dma (see the header comment). Move-only; the
// controller (Dmac) outlives it.
template <class Dmac>
class ssi_axi_dma {
public:
  static constexpr bool enabled = true;
  using channel_type = typename Dmac::channel;

  ssi_axi_dma() noexcept = default;
  // `tx` and `rx` are claimed channels of one controller. Check ready() after: false when the
  // scratch is short, misaligned or unreachable.
  ssi_axi_dma(channel_type tx, channel_type rx, const ssi_dma_config& cfg) noexcept
      : tx_(std::move(tx)), rx_(std::move(rx)), cfg_(cfg) {
    ready_ = tx_ && rx_ && cfg.valid();
  }
  // Only before a transfer runs (ssi_controller takes it at construction).
  ssi_axi_dma(ssi_axi_dma&& other) noexcept
      : tx_(std::move(other.tx_)), rx_(std::move(other.rx_)), cfg_(other.cfg_),
        ready_(std::exchange(other.ready_, false)) {}
  ssi_axi_dma& operator=(ssi_axi_dma&&) = delete;
  ssi_axi_dma(const ssi_axi_dma&) = delete;
  ssi_axi_dma& operator=(const ssi_axi_dma&) = delete;

  // False when built without two channels or with a config valid() refuses.
  [[nodiscard]] bool ready() const noexcept { return ready_; }

  // Maps `buffer` and starts both chains (RX first). refused: not ready, the domain refused
  // the lease, a channel cannot take the chain (too few items), or words come back into a
  // lease that shares its first or last cache line under a domain that is not coherent
  // (machine::owns_dma_lines); broken: a channel is wedged.
  ssi_dma_start begin(vtr::lease& buffer, const spi::message& msg, std::uint8_t bits,
                      std::uint32_t fill, std::uint32_t burst) noexcept {
    if (!ready_ || msg.count == 0 || msg.count > spi::max_segments)
      return ssi_dma_start::refused;
    if (tx_.wedged() || rx_.wedged())
      return ssi_dma_start::broken;
    bool receives = false;
    for (std::size_t i = 0; i < msg.count; ++i)
      receives = receives || msg.segments[i].kind != spi::segment_kind::write;
    using domain_type = typename Dmac::domain_type;
    if (receives && !machine::owns_dma_lines<domain_type>(buffer, 0, buffer.size()))
      return ssi_dma_start::refused;
    auto& domain = tx_.controller().domain();
    std::memcpy(cfg_.scratch.data(), &fill, 4);
    scratch_ = vtr::lease::borrow(cfg_.scratch.first(8));
    scratch_.append(8);
    const auto scratch_at = domain.map(scratch_, machine::dma_direction::both);
    const auto a = scratch_at ? domain.map(buffer, machine::dma_direction::both) : scratch_at;
    if (!a) {
      if (scratch_at)
        domain.unmap(scratch_, machine::dma_direction::both);
      scratch_.reset();
      return ssi_dma_start::refused;
    }
    buffer_ = &buffer;
    const std::uint64_t fill_at = scratch_at->value, sink_at = scratch_at->value + 4;
    std::array<dma_block, spi::max_segments> txb{}, rxb{};
    std::uint64_t off = 0;
    for (std::size_t i = 0; i < msg.count; ++i) {
      const spi::segment& s = msg.segments[i];
      const bool out = s.kind != spi::segment_kind::read, in = s.kind != spi::segment_kind::write;
      txb[i] = {out ? a->value + off : fill_at, cfg_.dr.value, s.bytes, !out, true};
      rxb[i] = {cfg_.dr.value, in ? a->value + off : sink_at, s.bytes, true, !in};
      off += s.bytes;
    }
    total_ = static_cast<std::uint32_t>(off);
    const auto width = static_cast<std::uint8_t>(spi::word_bytes(bits));
    const auto b = static_cast<std::uint16_t>(burst);
    const std::uint8_t rx_prio = cfg_.priority < 7 ? cfg_.priority + 1 : 7;
    const auto r = rx_.begin({dma_flow::peripheral_to_mem, cfg_.rx_handshake, width, b, rx_prio,
                              std::span<const dma_block>(rxb.data(), msg.count)});
    if (!r) {
      unmap();
      return ssi_dma_start::refused;
    }
    const auto t = tx_.begin({dma_flow::mem_to_peripheral, cfg_.tx_handshake, width, b,
                              cfg_.priority, std::span<const dma_block>(txb.data(), msg.count)});
    if (!t) {
      (void)rx_.stop(*r);
      if (rx_.wedged()) {
        buffer_ = nullptr;
        return ssi_dma_start::broken;
      }
      unmap();
      return ssi_dma_start::refused;
    }
    rx_ticket_ = *r;
    tx_ticket_ = *t;
    received_ = 0;
    return ssi_dma_start::started;
  }

  // running until both chains are done (the RX one's end is every word back); failed when
  // either reports an error or a dropped link.
  ssi_dma_state poll() noexcept {
    const dma_status rx = rx_.check(rx_ticket_);
    const dma_status tx = tx_.check(tx_ticket_);
    received_ = rx.state == dma_state::done ? total_ : rx.transferred;
    if (rx.state == dma_state::failed || tx.state == dma_state::failed ||
        rx.state == dma_state::stale || tx.state == dma_state::stale)
      return ssi_dma_state::failed;
    if (rx.state == dma_state::done && tx.state == dma_state::done)
      return ssi_dma_state::done;
    return ssi_dma_state::running;
  }

  // Stops both chains (TX first, so nothing more goes out) and, unless a channel is wedged,
  // unmaps the lease. False when wedged: the lease stays mapped and must not be reused.
  bool finish() noexcept {
    if (buffer_ == nullptr)
      return true;
    (void)tx_.stop(tx_ticket_);
    const dma_status rx = rx_.stop(rx_ticket_);
    if (rx.state == dma_state::stopped || rx.state == dma_state::failed)
      received_ = rx.transferred;
    if (tx_.wedged() || rx_.wedged()) {
      buffer_ = nullptr;
      return false;
    }
    unmap();
    return true;
  }
  [[nodiscard]] std::uint32_t received() const noexcept { return received_; }
  [[nodiscard]] channel_type& tx() noexcept { return tx_; }
  [[nodiscard]] channel_type& rx() noexcept { return rx_; }

private:
  // The lease and the scratch unmapped, after the engine is done with them.
  void unmap() noexcept {
    auto& domain = tx_.controller().domain();
    if (buffer_ != nullptr)
      domain.unmap(*buffer_, machine::dma_direction::both);
    domain.unmap(scratch_, machine::dma_direction::both);
    scratch_.reset();
    buffer_ = nullptr;
  }

  channel_type tx_, rx_;
  ssi_dma_config cfg_{};
  bool ready_ = false;
  // The running transfer: its lease and the scratch (both mapped), the tickets, its bytes,
  // and what RX has moved.
  vtr::lease* buffer_ = nullptr;
  vtr::lease scratch_;
  dma_ticket tx_ticket_{}, rx_ticket_{};
  std::uint32_t total_ = 0, received_ = 0;
};

} // namespace vtr::designware
