// A register model of the BCM2835 PCM block, written from the BCM2835 ARM Peripherals
// manual, chapter 8, that steps one bit clock at a time in virtual time.
//
// Modelled: CS_A (EN, RXON, TXON, the clears, TXSYNC, RXSYNC, the errors, TXD, RXD, TXE,
// SYNC), the FIFOs (`depth` words, an inference), MODE_A's frame length and packing, the
// channels' positions and widths. At a frame's start the block takes TXON and RXON; at a
// channel's position it takes that channel's word from the FIFO, or zeros and TXERR when it is
// empty; a width later the channel has been played, and what the far end sent is in the
// receive FIFO, or dropped with RXERR when it is full. The far end is an i2s::sim::sink and
// ::source. SYNC's echo and the clears take two bit clocks.
// How it reads what the manual leaves open: writing an error's bit clears it while the block
// runs; TXSYNC is set when the next word written would be a first channel's, RXSYNC when the
// next word read would be, taking into account how far the running frame is (8.3).
// The bit clock is the clock manager model's PCM generator, or in the target role `far_hz`
// (0: none comes).
// Not modelled: the DMA requests, interrupts and thresholds (TXW and RXR read 0), PDM and gray
// input, the frame sync's level and the bit clock's polarity.
// Violations: a configuration register, or a bit of CS_A that may not be, written while the
// block runs; a FIFO written when full or while it is being cleared, or read when empty.
// Time within poll(): each register access takes `access_clocks` bit clocks (0: none), and
// the one that `pause_in` counts down to takes `pause_clocks` more, once.
// Not for images.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <utility>
#include <vtr/bcm2835/pcm_format.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp> // vclock
#include <vtr/bcm2835/testing/clock_models.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::testing {

// The PCM block between the clock manager's model, a far end that listens and one that
// speaks: `window.bus()` is the driver's bus.
struct pcm_model {
  using space = regs::sim_space<10>;
  static constexpr std::uint32_t live_bits = pcm_regs::cs_en | pcm_regs::cs_rxon |
                                             pcm_regs::cs_txon | pcm_regs::cs_txerr |
                                             pcm_regs::cs_rxerr;

  // All three must outlive the model.
  pcm_model(cprman_model& clocks, i2s::sim::sink& to, i2s::sim::source& from)
      : clk(&clocks), sink(&to), source(&from) {
    for (std::uint32_t off = 0; off <= pcm_regs::gray; off += 4)
      window.add(off, 4, regs::access::rw, 0, &on_read, &on_write, this);
  }

  // The bit clock's rate now: 0 when there is none.
  [[nodiscard]] std::uint64_t bit_hz() noexcept {
    if (stalled || (cs & pcm_regs::cs_en) == 0)
      return 0;
    if ((mode & pcm_regs::mode_clkm) != 0)
      return far_hz;
    const auto& gen = clk->gen(clocks::pcm.ctl);
    if (!gen.busy || gen.div == 0)
      return 0;
    const std::uint64_t from = (gen.ctl & cprman_regs::src_mask) == 1 ? 19'200'000 : 500'000'006;
    return from * 4096 / gen.div;
  }
  // Nothing of the model's own needs the clock to stop anywhere: time moves to the driver's
  // next poll, as it would on the board.
  [[nodiscard]] time::instant next_due() const noexcept { return time::instant::max(); }
  void advance_to(time::instant until) noexcept {
    const std::uint64_t hz = bit_hz();
    if (hz != running_hz) { // the clock changed: count its ticks from here
      running_hz = hz;
      origin = clock.t;
      ticks = 0;
    }
    if (hz != 0) {
      const auto ns = static_cast<std::uint64_t>((until - origin).ns);
      const std::uint64_t due =
          ns / 1'000'000'000u * hz + ns % 1'000'000'000u * hz / 1'000'000'000u;
      for (; ticks < due; ++ticks)
        tick();
    }
    if (until > clock.t)
      clock.t = until;
  }
  [[nodiscard]] bool running() const noexcept {
    return (cs & (pcm_regs::cs_txon | pcm_regs::cs_rxon)) != 0;
  }

  space window; // the registers
  vclock clock;
  cprman_model* clk;
  i2s::sim::sink* sink;
  i2s::sim::source* source;
  std::uint32_t cs = 0, mode = 0, rxc = 0, txc = 0;
  std::deque<std::uint32_t> tx, rx; // the FIFOs
  std::size_t depth = 64;
  std::uint64_t far_hz = 0;
  std::uint32_t access_clocks = 0, pause_in = 0, pause_clocks = 0;
  bool stalled = false; // no bit clock comes, from either side
  unsigned violations = 0;
  std::uint64_t tx_errors = 0, rx_errors = 0, cs_reads = 0;

private:
  // A channel within a frame: its samples, and the bit clocks until it has gone by.
  struct lane {
    std::int32_t sent = 0;
    std::uint32_t got = 0;
    std::uint32_t left = 0;
    bool plays = false, silent = false, listens = false;
  };

  static pcm_model& self(void* p) { return *static_cast<pcm_model*>(p); }
  [[nodiscard]] static std::uint32_t position(std::uint32_t half) { return half >> 4 & 0x3ffu; }
  [[nodiscard]] static std::uint32_t width(std::uint32_t half) {
    return (half >> 15 & 1u) * 16 + (half & 0xfu) + 8;
  }
  [[nodiscard]] std::uint32_t half(std::uint32_t n) const {
    return (n == 0 ? txc >> 16 : txc) & 0xffffu;
  }
  [[nodiscard]] bool enabled(std::uint32_t n) const { return (half(n) & 1u << 14) != 0; }
  [[nodiscard]] bool packed() const { return (mode & pcm_regs::mode_ftxp) != 0; }
  [[nodiscard]] std::uint32_t channels() const { return enabled(1) ? 2 : 1; }

  void tick() noexcept {
    if (sync_left != 0 && --sync_left == 0)
      echo = cs & pcm_regs::cs_sync;
    if (clear_left != 0 && --clear_left == 0) {
      if ((clearing & pcm_regs::cs_txclr) != 0)
        tx.clear();
      if ((clearing & pcm_regs::cs_rxclr) != 0)
        rx.clear();
      clearing = 0;
    }
    if (at == 0) { // a frame starts
      sending = (cs & pcm_regs::cs_txon) != 0;
      receiving = (cs & pcm_regs::cs_rxon) != 0;
      if (!sending && !receiving && lanes[0].left == 0 && lanes[1].left == 0)
        return;
    }
    for (std::uint32_t n = 0; n < channels(); ++n)
      if (at == position(half(n)))
        begin_lane(n);
    for (std::uint32_t n = 0; n < channels(); ++n)
      if (lanes[n].left != 0 && --lanes[n].left == 0)
        end_lane(n);
    at = at == (mode >> pcm_regs::mode_flen_shift & 0x3ffu) ? 0 : at + 1;
  }
  void begin_lane(std::uint32_t n) noexcept {
    lane& each = lanes[n];
    each.left = width(half(n));
    each.plays = sending;
    each.listens = receiving;
    if (sending) {
      if (n == 1 && packed()) {
        each.silent = lanes[0].silent;
        each.sent = extend(word >> 16, 16);
      } else {
        each.silent = tx.empty();
        word = 0;
        if (tx.empty()) {
          cs |= pcm_regs::cs_txerr;
          ++tx_errors;
        } else {
          word = tx.front();
          tx.pop_front();
        }
        each.sent = extend(word, packed() ? 16 : width(half(n)));
      }
      tx_second = n == 0 && channels() == 2 && !packed();
    }
    if (receiving && n == 0) {
      std::array<std::int32_t, 2> samples{};
      source->frame({samples.data(), channels()});
      lanes[0].got = static_cast<std::uint32_t>(samples[0]);
      lanes[1].got = static_cast<std::uint32_t>(samples[1]);
    }
  }
  void end_lane(std::uint32_t n) noexcept {
    const bool last = n + 1 == channels();
    const std::uint32_t bits = width(half(n));
    if (lanes[n].plays && last) {
      if (lanes[0].silent && lanes[n].silent) {
        sink->silence(1);
      } else {
        const std::array<std::int32_t, 2> samples{lanes[0].sent, lanes[1].sent};
        sink->frame({samples.data(), channels()});
      }
    }
    if (lanes[n].listens && (last || !packed())) {
      const std::uint32_t mask = bits == 32 ? ~0u : (1u << bits) - 1u;
      const std::uint32_t got =
          packed() ? (lanes[0].got & 0xffffu) | lanes[1].got << 16 : lanes[n].got & mask;
      if (rx.size() >= depth) {
        cs |= pcm_regs::cs_rxerr;
        ++rx_errors;
      } else {
        rx.push_back(got);
      }
      rx_second = !last;
    }
  }
  [[nodiscard]] static std::int32_t extend(std::uint32_t v, std::uint32_t bits) noexcept {
    const std::uint32_t sign = 1u << (bits - 1);
    v &= bits == 32 ? ~0u : (1u << bits) - 1u;
    return static_cast<std::int32_t>((v ^ sign) - sign);
  }

  [[nodiscard]] std::uint32_t status() const noexcept {
    using namespace pcm_regs;
    std::uint32_t v = (cs & ~cs_sync) | echo;
    const bool pairs = channels() == 2 && !packed();
    v |= tx.empty() ? cs_txe : 0u;
    v |= tx.size() < depth ? cs_txd : 0u;
    v |= rx.empty() ? 0u : cs_rxd;
    v |= !pairs || (tx.size() + (tx_second ? 1u : 0u)) % 2 == 0 ? cs_txsync : 0u;
    v |= !pairs || (rx.size() + (rx_second ? 1u : 0u)) % 2 == 0 ? cs_rxsync : 0u;
    return v;
  }
  void pass_access() noexcept {
    std::uint64_t taken = access_clocks;
    if (pause_in != 0 && --pause_in == 0)
      taken += pause_clocks;
    if (const std::uint64_t hz = bit_hz(); taken != 0 && hz != 0)
      advance_to(clock.t +
                 time::nanoseconds(static_cast<std::int64_t>(taken * 1'000'000'000ull / hz)));
  }
  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    pcm_model& pcm = self(p);
    pcm.pass_access();
    switch (sl.offset) {
    case pcm_regs::cs:
      ++pcm.cs_reads;
      return pcm.status();
    case pcm_regs::fifo: {
      if (pcm.rx.empty()) {
        ++pcm.violations;
        pcm.cs |= pcm_regs::cs_rxerr;
        return 0;
      }
      const std::uint32_t v = pcm.rx.front();
      pcm.rx.pop_front();
      return v;
    }
    case pcm_regs::mode:
      return pcm.mode;
    case pcm_regs::rxc:
      return pcm.rxc;
    case pcm_regs::txc:
      return pcm.txc;
    default:
      return 0;
    }
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    pcm_model& pcm = self(p);
    const auto v = static_cast<std::uint32_t>(v64);
    pcm.pass_access();
    if (sl.offset == pcm_regs::cs) {
      pcm.write_cs(v);
      return;
    }
    if (sl.offset == pcm_regs::fifo) {
      const bool full = pcm.tx.size() >= pcm.depth;
      if (full || (pcm.clearing & pcm_regs::cs_txclr) != 0)
        ++pcm.violations;
      if (full)
        pcm.cs |= pcm_regs::cs_txerr;
      else
        pcm.tx.push_back(v);
      return;
    }
    if (pcm.running())
      ++pcm.violations;
    if (sl.offset == pcm_regs::mode)
      pcm.mode = v;
    if (sl.offset == pcm_regs::rxc)
      pcm.rxc = v;
    if (sl.offset == pcm_regs::txc)
      pcm.txc = v;
  }
  void write_cs(std::uint32_t v) noexcept {
    using namespace pcm_regs;
    const std::uint32_t kept = cs_en | cs_rxon | cs_txon | cs_sync | cs_stby;
    // Stopping the whole block at once (0) is a write of the live bits that ends the rest.
    if (running() && v != 0 && ((v ^ cs) & kept & ~live_bits) != 0)
      ++violations;
    if (running() && (v & (cs_txclr | cs_rxclr)) != 0)
      ++violations;
    if (((v ^ cs) & cs_sync) != 0)
      sync_left = 2;
    if ((v & (cs_txclr | cs_rxclr)) != 0) {
      clearing = v & (cs_txclr | cs_rxclr);
      clear_left = 2;
    }
    const std::uint32_t errors = cs & (cs_txerr | cs_rxerr) & ~v;
    if ((v & cs_en) == 0) { // what was in the middle of a frame is not played
      lanes = {};
      at = 0;
      tx_second = rx_second = false;
    }
    cs = (v & kept) | errors;
  }

  std::uint32_t echo = 0, sync_left = 0, clear_left = 0, clearing = 0;
  std::uint32_t at = 0; // the bit clock within the frame
  bool sending = false, receiving = false;
  bool tx_second = false, rx_second = false; // the frame is between its channels
  std::uint32_t word = 0;                    // what channel 1 took, for channel 2 of a packed frame
  std::array<lane, 2> lanes{};
  time::instant origin{};
  std::uint64_t ticks = 0, running_hz = 0;
};

} // namespace vtr::bcm2835::testing
