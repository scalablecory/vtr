// One legacy channel of the BCM2835 DMA engine at register level (`brcm,bcm2835-dma`, 0x7e007000:
// channels 0 to 14 at 0x100 each; INT_STATUS 0xfe0, ENABLE 0xff0): the registers, the control
// block, and how a channel is claimed, started, stopped and, when it cannot be stopped, left alone.
// dma.hpp's dma_channel (leases as awaiters) and pl011_dma.hpp's pl011_dma are built on it. Written
// from the BCM2835 ARM Peripherals manual, chapter 4:
//   CS          0x00  ACTIVE 0, END 1 (W1C), INT 2 (W1C), DREQ 3, PAUSED 4, ERROR 8,
//                     PRIORITY 19:16, PANIC_PRIORITY 23:20, WAITING_FOR_OUTSTANDING_WRITES 6,
//                     WAIT_FOR_OUTSTANDING_WRITES 28, ABORT 30, RESET 31
//   CONBLK_AD   0x04  the control block's bus address (32-byte aligned)
//   TI .. NEXTCONBK   0x08..0x1c: the control block as loaded; TXFR_LEN counts down
//   DEBUG       0x20  READ_LAST_NOT_SET 0, FIFO_ERROR 1, READ_ERROR 2 (W1C), LITE 28
// A control block (dma_cb) is 8 words: TI, SOURCE_AD, DEST_AD, TXFR_LEN, STRIDE,
// NEXTCONBK and two reserved; TI's bits: INTEN 0, TDMODE 1, WAIT_RESP 3, DEST_INC 4,
// DEST_WIDTH 5, DEST_DREQ 6, DEST_IGNORE 7, SRC_INC 8, SRC_WIDTH 9, SRC_DREQ 10,
// SRC_IGNORE 11, BURST_LENGTH 15:12, PERMAP 20:16, WAITS 25:21, NO_WIDE_BURSTS 26.
//
// Stopping (stop()): ACTIVE is cleared, which pauses the channel: it launches nothing more
// and fetches no control block until ACTIVE is set again. Writes it launched before may
// still be on their way to memory, so CS.WAITING_FOR_OUTSTANDING_WRITES is read until it
// clears (at most dma_max_polls times), and only then is the channel reset. When it never
// clears, stop() returns false: the channel is wedged. It stays paused and is not reset,
// since a reset would lose the flag that tells when the writes have landed; the memory the
// transfer was writing must be kept until drained() returns true (which then resets it).
//
// Context: one core, not interrupt-safe.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/barrier/dma.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace dma_regs {
inline constexpr std::uint32_t cs = 0x00, conblk_ad = 0x04, ti = 0x08, source_ad = 0x0c,
                               dest_ad = 0x10, txfr_len = 0x14, stride = 0x18, nextconbk = 0x1c,
                               debug = 0x20;
inline constexpr std::uint32_t int_status = 0xfe0, enable = 0xff0, channel_stride = 0x100;
inline constexpr std::uint32_t cs_active = 1u, cs_end = 1u << 1, cs_int = 1u << 2,
                               cs_dreq = 1u << 3, cs_paused = 1u << 4, cs_waiting_writes = 1u << 6,
                               cs_error = 1u << 8, cs_wait_writes = 1u << 28, cs_abort = 1u << 30,
                               cs_reset = 1u << 31;
inline constexpr unsigned cs_priority_shift = 16, cs_panic_shift = 20;
inline constexpr std::uint32_t ti_inten = 1u, ti_tdmode = 1u << 1, ti_wait_resp = 1u << 3,
                               ti_dest_inc = 1u << 4, ti_dest_width = 1u << 5,
                               ti_dest_dreq = 1u << 6, ti_dest_ignore = 1u << 7,
                               ti_src_inc = 1u << 8, ti_src_width = 1u << 9, ti_src_dreq = 1u << 10,
                               ti_src_ignore = 1u << 11;
inline constexpr unsigned ti_permap_shift = 16;
inline constexpr std::uint32_t debug_read_last_not_set = 1u, debug_fifo_error = 1u << 1,
                               debug_read_error = 1u << 2, debug_lite = 1u << 28;
inline constexpr std::uint32_t debug_errors =
    debug_read_last_not_set | debug_fifo_error | debug_read_error;
} // namespace dma_regs

inline constexpr unsigned dma_legacy_channels = 15;  // 0..14 in the block; 15 lives elsewhere
inline constexpr std::uint32_t dma_lite_max = 65532; // TXFR_LEN's 16 bits, whole words
inline constexpr std::uint32_t dma_full_max = 0x3ffffffc;
// The CPU's cache line: under a domain that is not coherent, one the engine writes has one
// owner, since a line somebody else has written goes back to memory over the engine's bytes.
inline constexpr std::size_t dma_line_bytes = 64;
// How many reads of CS a stop waits for outstanding writes to drain.
inline constexpr unsigned dma_max_polls = 10000;

// A control block as the engine reads it from memory (little-endian words).
struct alignas(32) dma_cb {
  std::uint32_t ti = 0, source_ad = 0, dest_ad = 0, txfr_len = 0, stride = 0, nextconbk = 0;
  std::uint32_t reserved[2]{};
};
static_assert(sizeof(dma_cb) == 32);

// One channel's registers (see the header comment). `bus` is the DMA block, its first
// 0x1000 bytes. Nothing is touched until claim().
template <regs::bus B>
class dma_engine {
public:
  dma_engine(B bus, unsigned channel) noexcept
      : bus_(bus), channel_(channel), base_(channel * dma_regs::channel_stride) {}

  // Takes the channel over: enabled in ENABLE, stopped, reset, old errors cleared, and
  // whether it is a lite one read. False when an earlier transfer's writes have not drained (a driver destroyed
  // while wedged leaves the channel so): it is left paused, and may be claimed later.
  [[nodiscard]] bool claim() noexcept {
    const std::uint32_t on = bus_.template read<std::uint32_t>(dma_regs::enable);
    bus_.template write<std::uint32_t>(dma_regs::enable, on | (1u << channel_));
    if (!stop())
      return false;
    lite_ = (rd(dma_regs::debug) & dma_regs::debug_lite) != 0;
    // Errors of an earlier owner stay in DEBUG until written (the manual, 4.4; it does not
    // say that a reset clears them), and CS.ERROR would fail the first transfer.
    clear_errors();
    return true;
  }

  // Runs the chain at bus address `block`. The blocks and the buffers must have been
  // written (and cleaned) before: the store barrier here orders them before the start.
  // `priorities` is CS's two priority fields in place.
  void start(std::uint32_t block, std::uint32_t priorities) noexcept {
    acknowledge();
    wr(dma_regs::conblk_ad, block);
    barrier::dma_wmb(); // the control blocks before the start (decision 0095)
    wr(dma_regs::cs, dma_regs::cs_active | dma_regs::cs_wait_writes | priorities);
  }

  // Clears END and INT of a channel at rest (on a running one this write would pause it).
  void acknowledge() noexcept { wr(dma_regs::cs, dma_regs::cs_end | dma_regs::cs_int); }
  void clear_errors() noexcept {
    wr(dma_regs::debug, rd(dma_regs::debug) & dma_regs::debug_errors);
  }
  // Pauses the channel (CONBLK_AD and TXFR_LEN then hold still) with its line released.
  // WAIT_FOR_OUTSTANDING_WRITES stays set: it is what keeps the engine's tally of them.
  void pause() noexcept {
    wr(dma_regs::cs, dma_regs::cs_end | dma_regs::cs_int | dma_regs::cs_wait_writes);
  }
  // Pauses, waits (bounded) for the writes in flight and resets. False: wedged (above).
  [[nodiscard]] bool stop() noexcept {
    pause();
    for (unsigned k = 0; k < dma_max_polls; ++k)
      if (drained())
        return true;
    return false;
  }
  // On a paused channel: whether its writes have landed. If so it was reset.
  [[nodiscard]] bool drained() noexcept {
    if ((rd(dma_regs::cs) & dma_regs::cs_waiting_writes) != 0)
      return false;
    wr(dma_regs::cs, dma_regs::cs_reset);
    return true;
  }

  [[nodiscard]] bool lite() const noexcept { return lite_; }
  [[nodiscard]] std::uint32_t rd(std::uint32_t off) noexcept {
    return bus_.template read<std::uint32_t>(base_ + off);
  }
  void wr(std::uint32_t off, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(base_ + off, value);
  }

private:
  B bus_;
  unsigned channel_;
  std::uint32_t base_; // the channel's registers from the block's start
  bool lite_ = false;  // DEBUG.LITE, read by claim()
};

} // namespace vtr::bcm2835
