// Synopsys DW_axi_dmac: the DMA controller RP1 carries (RP1 Peripherals 2.2 lists it as
// `dma`, eight channels), driven over any `regs::bus` with 32-bit accesses. Every transfer is
// a chain of linked-list items (axi_lli) in memory the engine reaches; the channel fetches
// them, moves each block, writes the item back and stops after the one marked last.
//
// Registers. Synopsys's databook is not public. Every offset, field and sequence below is
// `unverified:` read from the behaviour of Linux's dw-axi-dmac driver (its dw-axi-dmac.h
// names them) with RP1's device tree (eight channels, so the eight-channel layout of
// DMAC_CHEN; 64 handshake targets, so the CFG2 layout of CH_CFG); README, "To verify on
// hardware". Also assumed: CHEN's abort bits sit in its high word (39:32, write enables
// 47:40); a finished item is written back with CTL's LLI_VALID clear; CH_STATUS 21:0 counts
// the items of the current block that have completed.
//
// What it gives:
//   axi_dmac<B, Domain, Channels>   the controller: start() (a bounded reset, the enable),
//                                   claim(n, items) hands channel n out once
//   axi_dmac::channel               begin(plan) programs a chain and enables the channel,
//                                   check(ticket) reads where it is, stop(ticket) ends it
//   axi_dma_queue (axi_dma_queue.hpp)  copies and peripheral transfers of leases as
//                                   awaiters, on one channel
// A plan (dma_plan) is the flow (memory to memory, memory to a peripheral, a peripheral to
// memory), the peripheral's hardware handshake (its DREQ), the item width and the burst a
// request moves, and its blocks: each a source, a destination and a length, either end fixed
// (a FIFO register, or one scratch word repeated). begin() splits a block past
// max_block_items into several items.
//
// The sequence. begin(): the items written (LLI_VALID set, the last one LLI_LAST), the item
// memory mapped through the domain for both directions (a non-coherent domain cleans it);
// CH_INTCLEAR, CH_INTSTATUS_ENA, CH_INTSIGNAL_ENA, CH_CFG (linked list at both ends, the
// handshake, the flow, the priority), CH_LLP; dma_wmb (decision 0095), then CHEN's enable
// with its write enable. check(): CH_INTSTATUS: DMA_TFR is done, an error bit (5 to 14, 16
// to 21) is fault, all ones (a dropped link) is fault; the channel's status cleared, its
// signals masked, the items unmapped (invalidated), dma_rmb, and what moved read from the
// written-back items and CH_STATUS. stop(): CHEN's enable cleared with its write enable, up
// to stop_polls reads of CHEN for the channel to go idle; then the abort bit and as many
// reads again. A channel that does neither is wedged: it refuses begin() (fault), and its
// user must not reuse the buffers it was given (axi_dma_queue keeps them).
//
// Generations. Each begin() takes a new generation; a ticket names the channel and the
// generation. check() or stop() with an older ticket is `stale` and touches nothing, so a
// completion seen late never ends the transfer that followed.
//
// Interrupts (`interrupts`): DMAC_CFG's INT_EN, and per running channel DMA_TFR and the
// errors as signals; the one line wakes whatever polls the channels' users. Without them
// the status bits still latch and the users poll.
//
// Not offered: the contiguous, reload and shadow-register multi-block types, software
// handshakes, peripheral-to-peripheral flows, different source and destination widths,
// widths over 32 bits, more than eight channels (DMAC_CHSUSPREG's map), suspend and resume,
// AXI QoS, IDs, caching and protection fields (left at reset), status fetch (SSTAT, DSTAT).
//
// Context: one core; nothing here is interrupt-safe.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::designware {

// unverified: Linux's dw-axi-dmac.h (see the header comment).
namespace axi_regs {
// The common registers.
inline constexpr std::uint32_t id = 0x000, compver = 0x008, cfg = 0x010, chen_l = 0x018,
                               chen_h = 0x01c, intstatus = 0x030, common_intclear = 0x038,
                               common_intstatus_ena = 0x040, common_intsignal_ena = 0x048,
                               common_intstatus = 0x050, reset = 0x058;
// DMAC_CFG: DMAC_EN 0, INT_EN 1. DMAC_RESET: DMAC_RST 0, cleared by the engine when done.
inline constexpr std::uint32_t cfg_dmac_en = 1u << 0, cfg_int_en = 1u << 1, reset_rst = 1u;
// DMAC_CHEN's low word: CH_EN n, CH_EN_WE 8 + n, CH_SUSP 16 + n, CH_SUSP_WE 24 + n; its high
// word: CH_ABORT n, CH_ABORT_WE 8 + n (the eight-channel map).
inline constexpr unsigned chen_we_shift = 8;
// Channel n's registers are at channel_base + channel_stride * n plus these (each 64-bit
// register as two words, low first).
inline constexpr std::uint32_t channel_base = 0x100, channel_stride = 0x100;
inline constexpr std::uint32_t sar = 0x00, dar = 0x08, block_ts = 0x10, ctl_l = 0x18, ctl_h = 0x1c,
                               cfg_l = 0x20, cfg_h = 0x24, llp_l = 0x28, llp_h = 0x2c,
                               status = 0x30, intstatus_ena = 0x80, ch_intstatus = 0x88,
                               intsignal_ena = 0x90, intclear = 0x98;
// CTL's low word: SRC_INC 4 and DST_INC 6 (1: no change), SRC_TR_WIDTH 10:8, DST_TR_WIDTH
// 13:11 (log2 bytes), SRC_MSIZE 17:14, DST_MSIZE 21:18 (0: 1 item, n: 2^(n+1)).
inline constexpr std::uint32_t ctl_src_fixed = 1u << 4, ctl_dst_fixed = 1u << 6;
inline constexpr unsigned ctl_src_width_shift = 8, ctl_dst_width_shift = 11,
                          ctl_src_msize_shift = 14, ctl_dst_msize_shift = 18;
// CTL's high word: SHADOWREG_OR_LLI_LAST 30, SHADOWREG_OR_LLI_VALID 31.
inline constexpr std::uint32_t ctl_h_lli_last = 1u << 30, ctl_h_lli_valid = 1u << 31;
// CFG (the CFG2 layout): SRC_MULTBLK_TYPE 1:0, DST_MULTBLK_TYPE 3:2 (3: linked list),
// SRC_PER 10:4, DST_PER 17:11; the high word: TT_FC 2:0, HS_SEL_SRC 3, HS_SEL_DST 4 (0:
// hardware), CH_PRIOR from 20.
inline constexpr std::uint32_t cfg_multblk_ll = 3u;
inline constexpr unsigned cfg_src_multblk_shift = 0, cfg_dst_multblk_shift = 2,
                          cfg_src_per_shift = 4, cfg_dst_per_shift = 11, cfg_h_prior_shift = 20;
inline constexpr std::uint32_t cfg_per_mask = 0x7f, cfg_h_tt_fc_mask = 7u;
// CH_STATUS: CMPLTD_BLK_TFR_SIZE 21:0.
inline constexpr std::uint32_t status_done_items_mask = 0x3f'ffffu;
// CH_INTSTATUS, CH_INTSTATUS_ENA, CH_INTSIGNAL_ENA and CH_INTCLEAR.
inline constexpr std::uint32_t int_block_tfr = 1u << 0, int_dma_tfr = 1u << 1,
                               int_suspended = 1u << 29, int_disabled = 1u << 30,
                               int_aborted = 1u << 31;
// The error bits: SRC/DST decode and slave errors 8:5, the LLI's 12:9, SHADOWREG_OR_LLI_
// INVALID 13, MULTIBLKTYPE 14, and the register interface's 21:16.
inline constexpr std::uint32_t int_errors = 0x003f'0000u | 0x0000'7fe0u;
inline constexpr std::uint32_t int_lli_invalid = 1u << 13;
} // namespace axi_regs

// One linked-list item, as the engine reads it (64 bytes, 64-byte aligned, little endian:
// the hosts that drive RP1 are). The engine writes ctl_hi (LLI_VALID clear) and status_lo
// back when the block is done; the rest is the driver's.
struct alignas(64) axi_lli {
  std::uint64_t sar = 0, dar = 0;
  std::uint32_t block_ts = 0, block_ts_hi = 0; // items less one
  std::uint64_t llp = 0;                       // the next item's address (bits 5:0 zero)
  std::uint32_t ctl_lo = 0, ctl_hi = 0;
  std::uint32_t sstat = 0, dstat = 0;
  std::uint32_t status_lo = 0, status_hi = 0; // written back
  std::uint32_t reserved_lo = 0, reserved_hi = 0;
};
static_assert(sizeof(axi_lli) == 64);

// What a DMA operation fails with (dma_result).
enum class dma_error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed request (an empty one, ends that differ in length)
  unsupported,      // what the channel cannot do (a width, alignment or length; too many items)
  unaddressable,    // a buffer or the items outside what the engine reaches
  no_buffer_space,  // a queue is full
  timeout,          // no end within the bound
  fault,            // the engine reported an error, a register read all ones, or wedged
  in_use,           // claim: the channel is taken
  busy,             // begin: the channel is running
  not_started,      // before start(), or a channel past the configured ones
};
template <class T>
using dma_result = std::expected<T, dma_error>;

// The controller's build and the composition's choices; copied in.
struct axi_dmac_config {
  std::uint32_t channels = 8;           // DMAX_NUM_CHANNELS, at most 8 (RP1: 8)
  std::uint32_t max_block_items = 4096; // DMAX_CH_MAX_BLOCK_TS (snps,block-size); 4096 when unknown
  std::uint32_t handshakes = 64;        // hardware handshake interfaces, at most 128 (RP1: 64)
  unsigned stop_polls = 1000;           // reads of CHEN a disable, an abort or the reset waits for
  bool interrupts = false;              // INT_EN and each running channel's signals
  // Refuses no channels or more than 8, a block limit under 1 or past 2^22, more than 128
  // handshakes, and no polls.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return channels >= 1 && channels <= 8 && max_block_items >= 1 &&
           max_block_items <= (1u << 22) && handshakes <= 128 && stop_polls >= 1;
  }
};

// Which way a plan's bytes go (CH_CFG's TT_FC with the DMAC as flow controller).
enum class dma_flow : std::uint8_t { mem_to_mem = 0, mem_to_peripheral = 1, peripheral_to_mem = 2 };

// One block: `bytes` from `source` to `destination` (addresses the engine sees); a fixed
// end is not incremented (a FIFO register, a scratch word).
struct dma_block {
  std::uint64_t source = 0, destination = 0;
  std::uint32_t bytes = 0;
  bool source_fixed = false, destination_fixed = false;
};

// A transfer: the flow, the peripheral's handshake (ignored for mem_to_mem), the item width
// (1, 2 or 4 bytes, both ends), the items one request moves (1, 4, 8, 16, 32, 64, 128, 256,
// 512 or 1024: MSIZE), the channel's priority (0 to 7) and the blocks, in order.
struct dma_plan {
  dma_flow flow = dma_flow::mem_to_mem;
  std::uint8_t handshake = 0;
  std::uint8_t width_bytes = 4;
  std::uint16_t burst = 1;
  std::uint8_t priority = 0;
  std::span<const dma_block> blocks{};
};

// Where a transfer is. `stale`: the ticket is not the channel's current generation.
enum class dma_state : std::uint8_t { running, done, failed, stopped, stale };
// What check() and stop() report.
struct dma_status {
  dma_state state = dma_state::running;
  dma_error error{};             // failed: why (fault)
  std::uint32_t transferred = 0; // bytes the engine reports moved (all of them when done)
};

// A begin()'s handle: the channel and its generation.
struct dma_ticket {
  std::uint8_t channel = 0xff;
  std::uint32_t generation = 0;
};

// What the controller counted since it was built.
struct axi_dmac_stats {
  std::uint64_t faults = 0; // transfers the engine ended with an error bit
  std::uint64_t gone = 0;   // register reads of all ones
  std::uint64_t wedged = 0; // stops neither the disable nor the abort ended
  std::uint64_t stale = 0;  // check() or stop() with an older ticket
  std::uint64_t aborts = 0; // stops that needed the abort
};

// The fuzzed decoders of what the engine writes and reports (dma_fuzz).

// What CH_INTSTATUS says: all ones is a dropped link.
struct channel_event {
  bool gone = false, done = false, error = false;
  std::uint32_t errors = 0; // the error bits set
};
[[nodiscard]] constexpr channel_event decode_intstatus(std::uint32_t intstatus) noexcept {
  if (intstatus == 0xffff'ffffu)
    return {.gone = true};
  const std::uint32_t e = intstatus & axi_regs::int_errors;
  return {.gone = false,
          .done = (intstatus & axi_regs::int_dma_tfr) != 0,
          .error = e != 0,
          .errors = e};
}

// The bytes a chain has moved: the items written back (LLI_VALID clear), in order from the
// first, each its block_ts + 1 items of `width_bytes`; then the next item's completed items
// from CH_STATUS (`status`); never more than `total`. `width_bytes` is 1, 2 or 4.
[[nodiscard]] constexpr std::uint32_t chain_progress(std::span<const axi_lli> chain,
                                                     std::uint32_t width_bytes,
                                                     std::uint32_t status,
                                                     std::uint32_t total) noexcept {
  std::uint64_t moved = 0;
  std::size_t i = 0;
  for (; i < chain.size() && moved < total; ++i) {
    if ((chain[i].ctl_hi & axi_regs::ctl_h_lli_valid) != 0)
      break;
    moved += (std::uint64_t{chain[i].block_ts} + 1) * width_bytes;
  }
  if (i < chain.size() && moved < total) {
    const std::uint64_t cap = (std::uint64_t{chain[i].block_ts} + 1) * width_bytes;
    const std::uint64_t part =
        std::uint64_t{status & axi_regs::status_done_items_mask} * width_bytes;
    moved += part < cap ? part : cap;
  }
  return moved < total ? static_cast<std::uint32_t>(moved) : total;
}

// The MSIZE code for a burst of `items`, or -1 for a count MSIZE cannot say.
[[nodiscard]] constexpr int msize_code(std::uint32_t items) noexcept {
  if (items == 1)
    return 0;
  for (int c = 1; c <= 9; ++c)
    if (items == (2u << c))
      return c;
  return -1;
}

// A DW_axi_dmac (see the header comment). Neither copied nor moved: its channels point at
// it. `domain` outlives it.
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels = 8>
class axi_dmac {
  static_assert(Channels >= 1 && Channels <= 8);

public:
  using domain_type = Domain;

  // A claimed channel; move-only. Destroying it stops what runs and frees the channel.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept
        : c_(std::exchange(other.c_, nullptr)), index_(other.index_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
        index_ = other.index_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    // Programs `plan` and enables the channel. not_started (the controller is not started),
    // busy (running), fault (wedged), invalid_argument (no blocks, an empty block),
    // unsupported (a width other than 1, 2 or 4, a burst MSIZE cannot say, an address or
    // length not a whole number of items, a handshake past the build's, a priority past 7,
    // more items than the channel was given), unaddressable (the domain refused the items).
    // Nothing is written on a refusal.
    dma_result<dma_ticket> begin(const dma_plan& plan) noexcept { return c_->begin(index_, plan); }
    // Where `t`'s transfer is (see the header comment); done, failed and stopped once seen
    // are kept for the generation, so a second check() returns the same.
    dma_status check(dma_ticket ticket) noexcept { return c_->check(index_, ticket); }
    // Ends `t`'s transfer if it still runs (bounded): stopped with what moved, or failed
    // (fault) when the channel is wedged; a finished one as check() reports it.
    dma_status stop(dma_ticket ticket) noexcept { return c_->stop(index_, ticket); }
    [[nodiscard]] bool running() const noexcept { return c_->ch_[index_].running; }
    [[nodiscard]] bool wedged() const noexcept { return c_->ch_[index_].wedged; }
    [[nodiscard]] std::uint32_t generation() const noexcept { return c_->ch_[index_].generation; }
    // How many items the channel was given; a plan needs one per max_block_items of a block.
    [[nodiscard]] std::size_t capacity() const noexcept { return c_->ch_[index_].items.size(); }
    [[nodiscard]] unsigned index() const noexcept { return index_; }
    [[nodiscard]] explicit operator bool() const noexcept { return c_ != nullptr; }
    [[nodiscard]] axi_dmac& controller() noexcept { return *c_; }

  private:
    friend class axi_dmac;
    channel(axi_dmac* c, unsigned index) noexcept : c_(c), index_(index) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->release(index_);
      c_ = nullptr;
    }
    axi_dmac* c_ = nullptr;
    unsigned index_ = 0;
  };

  // `domain` outlives the controller. Nothing is written until start().
  axi_dmac(B bus, Domain& domain, const axi_dmac_config& cfg) noexcept
      : bus_(bus), domain_(&domain), cfg_(cfg) {}
  axi_dmac(const axi_dmac&) = delete;
  axi_dmac& operator=(const axi_dmac&) = delete;

  // DMAC_RESET's reset, waited for (stop_polls reads); every channel's status cleared and
  // signals masked; DMAC_CFG's enable (and INT_EN with `interrupts`). invalid_argument for a
  // config valid() refuses or more channels than Channels; busy while a channel is claimed;
  // fault when COMPVER reads all ones or the reset does not finish.
  [[nodiscard]] dma_result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return started_; }
  [[nodiscard]] std::uint32_t version() const noexcept { return compver_; }

  // Channel `index` once, with `items` (memory the engine reaches through the domain,
  // 64-byte aligned, owned by the caller while the channel is claimed) for its chains.
  // not_started before start() or past the configured channels; in_use when claimed;
  // invalid_argument for no items or misaligned ones; unaddressable when the domain refuses
  // them.
  [[nodiscard]] dma_result<channel> claim(unsigned index, std::span<axi_lli> items) noexcept;

  // True when DMAC_INTSTATUS shows a channel's status (for a composition that shares the
  // line with other sources); all ones reads false.
  [[nodiscard]] bool pending() noexcept {
    const std::uint32_t v = rd(axi_regs::intstatus);
    return v != 0xffff'ffffu && (v & 0xffu) != 0;
  }
  [[nodiscard]] Domain& domain() noexcept { return *domain_; }
  [[nodiscard]] const axi_dmac_config& config() const noexcept { return cfg_; }
  [[nodiscard]] const axi_dmac_stats& stats() const noexcept { return stats_; }

private:
  // A channel's state: its items and their address, the claim, the generation and what the
  // last transfer was (kept until the next begin()).
  struct channel_state {
    std::span<axi_lli> items{};
    std::uint64_t items_bus = 0;
    vtr::lease items_lease; // the items in use, mapped both ways while the transfer runs
    std::uint32_t generation = 0, used = 0, total = 0, width = 4;
    bool claimed = false, running = false, wedged = false;
    dma_status last{};
  };

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  static constexpr std::uint32_t ch(unsigned index, std::uint32_t reg) noexcept {
    return axi_regs::channel_base + axi_regs::channel_stride * index + reg;
  }
  [[nodiscard]] dma_error check_plan(const channel_state& c, const dma_plan& plan,
                                     std::uint32_t& out_items,
                                     std::uint32_t& out_total) const noexcept;
  void write_items(channel_state& c, const dma_plan& plan) noexcept;
  dma_result<dma_ticket> begin(unsigned index, const dma_plan& plan) noexcept;
  void program(unsigned index, const dma_plan& plan) noexcept;
  dma_status check(unsigned index, dma_ticket t) noexcept;
  dma_status stop(unsigned index, dma_ticket t) noexcept;
  bool halt(unsigned index) noexcept;
  bool wait_idle(unsigned index) noexcept;
  dma_status finish(unsigned index, dma_state state, dma_error e, bool all) noexcept;
  void release(unsigned index) noexcept;
  [[nodiscard]] bool stale(unsigned index, dma_ticket t) noexcept;

  B bus_;
  Domain* domain_;
  axi_dmac_config cfg_;
  bool started_ = false;
  std::uint32_t compver_ = 0;
  std::array<channel_state, Channels> ch_{};
  axi_dmac_stats stats_{};
};

} // namespace vtr::designware

#include <vtr/designware/detail/axi_dmac.hpp>
