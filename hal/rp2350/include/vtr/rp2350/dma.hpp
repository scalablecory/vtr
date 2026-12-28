// The DMA controller (datasheet 12.6): 16 channels, each paced by a data request (DREQ,
// 12.6.4) and able to trigger another on completion (CHAIN_TO, 12.6.3.2). What the HAT's
// composition needs: SPI frames to and from the TDCs (spi.hpp's exchange, two channels
// paced by the SSP's TX and RX requests) and the PIO edge captures streamed from an RX
// FIFO into a ring in memory (`fifo_ring`).
//
// Channels are polled: `state` reads the channel's CTRL and the raw interrupt INTR
// (12.6.5: set on completion and on a bus error, whatever the enables). `enable_interrupt`
// lets it end the processor's sleep too. INTE1 to INTE3, the pacing timers, the CRC sniffer
// and the security configuration are left at their reset values.
//
// Bounds: `abort` (12.6.8.3, with RP2350-E5's workaround: EN cleared and CHAIN_TO
// disabled first, so the channel cannot re-trigger or chain as the abort ends) and
// `clear_error` (12.6.7.2: BUSY low first) poll at most max_polls times.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

namespace dma_regs { // 12.6.10
inline constexpr unsigned channels = 16;
inline constexpr std::uint32_t ch_stride = 0x40;
// Alias 0 (Table 1253): CTRL_TRIG is the trigger. AL1_CTRL is CTRL without a trigger.
inline constexpr std::uint32_t read_addr = 0x00, write_addr = 0x04, trans_count = 0x08,
                               ctrl_trig = 0x0c, al1_ctrl = 0x10;
// Alias 3: the count and the read address side by side, and the address is the trigger. So a
// channel that copies two words there starts this one on other memory. An address of 0 starts
// nothing (12.6.3.1, a null trigger).
inline constexpr std::uint32_t al3_trans_count = 0x38, al3_read_addr_trig = 0x3c;
inline constexpr std::uint32_t intr = 0x400, inte0 = 0x404, ints0 = 0x40c,
                               multi_chan_trigger = 0x450, chan_abort = 0x464;
// INTE0's line of the processor's interrupt controller (DMA_IRQ_0, datasheet 3.2).
inline constexpr unsigned interrupt_line = 10;
// CH0_CTRL_TRIG (Table 1259).
inline constexpr std::uint32_t ctrl_en = 1u << 0, ctrl_high_priority = 1u << 1,
                               ctrl_data_size_shift = 2, ctrl_incr_read = 1u << 4,
                               ctrl_incr_write = 1u << 6, ctrl_ring_size_shift = 8,
                               ctrl_ring_sel = 1u << 12, ctrl_chain_to_shift = 13,
                               ctrl_treq_sel_shift = 17, ctrl_irq_quiet = 1u << 23,
                               ctrl_busy = 1u << 26, ctrl_write_error = 1u << 29,
                               ctrl_read_error = 1u << 30, ctrl_ahb_error = 1u << 31;
// CH0_TRANS_COUNT (Table 1258): MODE 31:28 (0 normal, 1 trigger self, 0xf endless), COUNT 27:0.
inline constexpr std::uint32_t count_max = 0x0fffffff, mode_trigger_self = 1u << 28;
constexpr std::uint32_t ch(unsigned c, std::uint32_t reg) noexcept { return c * ch_stride + reg; }
} // namespace dma_regs

// DREQ numbers (Table 1254) and the unpaced request (TREQ_SEL 63).
namespace dreq {
constexpr std::uint8_t pio0_tx(unsigned sm) noexcept { return static_cast<std::uint8_t>(sm & 3); }
// Of the PIO block `block`, 0 to 2.
constexpr std::uint8_t pio_tx(unsigned block, unsigned sm) noexcept {
  return static_cast<std::uint8_t>(8 * block + (sm & 3));
}
constexpr std::uint8_t pio0_rx(unsigned sm) noexcept {
  return static_cast<std::uint8_t>(4 + (sm & 3));
}
constexpr std::uint8_t pio1_rx(unsigned sm) noexcept {
  return static_cast<std::uint8_t>(12 + (sm & 3));
}
inline constexpr std::uint8_t spi0_tx = 24, spi0_rx = 25, spi1_tx = 26, spi1_rx = 27, uart0_tx = 28,
                              uart0_rx = 29, uart1_tx = 30, uart1_rx = 31, permanent = 63;
} // namespace dreq

enum class dma_size : std::uint8_t { byte = 0, half = 1, word = 2 };

struct dma_config {
  std::uint32_t read = 0, write = 0; // bus addresses, aligned to the size
  std::uint32_t count = 0;           // transfers, 1 to dma_regs::count_max
  dma_size size = dma_size::byte;
  bool incr_read = true, incr_write = true;
  std::uint8_t treq = dreq::permanent;
  int chain_to = -1;          // the channel triggered on completion; -1 none
  std::uint8_t ring_bits = 0; // the write (or read) address wraps in 2^ring_bits bytes
  bool ring_on_write = true;
  bool trigger_self = false; // MODE 1: restart on completion (a ring that runs for ever)
  bool high_priority = false;
};

enum class dma_error : std::uint8_t {
  bad_config,  // a channel, count, alignment or chain the hardware cannot do; nothing written
  busy,        // the channel is running, or halted on an error not yet cleared
  read_error,  // a bus error on a read (12.6.7)
  write_error, // a bus error on a write
  stuck,       // an abort or an error clear that did not finish within max_polls
  overrun,     // fifo_ring: the producer lapped the consumer
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(dma_error why) noexcept {
  switch (why) {
  case dma_error::bad_config:
    return "the copy engine cannot make such a copy";
  case dma_error::busy:
    return "the copy engine is busy, or an earlier failure is not cleared";
  case dma_error::read_error:
    return "the copy engine could not read from its source: is the address right?";
  case dma_error::write_error:
    return "the copy engine could not write to its target: is the address right?";
  case dma_error::stuck:
    return "the copy engine did not stop in time";
  case dma_error::overrun:
    return "data was lost: the program did not take it in time";
  }
  return "unknown error";
}

enum class dma_state : std::uint8_t { idle, running, done, error };

template <regs::bus B>
class dma {
public:
  explicit dma(B bus) noexcept : r_(bus) {}

  // The checks start and arm make; nothing is written for a config they refuse.
  static constexpr bool valid(unsigned ch, const dma_config& c) noexcept {
    const std::uint32_t align = 1u << static_cast<unsigned>(c.size);
    if (ch >= dma_regs::channels || c.count == 0 || c.count > dma_regs::count_max)
      return false; // a zero count also breaks CHAIN_TO (RP2350-E8)
    if (static_cast<unsigned>(c.size) > 2 || c.treq > 63 || (c.read % align) || (c.write % align))
      return false;
    if (c.chain_to >= static_cast<int>(dma_regs::channels) || c.chain_to == static_cast<int>(ch))
      return false;
    if (c.ring_bits > 15 || (c.ring_bits != 0 && c.ring_bits < static_cast<unsigned>(c.size)))
      return false;
    const std::uint32_t ring_addr = c.ring_on_write ? c.write : c.read;
    return c.ring_bits == 0 || (ring_addr & ((1u << c.ring_bits) - 1)) == 0;
  }

  // Programs the channel and starts it (the CTRL_TRIG write). Its INTR bit is cleared
  // first, so `state` reports this run's completion.
  std::expected<void, dma_error> start(unsigned ch, const dma_config& c) noexcept {
    auto ok = program(ch, c);
    if (!ok)
      return ok;
    r_.bus().template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::ctrl_trig), ctrl_word(ch, c));
    return {};
  }
  // Programs the channel without starting it (CTRL through AL1_CTRL): a channel another
  // one chains to, or one `trigger` starts with others.
  std::expected<void, dma_error> arm(unsigned ch, const dma_config& c) noexcept {
    auto ok = program(ch, c);
    if (!ok)
      return ok;
    r_.bus().template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl), ctrl_word(ch, c));
    return {};
  }
  // Starts the armed channels in `mask` at once (MULTI_CHAN_TRIGGER).
  void trigger(std::uint16_t mask) noexcept {
    r_.bus().template write<std::uint32_t>(dma_regs::multi_chan_trigger, mask);
  }

  [[nodiscard]] dma_state state(unsigned ch) noexcept {
    if (ch >= dma_regs::channels)
      return dma_state::idle;
    const std::uint32_t ctrl =
        r_.bus().template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl));
    if (ctrl & (dma_regs::ctrl_read_error | dma_regs::ctrl_write_error))
      return dma_state::error;
    if (ctrl & dma_regs::ctrl_busy)
      return dma_state::running;
    return (r_.bus().template read<std::uint32_t>(dma_regs::intr) >> ch) & 1u ? dma_state::done
                                                                              : dma_state::idle;
  }
  // The error a halted channel reports (read before write when both are set).
  [[nodiscard]] dma_error error(unsigned ch) noexcept {
    const std::uint32_t ctrl =
        r_.bus().template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl));
    return (ctrl & dma_regs::ctrl_read_error) ? dma_error::read_error : dma_error::write_error;
  }
  // Transfers left in the current sequence.
  [[nodiscard]] std::uint32_t remaining(unsigned ch) noexcept {
    return r_.bus().template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::trans_count)) &
           dma_regs::count_max;
  }

  // Where the channel reads next, as a bus address. It does not go back at the end.
  [[nodiscard]] std::uint32_t read_address(unsigned ch) noexcept {
    return r_.bus().template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::read_addr));
  }
  // Whether the channel's INTR bit raises the processor's line DMA_IRQ_0.
  void enable_interrupt(unsigned ch, bool on) noexcept {
    r_.bus().template write<std::uint32_t>(dma_regs::inte0 + (on ? alias_set : alias_clr),
                                           1u << ch);
  }
  // No trigger and no chain starts the channel from here on. A sequence that runs is let to its
  // end first, so this is for a channel whose sequence is short. False (it still runs) when that
  // does not come.
  bool disarm(unsigned ch) noexcept {
    auto& b = r_.bus();
    const std::uint32_t at = dma_regs::ch(ch, dma_regs::al1_ctrl);
    for (unsigned i = 0; i < max_polls; ++i) {
      // A one in an error's place would clear it.
      const std::uint32_t ctrl = b.template read<std::uint32_t>(at) &
                                 ~(dma_regs::ctrl_read_error | dma_regs::ctrl_write_error);
      b.template write<std::uint32_t>(at, ctrl & ~dma_regs::ctrl_en);
      if (!(b.template read<std::uint32_t>(at) & dma_regs::ctrl_busy))
        return true;
      // It stands still in the middle of its sequence. Let it go on.
      b.template write<std::uint32_t>(at, ctrl | dma_regs::ctrl_en);
    }
    return false;
  }

  // Stops the channels in `mask` whatever their state (12.6.8.3 and RP2350-E5): EN
  // cleared and CHAIN_TO pointed at itself, CHAN_ABORT written and polled clear, BUSY
  // polled low, the INTR bits cleared. False (stuck) if any did not come to rest.
  bool abort(std::uint16_t mask) noexcept {
    auto& b = r_.bus();
    for (unsigned c = 0; c < dma_regs::channels; ++c) {
      if (!((mask >> c) & 1u))
        continue;
      const std::uint32_t ctrl =
          b.template read<std::uint32_t>(dma_regs::ch(c, dma_regs::al1_ctrl));
      const std::uint32_t keep =
          ctrl & ~(dma_regs::ctrl_en | (0xfu << dma_regs::ctrl_chain_to_shift) |
                   dma_regs::ctrl_read_error | dma_regs::ctrl_write_error);
      b.template write<std::uint32_t>(dma_regs::ch(c, dma_regs::al1_ctrl),
                                      keep | (c << dma_regs::ctrl_chain_to_shift));
    }
    b.template write<std::uint32_t>(dma_regs::chan_abort, mask);
    bool done = false;
    for (unsigned i = 0; i < max_polls && !done; ++i)
      done = (b.template read<std::uint32_t>(dma_regs::chan_abort) & mask) == 0;
    for (unsigned c = 0; c < dma_regs::channels && done; ++c)
      if ((mask >> c) & 1u)
        done = wait_idle(c);
    // At rest: a bus error the channel halted on is cleared too (12.6.7.2), so it can be
    // started again.
    for (unsigned c = 0; c < dma_regs::channels && done; ++c)
      if ((mask >> c) & 1u) {
        const std::uint32_t ctrl =
            b.template read<std::uint32_t>(dma_regs::ch(c, dma_regs::al1_ctrl));
        if (ctrl & (dma_regs::ctrl_read_error | dma_regs::ctrl_write_error))
          b.template write<std::uint32_t>(dma_regs::ch(c, dma_regs::al1_ctrl),
                                          ctrl & ~dma_regs::ctrl_en);
      }
    b.template write<std::uint32_t>(dma_regs::intr, mask);
    return done;
  }
  // A channel halted by a bus error made ready again (12.6.7.2): BUSY polled low, then
  // READ_ERROR and WRITE_ERROR written with ones, EN left clear.
  bool clear_error(unsigned ch) noexcept {
    if (ch >= dma_regs::channels || !wait_idle(ch))
      return false;
    auto& b = r_.bus();
    const std::uint32_t ctrl = b.template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl));
    b.template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl),
                                    (ctrl & ~dma_regs::ctrl_en) | dma_regs::ctrl_read_error |
                                        dma_regs::ctrl_write_error);
    b.template write<std::uint32_t>(dma_regs::intr, 1u << ch);
    return true;
  }
  // Acknowledges a finished channel's completion (its INTR bit).
  void acknowledge(unsigned ch) noexcept {
    if (ch < dma_regs::channels)
      r_.bus().template write<std::uint32_t>(dma_regs::intr, 1u << ch);
  }

private:
  std::expected<void, dma_error> program(unsigned ch, const dma_config& c) noexcept {
    if (!valid(ch, c))
      return std::unexpected(dma_error::bad_config);
    auto& b = r_.bus();
    const std::uint32_t ctrl = b.template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl));
    if (ctrl & (dma_regs::ctrl_busy | dma_regs::ctrl_read_error | dma_regs::ctrl_write_error))
      return std::unexpected(dma_error::busy);
    b.template write<std::uint32_t>(dma_regs::intr, 1u << ch);
    b.template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::read_addr), c.read);
    b.template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::write_addr), c.write);
    b.template write<std::uint32_t>(dma_regs::ch(ch, dma_regs::trans_count),
                                    c.count | (c.trigger_self ? dma_regs::mode_trigger_self : 0));
    return {};
  }
  static constexpr std::uint32_t ctrl_word(unsigned ch, const dma_config& c) noexcept {
    using namespace dma_regs;
    const unsigned chain = c.chain_to < 0 ? ch : static_cast<unsigned>(c.chain_to);
    return ctrl_en | (c.high_priority ? ctrl_high_priority : 0) |
           static_cast<std::uint32_t>(c.size) << ctrl_data_size_shift |
           (c.incr_read ? ctrl_incr_read : 0) | (c.incr_write ? ctrl_incr_write : 0) |
           std::uint32_t{c.ring_bits} << ctrl_ring_size_shift |
           (c.ring_on_write ? ctrl_ring_sel : 0) | chain << ctrl_chain_to_shift |
           std::uint32_t{c.treq} << ctrl_treq_sel_shift;
  }
  bool wait_idle(unsigned ch) noexcept {
    for (unsigned i = 0; i < max_polls; ++i)
      if (!(r_.bus().template read<std::uint32_t>(dma_regs::ch(ch, dma_regs::al1_ctrl)) &
            dma_regs::ctrl_busy))
        return true;
    return false;
  }

  regs::block<B> r_;
};

// A peripheral FIFO streamed into a ring of 2^log2_entries words for ever (the PIO edge
// captures): one channel paced by the FIFO's DREQ, the write address wrapping in the ring
// (RING_SEL write), MODE trigger-self so it restarts on each count's end. The count is
// the largest multiple of the ring's size that fits, so the words written since start,
// counted modulo it, give the ring position. The consumer takes words in order and is
// told when the producer has lapped it (the oldest words overwritten).
class fifo_ring {
public:
  // `ring` is the ring's bus address, aligned to its size; `fifo` the FIFO register.
  // `sequence` is the count per sequence (0: period(log2_entries)); another must be a
  // multiple of the ring's size, at least twice it (or a lap could not be seen).
  template <regs::bus B>
  std::expected<void, dma_error> start(dma<B>& d, unsigned ch, std::uint32_t fifo,
                                       std::uint8_t treq, std::uint32_t ring, unsigned log2_entries,
                                       std::uint32_t sequence = 0) noexcept {
    if (log2_entries < 1 || log2_entries > 13)
      return std::unexpected(dma_error::bad_config);
    const std::uint32_t n = 1u << log2_entries;
    if (sequence == 0)
      sequence = period(log2_entries);
    if (sequence % n || sequence < 2 * n || sequence > dma_regs::count_max)
      return std::unexpected(dma_error::bad_config);
    dma_config c;
    c.read = fifo;
    c.write = ring;
    c.size = dma_size::word;
    c.incr_read = false;
    c.treq = treq;
    c.ring_bits = static_cast<std::uint8_t>(log2_entries + 2);
    c.ring_on_write = true;
    c.trigger_self = true;
    c.count = sequence;
    auto ok = d.start(ch, c);
    if (!ok)
      return ok;
    entries_ = n;
    ch_ = ch;
    period_ = c.count;
    consumed_ = 0;
    return {};
  }
  // Words waiting: `first` is the index of the oldest in the ring, `count` how many (they
  // may wrap past the ring's end). overrun if the producer lapped the consumer; the
  // caller then calls `resync`.
  struct view {
    std::uint32_t first, count;
  };
  template <regs::bus B>
  std::expected<view, dma_error> pending(dma<B>& d) noexcept {
    if (d.state(ch_) == dma_state::error)
      return std::unexpected(d.error(ch_));
    const std::uint32_t produced = (period_ - d.remaining(ch_)) % period_;
    const std::uint32_t avail = (produced + period_ - consumed_) % period_;
    if (avail > entries_)
      return std::unexpected(dma_error::overrun);
    return view{consumed_ % entries_, avail};
  }
  void consume(std::uint32_t n) noexcept { consumed_ = (consumed_ + n) % period_; }
  // After an overrun: skip to what the ring holds now (the newest `entries` words lost
  // their order with the oldest, so everything up to now is dropped).
  template <regs::bus B>
  void resync(dma<B>& d) noexcept {
    consumed_ = (period_ - d.remaining(ch_)) % period_;
  }
  [[nodiscard]] std::uint32_t entries() const noexcept { return entries_; }
  // The count per sequence: the largest multiple of the ring's size that TRANS_COUNT holds.
  static constexpr std::uint32_t period(unsigned log2_entries) noexcept {
    return (dma_regs::count_max + 1) - (1u << log2_entries);
  }

private:
  unsigned ch_ = 0;
  std::uint32_t entries_ = 0, period_ = 1, consumed_ = 0;
};

} // namespace vtr::rp2350
