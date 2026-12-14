// A register model of DW_axi_dmac (axi_dmac.hpp's registers, read from Linux's dw-axi-dmac;
// every reading there is the model's too) with its channels moving data in virtual time
// through an axi_port: the memory and peripheral registers the engine reaches by address,
// and the peripherals' hardware handshakes. Used by designware_dma_test and, behind RP1's
// endpoint model, by rp1_dma_test. Not for images. The bodies are in
// detail/axi_dmac_model.hpp.
//
// Modelled: DMAC_COMPVER; DMAC_CFG's DMAC_EN and INT_EN; DMAC_RESET (clears itself, every
// channel disabled and its registers reset); DMAC_CHEN's low word (CH_EN with CH_EN_WE; a
// write without the enable bit's WE changes nothing) and high word (CH_ABORT with its WE);
// DMAC_INTSTATUS (bit n: channel n has status); per channel CFG (the CFG2 layout), LLP,
// CTL, BLOCK_TS, SAR and DAR as the item loaded, CH_STATUS's completed items,
// CH_INTSTATUS_ENA (which bits latch), CH_INTSTATUS, CH_INTSIGNAL_ENA, CH_INTCLEAR; the
// interrupt output (`irq()`: INT_EN and a signalled status bit). A channel enabled with
// both ends linked-list fetches the item at LLP (64 bytes through the port), moves its
// block, writes back CTL's high word (LLI_VALID clear) and the status word, and goes on to
// the item's LLP until one marked last: then DMA_TFR, and the enable clears. A transaction
// is one item for a single request, MSIZE items for a burst or a memory-to-memory move,
// and takes `beat` of virtual time; a peripheral end moves only while its handshake
// requests (a burst while at least MSIZE items remain, a single one for the rest). A
// disable stops the channel after the transaction in progress (CH_DISABLED), an abort at
// once (CH_ABORTED).
// Errors raised as the engine would: a port refusal on the source or destination
// (SRC_DEC_ERR, DST_DEC_ERR), on an item's fetch or write-back (LLI_RD_DEC_ERR,
// LLI_WR_DEC_ERR), an item without LLI_VALID (SHADOWREG_OR_LLI_INVALID_ERR), a type other
// than linked list (MULTIBLKTYPE_ERR), a channel register written while enabled
// (WRONCHEN_ERR); each disables the channel.
// Misuse counted: `unknown` (another offset), `widths`, `config_live`, `unordered` (an enable
// with no store barrier since the last: VTR_BARRIER_TRACE), `misaligned` (an LLP not 64-byte
// aligned), `no_we` (a CHEN write that changes nothing), `dmac_off` (an enable while DMAC_EN
// is clear), `busy_reset` (a reset while a channel runs).
// Faults: `error_after` (the channel's next transfer raises `error_bit` after that many
// items), `stall` (the channel stops moving, still enabled), `ignore_disable` and
// `ignore_abort` (a wedged channel), `hold_enable` (DMA_TFR at the end with CH_EN left set
// until a disable), `lag` (a slower channel), `no_writeback`, `reset_stuck`, `gone` (reads all
// ones, writes dropped). Not modelled: AXI timing, outstanding transactions and the FIFOs (data
// moves at once); suspend; software handshakes; the other block types; priorities (channels take
// turns).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/designware/testing/handshake.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/time/time.hpp>

#if defined(VTR_BARRIER_TRACE)
#include <vtr/barrier/dma.hpp>
#endif

namespace vtr::designware::testing {

// What the engine reaches. read() and write() move `bytes` (1, 2 or 4) at `address`; false
// is a decode error. request() is handshake `hs`'s state toward the engine.
class axi_port {
public:
  virtual bool read(std::uint64_t address, unsigned bytes, std::uint32_t& out) = 0;
  virtual bool write(std::uint64_t address, unsigned bytes, std::uint32_t value) = 0;
  virtual dma_request request(unsigned hs) = 0;

protected:
  axi_port() = default;
  axi_port(const axi_port&) = default;
  axi_port& operator=(const axi_port&) = default;
  ~axi_port() = default;
};

// The engine (see the header comment); eight channels.
class axi_dmac_model {
public:
  static constexpr unsigned channel_count = 8;
  static constexpr std::uint32_t compver_value = 0x3130'322au; // "102*"

  // `port` must outlive the model.
  explicit axi_dmac_model(axi_port& port) noexcept : port_(&port) {}
  axi_dmac_model(const axi_dmac_model&) = delete;
  axi_dmac_model& operator=(const axi_dmac_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  [[nodiscard]] time::instant next_due() noexcept;
  // Runs the channels up to `until` and sets the clock there.
  void advance_to(time::instant until) noexcept;
  [[nodiscard]] bool irq() const noexcept;
  [[nodiscard]] bool running(unsigned ch) const noexcept { return ch_[ch].enabled; }
  [[nodiscard]] unsigned violations() const noexcept {
    return unknown + widths + config_live + unordered + misaligned + no_we + dmac_off + busy_reset;
  }

  // A channel's fault switches.
  struct faults {
    int error_after = -1;              // items into the next transfer, then error_bit
    std::uint32_t error_bit = 1u << 7; // SRC_SLV_ERR
    bool stall = false, ignore_disable = false, ignore_abort = false;
    bool hold_enable = false; // DMA_TFR raised at the chain's end with CH_EN left set
    time::duration lag{};     // added to `beat` for each of the channel's steps
  };
  vclock clock;
  time::duration beat = time::nanoseconds(50);
  std::array<faults, channel_count> fault{};
  bool no_writeback = false, reset_stuck = false, gone = false;

  unsigned unknown = 0, widths = 0, config_live = 0, unordered = 0, misaligned = 0, no_we = 0,
           dmac_off = 0, busy_reset = 0;
  std::uint64_t items_moved = 0, transactions = 0, fetches = 0;
  std::array<std::uint64_t, channel_count> enables{}; // CH_EN writes that started a channel

  // --- the block's side -----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept;
  void write(std::uint32_t off, std::uint32_t value) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(axi_dmac_model& model) noexcept : m_(&model) {}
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
    axi_dmac_model* m_;
  };

private:
  enum class step : std::uint8_t { fetch, move, writeback, held };
  struct channel {
    bool enabled = false;
    std::uint32_t cfg_l = 0, cfg_h = 0, llp_l = 0, llp_h = 0, ctl_l = 0, ctl_h = 0;
    std::uint64_t sar = 0, dar = 0, item = 0; // the item loaded, and its address
    std::uint32_t block_ts = 0, done = 0;     // items less one; moved of this block
    std::uint32_t intstatus = 0, status_ena = 0, signal_ena = 0;
    step at = step::fetch;
    time::instant ready{};
    int error_now = -1;
    std::uint64_t moved = 0; // items of this transfer
  };

  [[nodiscard]] std::uint64_t llp(const channel& c) const noexcept {
    return (std::uint64_t{c.llp_h} << 32 | c.llp_l) & ~std::uint64_t{63};
  }
  [[nodiscard]] static std::uint32_t width(const channel& c) noexcept {
    return 1u << ((c.ctl_l >> axi_regs::ctl_src_width_shift) & 7u);
  }
  [[nodiscard]] static std::uint32_t msize(const channel& c) noexcept {
    const std::uint32_t code = (c.ctl_l >> axi_regs::ctl_src_msize_shift) & 15u;
    return code == 0 ? 1u : 2u << code;
  }
  [[nodiscard]] dma_request req(const channel& c) noexcept;
  [[nodiscard]] bool can_act(unsigned i) noexcept;
  void act(unsigned i) noexcept;
  void fetch(channel& c) noexcept;
  void move(unsigned i) noexcept;
  void writeback(channel& c) noexcept;
  void raise(channel& c, std::uint32_t bits) noexcept;
  void fail(channel& c, std::uint32_t bit) noexcept;
  void reset_all() noexcept;
  std::uint32_t read_channel(unsigned i, std::uint32_t reg) noexcept;
  void write_channel(unsigned i, std::uint32_t reg, std::uint32_t value) noexcept;
  void write_chen(std::uint32_t value, bool high) noexcept;
  void enable(unsigned i) noexcept;

  axi_port* port_;
  std::uint32_t cfg_ = 0, reset_ = 0;
  std::array<channel, channel_count> ch_{};
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check order_{};
#endif
};

} // namespace vtr::designware::testing

#include <vtr/designware/detail/axi_dmac_model.hpp>
